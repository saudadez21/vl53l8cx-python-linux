"""Read one VL53L8CX distance frame on a Linux I2C adapter."""

import argparse

from vl53l8cx import VL53L8CX


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", help="Linux I2C device path, such as /dev/i2c-7")
    parser.add_argument("--resolution", type=int, choices=(16, 64), default=16)
    args = parser.parse_args()

    try:
        with VL53L8CX(args.device) as sensor:
            sensor.start(resolution=args.resolution)
            frame = sensor.read()
    except (OSError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")

    zones = zip(frame.distance_mm, frame.target_status, frame.target_count, strict=True)
    for zone, (distance, status, count) in enumerate(zones):
        print(f"zone {zone:2}: {distance:4} mm  status={status:3}  targets={count}")


if __name__ == "__main__":
    main()
