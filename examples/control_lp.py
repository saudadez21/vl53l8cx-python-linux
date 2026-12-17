"""Toggle the VL53L8CX LP line and read one frame over I2C."""

import argparse

from vl53l8cx import I2C, VL53L8CX, GPIOLine, Pins


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", help="Linux I2C device path, such as /dev/i2c-7")
    parser.add_argument(
        "--gpio-chip", required=True, help="Linux GPIO chip device path"
    )
    parser.add_argument("--gpio-offset", type=int, required=True, help="LP line offset")
    parser.add_argument(
        "--address",
        type=lambda value: int(value, 0),
        default=I2C().address,
        help="7-bit I2C address (default: %(default)#04x)",
    )
    args = parser.parse_args()

    bus = I2C(address=args.address)
    pins = Pins(lp=GPIOLine(args.gpio_chip, args.gpio_offset))
    try:
        with VL53L8CX.open(args.device, bus=bus, pins=pins) as sensor:
            try:
                sensor.set_lp(False)
                print("LP driven low")
            finally:
                sensor.set_lp(True)
            print("LP driven high")

            sensor.start()
            frame = sensor.read()
    except (OSError, RuntimeError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")

    print(frame.distance_mm)


if __name__ == "__main__":
    main()
