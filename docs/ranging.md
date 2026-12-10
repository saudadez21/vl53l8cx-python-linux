# I2C ranging

After [wiring the sensor and enabling I2C](hardware.md#i2c), create a
`VL53L8CX` with the Linux adapter path. Its optional `address` is the
7-bit integer address (`0x29` by default, valid from `0x08` through `0x77`).
Construction opens the adapter, verifies the sensor ID, and uploads the ST
firmware. To check the device identity before opening an instance, use
[`probe_i2c`](hardware.md#detect-a-vl53l8cx).

```python
from vl53l8cx import VL53L8CX

with VL53L8CX("/dev/i2c-7") as sensor:
    sensor.start(resolution=16, frequency_hz=5)
    frame = sensor.read(timeout=1.0)
```

Use the adapter path for your board. The
[command-line example](../examples/range_i2c.py) prints one frame.

## Configure and read

The driver uses the sensor's autonomous ranging mode. `start()` defaults to
16 zones and 5 Hz. The rate at which an application receives frames also
depends on the bus and polling.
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

Use one owner per physical sensor. If your application shares an instance
across threads, serialize calls to `start()`, `read()`, `stop()`, and
`close()`. A call to `read()` can poll repeatedly before it returns.

`read(timeout=1.0)` polls for a frame. The timeout is in seconds, must be
finite and nonnegative, and raises `TimeoutError` if no frame is ready.
Pass zero for a single poll. A kernel I2C transaction already in progress
can outlast the polling deadline. Invalid settings raise `ValueError`.
Operations that require an open or running sensor raise `RuntimeError`
in the wrong state. Adapter and sensor errors raise `OSError` with the
failed operation and device path. System errors also include `errno`.

## Interpret a frame

`RangingFrame` is immutable. Its `resolution` is the zone count. Each
tuple contains one entry per zone and shares the same ST zone order.

| Field | Meaning |
| --- | --- |
| `distance_mm` | ST's signed distance for the result slot, in millimeters |
| `target_status` | ST's validity status for that slot |
| `target_count` | Number of targets detected in the zone |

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
