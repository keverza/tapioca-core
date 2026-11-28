"""Build an offline Windows installation ZIP from explicit runtime inputs.

Network access belongs to this build step, never to the resulting installer.
Private command and integration selections are supplied by an external profile.
"""

import argparse
import hashlib
import io
import json
import re
import shutil
import subprocess
import urllib.parse
import urllib.request
import zipfile
from pathlib import Path, PurePosixPath

HERE = Path(__file__).resolve().parent
CORE = HERE.parents[1]
NATIVE_FILES = (
    "Tapioca.apx",
    "EvPPy.dll",
    "TapiocaDxrWorker.exe",
    "dxcompiler.dll",
    "dxil.dll",
)
INSTALLER_FILES = (
    "Install.cmd",
    "Uninstall.cmd",
    "Install-Tapioca.ps1",
    "Offline-Common.ps1",
    "Offline-Registration.ps1",
    "Offline-Prerequisites.ps1",
    "Offline-Operations.ps1",
    "INSTALL.txt",
)


def digest(path, algorithm="sha256"):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, algorithm).hexdigest()


def download(entry, cache):
    algorithm = "sha512" if "sha512" in entry else "sha256"
    expected = entry[algorithm]
    name = Path(urllib.parse.urlparse(entry["url"]).path).name
    target = cache / f"{expected[:16]}-{name}"
    if not target.exists():
        cache.mkdir(parents=True, exist_ok=True)
        partial = target.with_suffix(".partial")
        print(f"Downloading {name}", flush=True)
        try:
            urllib.request.urlretrieve(entry["url"], partial)
            if digest(partial, algorithm) != expected:
                raise ValueError(f"Checksum mismatch: {name}; update the lock deliberately")
            partial.replace(target)
        finally:
            partial.unlink(missing_ok=True)
    if digest(target, algorithm) != expected:
        raise ValueError(f"Corrupt cached input: {target}")
    return target


def safe_relative(value):
    path = PurePosixPath(value.replace("\\", "/"))
    if path.is_absolute() or ".." in path.parts or ":" in str(path) or not path.parts:
        raise ValueError(f"Expected a safe relative path: {value}")
    return Path(*path.parts)


def wheel_runtime_file(relative):
    """Keep wheel runtime modules, binaries, metadata and license notices."""
    # NumPy 2.0.2's _add_newdocs imports this binary during ordinary startup.
    if relative.name.startswith("_multiarray_tests.") and relative.suffix == ".pyd":
        return True
    if any(part in ("tests", "include", "_pyinstaller", "f2py") for part in relative.parts):
        return False
    if relative.name.startswith("test_") or "_tests." in relative.name:
        return False
    if relative.suffix.lower() in (
        ".lib",
        ".h",
        ".c",
        ".cpp",
        ".pyx",
        ".pxd",
        ".f",
        ".f90",
    ):
        return False
    return True


def extract(archive, destination, predicate=None):
    with zipfile.ZipFile(archive) as bundle:
        for item in bundle.infolist():
            relative = safe_relative(item.filename)
            if predicate and not predicate(relative):
                continue
            target = destination / relative
            if item.is_dir():
                target.mkdir(parents=True, exist_ok=True)
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                with bundle.open(item) as source, target.open("wb") as output:
                    shutil.copyfileobj(source, output)


def copy_file(source, destination):
    if not source.is_file() or source.is_symlink():
        raise ValueError(f"Required regular runtime file missing: {source}")
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, destination)


def prepare_runtime(lock, cache, target):
    extract(download(lock["python"], cache), target)
    extract(io.BytesIO((target / "python312.zip").read_bytes()), target / "Lib")
    (target / "python312.zip").unlink()
    (target / "python312._pth").unlink()
    (target / "DLLs").mkdir()
    for extension in target.glob("*.pyd"):
        extension.replace(target / "DLLs" / extension.name)
    site = target / "Lib" / "site-packages"
    site.mkdir(parents=True, exist_ok=True)
    extract(download(lock["numpy"], cache), site, wheel_runtime_file)
    (target / ".tapioca-runtime").write_text("Tapioca CPython 3.12 x64\n")
    # The curated runtime is repaired by the offline installer, not pip reset.
    (target / ".tapioca-managed").write_text("numpy==2.0.2\n")
    subprocess.run(
        [
            str(target / "python.exe"),
            "-I",
            "-B",
            "-c",
            "import sys,struct,ssl,ctypes,numpy; "
            "assert sys.version_info[:3] == (3,12,10); "
            "assert struct.calcsize('P') == 8; "
            "assert numpy.__version__ == '2.0.2'; "
            "assert numpy.linalg.det(numpy.eye(3)) == 1",
        ],
        check=True,
    )


