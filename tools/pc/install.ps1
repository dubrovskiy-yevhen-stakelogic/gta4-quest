<#
Installs GTA IV VR on a Quest 3 or Quest 3S from Windows: the app, your disc image and Title Update 8.
Run INSTALL.bat. Run it again later to update the app. Saves and settings stay.

  -Apk <file>        Use this APK. Without it: gta4-quest-*.apk next to INSTALL.bat, then a local build,
                     then the release named in release.txt, downloaded from GitHub.
  -Iso <file>        Your GTA IV disc image (Xbox 360, USA). -Update <file>: your Title Update 8 package.
  -Reinstall         Send the game files again even when the game is installed.
  -Serial <id>       Choose the headset when several are connected.
  -NoLaunch          Do not open the game at the end (only when the game files are already installed).
  -NonInteractive    Never ask. Missing answers are errors.
#>
[CmdletBinding()]
param(
    [string]$Apk, [string]$Iso, [string]$Update, [string]$Serial, [string]$Adb,
    [string]$WorkDir = (Join-Path $env:LOCALAPPDATA 'GTA4QuestInstaller'),
    [switch]$Reinstall, [switch]$NoLaunch, [switch]$NonInteractive
)
Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'
trap {
    Write-Host "`nERROR: $($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
. (Join-Path $PSScriptRoot 'quest-common.ps1')
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)

$inputs = @(
    @{ Name = 'GTA IV disc image'; Hint = 'Xbox 360, USA, .iso'; Remote = 'disc.iso'; Size = 7835492352
       Sha256 = '9B44B402DAE25079766427AE8D5A810F7853C15B916FD8E43F860917D8E35B86'
       Filter = 'Disc image (*.iso)|*.iso|All files (*.*)|*.*' }
    @{ Name = 'Title Update 8'; Hint = 'version 0.0.8.5, media ID 6AC07221'; Remote = 'TU_1A581VI_000000K000000.0000000000205'; Size = 3715072
       Sha256 = 'B5D5AE820A7461DB10048E44D6723FD4E4566B042932BEDF60DB2855BEE95BE4'
       Filter = 'Title update (TU_*)|TU_*|All files (*.*)|*.*' }
)

function Find-Apk {
    if ($Apk) {
        if (-not (Test-Path -LiteralPath $Apk -PathType Leaf)) { throw "APK not found: $Apk" }
        return (Get-Item -LiteralPath $Apk).FullName
    }
    $near = Get-ChildItem -LiteralPath $root -Filter 'gta4-quest-*.apk' -File -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($near) { return $near.FullName }
    $built = Join-Path $root 'os\android\app\build\outputs\apk\debug\app-debug.apk'
    if (Test-Path -LiteralPath $built -PathType Leaf) { return $built }
    return Get-ReleaseApk
}

# The release is a .vrmod file: a ZIP with the signed app that VR Mods Hub installs too.
function Get-ReleaseApk {
    $release = @{}
    foreach ($line in Get-Content -LiteralPath (Join-Path $PSScriptRoot 'release.txt')) {
        if ($line -match '^(\w+)=(\S+)') { $release[$Matches[1]] = $Matches[2] }
    }
    $pack = Join-Path $WorkDir $release.file
    foreach ($folder in @($root, (Join-Path $env:USERPROFILE 'Downloads'))) {
        $near = Join-Path $folder $release.file
        if ((Test-Path -LiteralPath $near -PathType Leaf) -and (Get-FileHash -Algorithm SHA256 -LiteralPath $near).Hash -eq $release.sha256) { $pack = $near; break }
    }
    Write-Step "Getting GTA IV VR $($release.version)"
    Write-Host "$($release.file) (about 50 MB)"
    try {
        Save-VerifiedDownload -Uri "https://github.com/dubrovskiy-yevhen-stakelogic/gta4-quest/releases/download/v$($release.version)/$($release.file)" -Path $pack -Sha256 $release.sha256
    }
    catch { throw "The app could not be downloaded from GitHub: $($_.Exception.Message)`nDownload $($release.file) in a browser, put it next to INSTALL.bat and run this file again." }
    $target = Join-Path $WorkDir "gta4-quest-$($release.version).apk"
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($pack)
    try {
        $entries = @($zip.Entries | Where-Object { $_.Name -like '*.apk' })
        if ($entries.Count -ne 1) { throw "$($release.file) does not contain the app." }
        New-Item -ItemType Directory -Force -Path $WorkDir | Out-Null
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entries[0], $target, $true)
    }
    finally { $zip.Dispose() }
    return $target
}

