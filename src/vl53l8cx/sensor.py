"""Synchronous ranging interface for the VL53L8CX."""

from dataclasses import dataclass
from enum import STRICT, IntEnum, IntFlag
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


class Output(IntFlag, boundary=STRICT):
    """Frame fields. Combine flags with the bitwise OR operator."""

    DISTANCE = _native.VL53L8CX_OUTPUT_DISTANCE
    TARGET_STATUS = _native.VL53L8CX_OUTPUT_TARGET_STATUS
    TARGET_COUNT = _native.VL53L8CX_OUTPUT_TARGET_COUNT
    AMBIENT_PER_SPAD = _native.VL53L8CX_OUTPUT_AMBIENT_PER_SPAD
    SPADS_ENABLED = _native.VL53L8CX_OUTPUT_SPADS_ENABLED
    SIGNAL_PER_SPAD = _native.VL53L8CX_OUTPUT_SIGNAL_PER_SPAD
    RANGE_SIGMA = _native.VL53L8CX_OUTPUT_RANGE_SIGMA
    REFLECTANCE = _native.VL53L8CX_OUTPUT_REFLECTANCE
    MOTION = _native.VL53L8CX_OUTPUT_MOTION

    DEFAULT = DISTANCE | TARGET_STATUS | TARGET_COUNT
    ALL = _native.VL53L8CX_OUTPUT_ALL


