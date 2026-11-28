# Offline Windows installer

The installer is an additional build artifact. Archicad on a development machine
can remain registered to `AddOn/EvP/build_29/Tapioca.apx`; building replaces that
APX and its companion files without running an installer.

## Build

Requires Windows, Python **3.12 or newer**, a completed AC29 build, and Inno Setup
(`ISCC.exe` on PATH, or `TAPIOCA_ISCC` set to its full path).

```powershell
python tools/installer/package.py --profile <release-profile.json>
```

The profile explicitly selects command files, additional runtime files relative
to `build_29`, and optional hash-locked prerequisite installers. Command source
paths resolve relative to the profile. The packaging step never consumes the
developer's command-sync overlay or installed command directory.

Outputs:

- `dist/Tapioca-AC29-<version>-<core-commit>-x64-Setup.exe`
- `dist/installer-stage/AddOn/release.json`: file sizes, SHA-256, component
  ownership, selected commands and locked download provenance.

Version comes from `AddOnVersion.hpp`. The commit identifies the source checkout;
uncommitted edits must be committed and the installer regenerated before release.
The file manifest identifies the actual packaged bytes.

The build downloads locked inputs into `dist/installer-cache` and verifies them
on every use. Subsequent builds can use that cache offline. A changed upstream
VC++ redist at the stable Microsoft URL deliberately fails its hash check:
review its compiler compatibility and signature before updating the lock.

## User installation

1. Install and start Archicad 29 once, then close it.
2. Run the Setup EXE. Accept Windows elevation prompts if runtime prerequisites
   need installation.
3. Open Archicad and the Tapioca palette.

The installer runs offline and installs per-user under `%LOCALAPPDATA%\Tapioca`:
`AddOn`, `runtime`, and `Commands`. No system Python, PATH changes, package
manager or developer tools are needed. The private Python runtime includes
NumPy 2.0.2; Python and NumPy license notices remain in their distributions.
Windows/Archicad DLLs are supplied by the operating system and licensed host.
The build bundles DXC and the DXR worker; GraphUI is compiled into APX resources.

Registration adds only this installation's exact URI to existing AC29 profiles.
Other registrations, including developer builds, are preserved. Avoid loading
two copies of Tapioca in one Archicad profile: remove an older manual registration
through Add-On Manager before switching to the installer.

Run the installer again to update/repair. Existing command files are preserved.
Windows **Installed apps → Tapioca → Uninstall** removes managed application
files and their registration; commands, settings and logs remain. Shared
Microsoft prerequisites remain installed.

The runtime's Reset action directs users back to the offline installer.
Additional custom packages require a separate external Python environment.
The installer does not install pip or download packages on first launch.

## Validation and release limits

```powershell
pytest -q tools/installer tools/build/test_release_install.py AddOn/EvP/tests/test_env.py
```

Registry tests compile and run the actual registration code against isolated
temporary HKCU keys; set `TAPIOCA_ISCC` to enable them.

This initial installer still requires clean-machine and localized AC29 acceptance,
functional testing of the installed native features, and code signing before
public distribution. Power-loss-safe rollback and first-launch onboarding are
separate remaining work; do not equate a successful ISCC build with those checks.
