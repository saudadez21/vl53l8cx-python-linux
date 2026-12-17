"""Verify a temporary VL53L8CX I2C address and restore the original address."""

import argparse

from vl53l8cx import I2C, VL53L8CX


def verify_address(device: str, bus: I2C) -> None:
    if not VL53L8CX.probe(device, bus=bus):
        raise RuntimeError(f"No matching sensor at {bus.address:#04x}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", help="Linux I2C device path, such as /dev/i2c-7")
    parser.add_argument(
        "--address",
        type=lambda value: int(value, 0),
        default=I2C().address,
        help="Current 7-bit I2C address (default: %(default)#04x)",
    )
    parser.add_argument(
        "--test-address",
        type=lambda value: int(value, 0),
        required=True,
        help="Unused 7-bit I2C address to test (0x08 to 0x77)",
    )
    args = parser.parse_args()
    if not 0x08 <= args.test_address <= 0x77 or args.test_address == args.address:
        parser.error("--test-address must be distinct from --address and in 0x08..0x77")

    original = I2C(address=args.address)
    temporary = I2C(address=args.test_address)
    try:
        with VL53L8CX.open(args.device, bus=original) as sensor:
            try:
                sensor.set_i2c_address(temporary.address)
                verify_address(args.device, temporary)
            finally:
                if not sensor.closed:
                    sensor.set_i2c_address(original.address)

        verify_address(args.device, original)
    except (OSError, RuntimeError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")

    print(f"Verified {temporary.address:#04x} and restored {original.address:#04x}")


if __name__ == "__main__":
    main()
