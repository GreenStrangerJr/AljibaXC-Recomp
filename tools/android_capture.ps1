# SPDX-License-Identifier: GPL-2.0-or-later
<#
.SYNOPSIS
  Prepares one named Android test (settings.ini + aljibaxc_env.txt on the connected
  device) and fetches its results afterwards. For the 1.02 investigation of the Android
  crackling sound and the speed of the main game (docs/PERFORMANCE.md, "Android capture").

.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File tools\android_capture.ps1 -Test perf-base -Phase prepare
  (play the same stretch, quit the game with its own exit)
  powershell -NoProfile -ExecutionPolicy Bypass -File tools\android_capture.ps1 -Test perf-base -Phase fetch

.NOTES
  prepare: closes the app, backs up the device's settings.ini once (settings.ini.before-capture),
  sets the keys of the test, writes or removes aljibaxc_env.txt. fetch: pulls the log (and for perf-*
  tests the newest per-frame CSV) into $Out and prints what matters. restore: puts the original
  settings.ini back and removes aljibaxc_env.txt.
  Needs the 1.02 build run once (it writes android_audio_min_frames into settings.ini).
#>
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet("audio-512", "audio-0", "audio-1024", "audio-2048", "audio-frames1024", "audio-frames512", "audio-frames2048", "audio-powersave",
                 "perf-base", "perf-res1", "perf-nofb", "perf-compat-off", "perf-hints", "perf-fps30",
                 "clean", "lean-off", "nohint", "hint-vblank", "worker", "nomenu", "repeat-old", "fps30", "cow-old", "res1", "auto-on", "gpu-raw", "reuse", "cores", "counters", "profile", "profile-cg", "heavy", "pgo", "restore")]
    [string]$Test,
    [ValidateSet("prepare", "fetch")][string]$Phase = "prepare",
    [string]$Package = "io.github.greenstrangerjr.aljibaxc",
    [string]$Out = "$env:TEMP\aljibaxc_phone",
    [string]$Adb = "adb",
    [string]$PgoData = ""                              # pgo fetch: where the merged profile goes (default: ..\builds\pgo\aljibaxc.profdata beside the project folder)
)
$ErrorActionPreference = "Stop"
if (-not (Get-Command $Adb -ErrorAction SilentlyContinue)) {   # not on PATH: the Android Studio SDK's copy
    $sdkAdb = Join-Path $env:LOCALAPPDATA "Android\Sdk\platform-tools\adb.exe"
    if (Test-Path $sdkAdb) { $Adb = $sdkAdb } else { throw "adb not found: add the SDK's platform-tools folder to PATH or pass -Adb <path to adb.exe>." }
}
$Root = Split-Path -Parent $PSScriptRoot
$dir = "/sdcard/Android/data/$Package/files"
$utf8 = New-Object System.Text.UTF8Encoding($false)
New-Item -ItemType Directory -Force $Out | Out-Null

if ((& $Adb get-state 2>$null) -ne "device") { throw "No device found: connect it with USB debugging on ('adb devices')." }

function Set-Key([string[]]$lines, [string]$key, $value) {
    $hit = $false
    $result = foreach ($line in $lines) {
        if ($line -match "^$key=") { $hit = $true; "$key=$value" } else { $line }
    }
    if (-not $hit) { throw "settings.ini has no '$key=' line. Start the game once with the 1.02 build, quit it with its own exit, and try again." }
    return ,$result
}

