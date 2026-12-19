# Cubie A7S hardware validation

Tests used a [Cubie A7S with a Pololu #3419](hardware/cubie-a7s.md) running
Debian 13 (aarch64), Radxa Linux 6.6, and CPython 3.13.5.

| Interface | Controller | Clock   | Overlay                       |
| --------- | ---------- | ------- | ----------------------------- |
| I2C       | TWI7       | 400 kHz | `sun60iw2p1-twi7.dtbo`        |
| SPI       | SPI1 CS0   | 2 MHz   | `sun60iw2p1-spi1-spidev.dtbo` |

Both buses passed detection, 4x4 and 8x8 ranging at 5 Hz, and a frame read
after closing and reopening the device.

## Polling throughput

Each run used one target slot per zone and the
[default output fields](ranging.md#select-output-fields).
Measurements lasted 120 seconds after five warm-up frames. The test
counted read errors and continued polling. The delivered rate counts
only frames received by Python.

| Interface | Resolution | Configured rate | Frames received | Delivered frames/s | Read errors |
| --------- | ---------- | --------------: | --------------: | -----------------: | ----------: |
| I2C       | 4x4        |            5 Hz |             611 |               5.09 |           0 |
| I2C       | 4x4        |           15 Hz |           1,795 |              14.96 |           0 |
| I2C       | 4x4        |           30 Hz |           3,484 |              29.03 |           0 |
| I2C       | 4x4        |           45 Hz |           5,366 |              44.71 |           0 |
| I2C       | 4x4        |           60 Hz |           6,794 |              56.61 |           0 |
| I2C       | 8x8        |            5 Hz |             610 |               5.08 |           0 |
| I2C       | 8x8        |           10 Hz |           1,207 |              10.05 |           0 |
| I2C       | 8x8        |           15 Hz |           1,790 |              14.91 |           0 |
| SPI       | 4x4        |            5 Hz |             612 |               5.10 |           1 |
| SPI       | 4x4        |           15 Hz |           1,794 |              14.95 |           5 |
| SPI       | 4x4        |           30 Hz |           3,576 |              29.80 |           8 |
| SPI       | 4x4        |           45 Hz |           5,281 |              44.00 |           1 |
| SPI       | 4x4        |           60 Hz |           6,858 |              57.15 |           9 |
| SPI       | 8x8        |            5 Hz |             611 |               5.08 |           1 |
| SPI       | 8x8        |           10 Hz |           1,207 |              10.05 |           1 |
| SPI       | 8x8        |           15 Hz |           1,789 |              14.90 |           1 |

Every SPI run in the table had at least one read error. The cause is
still unknown.

## Reopening the SPI device

The test opened the SPI device 20 times and read 120 frames in total
without a timeout. It covered both grid sizes at 5 Hz using polling
and INT with SYNC.

## Motion indicator

On I2C and SPI, both grids returned 16 motion groups with one to four
target slots per zone. Separate register reads confirmed the 4x4 and
8x8 [group mappings](ranging.md#motion-indicator) and the change from
a 600 to 1800 mm window back to the default 400 to 1500 mm.

```sh
VL53L8CX_I2C_DEVICE=/dev/i2c-7 python -m pytest -rs -m hardware -k 'motion or select_outputs'
VL53L8CX_SPI_DEVICE=/dev/spidev1.0 python -m pytest -rs -m hardware -k 'motion or select_outputs'
```

## Sleep and wake

I2C and SPI each completed eight sleep and wake cycles with 4x4 and 8x8
grids and one or four target slots per zone. After each wake, the test
read three frames without reloading the firmware.

## Crosstalk calibration

On both I2C and SPI, the restore test exported the default calibration,
reopened the sensor with four target slots, and read back all 776 bytes
unchanged after restoring them. The sensor then ranged at 8x8 and 4x4.

```sh
VL53L8CX_I2C_DEVICE=/dev/i2c-7 python -m pytest -rs -m hardware -k restore_xtalk
VL53L8CX_SPI_DEVICE=/dev/spidev1.0 python -m pytest -rs -m hardware -k restore_xtalk
```

Separate register checks on both buses confirmed the configured crosstalk
margin and VHV repeat count. Calling `start()` without arguments restored
the default margin of 50 kcps per SPAD and disabled periodic compensation.

With a [full-field calibration target](calibration.md#crosstalk-calibration),
set `VL53L8CX_XTALK_DISTANCE_MM` and `VL53L8CX_XTALK_REFLECTANCE_PERCENT`
to its measured distance and known reflectance. Use `-k xtalk` to include
the four-sample calibration test. It also checks triggered ranging when
the [SYNC variables](#optional-gpio-hardware-tests) are set.

## I2C address tests

These tests require the [development setup](packaging.md#development-setup)
and an I2C connection. Set `VL53L8CX_TEST_I2C_ADDRESS` to an
[unused address](hardware.md#change-the-i2c-address) to enable them.
The ranging test runs both directly after the address change and after
a sleep and wake cycle at the temporary address.

```sh
VL53L8CX_I2C_DEVICE=/dev/i2c-7 VL53L8CX_TEST_I2C_ADDRESS=0x2a \
python -m pytest -rs -m hardware -k i2c_address
```

The sensor ranged at `0x2a` and remained detectable after the switch
back to `0x29`.

## Optional GPIO hardware tests

Connect the [auxiliary GPIO lines](hardware/cubie-a7s.md#auxiliary-gpio-on-the-30-pin-header)
and complete the [development setup](packaging.md#development-setup).
Run the commands from the repository root. Pytest skips the INT edge
test if `gpiomon` from libgpiod v2 is unavailable.

Both buses showed INT falling edges and returned 4x4 and 8x8 frames
with INT. With the sensor configured for 5 Hz, each SYNC pulse produced
one frame.

### I2C

The I2C tests use INT, SYNC, and LP.

```sh
VL53L8CX_I2C_DEVICE=/dev/i2c-7 \
VL53L8CX_INT_CHIP=/dev/gpiochip0 VL53L8CX_INT_OFFSET=33 \
VL53L8CX_SYNC_CHIP=/dev/gpiochip0 VL53L8CX_SYNC_OFFSET=37 \
VL53L8CX_LP_CHIP=/dev/gpiochip0 VL53L8CX_LP_OFFSET=312 \
python -m pytest -rs -m hardware tests/hardware/test_hardware.py
```

LP low disabled I2C communication. LP high restored ranging.

### SPI

The SPI tests use INT and SYNC.

```sh
VL53L8CX_SPI_DEVICE=/dev/spidev1.0 \
VL53L8CX_INT_CHIP=/dev/gpiochip0 VL53L8CX_INT_OFFSET=33 \
VL53L8CX_SYNC_CHIP=/dev/gpiochip0 VL53L8CX_SYNC_OFFSET=37 \
python -m pytest -rs -m hardware tests/hardware/test_hardware.py
```
