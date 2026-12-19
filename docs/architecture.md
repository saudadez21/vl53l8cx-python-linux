# Driver architecture

| Layer                      | Responsibility |
| -------------------------- | -------------- |
| Python API                 | Connection settings, default bus, `RangingConfig`, context management, immutable frames |
| CPython extension          | Argument and result conversion, exception translation, GIL release during device I/O |
| C session                  | Device lifetime, configuration, synchronization, and error recovery |
| ST Ultra Lite Driver (ULD) | Sensor detection, firmware initialization, crosstalk calibration, ranging, and frame decoding |
| Linux platform             | ULD register hooks, I2C and SPI transfers, and GPIO access |

The C session builds independently of CPython. Setuptools links it with the
[ST ULD](../vendor/STSW-IMG040/README.md), Linux platform, and Python bindings
in a single extension.

## Transport

[Linux I2C](https://docs.kernel.org/i2c/dev-interface.html) uses 7-bit
addresses and combined `I2C_RDWR` transactions for register reads.
[Linux SPI](https://docs.kernel.org/spi/spidev.html) uses one
`SPI_IOC_MESSAGE` transfer per chunk to keep chip select asserted across
the register command and payload.

An 8x8 frame with four target slots per zone and `Output.ALL` transfers
3,364 bytes. Each byte takes nine I2C clock cycles including the
acknowledgment. At 15 Hz, the frame data alone requires 454,140 clock
cycles per second, excluding addressing and register commands.

## Device sessions

Both `probe()` and `open()` check the sensor ID. A probe closes the descriptor.
An open session keeps it for firmware initialization and ranging.

The ULD configures [target slots per zone](ranging.md#multiple-targets-per-zone)
during initialization. The firmware uses separate block IDs for single-target
and multi-target results. The slot count persists across `stop()` and `start()`.

The [crosstalk plugin](calibration.md) temporarily switches to 8x8. The
driver restores the session's target slots after loading the calibration
profile and again after loading the default configuration.

The session holds its bus descriptor and GPIO lines during sleep. A failed
transition leaves the power state uncertain, so the session releases those
resources and reports the original error.

The extension copies `RangingConfig` into a C struct before releasing the GIL.
The session validates values before narrowing them to ULD argument widths.
Each `start()` applies all settings, including defaults.

The session mutex serializes calibration, [sleep and wake](ranging.md#sleep-and-wake),
ranging, and GPIO operations. It protects the readiness check and
frame read as a single operation. Between checks, readers wait outside the
mutex for a timer or INT falling edge. A monotonic deadline bounds polling.
A session generation counter prevents a pending read from consuming a frame
after a restart.

On each `start()`, the ULD configures the sensor's output blocks and
verifies the frame length reported by the firmware. Configuration and
decoding share a table of block types and sizes. The decoder rejects
duplicate, missing, or malformed measurement blocks.

Target status requires the target count to identify empty zones (status
`255`). The driver reads both blocks when status is selected and exposes
only the [requested outputs](ranging.md#select-output-fields) in Python.

The [motion indicator](ranging.md#motion-indicator) adds 144 bytes per
frame, including its block header. The bundled firmware returns the 16
configured groups at block ID `0xD858` for all slot counts. The ULD's
multi-target ID `0xCC50` did not return a valid motion block in hardware
tests.

During externally triggered ranging, the platform pulses SYNC after the MCU
stop request. If cleanup also fails, the session preserves the first transport
error.
