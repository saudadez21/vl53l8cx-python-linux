import errno
import os
import shlex
import signal
import subprocess
import sysconfig
from collections.abc import Iterator
from contextlib import contextmanager, suppress
from gc import collect
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path
from select import select
from threading import Thread
from types import ModuleType
from weakref import ref

import pytest

from vl53l8cx import VL53L8CX
from vl53l8cx import sensor as sensor_module


@pytest.fixture(scope="module")
def native(tmp_path_factory: pytest.TempPathFactory) -> ModuleType:
    root = Path(__file__).resolve().parents[2]
    output = tmp_path_factory.mktemp("ranging-cleanup")
    module = output / f"_native{sysconfig.get_config_var('EXT_SUFFIX')}"
    compiler = shlex.split(os.environ.get("CC") or sysconfig.get_config_var("CC"))
    wraps = [
        "vl53l8cx_i2c_open",
        "vl53l8cx_init",
        "vl53l8cx_set_resolution",
        "vl53l8cx_set_ranging_frequency_hz",
        "vl53l8cx_start_ranging",
        "nanosleep",
    ]
    # Link the real extension, platform and ULD stop code, replacing only
    # adapter access, firmware setup, start, and waits.
    subprocess.run(
        [
            *compiler,
            "-shared",
            "-fPIC",
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-I",
            sysconfig.get_path("include"),
            "-I",
            "native",
            "-I",
            "vendor/STSW-IMG040/inc",
            "native/module.c",
            "native/sensor.c",
            "native/platform.c",
            "vendor/STSW-IMG040/src/vl53l8cx_api.c",
            "tests/native/ranging_cleanup_mock.c",
            *(f"-Wl,--wrap={symbol}" for symbol in wraps),
            "-o",
            str(module),
        ],
        cwd=root,
        check=True,
    )
    spec = spec_from_file_location("_native", module)
    assert spec is not None and spec.loader is not None
    extension = module_from_spec(spec)
    spec.loader.exec_module(extension)
    return extension


def test_unacknowledged_stop_reports_failure_and_close_releases_fd(
    native: ModuleType,
) -> None:
    fd_directory = Path("/proc/self/fd")
    before = set(fd_directory.iterdir())
    sensor = native.I2CSensor("stop-timeout", 0x29)
    try:
        sensor.start(16, 5)
        with pytest.raises(TimeoutError) as stop_error:
            sensor.stop()
        assert stop_error.value.errno == errno.ETIMEDOUT
        with pytest.raises(RuntimeError, match="stop the current ranging session"):
            sensor.start(16, 5)
        with pytest.raises(TimeoutError) as close_error:
            sensor.close()
        assert close_error.value.errno == errno.ETIMEDOUT
        assert sensor.closed
        assert set(fd_directory.iterdir()) == before
    finally:
        with suppress(OSError):
            sensor.close()


@pytest.mark.parametrize("status", [0, 1])
def test_unexpected_stop_acknowledgement_stays_retriable(
    native: ModuleType, status: int
) -> None:
    fd_directory = Path("/proc/self/fd")
    before = set(fd_directory.iterdir())
    sensor = native.I2CSensor(f"stop-unexpected:{status}", 0x29)
    try:
        sensor.start(16, 5)
        with pytest.raises(OSError) as stop_error:
            sensor.stop()
        assert stop_error.type is OSError
        with pytest.raises(RuntimeError, match="stop the current ranging session"):
            sensor.start(16, 5)
        with pytest.raises(OSError) as close_error:
            sensor.close()
        assert close_error.type is OSError
        assert sensor.closed
        assert set(fd_directory.iterdir()) == before
    finally:
        with suppress(OSError):
            sensor.close()


def test_path_bytes_subclass_does_not_keep_sensor_alive(
    native: ModuleType, monkeypatch: pytest.MonkeyPatch
) -> None:
    class PathBytes(bytes):
        owner: VL53L8CX

    class Device:
        def __init__(self) -> None:
            self.path = PathBytes(b"stop-timeout")

        def __fspath__(self) -> bytes:
            return self.path

    monkeypatch.setattr(sensor_module, "_native", native)
    fd_directory = Path("/proc/self/fd")
    before = set(fd_directory.iterdir())
    device = Device()
    sensor = VL53L8CX(device)
    assert not sensor.closed
    device.path.owner = sensor
    owner = ref(sensor)
    del sensor, device
    collect()

    try:
        assert owner() is None
        assert set(fd_directory.iterdir()) == before
    finally:
        if remaining := owner():
            remaining.close()


def test_interrupted_start_rolls_back_the_session(native: ModuleType) -> None:
    sensor = native.I2CSensor("interrupt-start", 0x29)
    previous = signal.signal(signal.SIGINT, signal.default_int_handler)
    try:
        with pytest.raises(KeyboardInterrupt):
            sensor.start(16, 5)
        sensor.start(16, 5)
        sensor.stop()
    finally:
        signal.signal(signal.SIGINT, previous)
        sensor.close()


def test_interrupted_start_leaves_newer_session_running(native: ModuleType) -> None:
    sensor = native.I2CSensor("interrupt-start", 0x29)

    def restart_sensor(_signal: int, _frame: object) -> None:
        sensor.stop()
        sensor.start(16, 5)
        raise KeyboardInterrupt

    previous = signal.signal(signal.SIGINT, restart_sensor)
    try:
        with pytest.raises(KeyboardInterrupt):
            sensor.start(16, 5)
        with pytest.raises(RuntimeError, match="stop the current ranging session"):
            sensor.start(16, 5)
    finally:
        signal.signal(signal.SIGINT, previous)
        sensor.close()


@contextmanager
def pipe() -> Iterator[tuple[int, int]]:
    read_fd, write_fd = os.pipe()
    try:
        yield read_fd, write_fd
    finally:
        os.close(read_fd)
        os.close(write_fd)


def test_implicit_close_releases_the_gil_while_stopping(native: ModuleType) -> None:
    with pipe() as (notify_read, notify_write), pipe() as (release_read, release_write):
        sensor = native.I2CSensor(f"blocking-stop:{notify_write}:{release_read}", 0x29)
        sensor.start(16, 5)

        def release_stop() -> None:
            if select([notify_read], [], [], 3)[0] and os.read(notify_read, 1) == b"S":
                os.write(release_write, b"R")

        worker = Thread(target=release_stop)
        worker.start()
        del sensor
        worker.join()

        assert select([notify_read], [], [], 1)[0]
        assert os.read(notify_read, 1) == b"R", "stop timed out waiting for Python"
