# vl53l8cx-python-linux

Linux driver for the ST VL53L8CX multizone time-of-flight sensor. The driver
detects sensors and reads 4x4 or 8x8 distance frames over I2C or SPI.

## Requirements and support

The package targets little-endian Linux with CPython 3.13 or newer. You need a
VL53L8CX carrier and access to its Linux I2C adapter or `spidev` device. See the
[hardware guide](docs/hardware.md) for wiring and device permissions.

## Installation

To install from a checkout, have a C compiler, CPython development headers,
and Linux userspace headers available. Install into a virtual environment.

```sh
python3 -m venv .venv
. .venv/bin/activate
python -m pip install .
```

## Read a distance frame

Choose the device path and bus configuration for your wiring. These examples
use the Cubie A7S TWI7 adapter and SPI1 chip select 0.

```python
from vl53l8cx import I2C, SPI, VL53L8CX

device, bus = "/dev/i2c-7", I2C()
# For SPI wiring, use the following line instead.
# device, bus = "/dev/spidev1.0", SPI()

with VL53L8CX.open(device, bus=bus) as sensor:
    sensor.start()
    frame = sensor.read()
    print(frame.distance_mm)
    print(frame.target_status)
```

The example reads one 4x4 frame and closes the device on exit. Use the same
device and bus configuration with `VL53L8CX.probe()` to check the connection.
See the [ranging guide](docs/ranging.md) for configuration, timeout behavior,
and how to interpret the result.

## Documentation

- [Hardware setup](docs/hardware.md) covers Linux I2C and SPI configuration,
  device permissions, and troubleshooting.
- [Cubie A7S wiring and validation](docs/hardware/cubie-a7s.md) covers the
  Pololu #3419 carrier and the board's I2C and SPI test results.
- [Documentation index](docs/README.md) includes the development guides.

## Contributing

See the [development guide](docs/packaging.md) for setup, tests,
and documentation expectations for changes.

## License

Project code is available under the [MIT License](LICENSE). The bundled
ST driver is available under the [ST Clear BSD license](vendor/STSW-IMG040/LICENSE-SLA0103.txt).
