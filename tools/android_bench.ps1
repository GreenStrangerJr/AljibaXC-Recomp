# SPDX-License-Identifier: GPL-2.0-or-later
<#
.SYNOPSIS
  Plays an input recording on the connected Android device and measures it.
  The app replays the recording from saves and settings of its own (the device's
  saves and settings.ini are not touched), writes one line of timing per frame
  (docs/PERFORMANCE.md), and stops when the recording ends; this script then
  fetches that file and the log and summarises them with tools\perf_summary.py.
  The same workload on every build and device: compare guest_ms (the game's
  code, HLE and kernel) and cpu_ms (the whole process) between builds.

.EXAMPLE
  # The device connected with USB debugging (or wireless debugging), awake,
  # the app installed and started once before (it has its disc image):
  powershell -ExecutionPolicy Bypass -File tools\android_bench.ps1 -Bench ..\bench\stage1 -Label installed

.NOTES
  -Bench is a folder with one input recording (*.rec), the settings.ini it was
  recorded with, and saves\ (the memory stick it started from: saves\PSP\SAVEDATA\...).
  It is copied to the device as Android/data/<package>/files/bench_run on each run,
  so every run starts from the same saves. Its settings.ini is used with
  perf_csv=1 and perf_overlay=0, and without its disc image path.
  Results: <Bench>\results\<model>-<label>-<date>.csv and .log (or -Out).
  Android throttles when hot: let the device cool between runs, keep its
  charging state the same, and repeat each build at least twice.
#>
param(
    [Parameter(Mandatory = $true)][string]$Bench,
    [Parameter(Mandatory = $true)][string]$Label,
    [string]$App = "aljibaxc",            # aljibaxc, us (the US-only test app), or a package name
    [string]$Out = "",
    [string]$Serial = "",                 # adb serial, when more than one device is connected
    [double]$Skip = 5,                    # seconds left out at the start (loading, shader creation)
    [int]$TimeoutMinutes = 20,
    [string]$Adb = ""
)
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$packages = @{ aljibaxc = "io.github.greenstrangerjr.aljibaxc"; us = "io.github.greenstrangerjr.aljibaxc.us" }
$package = if ($packages.ContainsKey($App)) { $packages[$App] } else { $App }
# The activity keeps its class name in the US app (only the package is renamed).
$activity = "$package/io.github.greenstrangerjr.aljibaxc.AljibaXCActivity"

if (-not $Adb) {
    $cmd = Get-Command adb -ErrorAction SilentlyContinue
    $sdkAdb = Join-Path $env:LOCALAPPDATA "Android\Sdk\platform-tools\adb.exe"
    if ($cmd) { $Adb = $cmd.Source } elseif (Test-Path $sdkAdb) { $Adb = $sdkAdb } else { throw "adb not found: install Android SDK Platform-Tools or pass -Adb" }
}
$adbArgs = @(); if ($Serial) { $adbArgs = @("-s", $Serial) }
function AdbRun { & $Adb @adbArgs @args; if ($LASTEXITCODE) { throw "adb $($args -join ' ') failed" } }
function Shell([string]$c) { (& $Adb @adbArgs shell $c 2>$null | Out-String).Trim() }

$Bench = (Resolve-Path $Bench).Path
$rec = @(Get-ChildItem $Bench -Filter *.rec -File)
if ($rec.Count -ne 1) { throw "$Bench must hold exactly one input recording (*.rec); it has $($rec.Count)" }
$rec = $rec[0]
if (-not (Test-Path (Join-Path $Bench "settings.ini"))) { throw "$Bench\settings.ini not found" }
if (-not (Test-Path (Join-Path $Bench "saves\PSP\SAVEDATA"))) { throw "$Bench\saves\PSP\SAVEDATA not found" }
if (-not $Out) { $Out = Join-Path $Bench "results" }
New-Item -ItemType Directory -Force $Out | Out-Null

$devices = @(& $Adb devices | Select-String "\tdevice$")
if (-not $Serial -and $devices.Count -ne 1) { throw "$($devices.Count) devices connected over adb: connect one, or pass -Serial (adb devices lists them)" }
$model = Shell "getprop ro.product.model"
$files = "/storage/emulated/0/Android/data/$package/files"
if ((Shell "ls -d $files 2>/dev/null") -ne $files) { throw "$package has no files folder on $model yet: install the app and start it once" }
$updated = (Shell "dumpsys package $package | grep -m1 lastUpdateTime") -replace '.*=', ''

