# vl53l8cx-python-linux

This Python driver reads the ST VL53L8CX time-of-flight sensor over I2C
or SPI on Linux. Each measurement produces a *frame* containing a 4×4 or
8×8 grid of zones. By default, each zone reports a distance in millimeters,
a target status, and a target count.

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

Choose the command for your interface. Replace both occurrences of the
example device path with [the path for your bus](docs/hardware.md).

**I2C**

```sh
python examples/probe_i2c.py /dev/i2c-7 && python examples/range_i2c.py /dev/i2c-7
```

**SPI**

```sh
python examples/probe_spi.py /dev/spidev1.0 && python examples/range_spi.py /dev/spidev1.0
```

On success, the probe prints `VL53L8CX detected` and the ranging script
prints a 4×4 frame (16 zones). Here is an excerpt from an I2C run.

```text
zone  0:  515 mm  status=  5  targets=1
zone  1:  528 mm  status=  5  targets=1
...
zone 14:   82 mm  status=  5  targets=1
zone 15:   22 mm  status=  4  targets=1
```

Zone 1 reports a valid distance of 528 mm (`status=5`). Zone 15 also
detected a target, but its reading failed a consistency check (`status=4`).
Ignore the reported 22 mm. See [how to interpret a frame](docs/ranging.md#interpret-a-frame).

## Read a distance frame

```python
from vl53l8cx import I2C, SPI, VL53L8CX

device, bus = "/dev/i2c-7", I2C()
# device, bus = "/dev/spidev1.0", SPI()

with VL53L8CX.open(device, bus=bus) as sensor:
    sensor.start()
    sensor.read()  # Skip the first frame.
    frame = sensor.read()

for zone in range(frame.grid_size**2):
    status = frame.target_status[zone][0]
    if status == 5:
        print(f"Zone {zone}: {frame.distance_mm[zone][0]} mm")
    else:
        print(f"Zone {zone}: status {status}")
```

[Why skip the first frame?](docs/ranging.md#why-skip-the-first-frame)

The default rate is 5 Hz. Each `read()` returns one frame with one
target slot per zone. The second index, `[0]`, selects that slot.
[To read more frames](docs/ranging.md#read-repeatedly), call `read()`
again inside the `with` block. Exiting the block stops ranging and
closes the device.

## Documentation

- [Zone map, status codes, repeated reads, and settings](docs/ranging.md)
- [Select output fields](docs/ranging.md#select-output-fields)
- [Troubleshooting](docs/hardware.md#troubleshooting)
- [Changing the I2C address](docs/hardware.md#change-the-i2c-address)
- [Optional GPIO lines for interrupts, triggers, and LP control](docs/gpio.md)
- [Documentation index](docs/README.md)

## Contributing

[Development setup, tests, and documentation guidelines](docs/packaging.md)

## License

Project code is available under the [MIT License](LICENSE). The bundled
ST driver is available under the [ST Clear BSD license](vendor/STSW-IMG040/LICENSE-SLA0103.txt).
