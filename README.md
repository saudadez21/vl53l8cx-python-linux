# vl53l8cx-python-linux

This Python driver reads the ST VL53L8CX time-of-flight sensor over I2C
or SPI on Linux. Each reading (a *frame*) divides the scene into a 4×4 or
8×8 grid and reports a distance in millimeters for each zone with a target.

## Requirements and support

- CPython 3.13 or newer on little-endian Linux
- A VL53L8CX carrier wired to an enabled I2C or SPI port
- For source builds, a C compiler, CPython development headers, and Linux userspace headers

[Linux hardware setup](docs/hardware.md) covers wiring and device access,
with a [Cubie A7S and Pololu #3419 example](docs/hardware/cubie-a7s.md).

## Installation

To build from source on Debian 13, install the prerequisites first.

```sh
sudo apt install git build-essential python3-dev python3-venv
```

Check that `python3 --version` reports 3.13 or newer. If you already have
the source, start in the directory containing `pyproject.toml` and skip
the first two commands.

```sh
git clone https://github.com/saudadez21/vl53l8cx-python-linux.git
cd vl53l8cx-python-linux
python3 -m venv .venv
. .venv/bin/activate
python -m pip install .
```

Run the examples from this directory. In a new terminal, return here and
run `. .venv/bin/activate` again.

## Check the connection

The examples use the device paths from the Cubie A7S setup. Substitute
[the path for your bus](docs/hardware.md) in both commands.

**I2C**

```sh
python examples/probe_i2c.py /dev/i2c-7 && python examples/range_i2c.py /dev/i2c-7
```

**SPI**

```sh
python examples/probe_spi.py /dev/spidev1.0 && python examples/range_spi.py /dev/spidev1.0
```

On success, the probe prints `VL53L8CX detected` and the range script
prints one 4×4 frame (16 lines). This example shows the first four zones.

```text
zone  0:   22 mm  status=255  targets=0
zone  1:  251 mm  status=  5  targets=1
zone  2:  524 mm  status=  6  targets=1
zone  3:  878 mm  status= 13  targets=1
```

Zone 0 has no target (`status=255`), so ignore the reported 22 mm.
Zone 1 has a valid reading of 251 mm (`status=5`). For zones 2 and 3,
see [status codes 6 and 13](docs/ranging.md#interpret-a-frame).

## Read a distance frame

```python
from vl53l8cx import I2C, SPI, VL53L8CX

device, bus = "/dev/i2c-7", I2C()
# device, bus = "/dev/spidev1.0", SPI()  # Use this line instead for SPI

with VL53L8CX.open(device, bus=bus) as sensor:
    sensor.start()
    frame = sensor.read()

for zone, status in enumerate(frame.target_status):
    if status == 5:
        print(f"Zone {zone}: {frame.distance_mm[zone]} mm")
    else:
        print(f"Zone {zone}: status {status}")
```

The default rate is 5 Hz. Each `read()` returns one frame.
[To read more frames](docs/ranging.md#read-repeatedly), call `read()`
again inside the `with` block. Exiting the block stops ranging and
closes the device.

## Documentation

- [Zone map, status codes, repeated reads, and settings](docs/ranging.md)
- [Troubleshooting](docs/hardware.md#troubleshooting)
- [Changing the I2C address](docs/hardware.md#change-the-i2c-address)
- [Optional GPIO lines for interrupts, triggers, and LP control](docs/gpio.md)
- [Documentation index](docs/README.md)

## Contributing

[Development setup, tests, and documentation guidelines](docs/packaging.md)

## License

Project code is available under the [MIT License](LICENSE). The bundled
ST driver is available under the [ST Clear BSD license](vendor/STSW-IMG040/LICENSE-SLA0103.txt).
