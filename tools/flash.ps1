#!/usr/bin/env pwsh
<#
.SYNOPSIS
    Fast flash for ToDoHelper (ESP32-S31-Korvo on COM34).

.DESCRIPTION
    `idf.py flash` is roughly 3.4x slower than necessary on this target, for two
    reasons (measured when the image was 4.16 MB):

        idf.py flash (460800, --no-stub)   147.9 s   224.6 kbit/s
        921600 + --no-stub                  98.7 s   337.4 kbit/s
        921600 + stub loader                35.8 s   930.9 kbit/s

    1. idf.py hardcodes `--no-stub` for esp32s31, which uses the ROM download
       protocol: no compression, smaller chunks. Dropping it enables the stub
       loader, which compresses the image. This is the dominant win.
    2. The upload baud defaults to 460800. It is **not** a Kconfig option in
       IDF v6 (there is no CONFIG_ESPTOOLPY_BAUD* symbol to set) - only the
       `-b` flag or the ESPBAUD environment variable control it.

    The offsets and the file list are **not** written down here any more: they
    are read from `build/flash_args`, the file idf.py itself generates from the
    partition table. The previous hand-written list had drifted (it still wrote
    the app to 0x10000, the pre-v1.11.0 factory offset, which lands in
    otadata/phy_init on the current two-slot layout, and it pointed at the old
    asset output directory). A hard-coded flash map is a trap: the build system
    already knows the truth, so ask it.

    Always build first; this script only flashes.

.EXAMPLE
    pwsh tools/flash.ps1
    pwsh tools/flash.ps1 -Port COM34 -Baud 921600 -NoBuild
#>
[CmdletBinding()]
param(
    [string]$Port = 'COM34',
    [int]$Baud = 921600,
    [switch]$NoBuild,
    [switch]$Monitor
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

if (-not $NoBuild) {
    Write-Host '== build ==' -ForegroundColor Cyan
    & idf.py build
    if ($LASTEXITCODE -ne 0) { throw "build failed ($LASTEXITCODE)" }
}

# esptool refuses to open the port while a monitor holds it, and a stale
# idf_monitor is the usual reason a flash "mysteriously" fails.
Get-CimInstance Win32_Process -Filter "Name like '%python%'" |
    Where-Object { $_.CommandLine -match 'idf_monitor|esp_idf_monitor' } |
    ForEach-Object {
        Write-Host "closing monitor pid $($_.ProcessId)" -ForegroundColor Yellow
        Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue
    }
Start-Sleep -Seconds 1

$buildDir = Join-Path $root 'build'
$flashArgs = Join-Path $buildDir 'flash_args'
if (-not (Test-Path $flashArgs)) {
    throw "build/flash_args not found - run 'idf.py build' first"
}

# Sanity check: every image in flash_args must exist, and the app image must
# still fit the slot we are about to write it to. Both failures are silent on
# the wire (esptool happily writes a stale file), so catch them here.
$tokens = (Get-Content $flashArgs -Raw) -split '\s+' | Where-Object { $_ -ne '' }
for ($i = 0; $i -lt $tokens.Count; $i++) {
    if ($tokens[$i] -match '^0x[0-9a-fA-F]+$' -and $i + 1 -lt $tokens.Count) {
        $img = Join-Path $buildDir $tokens[$i + 1]
        if (-not (Test-Path $img)) { throw "image listed in flash_args is missing: $img" }
    }
}
$appBin = Join-Path $buildDir 'todohelper.bin'
if (Test-Path $appBin) {
    $appSize = (Get-Item $appBin).Length
    $slotSize = 0x3E0000
    if ($appSize -gt $slotSize) {
        throw ("todohelper.bin is 0x{0:x} bytes, larger than the 0x{1:x} OTA slot" -f $appSize, $slotSize)
    }
}

$esptool = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
if (-not (Test-Path $esptool)) { $esptool = 'python' }

# flash_args carries --flash-mode/-freq/-size and paths relative to build/,
# which is why the process is started there. No --no-stub on purpose: that is
# the whole point (see the header).
$esptoolArgs = @(
    '-m', 'esptool', '--chip', 'esp32s31', '-p', $Port, '-b', "$Baud",
    '--before=default-reset', '--after=hard-reset',
    'write-flash', '@flash_args'
)

Write-Host "== flash @ $Baud baud (stub + compression, offsets from build/flash_args) ==" -ForegroundColor Cyan
Push-Location $buildDir
try {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    & $esptool @esptoolArgs
    $code = $LASTEXITCODE
    $sw.Stop()
} finally {
    Pop-Location
}
Write-Host ("flash finished in {0:N1} s" -f $sw.Elapsed.TotalSeconds) -ForegroundColor Green

if ($code -ne 0) { throw "flash failed ($code)" }

if ($Monitor) {
    & idf.py -p $Port monitor
}
