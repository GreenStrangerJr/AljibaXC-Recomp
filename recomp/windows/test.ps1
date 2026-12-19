# SPDX-License-Identifier: GPL-2.0-or-later
# Repeatable 60 fps tests: record the controller once, replay it after each
# change, read the judder meter.
#
#   Record (you play; quit the game when done):
#     powershell -ExecutionPolicy Bypass -File recomp\windows\test.ps1 -Record stage0
#   Test (build, then replay every recording with a minimized, unfocused window):
#     powershell -ExecutionPolicy Bypass -File recomp\windows\test.ps1
#   Options: -Replay stage0,stage1 (only these)  -NoBuild  -Aot (regenerate the
#            game code too)  -Trace (ALJIBAXC_TRACE_REANIM diagnostics)  -Realtime (replay
#            at the game's real speed; by default a replay runs as fast as it can)
#            -Fps30 (replay at 30 fps, to compare)  -Sound (log every sound start)
#            -Variants "name:ENV=value;ENV2=value",... (each recording replayed once per
#            variant with those environment variables; "30fps" as a value: at 30 fps)
#
# Everything runs at below-normal priority, so the PC stays usable (a build still
# keeps the CPU busy for a minute or two). Results: tests\results\<date time>\.
# A recording keeps a copy of the memory stick (your saves) and settings it
# started from, so every replay starts from the same state; your own memory
# stick and settings are never written by a replay. tests\ is not committed.
param(
    [string]$Record = "",
    [string[]]$Replay = @(),
    [switch]$NoBuild,
    [switch]$Aot,
    [switch]$Trace,
    [switch]$Realtime,
    [switch]$Fps30,
    [switch]$Sound,
    [string[]]$Variants = @()
)
$ErrorActionPreference = "Stop"
(Get-Process -Id $PID).PriorityClass = "BelowNormal"     # inherited by the build and the game

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$Exe = Join-Path $Root "build\AljibaXC.exe"
$Iso = Join-Path $Root "game.iso"
$Ms = Join-Path $Root "memstick"
$Settings = Join-Path $Root "build\settings.ini"
$Tests = Join-Path $Root "tests"
$Recordings = Join-Path $Tests "recordings"
$Work = Join-Path $Tests "work"
$Stamp = Get-Date -Format "yyyy-MM-dd HHmmss"
$Out = Join-Path $Tests "results\$Stamp"
New-Item -ItemType Directory -Force -Path $Recordings, $Out | Out-Null

function Fresh-Work([string]$msFrom, [string]$settingsFrom) {
    if (Test-Path $Work) { Remove-Item -Recurse -Force $Work }
    New-Item -ItemType Directory -Force -Path $Work | Out-Null
    if (Test-Path $msFrom) { Copy-Item -Recurse $msFrom (Join-Path $Work "memstick") }
    if (Test-Path $settingsFrom) { Copy-Item $settingsFrom (Join-Path $Work "settings.ini") }
}

function Run-Host([string]$log, [string]$extra) {
    $cmd = "`"$Exe`" --iso `"$Iso`" --ms `"$Work\memstick`" --settings `"$Work\settings.ini`" $extra > `"$log`" 2>&1"
    cmd /c $cmd
}

if (-not $NoBuild) {
    Write-Host "== build (log: $Out\build.txt)"
    $buildArgs = @("-ExecutionPolicy", "Bypass", "-File", (Join-Path $PSScriptRoot "build_windows.ps1"))
    if ($Aot) { $buildArgs += @("-Aot", "-Iso", $Iso) }
    & powershell @buildArgs *> (Join-Path $Out "build.txt")
    if ($LASTEXITCODE -ne 0) {
        Write-Host "build FAILED - last lines:"
        Get-Content (Join-Path $Out "build.txt") -Tail 25
        exit 1
    }
}
if (-not (Test-Path $Exe)) { Write-Host "no $Exe - build first"; exit 1 }

