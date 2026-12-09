# vl53l8cx-python-linux

Linux driver for the ST VL53L8CX multizone time-of-flight sensor. The current
development version detects sensors and reads 4x4 or 8x8 distance frames
over I2C. SPI support is planned.

## Requirements and support

The package requires Linux and CPython 3.13 or newer. You need a VL53L8CX
carrier and access to its Linux I2C adapter. The Cubie A7S has been tested
with both resolutions. See the [hardware guide](docs/hardware.md) for
wiring and device permissions.

## Installation

To install from a checkout, have a C compiler, CPython development headers,
and Linux userspace headers available. Install into a virtual environment.

```sh
python3 -m venv .venv
. .venv/bin/activate
python -m pip install .
```

## Read a distance frame

Use the I2C adapter path for your board. This example uses the Cubie A7S
TWI7 adapter and the sensor's default 7-bit address.

```python
from vl53l8cx import VL53L8CX

with VL53L8CX("/dev/i2c-7") as sensor:
    sensor.start()
    frame = sensor.read()
    print(frame.distance_mm)
    print(frame.target_status)
```

The example reads one 4x4 frame and releases the adapter on exit.
See [I2C ranging](docs/ranging.md) for configuration, timeout behavior, and
how to interpret the result.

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

Project code is available under the [MIT License](LICENSE). The bundled
ST driver is available under the [ST Clear BSD license](vendor/STSW-IMG040/LICENSE-SLA0103.txt).
