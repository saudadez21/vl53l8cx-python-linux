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
| `inc/vl53l8cx_plugin_motion_indicator.h` | `41733821d35dda431495c9234d42ac387a0b094ff339c0c67f8d31b3ac22ba3c` |
| `inc/vl53l8cx_plugin_xtalk.h` | `904d26bbed579b22b25e8e6cd5b7096d64d25f28715bb727116bf14095544f82` |
| `src/vl53l8cx_api.c` | `a05e0791dd4288149f37e9d1dbd234e458d5c3cee98e0fd15708799b8dca5649` |
| `src/vl53l8cx_plugin_motion_indicator.c` | `e343eceeab6c04faadba142804a94c3f5ebd7080c484ebdeb120d9d3aaa6f543` |
| `src/vl53l8cx_plugin_xtalk.c` | `c4422a3edc8689be0eca76330c47b22b9a0f116826dc8d5e420e0bc0ed7ff3ed` |
| `LICENSE.txt` | `bdc7b0f98db4846279336431024c49a01d578a2ea1d19ec68797bbe33e718d2d` |

## Local patch

[linux-uld.patch](linux-uld.patch) modifies the two C files below and
preserves CRLF line endings. Apply it in a freshly extracted component directory.

```sh
git apply --whitespace=nowarn /path/to/linux-uld.patch
```

- The patch adds the missing semicolon after `goto exit` on checksum failure,
  matching ST's CubeIDE I2C and SPI examples.
- Stop reports `VL53L8CX_STATUS_TIMEOUT_ERROR` after exhausting the polling
  limit and `VL53L8CX_MCU_ERROR` for an unexpected MCU acknowledgement.
- In externally triggered mode, the platform pulses SYNC after the MCU stop request.
- Power transitions check the current mode and register page before writing.
  A failed power write skips acknowledgement polling. The ULD still attempts
  to restore register page 2 on exit.
- The ULD buffers hold four targets per zone. Initialization sets the output
  slots per device and preserves the two internal targets used by ST's
  one-slot configuration. The output list and decoder use the matching
  single-target or multi-target IDs for target fields. [Motion](../../docs/architecture.md#device-sessions)
  uses `0xD858` for all slot counts.
- The [output table](../../native/outputs.c) supplies the block list, enable
  bits, and frame length for each ranging session. Target status also enables
  target count so empty zones report status `255`.
- The decoder checks the frame ID, block boundaries, and the presence, type,
  and length of selected fields. Missing or duplicate fields and malformed
  blocks report `VL53L8CX_STATUS_CORRUPTED_FRAME`.
- Ranging configuration stops on failed reads or writes to protect other fields.
- A failed frame transfer preserves the count from the readiness check.
  The decoder records the full frame's count after validation.
- The crosstalk plugin uses the session's slot count and preserves all 256
  entries for 8x8 with four slots. Each configuration load restores the
  slot count and single-range flag. The next `start()` applies the ranging
  settings.
- Calibration checks the returned block headers and stops on transfer or
  firmware errors. A failed start or completion poll triggers a stop attempt
  that preserves the original error.

| Patched file         | SHA-256                                                            |
| -------------------- | ------------------------------------------------------------------ |
| `src/vl53l8cx_api.c` | `219141cc4632fcb1f5f6637cf47d6542bc7a7d3924771f2f260c277a97b87ecb` |
| `src/vl53l8cx_plugin_xtalk.c` | `91d384a127d5b1eaeb15182492ebd3a24b554392840566abb750679950264426` |

Redistribution terms are in the [ST license](LICENSE-SLA0103.txt) and the
[upstream component notice](LICENSE.txt).
