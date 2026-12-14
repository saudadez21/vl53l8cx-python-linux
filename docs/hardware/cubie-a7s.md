# Cubie A7S with a Pololu #3419 carrier

## Power and wiring

Use a regulated 3.3 V supply for `VIN` to match the A7S GPIO logic level.
The carrier draws about 100 mA during ranging and can peak at 150 mA.
[Pololu #3419 specifications](https://www.pololu.com/product/3419)

| Carrier pin | I2C connection                  | SPI connection                     | Required or optional |
| ----------- | ------------------------------- | ---------------------------------- | -------------------- |
| `VIN`       | Regulated 3.3 V                 | Same                               | Required             |
| `GND`       | A7S pin 6 (GND)                 | Same                               | Required             |
| `SPI/I2C`   | Strap to adjacent carrier `GND` | Leave open for the onboard pull-up | Required for I2C     |
| `SDA/MOSI`  | A7S pin 3 (PJ23, TWI7 SDA)      | A7S pin 19 (PD12, SPI1 MOSI)       | Required             |
| `SCL/MCLK`  | A7S pin 5 (PJ22, TWI7 SCL)      | A7S pin 23 (PD11, SPI1 CLK)        | Required             |
| `MISO`      | Leave open                      | A7S pin 21 (PD13, SPI1 MISO)       | Required for SPI     |
| `CS`        | Leave open                      | A7S pin 24 (PD10, SPI1 CS0)        | Required for SPI     |
| `INT`       | Leave open                      | Same                               | Optional             |
| `SYNC`      | Leave open                      | Same                               | Optional             |
| `LP`        | Leave open                      | Same                               | Optional             |

[Radxa 30-pin header](https://docs.radxa.com/en/cubie/a7s/hardware-use/hardware-info#30-pin-gpio-header)

## Enable the interface

If the interface is disabled, open Radxa's configuration tool.

```sh
sudo rsetup
```

In **Overlays > Manage overlays**, select the option for the bus you wired,
apply the change, and reboot. [Radxa Rsetup guide](https://docs.radxa.com/en/cubie/a7s/system-config/rsetup#overlays)

| Interface | Rsetup option         | Overlay                       | Example device   |
| --------- | --------------------- | ----------------------------- | ---------------- |
| I2C       | Enable TWI7           | `sun60iw2p1-twi7.dtbo`        | `/dev/i2c-7`     |
| SPI       | Enable spidev on SPI1 | `sun60iw2p1-spi1-spidev.dtbo` | `/dev/spidev1.0` |

The TWI7 overlay configures 400 kHz. The SPI overlay routes chip select 0.
Keep SPI leads shorter than 8 cm.
[Pololu SPI wiring guidance](https://www.pololu.com/product/3419)

After reboot, [check the device path and permissions](../hardware.md#check-device-access).
Then try [ranging](../ranging.md) with the device path for the interface you
wired.

## Hardware validation

Both interfaces passed sensor detection and 5 Hz ranging at 4x4 and 8x8 on
a Cubie A7S running Debian 13 (aarch64), Radxa Linux 6.6, and CPython 3.13.5.
The tests also verified that exiting the context manager during ranging
released the device and that a new session could read another frame.

I2C used five-wire wiring, the board's 3.3 V rail, and `/dev/i2c-7` at 400 kHz.
SPI used six-wire wiring and `/dev/spidev1.0` at 2 MHz.

### Polling throughput

The 120-second runs started after five warm-up frames. The 300-second run
used the default SPI ranging settings and counted frames from the first read.
The table reports frames delivered to Python and errors raised while reading.

| Interface | Resolution | Configured rate | Duration (s) | Frames received | Delivered frames/s | Read errors |
| --------- | ---------- | --------------: | -----------: | --------------: | -----------------: | ----------: |
| I2C       | 4x4        |            5 Hz |          120 |             611 |               5.09 |           0 |
| I2C       | 4x4        |           15 Hz |          120 |           1,795 |              14.96 |           0 |
| I2C       | 4x4        |           30 Hz |          120 |           3,484 |              29.03 |           0 |
| I2C       | 4x4        |           45 Hz |          120 |           5,366 |              44.71 |           0 |
| I2C       | 4x4        |           60 Hz |          120 |           6,794 |              56.61 |           0 |
| I2C       | 8x8        |            5 Hz |          120 |             610 |               5.08 |           0 |
| I2C       | 8x8        |           10 Hz |          120 |           1,207 |              10.05 |           0 |
| I2C       | 8x8        |           15 Hz |          120 |           1,790 |              14.91 |           0 |
| SPI       | 4x4        |            5 Hz |          300 |           1,537 |               5.12 |           0 |
| SPI       | 4x4        |           15 Hz |          120 |           1,794 |              14.95 |           5 |
| SPI       | 4x4        |           30 Hz |          120 |           3,576 |              29.80 |           8 |
| SPI       | 4x4        |           45 Hz |          120 |           5,281 |              44.00 |           1 |
| SPI       | 4x4        |           60 Hz |          120 |           6,858 |              57.15 |           9 |
| SPI       | 8x8        |            5 Hz |          120 |             611 |               5.08 |           1 |
| SPI       | 8x8        |           10 Hz |          120 |           1,207 |              10.05 |           1 |
| SPI       | 8x8        |           15 Hz |          120 |           1,789 |              14.90 |           1 |

> **TODO** Investigate intermittent SPI read errors.
