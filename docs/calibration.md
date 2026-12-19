# Cover glass calibration and temperature compensation

## Crosstalk calibration

At distances below 600 mm, reflections from the cover glass can produce
false targets or make objects appear closer than they are. A bare VL53L8CX
normally needs no additional calibration.

For calibration, install the cover glass and place a stationary target at
least 600 mm away. The target must fill the entire field of view. Use the
measured distance and the reflectance listed in the target's specifications.
The example values below come from
[ST UM3109, section 3.2](https://www.st.com/content/st_com/en/technical-documents/UM3109.html).

| Parameter             | Range           | ST example |
| --------------------- | --------------- | ---------- |
| `distance_mm`         | 600 to 3000 mm  | 600        |
| `reflectance_percent` | 1 to 99 percent | 3          |
| `samples`             | 1 to 16         | 4          |

### Calibrate and save

Run [`calibrate_xtalk.py`](../examples/calibrate_xtalk.py) with `--save`
to calibrate the sensor. The script saves the result, reopens the sensor,
and applies the saved calibration. It refuses to overwrite an existing file.

**I2C**

```sh
python examples/calibrate_xtalk.py /dev/i2c-7 --bus i2c --save xtalk.bin \
    --distance-mm 600 --reflectance-percent 3 --samples 4
```

**SPI**

```sh
python examples/calibrate_xtalk.py /dev/spidev1.0 --bus spi --save xtalk.bin \
    --distance-mm 600 --reflectance-percent 3 --samples 4
```

### Load a saved calibration

Use `--load` to apply a saved calibration for this run. Each time you open
the sensor, it starts with the default calibration.

**I2C**

```sh
python examples/calibrate_xtalk.py /dev/i2c-7 --bus i2c --load xtalk.bin
```

**SPI**

```sh
python examples/calibrate_xtalk.py /dev/spidev1.0 --bus spi --load xtalk.bin
```

Both `--save` and `--load` print a 4x4 frame of distances in millimeters
in zone order, with `None` for readings [filtered out by status](ranging.md#read-repeatedly).

## Save and restore in Python

### Save a new calibration

To create `xtalk.bin`, call `calibrate_xtalk()` and save the bytes
returned by `get_xtalk_calibration()`. Calibration blocks for about 2.5 seconds
with four samples.

```python
from pathlib import Path

from vl53l8cx import VL53L8CX

with VL53L8CX.open("/dev/i2c-7") as sensor:
    sensor.calibrate_xtalk(distance_mm=600, reflectance_percent=3, samples=4)
    data = sensor.get_xtalk_calibration()

with Path("xtalk.bin").open("xb") as file:
    file.write(data)
```

### Load an existing calibration

Call `set_xtalk_calibration()` after `open()` and before `start()`.
The calibration stays in effect across `stop()` and `sleep()`.

```python
from pathlib import Path

from vl53l8cx import VL53L8CX

data = Path("xtalk.bin").read_bytes()

with VL53L8CX.open("/dev/i2c-7") as sensor:
    sensor.set_xtalk_calibration(data)
    sensor.start()
    sensor.read()  # Skip the first frame.
    frame = sensor.read()
```

All three calibration methods raise `RuntimeError` if the sensor is closed,
asleep, ranging, or disabled through [LP](gpio.md#control-i2c-with-lp).
Pass the 776 bytes returned by `get_xtalk_calibration()`
unchanged. Incorrect types raise `TypeError`. Out-of-range values or an
invalid block layout raise `ValueError`.
Device failures close the session and raise `OSError`, including
`TimeoutError` if the sensor fails to respond in time.

## Ranging settings

In the [read loop example](ranging.md#read-repeatedly), add
[`RangingConfig`](ranging.md#ranging-configuration) to the imports and replace
`sensor.start()` with one of the calls below. These settings are independent
of the saved calibration.

### Crosstalk margin

Increasing the crosstalk margin raises the detection threshold and can
suppress residual reflections from the cover glass.

```python
sensor.start(RangingConfig(xtalk_margin_kcps_per_spad=75))
```

### Periodic temperature compensation

The sensor compensates for temperature when ranging starts. If the
temperature changes during ranging, you can repeat the compensation
periodically.

```python
sensor.start(RangingConfig(vhv_repeat_count=100))
```

This repeats the compensation every 100 frames and adds a few milliseconds
to those frames. Zero disables periodic updates.

See [ST UM3109, sections 4.11 and 4.16](https://www.st.com/content/st_com/en/technical-documents/UM3109.html).
