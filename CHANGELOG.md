# Changelog

## 0.1.0

- VL53L8CX detection and 4x4 or 8x8 ranging over Linux I2C and SPI.
- Selectable ranging outputs and sensor temperature in each frame.
- Motion intensity for 16 groups with a configurable distance window.
- One to four target slots per zone via `VL53L8CX.open(device, target_slots=...)`.
  Target fields use `[zone][slot]`. `frame.target_count` uses `[zone]`.
- Autonomous and continuous modes with configurable target order and sharpener.
  Autonomous mode also supports adjustable integration time.
- Sleep and wake between ranging sessions without reloading firmware.
- Cover glass crosstalk calibration, calibration data export and restore,
  adjustable crosstalk margin, and periodic temperature compensation.
- CPython 3.13+ support and command-line examples for both interfaces.
- [Cubie A7S wiring and validation](docs/hardware/cubie-a7s.md) with the Pololu
  #3419 carrier.