function Find-Input($Item, [string]$Given) {
    if (-not $Given) {
        # The same size is a good hint; the SHA-256 check decides.
        foreach ($folder in @($root, (Join-Path $env:USERPROFILE 'Downloads'))) {
            $hit = Get-ChildItem -LiteralPath $folder -File -ErrorAction SilentlyContinue | Where-Object { $_.Length -eq $Item.Size } | Select-Object -First 1
            if ($hit) { $Given = $hit.FullName; break }
        }
    }
    if (-not $Given) {
        if ($NonInteractive) { throw "$($Item.Name) is missing. Pass its path." }
        Write-Host "Choose your $($Item.Name) ($($Item.Hint))." -ForegroundColor Yellow
        Add-Type -AssemblyName System.Windows.Forms
        $dialog = New-Object System.Windows.Forms.OpenFileDialog
        $dialog.Title = "Choose your $($Item.Name) ($($Item.Hint))"
        $dialog.Filter = $Item.Filter
        $owner = New-Object System.Windows.Forms.Form -Property @{ TopMost = $true }
        $answer = $dialog.ShowDialog($owner)
        $owner.Dispose()
        if ($answer -ne [System.Windows.Forms.DialogResult]::OK) { throw "No $($Item.Name) was chosen." }
        $Given = $dialog.FileName
    }
    $file = Get-Item -LiteralPath $Given.Trim('"')
    Write-Host "Checking $($file.Name)..."
    if ($file.Length -ne $Item.Size -or (Get-FileHash -Algorithm SHA256 -LiteralPath $file.FullName).Hash -ne $Item.Sha256) {
        throw "$($file.Name) is not the supported $($Item.Name) ($($Item.Hint)). BUILDING.md lists the size and SHA-256 of the supported files."
    }
    return $file.FullName
}

function Install-App([string]$Path) {
    $result = Invoke-Adb -Arguments @('install', '-r', $Path) -AllowFailure
    if ($result.ExitCode -eq 0) { return }
    if ($result.Text -match 'INSTALL_FAILED_UPDATE_INCOMPATIBLE|signatures do not match') {
        throw ("The headset has GTA IV VR signed with another key, so Android refuses this update.`n" +
            "Removing the old app also deletes its saves. Copy them first: $($script:Files)/gta4-quest/saves`n" +
            'Then uninstall the old app in the headset and run this file again.')
    }
    if ($result.Text -match 'INSTALL_FAILED_VERSION_DOWNGRADE') { throw 'The headset already has a newer version of GTA IV VR.' }
    if ($result.Text -match 'INSTALL_FAILED_INSUFFICIENT_STORAGE') { throw 'There is not enough free space in the headset for the app.' }
    throw "The app could not be installed.`n$($result.Text)"
}

function Send-Input($Item, [string]$Path) {
    $target = "$($script:Files)/install/$($Item.Remote)"
    if ((Invoke-Shell "stat -c %s '$target' 2>/dev/null") -eq "$($Item.Size)") { Write-Host "$($Item.Name) is already in the headset."; return }
    Write-Host "Copying $($Item.Name) to the headset..."
    & $script:AdbExe -s $script:Headset push $Path "$target.part"
    if ($LASTEXITCODE -ne 0) { throw "The copy of the $($Item.Name) stopped. Check the cable and run this file again." }
    Invoke-Shell "mv '$target.part' '$target' && chmod 666 '$target'" | Out-Null
    if ((Invoke-Shell "stat -c %s '$target' 2>/dev/null") -ne "$($Item.Size)") { throw "The $($Item.Name) did not arrive complete." }
}

function Wait-FirstRun {
    $marker = "$($script:Files)/install/from-pc"
    $last = ''
    $deadline = [DateTime]::UtcNow.AddMinutes(45)
    while ([DateTime]::UtcNow -lt $deadline) {
        Start-Sleep -Seconds 3
        $state = Invoke-Shell "cat '$($script:Files)/install/status.txt' 2>/dev/null; echo; [ -e '$marker' ] && echo WAITING || echo FINISHED"
        $lines = @($state -split "`n" | ForEach-Object { $_.Trim() } | Where-Object { $_ })
        if ($lines.Count -and $lines[-1] -eq 'FINISHED') { return }
        $line = if ($lines.Count -gt 1) { $lines[0] } else { '' }
        if ($line -match '^FAILED (.*)$') { throw "The headset reports: $($Matches[1])" }
        if ($line -and $line -ne $last) { Write-Host "  $line"; $last = $line }
    }
    throw 'The game did not finish its installation in 45 minutes. Put on the headset and look at the GTA IV VR window.'
}

