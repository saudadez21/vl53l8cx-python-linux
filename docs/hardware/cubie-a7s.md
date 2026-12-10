# Cubie A7S with a Pololu #3419 carrier

This guide applies to the Radxa Cubie A7S 30-pin header and the Pololu #3419
VL53L8CX carrier. SPI validation is pending.

## Power and wiring

The carrier accepts 3.2 to 5.5 V at `VIN` and uses that voltage for its
host-side logic. Use a regulated 3.3 V supply to match the A7S GPIO. The carrier
draws about 100 mA during ranging, with peaks up to 150 mA. If you use the A7S
3.3 V rail on pin 1 or 17, verify that it can supply the peak current. With a
separate 3.3 V supply, connect the grounds and keep the two supply outputs
separate. [Radxa A7S product brief, section 4.2](https://dl.radxa.com/cubie/a7s/docs/rad-doc-0183_radxa_cubie_a7s_product_brief__revision_1.4_g5d6462a.pdf#page=6)
and [Pololu #3419 specifications](https://www.pololu.com/product/3419)

Confirm the carrier model and the location of pin 1 on the A7S header. Turn
off the board and carrier supplies before connecting wires or changing the
mode strap.

| Carrier connection | I2C | SPI |
| --- | --- | --- |
| `VIN` | Regulated 3.3 V | Regulated 3.3 V |
| `GND` | A7S pin 6 (GND) | A7S pin 6 (GND) |
| `SPI/I2C` | Connect to adjacent carrier `GND` | Leave open for the onboard pull-up |
| `SDA/MOSI` | A7S pin 3 (PJ23, TWI7 SDA) | A7S pin 19 (PD12, SPI1 MOSI) |
| `SCL/MCLK` | A7S pin 5 (PJ22, TWI7 SCL) | A7S pin 23 (PD11, SPI1 CLK) |
| `MISO` | Leave open | A7S pin 21 (PD13, SPI1 MISO) |
| `CS` | Leave open | A7S pin 24 (PD10, SPI1 CS0) |
| `LP`, `INT`, `SYNC` | Leave open for polling | Leave open for polling |

[Radxa 30-pin header](https://docs.radxa.com/en/cubie/a7s/hardware-use/hardware-info#30-pin-gpio-header)
and [Pololu carrier schematic](https://www.pololu.com/file/0J2031/vl53l8cx-time-of-flight-sensor-schematic.pdf)

## Enable the interface

If the interface is disabled, open Radxa's configuration tool.

```sh
sudo rsetup
```

In **Overlays > Manage overlays**, select the option for the bus you wired,
apply the change, and reboot. [Radxa Rsetup guide](https://docs.radxa.com/en/cubie/a7s/system-config/rsetup#overlays)

| Interface | Rsetup option | Overlay | Example device |
| --- | --- | --- | --- |
| I2C | Enable TWI7 | `sun60iw2p1-twi7.dtbo` | `/dev/i2c-7` |
| SPI | Enable spidev on SPI1 | `sun60iw2p1-spi1-spidev.dtbo` | `/dev/spidev1.0` |

The TWI7 overlay configures 400 kHz. The SPI overlay routes chip select 0.
Keep SPI leads shorter than 8 cm.
[Pololu SPI wiring guidance](https://www.pololu.com/product/3419)

After reboot, [check the device path and permissions](../hardware.md#check-device-access).
Then try [I2C ranging](../ranging.md) with the TWI7 device.

## I2C validation

A Cubie A7S running Debian 13 (aarch64), Radxa's Linux 6.6 kernel, and
CPython 3.13.5 detected a VL53L8CX and read 4x4 and 8x8 frames at 5 Hz. The
test used five-wire I2C wiring, the board's 3.3 V rail, and TWI7 at 400 kHz.

At the highest setting for each resolution, the application polled for 120
seconds after five warm-up frames. Rates measure frames delivered to Python.

| Resolution | Configured rate | Frames received | Host frames/s | Read errors |
| --- | ---: | ---: | ---: | ---: |
| 4x4 | 60 Hz | 6,909 | 57.57 | 0 |
| 8x8 | 15 Hz | 1,794 | 14.95 | 0 |

After each run, context-manager exit released the adapter descriptor. A new
instance opened the sensor and read another frame.
