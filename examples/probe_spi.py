"""Detect a VL53L8CX wired to a Linux SPI device."""

import argparse

from vl53l8cx import SPI, VL53L8CX


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", help="Linux SPI device path, such as /dev/spidev1.0")
    parser.add_argument(
        "--speed-hz",
        type=int,
        default=SPI().speed_hz,
        help="SPI clock in Hz (default: %(default)s)",
    )
    args = parser.parse_args()

    try:
        detected = VL53L8CX.probe(args.device, bus=SPI(speed_hz=args.speed_hz))
    except (OSError, ValueError) as exc:
        parser.exit(2, f"{exc}\n")

    if detected:
        print("VL53L8CX detected")
        return 0

    print("Device and revision IDs do not match the VL53L8CX")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