def stage_payload(build, stage, profile, profile_dir):
    addon = stage / "AddOn"
    for name in NATIVE_FILES:
        copy_file(build / name, addon / name)
    # Only importable runtime modules: no build tree, test suite or local overlay.
    package = build / "PyPackage"
    for namespace in ("evp", "tapioca"):
        copy_file(package / namespace / "__init__.py", addon / "PyPackage" / namespace / "__init__.py")
        for source in sorted((package / namespace).rglob("*.py")):
            relative = source.relative_to(package)
            if any(part in ("tests", "__pycache__") for part in relative.parts):
                continue
            if source.name.startswith("test_"):
                continue
            copy_file(source, addon / "PyPackage" / relative)
    for entry in profile["commands"]:
        folder = safe_relative(entry["name"])
        for name in entry["files"]:
            relative = safe_relative(name)
            copy_file((profile_dir / entry["source"]).resolve() / relative, stage / "Commands" / folder / relative)
        if not (stage / "Commands" / folder / "command.py").is_file():
            raise ValueError(f"Command entry point missing: {folder}")
    for entry in profile.get("files", []):
        relative = safe_relative(entry["source"])
        destination = safe_relative(entry["destination"])
        copy_file(build / relative, addon / destination)
    for name in ("LICENSE", "NOTICE"):
        copy_file(CORE / name, addon / name)
    (addon / "curated-commands.txt").write_text(
        "\n".join(entry["name"] for entry in profile["commands"]) + "\n",
        encoding="utf-8",
    )
    for name in INSTALLER_FILES:
        copy_file(HERE / name, stage / name)


def write_manifest(stage, version, commit, lock, profile):
    files = []
    for path in sorted(stage.rglob("*")):
        if path.is_file():
            relative = path.relative_to(stage)
            files.append(
                {
                    "path": relative.as_posix(),
                    "size": path.stat().st_size,
                    "sha256": digest(path),
                    "component": relative.parts[0],
                }
            )
    manifest = {
        "product": "Tapioca",
        "version": version,
        "archicad": 29,
        "coreCommit": commit,
        "runtimeInputs": lock,
        "commands": [entry["name"] for entry in profile["commands"]],
        "files": files,
    }
    (stage / "AddOn" / "release.json").write_text(
        json.dumps(manifest, indent=2) + "\n",
        encoding="utf-8",
    )
    return manifest


def verify_toolset(build, lock):
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8")
    match = re.search(r"CMAKE_GENERATOR_TOOLSET:[^=]+=.*version=(\d+\.\d+\.\d+)", cache)
    if not match:
        raise ValueError("Cannot verify the built MSVC toolset from CMakeCache.txt")
    compiler = tuple(map(int, match.group(1).split(".")))
    redistributable = tuple(map(int, lock["vcredist"]["version"].split(".")))[:3]
    if compiler > redistributable:
        raise ValueError("Bundled VC++ runtime is older than the compiler; update runtime-lock.json")


def verify_commands(stage, profile):
    for entry in profile["commands"]:
        folder = stage / "Commands" / safe_relative(entry["name"])
        subprocess.run(
            [
                str(stage / "runtime/python.exe"),
                "-I",
                "-B",
                "-c",
                "import runpy,sys; "
                "sys.path[:0]=[sys.argv[1],sys.argv[2]]; "
                "command=runpy.run_path(sys.argv[2]+'/command.py'); "
                "assert getattr(command['run'],'__evp_command__',None) is not None",
                str(stage / "AddOn/PyPackage"),
                str(folder),
            ],
            check=True,
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", type=Path, required=True)
    parser.add_argument("--build", type=Path, default=CORE / "AddOn/EvP/build_29")
    parser.add_argument("--cache", type=Path, default=CORE / "dist/installer-cache")
    parser.add_argument("--stage-only", action="store_true")
    args = parser.parse_args()
    profile_path = args.profile.resolve()
    profile = json.loads(profile_path.read_text(encoding="utf-8"))
    lock = json.loads((HERE / "runtime-lock.json").read_text())
    lock.update(profile.get("prerequisites", {}))
    verify_toolset(args.build.resolve(), lock)
    version_header = CORE / "AddOn/EvP/Sources/AddOn/AddOnVersion.hpp"
    version = re.search(r'#define ADDON_VERSION\s+"([^"]+)"', version_header.read_text()).group(1)
    commit = subprocess.check_output(
        ["git", "-C", str(CORE), "rev-parse", "HEAD"],
        text=True,
    ).strip()
    stage = CORE / "dist/installer-stage"
    if stage.exists():
        if stage.is_symlink() or stage.is_junction():
            raise ValueError(f"Refusing linked staging directory: {stage}")
        shutil.rmtree(stage)
    stage.mkdir(parents=True)
    stage_payload(args.build.resolve(), stage, profile, profile_path.parent)
    prepare_runtime(lock, args.cache, stage / "runtime")
    verify_commands(stage, profile)
    for name, entry in lock.items():
        if name not in ("python", "numpy"):
            copy_file(download(entry, args.cache), stage / "Prerequisites" / f"{name}.exe")
    write_manifest(stage, version, commit, lock, profile)
    if not args.stage_only:
        archive = CORE / "dist" / f"Tapioca-AC29-{version}-{commit[:8]}-x64-Offline.zip"
        with zipfile.ZipFile(archive.with_suffix(".partial"), "w", zipfile.ZIP_DEFLATED, compresslevel=6) as bundle:
            for path in sorted(stage.rglob("*")):
                if path.is_file():
                    bundle.write(path, Path("Tapioca") / path.relative_to(stage))
        archive.with_suffix(".partial").replace(archive)
        print(f"Offline installer: {archive}", flush=True)
    print(f"Offline package staged at {stage}", flush=True)


if __name__ == "__main__":
    main()
