"""Exercise the actual PowerShell installer with isolated files and HKCU keys."""

import hashlib
import json
import os
import shutil
import subprocess
import uuid
from pathlib import Path

import pytest

winreg = pytest.importorskip("winreg")
POWERSHELL = shutil.which("powershell")
pytestmark = pytest.mark.skipif(not POWERSHELL, reason="Windows PowerShell required")
HERE = Path(__file__).parent
SCRIPTS = ("Offline-Common.ps1", "Offline-Registration.ps1", "Offline-Prerequisites.ps1", "Offline-Operations.ps1")
INSTALLER_FILES = ("Install.cmd", "Uninstall.cmd", "Install-Tapioca.ps1", *SCRIPTS, "INSTALL.txt")


def quote(value):
    return "'" + str(value).replace("'", "''") + "'"


def write(root, name, content="fixture"):
    path = root / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content, encoding="utf-8")
    return path


def manifest(root):
    files = [
        {
            "path": path.relative_to(root).as_posix(),
            "size": path.stat().st_size,
            "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
        }
        for path in root.rglob("*")
        if path.is_file() and path != root / "AddOn/release.json"
    ]
    write(
        root,
        "AddOn/release.json",
        json.dumps(
            {
                "product": "Tapioca",
                "archicad": 29,
                "version": "1.0.0",
                "coreCommit": "fixture",
                "commands": ["Example"],
                "runtimeInputs": {},
                "files": files,
            }
        ),
    )


@pytest.fixture
def release(tmp_path):
    root = tmp_path / "extracted package"
    for name in INSTALLER_FILES:
        root.mkdir(exist_ok=True)
        shutil.copy2(HERE / name, root)
    for name in (
        "AddOn/Tapioca.apx",
        "AddOn/EvPPy.dll",
        "AddOn/PyPackage/tapioca/__init__.py",
        "AddOn/curated-commands.txt",
        "runtime/python.exe",
        "runtime/python312.dll",
        "runtime/.tapioca-managed",
        "Commands/Example/command.py",
        "Commands/Example/helper.py",
    ):
        write(root, name)
    manifest(root)
    return root


def delete_registry(key):
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as handle:
        children = []
        while True:
            try:
                children.append(winreg.EnumKey(handle, len(children)))
            except OSError:
                break
    for child in children:
        delete_registry(key + "\\" + child)
    winreg.DeleteKey(winreg.HKEY_CURRENT_USER, key)


def write_list(profile, name, entries):
    with winreg.CreateKey(winreg.HKEY_CURRENT_USER, profile + "\\" + name) as key:
        winreg.SetValueEx(key, name + " Number", 0, winreg.REG_SZ, str(len(entries)))
        for index, entry in enumerate(entries, 1):
            winreg.SetValueEx(key, f"#{index}.", 0, winreg.REG_SZ, entry)


def read_list(profile, name):
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, profile + "\\" + name) as key:
        count, kind = winreg.QueryValueEx(key, name + " Number")
        assert kind == winreg.REG_SZ
        assert winreg.QueryInfoKey(key)[1] == int(count) + 1
        return [winreg.QueryValueEx(key, f"#{index}.")[0] for index in range(1, int(count) + 1)]


@pytest.fixture
def registry():
    root = "Software\\TapiocaInstallerTests\\" + uuid.uuid4().hex
    profile = root + "\\Archicad 29.0.0 FRA R1\\Add-On Manager"
    older = root + "\\Archicad 28.0.0 INT R1\\Add-On Manager"
    unrelated = [f"lan.flat:///C:/Other/{index}.apx" for index in range(12)]
    unrelated.append("lan.flat:///D:/Developer/Tapioca.apx")
    write_list(profile, "Include", unrelated)
    write_list(profile, "Disable", ["lan.flat:///C:/Disabled.apx"])
    write_list(older, "Include", unrelated)
    try:
        yield root, profile, older, unrelated
    finally:
        delete_registry(root)


def run(tmp_path, release, registry, switches="", *, setup="", command=None, running=False):
    root = tmp_path / "profilé with spaces" / "Local" / "Tapioca"
    load = "\n".join(". " + quote(release / name) for name in SCRIPTS)
    process = "[pscustomobject]@{Name='Archicad'}" if running else "@()"
    script = write(
        tmp_path,
        "run.ps1",
        (
            "$ErrorActionPreference = 'Stop'\n"
            "[Console]::OutputEncoding = New-Object Text.UTF8Encoding($false)\n"
            + load
            + "\n"
            + "function Assert-Archicad29Installed {}\n"
            + "function Install-OfflinePrerequisites {}\n"
            + "function Get-Process { [CmdletBinding()] param([string[]] $Name) "
            + process
            + " }\n"
            + setup
            + "\n"
            + (
                command
                or f"Invoke-TapiocaOffline -Source {quote(release)} "
                f"-RegistrationRoot {quote('HKCU:' + chr(92) + registry[0])} {switches}"
            )
        ),
    )
    # Windows PowerShell 5.1 needs a BOM for non-ASCII paths in source text.
    script.write_text(script.read_text(encoding="utf-8"), encoding="utf-8-sig")
    environment = dict(os.environ, LOCALAPPDATA=str(root.parent))
    # A Python child of PowerShell 7 must not pass its incompatible module path
    # to Windows PowerShell 5.1. Explorer/CMD normally starts with no such value.
    environment = {key: value for key, value in environment.items() if key.lower() != "psmodulepath"}
    result = subprocess.run(
        [POWERSHELL, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(script)],
        env=environment,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=60,
    )
    return result, root


def assert_ok(result):
    assert result.returncode == 0, result.stdout + result.stderr


