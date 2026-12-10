import errno
from dataclasses import FrozenInstanceError
from pathlib import Path

import pytest

from vl53l8cx import VL53L8CX, RangingFrame, _native
from vl53l8cx import sensor as sensor_module

type NativeFrame = tuple[tuple[int, ...], tuple[int, ...], tuple[int, ...]]


class _FakeSensor:
    def __init__(self) -> None:
        self.closed = False
        self.ranging = False
        self.settings: tuple[int, int] | None = None
        self.polls = 0
        self.frame: NativeFrame | None = None
        self.read_error: OSError | None = None

    def start(self, resolution: int, frequency_hz: int) -> None:
        self.settings = (resolution, frequency_hz)
        self.ranging = True

    def read_if_ready(self) -> NativeFrame | None:
        self.polls += 1
        if self.read_error is not None:
            raise self.read_error
        return self.frame

    def stop(self) -> None:
        self.ranging = False

    def close(self) -> None:
        self.ranging = False
        self.closed = True


@pytest.fixture
def backend(monkeypatch: pytest.MonkeyPatch) -> _FakeSensor:
    sensor = _FakeSensor()
    monkeypatch.setattr(_native, "I2CSensor", lambda device, address: sensor)
    return sensor


def test_ranging_frame_preserves_native_data(backend: _FakeSensor) -> None:
    distances = (-1, *range(250, 265))
    statuses = (255,) + (5,) * 15
    counts = (0,) + (1,) * 15
    backend.frame = (distances, statuses, counts)

    with VL53L8CX("/dev/mock-i2c") as sensor:
        sensor.start()
        assert backend.settings == (16, 5)
        frame = sensor.read(timeout=0)
        sensor.stop()
        assert not backend.ranging

    assert sensor.closed
    assert isinstance(frame, RangingFrame)
    assert frame.resolution == 16
    assert frame.distance_mm == distances
    assert frame.target_status == statuses
    assert frame.target_count == counts
    with pytest.raises(FrozenInstanceError):
        frame.resolution = 64


def test_zero_timeout_polls_once(backend: _FakeSensor) -> None:
    with VL53L8CX("/dev/mock-i2c") as sensor:
        sensor.start()
        with pytest.raises(TimeoutError):
            sensor.read(timeout=0)

    assert backend.polls == 1
    assert sensor.closed


def test_polling_stops_at_deadline(
    backend: _FakeSensor, monkeypatch: pytest.MonkeyPatch
) -> None:
    now = 0.0

    def advance_clock(seconds: float) -> None:
        nonlocal now
        now += seconds

    monkeypatch.setattr(sensor_module, "monotonic", lambda: now)
    monkeypatch.setattr(sensor_module, "sleep", advance_clock)

    with VL53L8CX("/dev/mock-i2c") as sensor:
        sensor.start()
        with pytest.raises(TimeoutError):
            sensor.read(timeout=0.012)

    assert now == pytest.approx(0.012)
    assert backend.polls > 1


@pytest.mark.parametrize("timeout", [-1.0, float("inf"), float("nan")])
def test_invalid_timeout_does_not_poll(backend: _FakeSensor, timeout: float) -> None:
    with VL53L8CX("/dev/mock-i2c") as sensor:
        sensor.start()
        with pytest.raises(ValueError):
            sensor.read(timeout=timeout)

    assert backend.polls == 0


def test_context_closes_after_frame_read_error(backend: _FakeSensor) -> None:
    backend.read_error = OSError(errno.EIO, "bus read failed")

    with pytest.raises(OSError) as error, VL53L8CX("/dev/mock-i2c") as sensor:
        sensor.start()
        sensor.read(timeout=0)

    assert error.value.errno == errno.EIO
    assert sensor.closed
    assert not backend.ranging


def test_constructor_reports_missing_i2c_adapter(tmp_path: Path) -> None:
    device = tmp_path / "missing-i2c"

    with pytest.raises(FileNotFoundError) as error:
        VL53L8CX(device)

    assert error.value.errno == errno.ENOENT
    assert error.value.filename == str(device)
