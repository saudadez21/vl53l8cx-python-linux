# Driver architecture

The development package currently provides the Python distribution and
import. This page describes the planned driver internals for contributors.

| Layer | Responsibility |
| --- | --- |
| Python interface | Accept user settings, manage the sensor lifecycle, and expose ranging results. |
| Native extension | Call the ULD from CPython and keep native state private to each sensor instance. |
| ST Ultra Lite Driver (ULD) | Upload firmware, configure the sensor, and decode measurements. |
| Linux transport | Own the device descriptor and provide register I/O for I2C or SPI. |

## Transport

Both transports will use the same register I/O interface. The I2C transport
will use Linux 7-bit addresses and combined `I2C_RDWR` transactions for
register reads. The SPI transport will use `SPI_IOC_MESSAGE` to keep chip
select asserted across the register address and payload.
[Linux I2C interface](https://docs.kernel.org/i2c/dev-interface.html)
and [Linux SPI interface](https://docs.kernel.org/spi/spidev.html)

## CPython extension

The private extension uses the CPython C API to call ST's STSW-IMG040 driver.
A separate Linux platform layer provides bus access. The project keeps both
layers separate from the upstream ULD sources.
[STSW-IMG040](https://www.st.com/en/embedded-software/stsw-img040.html) and
[ST UM3109 user manual](https://www.st.com/resource/en/user_manual/um3109-a-guide-for-using-the-vl53l8cx-lowpower-highperformance-timeofflight-multizone-ranging-sensor-stmicroelectronics.pdf)
