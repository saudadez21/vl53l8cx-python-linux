# Driver architecture

The package provides I2C and SPI detection and ranging through a CPython
extension.

| Layer                      | Responsibility |
| -------------------------- | --- |
| Python interface           | Choose connection settings and defaults, manage the context, and return immutable frames. |
| CPython extension          | Convert arguments and results, translate errors, and release the GIL during device operations. |
| C session                  | Own the device, run the shared probe and ranging lifecycle, and serialize sensor operations. |
| ST Ultra Lite Driver (ULD) | Detect and initialize the sensor, manage ranging, and decode frames. |
| Linux platform             | Implement the ULD hooks and route register I/O through the selected transport. |

## Transport

The I2C transport uses Linux 7-bit addresses and combined `I2C_RDWR`
transactions for register reads. The SPI transport uses `SPI_IOC_MESSAGE`
with one transfer per chunk so the register command and payload share one
chip-select assertion. Both transports use the same ULD register hooks.
[Linux I2C interface](https://docs.kernel.org/i2c/dev-interface.html)
and [Linux SPI interface](https://docs.kernel.org/spi/spidev.html)

## Device sessions

`VL53L8CX.open()` and `VL53L8CX.probe()` accept the same `I2C` and `SPI`
settings. The Python class owns the default bus. The C core selects a
transport and checks the identity. A probe closes the device when the check
finishes. Opening a ranging session continues with firmware initialization
on the same descriptor.

The C session compiles independently of CPython. It owns the ULD state,
checks data readiness and reads a frame under one mutex, and waits between
polls outside the mutex. The polling deadline uses a monotonic clock. A
pending read detects changes to its ranging session. Start, stop, and close
preserve the first transport error if cleanup also fails.

Optional GPIO lines belong to the same session. INT supplies a falling edge
to the wait between readiness checks. SYNC starts a measurement on a host
pulse, and the platform can pulse it again after the MCU stop request.
LP controls I2C communication while the session is idle.

The ULD decoder validates blocks in the same pass that extracts payloads.
The Linux platform retains the zone count read at startup for those checks.
The build enables distance, target status, and target count as ranging
outputs, with one target slot per zone.

Setuptools builds the extension, the Linux platform, and the ST ULD as one
module. See the [vendor provenance](../vendor/STSW-IMG040/README.md) for the
exact ST source release.
[STSW-IMG040](https://www.st.com/en/embedded-software/stsw-img040.html)
