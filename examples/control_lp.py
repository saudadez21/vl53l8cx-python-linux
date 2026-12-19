"""Toggle the VL53L8CX LP line and print the second frame over I2C."""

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
            sensor.read()  # Skip the first frame.
            frame = sensor.read()
    except (OSError, RuntimeError, ValueError) as exc:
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
