"""Synchronous ranging interface for the VL53L8CX."""

from dataclasses import dataclass
from enum import IntEnum
from math import isqrt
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
class GPIOLine:
    """A Linux GPIO chip device path and its zero-based line offset."""

    chip: str | PathLike[str]
    offset: int


@dataclass(frozen=True, slots=True)
class Pins:
    """Optional host lines for INT input, SYNC output, and I2C LP control."""

    interrupt: GPIOLine | None = None
    sync: GPIOLine | None = None
    lp: GPIOLine | None = None


class RangingMode(IntEnum):
    """Sensor acquisition mode."""

    AUTONOMOUS = _native.VL53L8CX_RANGING_MODE_AUTONOMOUS
    CONTINUOUS = _native.VL53L8CX_RANGING_MODE_CONTINUOUS


class TargetOrder(IntEnum):
    """Which target to prefer when a zone detects more than one."""

    STRONGEST = _native.VL53L8CX_TARGET_ORDER_STRONGEST
    CLOSEST = _native.VL53L8CX_TARGET_ORDER_CLOSEST


@dataclass(frozen=True, slots=True, kw_only=True)
class RangingConfig:
    """Settings applied at the start of each ranging session.

    Attributes:
        grid_size: Zones per side, either 4 or 8.
        frequency_hz: Requested rate, 1 to 60 Hz for 4x4 or 1 to 15 Hz for 8x8.
        mode: Autonomous or continuous ranging.
        integration_time_ms: Autonomous integration time from 2 to 1000 ms.
            None uses the firmware default of 10 ms in autonomous mode.
        external_sync: Wait for host SYNC pulses in autonomous mode. Requires
            a SYNC line in Pins when opening the sensor.
        target_order: Strongest or closest target first in each zone.
        sharpener_percent: Glare suppression from 0 through 99 percent.
            None uses the firmware default.

    Raises:
        TypeError: The mode or target order has the wrong enum type.
    """

    grid_size: int = 4
    frequency_hz: int = 5
    mode: RangingMode = RangingMode.AUTONOMOUS
    integration_time_ms: int | None = None
    external_sync: bool = False
    target_order: TargetOrder = TargetOrder.STRONGEST
    sharpener_percent: int | None = None

    def __post_init__(self) -> None:
        if not isinstance(self.mode, RangingMode):
            raise TypeError("mode must be a RangingMode")
        if not isinstance(self.target_order, TargetOrder):
            raise TypeError("target_order must be a TargetOrder")


_DEFAULT_RANGING_CONFIG = RangingConfig()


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


def _pin_arg(
    line: GPIOLine | None, name: str
) -> tuple[str | PathLike[str], int] | None:
    if line is None:
        return None
    if not isinstance(line, GPIOLine):
        raise TypeError(f"{name} must be a GPIOLine")
    return line.chip, line.offset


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
    def open(
        cls,
        device: str | PathLike[str],
        *,
        bus: I2C | SPI | None = None,
        pins: Pins | None = None,
    ) -> Self:
        """Open the device, verify its identity, and load the sensor firmware.

        Args:
            device: Linux I2C adapter or spidev device path.
            bus: I2C or SPI settings. None uses the class default, I2C().
            pins: Optional Linux GPIO lines held until the session closes.

        Returns:
            An initialized session with ranging stopped.

        Raises:
            ValueError: The I2C address or SPI clock speed is out of range.
            OSError: Opening the device, requesting a line, or initializing
                the sensor failed.
        """
        bus_args = cls._bus_args(bus)
        if pins is None:
            return cls(_session=_native.open(device, *bus_args))
        if not isinstance(pins, Pins):
            raise TypeError("pins must be a Pins configuration")
        return cls(
            _session=_native.open(
                device,
                *bus_args,
                _pin_arg(pins.interrupt, "interrupt"),
                _pin_arg(pins.sync, "sync"),
                _pin_arg(pins.lp, "lp"),
            )
        )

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

    def start(self, config: RangingConfig = _DEFAULT_RANGING_CONFIG) -> None:
        """Apply the settings and start ranging.

        Call stop() before changing settings or starting again.

        Args:
            config: Ranging settings. Defaults to 4x4 autonomous ranging at 5 Hz.

        Raises:
            TypeError: The config or one of its fields has the wrong type.
            ValueError: A setting or combination of settings is unsupported.
            RuntimeError: The sensor is closed or the previous session needs
                to be stopped.
            OSError: The sensor could not be configured or started.
        """
        if not isinstance(config, RangingConfig):
            raise TypeError("config must be a RangingConfig")
        self._session.start(config)

    def trigger(self) -> None:
        """Pulse the configured SYNC line during a synchronized ranging session."""
        self._session.trigger()

    def set_lp(self, enabled: bool) -> None:
        """Enable or disable I2C communication through the configured LP line.

        Call this while ranging is stopped. True drives LP high and enables
        I2C communication. False drives LP low and disables communication.
        """
        self._session.set_lp(enabled)

    def set_i2c_address(self, address: int) -> None:
        """Change the idle sensor's 7-bit I2C address to 0x08 through 0x77.

        The session uses the new address after success. A programming failure
        closes the session because the sensor's address may have changed.
        """
        self._session.set_i2c_address(address)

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
