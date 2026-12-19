# Cubie A7S with a Pololu #3419 carrier

This example uses TWI7 for I2C and SPI1 CS0 for SPI.
[Polling tests on this setup](../validation.md#polling-throughput) recorded
intermittent read errors on SPI and none on I2C.

## Power and wiring

**Power off the board and sensor before wiring.** Remove the protective
liner from the sensor if present. The [Pololu #3419](https://www.pololu.com/product/3419)
draws about 100 mA during ranging and can peak at 150 mA. Use 3.3 V for
`VIN` so the carrier's signal levels match the A7S.

Pin numbers refer to the [30-pin GPIO header](https://docs.radxa.com/en/cubie/a7s/hardware-use/hardware-info#30-pin-gpio-header)
(item 8 in [Radxa's board overview](https://docs.radxa.com/en/cubie/a7s/hardware-use/hardware-info#interface-overview)).

| Carrier pin | I2C connection                               | SPI connection           |
| ----------- | -------------------------------------------- | ------------------------ |
| `VIN`       | Pin 1 or 17 (3.3 V)                          | Pin 1 or 17 (3.3 V)      |
| `GND`       | Any GND pin, e.g. pin 6                      | Any GND pin, e.g. pin 6  |
| `SPI/I2C`   | Connect to the adjacent `GND` on the carrier | Leave open               |
| `SDA/MOSI`  | Pin 3 (PJ23, TWI7 SDA)                       | Pin 19 (PD12, SPI1 MOSI) |
| `SCL/MCLK`  | Pin 5 (PJ22, TWI7 SCL)                       | Pin 23 (PD11, SPI1 CLK)  |
| `MISO`      | Leave open                                   | Pin 21 (PD13, SPI1 MISO) |
| `CS`        | Leave open                                   | Pin 24 (PD10, SPI1 CS0)  |

Pololu recommends keeping communication wires under 8 cm. Basic ranging
works with `INT`, `SYNC`, and `LP` left open.

## Enable the interface

Power on the A7S and run [Radxa Rsetup](https://docs.radxa.com/en/cubie/a7s/system-config/rsetup#overlays).

```sh
sudo rsetup
```

The following options under **Overlays > Manage overlays** match the
wiring above. Apply any changes and reboot.

| Interface | Rsetup option         | Device on the tested system |
| --------- | --------------------- | --------------------------- |
| I2C       | Enable TWI7           | `/dev/i2c-7`                |
| SPI       | Enable spidev on SPI1 | `/dev/spidev1.0`            |

After reboot, [check device access](../hardware.md#check-device-access),
[install the driver](../../README.md#installation),
and [test the connection](../../README.md#check-the-connection).

## Auxiliary GPIO on the 30-pin header

The [GPIO examples](../gpio.md) and
[hardware tests](../validation.md#optional-gpio-hardware-tests) use these
offsets on `/dev/gpiochip0`.

| Carrier pin | A7S pin | SoC line | GPIO offset | Use |
| ----------- | ------: | -------- | ----------: | --- |
| `INT`       |      11 | PB1      |          33 | Frame-ready input to the host (I2C or SPI) |
| `SYNC`      |      12 | PB5      |          37 | Trigger output from the host (I2C or SPI) |
| `LP`        |      16 | PJ24     |         312 | I2C enable output from the host. Keep high or released for normal I2C |
