"""Read one VL53L8CX distance frame on a Linux SPI device."""

import argparse

from vl53l8cx import SPI, VL53L8CX, RangingConfig, RangingMode


def main() -> None:
    defaults = RangingConfig()
    modes = {mode.name.lower(): mode for mode in RangingMode}
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", help="Linux SPI device path, such as /dev/spidev1.0")
    parser.add_argument(
        "--grid-size", type=int, choices=(4, 8), default=defaults.grid_size
    )
    parser.add_argument("--frequency-hz", type=int, default=defaults.frequency_hz)
    parser.add_argument("--mode", choices=modes, default=defaults.mode.name.lower())
    parser.add_argument(
        "--integration-time-ms", type=int, help="Integration time in autonomous mode"
    )
    parser.add_argument(
        "--speed-hz",
        type=int,
        default=SPI().speed_hz,
        help="SPI clock in Hz (default: %(default)s)",
    )
    args = parser.parse_args()
    config = RangingConfig(
        grid_size=args.grid_size,
        frequency_hz=args.frequency_hz,
        mode=modes[args.mode],
        integration_time_ms=args.integration_time_ms,
    )

    try:
        with VL53L8CX.open(args.device, bus=SPI(speed_hz=args.speed_hz)) as sensor:
            sensor.start(config)
            frame = sensor.read()
    except (OSError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")

    zones = zip(frame.distance_mm, frame.target_status, frame.target_count, strict=True)
    for zone, (distance, status, count) in enumerate(zones):
        print(f"zone {zone:2}: {distance:4} mm  status={status:3}  targets={count}")


if __name__ == "__main__":
    main()
