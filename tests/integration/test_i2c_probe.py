import errno
import os
from pathlib import Path

import pytest

from vl53l8cx import probe_i2c


@pytest.mark.parametrize("address", [-1, 0x07, 0x78, 0x80, 1 << 80])
def test_probe_rejects_reserved_or_out_of_range_address(
    tmp_path: Path, address: int
) -> None:
    with pytest.raises(ValueError):
        probe_i2c(tmp_path / "missing", address=address)


@pytest.mark.parametrize("address", ["0x29", 41.0])
def test_probe_rejects_non_integer_address(
    tmp_path: Path, address: str | float
) -> None:
    with pytest.raises(TypeError):
        probe_i2c(tmp_path / "missing", address=address)


def test_probe_rejects_embedded_nul_in_device_path(tmp_path: Path) -> None:
    with pytest.raises(ValueError):
        probe_i2c(f"{tmp_path / 'missing'}\x00")


def test_probe_preserves_open_error_and_device_path(tmp_path: Path) -> None:
    device = tmp_path / "missing"

    with pytest.raises(FileNotFoundError, match="open I2C adapter:") as error:
        probe_i2c(device)

    assert error.value.errno == errno.ENOENT
    assert os.fsdecode(error.value.filename) == str(device)


def test_probe_closes_device_after_ioctl_failure(tmp_path: Path) -> None:
    fd_directory = Path("/proc/self/fd")
    if not fd_directory.is_dir():
        pytest.skip("checking open file descriptors requires procfs")

    device = tmp_path / "regular-file"
    device.touch()
    before = set(fd_directory.iterdir())

    for _ in range(16):
        with pytest.raises(OSError) as error:
            probe_i2c(device)

        assert error.value.errno == errno.ENOTTY
        assert os.fsdecode(error.value.filename) == str(device)

    assert set(fd_directory.iterdir()) == before
