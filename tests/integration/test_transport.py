import os
import shlex
import subprocess
import sysconfig
from pathlib import Path


def test_linux_register_transactions(tmp_path: Path) -> None:
    root = Path(__file__).resolve().parents[2]
    compiler = shlex.split(os.environ.get("CC") or sysconfig.get_config_var("CC"))
    binary = tmp_path / "transport-mock"
    subprocess.run(
        [
            *compiler,
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-I",
            "native",
            "-I",
            "vendor/STSW-IMG040/inc",
            "native/platform.c",
            "native/outputs.c",
            "native/gpio.c",
            "native/i2c.c",
            "native/spi.c",
            "vendor/STSW-IMG040/src/vl53l8cx_api.c",
            "vendor/STSW-IMG040/src/vl53l8cx_plugin_xtalk.c",
            "tests/native/transport_mock.c",
            "-Wl,--wrap=ioctl",
            "-o",
            binary,
        ],
        cwd=root,
        check=True,
    )
    subprocess.run([binary], check=True)
