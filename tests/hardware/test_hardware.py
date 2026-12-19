import os
import shutil
import signal
import subprocess
from collections.abc import Iterator
from contextlib import contextmanager
from types import FrameType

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

pytestmark = pytest.mark.hardware


@pytest.fixture(params=[I2C(), SPI()], ids=["i2c", "spi"])
def connection(request: pytest.FixtureRequest) -> tuple[str, I2C | SPI]:
    bus = request.param
    name = "I2C" if isinstance(bus, I2C) else "SPI"
    variable = f"VL53L8CX_{name}_DEVICE"
    device = os.environ.get(variable)
    if not device:
        pytest.skip(f"set {variable} to the connected sensor's device node")
    return device, bus


def optional_line(role: str) -> GPIOLine:
    chip_var = f"VL53L8CX_{role}_CHIP"
    offset_var = f"VL53L8CX_{role}_OFFSET"
    chip, offset = os.environ.get(chip_var), os.environ.get(offset_var)
    if not chip or not offset:
        pytest.skip(f"set {chip_var} and {offset_var} for the wired {role} line")
    return GPIOLine(chip, int(offset, 10))


@pytest.fixture
def interrupt() -> GPIOLine:
    return optional_line("INT")


@pytest.fixture
def sync() -> GPIOLine:
    return optional_line("SYNC")


@pytest.fixture(scope="module")
def i2c_connection() -> tuple[str, I2C]:
    device = os.environ.get("VL53L8CX_I2C_DEVICE")
    if not device:
        pytest.skip("set VL53L8CX_I2C_DEVICE to the connected sensor's adapter")
    return device, I2C()


def test_probe_detects_connected_sensor(connection: tuple[str, I2C | SPI]) -> None:
    device, bus = connection
    before = set(os.listdir("/proc/self/fd"))

    for _ in range(5):
        assert VL53L8CX.probe(device, bus=bus) is True

    assert set(os.listdir("/proc/self/fd")) == before


def test_switch_grid_and_reopen(connection: tuple[str, I2C | SPI]) -> None:
    device, bus = connection
    before = set(os.listdir("/proc/self/fd"))

    with VL53L8CX.open(device, bus=bus) as sensor:
        for grid_size in (4, 8):
            sensor.start(RangingConfig(grid_size=grid_size))
            for _ in range(3):
                frame = sensor.read(timeout=2.0)
                assert frame.grid_size == grid_size
                assert frame.target_slots == 1
                assert isinstance(frame.silicon_temperature_c, int)
                assert frame.distance_mm is not None
                assert frame.target_status is not None
                assert frame.target_count is not None
                assert len(frame.distance_mm) == grid_size**2
                assert len(frame.target_status) == grid_size**2
                assert len(frame.target_count) == grid_size**2
                assert all(len(slots) == 1 for slots in frame.distance_mm)
                assert all(len(slots) == 1 for slots in frame.target_status)
                assert frame.signal_per_spad_kcps is None
            if grid_size == 4:
                sensor.stop()

    assert sensor.closed
    assert set(os.listdir("/proc/self/fd")) == before

    with VL53L8CX.open(device, bus=bus) as reopened:
        reopened.start()
        assert reopened.read(timeout=2.0).grid_size == 4

    assert reopened.closed
    assert set(os.listdir("/proc/self/fd")) == before


def _check_motion(frame: RangingFrame) -> None:
    motion = frame.motion
    assert isinstance(motion, MotionIndicator)
    assert len(motion.aggregates) == 16
    assert all(isinstance(value, int) and value >= 0 for value in motion.aggregates)
    assert 0 <= motion.detected_aggregates <= len(motion.aggregates)
    assert isinstance(motion.global_indicator_1, int)
    assert isinstance(motion.global_indicator_2, int)
    assert isinstance(motion.status, int)


def _check_all_outputs(frame: RangingFrame, grid_size: int, slots: int) -> None:
    assert frame.grid_size == grid_size and frame.target_slots == slots
    _check_motion(frame)
    for values in (
        frame.target_count,
        frame.ambient_per_spad_kcps,
        frame.spads_enabled,
    ):
        assert values is not None and len(values) == grid_size**2
    for targets in (
        frame.distance_mm,
        frame.target_status,
        frame.signal_per_spad_kcps,
        frame.range_sigma_mm,
        frame.reflectance_percent,
    ):
        assert targets is not None and len(targets) == grid_size**2
        assert all(len(row) == slots for row in targets)
    assert frame.target_count is not None and frame.target_status is not None
    for zone, count in enumerate(frame.target_count):
        if count == 0:
            assert frame.target_status[zone] == (255,) * slots


