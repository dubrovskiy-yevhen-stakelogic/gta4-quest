# Shared by the PC scripts: ADB, the headset choice and the performance helper.

$script:Package = 'io.github.gta4.quest'
$script:Files = "/sdcard/Android/data/$($script:Package)/files"
$script:AdbExe = $null
$script:Headset = $null
$script:PlatformTools = @{
    FileName = 'platform-tools_r37.0.1-win.zip'
    Uri      = 'https://dl.google.com/android/repository/platform-tools_r37.0.1-win.zip'
    Sha256   = '45F4D63113E895EBDE0C90F194099A4676B6AC653BD28D54314A9E022BBC1A99'
}

function Write-Step([string]$Text) { Write-Host "`n==> $Text" -ForegroundColor Cyan }

function Invoke-Native {
    param([string]$FilePath, [string[]]$Arguments, [switch]$AllowFailure)
    $old = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        $raw = @(& $FilePath @Arguments 2>&1)
        $code = $LASTEXITCODE
    }
    finally { $ErrorActionPreference = $old }
    $text = (@($raw | ForEach-Object { $_.ToString() }) -join "`n").Trim()
    if ($code -ne 0 -and -not $AllowFailure) { throw "Command failed ($code): $(Split-Path -Leaf $FilePath) $($Arguments -join ' ')`n$text" }
    return [pscustomobject]@{ ExitCode = $code; Text = $text }
}

function Invoke-Adb {
    param([string[]]$Arguments, [switch]$AllowFailure)
    return Invoke-Native -FilePath $script:AdbExe -Arguments (@('-s', $script:Headset) + $Arguments) -AllowFailure:$AllowFailure
}

function Invoke-Shell([string]$Command) { return (Invoke-Adb -Arguments @('shell', $Command) -AllowFailure).Text }

function Save-VerifiedDownload {
    param([string]$Uri, [string]$Path, [string]$Sha256)
    if ((Test-Path -LiteralPath $Path -PathType Leaf) -and
        (Get-FileHash -Algorithm SHA256 -LiteralPath $Path).Hash -eq $Sha256) { return }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    $part = "$Path.part"
    $progress = $ProgressPreference
    try {
        $ProgressPreference = 'SilentlyContinue'   # The progress bar slows Windows PowerShell downloads many times over.
        Invoke-WebRequest -UseBasicParsing -Uri $Uri -OutFile $part
    }
    finally { $ProgressPreference = $progress }
    $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $part).Hash
    if ($hash -ne $Sha256) { Remove-Item -LiteralPath $part; throw "The downloaded $(Split-Path -Leaf $Path) failed its SHA-256 check." }
    Move-Item -Force -LiteralPath $part -Destination $Path
}

function Resolve-Adb([string]$Requested, [string]$WorkDir) {
    $own = Join-Path $WorkDir 'platform-tools\adb.exe'
    $candidates = @($Requested, $own)
    foreach ($sdk in @($env:ANDROID_SDK_ROOT, $env:ANDROID_HOME, "$env:LOCALAPPDATA\Android\Sdk")) {
        if ($sdk) { $candidates += Join-Path $sdk 'platform-tools\adb.exe' }
    }
    $onPath = Get-Command adb.exe -ErrorAction SilentlyContinue
    if ($onPath) { $candidates += $onPath.Source }
    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path -LiteralPath $candidate -PathType Leaf) -and
            (Invoke-Native -FilePath $candidate -Arguments @('version') -AllowFailure).Text -match 'Android Debug Bridge') {
            $script:AdbExe = (Get-Item -LiteralPath $candidate).FullName
            return
        }
    }
    if ($Requested) { throw "ADB was not found at $Requested" }
    Write-Host 'Downloading Android Platform Tools from Google (about 7 MB)...'
    $archive = Join-Path $WorkDir $script:PlatformTools.FileName
    Save-VerifiedDownload -Uri $script:PlatformTools.Uri -Path $archive -Sha256 $script:PlatformTools.Sha256
    Expand-Archive -LiteralPath $archive -DestinationPath $WorkDir -Force
    $script:AdbExe = $own
}

