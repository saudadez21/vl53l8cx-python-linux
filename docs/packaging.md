# Development guide

## Development setup

Development requires a C compiler, CPython 3.13 with its development headers,
and Linux userspace headers. Run the editable install from the repository root.

```sh
python3.13 -m venv .venv
. .venv/bin/activate
python -m pip install -e '.[dev]'
pre-commit install
```

Local checks cover lint, formatting, and software tests.

```sh
ruff check .
ruff format --check .
pre-commit run clang-format --all-files
python -m pytest
```

The `clang-format` hook checks the C sources and headers in `native/` and
`tests/native/`. CI runs the same hook with the version pinned in
`.pre-commit-config.yaml`.

The default suite covers installation, transport selection, descriptor
cleanup, frame parsing, and timeouts. The `hardware` marker selects detection
and ranging tests for the device path set in `VL53L8CX_I2C_DEVICE` or
`VL53L8CX_SPI_DEVICE`.

```sh
VL53L8CX_I2C_DEVICE=/dev/i2c-7 python -m pytest -m hardware
VL53L8CX_SPI_DEVICE=/dev/spidev1.0 python -m pytest -m hardware
```

## Build artifacts

From the repository root, `python -m build` writes a source distribution and
a wheel built from it to `dist/`. The source distribution includes the C
sources, ST ULD patch, documentation, and tests. The wheel contains a
platform-specific CPython extension. Both distributions include the MIT
license and the ST ULD license notices.

## Test an installed wheel

With a single wheel in `dist/`, reinstall the package in the development
environment and run the suite against the installed wheel.

```sh
python -m pip install --force-reinstall --no-deps dist/*.whl
python -m pytest
```

The GitHub Actions workflow runs Ruff and `clang-format`, builds the
distribution, and tests the installed wheel on Ubuntu 24.04 with Python
3.13 on x86_64 and aarch64.

## Documentation in feature PRs

- Update the README, user guide, or hardware guide when the change affects
  installation, setup, operation, or troubleshooting.
- Update runnable examples with the public API and test them where possible.
- Document public parameters, units, defaults, ranges, return types, and
  exceptions. Cover cleanup, context manager behavior, and timeouts where
  relevant.
- For ranging changes, document resolution, zone ordering, distance units,
  target status, and how to interpret multiple targets in one zone. Link to
  ST documentation for sensor behavior.
- Update developer documentation for internal changes that contributors
  need to understand. Label planned work and distinguish implemented features,
  CI results, and physical hardware validation.
