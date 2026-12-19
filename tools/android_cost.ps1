# SPDX-License-Identifier: GPL-2.0-or-later
<#
.SYNOPSIS
  Measures what an Android app costs while it runs: CPU time of its process
  (all threads) and the battery's power draw, sampled over a stretch of
  seconds through adb. The same measurement for any app, so this project and
  PPSSPP can be compared in the same scene.

.EXAMPLE
  # The game running in the scene to measure, the phone unplugged (power is
  # read from the battery; charging hides it), adb connected (USB debugging or
  # wireless debugging):
  powershell -ExecutionPolicy Bypass -File tools\android_cost.ps1 -App aljibaxc -Seconds 60
  powershell -ExecutionPolicy Bypass -File tools\android_cost.ps1 -App ppsspp -Seconds 60

.NOTES
  cores busy: CPU time / wall time (1.00 = one core all the time). Power:
  current_now x voltage_now of the battery, averaged; most phones report
  microamperes, some (older Samsung kernels) milliamperes - the script says
  which it assumed. GPU load is read where the system allows it (Adreno:
  kgsl gpu_busy_percentage); otherwise it says n/a.
#>
param(
    [string]$App = "aljibaxc",            # aljibaxc, ppsspp, ppssppgold, or a package name
    [int]$Seconds = 60,
    [string]$Adb = "adb"
)
$ErrorActionPreference = "Stop"
$packages = @{ aljibaxc = "io.github.greenstrangerjr.aljibaxc"; ppsspp = "org.ppsspp.ppsspp"; ppssppgold = "org.ppsspp.ppssppgold" }
$package = if ($packages.ContainsKey($App)) { $packages[$App] } else { $App }

function Shell([string]$cmd) { (& $Adb shell $cmd 2>$null | Out-String).Trim() }

$appPid = Shell "pidof $package"
if (-not $appPid) { throw "$package is not running: start it and go to the scene first" }
$appPid = ($appPid -split '\s+')[0]
$tick = [int](Shell "getconf CLK_TCK"); if ($tick -le 0) { $tick = 100 }
function CpuTicks {
    $stat = Shell "cat /proc/$appPid/stat"
    $rest = $stat.Substring($stat.LastIndexOf(')') + 2) -split ' '
    return [long]$rest[11] + [long]$rest[12]     # utime + stime
}
$model = Shell "getprop ro.product.model"
$plugged = Shell "dumpsys battery | grep -E 'AC powered|USB powered|Wireless powered'"
if ($plugged -match 'true') { Write-Host "warning: the phone is charging - the power figure will be wrong (unplug it, use wireless debugging)" -ForegroundColor Yellow }

Write-Host "$model, $package (pid $appPid): measuring $Seconds s..."
$c0 = CpuTicks
$t0 = Get-Date
$currents = @(); $volts = @(); $gpu = @()
for ($i = 0; $i -lt $Seconds; $i++) {
    Start-Sleep -Milliseconds 1000
    $line = Shell "cat /sys/class/power_supply/battery/current_now /sys/class/power_supply/battery/voltage_now /sys/class/kgsl/kgsl-3d0/gpu_busy_percentage 2>/dev/null"
    $v = @($line -split '\s+' | Where-Object { $_ -match '^-?\d+$' })
    if ($v.Count -ge 2) { $currents += [math]::Abs([double]$v[0]); $volts += [double]$v[1] }
    if ($v.Count -ge 3) { $gpu += [double]$v[2] }
}
$c1 = CpuTicks
$wall = ((Get-Date) - $t0).TotalSeconds
$cpu = ($c1 - $c0) / $tick
Write-Host ("cores busy {0:N2} ({1:N1} s of CPU in {2:N1} s)" -f ($cpu / $wall), $cpu, $wall)
if ($currents.Count) {
    $avg = ($currents | Measure-Object -Average).Average
    $u = ($volts | Measure-Object -Average).Average
    $unit = "uA"; $amps = $avg / 1e6
    if ($avg -lt 20000) { $unit = "mA"; $amps = $avg / 1e3 }  # under 20 mA as microamperes is implausible while a game runs: the kernel reports mA
    $voltsV = if ($u -gt 100000) { $u / 1e6 } else { $u / 1e3 }
    Write-Host ("battery {0:N2} W ({1:N0} {2} x {3:N2} V, {4} samples)" -f ($amps * $voltsV), $avg, $unit, $voltsV, $currents.Count)
} else { Write-Host "battery n/a (this phone does not report current_now)" }
if ($gpu.Count) { Write-Host ("GPU busy {0:N0}%" -f ($gpu | Measure-Object -Average).Average) } else { Write-Host "GPU busy n/a" }