# test -> audio floor, android_audio_frames, low latency, gpu_res, framerate, extra env lines, perf test?
$plans = @{
    "audio-512"        = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @();                                perf = $false }
    "audio-0"          = @{ min = 0;    frames = 0;    low = 1; res = 2; fps = 60; env = @();                                perf = $false }
    "audio-1024"       = @{ min = 1024; frames = 0;    low = 1; res = 2; fps = 60; env = @();                                perf = $false }
    "audio-2048"       = @{ min = 2048; frames = 0;    low = 1; res = 2; fps = 60; env = @();                                perf = $false }
    "audio-frames1024" = @{ min = 512;  frames = 1024; low = 1; res = 2; fps = 60; env = @();                                perf = $false }
    # On the 1.01 release (no android_audio_min_frames yet): the device buffer set directly.
    "audio-frames512"  = @{ min = 512;  frames = 512;  low = 1; res = 2; fps = 60; env = @();                                perf = $false }
    "audio-frames2048" = @{ min = 512;  frames = 2048; low = 1; res = 2; fps = 60; env = @();                                perf = $false }
    "audio-powersave"  = @{ min = 512;  frames = 0;    low = 0; res = 2; fps = 60; env = @();                                perf = $false }
    "perf-base"        = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @();                                perf = $true }
    "perf-res1"        = @{ min = 512;  frames = 0;    low = 1; res = 1; fps = 60; env = @();                                perf = $true }
    "perf-nofb"        = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @("ALJIBAXC_NO_FB_TEXTURES=1");     perf = $true }
    "perf-compat-off"  = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @("ALJIBAXC_GPU_COMPAT=off");       perf = $true }
    "perf-hints"       = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @("ALJIBAXC_PERFORMANCE_HINT=1");   perf = $true }
    "perf-fps30"       = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 30; env = @();                                perf = $true }
    # No timers or traces at all (the default [perf] log lines only): the speed as a player gets it.
    "clean"            = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @();                                perf = $false; show = $true }
    # B1+B2 switched off in the same build (docs/RENDER_PLAN.md): the A/B partner of "clean".
    "lean-off"         = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @("ALJIBAXC_NO_STATE_CACHE=1", "ALJIBAXC_GE_STATE_COPY_ALL=1"); perf = $false; show = $true }
    "nohint"           = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @("ALJIBAXC_NO_PERF_HINT=1");       perf = $false; show = $true }
    "hint-vblank"      = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @("ALJIBAXC_PERF_HINT_PER_VBLANK=1"); perf = $false; show = $true }
    # The render worker (ALJIBAXC_RENDER_THREAD=1, docs/RENDER_WORKER.md): the A/B partner of "clean".
    "worker"           = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @("ALJIBAXC_RENDER_THREAD=1");      perf = $false; show = $true }
    # Same, with the native menu (label replacement, ALJIBAXC_NATIVE_MENU=0) off: what that code costs.
    # Every vblank presents again, as 1.01 did (ALJIBAXC_REPEAT_PRESENT=1): the A/B partner of "clean".
    "repeat-old"       = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @("ALJIBAXC_REPEAT_PRESENT=1");       perf = $false; show = $true }
    # The extra draw's RAM snapshot as before (every written page faults, ALJIBAXC_COW_LEARN=0): the A/B partner of "clean".
    # Native 480x272 render (gpu_res=1), no traces: if new frames/s jump, the GPU is the wall.
    "res1"             = @{ min = 512;  frames = 0;    low = 1; res = 1; fps = 60; env = @();                                perf = $false; show = $true }
    # Test aid only: the auto-30 governor on (ALJIBAXC_FPS60_AUTO=1) logs the work per game frame and what 30 fps would do.
    "auto-on"          = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @("ALJIBAXC_FPS60_AUTO=1");        perf = $false; show = $true }
    # The renderer's GPU vertex decoding (ALJIBAXC_GPU_RAW + ALJIBAXC_GPU_DECODE): skips the CPU decode and culling of 3D draws.
    # Opt-in in the code ("untested for DXC"; it hung a Steam Deck GPU once): compare speed AND look at the picture.
    "gpu-raw"          = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @("ALJIBAXC_GPU_RAW=1", "ALJIBAXC_GPU_DECODE=1"); perf = $false; show = $true }
    "cow-old"          = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @("ALJIBAXC_COW_LEARN=0");          perf = $false; show = $true }
    # The 30 fps mode (no extra game draw per tick): how much of the load is the 60 fps mode.
    "fps30"            = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 30; env = @();                                perf = $false; show = $true }
    "nomenu"           = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @("ALJIBAXC_NATIVE_MENU=0");        perf = $false; show = $true }
    # How much geometry repeats between frames ([reuse] lines, ge_state.cpp): whether a decoded-vertex cache is worth it.
    # The hashing costs time itself: read the [reuse] lines, not the speed.
    "reuse"            = @{ min = 512;  frames = 0;    low = 1; res = 2; fps = 60; env = @("ALJIBAXC_GE_REUSE_STATS=1");     perf = $false; show = $true }
}

$settingsLocal = Join-Path $Out "settings.ini"
$backupLocal = Join-Path $Out "settings.ini.before-capture"
$backupDevice = "$dir/settings.ini.before-capture"

