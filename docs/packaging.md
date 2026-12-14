# Development guide

## Development setup

From a checkout of the repository, install a C compiler, CPython development
headers, and Linux userspace headers. Create a virtual environment with
CPython 3.13 and install the project and its development dependencies.

```sh
python3.13 -m venv .venv
. .venv/bin/activate
python -m pip install -e '.[dev]'
pre-commit install
```

Run lint, format, and test checks before submitting changes.

```sh
ruff check .
ruff format --check .
pre-commit run clang-format --all-files
python -m pytest
```

The `clang-format` hook checks the C sources and headers in `native/` and
`tests/native/`. CI runs the same hook with the version pinned in
`.pre-commit-config.yaml`.

The default suite exercises installation, both transport selections,
descriptor cleanup, frame parsing, and timeouts. The hardware suite runs
the same detection and ranging checks on each configured bus. Set
`VL53L8CX_I2C_DEVICE` or `VL53L8CX_SPI_DEVICE` to the device path that
matches the current wiring and explicitly select the hardware tests.

```sh
VL53L8CX_I2C_DEVICE=/dev/i2c-7 python -m pytest -m hardware
VL53L8CX_SPI_DEVICE=/dev/spidev1.0 python -m pytest -m hardware
```

## Build artifacts

Run `python -m build` from the repository root to build a source distribution
and a wheel from it. Both artifacts are written to `dist/`. The source
distribution includes the C sources, the ST ULD patch, documentation, and
tests. The wheel contains a platform-specific CPython extension. Both
distributions include the project's MIT license and the bundled ULD's ST
license notices.

## Test an installed wheel

With a single wheel in `dist/`, run the following in the development
environment. This reinstalls the package from the wheel and runs the test
suite against that installation.

```sh
python -m pip install --force-reinstall --no-deps dist/*.whl
python -m pytest
```

The GitHub Actions workflow runs Ruff and `clang-format`, builds the
distribution, and tests the installed wheel on Ubuntu 24.04 with Python
3.13 on x86_64 and aarch64.

## Documentation in feature PRs

Review the documentation as part of each feature change.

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