@pytest.mark.parametrize("slots", [1, 2, 3, 4])
def test_select_outputs_and_restore_defaults(
    connection: tuple[str, I2C | SPI], slots: int
) -> None:
    device, bus = connection
    with VL53L8CX.open(device, bus=bus, target_slots=slots) as sensor:
        for grid_size in (4, 8):
            for order in TargetOrder:
                config = RangingConfig(
                    grid_size=grid_size, target_order=order, outputs=Output.ALL
                )
                sensor.start(config)
                sensor.read(timeout=2.0)
                _check_all_outputs(sensor.read(timeout=2.0), grid_size, slots)
                sensor.stop()

            sensor.start(
                RangingConfig(grid_size=grid_size, outputs=Output.TARGET_STATUS)
            )
            frame = sensor.read(timeout=2.0)
            assert frame.grid_size == grid_size and frame.target_slots == slots
            assert frame.target_status is not None
            assert all(len(row) == slots for row in frame.target_status)
            assert frame.target_count is None and frame.distance_mm is None
            assert frame.motion is None
            sensor.stop()

        sensor.start()
        frame = sensor.read(timeout=2.0)
        assert frame.grid_size == 4 and frame.target_slots == slots
        assert frame.distance_mm is not None
        assert all(len(row) == slots for row in frame.distance_mm)
        assert frame.target_count is not None and frame.target_status is not None
        assert frame.ambient_per_spad_kcps is None
        assert frame.motion is None


def test_motion_window_and_restart(connection: tuple[str, I2C | SPI]) -> None:
    device, bus = connection
    window = MotionConfig(min_distance_mm=600, max_distance_mm=1800)
    with VL53L8CX.open(device, bus=bus) as sensor:
        for grid_size in (4, 8):
            for outputs, motion in (
                (Output.MOTION, window),
                (Output.DEFAULT | Output.MOTION, None),
            ):
                sensor.start(
                    RangingConfig(grid_size=grid_size, outputs=outputs, motion=motion)
                )
                sensor.read(timeout=2.0)
                frame = sensor.read(timeout=2.0)
                assert frame.grid_size == grid_size
                _check_motion(frame)
                if outputs == Output.MOTION:
                    assert frame.distance_mm is None
                    assert frame.target_count is None
                    assert frame.target_status is None
                else:
                    assert frame.distance_mm is not None
                    assert frame.target_count is not None
                    assert frame.target_status is not None
                sensor.stop()


def test_sleep_wake_and_reopen(connection: tuple[str, I2C | SPI]) -> None:
    device, bus = connection
    before = set(os.listdir("/proc/self/fd"))
    with VL53L8CX.open(device, bus=bus, target_slots=4) as sensor:
        sensor.start()
        assert sensor.read(timeout=2.0).grid_size == 4
        sensor.stop()

        sensor.sleep()
        with pytest.raises(RuntimeError):
            sensor.start()
        sensor.wake()
        sensor.start(RangingConfig(grid_size=8, outputs=Output.ALL))
        sensor.read(timeout=2.0)
        _check_all_outputs(sensor.read(timeout=2.0), 8, 4)
        sensor.stop()
        sensor.sleep()

    assert sensor.closed
    assert set(os.listdir("/proc/self/fd")) == before
    with VL53L8CX.open(device, bus=bus) as reopened:
        reopened.start()
        frame = reopened.read(timeout=2.0)
        assert frame.grid_size == 4 and frame.target_slots == 1


def test_restore_xtalk_calibration(connection: tuple[str, I2C | SPI]) -> None:
    device, bus = connection
    with VL53L8CX.open(device, bus=bus) as sensor:
        data = sensor.get_xtalk_calibration()
        assert isinstance(data, bytes) and len(data) == 776

    with VL53L8CX.open(device, bus=bus, target_slots=4) as sensor:
        sensor.set_xtalk_calibration(data)
        assert sensor.get_xtalk_calibration() == data
        sensor.start(
            RangingConfig(
                grid_size=8,
                outputs=Output.ALL,
                xtalk_margin_kcps_per_spad=75,
                vhv_repeat_count=2,
            )
        )
        sensor.read(timeout=2.0)
        for _ in range(4):
            _check_all_outputs(sensor.read(timeout=2.0), 8, 4)
        sensor.stop()
        sensor.start()
        assert sensor.read(timeout=2.0).grid_size == 4


