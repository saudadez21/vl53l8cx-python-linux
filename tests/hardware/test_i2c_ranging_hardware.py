import os

import pytest

from vl53l8cx import VL53L8CX


@pytest.mark.hardware
def test_ranging_switches_resolution_and_closes_adapter() -> None:
    device = os.environ.get("VL53L8CX_I2C_DEVICE")
    if not device:
        pytest.skip("set VL53L8CX_I2C_DEVICE to the connected sensor's device node")

    before = set(os.listdir("/proc/self/fd"))

    with VL53L8CX(device) as sensor:
        for resolution in (16, 64):
            sensor.start(resolution=resolution)
            for _ in range(2):
                frame = sensor.read(timeout=2.0)
                assert frame.resolution == resolution
                assert len(frame.distance_mm) == resolution
                assert len(frame.target_status) == resolution
                assert len(frame.target_count) == resolution
            sensor.stop()

    assert sensor.closed
    assert set(os.listdir("/proc/self/fd")) == before
