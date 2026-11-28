#requires -Version 5.1
[CmdletBinding()]
param(
    [switch] $Uninstall,
    [switch] $NoRegister,
    [string] $RegistrationRoot = 'HKCU:\Software\Graphisoft\ARCHICAD'
)
$ErrorActionPreference = 'Stop'
foreach ($script in @('Offline-Common.ps1', 'Offline-Registration.ps1',
        'Offline-Prerequisites.ps1', 'Offline-Operations.ps1')) {
    . (Join-Path $PSScriptRoot $script)
}
try {
    Invoke-TapiocaOffline -Source $PSScriptRoot -Uninstall:$Uninstall `
        -NoRegister:$NoRegister -RegistrationRoot $RegistrationRoot
} catch {
    Write-Error $_
    exit 1
}