def test_calibrate_xtalk(connection: tuple[str, I2C | SPI]) -> None:
    distance = os.environ.get("VL53L8CX_XTALK_DISTANCE_MM")
    reflectance = os.environ.get("VL53L8CX_XTALK_REFLECTANCE_PERCENT")
    if not distance or not reflectance:
        pytest.skip(
            "set VL53L8CX_XTALK_DISTANCE_MM and VL53L8CX_XTALK_REFLECTANCE_PERCENT "
            "for a full-FoV calibration target"
        )

    device, bus = connection
    sync = None
    if os.environ.get("VL53L8CX_SYNC_CHIP") and os.environ.get("VL53L8CX_SYNC_OFFSET"):
        sync = optional_line("SYNC")
    with VL53L8CX.open(device, bus=bus, pins=Pins(sync=sync), target_slots=4) as sensor:
        sensor.calibrate_xtalk(
            distance_mm=int(distance), reflectance_percent=int(reflectance), samples=4
        )
        data = sensor.get_xtalk_calibration()
        assert len(data) == 776
        sensor.start(
            RangingConfig(grid_size=8, mode=RangingMode.CONTINUOUS, outputs=Output.ALL)
        )
        sensor.read(timeout=2.0)
        _check_all_outputs(sensor.read(timeout=2.0), 8, 4)
        sensor.stop()

        if sync is not None:
            sensor.start(RangingConfig(external_sync=True))
            with pytest.raises(TimeoutError):
                sensor.read(timeout=0.4)
            sensor.trigger()
            assert sensor.read(timeout=2.0).grid_size == 4

    with VL53L8CX.open(device, bus=bus) as sensor:
        sensor.set_xtalk_calibration(data)
        assert sensor.get_xtalk_calibration() == data
        sensor.start()
        assert sensor.read(timeout=2.0).grid_size == 4


