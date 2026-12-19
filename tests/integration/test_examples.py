import runpy
import sys
from pathlib import Path
from unittest.mock import Mock, call

import pytest

from vl53l8cx import I2C, SPI, MotionConfig, Output, RangingConfig, TargetOrder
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


def frame_data(grid_size: int, first_distance: int = 100) -> dict[str, object]:
    zones = grid_size**2
    return {
        "grid_size": grid_size,
        "target_slots": 1,
        "silicon_temperature_c": 24,
        "distance_mm": tuple((first_distance + zone,) for zone in range(zones)),
        "target_status": ((5,),) * zones,
        "target_count": (1,) * zones,
    }


@pytest.mark.parametrize("name", ["range_i2c.py", "range_spi.py"])
@pytest.mark.parametrize(
    ("args", "expected"),
    [((), 5.0), (("--timeout", "2.75"), 2.75), (("--timeout", "0"), 0.0)],
)
def test_frame_timeout(
    backend: Mock,
    capsys: pytest.CaptureFixture[str],
    name: str,
    args: tuple[str, ...],
    expected: float,
) -> None:
    session = backend.open.return_value
    session.read.side_effect = [frame_data(8, 200), frame_data(8)]
    run_example(name, "--grid-size", "8", "--integration-time-ms", "500", *args)
    session.start.assert_called_once()
    assert session.read.call_args_list == [call(expected), call(expected)]
    lines = capsys.readouterr().out.splitlines()
    assert len(lines) == 64
    assert lines[63] == "zone 63:  163 mm  status=  5  targets=1"


@pytest.mark.parametrize("name", ["range_i2c.py", "range_spi.py"])
@pytest.mark.parametrize("timeout", ["-1", "nan", "inf"])
def test_reject_invalid_timeout_before_open(
    backend: Mock, name: str, timeout: str
) -> None:
    with pytest.raises(SystemExit) as error:
        run_example(name, "--timeout", timeout)
    assert error.value.code == 2
    backend.open.assert_not_called()


@pytest.mark.parametrize(
    ("bus", "args", "option"),
    [
        ("i2c", (), I2C().address),
        ("i2c", ("--address", "0x2a"), 0x2A),
        ("spi", (), SPI().speed_hz),
        ("spi", ("--speed-hz", "1000000"), 1_000_000),
    ],
)
def test_selected_outputs(
    backend: Mock,
    capsys: pytest.CaptureFixture[str],
    bus: str,
    args: tuple[str, ...],
    option: int,
) -> None:
    session = backend.open.return_value
    extra_outputs = {
        "signal_per_spad_kcps": ((42,),) * 64,
        "range_sigma_mm": ((7,),) * 64,
    }
    session.read.side_effect = [
        {**frame_data(8, 200), **extra_outputs},
        {**frame_data(8), **extra_outputs, "target_count": (0,) + (1,) * 63},
    ]
    run_example("range_outputs.py", "--bus", bus, "--grid-size", "8", *args)
    backend.open.assert_called_once_with("/dev/mock", bus, option, 1)
    session.start.assert_called_once_with(
        RangingConfig(
            grid_size=8,
            outputs=Output.DEFAULT | Output.SIGNAL_PER_SPAD | Output.RANGE_SIGMA,
        )
    )
    lines = capsys.readouterr().out.splitlines()
    assert len(lines) == 65
    assert lines[0] == "Silicon temperature: 24 C"
    assert lines[1] == "zone  0: targets=0"
    assert lines[-1] == (
        "zone 63:  163 mm  status=  5  targets=1  signal=42 kcps/SPAD  sigma=7 mm"
    )


@pytest.mark.parametrize(
    ("bus", "args", "option", "grid_size", "motion"),
    [
        ("i2c", ("--address", "0x2a"), 0x2A, 4, None),
        (
            "spi",
            ("--speed-hz", "1000000", "--window-mm", "600", "1800"),
            1_000_000,
            8,
            MotionConfig(min_distance_mm=600, max_distance_mm=1800),
        ),
    ],
)
def test_motion_groups(
    backend: Mock,
    capsys: pytest.CaptureFixture[str],
    bus: str,
    args: tuple[str, ...],
    option: int,
    grid_size: int,
    motion: MotionConfig | None,
) -> None:
    session = backend.open.return_value
    session.read.side_effect = [
        {
            "grid_size": grid_size,
            "target_slots": 1,
            "silicon_temperature_c": 24,
            "motion": {
                "aggregates": values,
                "global_indicator_1": 0,
                "global_indicator_2": 0,
                "status": 0,
                "detected_aggregates": 0,
            },
        }
        for values in ((0,) * 16, tuple(range(16)))
    ]
    run_example("range_motion.py", "--bus", bus, "--grid-size", str(grid_size), *args)
    backend.open.assert_called_once_with("/dev/mock", bus, option, 1)
    session.start.assert_called_once_with(
        RangingConfig(grid_size=grid_size, outputs=Output.MOTION, motion=motion)
    )
    side = grid_size // 4
    assert capsys.readouterr().out.splitlines() == [
        f"Motion ({side}x{side} zones per group):",
        "    0     1     2     3",
        "    4     5     6     7",
        "    8     9    10    11",
        "   12    13    14    15",
    ]


