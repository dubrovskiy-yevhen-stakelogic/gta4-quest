<#
Signs a release build and packs it as the mod file VR Mods Hub installs. Maintainer tool; it uploads nothing.
First run VARIANT=release bash BUILD.sh, then this script.

  -SigningRoot <dir>        Private folder with the release key. Keep a backup: every update needs the same key.
  -InitializeSigningKey     Create the key. For the first release only.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$SigningRoot,
    [string]$Apk = '',
    [string]$OutDir = '',
    [string]$BuildTools = '',
    [switch]$InitializeSigningKey
)
Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Apk) { $Apk = Join-Path $root 'os\android\app\build\outputs\apk\release\app-release-unsigned.apk' }
if (-not $OutDir) { $OutDir = Join-Path $root 'out\release' }
if (-not $BuildTools) { $BuildTools = Join-Path $env:ANDROID_HOME 'build-tools\35.0.0' }
$java = Join-Path $env:JAVA_HOME 'bin\java.exe'
$keytool = Join-Path $env:JAVA_HOME 'bin\keytool.exe'
$alias = 'gta4-quest'
$store = Join-Path $SigningRoot 'gta4-quest-release.p12'
$secret = Join-Path $SigningRoot 'gta4-quest-release-password.clixml'

function Invoke-Tool([string]$Tool, [string[]]$Arguments) {
    $old = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
    try { $lines = @(& $Tool @Arguments 2>&1 | ForEach-Object { "$_" }) } finally { $ErrorActionPreference = $old }
    if ($LASTEXITCODE -ne 0) { throw "$(Split-Path -Leaf $Tool) failed.`n$($lines -join "`n")" }
    return $lines
}

$hasKey = Test-Path -LiteralPath $store -PathType Leaf
if ($hasKey -and $InitializeSigningKey) { throw 'The release key exists already.' }
if (-not $hasKey -and -not $InitializeSigningKey) { throw "No release key in $SigningRoot. Use -InitializeSigningKey for the first release only." }
$badging = (Invoke-Tool (Join-Path $BuildTools 'aapt.exe') @('dump', 'badging', $Apk)) -join "`n"
if ($badging -notmatch "package: name='io\.github\.gta4\.quest' versionCode='(\d+)' versionName='(\d+\.\d+\.\d+)'") { throw 'Unexpected package or version.' }
$version = $Matches[2]
if ($badging -match 'application-debuggable') { throw 'This is a debug build.' }

try {
    if (-not $hasKey) {
        New-Item -ItemType Directory -Force -Path $SigningRoot | Out-Null
        $bytes = New-Object byte[] 32
        $random = [Security.Cryptography.RandomNumberGenerator]::Create()
        $random.GetBytes($bytes); $random.Dispose()
        $env:GTA4_STORE_PASSWORD = [Convert]::ToBase64String($bytes)
        # Windows protects this file for the current account. It cannot be read on another PC.
        New-Object Management.Automation.PSCredential($alias, (ConvertTo-SecureString $env:GTA4_STORE_PASSWORD -AsPlainText -Force)) | Export-Clixml -LiteralPath $secret
        Invoke-Tool $keytool @('-genkeypair', '-noprompt', '-alias', $alias, '-dname', 'CN=GTA IV VR for Quest Release', '-keyalg', 'RSA', '-keysize', '4096',
            '-validity', '10000', '-storetype', 'PKCS12', '-keystore', $store, '-storepass:env', 'GTA4_STORE_PASSWORD', '-keypass:env', 'GTA4_STORE_PASSWORD') | Out-Null
        Write-Host "Created the release key in $SigningRoot. Back it up now."
    }
    else { $env:GTA4_STORE_PASSWORD = (Import-Clixml -LiteralPath $secret).GetNetworkCredential().Password }
    New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
    $signed = Join-Path $OutDir "gta4-quest-$version.apk"
    $aligned = "$signed.aligned"
    Invoke-Tool (Join-Path $BuildTools 'zipalign.exe') @('-f', '-P', '16', '4', $Apk, $aligned) | Out-Null
    $signer = Join-Path $BuildTools 'lib\apksigner.jar'
    Invoke-Tool $java @('-jar', $signer, 'sign', '--ks', $store, '--ks-key-alias', $alias, '--ks-pass', 'env:GTA4_STORE_PASSWORD', '--out', $signed, $aligned) | Out-Null
    Remove-Item -LiteralPath $aligned
}
finally { Remove-Item Env:GTA4_STORE_PASSWORD -ErrorAction SilentlyContinue }
$verify = Invoke-Tool $java @('-jar', $signer, 'verify', '--print-certs', $signed)
$cert = @($verify | Where-Object { $_ -match '^Signer #1 certificate SHA-256 digest: ([0-9a-f]{64})$' } | ForEach-Object { $_.Substring($_.Length - 64) })
if ($cert.Count -ne 1) { throw 'Expected one signer.' }
$pack = Join-Path $OutDir "VRMods-gta4-quest-$version.vrmod"
if (Test-Path -LiteralPath $pack) { Remove-Item -LiteralPath $pack }
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$zip = [IO.Compression.ZipFile]::Open($pack, [IO.Compression.ZipArchiveMode]::Create)
try { [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $signed, (Split-Path -Leaf $signed), [IO.Compression.CompressionLevel]::Optimal) }
finally { $zip.Dispose() }
Write-Host "APK     $signed"
Write-Host "Release $pack"
Write-Host "SHA-256 $((Get-FileHash -Algorithm SHA256 -LiteralPath $pack).Hash.ToLowerInvariant())"
Write-Host "Signer  $($cert[0])"
