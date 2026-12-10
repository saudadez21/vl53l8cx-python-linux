"""Linux userspace driver package for the ST VL53L8CX sensor."""

from os import PathLike

from . import _native
from .sensor import VL53L8CX, RangingFrame

__all__ = ["VL53L8CX", "RangingFrame", "probe_i2c"]


def probe_i2c(device: str | PathLike[str], *, address: int = 0x29) -> bool:
    """Detect a VL53L8CX on a Linux I2C adapter.

    Pass the adapter path and a 7-bit address from 0x08 through 0x77.
    Return whether the device and revision IDs match the ST driver.
    Raise OSError if the adapter cannot be opened or communication fails.
    The adapter is closed before the function returns.
    Probe the sensor before opening a VL53L8CX instance or after closing it.
    Coordinate access with other threads and processes using the same sensor.
    """
    return _native.probe_i2c(device, address)
