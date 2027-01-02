# SPDX-License-Identifier: GPL-2.0-or-later
<#
.SYNOPSIS
  Builds AljibaXC (the Castlevania: The Dracula X Chronicles recompilation host) on Windows.

.EXAMPLE
  # Interpreter build (quick to compile, slow to run - good for testing):
  .\build_windows.ps1

  # Fast build with the generated AOT code (needs BOOT.BIN, lots of RAM and time):
  .\build_windows.ps1 -Aot -Iso C:\games\game.iso          # BOOT.BIN copied out of the ISO

  # After an AOT build, plain reruns keep using the AOT code (only changed host files recompile):
  .\build_windows.ps1

  # Every release in one program (the default, -Region All): the US release's code too,
  # and the Korean disc's own SotN overlays (Korea runs the US code). The US and Korean
  # disc images are needed the first time only.
  .\build_windows.ps1 -Aot -Iso C:\games\game.iso -IsoUs C:\games\us.iso -IsoKr C:\games\korea.iso

  # One region only, for quicker test builds: -Region EU, or -Region US (its own build
  # folder build-us and portable folder dist\AljibaXC-US).

.NOTES
  Requires: Visual Studio 2022 or 2026 (Desktop development with C++), Git.
  CMake and Ninja ship with Visual Studio. PSPRecomp and vcpkg are cloned if
  not given. With several Visual Studio versions installed, the newest is used
  unless -VsPath selects one.
#>
param(
    [string]$PspRecomp = "",                         # existing PSPRecomp checkout (framework at repo root)
    [string]$PspRecompRepo = "https://github.com/TeamGDB/Yakumo.git",
    [string]$Vcpkg = $env:VCPKG_ROOT,                # existing vcpkg checkout
    [string]$WorkDir = "",                           # where deps\ and build\ go (default: the project, or <drive>:\aljibaxc-work if its path has spaces)
    [switch]$Aot,                                    # generate and link AOT code (fast, heavy to compile)
    [string]$Boot = "",                              # BOOT.BIN for -Aot (or use -Iso)
    [string]$Iso = "",                               # disc image; BOOT.BIN is copied out of it (mounted temporarily)
    [ValidateSet("All", "EU", "US")]
    [string]$Region = "All",                         # the releases compiled in: All, or only EU (Europe) or US (USA and Korea)
    [string]$IsoUs = "",                             # the US disc image (first time): its code goes into deps\us
    [string]$IsoKr = "",                             # the Korean disc image (first time): Korea runs the US code; its own SotN overlays
    [int]$Jobs = 0,                                  # concurrent AOT unit compiles (0 = from RAM)
    [string]$Config = "Release",
    [string]$VsPath = ""                             # a specific Visual Studio install (default: newest with C++)
)
$ErrorActionPreference = "Stop"
$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Root = Resolve-Path (Join-Path $Here "..\..")       # project root (aljibaxc/)
$Host_ = Join-Path $Root "recomp\host"
# FFmpeg's build (inside vcpkg) fails in paths with spaces, so a project path with
# spaces builds in a space-free work folder on the same drive; the portable result
# is copied back into the project (dist\AljibaXC).
if (-not $WorkDir) {
    if ("$Root" -match ' ') { $WorkDir = Join-Path (Split-Path -Qualifier "$Root") "aljibaxc-work" }
    else { $WorkDir = "$Root" }
}
if ("$WorkDir" -match ' ') { throw "The work folder '$WorkDir' contains a space (FFmpeg cannot build there); pass -WorkDir <path without spaces>" }
New-Item -ItemType Directory -Force $WorkDir | Out-Null
if ("$WorkDir" -ne "$Root") { Write-Host "Project path has spaces: building in $WorkDir (deps, build); the portable folder is copied to $(Join-Path $Root 'dist\AljibaXC')" }
$Deps = Join-Path $WorkDir "deps"
# The releases compiled in: All (the default) or one region.
# Europe's code is in deps\aot*, the USA's (Korea runs it) in deps\us. All and EU build
# in build (dist\AljibaXC), US alone in build-us (dist\AljibaXC-US).
$Us = $Region -eq "US"                               # the US code only
$WithUs = $Region -ne "EU"                           # the US code too, when generated
if (($IsoUs -or $IsoKr) -and -not $WithUs) { throw "-IsoUs and -IsoKr go with -Region All or US" }
if ($Us) {
    $Aot = $true
    if ($Iso -or $Boot) { throw "-Region US takes the US disc image as -IsoUs (and the Korean as -IsoKr)" }
}
# AOT code generated before (deps\aot\gen) is kept up to date without -Aot: the
# host hook list or the generator may change with the sources, and the stamp
# check below then regenerates only what changed.
if (-not $Us -and -not $Aot -and -not $Iso -and -not $Boot -and (Test-Path (Join-Path $Deps "aot\gen\boot.sha256")) -and (Test-Path (Join-Path $Deps "BOOT.BIN"))) {
    $Aot = $true
    $Boot = Join-Path $Deps "BOOT.BIN"
}

