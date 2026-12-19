"""Print the VL53L8CX motion intensity for each group over I2C or SPI."""

import argparse
from itertools import batched

from vl53l8cx import I2C, SPI, VL53L8CX, MotionConfig, Output, RangingConfig


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", help="Linux I2C adapter or spidev device path")
    parser.add_argument("--bus", choices=("i2c", "spi"), required=True)
    parser.add_argument("--grid-size", type=int, choices=(4, 8), default=4)
    parser.add_argument(
        "--window-mm",
        type=int,
        nargs=2,
        metavar=("MIN", "MAX"),
        help="Motion detection range in mm (default: 400 1500)",
    )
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
    try:
        motion = None
        if args.window_mm is not None:
            minimum, maximum = args.window_mm
            motion = MotionConfig(min_distance_mm=minimum, max_distance_mm=maximum)
        config = RangingConfig(
            grid_size=args.grid_size, outputs=Output.MOTION, motion=motion
        )
        with VL53L8CX.open(args.device, bus=bus) as sensor:
            sensor.start(config)
            sensor.read()  # Motion compares consecutive frames.
            frame = sensor.read()
    except (OSError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")

    assert frame.motion is not None
    side = frame.grid_size // 4
    print(f"Motion ({side}x{side} zones per group):")
    for row in batched(frame.motion.aggregates, 4, strict=False):
        print(" ".join(f"{value:5}" for value in row))


if __name__ == "__main__":
    main()
