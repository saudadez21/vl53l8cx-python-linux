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
    parser.add_argument(
        "--test-address",
        type=lambda value: int(value, 0),
        help="Unused 7-bit I2C address to verify before restoring the original",
    )
    args = parser.parse_args()
    test_address = args.test_address
    if test_address is not None and (
        not 0x08 <= test_address <= 0x77 or test_address == args.address
    ):
        parser.error("--test-address must be distinct from --address and in 0x08..0x77")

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

            if test_address is not None:
                try:
                    sensor.set_i2c_address(test_address)
                    if not VL53L8CX.probe(args.device, bus=I2C(address=test_address)):
                        raise RuntimeError(f"No matching sensor at {test_address:#04x}")
                finally:
                    if not sensor.closed:
                        sensor.set_i2c_address(bus.address)
                print(f"Verified {test_address:#04x} and restored {bus.address:#04x}")

            sensor.start()
            frame = sensor.read()
    except (OSError, RuntimeError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")

    print(frame.distance_mm)


if __name__ == "__main__":
    main()
