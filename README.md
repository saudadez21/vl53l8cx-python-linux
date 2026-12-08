# vl53l8cx-python-linux

Python library in development for reading multizone distance measurements
from the ST VL53L8CX time-of-flight sensor on Linux. The driver is planned
to support I2C and SPI.

## Requirements and support

The current package installs on Linux with Python 3.13 or newer. The
hardware setup requires a VL53L8CX sensor board and a Linux board with an
enabled I2C or SPI interface. Linux bus access has been checked on the
initial validation board, the Cubie A7S. Sensor detection and ranging are
pending.

## Installation

From a checkout of this repository, install the development package in a
virtual environment and check that Python can import it.

```sh
python3 -m venv .venv
. .venv/bin/activate
python -m pip install .
python -c "import vl53l8cx"
```

## Documentation

- [Hardware setup](docs/hardware.md) covers Linux I2C and SPI configuration,
  device permissions, and troubleshooting.
- [Cubie A7S wiring](docs/hardware/cubie-a7s.md) covers the Pololu #3419
  VL53L8CX carrier.
- [Documentation index](docs/README.md) includes the development guides.

## Contributing

See the [development guide](docs/packaging.md) for setup, tests,
and documentation expectations for changes.

## License

Project code is available under the [MIT License](LICENSE).