if ($Test -eq "restore") {
    & $Adb shell am force-stop $Package | Out-Null
    & $Adb shell rm -f "$dir/aljibaxc_env.txt" | Out-Null
    if (Test-Path $backupLocal) {
        & $Adb push $backupLocal "$dir/settings.ini" | Out-Null
        Write-Host "restore: your original settings.ini is back; the capture env file is removed."
    } else {
        Write-Host "restore: no backup found in $Out (nothing to put back); the capture env file is removed."
    }
    return
}

# counters: hardware counters of the running game in the slow part (6 s per set; stay in the slow part).
# Instructions per cycle and cache refills say whether the game thread waits for memory or executes instructions
# (docs/RENDER_PLAN.md, "B1+B2 on the slow phone"). A set the phone does not support prints an error: that is a result too.
if ($Test -eq "counters") {
    $running = (& $Adb shell pidof $Package | Out-String).Trim()
    if (-not $running) { throw "The game is not running: start it, reach the slow part, then run this." }
    foreach ($set in @("cpu-cycles,instructions,branch-misses,cache-references,cache-misses",
                       "cpu-cycles,instructions,raw-l2d-cache,raw-l2d-cache-refill,raw-bus-access",
                       "cpu-cycles,instructions,raw-stall-backend,raw-stall-frontend")) {
        Write-Host "`n== simpleperf stat -e $set (6 s, the whole game process) =="
        # The first run printed nothing for supported sets: write the result to a file on the phone and print that.
        $statFile = "/data/local/tmp/aljibaxc_stat.txt"
        & $Adb shell "rm -f $statFile; simpleperf stat --app $Package -e $set --duration 6 -o $statFile 2>&1; echo exit=`$?; cat $statFile 2>&1"
    }
    return
}

# heavy: everything to measure on the running game in one go, in the slow part: the cores and their
# clocks (3 s), then a 15 s profile with call graphs (who calls what). Run it once, while the slow part is on screen.
if ($Test -eq "heavy") {
    & $PSCommandPath -Test cores -Package $Package -Out $Out -Adb $Adb
    & $PSCommandPath -Test profile-cg -Package $Package -Out $Out -Adb $Adb
    return
}

