# I2C and SPI ranging

`VL53L8CX.open()` verifies the sensor identity and uploads the ST firmware.
Pass your device path and either an `I2C` or an `SPI` configuration. The
class uses `I2C()` when `bus` is omitted. `VL53L8CX.probe()` uses the same
arguments for an identity check that closes the device before returning.

## Open over I2C

After [wiring the sensor and enabling I2C](hardware.md#i2c), pass the Linux
adapter path and an `I2C` configuration. Its `address` is a 7-bit integer
from `0x08` through `0x77`, with a default of `0x29`.

```python
from vl53l8cx import I2C, VL53L8CX

with VL53L8CX.open("/dev/i2c-7", bus=I2C(address=0x29)) as sensor:
    sensor.start(grid_size=4, frequency_hz=5)
    frame = sensor.read(timeout=1.0)
```

The [I2C command-line example](../examples/range_i2c.py) prints one frame.

## Open over SPI

After [wiring the sensor and enabling SPI](hardware.md#spi), pass your
`spidev` path and an `SPI` configuration. The driver uses mode 3. `speed_hz`
is an integer from 1 through 3,000,000 Hz and defaults to 2 MHz. Use a clock
supported by your adapter and carrier.

```python
from vl53l8cx import SPI, VL53L8CX

with VL53L8CX.open("/dev/spidev1.0", bus=SPI(speed_hz=2_000_000)) as sensor:
    sensor.start(grid_size=4, frequency_hz=5)
    frame = sensor.read(timeout=1.0)
```

The [SPI command-line example](../examples/range_spi.py) prints one frame.

## Configure and read

The driver uses the sensor's autonomous ranging mode. Set the sensor's
measurement rate with `start(frequency_hz=...)` on either bus. `start()`
defaults to a 4x4 grid and 5 Hz. The rate at which an application receives
frames also depends on the bus and polling.
[ST UM3109, resolution and frequency](https://www.st.com/resource/en/user_manual/um3109-a-guide-for-using-the-vl53l8cx-lowpower-highperformance-timeofflight-multizone-ranging-sensor-stmicroelectronics.pdf#page=9)
and [ranging mode](https://www.st.com/resource/en/user_manual/um3109-a-guide-for-using-the-vl53l8cx-lowpower-highperformance-timeofflight-multizone-ranging-sensor-stmicroelectronics.pdf#page=10)

| Resolution | Zones | Supported frequency setting |
| --- | --- | --- |
| 4x4 | 16 | 1 to 60 Hz |
| 8x8 | 64 | 1 to 15 Hz |

Call `stop()` before changing settings or starting again. `stop()` keeps
the adapter open. The context manager calls `close()`, which attempts to
stop any active session and closes the adapter even if stopping fails.
Calling `close()` again is safe.

Use one open session per physical sensor. The native session serializes
sensor operations. A pending `read()` raises `RuntimeError` if it observes
that ranging stopped or restarted before timing out.

`read(timeout=1.0)` polls for a frame. The timeout is in seconds and must be
finite and nonnegative. The method raises `TimeoutError` if it reaches the
polling deadline without a frame. Pass zero for a single attempt, or use
`try_read()` for a single attempt that returns `None` when a frame is
unavailable. Waiting for the session lock or completing a bus transaction
can outlast the polling deadline. Invalid settings raise `ValueError`.
Operations that require an open or running sensor raise `RuntimeError`
in the wrong state. Adapter and sensor errors raise `OSError` with the
failed operation and device path. System errors also include `errno`.

## Interpret a frame

`RangingFrame` is immutable. Its `grid_size` is the number of zones per
side, 4 or 8. Each tuple contains one entry per zone and shares the same ST
zone order.

| Field           | Meaning                                                  |
| --------------- | -------------------------------------------------------- |
| `distance_mm`   | ST's signed distance for the result slot, in millimeters |
| `target_status` | ST's validity status for that slot                       |
| `target_count`  | Number of targets detected in the zone                   |

When a zone has a detected target, its distance and status describe the
strongest return. Each zone has a single distance and status slot regardless
of its `target_count`.
[ST UM3109, target order and multiple targets](https://www.st.com/resource/en/user_manual/um3109-a-guide-for-using-the-vl53l8cx-lowpower-highperformance-timeofflight-multizone-ranging-sensor-stmicroelectronics.pdf#page=12)

Use `target_status` to decide whether to use a distance. Status 5 indicates
a valid range, 6 indicates that the wraparound check was unavailable, 9
indicates a valid range with a large pulse, and 255 indicates no target.
The driver preserves these values. Refer to ST's effective-orientation
diagram to map zone indexes to positions in the scene.
[ST zone orientation](https://www.st.com/resource/en/user_manual/um3109-a-guide-for-using-the-vl53l8cx-lowpower-highperformance-timeofflight-multizone-ranging-sensor-stmicroelectronics.pdf#page=3)
and [target status reference](https://www.st.com/resource/en/user_manual/um3109-a-guide-for-using-the-vl53l8cx-lowpower-highperformance-timeofflight-multizone-ranging-sensor-stmicroelectronics.pdf#page=17)
