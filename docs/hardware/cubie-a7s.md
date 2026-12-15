# Cubie A7S with a Pololu #3419 carrier

## Power and wiring

`VIN` uses a regulated 3.3 V supply to match the A7S GPIO logic level.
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

[Radxa 30-pin header](https://docs.radxa.com/en/cubie/a7s/hardware-use/hardware-info#30-pin-gpio-header)

### Auxiliary GPIO on the 30-pin header

The offsets below apply to the tested `/dev/gpiochip0` (`2000000.pinctrl`).
Verify the controller and offsets on the running system. Unused carrier
pins can remain open or connected to host inputs.

| Carrier pin | A7S pin | SoC line | GPIO offset | Use |
| ----------- | ------: | -------- | ----------: | --- |
| `INT`       |      11 | PB1      |          33 | Frame-ready input to the host. I2C or SPI. |
| `SYNC`      |      12 | PB5      |          37 | Trigger output from the host. I2C or SPI. |
| `LP`        |      16 | PJ24     |         312 | I2C enable output from the host. Keep it high or released for normal I2C. |

See [optional GPIO usage](../ranging.md#connect-optional-gpio-lines).

## Enable the interface

Radxa's `rsetup` tool configures the interface overlays.

```sh
sudo rsetup
```

Select the wired interface in **Overlays > Manage overlays**, apply the change,
and reboot. [Radxa Rsetup guide](https://docs.radxa.com/en/cubie/a7s/system-config/rsetup#overlays)

| Interface | Rsetup option         | Overlay                       | Example device   |
| --------- | --------------------- | ----------------------------- | ---------------- |
| I2C       | Enable TWI7           | `sun60iw2p1-twi7.dtbo`        | `/dev/i2c-7`     |
| SPI       | Enable spidev on SPI1 | `sun60iw2p1-spi1-spidev.dtbo` | `/dev/spidev1.0` |

The TWI7 overlay configures 400 kHz. The SPI overlay routes chip select 0.
Pololu recommends SPI leads shorter than 8 cm.
[Pololu SPI wiring guidance](https://www.pololu.com/product/3419)

After reboot, verify the selected device path and permissions before ranging.
[Device access](../hardware.md#check-device-access) · [Ranging](../ranging.md)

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

### Optional GPIO hardware tests

Run from the repository root with the development dependencies installed.
The INT edge test requires `gpiomon` from libgpiod v2.

#### I2C

The I2C tests use INT, SYNC, and LP. Add `VL53L8CX_TEST_I2C_ADDRESS=0x2a` to
the command to include the address tests when `0x2a` is free on the bus.

```sh
VL53L8CX_I2C_DEVICE=/dev/i2c-7 \
VL53L8CX_INT_CHIP=/dev/gpiochip0 VL53L8CX_INT_OFFSET=33 \
VL53L8CX_SYNC_CHIP=/dev/gpiochip0 VL53L8CX_SYNC_OFFSET=37 \
VL53L8CX_LP_CHIP=/dev/gpiochip0 VL53L8CX_LP_OFFSET=312 \
python -m pytest -m hardware tests/hardware/test_hardware.py
```

At 400 kHz, the tests observed an INT falling edge, read 4x4 and 8x8 frames
with INT configured, and received one frame per SYNC pulse at 5 Hz. Driving
LP low disabled I2C communication and driving it high restored ranging. The
sensor ranged at `0x2a` and remained detectable after restoring `0x29`.

#### SPI

The SPI tests use INT and SYNC.

```sh
VL53L8CX_SPI_DEVICE=/dev/spidev1.0 \
VL53L8CX_INT_CHIP=/dev/gpiochip0 VL53L8CX_INT_OFFSET=33 \
VL53L8CX_SYNC_CHIP=/dev/gpiochip0 VL53L8CX_SYNC_OFFSET=37 \
python -m pytest -m hardware tests/hardware/test_hardware.py
```

At 2 MHz, the tests observed an INT falling edge, read 4x4 and 8x8 frames
with INT configured, and received one frame per SYNC pulse at 5 Hz. In a
separate 5 Hz run with both grid sizes, 20 opens and 120 frame reads completed
without timeouts using polling and INT with SYNC.
