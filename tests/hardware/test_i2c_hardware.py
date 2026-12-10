import os

import pytest

from vl53l8cx import probe_i2c


@pytest.mark.hardware
def test_probe_detects_connected_sensor_and_closes_device() -> None:
    device = os.environ.get("VL53L8CX_I2C_DEVICE")
    if not device:
        pytest.skip("set VL53L8CX_I2C_DEVICE to the connected sensor's device node")

    before = set(os.listdir("/proc/self/fd"))

    for _ in range(5):
        assert probe_i2c(device) is True

    assert set(os.listdir("/proc/self/fd")) == before
