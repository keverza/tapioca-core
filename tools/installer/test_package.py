"""Offline packaging boundaries: no user installation or network needed."""

import importlib.util
import io
import json
import zipfile
from pathlib import Path

import pytest

SPEC = importlib.util.spec_from_file_location(
    "installer_package",
    Path(__file__).with_name("package.py"),
)
package = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(package)


@pytest.mark.parametrize("path", ["../escape", "C:/escape", "/absolute", "a/../../b"])
def test_archive_rejects_paths_outside_staging(tmp_path, path):
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, "w") as archive:
        archive.writestr(path, "not a runtime file")
    buffer.seek(0)
    with pytest.raises(ValueError, match="safe relative"):
        package.extract(buffer, tmp_path)
    assert not list(tmp_path.iterdir())


def test_staging_copies_only_selected_payload_and_commands(tmp_path, monkeypatch):
    build = tmp_path / "build"
    build.mkdir()
    for name in package.NATIVE_FILES:
        (build / name).write_bytes(b"runtime")
    (build / "debug.pdb").write_bytes(b"debug")
    for namespace in ("evp", "tapioca"):
        root = build / "PyPackage" / namespace
        root.mkdir(parents=True)
        (root / "__init__.py").write_text("")
        (root / "test_secret.py").write_text("not shipped")
        (root / "real_module.py").write_text("")
    commands = tmp_path / "Selected"
    commands.mkdir()
    (commands / "command.py").write_text("import math")
    (commands / "private_notes.txt").write_text("not shipped")
    profile = {
        "commands": [
            {"name": "Selected", "source": "Selected", "files": ["command.py"]},
        ]
    }
    stage = tmp_path / "stage"
    package.stage_payload(build, stage, profile, tmp_path)
    assert (stage / "Commands/Selected/command.py").is_file()
    assert not list(stage.rglob("*.pdb"))
    assert not list(stage.rglob("test_*"))
    assert not list(stage.rglob("private_notes.txt"))
    assert (stage / "AddOn/PyPackage/tapioca/real_module.py").is_file()
    assert (stage / "AddOn/curated-commands.txt").read_text() == "Selected\n"
    manifest = package.write_manifest(stage, "1.2.3", "abc", {}, profile)
    saved = json.loads((stage / "AddOn/release.json").read_text())
    assert saved == manifest
    for entry in manifest["files"]:
        path = stage / entry["path"]
        assert package.digest(path) == entry["sha256"]
        assert path.stat().st_size == entry["size"]


def test_download_rejects_modified_cache_without_using_network(tmp_path):
    entry = {"url": "https://invalid.example/runtime.zip", "sha256": "0" * 64}
    (tmp_path / ("0" * 16 + "-runtime.zip")).write_bytes(b"modified")
    with pytest.raises(ValueError, match="Corrupt cached"):
        package.download(entry, tmp_path)


def test_numpy_runtime_excludes_developer_files_but_keeps_licenses():
    for name in ("numpy/_core/include/numpy.h", "numpy/_core/x.lib", "numpy/tests/test_x.py"):
        assert not package.wheel_runtime_file(Path(name))
    for name in ("numpy/__init__.py", "numpy.libs/openblas.dll", "numpy-2.0.2.dist-info/LICENSE.txt"):
        assert package.wheel_runtime_file(Path(name))
    assert package.wheel_runtime_file(Path("numpy/_core/_multiarray_tests.cp312-win_amd64.pyd"))


def test_packaging_refuses_runtime_older_than_native_toolset(tmp_path):
    lock = {"vcredist": {"version": "14.44.35211.0"}}
    cache = tmp_path / "CMakeCache.txt"
    cache.write_text("CMAKE_GENERATOR_TOOLSET:INTERNAL=v143,version=14.44.35207\n")
    package.verify_toolset(tmp_path, lock)
    cache.write_text("CMAKE_GENERATOR_TOOLSET:INTERNAL=v143,version=14.50.35717\n")
    with pytest.raises(ValueError, match="older than the compiler"):
        package.verify_toolset(tmp_path, lock)
