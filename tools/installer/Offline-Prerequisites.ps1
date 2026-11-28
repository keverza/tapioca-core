function Test-Prerequisite([string] $Name, $Entry) {
    if ($Name -eq 'vcredist') {
        $value = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64' `
            -ErrorAction SilentlyContinue
        return $value -and $value.Installed -eq 1 -and
            ([version] "$($value.Major).$($value.Minor).$($value.Bld).$($value.Rbld)") -ge
            [version] $Entry.version
    }
    if ($Name -notmatch '^desktop(8|9)$') { throw "Unknown prerequisite: $Name" }
    $major = $Matches[1]
    $key = Get-Item 'HKLM:\SOFTWARE\dotnet\Setup\InstalledVersions\x64\sharedfx\Microsoft.WindowsDesktop.App' `
        -ErrorAction SilentlyContinue
    if (-not $key) { return $false }
    foreach ($version in $key.GetValueNames()) {
        if ($version -like "$major.*" -and [version] $version -ge [version] $Entry.version) {
            return $true
        }
    }
    return $false
}

function Install-OfflinePrerequisites([string] $Source, $Manifest) {
    foreach ($entry in $Manifest.runtimeInputs.PSObject.Properties) {
        if ($entry.Name -in @('python', 'numpy')) { continue }
        if (Test-Prerequisite $entry.Name $entry.Value) { continue }
        $path = Join-Path $Source "Prerequisites\$($entry.Name).exe"
        $signature = Get-AuthenticodeSignature -LiteralPath $path
        if ($signature.Status -ne 'Valid' -or
            $signature.SignerCertificate.Subject -notmatch 'O=Microsoft Corporation') {
            throw "Prerequisite does not have a valid Microsoft signature: $path"
        }
        Write-Host "Installing $($entry.Name); accept the Windows administrator prompt."
        $process = Start-Process -FilePath $path -ArgumentList '/install', '/quiet', '/norestart' `
            -Verb RunAs -Wait -PassThru
        if ($process.ExitCode -notin @(0, 1638, 3010)) {
            throw "Prerequisite $($entry.Name) failed (exit $($process.ExitCode))."
        }
        if ($process.ExitCode -eq 3010) {
            Write-Warning 'The Microsoft runtime installer requests a Windows restart.'
        }
    }
}
