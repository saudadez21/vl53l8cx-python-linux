import errno
import os
from dataclasses import FrozenInstanceError
from pathlib import Path
from unittest.mock import Mock

import pytest

from vl53l8cx import I2C, SPI, VL53L8CX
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
        backend.open.assert_called_once_with(device, kind, option)

    backend.open.return_value.close.assert_called_once_with()


def test_open_and_probe_use_class_default(monkeypatch: pytest.MonkeyPatch) -> None:
    class SPIByDefault(VL53L8CX):
        _default_bus = SPI()

    backend = Mock()
    monkeypatch.setattr(sensor_module, "_native", backend)

    VL53L8CX.probe("adapter")
    backend.probe.assert_called_once_with("adapter", "i2c", 0x29)
    SPIByDefault.open("adapter")
    backend.open.assert_called_once_with("adapter", "spi", 2_000_000)

    backend.reset_mock()
    SPIByDefault.probe("adapter", bus=I2C(0x2A))
    backend.probe.assert_called_once_with("adapter", "i2c", 0x2A)


def test_bus_options_are_immutable() -> None:
    bus = I2C()
    with pytest.raises(FrozenInstanceError):
        bus.address = 0x2A
    spi_bus = SPI()
    with pytest.raises(FrozenInstanceError):
        spi_bus.speed_hz = 1_500_000


@pytest.fixture(params=[I2C(), SPI()], ids=["i2c", "spi"])
def bus(request: pytest.FixtureRequest) -> I2C | SPI:
    return request.param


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
