# Changelog

## 0.1.0

- VL53L8CX detection and 4x4 or 8x8 ranging over Linux I2C and SPI.
- Eight selectable ranging outputs and sensor temperature in each frame.
- The index for `frame.distance_mm` and `frame.target_status` changed from
  `[zone]` to `[zone][0]`. `frame.target_count` still uses `[zone]`.
- Autonomous and continuous modes with configurable target order and sharpener.
  Autonomous mode also supports adjustable integration time.
- CPython 3.13+ support and command-line examples for both interfaces.
- [Cubie A7S wiring and validation](docs/hardware/cubie-a7s.md) with the Pololu
  #3419 carrier.
