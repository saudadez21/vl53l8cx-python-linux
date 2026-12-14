# Linux hardware setup

Use a Linux board that exposes an I2C adapter or an SPI device to userspace.
Use the pinout for your Linux board and the electrical specifications for
your exact VL53L8CX carrier.

For the Cubie A7S and Pololu #3419, see the [board wiring guide](hardware/cubie-a7s.md).

Before wiring, turn off the board and sensor supplies. Verify the carrier's
input voltage, current requirements, and host-side logic levels. Check how
the carrier selects I2C or SPI, and follow its instructions for unused pins.
Connect the board and carrier grounds. For I2C, check that the bus pull-ups
are present and tied to a compatible logic voltage.

## I2C

Enable the I2C controller that serves the header pins using your board's
configuration tool or Device Tree. The Linux `i2c-dev` driver provides
`/dev/i2c-*`. If the controller is enabled and the driver is available as a
module, load it with `sudo modprobe i2c-dev`.

Connect SDA and SCL and select I2C mode on the carrier. The default Linux
7-bit address is `0x29`. ST lists the corresponding write address byte
as `0x52`. Identify the header's adapter using your board documentation and
the adapter list.
[Linux I2C userspace interface](https://docs.kernel.org/i2c/dev-interface.html)
and [ST VL53L8CX datasheet](https://www.st.com/resource/en/datasheet/vl53l8cx.pdf)

```sh
i2cdetect -l
ls -l /dev/i2c-*
```

`i2cdetect -l` lists adapters without scanning addresses. The command is
provided by the `i2c-tools` package on Debian-based systems.

### Detect a VL53L8CX

After wiring and [checking device access](#check-device-access), call
`VL53L8CX.probe(device, bus=I2C(address=0x29))` or run the
[command-line example](../examples/probe_i2c.py).

```sh
python examples/probe_i2c.py /dev/i2c-7 --address 0x29
```

## SPI

Enable the SPI controller and a `spidev` device on the chip select you wired,
using the board's configuration tool or Device Tree. Connect SCLK, MOSI,
MISO, and CS and select SPI mode on the carrier. The VL53L8CX uses SPI
mode 3, active-low CS, and a clock of up to 3 MHz.
[Linux SPI userspace interface](https://docs.kernel.org/spi/spidev.html)
and [ST VL53L8CX datasheet](https://www.st.com/resource/en/datasheet/vl53l8cx.pdf)

```sh
ls -l /dev/spidev*
```

Check the device name against the enabled controller and chip select. In
`/dev/spidevB.C`, `B` is the SPI bus and `C` is the chip-select number.

### Detect over SPI

After wiring and [checking device access](#check-device-access), use
`VL53L8CX.probe(device, bus=SPI(speed_hz=2_000_000))` or run the
[command-line example](../examples/probe_spi.py).

```sh
python examples/probe_spi.py /dev/spidev1.0
```

Replace the device path with the path for your board, then follow the
[SPI ranging guide](ranging.md#open-over-spi).

## Probe results

Both buses return `True` when the IDs match and `False` when the returned
IDs differ. Opening, configuring, or transferring on the device can raise
`OSError`. Invalid connection settings raise `ValueError` or `TypeError`.

Each probe temporarily changes the sensor's register page and closes its
own descriptor. Run it before opening a ranging session or after closing
it. Coordinate access with other threads and processes that use the same
physical sensor.

## Check device access

Run these commands as the user who will run Python. Set `device` to the
node for your board and interface.

```sh
device=/dev/i2c-1  # Replace with your device path.
ls -l "$device"
id -nG
if [ -c "$device" ] && [ -r "$device" ] && [ -w "$device" ]; then
    printf '%s is readable and writable\n' "$device"
fi
```

If your distribution grants read and write access through a device group,
add your account to the group shown by `ls -l` and start a new login session.
For example, when the device belongs to the `i2c` group and the group has
read and write access, use `sudo usermod -aG i2c "$(id -un)"`. If the device
has no access group, follow your distribution's udev guidance for granting
access to that device.

For I2C, check that the adapter supports plain I2C transfers. Replace `1`
with the adapter number and look for `I2C` marked `yes` in the output.

```sh
i2cdetect -F 1
```

## Troubleshooting

### The device node is missing

Confirm the board's controller, pin multiplexing, and overlay settings.
For I2C, also check that `i2c-dev` is available. For SPI, check that
`spidev` is bound to the selected chip select.

### The device node is present but access fails

Check the owner, group permissions, and the account's group membership
in the current login.

### The sensor does not respond over I2C

Verify power, common ground, interface selection, SDA/SCL routing,
pull-ups, and the 7-bit address. Other sensors on the same bus need
distinct addresses.

### The sensor does not return the expected IDs over SPI

Verify power, common ground, interface selection, MOSI/MISO routing,
the selected CS line, and clock speed.

Use the [I2C probe](#detect-a-vl53l8cx) or [SPI probe](#detect-over-spi) to
verify that the sensor responds, then follow the [ranging guide](ranging.md).
