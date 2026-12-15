# Linux hardware setup

The driver requires a Linux I2C adapter or SPI device exposed to userspace.
Wiring depends on the board pinout and the carrier's electrical specifications.

For the Cubie A7S and Pololu #3419, see the [board wiring guide](hardware/cubie-a7s.md).

Turn off the board and sensor supplies before wiring. Verify the carrier's
input voltage, current requirements, and host-side logic levels. Set the
interface and unused pins according to the carrier documentation. Connect
the board and carrier grounds. I2C requires bus pull-ups to a compatible
logic voltage.

## I2C

Enable the header's I2C controller through board configuration or Device Tree.
The `i2c-dev` driver exposes `/dev/i2c-*`. If the driver is a module, load it
with `sudo modprobe i2c-dev`.

Connect SDA and SCL and select I2C mode on the carrier. The default Linux
7-bit address is `0x29`, corresponding to the ST write address byte `0x52`.
Match the header's adapter using the board documentation and `i2cdetect -l`.
[Linux I2C userspace interface](https://docs.kernel.org/i2c/dev-interface.html)
and [ST VL53L8CX datasheet](https://www.st.com/resource/en/datasheet/vl53l8cx.pdf)

```sh
i2cdetect -l
ls -l /dev/i2c-*
```

`i2cdetect -l` lists adapters without scanning addresses. The command is
provided by the `i2c-tools` package on Debian-based systems.

### Detect a VL53L8CX

With I2C wired and the adapter accessible, use
`VL53L8CX.probe(device, bus=I2C(address=0x29))` or the command-line example.
[Device access](#check-device-access) · [I2C probe example](../examples/probe_i2c.py)

```sh
python examples/probe_i2c.py /dev/i2c-7 --address 0x29
```

## SPI

SPI requires an enabled controller and a `spidev` device for the connected
chip select. Enable both through the board's configuration tool or Device Tree.
Connect SCLK, MOSI, MISO, and CS and select SPI mode on the carrier.
The VL53L8CX uses SPI mode 3, active-low CS, and a clock of up to 3 MHz.
[Linux SPI userspace interface](https://docs.kernel.org/spi/spidev.html)
and [ST VL53L8CX datasheet](https://www.st.com/resource/en/datasheet/vl53l8cx.pdf)

```sh
ls -l /dev/spidev*
```

The device name reflects the enabled controller and chip select. In
`/dev/spidevB.C`, `B` is the SPI bus and `C` is the chip-select number.

### Detect over SPI

With SPI wired and the device accessible, use
`VL53L8CX.probe(device, bus=SPI(speed_hz=2_000_000))` or the command-line example.
[Device access](#check-device-access) · [SPI probe example](../examples/probe_spi.py)

```sh
python examples/probe_spi.py /dev/spidev1.0
```

Use the board's SPI device path for both detection and ranging.
[SPI ranging](ranging.md#open-over-spi)

## Probe results

Both buses return `True` when the IDs match and `False` when the returned
IDs differ. Opening, configuring, or transferring on the device can raise
`OSError`. Invalid connection settings raise `ValueError` or `TypeError`.

Each probe temporarily changes the sensor's register page and closes its
own descriptor. Run it before opening a ranging session or after closing
it. Coordinate access with other threads and processes that use the same
physical sensor.

## Check device access

Run these checks under the account that runs Python. Set `device` to the
I2C or SPI device node.

```sh
device=/dev/i2c-1  # Replace with your device path.
ls -l "$device"
id -nG
if [ -c "$device" ] && [ -r "$device" ] && [ -w "$device" ]; then
    printf '%s is readable and writable\n' "$device"
fi
```

Group-based access requires membership in the device group shown by `ls -l`.
Group changes take effect at the next login. If the `i2c` group has read and
write access, use `sudo usermod -aG i2c "$(id -un)"`.
For a device without an access group, use the distribution's udev guidance.

Standard I2C transfers require `I2C` marked `yes` in the capability report.
Replace `1` with the adapter number.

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

Verify communication before starting a ranging session.
[I2C probe](#detect-a-vl53l8cx) · [SPI probe](#detect-over-spi) · [Ranging](ranging.md)
