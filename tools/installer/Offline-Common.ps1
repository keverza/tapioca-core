# Shared filesystem and release contracts for the offline installer.
$script:InstallerFiles = @('Install.cmd', 'Uninstall.cmd', 'Install-Tapioca.ps1',
    'Offline-Common.ps1', 'Offline-Registration.ps1', 'Offline-Prerequisites.ps1',
    'Offline-Operations.ps1', 'INSTALL.txt')

function Get-ReleasePath([string] $Root, [string] $Relative) {
    if ([string]::IsNullOrWhiteSpace($Relative) -or [IO.Path]::IsPathRooted($Relative) -or
        $Relative.Contains(':') -or ($Relative -split '[/\\]') -contains '..') {
        throw "Unsafe release path: $Relative"
    }
    return Join-Path $Root ($Relative.Replace('/', '\'))
}

function Assert-NoLinks([string] $Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return }
    $items = @((Get-Item -LiteralPath $Path -Force)) +
        @(Get-ChildItem -LiteralPath $Path -Recurse -Force)
    foreach ($item in $items) {
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Links and junctions are not supported in managed installation paths: $($item.FullName)"
        }
    }
}

function Read-Release([string] $Source) {
    $path = Join-Path $Source 'AddOn\release.json'
    $manifest = Get-Content -LiteralPath $path -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($manifest.product -ne 'Tapioca' -or $manifest.archicad -ne 29 -or
        -not $manifest.files -or -not $manifest.commands) {
        throw 'Invalid Tapioca release manifest.'
    }
    Assert-NoLinks $Source
    $seen = @{}
    foreach ($file in $manifest.files) {
        $relative = $file.path.Replace('/', '\')
        if ($seen.ContainsKey($relative)) { throw "Duplicate release file: $relative" }
        $seen[$relative] = $true
        $full = Get-ReleasePath $Source $relative
        if (-not (Test-Path -LiteralPath $full -PathType Leaf)) {
            throw "Incomplete release: $relative"
        }
        if ((Get-Item -LiteralPath $full).Length -ne $file.size -or
            (Get-FileHash -LiteralPath $full -Algorithm SHA256).Hash -ine $file.sha256) {
            throw "Release integrity check failed: $relative"
        }
    }
    foreach ($required in @('AddOn\Tapioca.apx', 'AddOn\EvPPy.dll',
            'AddOn\PyPackage\tapioca\__init__.py', 'AddOn\curated-commands.txt',
            'runtime\python.exe', 'runtime\python312.dll', 'runtime\.tapioca-managed') +
            $script:InstallerFiles) {
        if (-not $seen.ContainsKey($required)) {
            throw "Required file is absent from the release manifest: $required"
        }
    }
    foreach ($command in $manifest.commands) {
        if ($command -match '[/\\:]' -or $command -in @('.', '..') -or
            -not $seen.ContainsKey("Commands\$command\command.py")) {
            throw "Invalid curated command: $command"
        }
    }
    return $manifest
}

function Copy-ReleaseFile([string] $Source, [string] $Destination) {
    New-Item -ItemType Directory -Path (Split-Path -Parent $Destination) -Force | Out-Null
    Copy-Item -LiteralPath $Source -Destination $Destination -Force
    Unblock-File -LiteralPath $Destination
}

function Write-InstallerJson([string] $Path, $Value) {
    $json = $Value | ConvertTo-Json -Depth 12
    $temporary = $Path + '.new'
    [IO.File]::WriteAllText($temporary, $json, (New-Object Text.UTF8Encoding($false)))
    if (Test-Path -LiteralPath $Path) { [IO.File]::Replace($temporary, $Path, $Path + '.previous') }
    else { [IO.File]::Move($temporary, $Path) }
}

function Assert-ArchicadClosed {
    if (Get-Process -Name 'Archicad*' -ErrorAction SilentlyContinue) {
        throw 'Close every Archicad session before installing or uninstalling Tapioca.'
    }
}

function Assert-Archicad29Installed {
    $roots = @('HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall',
        'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall')
    foreach ($root in $roots) {
        foreach ($key in Get-ChildItem -LiteralPath $root -ErrorAction SilentlyContinue) {
            $item = Get-ItemProperty -LiteralPath $key.PSPath
            if ($item.DisplayName -like 'Archicad 29*' -and $item.InstallLocation -and
                (Test-Path -LiteralPath (Join-Path $item.InstallLocation 'Archicad.exe'))) {
                return
            }
        }
    }
    throw 'Install Archicad 29 before installing Tapioca.'
}
