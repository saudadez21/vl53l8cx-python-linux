from importlib import import_module


def test_import_installed_package() -> None:
    import_module("vl53l8cx")