# cores: with the game running in the slow part, which CPU core runs which thread, how busy each
# thread is over 3 s, and every core's clock now and at most (is the game thread on a slow core?).
if ($Test -eq "cores") {
    $sh = @'
p=$(pidof "$1")
[ -z "$p" ] && { echo "the game is not running"; exit 1; }
tk() { set -- $(sed 's/.*) //' "$1/stat"); echo $(( ${12} + ${13} )); }
core() { set -- $(sed 's/.*) //' "$1/stat"); echo ${37}; }
for t in /proc/$p/task/*; do echo "$(basename $t) $(tk $t)"; done > /data/local/tmp/ac_t1
sleep 3
echo "threads using at least 3% of a core over 3 s:"
for t in /proc/$p/task/*; do
  id=$(basename $t); a=$(grep "^$id " /data/local/tmp/ac_t1 | cut -d' ' -f2); b=$(tk $t)
  d=$(( b - ${a:-0} ))
  [ $d -ge 9 ] && echo "  $((d / 3))% of a core, now on core $(core $t): $(cat $t/comm)"
done
echo "cores (clock now / at most, kHz):"
for c in /sys/devices/system/cpu/cpu[0-9]*; do echo "  $(basename $c) $(cat $c/cpufreq/scaling_cur_freq 2>/dev/null) / $(cat $c/cpufreq/cpuinfo_max_freq 2>/dev/null)"; done
'@
    $shLocal = Join-Path $Out "aljibaxc_cores.sh"
    [System.IO.File]::WriteAllText($shLocal, ($sh -replace "`r`n", "`n"), $utf8)
    & $Adb push $shLocal /data/local/tmp/aljibaxc_cores.sh | Out-Null
    & $Adb shell sh /data/local/tmp/aljibaxc_cores.sh $Package
    return
}

# profile: 20 s of simpleperf on the running game (needs a build whose manifest has
# <profileable android:shell="true"/>), symbolised with the build's unstripped libmain.so.
if ($Test -eq "profile-cg") {
    # With call graphs (12 s): who calls the kernel and the expensive functions (inclusive cost).
    $running = (& $Adb shell pidof $Package | Out-String).Trim()
    if (-not $running) { throw "The game is not running: start it, reach the slow part, then run this." }
    $devData = "/data/local/tmp/aljibaxc.cg.perf.data"
    Write-Host "recording 15 s with call graphs (frame pointers; stay in the slow part) ..."
    & $Adb shell "simpleperf record --app $Package --call-graph fp -f 2000 --duration 15 -o $devData"
    $dataLocal = Join-Path $Out "phone-profile-cg.data"
    & $Adb pull $devData $dataLocal | Out-Null
    $simpleperf = Get-ChildItem "$env:LOCALAPPDATA\Android\Sdk\ndk\*\simpleperf\bin\windows\x86_64\simpleperf.exe" | Select-Object -Last 1
    if (-not $simpleperf) { throw "simpleperf.exe not found under the Android SDK's ndk folder." }
    $symDir = Join-Path $Out "sym"
    New-Item -ItemType Directory -Force $symDir | Out-Null
    Copy-Item (Join-Path $Root "build-android\libmain.so") $symDir -Force
    $incl = Join-Path $Out "phone-profile-cg-inclusive.txt"
    $kern = Join-Path $Out "phone-profile-cg-kernel-callers.txt"
    & $simpleperf.FullName report -i $dataLocal --symdir $symDir --children --sort symbol --percent-limit 1.5 | Out-File $incl -Encoding utf8
    # who calls the libc and allocator functions (the 10% of the flat profile) and what is behind the kernel time
    & $simpleperf.FullName report -i $dataLocal --symdir $symDir --symbols "__memcpy;memcpy;memset;memcmp;je_free;je_malloc;je_sdallocx;je_rallocx;operator new;operator delete" -g caller --sort symbol --percent-limit 0.3 | Out-File $kern -Encoding utf8
    $n = ((Select-String -Path $incl -Pattern "^Samples: (\d+)").Matches | Select-Object -First 1).Groups[1].Value
    Write-Host "samples recorded: $n"
    if ([int]$n -lt 3000) { Write-Host "WARNING: few samples; the game was probably not running in the slow part during the recording." }
    Write-Host "`n== inclusive cost (functions and everything they call) =="; Get-Content $incl | Select-Object -First 90
    Write-Host "`n== who calls memcpy / memset / free / malloc =="; Get-Content $kern | Select-Object -First 110
    Write-Host "`nfiles: $incl , $kern"
    return
}
if ($Test -eq "profile") {
    $running = (& $Adb shell pidof $Package | Out-String).Trim()
    if (-not $running) { throw "The game is not running: start it, reach the slow part, then run this." }
    $devData = "/data/local/tmp/aljibaxc.perf.data"
    Write-Host "recording 20 s of the game (stay in the slow part) ..."
    & $Adb shell "simpleperf record --app $Package -f 1500 --duration 20 -o $devData"
    $dataLocal = Join-Path $Out "phone-profile.data"
    & $Adb pull $devData $dataLocal | Out-Null
    $simpleperf = Get-ChildItem "$env:LOCALAPPDATA\Android\Sdk\ndk\*\simpleperf\bin\windows\x86_64\simpleperf.exe" | Select-Object -Last 1
    if (-not $simpleperf) { throw "simpleperf.exe not found under the Android SDK's ndk folder." }
    $symDir = Join-Path $Out "sym"
    New-Item -ItemType Directory -Force $symDir | Out-Null
    Copy-Item (Join-Path $Root "build-android\libmain.so") $symDir -Force
    $threads = Join-Path $Out "phone-profile-threads.txt"
    $funcs = Join-Path $Out "phone-profile-functions.txt"
    & $simpleperf.FullName report -i $dataLocal --symdir $symDir --sort comm --percent-limit 1 | Out-File $threads -Encoding utf8
    & $simpleperf.FullName report -i $dataLocal --symdir $symDir --sort comm,dso,symbol --percent-limit 0.5 | Out-File $funcs -Encoding utf8
    Write-Host "`n== by thread =="; Get-Content $threads | Select-Object -First 25
    Write-Host "`n== by function (top) =="; Get-Content $funcs | Select-Object -First 70
    Write-Host "`nfiles: $threads , $funcs"
    return
}

# pgo: recording the profile for profile-guided optimisation (docs/OPTIMIZATION_PLAN.md, L2.3), with the
# instrumented build (recomp\android\build_android.ps1 -Pgo Generate) installed. prepare: the "clean" settings
# and no old counts on the phone. Then play the slow parts (it runs slower than usual: that is expected), quit
# with the game's own exit (or wait 20 s before closing it). fetch: pulls aljibaxc-pgo-*.profraw and merges them
# with the NDK's llvm-profdata into $PgoData, which build_android.ps1 -Pgo Use reads.
if ($Test -eq "pgo") {
    if (-not $PgoData) { $PgoData = Join-Path (Split-Path -Parent $Root) "builds\pgo\aljibaxc.profdata" }
    if ($Phase -eq "prepare") {
        & $Adb shell am force-stop $Package | Out-Null
        & $Adb shell "rm -f $dir/aljibaxc-pgo-*.profraw" | Out-Null
        & $PSCommandPath -Test clean -Phase prepare -Package $Package -Out $Out -Adb $Adb
        Write-Host "pgo: old counts removed. Play the slow parts (the instrumented build is slower), quit with the game's own exit, then run -Test pgo -Phase fetch."
        return
    }
    $files = @(& $Adb shell "ls $dir/aljibaxc-pgo-*.profraw 2>/dev/null" | ForEach-Object { $_.Trim() } | Where-Object { $_ -like "*.profraw" })
    if ($files.Count -eq 0) { throw "no aljibaxc-pgo-*.profraw on the phone: was the instrumented build (-Pgo Generate) installed and played for over 20 s?" }
    $rawDir = Join-Path $Out ("pgo_" + (Get-Date -Format "yyyyMMdd_HHmmss"))
    New-Item -ItemType Directory -Force $rawDir | Out-Null
    foreach ($f in $files) { & $Adb pull $f $rawDir | Out-Null }
    $profdata = Get-ChildItem "$env:LOCALAPPDATA\Android\Sdk\ndk\*\toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-profdata.exe" | Select-Object -Last 1
    if (-not $profdata) { throw "llvm-profdata.exe not found under the Android SDK's ndk folder." }
    New-Item -ItemType Directory -Force (Split-Path -Parent $PgoData) | Out-Null
    $raws = @(Get-ChildItem $rawDir -Filter *.profraw | ForEach-Object { $_.FullName })
    & $profdata.FullName merge -o $PgoData @raws
    if ($LASTEXITCODE -ne 0) { throw "llvm-profdata merge failed" }
    Write-Host "pgo: merged $($raws.Count) file(s) from $rawDir into $PgoData ($([math]::Round((Get-Item $PgoData).Length / 1KB)) KB)"
    & $profdata.FullName show $PgoData | Select-Object -Last 6
    $logLocal = Join-Path $Out "phone-pgo.log"
    & $Adb pull "$dir/aljibaxc.log" $logLocal | Out-Null
    Write-Host "log: $logLocal  ([pgo] lines: $(@(Select-String -Path $logLocal -Pattern '^\[pgo\]').Count))"
    return
}

$plan = $plans[$Test]

if ($Phase -eq "prepare") {
    & $Adb shell am force-stop $Package | Out-Null
    & $Adb pull "$dir/settings.ini" $settingsLocal | Out-Null
    if (-not (Test-Path $backupLocal)) { Copy-Item $settingsLocal $backupLocal }   # the first one pulled = the user's own
    $lines = [System.IO.File]::ReadAllLines($settingsLocal, $utf8)
    # android_audio_min_frames exists from 1.02 on; the 1.01 release has only android_audio_frames.
    if (@($lines | Where-Object { $_ -match "^android_audio_min_frames=" }).Count -gt 0) {
        $lines = Set-Key $lines "android_audio_min_frames" $plan.min
    } elseif ($plan.frames -eq 0 -and $plan.min -ne 0) {
        throw "This test needs the 1.02 build (android_audio_min_frames). On the 1.01 release use audio-0, audio-frames512, audio-frames1024 or audio-frames2048."
    }
    $lines = Set-Key $lines "android_audio_frames" $plan.frames
    $lines = Set-Key $lines "android_low_latency" $plan.low
    $lines = Set-Key $lines "gpu_res" $plan.res
    $lines = Set-Key $lines "framerate" $plan.fps
    $lines = Set-Key $lines "perf_csv" $(if ($plan.perf) { 1 } else { 0 })
    [System.IO.File]::WriteAllLines($settingsLocal, $lines, $utf8)
    & $Adb push $settingsLocal "$dir/settings.ini" | Out-Null
    $envFile = Join-Path $Out "aljibaxc_env.txt"
    $envLines = @()
    if ($plan.perf) { $envLines += @("ALJIBAXC_PERF=log", "ALJIBAXC_TRACE_STALLS=1", "ALJIBAXC_TRACE_RENDER=1") }
    $envLines += $plan.env
    if ($envLines.Count -gt 0) {
        [System.IO.File]::WriteAllLines($envFile, $envLines, $utf8)
        & $Adb push $envFile "$dir/aljibaxc_env.txt" | Out-Null
    } else {
        & $Adb shell rm -f "$dir/aljibaxc_env.txt" | Out-Null
    }
    Write-Host "prepared '$Test' (audio floor $($plan.min), device buffer $($plan.frames), low latency $($plan.low), gpu_res $($plan.res), fps $($plan.fps), env: $($plan.env -join ' '))."
    Write-Host "Now start the game on the phone, play the same stretch as in the other tests, quit with the game's own exit, then run -Phase fetch."
    return
}

# fetch
$logLocal = Join-Path $Out "phone-$Test.log"
& $Adb pull "$dir/aljibaxc.log" $logLocal | Out-Null
Write-Host "log: $logLocal"
$text = [System.IO.File]::ReadAllLines($logLocal, $utf8)
if ($plan.show) {
    $envSeen = @($text | Where-Object { $_ -match "aljibaxc_env\.txt:" })
    Write-Host "`nswitch file read by the game: $(if ($envSeen.Count) { $envSeen[0] } else { 'no (none, or a build older than this line)' })"
    $perfLines = @($text | Where-Object { $_ -match "^\[perf\] frame" })
    Write-Host "`n== [perf] lines (every ~120 frames; the whole run) =="
    $perfLines | Select-Object -Last 40
    $reuseLines = @($text | Where-Object { $_ -match "^\[reuse\]" })
    if ($reuseLines.Count -gt 0) {
        Write-Host "`n== [reuse] lines (every 120 presented frames) =="
        $reuseLines | Select-Object -Last 40
    }
    Write-Host "`n[slow-frame] lines: $(@($text | Where-Object { $_ -match '^\[slow-frame\]' }).Count)   'labels in save00' lines: $(@($text | Where-Object { $_ -match 'labels in save00' }).Count)"
    return
}
if (-not $plan.perf) {
    $dry = @($text | Where-Object { $_ -match "ran dry" }).Count
    Write-Host "`n== audio lines =="
    $text | Where-Object { $_ -match "\[sdl\] audio" -and $_ -notmatch "ran dry" } | Select-Object -First 12
    Write-Host "`n'ran dry' events in this run: $dry   (the game fed a channel late; 0 with crackle = the device side)"
    $text | Where-Object { $_ -match "ran dry" } | Select-Object -First 10
    Write-Host "`nNow write down by ear: no crackle / a little / a lot."
    return
}
$newest = (& $Adb shell "ls -t $dir/captures/perf_*.csv" 2>$null | Select-Object -First 1)
if ($newest) {
    $newest = $newest.Trim()
    $csvLocal = Join-Path $Out "phone-$Test.csv"
    & $Adb pull $newest $csvLocal | Out-Null
    Write-Host "csv: $csvLocal"
    Write-Host "`n== per-frame summary =="
    python (Join-Path $PSScriptRoot "perf_summary.py") $csvLocal
} else {
    Write-Host "no perf_*.csv in $dir/captures (was the game quit with its own exit?)"
}
Write-Host "`n== log: GPU, compat mode, swapchain =="
$text | Where-Object { $_ -match "gpu-compat|\[render\] (device|swapchain)" } | Select-Object -First 12
Write-Host "`n== log: [perf] and [stalls] (last 12 lines each) =="
$text | Where-Object { $_ -match "^\[perf\]" } | Select-Object -Last 12
$text | Where-Object { $_ -match "^\[stalls\]" } | Select-Object -Last 12
Write-Host "`n== log: [render-split] (ms per game frame: parse/decode/draw, texture, record, writeback; last 40) =="
$text | Where-Object { $_ -match "^\[render-split\]" } | Select-Object -Last 40
