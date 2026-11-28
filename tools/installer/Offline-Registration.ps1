# Own only the installed absolute path, never other registrations with the same filename.
function Get-AddonProfiles([string] $Root) {
    return @(Get-ChildItem -LiteralPath $Root -ErrorAction SilentlyContinue |
        Where-Object PSChildName -Like 'Archicad 29.*' |
        ForEach-Object { Join-Path $_.PSPath 'Add-On Manager' })
}

function Get-AddonUri([string] $Addon) {
    $path = [IO.Path]::GetFullPath($Addon).Replace('\', '/')
    $segments = $path.Split('/') | ForEach-Object { [Uri]::EscapeDataString($_) }
    return 'lan.flat:///' + (($segments -join '/') -replace '^([A-Za-z])%3[Aa]', '$1:')
}

function Test-OwnedUri([string] $Value, [string] $Addon) {
    if ($Value -notmatch '^lan\.flat:///') { return $false }
    try {
        $path = [Uri]::UnescapeDataString($Value.Substring(12)).Replace('/', '\')
        return [IO.Path]::GetFullPath($path) -ieq [IO.Path]::GetFullPath($Addon)
    } catch { return $false }
}

function Get-RegistrationSnapshot([string[]] $Profiles) {
    return @(foreach ($profile in $Profiles) {
        foreach ($name in @('Include', 'Disable')) {
            $path = Join-Path $profile $name
            $values = @()
            if (Test-Path -LiteralPath $path) {
                $key = Get-Item -LiteralPath $path
                foreach ($valueName in $key.GetValueNames()) {
                    if ($valueName -match '^#\d+\.$' -or $valueName -eq "$name Number") {
                        if ($key.GetValueKind($valueName) -ne [Microsoft.Win32.RegistryValueKind]::String) {
                            throw "Unexpected registry value type at $path\$valueName"
                        }
                        $values += [pscustomobject]@{ name = $valueName; value = $key.GetValue($valueName) }
                    }
                }
            }
            [pscustomobject]@{ path = $path; list = $name; values = $values }
        }
    })
}

function Set-RegistrationValues([string] $Path, $Values) {
    New-Item -Path $Path -Force | Out-Null
    $key = Get-Item -LiteralPath $Path
    foreach ($name in @($key.GetValueNames())) {
        if ($name -match '^#\d+\.$' -or $name -in @('Include Number', 'Disable Number')) {
            Remove-ItemProperty -LiteralPath $Path -Name $name
        }
    }
    foreach ($entry in $Values) {
        New-ItemProperty -LiteralPath $Path -Name $entry.name -Value ([string] $entry.value) `
            -PropertyType String -Force | Out-Null
    }
}

function Restore-Registration($Snapshot) {
    foreach ($entry in $Snapshot) {
        Set-RegistrationValues $entry.path $entry.values
    }
}

function Set-AddonRegistration($Snapshot, [string] $Addon, [switch] $Remove) {
    foreach ($entry in $Snapshot) {
        $kept = @($entry.values |
            Where-Object { $_.name -match '^#\d+\.$' } |
            Sort-Object { [int] ($_.name.Trim('#.')) } |
            Where-Object { -not (Test-OwnedUri $_.value $Addon) } |
            ForEach-Object { $_.value })
        if ($entry.list -eq 'Include' -and -not $Remove) {
            $kept += Get-AddonUri $Addon
        }
        $values = @([pscustomobject]@{ name = "$($entry.list) Number"; value = [string] $kept.Count })
        for ($index = 0; $index -lt $kept.Count; $index++) {
            $values += [pscustomobject]@{ name = "#$($index + 1)."; value = $kept[$index] }
        }
        Set-RegistrationValues $entry.path $values
    }
}
