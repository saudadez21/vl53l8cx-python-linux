# I2C and SPI ranging

## Start ranging

These examples use the [Cubie A7S device paths](hardware/cubie-a7s.md#enable-the-interface).
Each opens the sensor, checks its ID, and reads one 4×4 frame (16 zones).

| Interface                    | Read one frame                                |
| ---------------------------- | --------------------------------------------- |
| I2C (default address `0x29`) | `python examples/range_i2c.py /dev/i2c-7`     |
| SPI (default clock 2 MHz)    | `python examples/range_spi.py /dev/spidev1.0` |

## Interpret a frame

Each output line describes one zone. In Python, use the same zone number
to look up all three values on the frame returned by `sensor.read()`.

| Example output | Python field             | Meaning                                        |
| -------------- | ------------------------ | ---------------------------------------------- |
| `zone  1`      | Index `1`                | The second zone, counting from zero            |
| `251 mm`       | `frame.distance_mm[1]`   | Distance to the selected target in millimeters |
| `status=  5`   | `frame.target_status[1]` | Whether the distance is reliable               |
| `targets=1`    | `frame.target_count[1]`  | Number of targets detected in this zone        |

Each zone has one distance and status, even when it contains several
targets. By default the sensor selects the strongest return. To select
the nearest target, set [`target_order`](#ranging-configuration) to
`TargetOrder.CLOSEST`.

| Status | How to use the result |
| ------ | --------------------- |
| `5`    | The distance is valid. |
| `6`    | The sensor skipped its wraparound check. This is common on the first frame. Read another frame without restarting. |
| `9`    | A large pulse may combine multiple targets. Treat the distance with less confidence. |
| `13`   | The sensor detected a target but the data is inconsistent. Discard this distance. |
| `255`  | No target. Ignore the distance, regardless of its value. |

Also ignore any zone with `target_count` equal to zero. For the full list
of statuses, see [ST UM3109, Table 4](https://www.st.com/content/st_com/en/technical-documents/UM3109.html).

### Where is zone 0?

The driver keeps ST's zone numbering. To match
[ST UM3109, Figure 3](https://www.st.com/content/st_com/en/technical-documents/UM3109.html),
face the sensor with the receiver (RX) on the left and the emitter (TX)
on the right. The lens flips both axes, so zone 0 covers the **top
right of the scene** in this 4×4 map.

```text
 3   2   1   0
 7   6   5   4
11  10   9   8
15  14  13  12
```

An 8×8 frame follows the same pattern with 64 zones. The map rotates
with the sensor. Move an object across the field of view to check the
orientation of your setup.

## Read repeatedly

With the default settings, open the sensor once and call `read()` for
each new frame. The example prints one list per frame in zone order,
with `None` for readings it skips. Press Ctrl+C to stop.

```python
from vl53l8cx import VL53L8CX

try:
    with VL53L8CX.open("/dev/i2c-7") as sensor:
        sensor.start()
        while True:
            frame = sensor.read()
            distances = [
                mm if status == 5 else None
                for mm, status in zip(frame.distance_mm, frame.target_status)
            ]
            print(distances)
except KeyboardInterrupt:
    pass
```

For SPI, import `SPI` too and use
`VL53L8CX.open("/dev/spidev1.0", bus=SPI())`. The `with` block stops
ranging and closes the device on exit.

By default `read()` polls for one second before raising `TimeoutError`.
A bus transfer already in progress can take longer. Use `read(timeout=2.0)`
to allow more time, for example when sampling at 1 Hz. To check once, use
`try_read()`. It returns `None` if no frame is ready.

## Ranging configuration

For more detail, use an 8×8 grid. For higher frame rates, use 4×4.
This example requests 64 zones at 10 Hz over I2C.

```sh
python examples/range_i2c.py /dev/i2c-7 --grid-size 8 --frequency-hz 10
```

Both scripts accept `--mode` and `--integration-time-ms`. Run either with
`--help` to see the options. In Python, pass a `RangingConfig` to
[`sensor.start()`](../README.md#read-a-distance-frame). Call `stop()`
before starting again with different settings.

```python
from vl53l8cx import SPI, VL53L8CX, RangingConfig, RangingMode, TargetOrder

config = RangingConfig(
    grid_size=8,
    frequency_hz=10,
    mode=RangingMode.CONTINUOUS,
    target_order=TargetOrder.CLOSEST,
)
with VL53L8CX.open("/dev/spidev1.0", bus=SPI()) as sensor:
    sensor.start(config)
    frame = sensor.read()
```

| Setting               | Default                  | Options and limits |
| --------------------- | ------------------------ | ------------------ |
| `grid_size`           | `4`                      | `4` or `8` zones per side |
| `frequency_hz`        | `5`                      | 1 to 60 Hz for 4×4, 1 to 15 Hz for 8×8 |
| `mode`                | `RangingMode.AUTONOMOUS` | `RangingMode.CONTINUOUS` keeps the emitter on throughout ranging |
| `integration_time_ms` | `None`                   | Autonomous only, 2 to 1000 ms per window. `None` uses 10 ms |
| `target_order`        | `TargetOrder.STRONGEST`  | `TargetOrder.CLOSEST` selects the nearest target in each zone |
| `sharpener_percent`   | `None`                   | Glare suppression from 0 to 99 percent. `None` uses the firmware default |
| `external_sync`       | `False`                  | `True` requires autonomous mode and a [SYNC GPIO](gpio.md#trigger-a-frame-with-sync) |

Autonomous mode uses one integration window per 4×4 frame and four per 8×8
frame. If integration and processing exceed the requested frame period, the
sensor lowers the frame rate.
