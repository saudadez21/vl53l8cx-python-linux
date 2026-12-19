import errno
import os
from dataclasses import FrozenInstanceError
from pathlib import Path
from unittest.mock import Mock

import pytest

from vl53l8cx import (
    I2C,
    SPI,
    VL53L8CX,
    GPIOLine,
    MotionConfig,
    Output,
    Pins,
    RangingConfig,
    RangingMode,
    TargetOrder,
)
from vl53l8cx import sensor as sensor_module


@pytest.mark.parametrize(
    ("bus", "kind", "option"),
    [
        pytest.param(I2C(0x2A), "i2c", 0x2A),
        pytest.param(SPI(1_500_000), "spi", 1_500_000),
    ],
)
def test_open_and_probe_share_bus_options(
    monkeypatch: pytest.MonkeyPatch, bus: I2C | SPI, kind: str, option: int
) -> None:
    backend = Mock()
    backend.probe.return_value = True
    backend.open.return_value.closed = False
    monkeypatch.setattr(sensor_module, "_native", backend)
    device = Path("/dev/mock")

    assert VL53L8CX.probe(device, bus=bus) is True
    backend.probe.assert_called_once_with(device, kind, option)
    with VL53L8CX.open(device, bus=bus):
        backend.open.assert_called_once_with(device, kind, option, 1)

    backend.open.return_value.close.assert_called_once_with()


def test_open_and_probe_use_class_default(monkeypatch: pytest.MonkeyPatch) -> None:
    class SPIByDefault(VL53L8CX):
        _default_bus = SPI()

    backend = Mock()
    monkeypatch.setattr(sensor_module, "_native", backend)

    VL53L8CX.probe("adapter")
    backend.probe.assert_called_once_with("adapter", "i2c", 0x29)
    SPIByDefault.open("adapter")
    backend.open.assert_called_once_with("adapter", "spi", 2_000_000, 1)

    backend.reset_mock()
    SPIByDefault.probe("adapter", bus=I2C(0x2A))
    backend.probe.assert_called_once_with("adapter", "i2c", 0x2A)


