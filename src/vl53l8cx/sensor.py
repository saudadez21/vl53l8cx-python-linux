"""Synchronous ranging interface for the VL53L8CX."""

from dataclasses import dataclass
from math import isqrt
from operator import index
from os import PathLike
from types import TracebackType
from typing import ClassVar, Literal, Self

from . import _native


@dataclass(frozen=True, slots=True)
class I2C:
    """I2C connection settings. The address is a Linux 7-bit address."""

    address: int = 0x29


@dataclass(frozen=True, slots=True)
class SPI:
    """SPI connection settings. The sensor uses mode 3."""

    speed_hz: int = 2_000_000


@dataclass(frozen=True, slots=True)
class RangingFrame:
    """One frame in ST zone order, with one result slot per zone."""

    grid_size: int
    distance_mm: tuple[int, ...]
    target_status: tuple[int, ...]
    target_count: tuple[int, ...]


def _ranging_frame(
    data: tuple[tuple[int, ...], tuple[int, ...], tuple[int, ...]],
) -> RangingFrame:
    distance_mm, target_status, target_count = data
    return RangingFrame(
        isqrt(len(distance_mm)), distance_mm, target_status, target_count
    )


class VL53L8CX:
    """A ranging session on a Linux I2C adapter or SPI device."""

    _default_bus: ClassVar[I2C | SPI] = I2C()

    def __init__(self, *, _session: _native.Sensor) -> None:
        self._session = _session

    @classmethod
    def _bus_args(cls, bus: I2C | SPI | None) -> tuple[Literal["i2c", "spi"], int]:
        bus = cls._default_bus if bus is None else bus
        if isinstance(bus, I2C):
            return "i2c", bus.address
        if isinstance(bus, SPI):
            return "spi", bus.speed_hz
        raise TypeError("bus must be an I2C or SPI configuration")

    @classmethod
    def open(cls, device: str | PathLike[str], *, bus: I2C | SPI | None = None) -> Self:
        """Open the device, verify its identity, and load the sensor firmware.

        Args:
            device: Linux I2C adapter or spidev device path.
            bus: I2C or SPI settings. None uses the class default, I2C().

        Returns:
            An initialized session with ranging stopped.

        Raises:
            ValueError: The I2C address or SPI clock speed is out of range.
            OSError: Opening, detecting, or initializing the sensor failed.
        """
        return cls(_session=_native.open(device, *cls._bus_args(bus)))

    @classmethod
    def probe(
        cls, device: str | PathLike[str], *, bus: I2C | SPI | None = None
    ) -> bool:
        """Check the sensor identity without loading firmware.

        This method closes the device before returning. Probe while no other
        session is using the sensor.

        Args:
            device: Linux I2C adapter or spidev device path.
            bus: I2C or SPI settings. None uses the class default, I2C().

        Returns:
            True if the IDs match the VL53L8CX, or False if they differ.

        Raises:
            ValueError: The I2C address or SPI clock speed is out of range.
            OSError: The device could not be opened, read, or closed.
        """
        return _native.probe(device, *cls._bus_args(bus))

    @property
    def closed(self) -> bool:
        """Whether the Linux device has been closed."""
        return self._session.closed

    def start(self, *, grid_size: int = 4, frequency_hz: int = 5) -> None:
        """Start ranging at the requested resolution and rate.

        Call stop() before changing settings or starting again.

        Args:
            grid_size: Zones per side, either 4 for 4x4 or 8 for 8x8.
            frequency_hz: Ranging rate in Hz. Use 1 to 60 for a 4x4 grid
                or 1 to 15 for an 8x8 grid.

        Raises:
            ValueError: The grid size or frequency is unsupported.
            RuntimeError: The sensor is closed or the previous session needs
                to be stopped.
            OSError: The sensor could not be configured or started.
        """
        grid_size = index(grid_size)
        if grid_size not in (4, 8):
            raise ValueError("grid_size must be 4 or 8")
        self._session.start(grid_size * grid_size, frequency_hz)

    def read(self, *, timeout: float = 1.0) -> RangingFrame:
        """Wait for the next ranging frame.

        Args:
            timeout: Polling time in seconds. Must be finite and nonnegative.
                Zero makes one attempt. Waiting for the session lock or
                completing a bus transaction can outlast the deadline.

        Returns:
            The next available frame in ST zone order.

        Raises:
            TimeoutError: Polling reached its deadline without returning a frame.
            ValueError: The timeout is negative or nonfinite.
            RuntimeError: The sensor is closed, ranging is inactive, or the
                ranging session changed while waiting.
            OSError: A device error occurred during polling or frame transfer.
        """
        return _ranging_frame(self._session.read(timeout))

    def try_read(self) -> RangingFrame | None:
        """Make one attempt and return None if a frame is not ready."""
        data = self._session.try_read()
        if data is None:
            return None
        return _ranging_frame(data)

    def stop(self) -> None:
        """Stop ranging while keeping the sensor open."""
        self._session.stop()

    def close(self) -> None:
        """Stop any active ranging session and close the device."""
        self._session.close()

    def __enter__(self) -> Self:
        if self.closed:
            raise RuntimeError("sensor is closed")
        return self

    def __exit__(
        self,
        exc_type: type[BaseException] | None,
        exc_value: BaseException | None,
        traceback: TracebackType | None,
    ) -> None:
        try:
            self.close()
        except OSError as cleanup_error:
            if exc_value is None:
                raise
            exc_value.add_note(f"VL53L8CX cleanup failed: {cleanup_error}")
