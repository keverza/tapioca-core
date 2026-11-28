"""Run the real Inno registration code against disposable HKCU profiles."""

import os
import shutil
import subprocess
import sys
import urllib.parse
import uuid
from pathlib import Path

import pytest

pytestmark = pytest.mark.skipif(sys.platform != "win32", reason="Windows registry")


def test_complete_installer_compiles_with_offline_prerequisites(tmp_path):
    compiler = shutil.which(os.environ.get("TAPIOCA_ISCC", "ISCC.exe"))
    if not compiler:
        pytest.skip("Set TAPIOCA_ISCC to compile the installer")
    for name in (
        "AddOn/LICENSE",
        "runtime/python.exe",
        "Commands/Example/command.py",
        "Prerequisites/vcredist.exe",
        "Prerequisites/desktop8.exe",
        "Prerequisites/desktop9.exe",
    ):
        path = tmp_path / "stage" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("compile fixture")
    subprocess.run(
        [
            compiler,
            "/Q",
            f"/DStage={tmp_path / 'stage'}",
            "/DVersion=1.0.0",
            "/DBuildId=test",
            f"/DOutput={tmp_path}",
            str(Path(__file__).with_name("Tapioca.iss")),
        ],
        check=True,
        timeout=30,
    )
    assert (tmp_path / "Tapioca-AC29-1.0.0-test-x64-Setup.exe").is_file()


def delete_tree(winreg, key):
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as handle:
        children = []
        index = 0
        while True:
            try:
                children.append(winreg.EnumKey(handle, index))
                index += 1
            except OSError:
                break
    for child in children:
        delete_tree(winreg, key + "\\" + child)
    winreg.DeleteKey(winreg.HKEY_CURRENT_USER, key)


def write_list(winreg, root, kind, values):
    with winreg.CreateKey(winreg.HKEY_CURRENT_USER, root + "\\" + kind) as key:
        winreg.SetValueEx(key, kind + " Number", 0, winreg.REG_SZ, str(len(values)))
        for index, value in enumerate(values, 1):
            winreg.SetValueEx(key, f"#{index}.", 0, winreg.REG_SZ, value)


def read_list(winreg, root, kind):
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, root + "\\" + kind) as key:
        count, value_type = winreg.QueryValueEx(key, kind + " Number")
        assert value_type == winreg.REG_SZ
        values = [winreg.QueryValueEx(key, f"#{index}.")[0] for index in range(1, int(count) + 1)]
        assert winreg.QueryInfoKey(key)[1] == len(values) + 1
        return values


def test_registration_is_idempotent_and_uninstall_preserves_other_addons(tmp_path):
    import winreg

    compiler = shutil.which(os.environ.get("TAPIOCA_ISCC", "ISCC.exe"))
    if not compiler:
        pytest.skip("Set TAPIOCA_ISCC to run the compiled registration integration test")
    root = "Software\\TapiocaInstallerTests\\" + uuid.uuid4().hex
    profile = root + "\\Archicad 29.0.0 FRA R1\\Add-On Manager"
    old_profile = root + "\\Archicad 28.0.0 INT R1\\Add-On Manager"
    app = tmp_path / "profilé with spaces"
    uri = "lan.flat:///" + urllib.parse.quote(
        (app / "AddOn/Tapioca.apx").as_posix(),
        safe="/:",
    )
    unrelated = [f"lan.flat:///C:/Other/{i}.apx" for i in range(12)]
    # The same basename at another path is explicitly NOT owned.
    unrelated.append("lan.flat:///D:/Developer/Tapioca.apx")
    source = Path(__file__).with_name("Registration.iss")
    script = tmp_path / "registration.iss"
    script.write_text(
        f"""
#define RegistrationRoot "{root}"
[Setup]
AppName=Tapioca registration test
AppVersion=1
DefaultDirName={app}
CreateAppDir=no
Uninstallable=no
PrivilegesRequired=lowest
DisableWelcomePage=yes
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
OutputDir={tmp_path}
OutputBaseFilename=registration-test
[Code]
#include "{source}"
procedure CurStepChanged(Step: TSetupStep);
begin
  if Step = ssInstall then begin
    if not FindProfiles then RaiseException('Missing test profile');
    RegisterAddon(ExpandConstant('{{param:action|install}}') = 'remove');
  end;
end;
""",
        encoding="utf-8-sig",
    )
    subprocess.run([compiler, "/Q", str(script)], check=True, timeout=30)
    try:
        write_list(winreg, profile, "Include", unrelated + [uri, uri])
        write_list(winreg, profile, "Disable", ["lan.flat:///C:/Disabled.apx", uri])
        write_list(winreg, old_profile, "Include", [uri])
        for action in ("install", "install", "remove", "remove"):
            subprocess.run(
                [
                    str(tmp_path / "registration-test.exe"),
                    "/VERYSILENT",
                    "/SUPPRESSMSGBOXES",
                    "/SP-",
                    "/NORESTART",
                    f"/action={action}",
                    f"/LOG={tmp_path / (action + '.log')}",
                ],
                check=True,
                timeout=30,
            )
            expected = unrelated + ([uri] if action == "install" else [])
            assert read_list(winreg, profile, "Include") == expected
            assert read_list(winreg, profile, "Disable") == ["lan.flat:///C:/Disabled.apx"]
            assert read_list(winreg, old_profile, "Include") == [uri]
    finally:
        delete_tree(winreg, root)