function Select-Quest([string]$Serial, [switch]$NonInteractive) {
    Invoke-Native -FilePath $script:AdbExe -Arguments @('start-server') -AllowFailure | Out-Null
    $deadline = [DateTime]::UtcNow.AddSeconds(120)
    $told = $false
    while ($true) {
        $devices = @()
        foreach ($line in (Invoke-Native -FilePath $script:AdbExe -Arguments @('devices', '-l') -AllowFailure).Text -split "`n") {
            if ($line -match '^(\S+)\s+(device|unauthorized|offline|authorizing|connecting)\b\s*(.*)$') {
                $devices += [pscustomobject]@{ Serial = $Matches[1]; State = $Matches[2]; Detail = $Matches[3].Trim() }
            }
        }
        if ($Serial) { $devices = @($devices | Where-Object { $_.Serial -eq $Serial }) }
        $ready = @($devices | Where-Object { $_.State -eq 'device' })
        if ($ready.Count -gt 0) { break }
        if (-not $told) {
            $told = $true
            Write-Host 'WAITING FOR THE QUEST HEADSET (up to 2 minutes)...' -ForegroundColor Yellow
            Write-Host '  1. Turn on Developer Mode in the Meta Horizon phone app: Devices > your headset > Headset settings.'
            Write-Host '  2. Connect the headset with a USB-C data cable. A charge-only cable is not detected.'
            Write-Host '  3. Put on the headset and accept Allow USB debugging (tick Always allow from this computer).'
        }
        if ([DateTime]::UtcNow -ge $deadline) {
            if (@($devices | Where-Object { $_.State -match 'unauthorized|authorizing' }).Count) {
                throw 'The headset is connected but USB debugging is not allowed yet. Accept Allow USB debugging in the headset and run this file again.'
            }
            if (@($devices | Where-Object { $_.State -match 'offline|connecting' }).Count) {
                throw 'The headset connection is offline. Reconnect the cable or use another USB port, then run this file again.'
            }
            throw 'No Quest headset was found. Check Developer Mode, the USB-C data cable and the Allow USB debugging prompt.'
        }
        Start-Sleep -Seconds 2
    }
    $choice = $ready[0]
    if ($ready.Count -gt 1) {
        if ($NonInteractive) { throw 'More than one headset is connected. Add -Serial <id>.' }
        Write-Host 'Connected devices:'
        for ($i = 0; $i -lt $ready.Count; $i++) { Write-Host "  [$($i + 1)] $($ready[$i].Serial) $($ready[$i].Detail)" }
        [int]$number = 0
        if (-not [int]::TryParse((Read-Host 'Choose the headset by number'), [ref]$number) -or $number -lt 1 -or $number -gt $ready.Count) {
            throw 'Invalid headset number.'
        }
        $choice = $ready[$number - 1]
    }
    $script:Headset = $choice.Serial
    $model = Invoke-Shell 'getprop ro.product.model'
    if ($model -notmatch '^Quest\s*3S?$') { throw "GTA IV VR runs on Quest 3 and Quest 3S. This device reports '$model'." }
    Write-Host "Headset: $model ($($script:Headset))"
}

function Start-BoostHelper {
    $source = Join-Path $PSScriptRoot 'gta4-boost.sh'
    $copy = Join-Path ([IO.Path]::GetTempPath()) "gta4-boost-$PID.sh"
    try {
        # A checkout with Windows line ends would break the headset's shell.
        [IO.File]::WriteAllText($copy, ([IO.File]::ReadAllText($source) -replace "`r", ''), (New-Object Text.UTF8Encoding($false)))
        Invoke-Adb -Arguments @('push', $copy, '/data/local/tmp/gta4-boost.sh') | Out-Null
    }
    finally { Remove-Item -LiteralPath $copy -Force -ErrorAction SilentlyContinue }
    Invoke-Shell 'sh /data/local/tmp/gta4-boost.sh start' | Out-Null
    for ($i = 0; $i -lt 5; $i++) {
        Start-Sleep -Seconds 1
        $state = Invoke-Shell 'sh /data/local/tmp/gta4-boost.sh status'
        if ($state -match 'helper: running') { return $true }
    }
    return $false
}
