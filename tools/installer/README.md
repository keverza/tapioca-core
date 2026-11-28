# Offline Windows installation ZIP

The installer is an additional build artifact. Archicad on a development machine
can remain registered to `AddOn/EvP/build_29/Tapioca.apx`; building replaces that
APX and its companion files without running an installer.

## Build

Requires Windows, Python **3.12 or newer**, and a completed AC29 build.
No installer compiler or signing certificate is required.

```powershell
python tools/installer/package.py --profile <release-profile.json>
```

The profile explicitly selects command files, additional runtime files relative
to `build_29`, and optional hash-locked prerequisite installers. Command source
paths resolve relative to the profile. The packaging step never consumes the
developer's command-sync overlay or installed command directory.

Outputs:

- `dist/Tapioca-AC29-<version>-<core-commit>-x64-Offline.zip`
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

1. Extract the whole ZIP. Install and start Archicad 29 once, then close it.
2. Double-click `Install.cmd`. Accept Windows elevation prompts if runtime prerequisites
   need installation.
3. Open Archicad and the Tapioca palette.

The installer runs offline and installs per-user under `%LOCALAPPDATA%\Tapioca`:
`AddOn`, `runtime`, `Commands`, `Installer`, and `logs`. No system Python, PATH changes, package
manager or developer tools are needed. The private Python runtime includes
NumPy 2.0.2; Python and NumPy license notices remain in their distributions.
Windows/Archicad DLLs are supplied by the operating system and licensed host.
The build bundles DXC and the DXR worker; GraphUI is compiled into APX resources.

Registration adds only this installation's exact URI to existing AC29 profiles.
Other registrations, including developer builds, are preserved. Avoid loading
two copies of Tapioca in one Archicad profile: remove an older manual registration
through Add-On Manager before switching to the installer.

Run `Install.cmd` from a new extracted package to update/repair. Existing command
folders are preserved in full. Run `%LOCALAPPDATA%\Tapioca\Installer\Uninstall.cmd`
to remove managed application files and their registration; commands, settings
and logs remain. Shared Microsoft prerequisites remain installed.
Older package versions are refused; uninstall first for an intentional downgrade.

File hashes are checked before copying. Managed directories are staged and swapped
with a persistent rollback journal. A handled failure restores the previous files
and registrations; the next installer run recovers an interrupted pending swap.
Never delete `.install-transaction` manually after a failure. Command folders that
were newly seeded before a failure are retained as user data.

An existing developer/custom runtime without this installer's ownership record
is refused. The installer does not change the developer build registration.
`Install.cmd -NoRegister` installs files and prints the manual Add-On Manager path.
`logs/install.log` records installation and recovery output.

The runtime's Reset action directs users back to the offline installer.
Additional custom packages require a separate external Python environment.
The installer does not install pip or download packages on first launch.

## Validation and release limits

```powershell
pytest -q tools/installer tools/build/test_release_install.py AddOn/EvP/tests/test_env.py
```

The tests run the actual PowerShell installation/registration code against
temporary filesystem and HKCU locations, including a localized profile, Unicode
paths, upgrade/uninstall, registration failure and interrupted-swap recovery.
Host detection and prerequisite execution are isolated from the test machine.

Windows security and organization policy still apply. The CMD launcher sets
execution policy only for its PowerShell process; it does not disable antivirus
or change machine policy. Prerequisite EXEs must have valid Microsoft signatures.
This initial installer still requires clean-machine and localized AC29 functional
acceptance, real prerequisite-elevation checks and actual power-interruption tests.
First-launch onboarding remains separate work.
