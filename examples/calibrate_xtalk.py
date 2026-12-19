"""Save or restore VL53L8CX cover glass calibration and read a distance frame."""

import argparse
from pathlib import Path

from vl53l8cx import I2C, SPI, VL53L8CX


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", help="Linux I2C adapter or spidev device path")
    parser.add_argument("--bus", choices=("i2c", "spi"), required=True)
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
    files = parser.add_mutually_exclusive_group(required=True)
    files.add_argument(
        "--save", type=Path, metavar="FILE", help="Calibrate and save to a new file"
    )
    files.add_argument(
        "--load", type=Path, metavar="FILE", help="Reuse a saved calibration"
    )
    target = parser.add_argument_group(
        "Calibration target (--save)", "The target must fill the field of view."
    )
    target.add_argument("--distance-mm", type=int, help="Known distance (600 to 3000)")
    target.add_argument(
        "--reflectance-percent", type=int, help="Known reflectance (1 to 99)"
    )
    target.add_argument("--samples", type=int, help="Number of samples (1 to 16)")
    args = parser.parse_args()
    settings = (args.distance_mm, args.reflectance_percent, args.samples)
    if args.save:
        if None in settings:
            parser.error(
                "--save requires --distance-mm, --reflectance-percent and --samples"
            )
        if args.save.exists():
            parser.error(f"{args.save} already exists")
    elif any(value is not None for value in settings):
        parser.error("Calibration target options require --save")

    bus = (
        I2C(address=args.address) if args.bus == "i2c" else SPI(speed_hz=args.speed_hz)
    )
    path = args.save or args.load
    try:
        if args.save:
            with VL53L8CX.open(args.device, bus=bus) as sensor:
                sensor.calibrate_xtalk(
                    distance_mm=args.distance_mm,
                    reflectance_percent=args.reflectance_percent,
                    samples=args.samples,
                )
                data = sensor.get_xtalk_calibration()
            with path.open("xb") as output:
                output.write(data)
            print(f"Saved {len(data)} bytes to {path}")

        calibration = path.read_bytes()
        with VL53L8CX.open(args.device, bus=bus) as sensor:
            sensor.set_xtalk_calibration(calibration)
            sensor.start()
            sensor.read()  # Skip the first frame.
            frame = sensor.read()
    except (OSError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")

    assert frame.distance_mm is not None
    assert frame.target_status is not None
    zones = zip(frame.distance_mm, frame.target_status, strict=True)
    distances = [mm[0] if status[0] == 5 else None for mm, status in zones]
    print(f"Distances (mm): {distances}")


if __name__ == "__main__":
    main()
