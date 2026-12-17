import runpy
import sys
from pathlib import Path
from unittest.mock import Mock, call

import pytest

from vl53l8cx import sensor as sensor_module


@pytest.fixture
def backend(monkeypatch: pytest.MonkeyPatch) -> Mock:
    native = Mock()
    native.open.return_value.closed = False
    monkeypatch.setattr(sensor_module, "_native", native)
    return native


def run_example(name: str, *args: str) -> None:
    script = Path(__file__).resolve().parents[2] / "examples" / name
    with pytest.MonkeyPatch.context() as patch:
        patch.setattr(sys, "argv", [str(script), "/dev/mock", *args])
        runpy.run_path(str(script), run_name="__main__")


def test_change_address_without_gpio(backend: Mock) -> None:
    backend.probe.return_value = True
    run_example("change_i2c_address.py", "--address", "0x30", "--test-address", "0x2a")
    assert backend.mock_calls == [
        call.open("/dev/mock", "i2c", 0x30),
        call.open().set_i2c_address(0x2A),
        call.probe("/dev/mock", "i2c", 0x2A),
        call.open().set_i2c_address(0x30),
        call.open().close(),
        call.probe("/dev/mock", "i2c", 0x30),
    ]


def test_restore_address_after_failed_probe(backend: Mock) -> None:
    backend.probe.return_value = False
    with pytest.raises(SystemExit) as error:
        run_example("change_i2c_address.py", "--test-address", "0x2a")
    assert error.value.code == 1
    assert backend.open.return_value.set_i2c_address.call_args_list == [
        call(0x2A),
        call(0x29),
    ]


@pytest.mark.parametrize("address", ["0x07", "0x29", "0x78"])
def test_reject_invalid_test_address_before_open(backend: Mock, address: str) -> None:
    with pytest.raises(SystemExit) as error:
        run_example("change_i2c_address.py", "--test-address", address)
    assert error.value.code == 2
    backend.open.assert_not_called()


def test_control_lp_without_address_change(backend: Mock) -> None:
    session = backend.open.return_value
    session.read.return_value = ((100,) * 16, (5,) * 16, (1,) * 16)
    run_example(
        "control_lp.py", "--gpio-chip", "/dev/gpiochip0", "--gpio-offset", "312"
    )
    assert session.set_lp.call_args_list == [call(False), call(True)]
    session.set_i2c_address.assert_not_called()
    session.read.assert_called_once()
