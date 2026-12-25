# Starts, stops or shows the performance helper for GTA IV VR. A headset restart stops it.
[CmdletBinding()]
param([string]$Serial, [string]$Adb, [string]$WorkDir = (Join-Path $env:LOCALAPPDATA 'GTA4QuestInstaller'), [switch]$Off, [switch]$Status, [switch]$NonInteractive)
Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'
trap {
    Write-Host "`nERROR: $($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
. (Join-Path $PSScriptRoot 'quest-common.ps1')
Resolve-Adb -Requested $Adb -WorkDir $WorkDir
Select-Quest -Serial $Serial -NonInteractive:$NonInteractive
if ($Off) { Write-Host (Invoke-Shell 'sh /data/local/tmp/gta4-boost.sh stop') }
elseif (-not $Status -and -not (Start-BoostHelper)) { throw 'The performance helper did not start.' }
Write-Host (Invoke-Shell 'sh /data/local/tmp/gta4-boost.sh status')