# A copy of the bench folder for the device: its settings with the timing file on.
$stage = Join-Path ([IO.Path]::GetTempPath()) ("aljibaxc_bench_" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory $stage | Out-Null
try {
    Copy-Item $rec.FullName $stage
    Copy-Item (Join-Path $Bench "saves") $stage -Recurse
    $ini = Get-Content (Join-Path $Bench "settings.ini") | Where-Object { $_ -notmatch '^\s*iso\s*=' } | ForEach-Object {
        $_ -replace '^\s*perf_csv\s*=\s*\d+', 'perf_csv=1' -replace '^\s*perf_overlay\s*=\s*\d+', 'perf_overlay=0'
    }
    if (-not ($ini | Where-Object { $_ -match '^perf_csv=1' })) { $ini += @("[debug]", "perf_csv=1") }
    [IO.File]::WriteAllText((Join-Path $stage "settings.ini"), (($ini -join "`n") + "`n"))
    $dev = "$files/bench_run"
    $argsFile = Join-Path $stage "aljibaxc_next_args.txt"
    [IO.File]::WriteAllText($argsFile, ((@("--ms", "$dev/saves", "--settings", "$dev/settings.ini", "--replay", "$dev/$($rec.Name)") -join "`n") + "`n"))

    Write-Host "$model, $package (installed $updated): $($rec.Name), label '$Label'"
    AdbRun shell am force-stop $package
    Shell "rm -rf $dev" | Out-Null
    AdbRun push $stage $dev | Out-Null
    Shell "rm -f $dev/aljibaxc_next_args.txt" | Out-Null
    AdbRun push $argsFile "$files/aljibaxc_next_args.txt" | Out-Null
    # The app appends to its log when started with arguments: start a fresh one,
    # keeping the last as aljibaxc-previous.log as a normal start does.
    Shell "mv -f $files/aljibaxc.log $files/aljibaxc-previous.log 2>/dev/null" | Out-Null
    $before = @((Shell "ls $files/captures 2>/dev/null") -split '\s+' | Where-Object { $_ })
    $plugged = Shell "dumpsys battery | grep -E 'AC powered|USB powered|Wireless powered'"
    $temp0 = (Shell "dumpsys battery | grep -m1 temperature") -replace '\D', ''

    Write-Host "playing the recording (real time; leave the device alone, screen on)..."
    $t0 = Get-Date
    AdbRun shell am start -n $activity | Out-Null
    $deadline = $t0.AddMinutes($TimeoutMinutes)
    $finished = $false
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Seconds 3
        if ((Shell "grep -c 'replay\] summary' $files/aljibaxc.log 2>/dev/null") -match '^[1-9]') { $finished = $true; break }
        if (((Get-Date) - $t0).TotalSeconds -gt 20 -and -not (Shell "pidof $package")) { break }
    }
    $wall = ((Get-Date) - $t0).TotalSeconds
    # The host closes the timing file as it stops: give it time to exit by itself.
    for ($i = 0; $i -lt 15 -and (Shell "pidof $package"); $i++) { Start-Sleep -Seconds 1 }
    $temp1 = (Shell "dumpsys battery | grep -m1 temperature") -replace '\D', ''
    AdbRun shell am force-stop $package
    Shell "rm -f $files/aljibaxc_next_args.txt" | Out-Null

    $name = "{0}-{1}-{2}" -f ($model -replace '[^A-Za-z0-9]+', '_'), ($Label -replace '[^A-Za-z0-9_.-]+', '_'), (Get-Date -Format "yyyyMMdd-HHmmss")
    $log = Join-Path $Out "$name.log"
    AdbRun pull "$files/aljibaxc.log" $log | Out-Null
    $after = @((Shell "ls $files/captures 2>/dev/null") -split '\s+' | Where-Object { $_ -match '^perf_.*\.csv$' -and $before -notcontains $_ } | Sort-Object)
    $csv = $null
    if ($after.Count) {
        $csv = Join-Path $Out "$name.csv"
        AdbRun pull "$files/captures/$($after[-1])" $csv | Out-Null
        Shell "rm -f $files/captures/$($after[-1])" | Out-Null
    }
} finally {
    Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue
}

$text = Get-Content $log
Write-Host ""
$text | Select-String -Pattern '^\[host\] release:|^\[replay\] (playing|summary)|^\[perf\] performance hints' | Select-Object -First 4 | ForEach-Object { Write-Host $_.Line }
$drift = @($text | Select-String -SimpleMatch "game state differs").Count
$aot = @($text | Select-String -SimpleMatch "[aot]").Count
Write-Host ("{0:N0} s; battery {1:N1} -> {2:N1} C{3}; state differences {4}; [aot] lines {5}" -f $wall, ([double]$temp0 / 10), ([double]$temp1 / 10),
    $(if ($plugged -match 'true') { ", charging" } else { "" }), $drift, $aot)
if (-not $finished) { Write-Host "the recording did not finish (timeout, or the app stopped): see $log" -ForegroundColor Yellow }
if ($drift) { Write-Host "the replay drifted from the recording: the runs are not the same workload" -ForegroundColor Yellow }
if (-not $csv) { throw "no timing file was written: see $log" }
Write-Host ""
python (Join-Path $Root "tools\perf_summary.py") $csv --skip $Skip
Write-Host "`n$csv`n$log"
