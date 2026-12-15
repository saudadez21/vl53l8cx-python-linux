import errno
import os
import shlex
import signal
import subprocess
import sysconfig
from collections.abc import Callable, Iterator
from contextlib import contextmanager, suppress
from dataclasses import FrozenInstanceError
from gc import collect
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path
from select import select
from struct import pack
from threading import Thread
from time import monotonic
from types import ModuleType
from weakref import ref

import pytest

from vl53l8cx import I2C, SPI, VL53L8CX, RangingFrame
from vl53l8cx import sensor as sensor_module


@pytest.fixture(scope="module")
def native(tmp_path_factory: pytest.TempPathFactory) -> ModuleType:
    root = Path(__file__).resolve().parents[2]
    output = tmp_path_factory.mktemp("ranging-native")
    module = output / f"_native{sysconfig.get_config_var('EXT_SUFFIX')}"
    compiler = shlex.split(os.environ.get("CC") or sysconfig.get_config_var("CC"))
    wraps = [
        "vl53l8cx_i2c_open",
        "vl53l8cx_spi_open",
        "vl53l8cx_init",
        "vl53l8cx_set_resolution",
        "vl53l8cx_set_ranging_frequency_hz",
        "vl53l8cx_start_ranging",
        "nanosleep",
    ]
    # Keep the real session, stop implementation, and frame parser.
    subprocess.run(
        [
            *compiler,
            "-shared",
            "-fPIC",
            "-pthread",
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-I",
            sysconfig.get_path("include"),
            "-I",
            "native",
            "-I",
            "vendor/STSW-IMG040/inc",
            "native/module.c",
            "native/sensor.c",
            "native/core.c",
            "native/gpio.c",
            "native/platform.c",
            "native/i2c.c",
            "native/spi.c",
            "vendor/STSW-IMG040/src/vl53l8cx_api.c",
            "tests/native/ranging_mock.c",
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


@pytest.fixture(params=[I2C(), SPI()], ids=["i2c", "spi"])
def open_sensor(
    request: pytest.FixtureRequest, native: ModuleType, monkeypatch: pytest.MonkeyPatch
) -> Callable[[str], VL53L8CX]:
    monkeypatch.setattr(sensor_module, "_native", native)
    bus = request.param

    def open_device(device: str) -> VL53L8CX:
        return VL53L8CX.open(device, bus=bus)

    return open_device


def _block_header(index: int, count: int, element_type: int = 0) -> bytes:
    return pack(">I", (index << 16) | (count << 4) | element_type)


def _wire_payload(payload: bytes) -> bytes:
    return b"".join(payload[i : i + 4][::-1] for i in range(0, len(payload), 4))


def _expected_frame(zones: int) -> tuple[tuple[int, ...], ...]:
    return (
        (-1, *range(250, 250 + zones - 1)),
        (255, 9) + (5,) * (zones - 2),
        (0, 2) + (1,) * (zones - 2),
    )


def _wire_frame(zones: int, stream: int) -> bytes:
    distances, statuses, counts = _expected_frame(zones)
    frame_id = b"\0\0\x41\x23"
    return b"".join(
        (
            bytes((stream, 0x05, 0x05, 0x10)) + bytes(4) + frame_id + bytes(4),
            _block_header(0, 0, 13),  # Start marker
            _block_header(0x54B4, 12) + bytes(12),  # Metadata
            _block_header(0x54C0, 4) + bytes(4),  # Common data
            _block_header(0xDB84, zones, 1) + _wire_payload(bytes(counts)),
            _block_header(0xDF44, zones, 2)
            + _wire_payload(
                pack(f"<{zones}h", *(distance * 4 for distance in distances))
            ),
            _block_header(0xE084, zones, 1) + _wire_payload(bytes((6, *statuses[1:]))),
            b"\0\0\x0f\xf0" + frame_id,  # Trailer
        )
    )


def _frame_device(path: Path, frame_size: int, *frames: bytes) -> str:
    path.write_bytes(pack(">H", frame_size) + b"".join(frames))
    return f"frame-stream:{path}"


def _assert_frame(frame: RangingFrame, grid_size: int) -> None:
    distances, statuses, counts = _expected_frame(grid_size**2)
    assert frame.grid_size == grid_size
    assert frame.distance_mm == distances
    assert frame.target_status == statuses
    assert frame.target_count == counts


@pytest.mark.parametrize("grid_size", [4, 8])
def test_ranging_decodes_wire_frame_and_closes_device(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path, grid_size: int
) -> None:
    wire_frame = _wire_frame(grid_size**2, stream=1)
    device = _frame_device(tmp_path / "frames", len(wire_frame), wire_frame)
    fd_directory = Path("/proc/self/fd")
    before = set(fd_directory.iterdir())

    with open_sensor(device) as sensor:
        sensor.start(grid_size=grid_size)
        frame = sensor.read(timeout=0)
        _assert_frame(frame, grid_size)
        with pytest.raises(FrozenInstanceError):
            frame.grid_size = 8

    assert sensor.closed
    assert set(fd_directory.iterdir()) == before


def test_stream_rollover_and_not_ready(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path
) -> None:
    path = tmp_path / "frames"
    first = _wire_frame(16, stream=254)
    device = _frame_device(path, len(first), first, first)

    with open_sensor(device) as sensor:
        sensor.start()
        frame = sensor.try_read()
        assert frame is not None
        _assert_frame(frame, 4)
        assert sensor.try_read() is None  # Duplicate sample
        with pytest.raises(TimeoutError):
            sensor.read(timeout=0)

        with path.open("r+b") as writer:
            writer.seek(2 + len(first))
            writer.write(_wire_frame(16, stream=255))
        assert sensor.try_read() is None  # Reserved stream value

        with path.open("r+b") as writer:
            writer.seek(2 + len(first))
            writer.write(_wire_frame(16, stream=0))
        _assert_frame(sensor.read(timeout=0), 4)


def test_read_waits_for_its_deadline(open_sensor: Callable[[str], VL53L8CX]) -> None:
    with open_sensor("not-ready") as sensor:
        sensor.start()
        started = monotonic()
        with pytest.raises(TimeoutError):
            sensor.read(timeout=0.015)
        assert monotonic() - started >= 0.015


def test_optional_gpio_controls_require_configured_lines(
    open_sensor: Callable[[str], VL53L8CX],
) -> None:
    with open_sensor("not-ready") as sensor:
        with pytest.raises(ValueError, match="requires a SYNC GPIO"):
            sensor.start(external_sync=True)
        with pytest.raises(RuntimeError, match="LP GPIO is not configured"):
            sensor.set_lp(False)
        with pytest.raises(ValueError, match="I2C address"):
            sensor.set_i2c_address(0x78)
        sensor.start()
        with pytest.raises(RuntimeError, match="externally triggered"):
            sensor.trigger()


@pytest.mark.parametrize("timeout", [-1.0, float("inf"), float("nan")])
def test_invalid_timeout(
    open_sensor: Callable[[str], VL53L8CX], timeout: float
) -> None:
    with open_sensor("not-ready") as sensor:
        sensor.start()
        with pytest.raises(ValueError):
            sensor.read(timeout=timeout)


@pytest.mark.parametrize(("grid_size", "hz"), [(16, 5), (4, 0), (4, 61), (8, 16)])
def test_invalid_start_settings(
    open_sensor: Callable[[str], VL53L8CX], grid_size: int, hz: int
) -> None:
    with open_sensor("not-ready") as sensor:
        with pytest.raises(ValueError):
            sensor.start(grid_size=grid_size, frequency_hz=hz)
        sensor.start()
        sensor.stop()


def test_closed_session_is_terminal(open_sensor: Callable[[str], VL53L8CX]) -> None:
    with open_sensor("not-ready") as sensor:
        with pytest.raises(RuntimeError):
            sensor.try_read()
        sensor.start()
        sensor.stop()
        with pytest.raises(RuntimeError):
            sensor.read(timeout=0)

    sensor.close()
    assert sensor.closed
    with pytest.raises(RuntimeError):
        sensor.start()


@pytest.mark.parametrize(
    ("offset", "header"),
    [
        pytest.param(20, _block_header(0x54B4, 8), id="short-metadata"),
        pytest.param(36, _block_header(0x54C0, 256), id="large-block"),
        pytest.param(64, _block_header(0xDF44, 32, 1), id="wrong-type"),
        pytest.param(-28, _block_header(0xDB84, 16, 1), id="duplicate"),
        pytest.param(-28, _block_header(0, 16, 1), id="missing"),
        pytest.param(-4, b"\0\0\x42\x23", id="footer-id"),
    ],
)
def test_rejects_damaged_frame_and_reads_next(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path, offset: int, header: bytes
) -> None:
    damaged = bytearray(_wire_frame(16, stream=1))
    offset %= len(damaged)
    damaged[offset : offset + len(header)] = header
    _assert_recovers_from_damaged_frame(
        open_sensor, tmp_path, bytes(damaged), _wire_frame(16, stream=2)
    )


def test_rejects_aligned_distance_length_mismatch(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path
) -> None:
    damaged = bytearray(_wire_frame(16, stream=1))
    distance_header = 64
    distance_payload_end = distance_header + 4 + 16 * 2
    damaged[distance_header : distance_header + 4] = _block_header(0xDF44, 14, 2)
    # Use the remaining word for an unknown empty block so all boundaries align.
    damaged[distance_payload_end - 4 : distance_payload_end] = _block_header(0x1234, 0)
    _assert_recovers_from_damaged_frame(
        open_sensor, tmp_path, bytes(damaged), _wire_frame(16, stream=2)
    )


def test_rejects_unknown_block_overlapping_footer(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path
) -> None:
    first = _wire_frame(16, stream=1)
    second = _wire_frame(16, stream=2)
    payload = bytes(4)
    # Only the claimed length changes. The overflow stays in the physical frame.
    damaged = first[:-8] + _block_header(0x1234, 8) + payload + first[-8:]
    good = second[:-8] + _block_header(0x1234, 4) + payload + second[-8:]
    _assert_recovers_from_damaged_frame(open_sensor, tmp_path, damaged, good)


def _assert_recovers_from_damaged_frame(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path, damaged: bytes, good: bytes
) -> None:
    device = _frame_device(tmp_path / "frames", len(good), damaged, good)

    with open_sensor(device) as sensor:
        sensor.start()
        with pytest.raises(OSError) as failure:
            sensor.try_read()
        assert failure.value.errno == errno.EPROTO
        _assert_frame(sensor.read(timeout=0), 4)


def test_short_frame_transfer_recovers_at_rollover(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path
) -> None:
    path = tmp_path / "frames"
    frame = _wire_frame(16, stream=254)
    device = _frame_device(path, len(frame), frame[:-4])

    with open_sensor(device) as sensor:
        sensor.start()
        with pytest.raises(OSError) as failure:
            sensor.try_read()
        assert failure.value.errno == errno.EIO

        with path.open("ab") as writer:
            writer.write(_wire_frame(16, stream=254))
        assert sensor.try_read() is None
        with path.open("r+b") as writer:
            writer.seek(2 + len(frame) - 4)
            writer.write(_wire_frame(16, stream=0))
        _assert_frame(sensor.read(timeout=0), 4)


def test_failed_firmware_initialization_releases_fd(
    open_sensor: Callable[[str], VL53L8CX],
) -> None:
    fd_directory = Path("/proc/self/fd")
    before = set(fd_directory.iterdir())

    with pytest.raises(OSError) as failure:
        open_sensor("init-failure")

    assert failure.value.errno == errno.EREMOTEIO
    assert os.fsdecode(failure.value.filename) == "init-failure"
    assert set(fd_directory.iterdir()) == before


def test_failed_start_preserves_first_error(
    open_sensor: Callable[[str], VL53L8CX],
) -> None:
    fd_directory = Path("/proc/self/fd")
    before = set(fd_directory.iterdir())
    sensor = open_sensor("failed-start-and-stop")
    try:
        with pytest.raises(OSError) as start_error:
            sensor.start()
        assert start_error.value.errno == errno.EREMOTEIO
        with pytest.raises(RuntimeError):
            sensor.start()
        with pytest.raises(TimeoutError):
            sensor.close()
        assert sensor.closed
        assert set(fd_directory.iterdir()) == before
    finally:
        with suppress(OSError):
            sensor.close()


@pytest.mark.parametrize(
    ("device", "error_type", "error_number"),
    [
        pytest.param("stop-timeout", TimeoutError, errno.ETIMEDOUT),
        pytest.param("stop-unexpected:0", OSError, None),
        pytest.param("stop-unexpected:1", OSError, None),
    ],
)
def test_failed_stop_blocks_restart_and_close_releases_fd(
    open_sensor: Callable[[str], VL53L8CX],
    device: str,
    error_type: type[OSError],
    error_number: int | None,
) -> None:
    fd_directory = Path("/proc/self/fd")
    before = set(fd_directory.iterdir())
    sensor = open_sensor(device)
    try:
        sensor.start()
        with pytest.raises(error_type) as stop_error:
            sensor.stop()
        assert stop_error.value.errno == error_number
        with pytest.raises(RuntimeError):
            sensor.start()
        with pytest.raises(error_type):
            sensor.close()
        assert sensor.closed
        assert set(fd_directory.iterdir()) == before
    finally:
        with suppress(OSError):
            sensor.close()


def test_context_preserves_body_error_if_stop_fails(
    open_sensor: Callable[[str], VL53L8CX],
) -> None:
    with pytest.raises(LookupError) as failure, open_sensor("stop-timeout") as sensor:
        sensor.start()
        raise LookupError("body failed")

    assert sensor.closed
    assert any("cleanup failed" in note for note in failure.value.__notes__)


def test_path_bytes_subclass_does_not_keep_sensor_alive(
    native: ModuleType, monkeypatch: pytest.MonkeyPatch
) -> None:
    class PathBytes(bytes):
        owner: VL53L8CX

    class Device:
        def __init__(self) -> None:
            self.path = PathBytes(b"not-ready")

        def __fspath__(self) -> bytes:
            return self.path

    monkeypatch.setattr(sensor_module, "_native", native)
    fd_directory = Path("/proc/self/fd")
    before = set(fd_directory.iterdir())
    device = Device()
    sensor = VL53L8CX.open(device)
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


def test_interrupted_start_rolls_back_the_session(
    open_sensor: Callable[[str], VL53L8CX],
) -> None:
    with open_sensor("interrupt-start") as sensor:
        previous = signal.signal(signal.SIGINT, signal.default_int_handler)
        try:
            with pytest.raises(KeyboardInterrupt):
                sensor.start()
            sensor.start()
            sensor.stop()
        finally:
            signal.signal(signal.SIGINT, previous)


def test_interrupted_start_leaves_newer_session_running(
    open_sensor: Callable[[str], VL53L8CX],
) -> None:
    with open_sensor("interrupt-start") as sensor:

        def restart_sensor(_signal: int, _frame: object) -> None:
            sensor.stop()
            sensor.start()
            raise KeyboardInterrupt

        previous = signal.signal(signal.SIGINT, restart_sensor)
        try:
            with pytest.raises(KeyboardInterrupt):
                sensor.start()
            with pytest.raises(RuntimeError):
                sensor.start()
        finally:
            signal.signal(signal.SIGINT, previous)


def test_read_can_be_interrupted(open_sensor: Callable[[str], VL53L8CX]) -> None:
    with open_sensor("interrupt-read") as sensor:
        sensor.start()
        previous = signal.signal(signal.SIGINT, signal.default_int_handler)
        try:
            with pytest.raises(KeyboardInterrupt):
                sensor.read(timeout=1.0)
            assert sensor.try_read() is None
        finally:
            signal.signal(signal.SIGINT, previous)


def test_read_does_not_cross_into_a_restarted_session(
    open_sensor: Callable[[str], VL53L8CX],
) -> None:
    with open_sensor("interrupt-read") as sensor:
        sensor.start()

        def restart_sensor(_signal: int, _frame: object) -> None:
            sensor.stop()
            sensor.start(grid_size=8)

        previous = signal.signal(signal.SIGINT, restart_sensor)
        try:
            with pytest.raises(RuntimeError, match="session changed"):
                sensor.read(timeout=1.0)
            assert sensor.try_read() is None
        finally:
            signal.signal(signal.SIGINT, previous)


@contextmanager
def _pipe() -> Iterator[tuple[int, int]]:
    read_fd, write_fd = os.pipe()
    try:
        yield read_fd, write_fd
    finally:
        os.close(read_fd)
        os.close(write_fd)


def test_implicit_close_releases_gil(open_sensor: Callable[[str], VL53L8CX]) -> None:
    with (
        _pipe() as (notify_read, notify_write),
        _pipe() as (release_read, release_write),
    ):
        sensor = open_sensor(f"blocking-stop:{notify_write}:{release_read}")
        sensor.start()

        def release_stop() -> None:
            if select([notify_read], [], [], 3)[0] and os.read(notify_read, 1) == b"S":
                os.write(release_write, b"R")

        worker = Thread(target=release_stop)
        worker.start()
        del sensor
        worker.join()

        assert select([notify_read], [], [], 1)[0]
        assert os.read(notify_read, 1) == b"R", "stop timed out waiting for Python"
