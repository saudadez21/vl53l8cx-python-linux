"""Trigger two VL53L8CX frames using SYNC and print the second frame."""

import argparse
import time

from vl53l8cx import I2C, SPI, VL53L8CX, GPIOLine, Pins, RangingConfig


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", help="Linux I2C adapter or spidev device path")
    parser.add_argument("--bus", choices=("i2c", "spi"), required=True)
    parser.add_argument("--gpio-chip", required=True, help="GPIO chip for SYNC")
    parser.add_argument(
        "--gpio-offset", required=True, type=int, help="SYNC line offset on that chip"
    )
    parser.add_argument("--grid-size", type=int, choices=(4, 8), default=4)
    parser.add_argument(
        "--address",
        type=lambda value: int(value, 0),
        default=I2C().address,
        help="7-bit I2C address (default: %(default)#04x)",
    )
    parser.add_argument(
        "--speed-hz",
        type=int,
        default=SPI().speed_hz,
        help="SPI clock in Hz (default: %(default)s)",
    )
    args = parser.parse_args()

    bus = (
        I2C(address=args.address) if args.bus == "i2c" else SPI(speed_hz=args.speed_hz)
    )
    pins = Pins(sync=GPIOLine(args.gpio_chip, args.gpio_offset))
    config = RangingConfig(grid_size=args.grid_size, external_sync=True)
    try:
        with VL53L8CX.open(args.device, bus=bus, pins=pins) as sensor:
            sensor.start(config)
            sensor.trigger()
            sensor.read()  # Skip the first frame.
            time.sleep(1 / config.frequency_hz)  # Keep triggers below the ranging rate.
            sensor.trigger()
            frame = sensor.read()
    except (OSError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")

    assert frame.distance_mm is not None
    assert frame.target_status is not None
    for zone in range(frame.grid_size**2):
        status = frame.target_status[zone][0]
        if status == 5:
            print(f"Zone {zone}: {frame.distance_mm[zone][0]} mm")
        else:
            print(f"Zone {zone}: status {status}")


if __name__ == "__main__":
    main()
