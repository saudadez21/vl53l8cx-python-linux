import errno
import os
import shlex
import signal
import subprocess
import sysconfig
from collections.abc import Callable, Iterator
from contextlib import closing, contextmanager, suppress
from dataclasses import FrozenInstanceError, asdict
from gc import collect
from importlib.util import module_from_spec, spec_from_file_location
from itertools import batched
from pathlib import Path
from select import select
from struct import calcsize, pack, unpack
from threading import Thread
from time import monotonic
from types import ModuleType, SimpleNamespace
from weakref import ref

import pytest

from vl53l8cx import (
    I2C,
    SPI,
    VL53L8CX,
    GPIOLine,
    MotionConfig,
    MotionIndicator,
    Output,
    Pins,
    RangingConfig,
    RangingFrame,
    RangingMode,
    TargetOrder,
)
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
        "vl53l8cx_set_ranging_mode",
        "vl53l8cx_set_ranging_frequency_hz",
        "vl53l8cx_set_integration_time_ms",
        "vl53l8cx_set_target_order",
        "vl53l8cx_set_sharpener_percent",
        "vl53l8cx_set_VHV_repeat_count",
        "vl53l8cx_dci_replace_data",
        "vl53l8cx_gpio_request",
        "vl53l8cx_gpio_set",
        "vl53l8cx_gpio_pulse",
        "vl53l8cx_set_external_sync_pin_enable",
        "vl53l8cx_start_ranging",
        "nanosleep",
    ]
    # Boot and frame fixtures exercise the real ULD initialization and start.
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
            "native/outputs.c",
            "native/gpio.c",
            "native/platform.c",
            "native/i2c.c",
            "native/spi.c",
            "vendor/STSW-IMG040/src/vl53l8cx_api.c",
            "vendor/STSW-IMG040/src/vl53l8cx_plugin_motion_indicator.c",
            "vendor/STSW-IMG040/src/vl53l8cx_plugin_xtalk.c",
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
) -> Callable[..., VL53L8CX]:
    monkeypatch.setattr(sensor_module, "_native", native)
    bus = request.param

    def open_device(
        device: str, *, pins: Pins | None = None, target_slots: int = 1
    ) -> VL53L8CX:
        return VL53L8CX.open(device, bus=bus, pins=pins, target_slots=target_slots)

    return open_device


def _block_header(index: int, count: int, element_type: int = 0) -> bytes:
    return pack(">I", (index << 16) | (count << 4) | element_type)


def _wire_payload(payload: bytes) -> bytes:
    return b"".join(payload[i : i + 4][::-1] for i in range(0, len(payload), 4))


def _expected_frame(zones: int, slots: int) -> tuple[tuple[int, ...], ...]:
    # The second zone is full. Later zones have one target and spare slots
    # whose firmware-reported statuses must be preserved.
    statuses = (255,) * slots + (9,) + (5,) * (slots - 1)
    statuses += ((5,) + (13,) * (slots - 1)) * (zones - 2)
    return (
        (-1, *range(600, 600 - (zones * slots - 1), -1)),
        statuses,
        (0, max(2, slots)) + (1,) * (zones - 2),
    )


# Firmware order, single-target ID, multi-target ID and payload format.
_OUTPUT_BLOCKS = (
    (Output.AMBIENT_PER_SPAD, 0x54D0, 0x54D0, "I"),
    (Output.SPADS_ENABLED, 0x55D0, 0x55D0, "I"),
    (Output.TARGET_COUNT, 0xDB84, 0x57D0, "B"),
    (Output.SIGNAL_PER_SPAD, 0xDBC4, 0x5890, "I"),
    (Output.RANGE_SIGMA, 0xDEC4, 0x6490, "H"),
    (Output.DISTANCE, 0xDF44, 0x6690, "h"),
    (Output.REFLECTANCE, 0xE044, 0x6A90, "B"),
    (Output.TARGET_STATUS, 0xE084, 0x6B90, "B"),
)


def _wire_outputs(outputs: Output) -> Output:
    if outputs & Output.TARGET_STATUS:
        return outputs | Output.TARGET_COUNT
    return outputs


def _wire_frame(
    zones: int, stream: int, outputs: Output = Output.DEFAULT, slots: int = 1
) -> bytes:
    distances, statuses, counts = _expected_frame(zones, slots)
    targets = zones * slots
    frame_id = b"\0\0\x41\x23"
    raw = {
        Output.AMBIENT_PER_SPAD: [2048 * (i + 3) + 1 for i in range(zones)],
        Output.SPADS_ENABLED: [0x80000000 + i for i in range(zones)],
        Output.TARGET_COUNT: counts,
        Output.SIGNAL_PER_SPAD: [2048 * (i + 50) + 1024 for i in range(targets)],
        Output.RANGE_SIGMA: [128 * (i + 256) + 127 for i in range(targets)],
        Output.DISTANCE: [d * 4 for d in distances],
        Output.REFLECTANCE: [2 * (i % 128) + 1 for i in range(targets)],
        Output.TARGET_STATUS: (6,) * slots + statuses[slots:],  # Empty zone 0.
    }
    blocks = [
        bytes((stream, 0x05, 0x05, 0x10)) + bytes(4) + frame_id + bytes(4),
        _block_header(0, 0, 13),
        _block_header(0x54B4, 12) + bytes(11) + pack("b", -7),
        _block_header(0x54C0, 4) + bytes(4),
    ]
    for flag, single, multi, kind in _OUTPUT_BLOCKS:
        if _wire_outputs(outputs) & flag:
            index = single if slots == 1 else multi
            count = len(raw[flag])
            blocks.append(_block_header(index, count, calcsize(kind)))
            blocks.append(_wire_payload(pack(f"<{count}{kind}", *raw[flag])))
    if outputs & Output.MOTION:
        # The fixed block has room for 32 values. Only 16 are active.
        motion = pack(
            "<IIBBBx32I",
            0xFEDCBA98,
            0x81234567,
            7,
            2,
            16,
            *(65535 * i + 65534 for i in range(15)),
            0xFFFFFFFF,
            *([0xDEADBEEF] * 16),
        )
        blocks.append(_block_header(0xD858, 140))
        blocks.append(_wire_payload(motion))
    return b"".join(blocks) + b"\0\0\x0f\xf0" + frame_id


