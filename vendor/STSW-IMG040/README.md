# ST VL53L8CX Ultra Lite Driver

These files come from STMicroelectronics' [STSW-IMG040 release 2.0.1](https://www.st.com/en/embedded-software/stsw-img040.html).
The package's `VL53L8CX_API_REVISION` macro reports `VL53L8CX_2.0.0`.
The SHA-256 of `STSW-IMG040.zip` is
`96f7352dab02a49bf5945a479559a1a691666802f3ae13e4d013e2c0de10f851`.

The files come from the standalone component directory below.
These hashes identify the original archive members.

```text
STSW-IMG040/VL53L8CX_ULD_driver_2.0.1/VL53L8CX_ULD_API/
```

| Archive member relative to the component directory | SHA-256 |
| --- | --- |
| `inc/vl53l8cx_api.h` | `708c58b6a09f84b07a79152ee4c9e4180becc323a6d8c315f4cc7c8555a3dc9b` |
| `inc/vl53l8cx_buffers.h` | `3b834927e23e24eb0fe540132b4413b8df815f347abcfbe5f9a0dde4cbc84109` |
| `src/vl53l8cx_api.c` | `a05e0791dd4288149f37e9d1dbd234e458d5c3cee98e0fd15708799b8dca5649` |
| `LICENSE.txt` | `bdc7b0f98db4846279336431024c49a01d578a2ea1d19ec68797bbe33e718d2d` |

The CubeIDE I2C and SPI examples include a semicolon on `goto exit` in
the firmware checksum error path. The standalone source omits it.

## Local patch

[linux-uld.patch](linux-uld.patch) records all source changes relative to
the standalone component. It preserves the upstream CRLF line endings.
From a fresh extraction of that component directory, apply it with Git.

```sh
git apply --whitespace=nowarn /path/to/linux-uld.patch
```

- The firmware checksum error path includes the missing semicolon.
- Stop reports `VL53L8CX_STATUS_TIMEOUT_ERROR` after exhausting the polling
  limit and `VL53L8CX_MCU_ERROR` for an unexpected MCU acknowledgement.
- The frame decoder checks block boundaries and the frame ID before returning
  data. It uses the zone count saved in the Linux platform to check the type,
  length, and presence of distance, target status, and target count.
  Malformed frames report `VL53L8CX_STATUS_CORRUPTED_FRAME`.
- Failed transfers leave the last observed stream count intact. A successful
  full frame read advances it to that frame's count after validation and decoding.

| Patched file | SHA-256 |
| --- | --- |
| `src/vl53l8cx_api.c` | `2db4381182a02cb7a84d8665be5343ccab0c28d5539b652458642753eb7d46b9` |

All other component files retain their archive bytes.

See [the ST license](LICENSE-SLA0103.txt) and the
[upstream component notice](LICENSE.txt) for redistribution terms.
