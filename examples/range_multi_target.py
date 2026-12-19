"""Read multiple VL53L8CX targets per zone over I2C or SPI."""

import argparse

from vl53l8cx import I2C, SPI, VL53L8CX, RangingConfig, TargetOrder


def main() -> None:
    defaults = RangingConfig()
    orders = {order.name.lower(): order for order in TargetOrder}
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", help="Linux I2C adapter or spidev device path")
    parser.add_argument("--bus", choices=("i2c", "spi"), required=True)
    parser.add_argument(
        "--grid-size", type=int, choices=(4, 8), default=defaults.grid_size
    )
    parser.add_argument(
        "--target-slots",
        type=int,
        choices=(1, 2, 3, 4),
        default=2,
        help="Maximum results per zone (default: %(default)s)",
    )
    parser.add_argument(
        "--target-order",
        choices=orders,
        default=defaults.target_order.name.lower(),
        help="Which target the sensor reports first (default: %(default)s)",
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
    config = RangingConfig(
        grid_size=args.grid_size, target_order=orders[args.target_order]
    )
    try:
        with VL53L8CX.open(
            args.device, bus=bus, target_slots=args.target_slots
        ) as sensor:
            sensor.start(config)
            sensor.read()  # Skip the first frame.
            frame = sensor.read()
    except (OSError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")

    assert frame.distance_mm is not None
    assert frame.target_status is not None
    assert frame.target_count is not None
    for zone, count in enumerate(frame.target_count):
        print(f"zone {zone:2}: targets={count}")
        for slot in range(min(count, frame.target_slots)):
            status = frame.target_status[zone][slot]
            if status == 5:
                print(f"  slot {slot}: {frame.distance_mm[zone][slot]} mm")
            else:
                print(f"  slot {slot}: status={status}")


if __name__ == "__main__":
    main()