if ($Record -ne "") {
    $snapMs = Join-Path $Recordings "$Record.memstick"
    $snapSettings = Join-Path $Recordings "$Record.settings.ini"
    if (Test-Path $snapMs) { Remove-Item -Recurse -Force $snapMs }
    if (Test-Path $Ms) { Copy-Item -Recurse $Ms $snapMs }
    if (Test-Path $Settings) { Copy-Item -Force $Settings $snapSettings }
    Fresh-Work $snapMs $snapSettings
    Write-Host "== recording '$Record': play, then quit the game (Esc -> Quit, or close the window)"
    $env:ALJIBAXC_JUDDER = "1"
    Run-Host (Join-Path $Out "record_$Record.txt") "--record `"$(Join-Path $Recordings "$Record.aljibaxcrec")`""
    Remove-Item Env:ALJIBAXC_JUDDER
    Write-Host "saved: $(Join-Path $Recordings "$Record.aljibaxcrec")"
    exit 0
}

$names = if ($Replay.Count -gt 0) { $Replay } else {
    Get-ChildItem $Recordings -Filter *.aljibaxcrec | ForEach-Object { $_.BaseName }
}
if (-not $names) { Write-Host "no recordings yet: record one with -Record <name>"; exit 1 }
if ($Trace) { $env:ALJIBAXC_TRACE_REANIM = "1"; $env:ALJIBAXC_TRACE_EXTRA_HLE = "1" }
if ($Sound) { $env:ALJIBAXC_TRACE_SAS = "1" }
# (powershell -File passes "a,b" as one string: split it here)
$Variants = @($Variants | ForEach-Object { $_.Split(",") } | Where-Object { $_ -ne "" })
$runs = if ($Variants.Count -gt 0) { $Variants } else { @("") }
foreach ($name in $names) {
    $rec = Join-Path $Recordings "$name.aljibaxcrec"
    if (-not (Test-Path $rec)) { Write-Host "no recording $rec"; continue }
    foreach ($variant in $runs) {
        $vname = ""; $vsets = @(); $v30 = $Fps30
        if ($variant -ne "") {
            $parts = $variant.Split(":", 2)
            $vname = "_" + $parts[0]
            if ($parts.Count -gt 1) {
                foreach ($kv in $parts[1].Split(";")) {
                    if ($kv -eq "30fps") { $v30 = $true; continue }
                    $p = $kv.Split("=", 2)
                    if ($p.Count -eq 2) { $vsets += , $p; Set-Item -Path "Env:$($p[0])" -Value $p[1] }
                }
            }
        }
        Fresh-Work (Join-Path $Recordings "$name.memstick") (Join-Path $Recordings "$name.settings.ini")
        $suffix = if ($Fps30 -and $variant -eq "") { "_30fps" } else { $vname }
        $log = Join-Path $Out "$name$suffix.txt"
        Write-Host "== replay '$name'$(if ($vname) { " variant $($vname.Substring(1))" }) (log: $log)"
        $t0 = Get-Date
        $speed = if ($Realtime) { "" } else { " --fast" }
        if ($v30) { $speed += " --fps30" }
        $dumpDir = Join-Path $Out "dumps$vname"
        if ($env:ALJIBAXC_DUMP_RAM_AT) { New-Item -ItemType Directory -Force -Path $dumpDir | Out-Null; $env:ALJIBAXC_DUMP_DIR = $dumpDir }
        Run-Host $log "--replay `"$rec`" --test-window --no-audio$speed"
        foreach ($p in $vsets) { Remove-Item -Path "Env:$($p[0])" -ErrorAction SilentlyContinue }
        $secs = [int]((Get-Date) - $t0).TotalSeconds
        Write-Host "   finished in $secs s"
        Select-String -Path $log -Pattern '^\[replay\] (summary|the game state)|^\[judder\] final' | ForEach-Object { "   " + $_.Line }
    }
}
if ($Trace) { Remove-Item Env:ALJIBAXC_TRACE_REANIM; Remove-Item Env:ALJIBAXC_TRACE_EXTRA_HLE }
if ($Sound) { Remove-Item Env:ALJIBAXC_TRACE_SAS }
Write-Host "results: $Out"