def _frame_device(path: Path, frame_size: int, *frames: bytes, dci_fd: int = -1) -> str:
    path.write_bytes(pack(">H", frame_size) + b"".join(frames))
    return f"frame-stream:{dci_fd}:{path}"


def _assert_frame(
    frame: RangingFrame,
    grid_size: int,
    outputs: Output = Output.DEFAULT,
    slots: int = 1,
) -> None:
    zones = grid_size**2
    targets = zones * slots
    distances, statuses, counts = _expected_frame(zones, slots)
    assert frame.grid_size == grid_size
    assert frame.target_slots == slots
    assert frame.silicon_temperature_c == -7
    fields = (
        (
            Output.DISTANCE,
            frame.distance_mm,
            tuple(batched(distances, slots, strict=True)),
        ),
        (
            Output.TARGET_STATUS,
            frame.target_status,
            tuple(batched(statuses, slots, strict=True)),
        ),
        (Output.TARGET_COUNT, frame.target_count, counts),
        (
            Output.AMBIENT_PER_SPAD,
            frame.ambient_per_spad_kcps,
            tuple(range(3, zones + 3)),
        ),
        (
            Output.SPADS_ENABLED,
            frame.spads_enabled,
            tuple(0x80000000 + i for i in range(zones)),
        ),
        (
            Output.SIGNAL_PER_SPAD,
            frame.signal_per_spad_kcps,
            tuple(batched(range(50, 50 + targets), slots, strict=True)),
        ),
        (
            Output.RANGE_SIGMA,
            frame.range_sigma_mm,
            tuple(batched(range(256, 256 + targets), slots, strict=True)),
        ),
        (
            Output.REFLECTANCE,
            frame.reflectance_percent,
            tuple(batched((i % 128 for i in range(targets)), slots, strict=True)),
        ),
    )
    for flag, actual, expected in fields:
        assert actual == (expected if outputs & flag else None), flag.name
    if outputs & Output.MOTION:
        assert frame.motion == MotionIndicator(
            aggregates=(*range(15), 65537),
            global_indicator_1=0xFEDCBA98,
            global_indicator_2=0x81234567,
            status=7,
            detected_aggregates=2,
        )
    else:
        assert frame.motion is None


def _dci_records(trace: bytes) -> Iterator[tuple[int, bytes]]:
    while trace:
        index, length = unpack(">HH", trace[:4])
        length >>= 4
        yield index, trace[4 : 4 + length]
        trace = trace[12 + length :]


def _dci_writes(trace: bytes) -> dict[int, bytes]:
    return dict(_dci_records(trace))


@pytest.mark.parametrize("slots", [1, 2, 3, 4])
def test_initialize_target_slots(
    open_sensor: Callable[..., VL53L8CX], tmp_path: Path, slots: int
) -> None:
    path = tmp_path / "dci"
    with (
        path.open("wb") as log,
        open_sensor(f"boot-log:{log.fileno()}", target_slots=slots),
    ):
        writes = _dci_writes(path.read_bytes())
        assert writes[0xDB80] == bytes((0, 1, 0, slots))
        # The one-slot pipeline still processes two targets internally.
        # Offset 12 in the last big-endian word. Keep the other bytes.
        assert writes[0x5478] == b"\xa5" * 15 + bytes((max(2, slots),))


def _assert_output_writes(
    trace: bytes, zones: int, outputs: Output, size: int, slots: int
) -> None:
    writes = _dci_writes(trace)
    headers = writes[0xD980]
    assert len(headers) == 12 * 4
    assert headers[:12] == pack(">III", 0xD, 0x54B400C0, 0x54C00040)
    mask = 0x07
    per_zone = Output.AMBIENT_PER_SPAD | Output.SPADS_ENABLED | Output.TARGET_COUNT
    for bit, (flag, single, multi, kind) in enumerate(_OUTPUT_BLOCKS, start=3):
        index = single if slots == 1 else multi
        header = headers[bit * 4 : bit * 4 + 4]
        assert header[:2] == pack(">H", index)
        if _wire_outputs(outputs) & flag:
            mask |= 1 << bit
            count = zones if flag & per_zone else zones * slots
            assert header == _block_header(index, count, calcsize(kind))
    assert headers[-4:] == pack(">I", 0xD85808C0)
    if outputs & Output.MOTION:
        mask |= 1 << 11
        assert 0xBFAC in writes
    else:
        assert 0xBFAC not in writes
    assert writes[0xD968] == pack(">II", size, 13)
    assert writes[0xD970] == pack(">IIII", mask, 0, 0, 0xC0000000)