@pytest.mark.parametrize(
    ("bus", "option"), [("i2c", I2C().address), ("spi", SPI().speed_hz)]
)
def test_multiple_targets(
    backend: Mock,
    capsys: pytest.CaptureFixture[str],
    bus: str,
    option: int,
) -> None:
    session = backend.open.return_value
    frame = {
        "grid_size": 4,
        "target_slots": 2,
        "silicon_temperature_c": 24,
        "target_count": (0, 1, 3, 2) + (0,) * 12,
        "distance_mm": ((900, 150),) * 16,
        "target_status": ((255, 255), (5, 5), (5, 5), (9, 5)) + ((255, 255),) * 12,
    }
    session.read.side_effect = [{**frame, "target_count": (0,) * 16}, frame]
    run_example("range_multi_target.py", "--bus", bus)
    backend.open.assert_called_once_with("/dev/mock", bus, option, 2)
    session.start.assert_called_once_with(
        RangingConfig(target_order=TargetOrder.STRONGEST)
    )
    lines = capsys.readouterr().out.splitlines()
    assert lines == [
        "zone  0: targets=0",
        "zone  1: targets=1",
        "  slot 0: 900 mm",
        "zone  2: targets=3",
        "  slot 0: 900 mm",
        "  slot 1: 150 mm",
        "zone  3: targets=2",
        "  slot 0: status=9",
        "  slot 1: 150 mm",
        *(f"zone {zone:2}: targets=0" for zone in range(4, 16)),
    ]


@pytest.mark.parametrize(
    ("bus", "args", "option"),
    [
        ("i2c", ("--address", "0x2a"), 0x2A),
        ("spi", ("--speed-hz", "1000000"), 1_000_000),
    ],
)
def test_multi_target_options(
    backend: Mock,
    capsys: pytest.CaptureFixture[str],
    bus: str,
    args: tuple[str, ...],
    option: int,
) -> None:
    session = backend.open.return_value
    session.read.return_value = {
        "grid_size": 8,
        "target_slots": 4,
        "silicon_temperature_c": 24,
        "target_count": (0,) * 63 + (4,),
        "distance_mm": ((150, 900, 1600, 2300),) * 64,
        "target_status": ((5, 5, 5, 5),) * 64,
    }
    run_example(
        "range_multi_target.py",
        "--bus",
        bus,
        "--grid-size",
        "8",
        "--target-slots",
        "4",
        "--target-order",
        "closest",
        *args,
    )
    backend.open.assert_called_once_with("/dev/mock", bus, option, 4)
    session.start.assert_called_once_with(
        RangingConfig(grid_size=8, target_order=TargetOrder.CLOSEST)
    )
    assert capsys.readouterr().out.splitlines()[-5:] == [
        "zone 63: targets=4",
        "  slot 0: 150 mm",
        "  slot 1: 900 mm",
        "  slot 2: 1600 mm",
        "  slot 3: 2300 mm",
    ]


@pytest.mark.parametrize(
    ("name", "option", "value"),
    [
        ("range_outputs.py", "--target-slots", "2"),
        ("range_multi_target.py", "--target-slots", "0"),
        ("range_multi_target.py", "--target-slots", "5"),
        ("range_multi_target.py", "--target-order", "farthest"),
    ],
)
def test_reject_invalid_target_options(
    backend: Mock, name: str, option: str, value: str
) -> None:
    with pytest.raises(SystemExit) as error:
        run_example(name, "--bus", "spi", option, value)
    assert error.value.code == 2
    backend.open.assert_not_called()


@pytest.mark.parametrize(
    ("name", "args", "prefix"),
    [
        ("range_interrupt.py", ("--bus", "spi"), []),
        ("range_sync.py", ("--bus", "spi"), []),
        ("control_lp.py", (), ["LP driven low", "LP driven high"]),
    ],
)
def test_gpio_distances(
    backend: Mock,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
    name: str,
    args: tuple[str, ...],
    prefix: list[str],
) -> None:
    session = backend.open.return_value
    monkeypatch.setattr("time.sleep", session.sleep)
    session.read.side_effect = [
        frame_data(4),
        {
            **frame_data(4, 250),
            "target_status": ((255,), (5,), (6,)) + ((5,),) * 13,
            "target_count": (0,) + (1,) * 15,
        },
    ]
    run_example(name, *args, "--gpio-chip", "/dev/gpiochip0", "--gpio-offset", "33")
    session.start.assert_called_once()
    if name == "range_sync.py":
        config = RangingConfig(external_sync=True)
        assert session.mock_calls == [
            call.start(config),
            call.trigger(),
            call.read(1.0),
            call.sleep(1 / config.frequency_hz),
            call.trigger(),
            call.read(1.0),
            call.close(),
        ]
    assert capsys.readouterr().out.splitlines() == [
        *prefix,
        "Zone 0: status 255",
        "Zone 1: 251 mm",
        "Zone 2: status 6",
        *(f"Zone {zone}: {250 + zone} mm" for zone in range(3, 16)),
    ]