def test_optional_pins_and_controls_reach_native_session(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    backend = Mock()
    backend.open.return_value.closed = False
    monkeypatch.setattr(sensor_module, "_native", backend)
    chip = Path("/dev/gpiochip0")
    pins = Pins(interrupt=GPIOLine(chip, 33), sync=GPIOLine(chip, 37))

    with VL53L8CX.open(
        "/dev/spidev1.0", bus=SPI(), pins=pins, target_slots=4
    ) as sensor:
        backend.open.assert_called_once_with(
            "/dev/spidev1.0", "spi", 2_000_000, 4, (chip, 33), (chip, 37), None
        )
        config = RangingConfig(
            grid_size=8,
            frequency_hz=10,
            integration_time_ms=15,
            external_sync=True,
            target_order=TargetOrder.CLOSEST,
            sharpener_percent=30,
            outputs=Output.DEFAULT | Output.REFLECTANCE,
        )
        sensor.start(config)
        backend.open.return_value.start.assert_called_once_with(config)
        sensor.trigger()
        backend.open.return_value.trigger.assert_called_once_with()


def test_lp_gpio_requires_i2c() -> None:
    pins = Pins(lp=GPIOLine("/dev/missing-gpio", 0))
    with pytest.raises(ValueError, match="LP GPIO requires I2C"):
        VL53L8CX.open("/dev/missing-spi", bus=SPI(), pins=pins)


def test_gpio_request_failure_releases_previous_descriptors(tmp_path: Path) -> None:
    path = tmp_path / "regular-file"
    path.touch()
    before = set(os.listdir("/proc/self/fd"))
    with pytest.raises(OSError, match="request INT GPIO") as error:
        VL53L8CX.open("/dev/missing-i2c", pins=Pins(interrupt=GPIOLine(path, 0)))
    assert error.value.errno == errno.ENOTTY
    assert set(os.listdir("/proc/self/fd")) == before


def test_bus_options_are_immutable() -> None:
    bus = I2C()
    with pytest.raises(FrozenInstanceError):
        bus.address = 0x2A
    spi_bus = SPI()
    with pytest.raises(FrozenInstanceError):
        spi_bus.speed_hz = 1_500_000


def test_ranging_config_is_immutable() -> None:
    config = RangingConfig()
    with pytest.raises(FrozenInstanceError):
        config.frequency_hz = 10


def test_ranging_enums_match_uld_values() -> None:
    assert RangingMode(1) is RangingMode.CONTINUOUS
    assert RangingMode(3) is RangingMode.AUTONOMOUS
    assert TargetOrder(1) is TargetOrder.CLOSEST
    assert TargetOrder(2) is TargetOrder.STRONGEST


def test_output_groups() -> None:
    assert RangingConfig().outputs == Output.DEFAULT
    assert (
        Output.DEFAULT == Output.DISTANCE | Output.TARGET_STATUS | Output.TARGET_COUNT
    )
    assert Output.ALL == (
        Output.DEFAULT
        | Output.AMBIENT_PER_SPAD
        | Output.SPADS_ENABLED
        | Output.SIGNAL_PER_SPAD
        | Output.RANGE_SIGMA
        | Output.REFLECTANCE
        | Output.MOTION
    )
    assert Output.ALL & ~Output.DEFAULT == Output.ALL ^ Output.DEFAULT


def test_motion_window_requires_motion_output() -> None:
    assert RangingConfig(outputs=Output.MOTION).motion is None
    with pytest.raises(ValueError, match="Output.MOTION"):
        RangingConfig(motion=MotionConfig())
    with pytest.raises(TypeError, match="MotionConfig"):
        RangingConfig(outputs=Output.MOTION, motion=(400, 1500))


@pytest.mark.parametrize("outputs", [True, int(Output.DEFAULT), "distance", None])
def test_requires_output_flags(outputs) -> None:
    with pytest.raises(TypeError, match="outputs must be an Output"):
        RangingConfig(outputs=outputs)


def test_empty_and_unknown_output_flags() -> None:
    with pytest.raises(ValueError, match="outputs"):
        RangingConfig(outputs=Output(0))
    with pytest.raises(ValueError):
        Output(1 << 31)


@pytest.mark.parametrize("mode", [TargetOrder.CLOSEST, 1, True, "continuous"])
def test_requires_ranging_mode(mode) -> None:
    with pytest.raises(TypeError, match="mode must be a RangingMode"):
        RangingConfig(mode=mode)


@pytest.mark.parametrize("order", [RangingMode.CONTINUOUS, 1, True, "closest"])
def test_requires_target_order(order) -> None:
    with pytest.raises(TypeError, match="target_order must be a TargetOrder"):
        RangingConfig(target_order=order)


@pytest.fixture(params=[I2C(), SPI()], ids=["i2c", "spi"])
def bus(request: pytest.FixtureRequest) -> I2C | SPI:
    return request.param


@pytest.mark.parametrize("slots", [-1, 0, 5, 257, 1 << 80])
def test_rejects_slot_count_before_gpio_or_bus_access(
    bus: I2C | SPI, slots: int
) -> None:
    pins = Pins(interrupt=GPIOLine("/dev/missing-gpio", 0))
    with pytest.raises(ValueError, match="target_slots"):
        VL53L8CX.open("/dev/missing", bus=bus, pins=pins, target_slots=slots)


@pytest.mark.parametrize("slots", [True, False, 1.0, "2", None])
def test_rejects_invalid_slot_type(bus: I2C | SPI, slots) -> None:
    with pytest.raises(TypeError):
        VL53L8CX.open("/dev/missing", bus=bus, target_slots=slots)


@pytest.fixture(params=["open", "probe"])
def device_operation(request: pytest.FixtureRequest):
    return getattr(VL53L8CX, request.param)


def test_reports_missing_device(
    device_operation, bus: I2C | SPI, tmp_path: Path
) -> None:
    path = tmp_path / "missing"
    with pytest.raises(FileNotFoundError) as failure:
        device_operation(path, bus=bus)

    assert failure.value.errno == errno.ENOENT
    assert os.fsdecode(failure.value.filename) == str(path)


def test_closes_device_after_ioctl_failure(
    device_operation, bus: I2C | SPI, tmp_path: Path
) -> None:
    path = tmp_path / "regular-file"
    path.touch()
    fd_directory = Path("/proc/self/fd")
    before = set(fd_directory.iterdir())

    with pytest.raises(OSError) as failure:
        device_operation(path, bus=bus)

    assert failure.value.errno == errno.ENOTTY
    assert os.fsdecode(failure.value.filename) == str(path)
    assert set(fd_directory.iterdir()) == before


def test_rejects_embedded_nul_in_path(device_operation, bus: I2C | SPI) -> None:
    with pytest.raises(ValueError):
        device_operation("/dev/missing\0", bus=bus)


@pytest.mark.parametrize(
    ("bus_type", "option", "error"),
    [
        *(pytest.param(I2C, value, ValueError) for value in (-1, 0x07, 0x78, 1 << 80)),
        *(
            pytest.param(SPI, value, ValueError)
            for value in (-1, 0, 3_000_001, 1 << 80)
        ),
        pytest.param(I2C, "0x29", TypeError),
        pytest.param(SPI, 2.0, TypeError),
    ],
)
def test_rejects_invalid_bus_option(device_operation, bus_type, option, error) -> None:
    with pytest.raises(error):
        device_operation("/dev/missing", bus=bus_type(option))


def test_rejects_invalid_bus_type(device_operation) -> None:
    with pytest.raises(TypeError):
        device_operation("/dev/missing", bus="spi")