$apkPath = Find-Apk
Write-Step 'Connecting to the headset'
Resolve-Adb -Requested $Adb -WorkDir $WorkDir
Select-Quest -Serial $Serial -NonInteractive:$NonInteractive
Invoke-Shell 'input keyevent KEYCODE_WAKEUP' | Out-Null

$installed = (Invoke-Shell "[ -f '$($script:Files)/gta4-quest/game/default.xex' ] && [ -d '$($script:Files)/gta4-quest/game/update' ] && echo yes") -eq 'yes'
$sendGame = $Reinstall -or -not $installed
$paths = @()
if ($sendGame) {
    Write-Step 'Checking your game files'
    $paths = @((Find-Input $inputs[0] $Iso), (Find-Input $inputs[1] $Update))
    $free = Invoke-Shell "df -k /sdcard | tail -1 | awk '{print `$4}'"
    $present = Invoke-Shell "stat -c %s '$($script:Files)/install/disc.iso' 2>/dev/null"
    $need = 9GB + $(if ($present -eq "$($inputs[0].Size)") { 0 } else { $inputs[0].Size })
    if ($free -match '^\d+$' -and [long]$free * 1KB -lt $need) {
        throw "The headset needs $([Math]::Ceiling($need / 1GB)) GB of free space for the installation and has $([Math]::Floor([long]$free / 1MB)) GB. About 8 GB are free again afterwards."
    }
}

Write-Step "Installing $(Split-Path -Leaf $apkPath)"
Install-App $apkPath
Write-Host 'The app is installed.'

if ($sendGame) {
    Write-Step 'Sending your game files'
    Invoke-Shell "am force-stop $($script:Package); mkdir -p '$($script:Files)/install' && chmod 2777 '$($script:Files)/install'; rm -f '$($script:Files)/install/from-pc' '$($script:Files)/install/status.txt'" | Out-Null
    if ($Reinstall) { Invoke-Shell "mv '$($script:Files)/gta4-quest/game' '$($script:Files)/gta4-quest/game.old' 2>/dev/null" | Out-Null }
    # 2777: without the inherited group Android refuses files that adb writes into an app's folder.
    # The small file goes first, so a refusal shows at once and not after the disc image.
    foreach ($i in 1, 0) { Send-Input $inputs[$i] $paths[$i] }
    Invoke-Shell "echo 1 > '$($script:Files)/install/from-pc'; chmod 666 '$($script:Files)/install/from-pc'" | Out-Null
}

Write-Step 'Starting the performance helper'
if (Start-BoostHelper) { Write-Host 'The helper raises the clock speeds only while GTA IV VR runs. Run GPU_BOOST.bat after a headset restart.' }
else { Write-Warning 'The performance helper did not start. Run GPU_BOOST.bat later.' }

if ($sendGame) {
    Write-Step 'Unpacking the game in the headset (several minutes, keep it connected)'
    Invoke-Shell "am start -n $($script:Package)/.LauncherActivity" | Out-Null
    try { Wait-FirstRun }
    catch {
        # A failed reinstall leaves the previous game in place.
        if ($Reinstall) { Invoke-Shell "[ -d '$($script:Files)/gta4-quest/game' ] || mv '$($script:Files)/gta4-quest/game.old' '$($script:Files)/gta4-quest/game'" | Out-Null }
        throw
    }
    if ($Reinstall) { Invoke-Shell "rm -rf '$($script:Files)/gta4-quest/game.old'" | Out-Null }
    Write-Host 'The game is installed and starting.' -ForegroundColor Green
}
elseif (-not $NoLaunch) {
    Invoke-Shell "am start -n $($script:Package)/.LauncherActivity" | Out-Null
    Write-Host 'The app is up to date and starting.' -ForegroundColor Green
}
else { Write-Host 'The app is up to date.' -ForegroundColor Green }
