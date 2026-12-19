# Documentation

## Getting started

1. [Set up I2C or SPI on Linux](hardware.md).
   [Example wiring for the Cubie A7S and Pololu #3419](hardware/cubie-a7s.md)
2. [Install the driver](../README.md#installation).
3. [Detect the sensor and display a distance frame](../README.md#check-the-connection).
4. [Interpret distances, status codes, and zone numbers](ranging.md#interpret-a-frame).
5. [Read a distance frame in Python](../README.md#read-a-distance-frame).

## Using the library

- [Read frames in a loop](ranging.md#read-repeatedly)
- [Read multiple targets per zone](ranging.md#multiple-targets-per-zone)
- [Select output fields](ranging.md#select-output-fields)
- [Measure motion between frames](ranging.md#motion-indicator)
- [Set the grid size, frame rate, and target selection](ranging.md#ranging-configuration)
- [Sleep and wake between measurements](ranging.md#sleep-and-wake)
- [Calibrate cover glass crosstalk and configure temperature compensation](calibration.md)
- [Change the I2C address](hardware.md#change-the-i2c-address)
- [Use optional GPIO lines for INT, SYNC, or LP](gpio.md)
- [Troubleshoot device access and communication](hardware.md#troubleshooting)

## Development

- [Development guide](packaging.md)
- [Cubie A7S test results and GPIO tests](validation.md)
- [Driver architecture](architecture.md)