@dataclass(frozen=True, slots=True, kw_only=True)
class MotionConfig:
    """Motion distance window within 400 to 4000 mm, up to 1500 mm wide."""

    min_distance_mm: int = 400
    max_distance_mm: int = 1500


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
        xtalk_margin_kcps_per_spad: Crosstalk margin from 0 to 10000 kcps
            per SPAD. Defaults to 50.
        vhv_repeat_count: Frames between temperature compensations, up to
            2**32 - 1. Zero disables periodic compensation.
        outputs: Fields to read from the sensor. Defaults to distance, target
            status, and target count.
        motion: Distance window for Output.MOTION. None uses 400 to 1500 mm.

    Raises:
        TypeError: The mode, target order, outputs, or motion config has the
            wrong type.
        ValueError: No fields were selected or motion was configured without
            selecting Output.MOTION.
    """

    grid_size: int = 4
    frequency_hz: int = 5
    mode: RangingMode = RangingMode.AUTONOMOUS
    integration_time_ms: int | None = None
    external_sync: bool = False
    target_order: TargetOrder = TargetOrder.STRONGEST
    sharpener_percent: int | None = None
    xtalk_margin_kcps_per_spad: int = 50
    vhv_repeat_count: int = 0
    outputs: Output = Output.DEFAULT
    motion: MotionConfig | None = None

    def __post_init__(self) -> None:
        if not isinstance(self.mode, RangingMode):
            raise TypeError("mode must be a RangingMode")
        if not isinstance(self.target_order, TargetOrder):
            raise TypeError("target_order must be a TargetOrder")
        if not isinstance(self.outputs, Output):
            raise TypeError("outputs must be an Output")
        if not self.outputs:
            raise ValueError("outputs must select at least one field")
        if self.motion is not None:
            if not isinstance(self.motion, MotionConfig):
                raise TypeError("motion must be a MotionConfig")
            if not self.outputs & Output.MOTION:
                raise ValueError("motion requires Output.MOTION")


_DEFAULT_RANGING_CONFIG = RangingConfig()


@dataclass(frozen=True, slots=True, kw_only=True)
class MotionIndicator:
    """Motion between consecutive frames.

    Attributes:
        aggregates: Motion intensity per group in ST order.
        global_indicator_1: First unscaled firmware indicator.
        global_indicator_2: Second unscaled firmware indicator.
        status: Firmware motion status.
        detected_aggregates: Number of groups reporting motion.
    """

    aggregates: tuple[int, ...]
    global_indicator_1: int
    global_indicator_2: int
    status: int
    detected_aggregates: int


@dataclass(frozen=True, slots=True, kw_only=True)
class RangingFrame:
    """One frame in ST zone order. Unselected fields are None.

    Attributes:
        grid_size: Number of zones per side.
        target_slots: Number of result slots per zone, from 1 through 4.
        silicon_temperature_c: Sensor temperature in degrees Celsius.
        distance_mm: Distance in millimeters by zone and slot.
        target_status: ST status code by zone and slot.
        target_count: Number of detected targets by zone.
        ambient_per_spad_kcps: Ambient rate in kcps per SPAD by zone.
        spads_enabled: Enabled SPAD count reported by the ULD by zone.
        signal_per_spad_kcps: Signal rate in kcps per SPAD by zone and slot.
        range_sigma_mm: Distance standard deviation in mm by zone and slot.
        reflectance_percent: Estimated reflectance by zone and slot.
        motion: Group intensities and global motion indicators.
    """

    grid_size: int
    target_slots: int
    silicon_temperature_c: int
    distance_mm: tuple[tuple[int, ...], ...] | None = None
    target_status: tuple[tuple[int, ...], ...] | None = None
    target_count: tuple[int, ...] | None = None
    ambient_per_spad_kcps: tuple[int, ...] | None = None
    spads_enabled: tuple[int, ...] | None = None
    signal_per_spad_kcps: tuple[tuple[int, ...], ...] | None = None
    range_sigma_mm: tuple[tuple[int, ...], ...] | None = None
    reflectance_percent: tuple[tuple[int, ...], ...] | None = None
    motion: MotionIndicator | None = None


def _frame_from_native(data: dict) -> RangingFrame:
    if "motion" in data:
        data["motion"] = MotionIndicator(**data["motion"])
    return RangingFrame(**data)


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
        target_slots: int = 1,
    ) -> Self:
        """Open the device, verify its identity, and load the sensor firmware.

        Args:
            device: Linux I2C adapter or spidev device path.
            bus: I2C or SPI settings. None uses the class default, I2C().
            pins: Optional Linux GPIO lines held until the session closes.
            target_slots: Result slots per zone (1 to 4). Reopen the device
                to change this setting.

        Returns:
            An initialized session with ranging stopped.

        Raises:
            TypeError: The bus, pins, or slot count has the wrong type.
            ValueError: The I2C address, SPI clock speed, or slot count is
                out of range.
            OSError: Opening the device, requesting a line, or initializing
                the sensor failed.
        """
        bus_args = cls._bus_args(bus)
        if pins is None:
            return cls(_session=_native.open(device, *bus_args, target_slots))
        if not isinstance(pins, Pins):
            raise TypeError("pins must be a Pins configuration")
        return cls(
            _session=_native.open(
                device,
                *bus_args,
                target_slots,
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
            RuntimeError: The sensor is closed, asleep, disabled through LP,
                or the previous session needs to be stopped.
            OSError: The sensor could not be configured or started.
        """
        if not isinstance(config, RangingConfig):
            raise TypeError("config must be a RangingConfig")
        self._session.start(config)

    def trigger(self) -> None:
        """Pulse the configured SYNC line during a synchronized ranging session."""
        self._session.trigger()

    def sleep(self) -> None:
        """Put the stopped sensor to sleep while retaining its firmware.

        The session stays open. Calling sleep() again has no effect.

        Raises:
            RuntimeError: The sensor is closed, ranging, or disabled through LP.
            OSError: The power transition failed and the session was closed.
        """
        self._session.sleep()

    def wake(self) -> None:
        """Wake the sensor and leave it idle until start() is called.

        Calling wake() on an idle, awake sensor has no effect.

        Raises:
            RuntimeError: The sensor is closed, ranging, or disabled through LP.
            OSError: The power transition failed and the session was closed.
        """
        self._session.wake()

    def calibrate_xtalk(
        self, *, distance_mm: int, reflectance_percent: int, samples: int
    ) -> None:
        """Calibrate cover glass crosstalk on the awake, stopped sensor.

        The target must fill the field of view. The calibration applies to
        this session. Export it with get_xtalk_calibration() for later use.

        Args:
            distance_mm: Distance to the target, 600 to 3000 mm.
            reflectance_percent: Known target reflectance, 1 to 99 percent.
            samples: Number of calibration samples, 1 to 16.

        Raises:
            TypeError: A parameter is not an integer.
            ValueError: A parameter is out of range.
            RuntimeError: The sensor is closed, asleep, ranging, or LP is low.
            OSError: Calibration failed and the session was closed.
        """
        self._session.calibrate_xtalk(distance_mm, reflectance_percent, samples)

    def get_xtalk_calibration(self) -> bytes:
        """Read the awake, stopped sensor's 776-byte crosstalk calibration."""
        return self._session.get_xtalk_calibration()

    def set_xtalk_calibration(self, data: bytes) -> None:
        """Restore calibration on the awake, stopped sensor.

        Args:
            data: The 776 bytes returned by get_xtalk_calibration().

        Raises:
            TypeError: The data is not bytes.
            ValueError: The length or calibration block layout is invalid.
            RuntimeError: The sensor is closed, asleep, ranging, or LP is low.
            OSError: The transfer failed and the session was closed.
        """
        self._session.set_xtalk_calibration(data)

    def set_lp(self, enabled: bool) -> None:
        """Enable or disable I2C communication through the configured LP line.

        Call this while awake and stopped. True drives LP high and enables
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
        return _frame_from_native(self._session.read(timeout))

    def try_read(self) -> RangingFrame | None:
        """Make one attempt and return None if a frame is not ready."""
        data = self._session.try_read()
        if data is None:
            return None
        return _frame_from_native(data)

    def stop(self) -> None:
        """Stop ranging while keeping the sensor open."""
        self._session.stop()

    def close(self) -> None:
        """Release the device, stopping active ranging or leaving it asleep."""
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
