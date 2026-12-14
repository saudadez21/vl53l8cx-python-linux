import os

import pytest

from vl53l8cx import I2C, SPI, VL53L8CX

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
            sensor.start(grid_size=grid_size, frequency_hz=5)
            for _ in range(3):
                frame = sensor.read(timeout=2.0)
                assert frame.grid_size == grid_size
                assert len(frame.distance_mm) == grid_size**2
                assert len(frame.target_status) == grid_size**2
                assert len(frame.target_count) == grid_size**2
            if grid_size == 4:
                sensor.stop()

    assert sensor.closed
    assert set(os.listdir("/proc/self/fd")) == before

    with VL53L8CX.open(device, bus=bus) as reopened:
        reopened.start()
        assert reopened.read(timeout=2.0).grid_size == 4

    assert reopened.closed
    assert set(os.listdir("/proc/self/fd")) == before
