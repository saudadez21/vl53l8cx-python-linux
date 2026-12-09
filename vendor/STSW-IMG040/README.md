# ST VL53L8CX Ultra Lite Driver

These files come from STMicroelectronics' [STSW-IMG040 release 2.0.1](https://www.st.com/en/embedded-software/stsw-img040.html).
The package's `VL53L8CX_API_REVISION` macro reports `VL53L8CX_2.0.0`.
The SHA-256 of `STSW-IMG040.zip` is
`96f7352dab02a49bf5945a479559a1a691666802f3ae13e4d013e2c0de10f851`.

The files follow the layout of the example component directory below.
These hashes identify the original archive members.

```text
STSW-IMG040/VL53L8CX_ULD_driver_2.0.1/CubeIDE_F401RE_Example_I2C/
Drivers/BSP/Components/VL53L8CX_ULD_API/
```

| Archive member relative to the component directory | SHA-256 |
| --- | --- |
| `inc/vl53l8cx_api.h` | `708c58b6a09f84b07a79152ee4c9e4180becc323a6d8c315f4cc7c8555a3dc9b` |
| `inc/vl53l8cx_buffers.h` | `3b834927e23e24eb0fe540132b4413b8df815f347abcfbe5f9a0dde4cbc84109` |
| `src/vl53l8cx_api.c` | `9a14a7d39e72c7aad80677be0029bb6bbd15b6fdadeff30bfa333692b2c88713` |
| `LICENSE.txt` | `bdc7b0f98db4846279336431024c49a01d578a2ea1d19ec68797bbe33e718d2d` |

## Local patch

`vl53l8cx_stop_ranging()` reports `VL53L8CX_STATUS_TIMEOUT_ERROR` when the
stop polling limit is exhausted and `VL53L8CX_MCU_ERROR` when the MCU returns
an unexpected stop acknowledgement. The archive version could report
success or a timeout for an unexpected acknowledgement.

The patched `src/vl53l8cx_api.c` has SHA-256
`d8cf18ac703eeff26b82c1297a4878e3e500f719c939301942a3ffcd720ca625`.
All other component files retain their archive bytes.

See [the ST license](LICENSE-SLA0103.txt) and the
[upstream component notice](LICENSE.txt) for redistribution terms.
