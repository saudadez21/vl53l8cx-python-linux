# Linux hardware setup

**Power off the board and sensor before wiring.** Check the carrier's
supply voltage, current requirements, and logic levels. The board and
carrier need a common ground.

The available [I2C](#i2c) and [SPI](#spi) ports depend on your board
and which controllers are enabled. See the
[Cubie A7S with a Pololu #3419](hardware/cubie-a7s.md) for one wiring example.

## I2C

Select I2C on the carrier. Connect SDA to SDA and SCL to SCL. Both lines
need pull-ups to a compatible logic voltage. Check whether the carrier or
host already provides them. Power on the board and enable I2C on those
pins in the board settings or Device Tree.

`i2cdetect -l` lists buses without scanning for sensors. On Debian,
install it with `sudo apt install i2c-tools`.

```sh
i2cdetect -l
ls -l /dev/i2c-*
```

Match the controller for your header pins in the board documentation to
an adapter in the list. For example, `i2c-7` means `/dev/i2c-7`. The number
identifies the bus. The sensor's default 7-bit address on that bus is
`0x29`, which the examples use automatically.

If no adapters appear, check that the controller is enabled and that
[Linux i2c-dev](https://docs.kernel.org/i2c/dev-interface.html) is available.
If built as a module, load it with `sudo modprobe i2c-dev`. To check adapter
capabilities, run `i2cdetect -F 7` with your bus number. Look for `I2C`
marked `yes`.

## SPI

Select SPI on the carrier and connect SCLK, MOSI, MISO, and CS. Power on
the board, enable SPI on those pins, and enable
[spidev](https://docs.kernel.org/spi/spidev.html) for the connected chip
select.

```sh
ls -l /dev/spidev*
```

Match the bus and chip select to the wiring. For example, SPI bus 1,
chip select 0 uses `/dev/spidev1.0`. The driver sets mode 3 and defaults to
2 MHz. The [VL53L8CX](https://www.st.com/resource/en/datasheet/vl53l8cx.pdf)
uses active-low CS and supports up to 3 MHz.

## Check device access

Set `device` to your I2C or SPI path. Run this check as the user who will
run Python.

```sh
device=/dev/i2c-7  # For example, use /dev/spidev1.0 for SPI1 CS0
ls -l "$device"
id -nG
if test -c "$device" && test -r "$device" && test -w "$device"; then
    echo "Device accessible"
else
    echo "Check the device path and permissions"
fi
```

If the device exists, compare its group in `ls -l` with your groups from
`id -nG`. If the `i2c` group has read and write access and you need to join
it, run `sudo usermod -aG i2c "$(id -un)"`. Log out and back in, then repeat
the check. For devices without a suitable group, check your distribution's
udev rules.

## Detect the sensor

The commands below use `device` from the access check. Run the probe
from the repository root with the [driver installed](../README.md#installation)
and no other program using the sensor.

| Interface | Command                                  | Python equivalent                   |
| --------- | ---------------------------------------- | ----------------------------------- |
| I2C       | `python examples/probe_i2c.py "$device"` | `VL53L8CX.probe(device, bus=I2C())` |
| SPI       | `python examples/probe_spi.py "$device"` | `VL53L8CX.probe(device, bus=SPI())` |

If the command prints `VL53L8CX detected`, [read a frame](ranging.md).
The probe checks the device and revision IDs without loading firmware.
In Python, `probe()` returns `True` for a match and `False` for different
IDs. Device access and transfer failures raise `OSError`.

## Change the I2C address

Choose an unused 7-bit address from `0x08` to `0x77`. If several sensors
share an address on the same bus, use separate GPIO lines to hold the
other sensors' [LP pins](gpio.md#control-i2c-with-lp) low before opening
the sensor you want to configure. Assign it a unique address before
enabling the next one.

To test a new address, run the [address example](../examples/change_i2c_address.py).
It verifies the sensor ID at `0x2a`, then restores and checks the original
address. Use `--address` if the current address differs from `0x29`.

```sh
python examples/change_i2c_address.py /dev/i2c-7 --test-address 0x2a
```

To keep using `0x2a`, call `set_i2c_address()` with the sensor awake and
ranging stopped.

```python
from vl53l8cx import I2C, VL53L8CX

with VL53L8CX.open("/dev/i2c-7", bus=I2C(address=0x29)) as sensor:
    sensor.set_i2c_address(0x2A)
```

The new address stays in effect after closing the device. To reopen it,
pass `bus=I2C(address=0x2a)` to `VL53L8CX.open()`. A power cycle restores
`0x29`.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| `No module named 'vl53l8cx'` | Return to the repository directory and run `. .venv/bin/activate`. If needed, repeat the [installation](../README.md#installation). |
| `No such file or directory` when opening the device | List the [I2C](#i2c) or [SPI](#spi) devices again. Check the path, controller, pin settings, and driver. |
| `Permission denied` | [Check device access](#check-device-access) in your current login. |
| `request INT GPIO`, `request SYNC GPIO`, or `request LP GPIO` | Check the GPIO chip path, line offset, permissions, and whether another program is using the line. |
| No I2C response | Check power, common ground, interface selection, SDA/SCL, and pull-ups. Use `0x29` for the default address (ST write address byte `0x52`). Each device on the bus needs a unique address. |
| `Device and revision IDs do not match the VL53L8CX` | Check the sensor model and selected bus. For SPI, also check MOSI/MISO, chip select, and clock speed. |
| Probe succeeds but the read times out | Try [the default settings](ranging.md#start-ranging) without external triggers. Check power and wiring during ranging. |