def test_install_update_uninstall_preserve_commands_and_other_registrations(tmp_path, release, registry):
    result, root = run(tmp_path, release, registry)
    assert_ok(result)
    installed = root / "AddOn/Tapioca.apx"
    assert installed.read_text() == "fixture"
    assert (root / "Installer/Uninstall.cmd").is_file()
    assert (root / "logs/install.log").is_file()
    included = read_list(registry[1], "Include")
    assert included[:-1] == registry[3]
    assert "%C3%A9%20with%20spaces" in included[-1]
    assert read_list(registry[2], "Include") == registry[3]
    write(root, "Commands/Example/command.py", "# edited by user")
    write(root, "Commands/Custom/command.py", "# own command")
    (root / "Commands/Example/helper.py").unlink()
    # Duplicate owned registrations, including unescaped paths, are normalized.
    write_list(registry[1], "Include", included + [included[-1]])
    write_list(registry[1], "Disable", ["lan.flat:///C:/Disabled.apx", included[-1]])
    write(release, "AddOn/Tapioca.apx", "updated")
    manifest(release)
    result, _ = run(tmp_path, release, registry)
    assert_ok(result)
    assert installed.read_text() == "updated"
    assert read_list(registry[1], "Include") == included
    assert read_list(registry[1], "Disable") == ["lan.flat:///C:/Disabled.apx"]
    assert (root / "Commands/Example/command.py").read_text() == "# edited by user"
    assert not (root / "Commands/Example/helper.py").exists()
    # Uninstall works from the installed support scripts after the ZIP is deleted.
    shutil.rmtree(release)
    result, _ = run(tmp_path, root / "Installer", registry, "-Uninstall")
    assert_ok(result)
    assert not (root / "AddOn").exists()
    assert not (root / "runtime").exists()
    assert not (root / "Installer").exists()
    assert (root / "Commands/Custom/command.py").is_file()
    assert read_list(registry[1], "Include") == registry[3]


def test_failed_registration_restores_previous_payload_and_registry(tmp_path, release, registry):
    result, root = run(tmp_path, release, registry)
    assert_ok(result)
    before = read_list(registry[1], "Include")
    write(release, "AddOn/Tapioca.apx", "new version")
    manifest(release)
    injected = """
Set-Item Function:SavedRegistration -Value ${function:Set-AddonRegistration}
function Set-AddonRegistration($Snapshot, $Addon, [switch] $Remove) {
    SavedRegistration $Snapshot $Addon -Remove:$Remove
    throw 'injected registration failure'
}
"""
    result, _ = run(tmp_path, release, registry, setup=injected)
    assert result.returncode != 0
    assert "injected registration failure" in result.stderr
    assert (root / "AddOn/Tapioca.apx").read_text() == "fixture"
    assert read_list(registry[1], "Include") == before
    assert not (root / ".install-transaction").exists()


def test_interrupted_directory_swap_is_recovered_from_disk(tmp_path, release, registry):
    result, root = run(tmp_path, release, registry)
    assert_ok(result)
    before = read_list(registry[1], "Include")
    command = (
        f"$snapshot = @(Get-RegistrationSnapshot @(Get-AddonProfiles {quote('HKCU:' + chr(92) + registry[0])}))\n"
        f"Start-OfflineTransaction {quote(root)} $snapshot\n"
        f"New-Item -ItemType Directory {quote(root / 'AddOn')} | Out-Null\n"
        f"Set-Content {quote(root / 'AddOn/Tapioca.apx')} 'interrupted'\n"
    )
    result, _ = run(tmp_path, release, registry, command=command)
    assert_ok(result)
    result, _ = run(tmp_path, release, registry, command=f"Restore-OfflineTransaction {quote(root)}")
    assert_ok(result)
    assert (root / "AddOn/Tapioca.apx").read_text() == "fixture"
    assert read_list(registry[1], "Include") == before


def test_corrupt_payload_and_running_archicad_change_nothing(tmp_path, release, registry):
    result, root = run(tmp_path, release, registry, running=True)
    assert result.returncode != 0
    assert "Close every Archicad session" in result.stderr
    assert not root.exists()
    write(release, "AddOn/Tapioca.apx", "tampered")
    result, _ = run(tmp_path, release, registry)
    assert result.returncode != 0
    assert "integrity check failed" in result.stderr
    assert not root.exists()


def test_unowned_developer_runtime_is_preserved(tmp_path, release, registry):
    root = tmp_path / "profilé with spaces/Local/Tapioca"
    write(root, "runtime/keep.txt", "developer packages")
    result, _ = run(tmp_path, release, registry)
    assert result.returncode != 0
    assert "existing developer/custom" in result.stderr
    assert (root / "runtime/keep.txt").read_text() == "developer packages"


def test_older_release_cannot_silently_replace_a_newer_installation(tmp_path, release, registry):
    result, root = run(tmp_path, release, registry)
    assert_ok(result)
    path = release / "AddOn/release.json"
    data = json.loads(path.read_text())
    data["version"] = "0.9.0"
    path.write_text(json.dumps(data), encoding="utf-8")
    result, _ = run(tmp_path, release, registry)
    assert result.returncode != 0
    assert "Refusing to downgrade" in result.stderr
    assert (root / "AddOn/Tapioca.apx").read_text() == "fixture"


def test_no_profile_requires_first_launch_or_explicit_manual_registration(tmp_path, release, registry):
    delete_registry(registry[1].rsplit("\\", 1)[0])
    result, root = run(tmp_path, release, registry)
    assert result.returncode != 0
    assert "Start Archicad 29 once" in result.stderr
    assert not root.exists()
    result, _ = run(tmp_path, release, registry, "-NoRegister")
    assert_ok(result)
    assert "Add-On Manager" in result.stdout
    assert (root / "AddOn/Tapioca.apx").is_file()
