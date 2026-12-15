# vl53l8cx-python-linux

Linux driver for the ST VL53L8CX multizone time-of-flight sensor. The driver
detects sensors and reads 4x4 or 8x8 distance frames over I2C or SPI.

## Requirements and support

The package targets little-endian Linux with CPython 3.13 or newer. Ranging
requires a VL53L8CX carrier and access to its I2C adapter or `spidev` device.
[Wiring and device permissions](docs/hardware.md)

## Installation

A source build requires a C compiler, CPython development headers, and Linux
userspace headers. The commands install the package in `.venv`.

```sh
python3 -m venv .venv
. .venv/bin/activate
python -m pip install .
```

## Read a distance frame

The example uses the Cubie A7S TWI7 adapter. The commented configuration
selects SPI1 chip select 0.

```python
from vl53l8cx import I2C, SPI, VL53L8CX

device, bus = "/dev/i2c-7", I2C()
# SPI1 chip select 0
# device, bus = "/dev/spidev1.0", SPI()

with VL53L8CX.open(device, bus=bus) as sensor:
    sensor.start()
    frame = sensor.read()
    print(frame.distance_mm)
    print(frame.target_status)
```

The session reads one 4x4 frame and closes the device on exit.
`VL53L8CX.probe()` checks the connection with the same device and bus settings.
[Ranging settings, timeouts, and results](docs/ranging.md)

## Documentation

- [Hardware setup](docs/hardware.md) covers Linux I2C and SPI configuration,
  device permissions, and troubleshooting.
- [Cubie A7S wiring and validation](docs/hardware/cubie-a7s.md) covers the
  Pololu #3419 carrier and the board's I2C and SPI test results.
- [Documentation index](docs/README.md) includes the development guides.

## Contributing

[Development setup, tests, and documentation guidelines](docs/packaging.md)

## License

Project code is available under the [MIT License](LICENSE). The bundled
ST driver is available under the [ST Clear BSD license](vendor/STSW-IMG040/LICENSE-SLA0103.txt).
