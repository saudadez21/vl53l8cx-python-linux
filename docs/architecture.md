# Driver architecture

The package provides I2C detection and ranging through a CPython extension.

| Layer | Responsibility |
| --- | --- |
| Python interface | Manage the context and polling deadline, and return immutable frames. |
| Native extension | Own one sensor session, serialize its operations, and translate errors. |
| ST Ultra Lite Driver (ULD) | Detect and initialize the sensor, manage ranging, and decode frames. |
| Linux platform | Implement the ULD hooks and route register I/O through the selected transport. |

## Transport

The I2C transport uses Linux 7-bit addresses and combined `I2C_RDWR`
transactions for register reads. The platform's register read and write
hooks allow a future SPI transport to use the same ULD. SPI will use
`SPI_IOC_MESSAGE` to keep chip select asserted across the register address
and payload.
[Linux I2C interface](https://docs.kernel.org/i2c/dev-interface.html)
and [Linux SPI interface](https://docs.kernel.org/spi/spidev.html)

## CPython extension

The one-shot probe closes its adapter before returning. A ranging instance
keeps one adapter open and serializes device operations with an instance
mutex while releasing the GIL around blocking work. It checks data readiness
and reads the frame under the same lock. Start, stop, and close preserve
the first transport error if cleanup also fails.

The platform validates full ranging frame block lengths before handing the
buffer to the unmodified ULD parser. The build enables distance, target
status, and target count as ranging outputs.

Setuptools builds the extension, the Linux platform, and the ST ULD as one
module. See the [vendor provenance](../vendor/STSW-IMG040/README.md) for the
exact ST source release.
[STSW-IMG040](https://www.st.com/en/embedded-software/stsw-img040.html) and
[ST UM3109 user manual](https://www.st.com/resource/en/user_manual/um3109-a-guide-for-using-the-vl53l8cx-lowpower-highperformance-timeofflight-multizone-ranging-sensor-stmicroelectronics.pdf)
