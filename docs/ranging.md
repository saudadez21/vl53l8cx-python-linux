# I2C and SPI ranging

## Start ranging

These examples use the [Cubie A7S device paths](hardware/cubie-a7s.md#enable-the-interface).
Each command prints one 4×4 frame (16 zones).

| Interface                    | Command                                       |
| ---------------------------- | --------------------------------------------- |
| I2C (default address `0x29`) | `python examples/range_i2c.py /dev/i2c-7`     |
| SPI (default clock 2 MHz)    | `python examples/range_spi.py /dev/spidev1.0` |

Use `--address` to specify the sensor's I2C address or `--speed-hz` to set
the SPI clock in hertz.

### Why skip the first frame?

The first frame after `start()` often contains zones with status `6`.
The sensor has not yet checked for wraparound, which can make a distant
target appear closer than it is.

## Interpret a frame

Each line describes one zone. In a `RangingFrame`, zone values use
`[zone]` and target values use `[zone][slot]`. Each zone has one result
slot (`0`), even when the sensor detects several targets.

| Example output | Python field                | Meaning                                       |
| -------------- | --------------------------- | --------------------------------------------- |
| `zone  1`      | Index `1`                   | The second zone, counting from zero            |
| `528 mm`       | `frame.distance_mm[1][0]`   | Distance to the selected target in millimeters |
| `status=  5`   | `frame.target_status[1][0]` | Whether the distance is reliable               |
| `targets=1`    | `frame.target_count[1]`     | Number of targets detected in this zone        |

By default the sensor selects the strongest return. To select
the nearest target, set [`target_order`](#ranging-configuration) to
`TargetOrder.CLOSEST`.

| Status | How to use the result |
| ------ | --------------------- |
| `4`    | The target failed a consistency check. Discard this distance. |
| `5`    | The distance is valid. |
| `6`    | The sensor skipped its [wraparound check](#why-skip-the-first-frame). [Call `read()` again](#read-repeatedly) without restarting. |
| `9`    | A large pulse may combine multiple targets. Treat the distance with less confidence. |
| `13`   | The sensor detected a target but the data is inconsistent. Discard this distance. |
| `255`  | No target detected (`target_count[zone]` is zero when selected). Ignore the distance. |

For output definitions and the full list of statuses, see
[ST UM3109, Tables 3 and 4](https://www.st.com/content/st_com/en/technical-documents/UM3109.html).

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
            zones = zip(frame.distance_mm, frame.target_status, strict=True)
            distances = [mm[0] if status[0] == 5 else None for mm, status in zones]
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

`range_i2c.py` and `range_spi.py` also accept `--mode`, `--integration-time-ms`,
and `--timeout` (seconds per frame, default 5). Run either with `--help` for
all options.

In Python, pass a `RangingConfig` to `sensor.start()`. Call `stop()` before
starting again with different settings.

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
    sensor.read()  # Skip the first frame.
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
| `outputs`             | `Output.DEFAULT`         | One or more [output fields](#select-output-fields) |

Autonomous mode uses one integration window per 4×4 frame and four per 8×8
frame. If integration and processing exceed the requested frame period, the
sensor lowers the frame rate.

## Select output fields

Set `outputs` in `RangingConfig` to choose which fields to read.
`Output.DEFAULT` selects distance, target status, and target count.
Combine flags with `|` or use `Output.ALL` for all eight fields.

This example adds signal strength and estimated distance noise to the
default fields.

```python
from vl53l8cx import VL53L8CX, Output, RangingConfig

config = RangingConfig(
    outputs=Output.DEFAULT | Output.SIGNAL_PER_SPAD | Output.RANGE_SIGMA,
)
with VL53L8CX.open("/dev/i2c-7") as sensor:
    sensor.start(config)
    sensor.read()  # Skip the first frame.
    frame = sensor.read()

for zone in range(frame.grid_size**2):
    status = frame.target_status[zone][0]
    if status != 5:
        print(f"Zone {zone}: status {status}")
        continue
    distance = frame.distance_mm[zone][0]
    signal = frame.signal_per_spad_kcps[zone][0]
    sigma = frame.range_sigma_mm[zone][0]
    print(f"Zone {zone}: {distance} mm, signal={signal} kcps/SPAD, sigma={sigma} mm")
```

Example output

```text
Zone 0: 512 mm, signal=376 kcps/SPAD, sigma=2 mm
Zone 1: 527 mm, signal=240 kcps/SPAD, sigma=2 mm
```

The [command-line example](../examples/range_outputs.py) prints the chip
temperature and all five fields for each zone.

```sh
python examples/range_outputs.py /dev/i2c-7 --bus i2c
python examples/range_outputs.py /dev/spidev1.0 --bus spi
```

### Output fields and units

Unselected fields are `None`. Every frame includes `grid_size`,
`target_slots` (1), and `silicon_temperature_c` in degrees Celsius.
Selecting fewer fields can reduce the amount of data transferred per frame.

A SPAD is a light detector in the sensor. The unit kcps means thousands
of counts per second.

| Flag | Frame value | Measurement |
| ---- | ----------- | ----------- |
| `Output.DISTANCE` | `distance_mm[zone][slot]` | Distance in mm |
| `Output.TARGET_STATUS` | `target_status[zone][slot]` | [Status code](#interpret-a-frame) used to check whether the distance is valid |
| `Output.TARGET_COUNT` | `target_count[zone]` | Detected targets |
| `Output.AMBIENT_PER_SPAD` | `ambient_per_spad_kcps[zone]` | Background light level in kcps per SPAD |
| `Output.SPADS_ENABLED` | `spads_enabled[zone]` | Raw enabled-SPAD value reported by the ULD |
| `Output.SIGNAL_PER_SPAD` | `signal_per_spad_kcps[zone][slot]` | Strength of the reflected signal in kcps per SPAD |
| `Output.RANGE_SIGMA` | `range_sigma_mm[zone][slot]` | Estimated distance uncertainty in mm. Lower values indicate less noise |
| `Output.REFLECTANCE` | `reflectance_percent[zone][slot]` | Estimated target reflectance in percent |

Reflectance estimates can exceed 100%.
[ST explains why this can happen](https://community.st.com/imaging-sensors-49/vl53l5cx-ultra-lite-driver-uld-reflectance-value-format-10546)
in a discussion about the VL53L5CX, another sensor in the same family.
