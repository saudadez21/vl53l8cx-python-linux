"""Print the second VL53L8CX frame with signal rate and range sigma over I2C or SPI."""

import argparse

from vl53l8cx import I2C, SPI, VL53L8CX, Output, RangingConfig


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
    config = RangingConfig(
        grid_size=args.grid_size,
        outputs=Output.DEFAULT | Output.SIGNAL_PER_SPAD | Output.RANGE_SIGMA,
    )
    try:
        with VL53L8CX.open(args.device, bus=bus) as sensor:
            sensor.start(config)
            sensor.read()  # Skip the first frame.
            frame = sensor.read()
    except (OSError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")

    assert frame.distance_mm is not None
    assert frame.target_status is not None
    assert frame.target_count is not None
    assert frame.signal_per_spad_kcps is not None
    assert frame.range_sigma_mm is not None
    print(f"Silicon temperature: {frame.silicon_temperature_c} C")
    for zone, count in enumerate(frame.target_count):
        if count == 0:
            print(f"zone {zone:2}: targets=0")
            continue
        print(
            f"zone {zone:2}: {frame.distance_mm[zone][0]:4} mm  "
            f"status={frame.target_status[zone][0]:3}  targets={count}  "
            f"signal={frame.signal_per_spad_kcps[zone][0]} kcps/SPAD  "
            f"sigma={frame.range_sigma_mm[zone][0]} mm"
        )


if __name__ == "__main__":
    main()