# A build folder copied from another location keeps a CMake cache that names the
# old path, which CMake refuses ("CMakeCache.txt directory ... is different").
# Such a stale cache is discarded (the compiled objects stay and are reused where valid).
function Reset-StaleCMakeCache([string]$dir) {
    $cache = Join-Path $dir "CMakeCache.txt"
    if (-not (Test-Path $cache)) { return }
    $m = Select-String -Path $cache -Pattern '^CMAKE_CACHEFILE_DIR:INTERNAL=(.*)$' | Select-Object -First 1
    if (-not $m) { return }
    $old = $m.Matches[0].Groups[1].Value.Replace('\', '/').TrimEnd('/')
    $now = (Resolve-Path $dir).Path.Replace('\', '/').TrimEnd('/')
    if ($old -ine $now) {
        Write-Host "$dir was moved from $old`: discarding its CMake cache"
        Remove-Item $cache -Force
        Remove-Item -Recurse -Force (Join-Path $dir "CMakeFiles") -ErrorAction SilentlyContinue
    }
}

New-Item -ItemType Directory -Force $Deps | Out-Null

function Step($m) { Write-Host "`n== $m" -ForegroundColor Cyan }
# Run a native command whose failure is an expected answer (stderr must not stop the script).
function Try-Native([scriptblock]$cmd) {
    $old = $ErrorActionPreference; $ErrorActionPreference = "Continue"
    & $cmd 2>&1 | Out-Null
    $code = $LASTEXITCODE
    $ErrorActionPreference = $old
    return $code
}
function Need($cmd) { if (-not (Get-Command $cmd -ErrorAction SilentlyContinue)) { throw "$cmd not found in PATH" } }

# ---- 1. Visual Studio x64 environment (cl, link, cmake, ninja)
Step "Visual Studio environment"
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if ($VsPath) { $vs = $VsPath }
else {
    if (-not (Test-Path $vswhere)) { throw "Visual Studio 2022/2026 not found (vswhere.exe missing)" }
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
}
if (-not $vs -or -not (Test-Path (Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"))) { throw "Visual Studio with the C++ workload not found" }
$env:VCPKG_VISUAL_STUDIO_PATH = $vs                   # let vcpkg build its packages with the same Visual Studio
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
cmd /c "`"$vcvars`" >nul && set" | ForEach-Object {
    if ($_ -match "^([^=]+)=(.*)$") { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
}
# Git: use Visual Studio's bundled copy if Git for Windows is not on PATH
if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
    $vsgit = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\TeamFoundation\Team Explorer\Git\cmd"
    if (Test-Path (Join-Path $vsgit "git.exe")) { $env:PATH = "$vsgit;$env:PATH"; Write-Host "using Visual Studio's Git" }
    else { throw "Git not found. Install it with:  winget install --id Git.Git -e   then open a new PowerShell window." }
}
Need cl; Need cmake; Need ninja; Need git
Write-Host "using $vs"

# ---- 2. PSPRecomp (+ scratchpad patch)
Step "PSPRecomp"
if (-not $PspRecomp) {
    $PspRecomp = Join-Path $Deps "PSPRecomp"
    # LF line endings so the patch applies as-is
    # Only the version the patches are made for (recomp\patches\PSPRECOMP_COMMIT), not the newest.
    $pin = (Get-Content (Join-Path $Root "recomp\patches\PSPRECOMP_COMMIT") -Raw).Trim()
    if (-not (Test-Path (Join-Path $PspRecomp "CMakeLists.txt"))) {
        git init -q $PspRecomp
        git -C $PspRecomp config core.autocrlf false
        git -C $PspRecomp fetch --depth 1 $PspRecompRepo $pin
        if ($LASTEXITCODE) { throw "could not download PSPRecomp $pin from $PspRecompRepo" }
        git -C $PspRecomp -c advice.detachedHead=false checkout -q --detach FETCH_HEAD
        if ($LASTEXITCODE) { throw "could not check out PSPRecomp $pin" }
    }
    elseif (Test-Path (Join-Path $PspRecomp ".git")) {
        $head = (git -C $PspRecomp rev-parse HEAD)
        if ($head -ne $pin) { Write-Host "WARNING: $PspRecomp is at $head, the patches are made for $pin. If one fails, rename that folder and build again." -ForegroundColor Yellow }
    }
}
if (-not (Test-Path (Join-Path $PspRecomp "include\psprecomp\runtime.hpp"))) { throw "$PspRecomp is not a PSPRecomp checkout" }
# Apply every patch in recomp\patches (skipping ones already applied). A checkout
# with Windows (CRLF) line endings gets its patched files converted to LF first.
function To-LF($src, $dst) { [IO.File]::WriteAllText($dst, ([IO.File]::ReadAllText($src) -replace "`r`n", "`n")) }
foreach ($pf in (Get-ChildItem (Join-Path $Root "recomp\patches\*.patch") | Sort-Object Name)) {
    $name = $pf.Name
    if ((Try-Native { git -C $PspRecomp apply --reverse --check --ignore-whitespace $pf.FullName }) -eq 0) {
        Write-Host "$name already applied"; continue
    }
    if ((Try-Native { git -C $PspRecomp apply --check --ignore-whitespace $pf.FullName }) -eq 0) {
        git -C $PspRecomp apply --ignore-whitespace $pf.FullName
        if ($LASTEXITCODE) { throw "$name failed" }
        Write-Host "$name applied"; continue
    }
    $targets = Select-String -Path $pf.FullName -Pattern '^\+\+\+ b/(\S+)' | ForEach-Object { $_.Matches[0].Groups[1].Value }
    foreach ($t in $targets) { $f = Join-Path $PspRecomp $t; if (Test-Path $f) { To-LF $f $f } }
    $lf = Join-Path $Deps ($name + ".lf"); To-LF $pf.FullName $lf
    if ((Try-Native { git -C $PspRecomp apply --reverse --check $lf }) -eq 0) { Write-Host "$name already applied"; continue }
    if ((Try-Native { git -C $PspRecomp apply --check $lf }) -eq 0) {
        git -C $PspRecomp apply $lf
        if ($LASTEXITCODE) { throw "$name failed" }
        Write-Host "$name applied (after converting line endings)"; continue
    }
    throw "$name does not apply to $PspRecomp (different PSPRecomp version?) - delete deps\PSPRecomp and rerun"
}

# ---- 3. vcpkg (SDL3 + FFmpeg are installed from recomp/host/vcpkg.json on configure)
Step "vcpkg"
# Visual Studio's developer shells set VCPKG_ROOT to its own copy of vcpkg, which
# refuses a manifest without a baseline: the project's (deps\vcpkg) is used instead.
if ($Vcpkg -and ((Test-Path (Join-Path $Vcpkg "..\Auxiliary\Build\vcvars64.bat")) -or "$Vcpkg".StartsWith("$vs", [StringComparison]::OrdinalIgnoreCase))) {
    Write-Host "not using Visual Studio's own vcpkg ($Vcpkg)"
    $Vcpkg = ""
}
if (-not $Vcpkg) {
    $Vcpkg = Join-Path $Deps "vcpkg"
    # A folder left over from a move or an interrupted download may be incomplete:
    # an empty one is filled, anything else without vcpkg's bootstrap script stops here.
    if ((Test-Path $Vcpkg) -and -not (Test-Path (Join-Path $Vcpkg "bootstrap-vcpkg.bat"))) {
        if (Get-ChildItem $Vcpkg -Force | Select-Object -First 1) {
            throw "$Vcpkg is incomplete (no bootstrap-vcpkg.bat). Delete that folder and run the script again; it will download vcpkg."
        }
        Remove-Item $Vcpkg
    }
    if (-not (Test-Path $Vcpkg)) { git -c core.autocrlf=false clone --depth 1 https://github.com/microsoft/vcpkg.git $Vcpkg }
}
if (-not (Test-Path (Join-Path $Vcpkg "vcpkg.exe"))) { & (Join-Path $Vcpkg "bootstrap-vcpkg.bat") -disableMetrics }
$Toolchain = Join-Path $Vcpkg "scripts\buildsystems\vcpkg.cmake"

# ---- 4. optional AOT code generation
$AotArgs = @()
$ExtraAot = @()
if ($Aot) {
    if (-not $Us -and -not $Boot -and $Iso) {
        # Copy BOOT.BIN out of the ISO: mount it (unless it already is), copy, unmount.
        $isoPath = (Resolve-Path $Iso).Path
        $img = Get-DiskImage -ImagePath $isoPath
        $wasMounted = $img.Attached
        if (-not $wasMounted) { $img = Mount-DiskImage -ImagePath $isoPath -PassThru }
        try {
            $letter = ($img | Get-Volume).DriveLetter
            $src = "${letter}:\PSP_GAME\SYSDIR\BOOT.BIN"
            if (-not (Test-Path $src)) { throw "$Iso has no PSP_GAME\SYSDIR\BOOT.BIN" }
            $Boot = Join-Path $Deps "BOOT.BIN"
            Copy-Item $src $Boot -Force
            Write-Host "BOOT.BIN copied from $Iso"
            # Extra programs started from the game menu (sceKernelLoadExec): Rondo of Blood, Peke.
            foreach ($x in @(@("pce", "PCE.ELF"), @("peke", "PEKE.ELF"))) {
                $xs = "${letter}:\PSP_GAME\USRDIR\res\$($x[0])\$($x[1])"
                if (Test-Path $xs) { Copy-Item $xs (Join-Path $Deps $x[1]) -Force; Write-Host "$($x[1]) copied from $Iso" }
            }
            # Symphony of the Night: PS.ELF and its overlays (PSPBIN\*.bin).
            $ps = "${letter}:\PSP_GAME\USRDIR\res\ps"
            if (Test-Path "$ps\PS.ELF") {
                $psDeps = Join-Path $Deps "ps"
                New-Item -ItemType Directory -Force (Join-Path $psDeps "PSPBIN") | Out-Null
                Copy-Item "$ps\PS.ELF" $psDeps -Force
                Copy-Item "$ps\PSPBIN\*.bin" (Join-Path $psDeps "PSPBIN") -Force
                Write-Host "PS.ELF and PSPBIN copied from $Iso"
            }
        } finally {
            if (-not $wasMounted) { Dismount-DiskImage -ImagePath $isoPath | Out-Null }
        }
    }
    if (-not $Us -and (-not $Boot -or -not (Test-Path $Boot))) {
        throw "-Aot needs the game's BOOT.BIN: use -Iso <disc.iso> or -Boot <path\to\BOOT.BIN>"
    }
    Step "psp_recomp (framework tools)"
    $fw = Join-Path $Deps "psprecomp-build"
    if (Test-Path $fw) { Reset-StaleCMakeCache $fw }
    cmake -S $PspRecomp -B $fw -G Ninja "-DCMAKE_BUILD_TYPE=$Config" "-DPSPRECOMP_PROFILE=" "-DPSPRECOMP_BUILD_TESTS=OFF"
    cmake --build $fw --target psp_recomp
    $gen = Join-Path $Deps "aot"
    if (-not $Us) {
        # Only the supported release can be recompiled: EU ULES00841 v1.03 (config\boot.sha1).
        $want = ((Get-Content (Join-Path $Root "config\boot.sha1")) -split '\s+')[0].ToLower()
        $have = (Get-FileHash $Boot -Algorithm SHA1).Hash.ToLower()
        if ($have -ne $want) {
            throw "This BOOT.BIN (SHA-1 $have) is not the supported release. Supported: Castlevania: The Dracula X Chronicles, EU ULES00841 v1.03 (BOOT.BIN SHA-1 $want)."
        }
        Write-Host "BOOT.BIN verified: EU ULES00841 v1.03"
        $stamp = Join-Path $gen "gen\boot.sha256"
        # Regenerate when BOOT.BIN or the generator (e.g. a new framework patch) changes.
        # Host hooks in BOOT.BIN's code (generator patch 04): game_frame's two 60 fps points and
        # func_00039360's tick-2 animation skip (actors' in-between poses), and the title OPTIONS
        # screen's and the title menu's logic and drawing (RECOMP SETTINGS, END GAME: native_menu.cpp),
        # WALLPAPER's (TYPE 7; the type's get/set: settings.ini) and DISPLAY SIZE's (SOTN SIZE; native_menu.cpp).
        $BootHooks = ((Get-Content (Join-Path $Root "config\boot_hooks_eu.txt")) | Where-Object { $_ -and $_ -notmatch '^#' } | ForEach-Object { $_.Trim() }) -join ","
        # Sparse entries (generator patch 07): only function starts, call continuations and the
        # hooks above are entry points into the generated code; anything else is interpreted.
        # The code addresses the host enters besides the hooks (where hooks continue, what
        # it calls): entries of the sparse code too (tools\host_entries.py).
        $BootEntries = (python (Join-Path $Root "tools\host_entries.py") --release eu)
        if ($LASTEXITCODE) { throw "host_entries.py failed" }
        $hash = (Get-FileHash $Boot -Algorithm SHA256).Hash + (Get-FileHash (Join-Path $fw "psp_recomp.exe") -Algorithm SHA256).Hash + $BootHooks + "|sparse-entries|" + $BootEntries
        if ((Test-Path $stamp) -and ((Get-Content $stamp) -eq $hash)) {
            Write-Host "AOT code already generated from this BOOT.BIN and generator; reusing it (no full recompile)"
        } else {
            Step "generating AOT C++ from $Boot"
            New-Item -ItemType Directory -Force $gen | Out-Null
            Push-Location $gen
            $env:PSPRECOMP_HOOKS = $BootHooks
            $env:PSPRECOMP_SPARSE_ENTRIES = "1"
            $env:PSPRECOMP_ENTRIES = $BootEntries
            & (Join-Path $fw "psp_recomp.exe") (Resolve-Path $Boot) --auto gen
            Remove-Item Env:PSPRECOMP_HOOKS
            Remove-Item Env:PSPRECOMP_SPARSE_ENTRIES
            Remove-Item Env:PSPRECOMP_ENTRIES
            Pop-Location
            if ($LASTEXITCODE) { throw "psp_recomp failed" }
            Set-Content -Path $stamp -Value $hash
        }
        # The extra programs' AOT sets (psp_recomp --prefix <name>), when their ELF is in deps.
        foreach ($x in @(@("pce", "PCE.ELF"), @("peke", "PEKE.ELF"))) {
            $elf = Join-Path $Deps $x[1]
            if (-not (Test-Path $elf)) { continue }
            $xgen = Join-Path $Deps "aot_$($x[0])"
            $xstamp = Join-Path $xgen "gen\program.sha256"
            $xhash = (Get-FileHash $elf -Algorithm SHA256).Hash + (Get-FileHash (Join-Path $fw "psp_recomp.exe") -Algorithm SHA256).Hash
            if ((Test-Path $xstamp) -and ((Get-Content $xstamp) -eq $xhash)) {
                Write-Host "AOT code for $($x[1]) already generated; reusing it"
            } else {
                Step "generating AOT C++ from $($x[1])"
                New-Item -ItemType Directory -Force $xgen | Out-Null
                Push-Location $xgen
                & (Join-Path $fw "psp_recomp.exe") (Resolve-Path $elf) --auto gen --prefix $x[0]
                Pop-Location
                if ($LASTEXITCODE) { throw "psp_recomp failed for $($x[1])" }
                Set-Content -Path $xstamp -Value $xhash
            }
            $ExtraAot += "-DALJIBAXC_AOT_$($x[0].ToUpper())_DIR=$(Join-Path $xgen 'gen')"
        }
        # Symphony of the Night (PS.ELF + ~180 overlays, res\ps\PSPBIN): tools\sotn\sotn_overlays wraps
        # every overlay in an ELF and writes the overlay table; each is generated with
        # its own prefix into deps\aot_ps (main\, ovl\<name>\, sotn_overlays.inc).
        $psElf = Join-Path $Deps "ps\PS.ELF"
        $psBin = Join-Path $Deps "ps\PSPBIN"
        if ((Test-Path $psElf) -and (Test-Path $psBin)) {
            $toolBuild = Join-Path $Deps "sotn-tool-build"
            if (Test-Path $toolBuild) { Reset-StaleCMakeCache $toolBuild }
            cmake -S (Join-Path $Root "recomp\tools\sotn") -B $toolBuild -G Ninja "-DCMAKE_BUILD_TYPE=Release"
            cmake --build $toolBuild
            if ($LASTEXITCODE) { throw "sotn_overlays tool failed to build" }
            $psGen = Join-Path $Deps "aot_ps"
            $psStamp = Join-Path $Deps "aot_ps.sha256"
            $parts = @((Get-FileHash $psElf -Algorithm SHA256).Hash, (Get-FileHash (Join-Path $fw "psp_recomp.exe") -Algorithm SHA256).Hash,
                       (Get-FileHash (Join-Path $Root "recomp\tools\sotn\sotn_overlays.cpp") -Algorithm SHA256).Hash)
            foreach ($f in (Get-ChildItem $psBin -Filter *.bin | Sort-Object Name)) { $parts += (Get-FileHash $f.FullName -Algorithm SHA256).Hash }
            $psHash = ($parts -join "")
            if ((Test-Path $psStamp) -and ((Get-Content $psStamp) -eq $psHash) -and (Test-Path (Join-Path $psGen "sotn_overlays.inc"))) {
                Write-Host "AOT code for Symphony of the Night already generated; reusing it"
            } else {
                Step "generating AOT C++ for Symphony of the Night (PS.ELF and its overlays)"
                # In place: psp_recomp leaves unchanged files alone, so nothing is compiled again
                # when the generated code comes out the same (a new generator, the same game).
                $prep = Join-Path $Deps "sotn-prep"
                if (Test-Path $prep) { Remove-Item -Recurse -Force $prep }
                & (Join-Path $toolBuild "sotn_overlays.exe") $psBin $prep
                if ($LASTEXITCODE) { throw "sotn_overlays failed" }
                New-Item -ItemType Directory -Force (Join-Path $psGen "ovl") | Out-Null
                Copy-Item (Join-Path $prep "sotn_overlays.inc") $psGen -Force
                & (Join-Path $fw "psp_recomp.exe") (Resolve-Path $psElf) --auto (Join-Path $psGen "main") --prefix ps_main | Out-Null
                if ($LASTEXITCODE) { throw "psp_recomp failed for PS.ELF" }
                $elfs = Get-ChildItem (Join-Path $prep "elf") -Filter *.elf | Sort-Object Name
                $i = 0
                foreach ($e in $elfs) {
                    $i++
                    $name = $e.BaseName
                    $ident = "ps_" + ($name -replace '[^A-Za-z0-9]', '_')
                    Write-Host "  [$i/$($elfs.Count)] $name"
                    & (Join-Path $fw "psp_recomp.exe") $e.FullName --auto (Join-Path $psGen "ovl\$name") --prefix $ident | Out-Null
                    if ($LASTEXITCODE) { throw "psp_recomp failed for overlay $name" }
                }
                $names = @($elfs | ForEach-Object { $_.BaseName })
                Get-ChildItem (Join-Path $psGen "ovl") -Directory | Where-Object { $names -notcontains $_.Name } | Remove-Item -Recurse -Force
                Remove-Item -Recurse -Force $prep
                Set-Content -Path $psStamp -Value $psHash
            }
            $ExtraAot += "-DALJIBAXC_AOT_PS_DIR=$psGen"
        } else {
            Write-Host "Symphony of the Night: no deps\ps\PS.ELF and PSPBIN (use -Iso): it runs in the interpreter"
        }
    }
    # The US release: its programs and code under deps\us,
    # generated by tools\release_aot.py from the disc image, or again from the
    # programs it copied out the first time.
    $UsIncluded = $false
    if ($WithUs -and -not $IsoUs -and -not (Test-Path (Join-Path $Deps "us\BOOT.BIN"))) {
        if ($Us) { throw "The US build needs the US disc image the first time: -Region US -IsoUs <US disc image>" }
        Write-Host "US release: no US disc image given (-IsoUs) and none used before: this program runs Europe only"
    } elseif ($WithUs) {
        $UsIncluded = $true
        $toolBuild = Join-Path $Deps "sotn-tool-build"
        if (Test-Path $toolBuild) { Reset-StaleCMakeCache $toolBuild }
        cmake -S (Join-Path $Root "recomp\tools\sotn") -B $toolBuild -G Ninja "-DCMAKE_BUILD_TYPE=Release"
        cmake --build $toolBuild
        if ($LASTEXITCODE) { throw "sotn_overlays tool failed to build" }
        if ($IsoUs) {
            if (-not (Test-Path $IsoUs)) { throw "-IsoUs: $IsoUs not found" }
            $from = @("--iso", (Resolve-Path $IsoUs).Path)
        } else {
            $from = @("--from-deps", "us")
        }
        if ($IsoKr) {
            if (-not (Test-Path $IsoKr)) { throw "-IsoKr: $IsoKr not found" }
            $from += @("--korea-iso", (Resolve-Path $IsoKr).Path)
        }
        Step "the US release's code (tools\release_aot.py)"
        $usArgs = Join-Path $Deps "us\cmake_args.txt"
        python (Join-Path $Root "tools\release_aot.py") @from --deps $Deps `
            --psp-recomp (Join-Path $fw "psp_recomp.exe") --sotn-tool (Join-Path $toolBuild "sotn_overlays.exe") --cmake-args $usArgs
        if ($LASTEXITCODE) { throw "release_aot.py failed" }
        $ExtraAot += @(Get-Content $usArgs | Where-Object { $_ })
    }
    if ($Jobs -le 0) {
        $gb = [math]::Floor((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB)
        $Jobs = [math]::Max(1, [math]::Floor(($gb - 4) / 2))
    }
    Write-Host "compiling generated units $Jobs at a time"
    # Sets left out are named empty: CMake keeps them in its cache otherwise.
    if ($Us) {
        $AotArgs = @("-DALJIBAXC_AOT_DIR=", "-DALJIBAXC_AOT_PCE_DIR=", "-DALJIBAXC_AOT_PEKE_DIR=", "-DALJIBAXC_AOT_PS_DIR=")
    } else {
        $AotArgs = @("-DALJIBAXC_AOT_DIR=$(Join-Path $gen 'gen')")
    }
    if (-not $UsIncluded) {
        $AotArgs += @("-DALJIBAXC_AOT_US_DIR=", "-DALJIBAXC_AOT_US_PCE_DIR=", "-DALJIBAXC_AOT_US_PEKE_DIR=", "-DALJIBAXC_AOT_US_PS_DIR=")
    }
    $AotArgs += @("-DALJIBAXC_AOT_JOBS=$Jobs") + $ExtraAot
}

# ---- 5. AljibaXC
Step "AljibaXC"
$build = Join-Path $WorkDir $(if ($Us) { "build-us" } else { "build" })
# Files copied in from a zip keep their old timestamps, so Ninja may skip changed
# sources. Each host source is fingerprinted by content; a file whose content
# changed since the last build gets the current time, so Ninja rebuilds exactly
# what depends on it (and no more: the whole host used to be recompiled after any
# change).
$hostFiles = Get-ChildItem $Host_ -Recurse -Include *.cpp, *.hpp, *.h, *.inc, CMakeLists.txt | Sort-Object FullName
$srcStamp = Join-Path $build "host_sources.txt"
$known = @{}
if (Test-Path $srcStamp) {
    foreach ($line in Get-Content $srcStamp) { $p = $line.Split("`t"); if ($p.Count -eq 2) { $known[$p[1]] = $p[0] } }
}
$hashes = @()
$touched = 0
$now = Get-Date
foreach ($f in $hostFiles) {
    $h = (Get-FileHash $f.FullName -Algorithm SHA256).Hash
    $hashes += "$h`t$($f.FullName)"
    if ($known.Count -gt 0 -and $known[$f.FullName] -ne $h) { $f.LastWriteTime = $now; $touched++ }
}
$hostObj = Join-Path $build "CMakeFiles\AljibaXC.dir"
$oldStamp = Join-Path $build "host_sources.sha256"
if ((Test-Path $hostObj) -and $known.Count -eq 0) {
    # First build with per-file fingerprints (or none recorded): rebuild the host once.
    Write-Host "host sources: no fingerprints yet, recompiling the host once"
    Remove-Item -Recurse -Force $hostObj
} elseif ($touched -gt 0) {
    Write-Host "host sources: $touched changed"
}
if (Test-Path $oldStamp) { Remove-Item $oldStamp }
# A cache from an earlier failed configure may hold a bad build type; start clean (vcpkg packages stay cached).
$cache = Join-Path $build "CMakeCache.txt"
if ((Test-Path $cache) -and (Select-String -Path $cache -Pattern 'CMAKE_BUILD_TYPE:STRING=\$' -Quiet)) {
    Remove-Item $cache; Remove-Item -Recurse -Force (Join-Path $build "CMakeFiles") -ErrorAction SilentlyContinue
}
if (Test-Path $build) { Reset-StaleCMakeCache $build }
# A cache made with another vcpkg keeps its toolchain (CMake reads it on the first
# configure only): start clean. The compiled objects (CMakeFiles) stay.
if (Test-Path $cache) {
    $tc = Select-String -Path $cache -Pattern '^CMAKE_TOOLCHAIN_FILE:FILEPATH=(.*)$' | Select-Object -First 1
    if ($tc -and ($tc.Matches[0].Groups[1].Value.Replace('\', '/') -ine $Toolchain.Replace('\', '/'))) {
        Write-Host "$build was configured with another vcpkg ($($tc.Matches[0].Groups[1].Value)): configuring again"
        Remove-Item $cache
    }
}
# The program's icon: recomp\icon\aljibaxc_icon.png (every platform's icon) as an .ico
# of PNG images, 16 to 256 pixels; always, in every build.
$iconPng = Join-Path $Root "recomp\icon\aljibaxc_icon.png"
$iconIco = Join-Path $build "aljibaxc.ico"
New-Item -ItemType Directory -Force $build | Out-Null
if (-not (Test-Path $iconPng)) { throw "the program's icon is missing: $iconPng" }
Add-Type -AssemblyName System.Drawing
$src = [System.Drawing.Image]::FromFile($iconPng)
$side = [math]::Min($src.Width, $src.Height)
$crop = New-Object System.Drawing.Rectangle ([int](($src.Width - $side) / 2)), ([int](($src.Height - $side) / 2)), $side, $side
$images = @()
foreach ($size in 16, 24, 32, 48, 64, 128, 256) {
    $bmp = New-Object System.Drawing.Bitmap $size, $size
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.DrawImage($src, (New-Object System.Drawing.Rectangle 0, 0, $size, $size), $crop, [System.Drawing.GraphicsUnit]::Pixel)
    $g.Dispose()
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
    $images += ,@($size, $ms.ToArray())
}
$src.Dispose()
$out = New-Object System.IO.MemoryStream
$w = New-Object System.IO.BinaryWriter $out
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$images.Count)
$offset = 6 + 16 * $images.Count
foreach ($im in $images) {
    $s8 = if ($im[0] -ge 256) { 0 } else { $im[0] }
    $w.Write([byte]$s8); $w.Write([byte]$s8); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([uint16]1); $w.Write([uint16]32); $w.Write([uint32]$im[1].Length); $w.Write([uint32]$offset)
    $offset += $im[1].Length
}
foreach ($im in $images) { $w.Write([byte[]]$im[1]) }
$w.Flush(); [IO.File]::WriteAllBytes($iconIco, $out.ToArray()); $w.Dispose()
Write-Host "icon: $iconPng"
$IconArg = "-DALJIBAXC_ICON=$iconIco"
cmake -S $Host_ -B $build -G Ninja "-DCMAKE_BUILD_TYPE=$Config" "-DCMAKE_TOOLCHAIN_FILE=$Toolchain" `
      "-DVCPKG_TARGET_TRIPLET=x64-windows" "-DPSPRECOMP_DIR=$PspRecomp" $IconArg @AotArgs
if ($LASTEXITCODE) { throw "configure failed" }
cmake --build $build
if ($LASTEXITCODE) { throw "build failed" }
Set-Content -Path $srcStamp -Value $hashes

$exe = Join-Path $build "AljibaXC.exe"

# Portable folder: the program, its DLLs (SDL3, FFmpeg: copied next to the exe by
# vcpkg during the build) and the Visual C++ runtime DLLs (app-local deployment).
Step "portable folder"
$distName = if ($Us) { "AljibaXC-US" } else { "AljibaXC" }
$dist = Join-Path $build "dist\$distName"
if (Test-Path $dist) { Remove-Item -Recurse -Force $dist }
New-Item -ItemType Directory -Force $dist | Out-Null
Copy-Item $exe $dist
Get-ChildItem (Join-Path $build "*.dll") | Copy-Item -Destination $dist
$crt = Get-ChildItem (Join-Path $vs "VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT") -Directory -ErrorAction SilentlyContinue |
       Sort-Object FullName -Descending | Select-Object -First 1
if ($crt) { Get-ChildItem (Join-Path $crt.FullName "*.dll") | Copy-Item -Destination $dist }
else { Write-Host "note: Visual C++ runtime DLLs not found; the folder needs the VC++ redistributable installed" }
# README.txt: the region's releases filled in.
$euText = "the European release, ULES00841, version 1.03 (the disc or the PSN image)"
$usText = "the US release, ULUS10277, version 1.02 (the disc or the PSN image), or the Korean release, ULKS46155, version 2.00"
if ($Us) { $releaseText = $usText; $saveFolder = "ULUS10277 or ULKS46155" }
elseif ($Aot -and $UsIncluded) { $releaseText = "$euText, $usText"; $saveFolder = "ULES00841, ULUS10277 or ULKS46155" }
else { $releaseText = $euText; $saveFolder = "ULES00841" }
$readme = [IO.File]::ReadAllText((Join-Path $Root "recomp\README_PORTABLE.txt")).Replace("{{RELEASES}}", $releaseText).Replace("{{SAVE_FOLDER}}", $saveFolder)
[IO.File]::WriteAllText((Join-Path $dist "README.txt"), $readme)
# game\: the player's disc image goes here (any name); saves\: the memory stick;
# textures\: HD texture packs, textures\<disc ID>.
New-Item -ItemType Directory -Force (Join-Path $dist "game"), (Join-Path $dist "saves"), (Join-Path $dist "textures") | Out-Null
Set-Content -Path (Join-Path $dist "textures\PUT TEXTURE PACKS HERE.txt") -Value 'Put an HD texture pack (PPSSPP format) here, in a folder named after your disc ID: ULES00841 (Europe), ULUS10277 (USA) or ULKS46155 (Korea), with the pack''s textures.ini directly inside it. OPTIONS > EXTRA > TEXTURE PACK turns it on or off.'
Set-Content -Path (Join-Path $dist "game\PUT YOUR ISO HERE.txt") -Value "Put your disc image (.iso) of Castlevania: The Dracula X Chronicles ($releaseText) in this folder. Any file name works."
# The portable folder in the project too (dist\AljibaXC or dist\AljibaXC-US; settings, saves and captures there are kept).
$projDist = Join-Path $Root "dist\$distName"
New-Item -ItemType Directory -Force $projDist, (Join-Path $projDist "game"), (Join-Path $projDist "saves"), (Join-Path $projDist "textures") | Out-Null
Get-ChildItem $dist -File | Copy-Item -Destination $projDist -Force
Copy-Item (Join-Path $dist "game\PUT YOUR ISO HERE.txt") (Join-Path $projDist "game") -Force
Copy-Item (Join-Path $dist "textures\PUT TEXTURE PACKS HERE.txt") (Join-Path $projDist "textures") -Force
$dist = $projDist
Write-Host "portable folder: $dist (copy it anywhere; put your disc image into its game folder, then start AljibaXC.exe)"

Step "done: $exe"
$src = if ($Iso) { "--iso `"$Iso`"" } else { "--iso `"<your disc>.iso`"" }
Write-Host "Test run (headless report):"
Write-Host "  python `"$Root\recomp\testkit\run_test.py`" --host `"$exe`" $src --extra --press 1200-1208:CROSS"
Write-Host "Play (portable folder: the disc image in its game folder):"
Write-Host "  $dist\AljibaXC.exe"
