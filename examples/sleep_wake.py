"""Read VL53L8CX distances before and after sleep over I2C or SPI."""

import argparse
import time

from vl53l8cx import I2C, SPI, VL53L8CX, RangingConfig


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", help="Linux I2C adapter or spidev device path")
    parser.add_argument("--bus", choices=("i2c", "spi"), required=True)
    parser.add_argument("--grid-size", type=int, choices=(4, 8), default=4)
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
    config = RangingConfig(grid_size=args.grid_size)
    try:
        with VL53L8CX.open(args.device, bus=bus) as sensor:
            sensor.start(config)
            sensor.read()  # Skip the first frame after each start.
            before = sensor.read()
            sensor.stop()

            sensor.sleep()
            time.sleep(1)
            sensor.wake()

            sensor.start(config)
            sensor.read()
            after = sensor.read()
    except (OSError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")

    for label, frame in (("Before sleep", before), ("After wake", after)):
        assert frame.distance_mm is not None
        assert frame.target_status is not None
        zones = zip(frame.distance_mm, frame.target_status, strict=True)
        distances = [mm[0] if status[0] == 5 else None for mm, status in zones]
        print(f"{label} (mm): {distances}")


if __name__ == "__main__":
    main()
