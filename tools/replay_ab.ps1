# Replays a recording five ways with the Windows build and compares the result with the baseline screenshots.
#   <Tag>_shots      plain, screenshots every 10th frame from 300 to 1800 -> must equal <Folder>\base byte for byte
#   <Tag>_check      both check modes (GE state B1, renderer state cache B2), no screenshots -> no "check" lines, no CHECK FAILED
#   <Tag>_speed      plain, no screenshots                                -> GE list time, state copies and cache hits per second
#   <Tag>_speed_nocache  ALJIBAXC_NO_STATE_CACHE=1 (B2 off, B1 on)        -> B2's effect
#   <Tag>_speed_base ALJIBAXC_NO_STATE_CACHE=1 + ALJIBAXC_GE_STATE_COPY_ALL=1 (B1 and B2 off) -> the effect of both
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File tools\replay_ab.ps1 -Folder <replay folder with stage0.rec and base\> [-Tag b2]
param(
    [Parameter(Mandatory = $true)][string]$Folder,
    [string]$Tag = "b2",
    [string]$Rec = "stage0.rec",
    [int]$Frames = 1800
)
$ErrorActionPreference = "Stop"
$d = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $d "build\dist\AljibaXC\AljibaXC.exe"
$log = Join-Path $d "build\dist\AljibaXC\aljibaxc.log"
$iso = Join-Path $d "dist\AljibaXC\game\game.iso"
$saves = Join-Path $d "dist\AljibaXC\saves"
$settings = Join-Path $d "dist\AljibaXC\settings.ini"
foreach ($p in @($exe, $iso, $saves, $settings, (Join-Path $Folder $Rec), (Join-Path $Folder "base"))) {
    if (-not (Test-Path $p)) { throw "missing: $p" }
}
$envNames = @("ALJIBAXC_SHOT_RANGE", "ALJIBAXC_SHOT_EVERY", "ALJIBAXC_CHECK_GE_STATE", "ALJIBAXC_GE_STATE_COPY_ALL",
    "ALJIBAXC_CHECK_STATE_CACHE", "ALJIBAXC_NO_STATE_CACHE")

function Invoke-Replay([string]$Name, [hashtable]$Envs, [bool]$Shots) {
    $logCopy = Join-Path $Folder "$Tag`_$Name.log"
    if (Test-Path $logCopy) { throw "already exists: $logCopy (use another -Tag)" }
    $dir = Join-Path $Folder "$Tag`_$Name"
    if ($Shots) { New-Item -ItemType Directory $dir | Out-Null }
    foreach ($n in $envNames) { Remove-Item "Env:$n" -ErrorAction SilentlyContinue }
    foreach ($k in $Envs.Keys) { Set-Item "Env:$k" $Envs[$k] }
    if ($Shots) { $env:ALJIBAXC_SHOT_RANGE = "300:$Frames`:$dir"; $env:ALJIBAXC_SHOT_EVERY = "10" }
    Write-Host "replay $Name ..."
    Start-Process -Wait -FilePath $exe -ArgumentList @("--replay", (Join-Path $Folder $Rec), "--fast", "--frames", "$Frames",
        "--iso", $iso, "--ms", $saves, "--settings", $settings)
    foreach ($n in $envNames) { Remove-Item "Env:$n" -ErrorAction SilentlyContinue }
    Copy-Item $log $logCopy
    return $dir
}

function Get-Median($values) {
    $v = @($values | Sort-Object)
    if ($v.Count -eq 0) { return [double]::NaN }
    return $v[[int][Math]::Floor(($v.Count - 1) / 2)]
}

# Heavy-part [perf] lines only (100000 draws a second or more): medians.
function Get-HeavyStats([string]$LogFile) {
    $ge = @(); $copies = @(); $draws = @(); $us = @(); $hit = @(); $miss = @(); $na = @()
    foreach ($line in (Get-Content $LogFile)) {
        if ($line -notmatch '^\[perf\]') { continue }
        if (-not ($line -match 'per s: (\d+) draws')) { continue }
        $n = [double]$Matches[1]
        if ($n -lt 100000) { continue }
        $draws += $n
        $fps = 0.0
        if ($line -match 'frame \d+: ([0-9.]+) fps') { $fps = [double]$Matches[1] }
        if ($line -match 'GE lists ([0-9.]+)') { $g = [double]$Matches[1]; $ge += $g; $us += ($g * $fps / $n * 1000.0) }
        if ($line -match '(\d+) state copies/s') { $copies += [double]$Matches[1] }
        if ($line -match 'state cache (\d+) hit, (\d+) miss, (\d+) n/a') { $hit += [double]$Matches[1]; $miss += [double]$Matches[2]; $na += [double]$Matches[3] }
    }
    return [pscustomobject]@{ Windows = $draws.Count; GeListsMs = (Get-Median $ge); UsPerDraw = (Get-Median $us); DrawsPerS = (Get-Median $draws);
        StateCopiesPerS = (Get-Median $copies); CacheHit = (Get-Median $hit); CacheMiss = (Get-Median $miss); CacheNa = (Get-Median $na) }
}

$shotDir = Invoke-Replay "shots" @{} $true
$null = Invoke-Replay "check" @{ ALJIBAXC_CHECK_GE_STATE = "1"; ALJIBAXC_CHECK_STATE_CACHE = "1" } $false
$null = Invoke-Replay "speed" @{} $false
$null = Invoke-Replay "speed_nocache" @{ ALJIBAXC_NO_STATE_CACHE = "1" } $false
$null = Invoke-Replay "speed_base" @{ ALJIBAXC_NO_STATE_CACHE = "1"; ALJIBAXC_GE_STATE_COPY_ALL = "1" } $false

Write-Host "`n== pictures against base =="
$base = Join-Path $Folder "base"
$differ = 0; $missing = 0; $total = 0
foreach ($f in Get-ChildItem $base) {
    $total++
    $other = Join-Path $shotDir $f.Name
    if (-not (Test-Path $other)) { $missing++; continue }
    if ((Get-FileHash $f.FullName -Algorithm MD5).Hash -ne (Get-FileHash $other -Algorithm MD5).Hash) { $differ++ }
}
Write-Host "$total base files: $missing missing, $differ differ  (expected: 0 and 0)"

Write-Host "`n== check mode =="
$checkLog = Join-Path $Folder "$Tag`_check.log"
$bad = @(Select-String -Path $checkLog -Pattern 'ge-state-check|state-cache-check|CHECK FAILED')
Write-Host "check lines: $($bad.Count)  (expected: 0)"
$bad | Select-Object -First 5 | ForEach-Object { Write-Host ("  " + $_.Line.Substring(0, [Math]::Min(200, $_.Line.Length))) }
$ok = @(Select-String -Path $checkLog -Pattern 'replay\] summary')
Write-Host "replay finished normally: $($ok.Count -ge 1)"

Write-Host "`n== speed (heavy-part [perf] lines with 100000+ draws/s, medians) =="
foreach ($run in @(@("speed", "B1+B2 on"), @("speed_nocache", "B2 off     "), @("speed_base", "B1+B2 off "))) {
    $st = Get-HeavyStats (Join-Path $Folder "$Tag`_$($run[0]).log")
    Write-Host ("{0}: GE lists {1} ms/vblank, {2:N3} us per draw, {3} draws/s, {4} state copies/s, cache {5} hit / {6} miss / {7} n/a per s, {8} windows" -f
        $run[1], $st.GeListsMs, $st.UsPerDraw, $st.DrawsPerS, $st.StateCopiesPerS, $st.CacheHit, $st.CacheMiss, $st.CacheNa, $st.Windows)
}
