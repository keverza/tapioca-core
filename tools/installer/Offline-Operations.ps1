# Directory swaps and a persistent journal keep handled failures recoverable.
function Restore-OfflineTransaction([string] $Root) {
    $transaction = Join-Path $Root '.install-transaction'
    if (-not (Test-Path -LiteralPath $transaction)) { return }
    Assert-NoLinks $transaction
    $journal = Get-Content -LiteralPath (Join-Path $transaction 'journal.json') -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($journal.product -ne 'Tapioca' -or
        @($journal.prior | Where-Object { $_ -notin @('AddOn', 'runtime', 'Installer', '.tapioca-install.json') }).Count) {
        throw 'Unrecognized installation recovery journal; preserve it for diagnosis.'
    }
    if ($journal.status -eq 'pending') {
        Restore-Registration $journal.registration
        foreach ($name in @('AddOn', 'runtime', 'Installer', '.tapioca-install.json')) {
            $current = Join-Path $Root $name
            $backup = Join-Path $transaction $name
            if (Test-Path -LiteralPath $backup) {
                Assert-NoLinks $current
                if (Test-Path -LiteralPath $current) { Remove-Item -LiteralPath $current -Recurse -Force }
                Move-Item -LiteralPath $backup -Destination $current
            } elseif ($name -notin $journal.prior -and (Test-Path -LiteralPath $current)) {
                Assert-NoLinks $current
                Remove-Item -LiteralPath $current -Recurse -Force
            }
        }
        Write-Host 'Restored the previous installation after an interrupted or failed operation.'
    } elseif ($journal.status -ne 'committed') {
        throw 'Unknown installation transaction state.'
    }
    Remove-Item -LiteralPath $transaction -Recurse -Force
}

function Start-OfflineTransaction([string] $Root, $Registration) {
    $transaction = Join-Path $Root '.install-transaction'
    New-Item -ItemType Directory -Path $transaction | Out-Null
    $prior = @('AddOn', 'runtime', 'Installer', '.tapioca-install.json') |
        Where-Object { Test-Path -LiteralPath (Join-Path $Root $_) }
    $journal = [ordered]@{ product = 'Tapioca'; status = 'pending';
        prior = @($prior); registration = @($Registration | Where-Object { $null -ne $_ }) }
    Write-InstallerJson (Join-Path $transaction 'journal.json') $journal
    foreach ($name in $prior) {
        Move-Item -LiteralPath (Join-Path $Root $name) -Destination (Join-Path $transaction $name)
    }
}

function Complete-OfflineTransaction([string] $Root) {
    $path = Join-Path $Root '.install-transaction\journal.json'
    $journal = Get-Content -LiteralPath $path -Raw -Encoding UTF8 | ConvertFrom-Json
    $journal.status = 'committed'
    Write-InstallerJson $path $journal
    # A cleanup failure leaves a committed journal; the next run only finishes cleanup.
    try { Restore-OfflineTransaction $Root }
    catch { Write-Warning "Installation succeeded; backup cleanup remains pending: $_" }
}

function Assert-OwnedInstallation([string] $Root) {
    $statePath = Join-Path $Root '.tapioca-install.json'
    foreach ($name in @('AddOn', 'runtime', 'Installer', '.tapioca-install.json', '.install-staging')) {
        Assert-NoLinks (Join-Path $Root $name)
    }
    if (Test-Path -LiteralPath $statePath) {
        $state = Get-Content -LiteralPath $statePath -Raw -Encoding UTF8 | ConvertFrom-Json
        if ($state.product -ne 'Tapioca' -or $state.installRoot -ine $Root) {
            throw 'The existing installation ownership record does not match this location.'
        }
        return $state
    }
    foreach ($name in @('AddOn', 'runtime', 'Installer')) {
        if (Test-Path -LiteralPath (Join-Path $Root $name)) {
            throw "An existing developer/custom $name directory is present. Back it up and move it aside first."
        }
    }
}

function Prepare-OfflineFiles([string] $Root, [string] $Source, $Manifest) {
    $staging = Join-Path $Root '.install-staging'
    if (Test-Path -LiteralPath $staging) {
        if (-not (Test-Path -LiteralPath (Join-Path $staging '.tapioca-staging'))) {
            throw 'Unrecognized staging directory; preserve it for diagnosis.'
        }
        Remove-Item -LiteralPath $staging -Recurse -Force
    }
    New-Item -ItemType Directory -Path $staging | Out-Null
    Set-Content -LiteralPath (Join-Path $staging '.tapioca-staging') -Value 'Tapioca'
    foreach ($file in $Manifest.files) {
        if ($file.path -match '^(AddOn|runtime|Commands)/') {
            $destination = Get-ReleasePath $staging $file.path
        } elseif ($file.path -in $script:InstallerFiles) {
            $destination = Join-Path $staging "Installer\$($file.path)"
        } else { continue }
        Copy-ReleaseFile (Get-ReleasePath $Source $file.path) $destination
    }
    Copy-ReleaseFile (Join-Path $Source 'AddOn\release.json') (Join-Path $staging 'AddOn\release.json')
    Write-InstallerJson (Join-Path $staging '.tapioca-install.json') ([ordered]@{
        product = 'Tapioca'; installRoot = $Root; version = $Manifest.version;
        coreCommit = $Manifest.coreCommit
    })
}

