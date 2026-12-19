# Development guide

## Development setup

Run from the repository root with the [build requirements](../README.md#requirements-and-support) installed.

```sh
python3.13 -m venv .venv
. .venv/bin/activate
python -m pip install -e '.[dev]'
pre-commit install
```

## Local checks

```sh
ruff check .
ruff format --check .
pre-commit run clang-format --all-files
python -m pytest
```

The `clang-format` hook covers `native/` and `tests/native/`. Pytest skips
hardware tests by default.

## Hardware tests

Run the command for the connected bus. Tests for unconfigured buses
and GPIO lines are skipped. `-rs` shows why each test was skipped.
See [crosstalk tests](validation.md#crosstalk-calibration),
[I2C address tests](validation.md#i2c-address-tests), and
[GPIO tests](validation.md#optional-gpio-hardware-tests) for the additional
environment variables.

```sh
VL53L8CX_I2C_DEVICE=/dev/i2c-7 python -m pytest -rs -m hardware
VL53L8CX_SPI_DEVICE=/dev/spidev1.0 python -m pytest -rs -m hardware
```

## Build artifacts

`python -m build` creates a source distribution and builds a platform-specific
wheel from it in `dist/`. The source archive includes the ULD patch, docs,
and tests. Both distributions include the MIT and ST license notices.

## Test an installed wheel

The install command expects one wheel in `dist/`.

```sh
python -m pip install --force-reinstall --no-deps dist/*.whl
python -m pytest
```

CI checks lint and formatting, then tests the installed wheel on Ubuntu 24.04
with CPython 3.13 on x86_64 and aarch64.

## Documentation in feature PRs

- Update affected guides and runnable examples. Test examples where possible.
- Document public parameters, units, defaults, limits, results, and exceptions.
  Include timeout and cleanup behavior where relevant.
- For ranging changes, cover resolution, zone order, distance units, target
  status, and target selection. Link to ST documentation for sensor behavior.
- Keep architecture notes current. Distinguish planned features, software
  tests, and hardware measurements.
