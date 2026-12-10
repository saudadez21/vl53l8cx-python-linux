"""Synchronous I2C ranging interface for the VL53L8CX."""

from dataclasses import dataclass
from math import isfinite
from os import PathLike
from time import monotonic, sleep
from types import TracebackType
from typing import Self

from . import _native


@dataclass(frozen=True, slots=True)
class RangingFrame:
    """One frame in ST zone order, with one result slot per zone."""

    resolution: int
    distance_mm: tuple[int, ...]
    target_status: tuple[int, ...]
    target_count: tuple[int, ...]


class VL53L8CX:
    """Open an I2C sensor and load its firmware on construction.

    Use the context manager to stop ranging and close the Linux adapter.
    Keep one owner per physical sensor for the lifetime of the instance.
    If threads share an instance, serialize calls to start, read, stop, and close.
    """

    def __init__(self, device: str | PathLike[str], *, address: int = 0x29) -> None:
        self._sensor = _native.I2CSensor(device, address)

    @property
    def closed(self) -> bool:
        """Whether the Linux adapter has been closed."""
        return self._sensor.closed

    def start(self, *, resolution: int = 16, frequency_hz: int = 5) -> None:
        """Start ranging at the requested zone count and frequency in Hz.

        Resolution is 16 (4x4) or 64 (8x8). The frequency is 1 to 60 Hz
        for 4x4, or 1 to 15 Hz for 8x8. Stop ranging before reconfiguring.
        """
        self._sensor.start(resolution, frequency_hz)

    def read(self, *, timeout: float = 1.0) -> RangingFrame:
        """Poll for a frame up to a timeout in seconds.

        A timeout of zero makes one attempt. Raise TimeoutError when no
        frame is ready by the deadline. A bus operation already in progress
        can outlast the deadline.
        """
        if not isfinite(timeout) or timeout < 0:
            raise ValueError("timeout must be finite and nonnegative")

        deadline = monotonic() + timeout
        while True:
            frame = self._sensor.read_if_ready()
            if frame is not None:
                distance_mm, target_status, target_count = frame
                return RangingFrame(
                    len(distance_mm), distance_mm, target_status, target_count
                )

            remaining = deadline - monotonic()
            if remaining <= 0:
                break
            sleep(min(0.005, remaining))
            if monotonic() >= deadline:
                break

        raise TimeoutError("timed out waiting for a VL53L8CX frame")

    def stop(self) -> None:
        """Stop ranging while keeping the sensor open."""
        self._sensor.stop()

    def close(self) -> None:
        """Stop any active session and close the adapter."""
        self._sensor.close()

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
