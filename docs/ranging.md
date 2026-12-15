# I2C and SPI ranging

The [README ranging example](../README.md#read-a-distance-frame) shows how to
open a session and read one frame over I2C or SPI.
`VL53L8CX.probe()` accepts the same device path and bus settings for an identity
check before opening a session.

## Start ranging

### Open over I2C

I2C sessions use a `/dev/i2c-*` adapter and `I2C(address=...)`. The default
7-bit address is `0x29`.
[I2C setup](hardware.md#i2c) · [CLI example](../examples/range_i2c.py)

### Open over SPI

SPI sessions use a `/dev/spidev*` device and `SPI(speed_hz=...)`. The driver
uses SPI mode 3 and defaults to 2 MHz.
[SPI setup](hardware.md#spi) · [CLI example](../examples/range_spi.py)

### Choose a resolution and rate

`start(grid_size=4, frequency_hz=5)` uses the default settings on either bus.

| Resolution | Zones | Supported frequency setting |
| --- | --- | --- |
| 4x4 | 16 | 1 to 60 Hz |
| 8x8 | 64 | 1 to 15 Hz |

Call `stop()` before changing settings or starting again. A `with` block
closes the session on exit.

## Interpret a frame

`read(timeout=1.0)` raises `TimeoutError` if no frame is ready before the
one-second polling deadline. `try_read()` checks once and returns `None`
if no frame is ready.

Each result tuple has `grid_size ** 2` entries in ST zone order.

| Field | Meaning |
| --- | --- |
| `distance_mm` | Signed distance in millimeters |
| `target_status` | ST status code for the distance |
| `target_count` | Number of targets detected in the zone |

Distance and status describe the strongest return in each zone. Status `5`
indicates a valid range, `6` means the wraparound check was unavailable,
`9` means a valid range with a large pulse, and `255` means no target.
[ST zone orientation and status codes](https://www.st.com/content/st_com/en/technical-documents/UM3109.html)

## Connect optional GPIO lines

`open()` accepts optional GPIO lines through `pins=Pins(...)`. A
`GPIOLine(chip, offset)` specifies a Linux GPIO device path and a line offset.
GPIO access requires the Linux GPIO character device v2 interface. The session
releases the configured lines on close.
The commands use the [Cubie A7S pin assignments](hardware/cubie-a7s.md#auxiliary-gpio-on-the-30-pin-header).

### Wait for a frame with INT

With `Pins(interrupt=...)`, `read()` uses INT falling edges to wait for a
frame on either bus.

**I2C**

```sh
python examples/range_interrupt.py /dev/i2c-7 --bus i2c \
    --gpio-chip /dev/gpiochip0 --gpio-offset 33 --grid-size 8
```

**SPI**

```sh
python examples/range_interrupt.py /dev/spidev1.0 --bus spi \
    --gpio-chip /dev/gpiochip0 --gpio-offset 33 --grid-size 8
```

### Trigger a frame with SYNC

With `Pins(sync=...)`, call `start(external_sync=True)`, then `trigger()` for
each frame. Read the frame before the next pulse and keep the trigger rate
below `frequency_hz`. SYNC can be combined with INT on either bus.

**I2C**

```sh
python examples/range_sync.py /dev/i2c-7 --bus i2c \
    --gpio-chip /dev/gpiochip0 --gpio-offset 37
```

**SPI**

```sh
python examples/range_sync.py /dev/spidev1.0 --bus spi \
    --gpio-chip /dev/gpiochip0 --gpio-offset 37
```

### Gate I2C or change the address

`Pins(lp=...)` is for I2C. While ranging is stopped, `set_lp(False)` disables
communication and `set_lp(True)` restores it.

With ranging stopped and LP enabled, `set_i2c_address()` assigns an unused
7-bit address. On a shared bus, only the intended sensor should respond at the
old address. Use the new address when reopening. A power cycle restores `0x29`.

```sh
python examples/control_lp.py /dev/i2c-7 \
    --gpio-chip /dev/gpiochip0 --gpio-offset 312
```

The address-change example requires `0x2a` to be free. It verifies the
temporary address and restores the original address.

```sh
python examples/control_lp.py /dev/i2c-7 \
    --gpio-chip /dev/gpiochip0 --gpio-offset 312 --test-address 0x2a
```
