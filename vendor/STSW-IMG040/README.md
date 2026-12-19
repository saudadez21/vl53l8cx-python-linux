# ST VL53L8CX Ultra Lite Driver

The standalone component in [STSW-IMG040 2.0.1](https://www.st.com/en/embedded-software/stsw-img040.html)
reports `VL53L8CX_API_REVISION` as `VL53L8CX_2.0.0`.

```text
STSW-IMG040/VL53L8CX_ULD_driver_2.0.1/VL53L8CX_ULD_API/
```

| Archive or component file | Original SHA-256 |
| --- | --- |
| `STSW-IMG040.zip` | `96f7352dab02a49bf5945a479559a1a691666802f3ae13e4d013e2c0de10f851` |
| `inc/vl53l8cx_api.h` | `708c58b6a09f84b07a79152ee4c9e4180becc323a6d8c315f4cc7c8555a3dc9b` |
| `inc/vl53l8cx_buffers.h` | `3b834927e23e24eb0fe540132b4413b8df815f347abcfbe5f9a0dde4cbc84109` |
| `src/vl53l8cx_api.c` | `a05e0791dd4288149f37e9d1dbd234e458d5c3cee98e0fd15708799b8dca5649` |
| `LICENSE.txt` | `bdc7b0f98db4846279336431024c49a01d578a2ea1d19ec68797bbe33e718d2d` |

## Local patch

[linux-uld.patch](linux-uld.patch) changes only `src/vl53l8cx_api.c` and
preserves CRLF line endings. Apply it in a freshly extracted component directory.

```sh
git apply --whitespace=nowarn /path/to/linux-uld.patch
```

- The patch adds the missing semicolon after `goto exit` on checksum failure,
  matching ST's CubeIDE I2C and SPI examples.
- Stop reports `VL53L8CX_STATUS_TIMEOUT_ERROR` after exhausting the polling
  limit and `VL53L8CX_MCU_ERROR` for an unexpected MCU acknowledgement.
- In externally triggered mode, the platform pulses SYNC after the MCU stop request.
- The ULD buffers hold four targets per zone. Initialization sets the output
  slots per device and preserves the two internal targets used by ST's
  one-slot configuration. The output list and decoder use the matching
  single-target or multi-target block IDs from `inc/vl53l8cx_api.h`.
- The [output table](../../native/outputs.c) supplies the block list, enable
  bits, and frame length for each ranging session. Target status also enables
  target count so empty zones report status `255`.
- The decoder checks the frame ID, block boundaries, and the presence, type,
  and length of selected fields. Missing or duplicate fields and malformed
  blocks report `VL53L8CX_STATUS_CORRUPTED_FRAME`.
- Ranging configuration stops on failed reads or writes to protect other fields.
- A failed frame transfer preserves the count from the readiness check.
  The decoder records the full frame's count after validation.

| Patched file         | SHA-256                                                            |
| -------------------- | ------------------------------------------------------------------ |
| `src/vl53l8cx_api.c` | `93ba34ec2f939a8b4d736bdd191d6ff476195ffdc167258cf028cd705b2abe33` |

Redistribution terms are in the [ST license](LICENSE-SLA0103.txt) and the
[upstream component notice](LICENSE.txt).