@pytest.mark.parametrize("grid_size", [4, 8])
@pytest.mark.parametrize(
    ("slots", "outputs", "size4", "size8"),
    [
        (1, Output.DEFAULT, 128, 320),
        (1, Output.ALL, 532, 1444),
        (1, Output.AMBIENT_PER_SPAD, 120, 312),
        (1, Output.SPADS_ENABLED, 120, 312),
        (1, Output.TARGET_COUNT, 72, 120),
        (1, Output.SIGNAL_PER_SPAD, 120, 312),
        (1, Output.RANGE_SIGMA, 88, 184),
        (1, Output.DISTANCE, 88, 184),
        (1, Output.REFLECTANCE, 72, 120),
        (1, Output.TARGET_STATUS, 92, 188),
        (1, Output.MOTION, 196, 196),
        (1, Output.DEFAULT | Output.MOTION, 272, 464),
        (1, Output.DEFAULT | Output.SIGNAL_PER_SPAD | Output.RANGE_SIGMA, 232, 712),
        (2, Output.ALL, 692, 2084),
        (3, Output.ALL, 852, 2724),
        (4, Output.ALL, 1012, 3364),
        (4, Output.MOTION, 196, 196),
        (4, Output.DEFAULT, 272, 896),
        (3, Output.TARGET_STATUS, 124, 316),
        (4, Output.DISTANCE, 184, 568),
    ],
)
def test_output_selection_and_restart(
    open_sensor: Callable[..., VL53L8CX],
    tmp_path: Path,
    grid_size: int,
    slots: int,
    outputs: Output,
    size4: int,
    size8: int,
) -> None:
    path = tmp_path / "frames"
    log = tmp_path / "dci"
    size = size4 if grid_size == 4 else size8
    selected = _wire_frame(grid_size**2, 1, outputs, slots)
    assert len(selected) == size
    default = _wire_frame(16, 1, slots=slots)
    restart = pack(">H", len(default)) + default
    with (
        log.open("wb") as writes,
        open_sensor(
            _frame_device(path, size, selected, restart, dci_fd=writes.fileno()),
            target_slots=slots,
        ) as sensor,
    ):
        sensor.start(RangingConfig(grid_size=grid_size, outputs=outputs))
        _assert_output_writes(log.read_bytes(), grid_size**2, outputs, size, slots)
        frame = sensor.try_read()
        assert frame is not None
        _assert_frame(frame, grid_size, outputs, slots)
        sensor.stop()
        writes.seek(0)
        writes.truncate()
        sensor.start()
        _assert_output_writes(log.read_bytes(), 16, Output.DEFAULT, len(default), slots)
        _assert_frame(sensor.read(timeout=0), 4, slots=slots)


