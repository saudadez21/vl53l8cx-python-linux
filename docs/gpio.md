# Optional GPIO lines

Use [INT](#wait-for-a-frame-with-int) to wait for new data,
[SYNC](#trigger-a-frame-with-sync) to control when a frame starts, or
[LP](#control-i2c-with-lp) to disable I2C on one sensor.

Power off before wiring.
In the [Cubie A7S setup](hardware/cubie-a7s.md#auxiliary-gpio-on-the-30-pin-header),
INT connects to physical pin 11, which corresponds to offset 33 on
`/dev/gpiochip0`. The paths and offsets depend on your board and wiring.

The Python API reserves each `GPIOLine(chip, offset)` passed to
`open(..., pins=Pins(...))` until close. It requires the Linux GPIO
character device v2 interface.

## Wait for a frame with INT

With `Pins(interrupt=...)`, `read()` waits for a falling edge and also
checks periodically for a frame. To verify the INT signal itself, run the
[GPIO hardware tests](validation.md#optional-gpio-hardware-tests).

**I2C**

```sh
python examples/range_interrupt.py /dev/i2c-7 --bus i2c --gpio-chip /dev/gpiochip0 --gpio-offset 33 --grid-size 8
```

**SPI**

```sh
python examples/range_interrupt.py /dev/spidev1.0 --bus spi --gpio-chip /dev/gpiochip0 --gpio-offset 33 --grid-size 8
```

## Trigger a frame with SYNC

With `Pins(sync=...)` and `RangingConfig(external_sync=True)`, each `trigger()`
requests one frame. Read it before the next pulse and keep the trigger rate
below `frequency_hz`. SYNC also works with INT.

**I2C**

```sh
python examples/range_sync.py /dev/i2c-7 --bus i2c --gpio-chip /dev/gpiochip0 --gpio-offset 37
```

**SPI**

```sh
python examples/range_sync.py /dev/spidev1.0 --bus spi --gpio-chip /dev/gpiochip0 --gpio-offset 37
```

## Control I2C with LP

With ranging stopped and `Pins(lp=...)` configured, `set_lp(False)` disables
I2C communication and `set_lp(True)` restores it. The
[LP example](../examples/control_lp.py) checks that ranging resumes after
LP goes high.

```sh
python examples/control_lp.py /dev/i2c-7 --gpio-chip /dev/gpiochip0 --gpio-offset 312
```