@pytest.mark.parametrize(
    ("bus", "args", "option"),
    [
        ("i2c", ("--address", "0x2a"), 0x2A),
        ("spi", ("--speed-hz", "1000000"), 1_000_000),
    ],
)
def test_sleep_wake(
    backend: Mock,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
    bus: str,
    args: tuple[str, ...],
    option: int,
) -> None:
    session = backend.open.return_value
    monkeypatch.setattr("time.sleep", session.pause)
    session.read.side_effect = [
        frame_data(8),
        frame_data(8, 200),
        frame_data(8),
        {**frame_data(8, 300), "target_status": ((4,),) + ((5,),) * 63},
    ]
    run_example("sleep_wake.py", "--bus", bus, "--grid-size", "8", *args)
    backend.open.assert_called_once_with("/dev/mock", bus, option, 1)
    config = RangingConfig(grid_size=8)
    assert session.mock_calls == [
        call.start(config),
        call.read(1.0),
        call.read(1.0),
        call.stop(),
        call.sleep(),
        call.pause(1),
        call.wake(),
        call.start(config),
        call.read(1.0),
        call.read(1.0),
        call.close(),
    ]
    assert capsys.readouterr().out.splitlines() == [
        f"Before sleep (mm): {list(range(200, 264))}",
        f"After wake (mm): {[None, *range(301, 364)]}",
    ]


_XTALK_ARGS = (
    "--distance-mm",
    "750",
    "--reflectance-percent",
    "5",
    "--samples",
    "8",
)


@pytest.mark.parametrize(
    ("bus", "args", "option"),
    [
        ("i2c", ("--address", "0x2a"), 0x2A),
        ("spi", ("--speed-hz", "1000000"), 1_000_000),
    ],
)
def test_calibrate_xtalk(
    backend: Mock,
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
    bus: str,
    args: tuple[str, ...],
    option: int,
) -> None:
    path = tmp_path / "xtalk.bin"
    data = bytes(range(256)) * 3 + bytes(8)
    session = backend.open.return_value
    session.get_xtalk_calibration.return_value = data
    session.read.side_effect = [
        frame_data(4),
        {**frame_data(4, 200), "target_status": ((6,),) + ((5,),) * 15},
    ]
    run_example(
        "calibrate_xtalk.py", "--bus", bus, *args, "--save", str(path), *_XTALK_ARGS
    )
    assert path.read_bytes() == data
    assert backend.mock_calls == [
        call.open("/dev/mock", bus, option, 1),
        call.open().calibrate_xtalk(750, 5, 8),
        call.open().get_xtalk_calibration(),
        call.open().close(),
        call.open("/dev/mock", bus, option, 1),
        call.open().set_xtalk_calibration(data),
        call.open().start(RangingConfig()),
        call.open().read(1.0),
        call.open().read(1.0),
        call.open().close(),
    ]
    assert capsys.readouterr().out.splitlines() == [
        f"Saved 776 bytes to {path}",
        f"Distances (mm): {[None, *range(201, 216)]}",
    ]


def test_load_xtalk_without_calibrating(backend: Mock, tmp_path: Path) -> None:
    path = tmp_path / "xtalk.bin"
    path.write_bytes(bytes(776))
    session = backend.open.return_value
    session.read.return_value = frame_data(4)
    run_example("calibrate_xtalk.py", "--bus", "spi", "--load", str(path))
    session.calibrate_xtalk.assert_not_called()
    session.set_xtalk_calibration.assert_called_once_with(path.read_bytes())
    session.start.assert_called_once_with(RangingConfig())


@pytest.mark.parametrize(
    "args",
    [
        ("--save", "new.bin", "--distance-mm", "600"),
        ("--load", "saved.bin", "--samples", "4"),
        ("--save", "saved.bin", *_XTALK_ARGS),
    ],
)
def test_reject_invalid_xtalk_options_before_open(
    backend: Mock,
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    args: tuple[str, ...],
) -> None:
    monkeypatch.chdir(tmp_path)
    path = tmp_path / "saved.bin"
    path.write_bytes(b"existing")
    with pytest.raises(SystemExit) as error:
        run_example("calibrate_xtalk.py", "--bus", "i2c", *args)
    assert error.value.code == 2
    backend.open.assert_not_called()
    assert path.read_bytes() == b"existing"


def test_change_address_without_gpio(backend: Mock) -> None:
    backend.probe.return_value = True
    run_example("change_i2c_address.py", "--address", "0x30", "--test-address", "0x2a")
    assert backend.mock_calls == [
        call.open("/dev/mock", "i2c", 0x30, 1),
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
    session.read.side_effect = [frame_data(4), frame_data(4, 250)]
    run_example(
        "control_lp.py", "--gpio-chip", "/dev/gpiochip0", "--gpio-offset", "312"
    )
    assert session.mock_calls == [
        call.set_lp(False),
        call.set_lp(True),
        call.start(RangingConfig()),
        call.read(1.0),
        call.read(1.0),
        call.close(),
    ]