@pytest.mark.parametrize("default", [None, MotionConfig()])
def test_motion_window_and_group_map_on_restart(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path, default: MotionConfig | None
) -> None:
    path = tmp_path / "dci"
    first = _wire_frame(64, 1, Output.MOTION)
    second = _wire_frame(16, 1, Output.MOTION)
    with (
        path.open("wb") as log,
        open_sensor(
            _frame_device(
                tmp_path / "frames",
                len(first),
                first,
                pack(">H", len(second)),
                second,
                dci_fd=log.fileno(),
            )
        ) as sensor,
    ):
        sensor.start(
            RangingConfig(
                grid_size=8,
                outputs=Output.MOTION,
                motion=MotionConfig(min_distance_mm=2500, max_distance_mm=4000),
            )
        )
        _assert_frame(sensor.read(timeout=0), 8, Output.MOTION)
        sensor.stop()
        sensor.start(RangingConfig(outputs=Output.MOTION, motion=default))
        _assert_frame(sensor.read(timeout=0), 4, Output.MOTION)

    # Undo the DCI word swap to inspect ST's motion configuration structure.
    initial, custom, restored = [
        _wire_payload(data)
        for index, data in _dci_records(path.read_bytes())
        if index == 0xBFAC
    ]
    assert len(initial) == len(custom) == len(restored) == 156
    mapping = bytes(4 * (y // 2) + x // 2 for y in range(8) for x in range(8))
    assert initial[28:92] == custom[28:92] == mapping
    assert restored[28:92] == bytes(range(16)) + b"\xff" * 48
    # Reference bin offset, feature length and group count.
    assert unpack("<i15xBB", initial[:21]) == (13633, 9, 16)
    assert unpack("<i15xBB", custom[:21]) == (128246, 12, 16)
    assert restored[:28] == initial[:28]


@pytest.mark.parametrize("failed_write", [1, 2], ids=["init", "window"])
def test_motion_configuration_failure_allows_retry(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path, failed_write: int
) -> None:
    frame = _wire_frame(16, 1, Output.MOTION)
    path = tmp_path / "frames"
    path.write_bytes(pack(">H", len(frame)) + frame)
    config = RangingConfig(
        outputs=Output.MOTION, motion=MotionConfig(max_distance_mm=1900)
    )
    with open_sensor(f"motion-fault:{failed_write}:{path}") as sensor:
        with pytest.raises(OSError) as error:
            sensor.start(config)
        assert error.value.errno == errno.EREMOTEIO
        sensor.start(config)
        _assert_frame(sensor.read(timeout=0), 4, Output.MOTION)


def test_motion_first_frame_with_four_target_slots(
    open_sensor: Callable[..., VL53L8CX], tmp_path: Path
) -> None:
    frame = bytearray(_wire_frame(16, 1, Output.MOTION, slots=4))
    # The first frame has 16 groups even before any movement is reported.
    frame[48:188] = _wire_payload(pack("<IIBBBx128x", 0, 0, 3, 0, 16))
    device = _frame_device(tmp_path / "frames", len(frame), bytes(frame))
    with open_sensor(device, target_slots=4) as sensor:
        sensor.start(RangingConfig(outputs=Output.MOTION))
        motion = sensor.read(timeout=0).motion
        assert motion == MotionIndicator(
            aggregates=(0,) * 16,
            global_indicator_1=0,
            global_indicator_2=0,
            status=3,
            detected_aggregates=0,
        )


def test_open_sessions_keep_independent_target_slots(
    open_sensor: Callable[..., VL53L8CX], tmp_path: Path
) -> None:
    def open_with_slots(slots: int) -> VL53L8CX:
        frame = _wire_frame(16, 1, slots=slots)
        device = _frame_device(tmp_path / f"frames-{slots}", len(frame), frame)
        return open_sensor(device, target_slots=slots)

    with open_with_slots(1) as single, open_with_slots(4) as multi:
        single.start()
        multi.start()
        _assert_frame(single.read(timeout=0), 4)
        _assert_frame(multi.read(timeout=0), 4, slots=4)


def test_firmware_size_mismatch_allows_restart(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path
) -> None:
    # The first start requests only distance, but firmware reports the default size.
    default = pack(">H", 128) + _wire_frame(16, 1)
    device = _frame_device(tmp_path / "frames", 128, default)
    with open_sensor(device) as sensor:
        with pytest.raises(OSError, match="start ranging"):
            sensor.start(RangingConfig(outputs=Output.DISTANCE))
        sensor.start()
        _assert_frame(sensor.read(timeout=0), 4)


@pytest.mark.parametrize("grid_size", [4, 8])
def test_ranging_decodes_wire_frame_and_closes_device(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path, grid_size: int
) -> None:
    wire_frame = _wire_frame(grid_size**2, stream=1)
    device = _frame_device(tmp_path / "frames", len(wire_frame), wire_frame)
    fd_directory = Path("/proc/self/fd")
    before = set(fd_directory.iterdir())

    with open_sensor(device) as sensor:
        sensor.start(RangingConfig(grid_size=grid_size))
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
            sensor.start(RangingConfig(external_sync=True))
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


@pytest.mark.parametrize(
    "options",
    [
        pytest.param({"grid_size": 16}, id="resolution"),
        pytest.param({"frequency_hz": 0}, id="zero-frequency"),
        pytest.param({"frequency_hz": 61}, id="4x4-frequency"),
        pytest.param({"grid_size": 8, "frequency_hz": 16}, id="8x8-frequency"),
        pytest.param({"integration_time_ms": 1}, id="short-integration"),
        pytest.param({"integration_time_ms": 1001}, id="long-integration"),
        pytest.param({"sharpener_percent": -1}, id="negative-sharpener"),
        pytest.param({"sharpener_percent": 100}, id="high-sharpener"),
        pytest.param({"xtalk_margin_kcps_per_spad": -1}, id="negative-margin"),
        pytest.param({"xtalk_margin_kcps_per_spad": 10001}, id="high-margin"),
        pytest.param({"vhv_repeat_count": -1}, id="negative-vhv-count"),
        pytest.param({"vhv_repeat_count": 1 << 32}, id="high-vhv-count"),
        pytest.param({"vhv_repeat_count": 1 << 80}, id="overflow-vhv-count"),
        pytest.param(
            {"mode": RangingMode.CONTINUOUS, "integration_time_ms": 15},
            id="continuous-integration",
        ),
        pytest.param(
            {"mode": RangingMode.CONTINUOUS, "external_sync": True},
            id="continuous-sync",
        ),
    ],
)
def test_invalid_start_settings(
    open_sensor: Callable[..., VL53L8CX], tmp_path: Path, options: dict[str, object]
) -> None:
    path = tmp_path / "calls"
    pins = Pins(sync=GPIOLine("mock-sync", 0))
    with (
        path.open("w") as calls,
        open_sensor(f"config-log:{calls.fileno()}:0", pins=pins) as sensor,
    ):
        with pytest.raises(ValueError):
            sensor.start(RangingConfig(**options))
        assert path.read_text() == ""
        sensor.start()
        sensor.stop()


@pytest.mark.parametrize("field", ["xtalk_margin_kcps_per_spad", "vhv_repeat_count"])
def test_xtalk_and_vhv_require_integers(
    open_sensor: Callable[[str], VL53L8CX], field: str
) -> None:
    with open_sensor("not-ready") as sensor, pytest.raises(TypeError):
        sensor.start(RangingConfig(**{field: True}))


def test_motion_window_validation_before_writes(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path
) -> None:
    path = tmp_path / "calls"
    with (
        path.open("w") as calls,
        open_sensor(f"config-log:{calls.fileno()}:0") as sensor,
    ):
        for low, high in (
            (399, 1500),
            (2501, 4001),
            (400, 1901),
            (500, 500),
            (600, 500),
            (400 + 65536, 1500),
            (400, 1500 + 65536),
        ):
            with pytest.raises(ValueError):
                motion = MotionConfig(min_distance_mm=low, max_distance_mm=high)
                sensor.start(RangingConfig(outputs=Output.MOTION, motion=motion))
        for field in ("min_distance_mm", "max_distance_mm"):
            with pytest.raises(TypeError):
                motion = MotionConfig(**{field: True})
                sensor.start(RangingConfig(outputs=Output.MOTION, motion=motion))
        assert path.read_text() == ""


def test_native_rejects_motion_config_without_motion_output(native: ModuleType) -> None:
    config = SimpleNamespace(**asdict(RangingConfig()))
    config.motion = MotionConfig()
    with (
        closing(native.open("not-ready", "i2c", 0x29, 1)) as session,
        pytest.raises(ValueError, match="motion"),
    ):
        session.start(config)


def test_external_sync_requires_bool(open_sensor: Callable[[str], VL53L8CX]) -> None:
    with (
        open_sensor("not-ready") as sensor,
        pytest.raises(TypeError, match="external_sync must be a bool"),
    ):
        sensor.start(RangingConfig(external_sync=1))


@pytest.mark.parametrize("field", ["mode", "target_order"])
@pytest.mark.parametrize("value", [257, (1 << 80) + 1])
def test_native_rejects_truncated_enum_values(
    native: ModuleType, field: str, value: int
) -> None:
    # Bypass the public enum checks. Both ULD fields accept the low byte 1.
    config = SimpleNamespace(**asdict(RangingConfig()))
    setattr(config, field, value)
    with (
        closing(native.open("not-ready", "i2c", 0x29, 1)) as session,
        pytest.raises(ValueError, match=field),
    ):
        session.start(config)


@pytest.mark.parametrize("value", [0, 7, 1 << 12, (1 << 80) | int(Output.DEFAULT)])
def test_native_rejects_invalid_output_mask(
    native: ModuleType, tmp_path: Path, value: int
) -> None:
    path = tmp_path / "calls"
    config = SimpleNamespace(**asdict(RangingConfig()))
    config.outputs = value
    with (
        path.open("w") as calls,
        closing(
            native.open(f"config-log:{calls.fileno()}:0", "i2c", 0x29, 1)
        ) as session,
        pytest.raises(ValueError, match="output"),
    ):
        session.start(config)
    assert path.read_text() == ""


def test_applies_ranging_config_and_restores_defaults(
    open_sensor: Callable[..., VL53L8CX], tmp_path: Path
) -> None:
    path = tmp_path / "calls"
    pins = Pins(sync=GPIOLine("mock-sync", 0))
    with (
        path.open("w") as calls,
        open_sensor(f"config-log:{calls.fileno()}:0", pins=pins) as sensor,
    ):
        sensor.start(
            RangingConfig(
                grid_size=8,
                frequency_hz=10,
                integration_time_ms=15,
                external_sync=True,
                target_order=TargetOrder.CLOSEST,
                sharpener_percent=30,
            )
        )
        sensor.stop()
        sensor.start(RangingConfig(mode=RangingMode.CONTINUOUS, sharpener_percent=0))
        sensor.stop()
        sensor.start()

    assert path.read_text().splitlines() == [
        "resolution 64",
        "mode 3",
        "frequency 10",
        "integration 15",
        "target-order 1",
        "sharpener-percent 30",
        "gpio-state 0",
        "external-sync 1",
        "start 0",
        "gpio-pulse 0",
        "resolution 16",
        "mode 1",
        "frequency 5",
        "target-order 2",
        "sharpener-percent 0",
        "gpio-state 0",
        "external-sync 0",
        "start 0",
        "resolution 16",
        "mode 3",
        "frequency 5",
        "integration 10",
        "target-order 2",
        "factory-sharpener 3",
        "gpio-state 0",
        "external-sync 0",
        "start 0",
    ]


def test_failed_setting_allows_retry_on_same_session(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path
) -> None:
    path = tmp_path / "calls"
    config = RangingConfig(grid_size=8, frequency_hz=10, integration_time_ms=15)
    before_failure = ["resolution 64", "mode 3", "frequency 10", "integration 15"]
    with (
        path.open("w") as calls,
        open_sensor(f"config-log:{calls.fileno()}:1") as sensor,
    ):
        with pytest.raises(OSError) as failure:
            sensor.start(config)
        assert failure.value.errno == errno.EREMOTEIO
        assert path.read_text().splitlines() == before_failure
        sensor.start(config)
        sensor.stop()

    assert path.read_text().splitlines() == [
        *before_failure,
        *before_failure,
        "target-order 2",
        "factory-sharpener 3",
        "start 0",
    ]


@pytest.mark.parametrize(
    ("slots", "distance", "reflectance", "samples"),
    [
        (1, 600, 1, 1),
        (4, 3000, 99, 16),
    ],
)
def test_xtalk_calibration_and_ranging(
    open_sensor: Callable[..., VL53L8CX],
    tmp_path: Path,
    slots: int,
    distance: int,
    reflectance: int,
    samples: int,
) -> None:
    frame = _wire_frame(64, 1, Output.ALL, slots)
    frames = tmp_path / "frames"
    default = _wire_frame(16, 1, slots=slots)
    frames.write_bytes(
        b"".join(pack(">H", len(data)) + data for data in (default, frame, default))
    )
    path = tmp_path / "dci"
    pins = Pins(sync=GPIOLine("mock-sync", 0))
    with (
        path.open("wb") as log,
        open_sensor(
            f"xtalk:{log.fileno()}:ok:{frames}", pins=pins, target_slots=slots
        ) as sensor,
    ):
        # Continuous mode clears the single-range flag needed for calibration.
        sensor.start(RangingConfig(mode=RangingMode.CONTINUOUS))
        _assert_frame(sensor.read(timeout=0), 4, slots=slots)
        sensor.stop()
        assert _dci_writes(path.read_bytes())[0xD964] == bytes(4)
        log.seek(0)
        log.truncate()
        sensor.calibrate_xtalk(
            distance_mm=distance, reflectance_percent=reflectance, samples=samples
        )
        records = list(_dci_records(path.read_bytes()))
        writes = dict(records)
        assert writes[0x5470][:4] == pack(">HH", reflectance * 16, distance * 4)
        assert writes[0x5470][7] == samples
        # The calibration output count reaches 256 with four slots at 8x8.
        assert writes[0xD980][20:24] == _block_header(0x9FFC, 64 * slots, 4)
        assert writes[0xD968] == pack(">II", 180 + 16 * 64 * slots, 18)
        # Both the calibration and the default configuration overwrite slot settings.
        assert [(i, b) for i, b in records if i in (0xDB80, 0x5478, 0xD964)] == [
            (0xDB80, bytes((0, 1, 0, slots))),
            (0x5478, b"\xa5" * 15 + bytes((max(2, slots),))),
            (0xD964, pack(">I", 1)),
        ] * 2

        sensor.start(
            RangingConfig(
                grid_size=8,
                outputs=Output.ALL,
                external_sync=True,
                xtalk_margin_kcps_per_spad=10000,
                vhv_repeat_count=2**32 - 1,
            )
        )
        writes = _dci_writes(path.read_bytes())
        assert writes[0xAD94] == pack(">I", 10000 * 2048) + b"\xa5" * 12
        assert writes[0xAD60] == b"\xa5" * 4 + pack(">I", 2**32 - 1) + b"\xa5" * 8
        assert writes[0xAD30][2] == RangingMode.AUTONOMOUS
        assert writes[0xB5F0][0] & 2
        sensor.trigger()
        _assert_frame(sensor.read(timeout=0), 8, Output.ALL, slots)
        sensor.stop()

        sensor.start(RangingConfig(mode=RangingMode.CONTINUOUS))
        writes = _dci_writes(path.read_bytes())
        assert writes[0xAD94][:4] == pack(">I", 50 * 2048)
        assert writes[0xAD60][4:8] == bytes(4)
        assert writes[0xAD30][2] == RangingMode.CONTINUOUS
        assert not writes[0xB5F0][0] & 2
        _assert_frame(sensor.read(timeout=0), 4, slots=slots)


def test_xtalk_export_and_restore(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path
) -> None:
    with (tmp_path / "dci").open("wb") as log:
        device = f"xtalk:{log.fileno()}:ok:/dev/null"
        with open_sensor(device) as sensor:
            factory = sensor.get_xtalk_calibration()
            sensor.calibrate_xtalk(distance_mm=600, reflectance_percent=3, samples=4)
            calibrated = sensor.get_xtalk_calibration()
            assert isinstance(calibrated, bytes) and len(calibrated) == 776
            assert calibrated[-8:] == bytes.fromhex("0000000f00010304")
            assert calibrated[0x34:0x38] == bytes.fromhex("00010203")
            assert calibrated != factory

        with open_sensor(device) as sensor:
            assert sensor.get_xtalk_calibration() == factory
            sensor.set_xtalk_calibration(calibrated)
            sensor.sleep()
            sensor.wake()
            assert sensor.get_xtalk_calibration() == calibrated


def test_xtalk_validation_before_writes(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path
) -> None:
    path = tmp_path / "dci"
    with (
        path.open("wb") as log,
        open_sensor(f"xtalk:{log.fileno()}:ok:/dev/null") as sensor,
    ):
        blob = sensor.get_xtalk_calibration()
        log.seek(0)
        log.truncate()
        valid = {"distance_mm": 600, "reflectance_percent": 3, "samples": 4}
        for field, low, high in (
            ("distance_mm", 599, 3001),
            ("reflectance_percent", 0, 100),
            ("samples", 0, 17),
        ):
            for value in (low, high, valid[field] + 65536):
                with pytest.raises(ValueError):
                    sensor.calibrate_xtalk(**(valid | {field: value}))
            with pytest.raises(TypeError):
                sensor.calibrate_xtalk(**(valid | {field: True}))
        for bad_blob in (
            blob[:-1],
            blob + b"\0",
            blob[:-1] + b"\0",
            blob[:0x134] + b"\0" + blob[0x135:],
        ):
            with pytest.raises(ValueError):
                sensor.set_xtalk_calibration(bad_blob)
        with pytest.raises(TypeError):
            sensor.set_xtalk_calibration(bytearray(blob))
        assert path.read_bytes() == b""
        assert sensor.get_xtalk_calibration() == blob


def test_xtalk_requires_idle_awake_session(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path
) -> None:
    frames = tmp_path / "frames"
    frames.write_bytes(pack(">H", 128))
    with (
        (tmp_path / "dci").open("wb") as log,
        open_sensor(f"xtalk:{log.fileno()}:ok:{frames}") as sensor,
    ):
        data = sensor.get_xtalk_calibration()

        def check_rejected() -> None:
            with pytest.raises(RuntimeError):
                sensor.calibrate_xtalk(
                    distance_mm=600, reflectance_percent=3, samples=4
                )
            with pytest.raises(RuntimeError):
                sensor.get_xtalk_calibration()
            with pytest.raises(RuntimeError):
                sensor.set_xtalk_calibration(data)

        sensor.sleep()
        check_rejected()
        sensor.wake()
        sensor.start()
        check_rejected()
    check_rejected()


@pytest.mark.parametrize(
    ("operation", "fault"),
    [
        ("calibrate", "timeout"),
        ("calibrate", "start"),
        ("calibrate", "failed"),
        ("calibrate", "reset"),
        ("calibrate", "malformed"),
        ("get", "malformed"),
        ("get", "read"),
        ("set", "write"),
    ],
)
def test_failed_xtalk_operation_closes_session(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path, operation: str, fault: str
) -> None:
    with (tmp_path / "dci").open("wb") as log:
        if operation == "set":
            with open_sensor(f"xtalk:{log.fileno()}:ok:/dev/null") as source:
                blob = source.get_xtalk_calibration()
        with open_sensor(f"xtalk:{log.fileno()}:{fault}:/dev/null") as sensor:
            with pytest.raises(OSError) as error:
                if operation == "get":
                    sensor.get_xtalk_calibration()
                elif operation == "set":
                    sensor.set_xtalk_calibration(blob)
                else:
                    sensor.calibrate_xtalk(
                        distance_mm=600, reflectance_percent=3, samples=4
                    )
            assert sensor.closed
        if fault == "timeout":
            assert isinstance(error.value, TimeoutError)
        elif fault in ("read", "write", "reset", "start"):
            assert error.value.errno == errno.EREMOTEIO
        elif fault == "failed":
            assert "ST ULD status 4" in str(error.value)


def _assert_power_changes_rejected(sensor: VL53L8CX) -> None:
    for change in (sensor.sleep, sensor.wake):
        with pytest.raises(RuntimeError):
            change()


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
    _assert_power_changes_rejected(sensor)


def test_sleep_and_restart_ranging(
    open_sensor: Callable[..., VL53L8CX], tmp_path: Path
) -> None:
    first = _wire_frame(16, 1, slots=4)
    second = _wire_frame(64, 1, Output.ALL, slots=4)
    device = _frame_device(
        tmp_path / "frames", len(first), first, pack(">H", len(second)), second
    )
    with open_sensor(device, target_slots=4) as sensor:
        sensor.start()
        _assert_power_changes_rejected(sensor)
        _assert_frame(sensor.read(timeout=0), 4, slots=4)
        sensor.stop()
        sensor.sleep()
        sensor.stop()
        with pytest.raises(RuntimeError):
            sensor.start()
        with pytest.raises(RuntimeError):
            sensor.try_read()
        sensor.wake()
        with pytest.raises(RuntimeError):
            sensor.read(timeout=0)
        sensor.start(RangingConfig(grid_size=8, outputs=Output.ALL))
        _assert_frame(sensor.read(timeout=0), 8, Output.ALL, slots=4)


def test_repeated_power_requests_and_close_while_asleep(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path
) -> None:
    path = tmp_path / "power"
    before = set(os.listdir("/proc/self/fd"))
    with path.open("w") as log, open_sensor(f"power-log:{log.fileno()}:ok") as sensor:
        sensor.wake()
        sensor.sleep()
        sensor.sleep()
        sensor.wake()
        sensor.wake()
        sensor.sleep()

    assert sensor.closed
    assert set(os.listdir("/proc/self/fd")) == before
    # Only actual transitions touch the power register. Wake retains firmware.
    sleep = ["mode", "09=02", "poll"]
    wake = ["mode", "09=04", "poll"]
    assert path.read_text().splitlines() == ["init", *sleep, *wake, *sleep]


def test_sleep_requires_i2c_enabled_and_blocks_lp_and_address_changes(
    native: ModuleType, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(sensor_module, "_native", native)
    pins = Pins(lp=GPIOLine("mock-lp", 0))
    with VL53L8CX.open("not-ready", bus=I2C(0x2A), pins=pins) as sensor:
        sensor.set_lp(False)
        with pytest.raises(RuntimeError):
            sensor.get_xtalk_calibration()
        _assert_power_changes_rejected(sensor)
        sensor.set_lp(True)
        sensor.sleep()
        with pytest.raises(RuntimeError):
            sensor.set_lp(False)
        with pytest.raises(RuntimeError):
            sensor.set_i2c_address(0x29)
        sensor.wake()
        # The original address is still current, so no I2C_SLAVE ioctl is needed.
        sensor.set_i2c_address(0x2A)


@pytest.mark.parametrize(
    ("fault", "expected"),
    [
        ("bank", []),
        ("read", ["mode"]),
        ("write", ["mode", "09=02"]),
        ("wake-read", ["mode", "09=02", "poll", "mode"]),
    ],
)
def test_failed_power_change_stops_at_first_error(
    open_sensor: Callable[[str], VL53L8CX],
    tmp_path: Path,
    fault: str,
    expected: list[str],
) -> None:
    path = tmp_path / "power"
    with (
        path.open("w") as log,
        open_sensor(f"power-log:{log.fileno()}:{fault}") as sensor,
    ):
        change = sensor.sleep
        if fault == "wake-read":
            sensor.sleep()
            change = sensor.wake
        with pytest.raises(OSError) as error:
            change()
        assert error.value.errno == errno.EREMOTEIO
        assert sensor.closed
    assert path.read_text().splitlines() == ["init", *expected]


def test_wake_timeout_closes_session(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path
) -> None:
    with (
        (tmp_path / "power").open("w") as log,
        open_sensor(f"power-log:{log.fileno()}:wake-timeout") as sensor,
    ):
        sensor.sleep()
        with pytest.raises(TimeoutError) as error:
            sensor.wake()
        assert error.value.errno == errno.ETIMEDOUT
        assert sensor.closed


@pytest.mark.parametrize(
    ("offset", "header"),
    [
        pytest.param(16, _block_header(0x1234, 0), id="missing-start"),
        pytest.param(20, _block_header(0x1234, 12), id="missing-metadata"),
        pytest.param(20, _block_header(0x54B4, 8), id="short-metadata"),
        pytest.param(36, _block_header(0x1234, 4), id="missing-common"),
        pytest.param(36, _block_header(0x54C0, 256), id="large-block"),
        pytest.param(64, _block_header(0xDF44, 32, 1), id="wrong-type"),
        pytest.param(-28, _block_header(0xDB84, 16, 1), id="duplicate"),
        pytest.param(-28, _block_header(0x1234, 16, 1), id="missing"),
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


@pytest.mark.parametrize(("slots", "other"), [(1, 4), (4, 1)])
def test_rejects_wrong_target_count_block_id(
    open_sensor: Callable[..., VL53L8CX], tmp_path: Path, slots: int, other: int
) -> None:
    # Both layouts report one count per zone, but the block IDs differ.
    _assert_recovers_from_damaged_frame(
        open_sensor,
        tmp_path,
        _wire_frame(16, 1, Output.TARGET_COUNT, other),
        _wire_frame(16, 2, Output.TARGET_COUNT, slots),
        outputs=Output.TARGET_COUNT,
        slots=slots,
    )


@pytest.mark.parametrize(
    ("offset", "data"),
    [
        pytest.param(44, _block_header(0xCC50, 140), id="wrong-motion-id"),
        pytest.param(44, _block_header(0xD858, 35, 4), id="wrong-type"),
        pytest.param(57, b"\x00\x00", id="empty-group-map"),
        pytest.param(57, b"\x0f", id="wrong-group-count"),
        pytest.param(57, b"\x21", id="too-many-aggregates"),
        pytest.param(58, b"\x11", id="too-many-detected"),
    ],
)
def test_rejects_damaged_motion_block(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path, offset: int, data: bytes
) -> None:
    damaged = bytearray(_wire_frame(16, 1, Output.MOTION))
    damaged[offset : offset + len(data)] = data
    _assert_recovers_from_damaged_frame(
        open_sensor,
        tmp_path,
        bytes(damaged),
        _wire_frame(16, 2, Output.MOTION),
        outputs=Output.MOTION,
    )


@pytest.mark.parametrize(("slots", "index"), [(1, 0xDF44), (4, 0x6690)])
def test_rejects_aligned_distance_length_mismatch(
    open_sensor: Callable[..., VL53L8CX], tmp_path: Path, slots: int, index: int
) -> None:
    damaged = bytearray(_wire_frame(16, stream=1, slots=slots))
    distance_header = 64
    distance_payload_end = distance_header + 4 + 16 * slots * 2
    damaged[distance_header : distance_header + 4] = _block_header(
        index, 16 * slots - 2, 2
    )
    # Use the remaining word for an unknown empty block so all boundaries align.
    damaged[distance_payload_end - 4 : distance_payload_end] = _block_header(0x1234, 0)
    _assert_recovers_from_damaged_frame(
        open_sensor,
        tmp_path,
        bytes(damaged),
        _wire_frame(16, stream=2, slots=slots),
        slots=slots,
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


def test_rejects_unrequested_block_of_same_size(
    open_sensor: Callable[[str], VL53L8CX], tmp_path: Path
) -> None:
    _assert_recovers_from_damaged_frame(
        open_sensor,
        tmp_path,
        _wire_frame(16, 1, Output.SPADS_ENABLED),
        _wire_frame(16, 2, Output.SIGNAL_PER_SPAD),
        outputs=Output.SIGNAL_PER_SPAD,
    )


def _assert_recovers_from_damaged_frame(
    open_sensor: Callable[..., VL53L8CX],
    tmp_path: Path,
    damaged: bytes,
    good: bytes,
    outputs: Output = Output.DEFAULT,
    slots: int = 1,
) -> None:
    path = tmp_path / "frames"
    path.write_bytes(damaged + good)
    with open_sensor(f"decode-frames:{len(good)}:{path}", target_slots=slots) as sensor:
        sensor.start(RangingConfig(outputs=outputs))
        with pytest.raises(OSError) as failure:
            sensor.try_read()
        assert failure.value.errno == errno.EPROTO
        _assert_frame(sensor.read(timeout=0), 4, outputs, slots)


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
        _assert_power_changes_rejected(sensor)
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
            sensor.start(RangingConfig(grid_size=8))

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
