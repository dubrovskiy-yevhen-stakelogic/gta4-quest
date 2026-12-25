# Saves a ZIP with what is needed to look into a problem. It contains no saves, no game files and no other apps' logs.
# Nothing is uploaded.
[CmdletBinding()]
param([string]$Serial, [string]$Adb, [string]$OutDir = [Environment]::GetFolderPath('Desktop'),
    [string]$WorkDir = (Join-Path $env:LOCALAPPDATA 'GTA4QuestInstaller'), [switch]$NonInteractive)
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
$name = "gta4-quest-report-$(Get-Date -Format yyyyMMdd-HHmmss)"
$folder = Join-Path ([IO.Path]::GetTempPath()) $name
New-Item -ItemType Directory -Force -Path $folder | Out-Null
try {
    $uid = [regex]::Match((Invoke-Shell "pm list packages -U $script:Package"), 'uid:(\d+)').Groups[1].Value
    if (-not $uid) { throw 'GTA IV VR is not installed on this headset.' }
    $facts = @(
        "Date: $(Get-Date -Format s)"
        "Headset: $(Invoke-Shell 'getprop ro.product.model'), $(Invoke-Shell 'getprop ro.build.display.id')"
        "App: $(((Invoke-Shell "dumpsys package $script:Package | grep -m 3 -E 'versionCode|versionName|lastUpdateTime'") -split "`n" | ForEach-Object { $_.Trim() }) -join ', ')"
        "Free space: $(Invoke-Shell 'df -h /sdcard | tail -1')"
        "Performance helper: $(Invoke-Shell 'sh /data/local/tmp/gta4-boost.sh status 2>/dev/null')"
        ''
        (Invoke-Shell 'dumpsys battery')
        (Invoke-Shell 'dumpsys thermalservice')
        ''
        (Invoke-Shell "ls -laR $script:Files | head -200")
    )
    [IO.File]::WriteAllLines((Join-Path $folder 'headset.txt'), [string[]]$facts)
    # Only lines written by the app itself.
    [IO.File]::WriteAllText((Join-Path $folder 'log.txt'), (Invoke-Shell "logcat -d -v threadtime --uid=$uid"))
    [IO.File]::WriteAllText((Join-Path $folder 'crashes.txt'), (Invoke-Shell "logcat -d -b crash -v threadtime --uid=$uid"))
    foreach ($item in @('vr_settings.txt', 'args.txt', 'boost.txt', 'last_launch.txt', 'install/status.txt', 'debug_logs')) {
        $target = Join-Path $folder ($item -replace '/', '-')
        if ((Invoke-Shell "[ -e $script:Files/$item ] && echo yes") -eq 'yes') { Invoke-Adb -Arguments @('pull', "$script:Files/$item", $target) -AllowFailure | Out-Null }
    }
    $zip = Join-Path $OutDir "$name.zip"
    Compress-Archive -Path (Join-Path $folder '*') -DestinationPath $zip
    Write-Host "Saved $zip"
    Write-Host 'Nothing was sent. Attach this file to your problem report.'
}
finally { Remove-Item -Recurse -Force -LiteralPath $folder -ErrorAction SilentlyContinue }
