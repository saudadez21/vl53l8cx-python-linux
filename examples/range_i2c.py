"""Read one VL53L8CX distance frame on a Linux I2C adapter."""

import argparse

from vl53l8cx import I2C, VL53L8CX, RangingConfig, RangingMode


def main() -> None:
    defaults = RangingConfig()
    modes = {mode.name.lower(): mode for mode in RangingMode}
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", help="Linux I2C device path, such as /dev/i2c-7")
    parser.add_argument(
        "--grid-size", type=int, choices=(4, 8), default=defaults.grid_size
    )
    parser.add_argument("--frequency-hz", type=int, default=defaults.frequency_hz)
    parser.add_argument("--mode", choices=modes, default=defaults.mode.name.lower())
    parser.add_argument(
        "--integration-time-ms", type=int, help="Integration time in autonomous mode"
    )
    parser.add_argument(
        "--address",
        type=lambda value: int(value, 0),
        default=I2C().address,
        help="7-bit I2C address (default: %(default)#04x)",
    )
    args = parser.parse_args()
    config = RangingConfig(
        grid_size=args.grid_size,
        frequency_hz=args.frequency_hz,
        mode=modes[args.mode],
        integration_time_ms=args.integration_time_ms,
    )

    try:
        with VL53L8CX.open(args.device, bus=I2C(address=args.address)) as sensor:
            sensor.start(config)
            frame = sensor.read()
    except (OSError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")

    zones = zip(frame.distance_mm, frame.target_status, frame.target_count, strict=True)
    for zone, (distance, status, count) in enumerate(zones):
        print(f"zone {zone:2}: {distance:4} mm  status={status:3}  targets={count}")


if __name__ == "__main__":
    main()