function Invoke-TapiocaOffline {
    [CmdletBinding()]
    param(
        [string] $Source,
        [switch] $Uninstall,
        [switch] $NoRegister,
        [string] $RegistrationRoot = 'HKCU:\Software\Graphisoft\ARCHICAD'
    )
    $ErrorActionPreference = 'Stop'
    if ($env:OS -ne 'Windows_NT' -or -not [Environment]::Is64BitProcess) {
        throw 'Run this installer with 64-bit Windows PowerShell on Windows x64.'
    }
    Assert-ArchicadClosed
    $root = [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'Tapioca'))
    $sourcePath = [IO.Path]::GetFullPath($Source).TrimEnd('\')
    if (-not $Uninstall) {
        if ($sourcePath -ieq $root -or $sourcePath.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase)) {
            throw 'Run Install.cmd from the extracted release, outside the installed Tapioca directory.'
        }
        $manifest = Read-Release $sourcePath
        Assert-Archicad29Installed
    }
    $profiles = @(Get-AddonProfiles $RegistrationRoot)
    if (-not $Uninstall -and -not $NoRegister -and $profiles.Count -eq 0) {
        throw 'Start Archicad 29 once, close it, then run Install.cmd again. Or use Install.cmd -NoRegister.'
    }
    if (Test-Path -LiteralPath $root) {
        if ((Get-Item -LiteralPath $root).Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw 'The Tapioca installation root must not be a link or junction.'
        }
    }
    $logs = Join-Path $root 'logs'
    New-Item -ItemType Directory -Path $logs -Force | Out-Null
    Assert-NoLinks $logs
    $lock = [IO.File]::Open((Join-Path $logs 'install.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
    $transcript = $false
    try {
        Start-Transcript -LiteralPath (Join-Path $logs 'install.log') -Append | Out-Null
        $transcript = $true
        Restore-OfflineTransaction $root
        $installed = Assert-OwnedInstallation $root
        if (-not $Uninstall -and $installed -and
            [version] $manifest.version -lt [version] $installed.version) {
            throw "Refusing to downgrade Tapioca $($installed.version) to $($manifest.version). Uninstall first if intentional."
        }
        $snapshot = @()
        if (-not $NoRegister) { $snapshot = @(Get-RegistrationSnapshot $profiles) }
        $addon = Join-Path $root 'AddOn\Tapioca.apx'
        if ($Uninstall) {
            if (-not (Test-Path -LiteralPath (Join-Path $root '.tapioca-install.json'))) {
                throw 'No installation owned by this offline installer was found.'
            }
        } else {
            Install-OfflinePrerequisites $sourcePath $manifest
            Prepare-OfflineFiles $root $sourcePath $manifest
        }
        try {
            Start-OfflineTransaction $root $snapshot
            if (-not $Uninstall) {
                foreach ($name in @('AddOn', 'runtime', 'Installer', '.tapioca-install.json')) {
                    Move-Item -LiteralPath (Join-Path $root ".install-staging\$name") -Destination (Join-Path $root $name)
                }
            }
            Set-AddonRegistration $snapshot $addon -Remove:$Uninstall
            if (-not $Uninstall) {
                $commands = Join-Path $root 'Commands'
                if (Test-Path -LiteralPath $commands) {
                    if ((Get-Item -LiteralPath $commands).Attributes -band [IO.FileAttributes]::ReparsePoint) {
                        throw 'The user Commands directory must not be a link or junction.'
                    }
                }
                New-Item -ItemType Directory -Path $commands -Force | Out-Null
                foreach ($name in $manifest.commands) {
                    $destination = Join-Path $commands $name
                    if (-not (Test-Path -LiteralPath $destination)) {
                        Move-Item -LiteralPath (Join-Path $root ".install-staging\Commands\$name") -Destination $destination
                    }
                }
            }
            Complete-OfflineTransaction $root
        } catch {
            Restore-OfflineTransaction $root
            throw
        }
        $staging = Join-Path $root '.install-staging'
        if (Test-Path -LiteralPath $staging) { Remove-Item -LiteralPath $staging -Recurse -Force }
        if ($Uninstall) {
            Write-Host 'Tapioca uninstalled. Your commands, settings and logs were preserved.'
        } else {
            Write-Host "Tapioca $($manifest.version) installed. You can delete the extracted release."
            Write-Host "Uninstall: $root\Installer\Uninstall.cmd"
            if ($NoRegister) { Write-Host "Add this file through Archicad Add-On Manager: $addon" }
            else { Write-Host 'Start Archicad 29 and open the Tapioca palette.' }
        }
    } finally {
        if ($transcript) { Stop-Transcript | Out-Null }
        $lock.Dispose()
    }
}
