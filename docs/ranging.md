# I2C and SPI ranging

## Start ranging

These examples use the [Cubie A7S device paths](hardware/cubie-a7s.md#enable-the-interface).
Both scripts print the second frame (4x4 by default).
To keep reading frames, [call `read()` in a loop](#read-repeatedly).

| Interface                    | Command                                       |
| ---------------------------- | --------------------------------------------- |
| I2C (default address `0x29`) | `python examples/range_i2c.py /dev/i2c-7`     |
| SPI (default clock 2 MHz)    | `python examples/range_spi.py /dev/spidev1.0` |

Use `--address` to specify the sensor's I2C address or `--speed-hz` to set
the SPI clock in hertz.

### Why skip the first frame?

The single-frame examples call `read()` twice because the first frame after
`start()` often contains zones with status `6`. The sensor has not yet checked
for wraparound, which can make a distant target appear closer than it is.

## Interpret a frame

In a `RangingFrame`, zone values use `[zone]` and target values use
`[zone][slot]`. Each [slot](#multiple-targets-per-zone) holds one target's
measurements. By default, the target with the strongest signal is in slot `0`.

| Example output | Python field                | Meaning                                       |
| -------------- | --------------------------- | --------------------------------------------- |
| `zone  1`      | Index `1`                   | The second zone, counting from zero            |
| `528 mm`       | `frame.distance_mm[1][0]`   | Distance to the selected target in millimeters |
| `status=  5`   | `frame.target_status[1][0]` | Whether the distance is reliable               |
| `targets=1`    | `frame.target_count[1]`     | Number of targets detected in this zone        |

For a conservative filter, use only distances with status `5` in
[occupied target slots](#multiple-targets-per-zone).

| Status | How to use the result |
| ------ | --------------------- |
| `4`    | The target failed a consistency check. Discard this distance. |
| `5`    | The distance is valid. |
| `6`    | The sensor skipped its [wraparound check](#why-skip-the-first-frame). Check the next frame without restarting ranging. |
| `9`    | A large pulse may combine multiple targets. Treat the distance with less confidence. |
| `13`   | The sensor detected a target but the data is inconsistent. Discard this distance. |
| `255`  | No target in this slot. Ignore the distance. |

For output definitions and additional status codes, see
[ST UM3109, Tables 3 and 4](https://www.st.com/content/st_com/en/technical-documents/UM3109.html).

### Where is zone 0?

The driver keeps ST's zone numbering. To match
[ST UM3109, Figure 3](https://www.st.com/content/st_com/en/technical-documents/UM3109.html),
face the sensor with the receiver (RX) on the left and the emitter (TX)
on the right. The lens flips both axes, so zone 0 covers the **top
right of the scene** in this 4x4 map.

```text
 3   2   1   0
 7   6   5   4
11  10   9   8
15  14  13  12
```

An 8x8 frame follows the same pattern with 64 zones. The map rotates
with the sensor. Move an object across the field of view to check the
orientation of your setup.

## Read repeatedly

Open the sensor once and call `read()` for each new frame. The example
prints distances in millimeters in zone order, with `None` for any
status other than `5`. Press Ctrl+C to stop.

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

`open()` defaults to I2C at address `0x29`. For SPI, import `SPI` and use
`VL53L8CX.open("/dev/spidev1.0", bus=SPI())`.

By default `read()` polls for one second before raising `TimeoutError`.
A bus transfer already in progress can take longer. Use `read(timeout=2.0)`
to allow more time, for example when sampling at 1 Hz. To check once, use
`try_read()`. It returns `None` if no frame is ready.

## Sleep and wake

`sleep()` puts the sensor in low-power idle and retains the firmware,
target slots, [crosstalk calibration](calibration.md), and I2C address.

To pause and resume ranging without reloading firmware, use the following
sequence inside the same [`with` block](../README.md#read-a-distance-frame).

```python
sensor.stop()
sensor.sleep()

# Do other work while the sensor sleeps.

sensor.wake()
sensor.start()
```

`wake()` leaves the sensor idle. To reuse custom settings, pass the same
[`RangingConfig`](#ranging-configuration) to `start()`.

[`sleep_wake.py`](../examples/sleep_wake.py) takes a measurement before
and after one second of sleep. It prints both frames in zone order, with
`None` for readings [filtered out by status](#read-repeatedly).

```sh
python examples/sleep_wake.py /dev/i2c-7 --bus i2c
python examples/sleep_wake.py /dev/spidev1.0 --bus spi
```

Repeated calls to `sleep()` or `wake()` have no effect. Both methods raise
`RuntimeError` if the sensor is closed, ranging, or disabled through
[LP](gpio.md#control-i2c-with-lp).

If a power transition fails, the driver closes the session and raises
`OSError` (`TimeoutError` if the transition times out). Reopen the device
before retrying.

Closing a sleeping sensor leaves it asleep. A new `open()` reloads firmware.

## Ranging configuration

For more detail, use an 8x8 grid. For higher frame rates, use 4x4.

```sh
python examples/range_i2c.py /dev/i2c-7 --grid-size 8 --frequency-hz 10
```

`range_i2c.py` and `range_spi.py` print one frame in either sensor mode
(`--mode autonomous` by default or `--mode continuous`).

Both scripts also accept `--integration-time-ms` and `--timeout` (seconds per
frame, default 5). Run either with `--help` for all options.

In Python, pass a `RangingConfig` to `sensor.start()`. Call `stop()` before
starting again with different settings.

```python
from vl53l8cx import VL53L8CX, RangingConfig

config = RangingConfig(grid_size=8, frequency_hz=10)

with VL53L8CX.open("/dev/i2c-7") as sensor:
    sensor.start(config)
    sensor.read()  # Skip the first frame.
    frame = sensor.read()

print(f"Received a frame with {frame.grid_size}x{frame.grid_size} zones")
```

| Setting               | Default                  | Options and limits |
| --------------------- | ------------------------ | ------------------ |
| `grid_size`           | `4`                      | `4` or `8` zones per side |
| `frequency_hz`        | `5`                      | 1 to 60 Hz for 4x4, 1 to 15 Hz for 8x8 |
| `mode`                | `RangingMode.AUTONOMOUS` | `RangingMode.CONTINUOUS` keeps the emitter on throughout ranging |
| `integration_time_ms` | `None`                   | Autonomous only, 2 to 1000 ms per window. `None` uses 10 ms |
| `target_order`        | `TargetOrder.STRONGEST`  | `TargetOrder.CLOSEST` reports the nearest target first in each zone |
| `sharpener_percent`   | `None`                   | Glare suppression from 0 to 99 percent. `None` uses the firmware default |
| `xtalk_margin_kcps_per_spad` | `50` | [Crosstalk margin](calibration.md#ranging-settings) from 0 to 10000 kcps per SPAD |
| `vhv_repeat_count` | `0` | Frames between [temperature compensations](calibration.md#ranging-settings), up to `2**32 - 1`. Zero disables periodic compensation |
| `external_sync`       | `False`                  | `True` requires autonomous mode and a [SYNC GPIO](gpio.md#trigger-a-frame-with-sync) |
| `outputs`             | `Output.DEFAULT`         | One or more [output fields](#select-output-fields) |
| `motion`              | `None`                   | [Motion distance window](#motion-indicator) for `Output.MOTION`. Defaults to 400 to 1500 mm |

Autonomous mode uses one integration window per 4x4 frame and four per 8x8
frame. If integration and processing exceed the requested frame period, the
sensor lowers the frame rate.

## Multiple targets per zone

`VL53L8CX.open()` defaults to one slot per zone.
[`range_multi_target.py`](../examples/range_multi_target.py) requests two
(`--target-slots 2`).

```sh
python examples/range_multi_target.py /dev/i2c-7 --bus i2c
python examples/range_multi_target.py /dev/spidev1.0 --bus spi
```

The first two zones might look like this.

```text
zone  0: targets=1
  slot 0: 528 mm
zone  1: targets=2
  slot 0: 1250 mm
  slot 1: 320 mm
```

In zone 1, the farther target appears first because its signal is stronger.
Use `--target-order closest` to report the nearest target first.
The script prints a distance for [status `5`](#interpret-a-frame) and the
status code for other readings.

[ST UM3109, section 4.10](https://www.st.com/content/st_com/en/technical-documents/UM3109.html)
specifies a minimum separation of 600 mm in range to distinguish two
targets in the same zone.

In Python, pass `target_slots` (1 to 4) to `VL53L8CX.open()`.
Close and reopen the sensor to change the slot count.

A zone may have fewer targets than the configured number of slots.
Ignore unused slots even if their status is `5`.

```python
from vl53l8cx import VL53L8CX

with VL53L8CX.open("/dev/i2c-7", target_slots=2) as sensor:
    sensor.start()
    sensor.read()  # Skip the first frame.
    frame = sensor.read()

for zone, count in enumerate(frame.target_count):
    print(f"zone {zone:2}: targets={count}")
    for slot in range(min(count, frame.target_slots)):
        status = frame.target_status[zone][slot]
        if status == 5:
            print(f"  slot {slot}: {frame.distance_mm[zone][slot]} mm")
        else:
            print(f"  slot {slot}: status={status}")
```

At 400 kHz, I2C cannot sustain 15 Hz with an 8x8 grid, four slots per
zone, and [all output fields](#select-output-fields). Reduce the frame
rate, slot count, or number of output fields.

## Select output fields

Set `outputs` in `RangingConfig` to choose which fields to read.
`Output.DEFAULT` selects distance, target status, and target count.
Combine flags with `|` or use `Output.ALL` for all fields.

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

[`range_outputs.py`](../examples/range_outputs.py) prints the chip temperature
and all five selected fields for each zone with a detected target,
regardless of the [status code](#interpret-a-frame).

```sh
python examples/range_outputs.py /dev/i2c-7 --bus i2c
python examples/range_outputs.py /dev/spidev1.0 --bus spi
```

### Output fields and units

Unselected fields are `None`. Every frame includes `grid_size`,
`target_slots`, and `silicon_temperature_c` in degrees Celsius.
Selecting fewer fields can reduce the amount of data transferred per frame.

A SPAD is a light detector in the sensor. The unit kcps means thousands
of counts per second.

| Flag | Frame value | Measurement |
| ---- | ----------- | ----------- |
| `Output.DISTANCE` | `distance_mm[zone][slot]` | Distance in mm |
| `Output.TARGET_STATUS` | `target_status[zone][slot]` | [Status code](#interpret-a-frame) used to check whether the distance is valid |
| `Output.TARGET_COUNT` | `target_count[zone]` | Number of detected targets, used to identify [occupied slots](#multiple-targets-per-zone) |
| `Output.AMBIENT_PER_SPAD` | `ambient_per_spad_kcps[zone]` | Background light level in kcps per SPAD |
| `Output.SPADS_ENABLED` | `spads_enabled[zone]` | Raw enabled-SPAD value reported by the ULD. Distant or less reflective targets typically require more SPADs. |
| `Output.SIGNAL_PER_SPAD` | `signal_per_spad_kcps[zone][slot]` | Strength of the reflected signal in kcps per SPAD |
| `Output.RANGE_SIGMA` | `range_sigma_mm[zone][slot]` | Estimated distance uncertainty in mm. Lower values indicate less noise |
| `Output.REFLECTANCE` | `reflectance_percent[zone][slot]` | Estimated target reflectance in percent |
| `Output.MOTION` | `motion.aggregates[group]` | [Motion intensity](#motion-indicator) between consecutive frames |

Reflectance estimates can exceed 100%.
[ST explains why this can happen](https://community.st.com/imaging-sensors-49/vl53l5cx-ultra-lite-driver-uld-reflectance-value-format-10546)
in a discussion about the VL53L5CX, another sensor in the same family.

## Motion indicator

The default motion detection range is 400 to 1500 mm. Try moving your
hand about 1 m in front of the sensor while running the example.

The sensor compares consecutive frames. [`range_motion.py`](../examples/range_motion.py)
reads two frames and prints one set of motion values.

```sh
python examples/range_motion.py /dev/i2c-7 --bus i2c
python examples/range_motion.py /dev/spidev1.0 --bus spi --grid-size 8 --window-mm 600 1800
```

Example output from a 4x4 I2C run

```text
Motion (1x1 zones per group):
    5    10     9     5
   11     2     6     8
    3    11     4     9
    3    13     7     7
```

Higher values indicate more movement. Sensitivity depends on integration
time, target distance, and reflectance
([ST UM3109, section 4.14](https://www.st.com/content/st_com/en/technical-documents/UM3109.html)).

Small nonzero values can occur even when the firmware detects no motion.
`frame.motion.detected_aggregates` reports how many groups detected motion.

The script prints groups 0 through 15 in numerical order. Group 0 appears
at the top left of the output and covers the top right of the scene in
the [zone map](#where-is-zone-0). Each group covers one zone in 4x4 or a
2x2 block in 8x8. For example, group 0 covers zones 0, 1, 8, and 9 in 8x8.

In Python, select `Output.MOTION` alone or combine it with ranging fields
to enable motion detection. Use `MotionConfig` to change the detection
window without affecting distance measurements. The window must satisfy
`400 <= min_distance_mm < max_distance_mm <= 4000` and span at most 1500 mm.

```python
from vl53l8cx import VL53L8CX, MotionConfig, Output, RangingConfig

config = RangingConfig(
    outputs=Output.DEFAULT | Output.MOTION,
    motion=MotionConfig(min_distance_mm=600, max_distance_mm=1800),
)
with VL53L8CX.open("/dev/i2c-7") as sensor:
    sensor.start(config)
    sensor.read()
    frame = sensor.read()

print(frame.motion.aggregates)
print("Groups with motion:", frame.motion.detected_aggregates)
```