def test_interrupt_line_emits_falling_edge(
    connection: tuple[str, I2C | SPI], interrupt: GPIOLine
) -> None:
    device, bus = connection
    gpiomon = shutil.which("gpiomon")
    if gpiomon is None:
        pytest.skip("physical edge observation requires gpiomon from libgpiod v2")
    help_text = subprocess.run(
        [gpiomon, "--help"], check=True, capture_output=True, text=True, timeout=3.0
    ).stdout
    if "--edges" not in help_text:
        pytest.skip("physical edge observation requires gpiomon from libgpiod v2")

    # gpiomon owns the interrupt line while the driver ranges using polling.
    with (
        VL53L8CX.open(device, bus=bus) as sensor,
        subprocess.Popen(
            [
                gpiomon,
                "--chip",
                os.fspath(interrupt.chip),
                "--edges",
                "falling",
                "--num-events",
                "1",
                "--format",
                "%E",
                str(interrupt.offset),
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        ) as monitor,
    ):
        try:
            sensor.start()
            for _ in range(3):
                assert sensor.read(timeout=2.0).grid_size == 4
            output, error = monitor.communicate(timeout=3.0)
            assert monitor.returncode == 0, error
            assert output.strip() == "falling"
        finally:
            if monitor.poll() is None:
                monitor.kill()
                monitor.communicate()


def test_ranging_with_interrupt(
    connection: tuple[str, I2C | SPI], interrupt: GPIOLine
) -> None:
    device, bus = connection
    pins = Pins(interrupt=interrupt)
    before = set(os.listdir("/proc/self/fd"))

    for grid_size in (4, 8):
        with VL53L8CX.open(device, bus=bus, pins=pins) as sensor:
            sensor.start(RangingConfig(grid_size=grid_size))
            for _ in range(3):
                assert sensor.read(timeout=2.0).grid_size == grid_size
        assert set(os.listdir("/proc/self/fd")) == before


def test_close_and_reopen_while_waiting_for_interrupt(
    connection: tuple[str, I2C | SPI], interrupt: GPIOLine, sync: GPIOLine
) -> None:
    device, bus = connection
    pins = Pins(interrupt=interrupt, sync=sync)
    config = RangingConfig(external_sync=True)

    with VL53L8CX.open(device, bus=bus, pins=pins) as sensor:
        sensor.start(config)

        def close_and_reopen(_signum: int, _frame: FrameType | None) -> None:
            sensor.close()
            with VL53L8CX.open(device, bus=bus, pins=pins) as reopened:
                reopened.start(config)
                reopened.trigger()
                assert reopened.read(timeout=2.0).grid_size == 4

        previous_handler = signal.signal(signal.SIGALRM, close_and_reopen)
        previous_timer = signal.setitimer(signal.ITIMER_REAL, 0.1)
        try:
            with pytest.raises(RuntimeError, match="sensor is closed"):
                sensor.read(timeout=10.0)
        finally:
            signal.setitimer(signal.ITIMER_REAL, 0)
            signal.signal(signal.SIGALRM, previous_handler)
            signal.setitimer(signal.ITIMER_REAL, *previous_timer)


def test_external_sync_pulses_and_restart(
    connection: tuple[str, I2C | SPI], sync: GPIOLine
) -> None:
    device, bus = connection
    before = set(os.listdir("/proc/self/fd"))

    with VL53L8CX.open(device, bus=bus, pins=Pins(sync=sync)) as sensor:
        for grid_size in (4, 8):
            sensor.start(
                RangingConfig(
                    grid_size=grid_size,
                    integration_time_ms=15,
                    external_sync=True,
                )
            )
            # Wait longer than the 5 Hz period to distinguish SYNC from free-running.
            with pytest.raises(TimeoutError):
                sensor.read(timeout=0.4)
            for _ in range(2):
                sensor.trigger()
                assert sensor.read(timeout=2.0).grid_size == grid_size
                with pytest.raises(TimeoutError):
                    sensor.read(timeout=0.4)
            sensor.stop()

        sensor.start(RangingConfig(mode=RangingMode.CONTINUOUS))
        for _ in range(2):
            assert sensor.read(timeout=2.0).grid_size == 4
        sensor.stop()

        config = RangingConfig(external_sync=True)
        sensor.start(config)
        with pytest.raises(TimeoutError):
            sensor.read(timeout=0.4)
        sensor.trigger()
        assert sensor.read(timeout=2.0).grid_size == 4
        sensor.trigger()
        sensor.stop()
        sensor.start(config)
        with pytest.raises(TimeoutError):
            sensor.read(timeout=0.4)
        sensor.stop()
        sensor.start()
        assert sensor.read(timeout=2.0).grid_size == 4

    assert set(os.listdir("/proc/self/fd")) == before


def test_lp_gates_i2c(i2c_connection: tuple[str, I2C]) -> None:
    device, bus = i2c_connection
    pins = Pins(lp=optional_line("LP"))
    with VL53L8CX.open(device, bus=bus, pins=pins) as sensor:
        try:
            sensor.set_lp(False)
            with pytest.raises(OSError, match="detect VL53L8CX"):
                VL53L8CX.probe(device, bus=bus)
        finally:
            sensor.set_lp(True)

        sensor.start()
        assert sensor.read(timeout=2.0).grid_size == 4

    assert VL53L8CX.probe(device, bus=bus) is True


@contextmanager
def temporary_i2c_address(
    sensor: VL53L8CX, address: int, original_address: int
) -> Iterator[None]:
    try:
        sensor.set_i2c_address(address)
        yield
    finally:
        if not sensor.closed:
            sensor.set_i2c_address(original_address)


@pytest.fixture(scope="module")
def i2c_address_roundtrip(
    i2c_connection: tuple[str, I2C],
) -> tuple[int, Exception | None]:
    alternate = os.environ.get("VL53L8CX_TEST_I2C_ADDRESS")
    if not alternate:
        pytest.skip("set VL53L8CX_TEST_I2C_ADDRESS to an unused 7-bit address")
    device, bus = i2c_connection
    address = int(alternate, 0)
    assert 0x08 <= address <= 0x77 and address != bus.address

    try:
        with (
            VL53L8CX.open(device, bus=bus) as sensor,
            temporary_i2c_address(sensor, address, bus.address),
        ):
            assert VL53L8CX.probe(device, bus=I2C(address)) is True
        assert VL53L8CX.probe(device, bus=bus) is True
    except (AssertionError, OSError, RuntimeError) as failure:
        return address, failure
    return address, None


def test_change_and_restore_i2c_address(
    i2c_address_roundtrip: tuple[int, Exception | None],
) -> None:
    _, failure = i2c_address_roundtrip
    if failure is not None:
        raise failure


@pytest.mark.parametrize("sleep_first", [False, True], ids=["awake", "sleep-wake"])
def test_range_after_i2c_address_change(
    i2c_connection: tuple[str, I2C],
    i2c_address_roundtrip: tuple[int, Exception | None],
    sleep_first: bool,
) -> None:
    address, failure = i2c_address_roundtrip
    if failure is not None:
        pytest.skip(f"I2C address round trip failed: {failure}")

    device, bus = i2c_connection
    with VL53L8CX.open(device, bus=bus) as sensor:
        with temporary_i2c_address(sensor, address, bus.address):
            if sleep_first:
                sensor.sleep()
                sensor.wake()
            try:
                sensor.start()
                for _ in range(3):
                    assert sensor.read(timeout=2.0).grid_size == 4
            finally:
                sensor.stop()

        sensor.start()
        for _ in range(3):
            assert sensor.read(timeout=2.0).grid_size == 4

    assert VL53L8CX.probe(device, bus=bus) is True
