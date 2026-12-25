# Returns the VR menu to its first-start values. Saves, game files and the app stay. The old file is copied to this PC.
[CmdletBinding()]
param([string]$Serial, [string]$Adb, [string]$WorkDir = (Join-Path $env:LOCALAPPDATA 'GTA4QuestInstaller'), [switch]$NonInteractive)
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
$file = "$script:Files/vr_settings.txt"
if ((Invoke-Shell "[ -f $file ] && echo yes") -ne 'yes') { Write-Host 'The VR menu has its first-start values already.'; exit 0 }
if (Invoke-Shell "pidof $script:Package ${script:Package}:game") { throw 'GTA IV VR is running. Quit the game, then run this file again.' }
$backups = Join-Path $WorkDir 'settings-backups'
New-Item -ItemType Directory -Force -Path $backups | Out-Null
$backup = Join-Path $backups "vr_settings-$(Get-Date -Format yyyyMMdd-HHmmss).txt"
Invoke-Adb -Arguments @('pull', $file, $backup) | Out-Null
Invoke-Adb -Arguments @('shell', "rm $file") | Out-Null
Write-Host "Done. The next start uses the first-start values. Your old settings: $backup"
