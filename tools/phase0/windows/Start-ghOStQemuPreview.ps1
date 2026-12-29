[CmdletBinding()]
param(
    [string]$EspDirectoryPath
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repositoryRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$launcherPath = Join-Path $PSScriptRoot 'Start-ghOStQemu.ps1'

if (-not $EspDirectoryPath) {
    $EspDirectoryPath = Join-Path $repositoryRoot 'out\phase1\uefi-sign-of-life\debug\esp'
}

$EspDirectoryPath = (Resolve-Path -LiteralPath $EspDirectoryPath).Path
$pwshPath = (Get-Command pwsh.exe -ErrorAction Stop).Source
$arguments = @(
    '-NoProfile',
    '-NoExit',
    '-File',
    ('"{0}"' -f $launcherPath),
    '-EspDirectoryPath',
    ('"{0}"' -f $EspDirectoryPath),
    '-UsbXhci',
    '-UsbKeyboard',
    '-IntelIommu'
)

Write-Host 'Opening a PowerShell serial-monitor window and QEMU preview.'
Start-Process -FilePath $pwshPath -ArgumentList $arguments
