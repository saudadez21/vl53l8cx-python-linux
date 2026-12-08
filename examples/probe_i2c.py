"""Detect a VL53L8CX connected to a Linux I2C adapter."""

import argparse

from vl53l8cx import probe_i2c


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", help="Linux I2C device path, such as /dev/i2c-7")
    parser.add_argument(
        "--address",
        type=lambda value: int(value, 0),
        default=0x29,
        help="7-bit I2C address (default: 0x29)",
    )
    args = parser.parse_args()

    try:
        detected = probe_i2c(args.device, address=args.address)
    except (OSError, ValueError) as exc:
        parser.exit(2, f"{exc}\n")

    if detected:
        print("VL53L8CX detected")
        return 0

    print("Device and revision IDs do not match the VL53L8CX")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
