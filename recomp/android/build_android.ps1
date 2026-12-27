# SPDX-License-Identifier: GPL-2.0-or-later
<#
.SYNOPSIS
  Builds the Android app (an APK for 64-bit ARM, Android 10 and newer) of the
  AljibaXC (the Castlevania: The Dracula X Chronicles recompilation), on Windows.

.EXAMPLE
  # After a Windows AOT build (build_windows.ps1 -Aot -Iso ...), from the project folder:
  powershell -ExecutionPolicy Bypass -File recomp\android\build_android.ps1

  # Then, with the device connected over USB (USB debugging on):
  powershell -ExecutionPolicy Bypass -File recomp\android\build_android.ps1 -Install

  # It has every release the Windows build generated code for (deps\aot*, deps\us).
  # -Region EU or US: one region only, for quicker tests; the US one is its own app
  # (io.github.greenstrangerjr.aljibaxc.us, "AljibaXC US"), installed beside the other.

.NOTES
  Requires: Android Studio (it installs the SDK; add the NDK, CMake and
  build-tools in its SDK Manager), Visual Studio (for CMake and Ninja, as the
  Windows build) and a finished Windows AOT build: its PSPRecomp, vcpkg and
  generated game code in deps\ are reused, so nothing is generated again.
  The APK packs the compiled game code, no game data.

  -Test builds the checkout as it is (uncommitted changes too) and signs it with the
  release key, so that it installs over a release and keeps its data. Never publish it.

  -Release builds the APK to publish (dist\release\AljibaXC-<version>-android-arm64.apk):
  the version from VERSION, a clean checkout, the release key (make it once with
  recomp\release\new_release_key.ps1; the password is asked for, or taken from
  ALJIBAXC_RELEASE_KEY_PASSWORD), and the same check for game data as the Windows release; then SHA256SUMS.txt.

  The launcher icon is made from recomp\icon\aljibaxc_icon.png (the project's
  icon, in the repository), in every build.
#>
param(
    [string]$WorkDir = "",                           # where deps\ and build\ are (default: as build_windows.ps1)
    [ValidateSet("All", "EU", "US")]
    [string]$Region = "All",                         # the releases compiled in: All (as generated), or only EU or US (its own app)
    [string]$Sdk = "",                               # Android SDK (default: ANDROID_HOME or %LOCALAPPDATA%\Android\Sdk)
    [string]$Java = "",                              # a JDK's bin folder (default: Android Studio's own)
    [int]$Jobs = 0,                                  # concurrent AOT unit compiles (0 = from RAM)
    [switch]$Install,                                # install the APK on the connected device with adb
    [switch]$NoAot,                                  # build without the generated code (quick test of the app itself)
    [switch]$AotProduction,                          # generated code without the write-watch / chain diagnostics (every unit rebuilds; ALJIBAXC_TRACE_WRITE_* then do nothing)
    [switch]$Release,                                # the APK to publish, signed with the release key
    [switch]$Test,                                   # a test of the checkout as it is, never to publish: signed with the release key too, so that it installs over a release (dist\AljibaXC-test-android-arm64.apk)
    [switch]$GraphicsTest,                           # with -Test: the graphics test for a player's device (core\gpu\graphics_test.hpp; dist\AljibaXC-graphics-test-android-arm64.apk)
    [ValidateSet("Off", "Generate", "Use")]
    [string]$Pgo = "Off",                            # profile-guided optimisation: Generate = instrumented build (records aljibaxc-pgo-*.profraw), Use = built with $PgoData
    [string]$PgoData = "",                           # the merged profile (default: ..\builds\pgo\aljibaxc.profdata beside the project folder)
    [string]$Keystore = ""                           # the release key (default: ALJIBAXC_RELEASE_KEYSTORE or %USERPROFILE%\.aljibaxc-release\aljibaxc-release.keystore)
)
$ErrorActionPreference = "Stop"
$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Root = Resolve-Path (Join-Path $Here "..\..")
$Host_ = Join-Path $Root "recomp\host"
if (-not $WorkDir) {
    if ("$Root" -match ' ') { $WorkDir = Join-Path (Split-Path -Qualifier "$Root") "aljibaxc-work" } else { $WorkDir = "$Root" }
}
$Deps = Join-Path $WorkDir "deps"
if (-not $PgoData) { $PgoData = Join-Path (Split-Path -Parent "$Root") "builds\pgo\aljibaxc.profdata" }
if ($Pgo -eq "Use" -and -not (Test-Path $PgoData)) { throw "-Pgo Use: no profile at $PgoData (record one with -Pgo Generate, then merge the app folder's aljibaxc-pgo-*.profraw with the NDK's llvm-profdata)" }
if ($Pgo -eq "Use") { $PgoData = (Resolve-Path $PgoData).Path }
. (Join-Path $Root "recomp\release\release_common.ps1")   # also the test copy (Copy-AljibaXCTestBuild)
if ($Test -and $Release) { throw "-Test or -Release, not both" }
if ($GraphicsTest -and -not $Test) { throw "-GraphicsTest goes with -Test" }
if ($Release -or $Test) {
    if ($NoAot) { throw "-Release and -Test need the game code: leave out -NoAot" }
    if ($Pgo -eq "Generate") { throw "-Release cannot be the instrumented build: leave out -Pgo Generate" }
    $relVersion = Get-AljibaXCVersion "$Root"
    if ($Release) { Assert-CleanCheckout "$Root" }
    if ($Release -and -not (Test-Path (Join-Path $Root "docs\releases\v$relVersion.md"))) { throw "no release notes: docs\releases\v$relVersion.md" }
    if (-not $Keystore) { $Keystore = $env:ALJIBAXC_RELEASE_KEYSTORE }
    if (-not $Keystore) { $Keystore = Join-Path $env:USERPROFILE ".aljibaxc-release\aljibaxc-release.keystore" }
    if (-not (Test-Path $Keystore)) { throw "release key not found: $Keystore (make it once: recomp\release\new_release_key.ps1)" }
    $keyPass = $env:ALJIBAXC_RELEASE_KEY_PASSWORD
    if (-not $keyPass) {
        $sec = Read-Host "Password of the release key ($Keystore)" -AsSecureString
        $keyPass = [Runtime.InteropServices.Marshal]::PtrToStringAuto([Runtime.InteropServices.Marshal]::SecureStringToBSTR($sec))
    }
}
function Step($m) { Write-Host "`n== $m" -ForegroundColor Cyan }
function Need($cmd) { if (-not (Get-Command $cmd -ErrorAction SilentlyContinue)) { throw "$cmd not found in PATH" } }
function Check($what) { if ($LASTEXITCODE) { throw "$what failed (exit code $LASTEXITCODE)" } }
# FFmpeg keeps its source files' full paths (error messages) and its configure line:
# this checkout's folder in them becomes neutral text of the same length, so nothing in
# the library moves. Then no library may name this folder or the user's own.
function Remove-BuildPath([string]$file, [string]$folder, [string]$userFolder) {
    $latin1 = [Text.Encoding]::GetEncoding(28591)                # one byte, one character, both ways
    $text = $latin1.GetString([IO.File]::ReadAllBytes($file))
    $own = $folder.TrimEnd('\').Replace('\', '/')
    if ($text.IndexOf($own, [StringComparison]::Ordinal) -ge 0) {
        $text = $text.Replace($own, ("/build" + "/" * $own.Length).Substring(0, $own.Length))
        [IO.File]::WriteAllBytes($file, $latin1.GetBytes($text))
    }
    foreach ($f in $folder, $userFolder) {
        if (-not $f) { continue }
        foreach ($form in $f.TrimEnd('\'), $f.TrimEnd('\').Replace('\', '/')) {
            if ($text.IndexOf($form, [StringComparison]::OrdinalIgnoreCase) -ge 0) { throw "$(Split-Path $file -Leaf) names a folder of this computer" }
        }
    }
}

# ---- 1. Tools: Visual Studio's CMake and Ninja, the Android SDK, NDK and a JDK
Step "tools"
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "Visual Studio not found (vswhere.exe missing): the Windows build needs to work first" }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
cmd /c "`"$vcvars`" >nul && set" | ForEach-Object {
    if ($_ -match "^([^=]+)=(.*)$") { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
}
$env:VCPKG_VISUAL_STUDIO_PATH = $vs
if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
    $vsgit = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\TeamFoundation\Team Explorer\Git\cmd"
    if (Test-Path (Join-Path $vsgit "git.exe")) { $env:PATH = "$vsgit;$env:PATH" }
}
# Visual Studio's own CMake and Ninja, ahead of any other on PATH (another CMake,
# e.g. MinGW's, cannot drive the NDK build the same way).
$vsCMake = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake"
$cmakeExe = Join-Path $vsCMake "CMake\bin\cmake.exe"
$ninjaExe = Join-Path $vsCMake "Ninja\ninja.exe"
if (-not (Test-Path $cmakeExe) -or -not (Test-Path $ninjaExe)) {
    throw "Visual Studio's CMake/Ninja not found under $vsCMake (Visual Studio Installer: C++ CMake tools for Windows)"
}
$env:PATH = "$(Split-Path $cmakeExe);$(Split-Path $ninjaExe);$env:PATH"
Need git

if (-not $Sdk) { $Sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { Join-Path $env:LOCALAPPDATA "Android\Sdk" } }
if (-not (Test-Path $Sdk)) { throw "Android SDK not found at ${Sdk}: install Android Studio and open it once (it downloads the SDK), or pass -Sdk" }
$ndk = Get-ChildItem (Join-Path $Sdk "ndk") -Directory -ErrorAction SilentlyContinue | Sort-Object { [version]($_.Name -replace '[^0-9.].*$', '') } | Select-Object -Last 1
if (-not $ndk) { throw "No NDK in $Sdk\ndk: Android Studio > Tools > SDK Manager > SDK Tools > NDK (Side by side)" }
$ndk = $ndk.FullName
$buildTools = Get-ChildItem (Join-Path $Sdk "build-tools") -Directory -ErrorAction SilentlyContinue | Sort-Object { [version]($_.Name -replace '[^0-9.].*$', '') } | Select-Object -Last 1
if (-not $buildTools) { throw "No build-tools in $Sdk\build-tools: SDK Manager > SDK Tools > Android SDK Build-Tools" }
$buildTools = $buildTools.FullName
$platform = Get-ChildItem (Join-Path $Sdk "platforms") -Directory -Filter "android-*" -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -match '^android-\d+$' } | Sort-Object { [int]($_.Name -replace 'android-', '') } | Select-Object -Last 1
if (-not $platform) { throw "No SDK platform in $Sdk\platforms: SDK Manager > SDK Platforms > Android 15 (API 35)" }
$androidJar = Join-Path $platform.FullName "android.jar"
if (-not $Java) {
    foreach ($j in @($env:JAVA_HOME, "$env:ProgramFiles\Android\Android Studio\jbr", "$env:ProgramFiles\Android\Android Studio\jre")) {
        if ($j -and (Test-Path (Join-Path $j "bin\javac.exe"))) { $Java = Join-Path $j "bin"; break }
    }
}
if (-not $Java -or -not (Test-Path (Join-Path $Java "javac.exe"))) { throw "No JDK found: install Android Studio (it brings one) or pass -Java <jdk\bin>" }
$env:JAVA_HOME = Split-Path -Parent $Java
$env:PATH = "$Java;$env:PATH"
$env:ANDROID_NDK_HOME = $ndk
Write-Host "SDK $Sdk"
Write-Host "NDK $ndk"
Write-Host "build-tools $buildTools, $($platform.Name), JDK $Java"

# ---- 2. What the Windows build left in deps\: PSPRecomp, vcpkg, the generated game code
Step "Windows build's dependencies"
$PspRecomp = Join-Path $Deps "PSPRecomp"
# The project's own vcpkg checkout (Visual Studio's environment sets VCPKG_ROOT to
# its bundled copy, which needs a baseline in the manifest: not that one).
$Vcpkg = Join-Path $Deps "vcpkg"
Remove-Item Env:VCPKG_ROOT -ErrorAction SilentlyContinue
if (-not (Test-Path (Join-Path $PspRecomp "include\psprecomp\runtime.hpp"))) { throw "$PspRecomp missing: run recomp\windows\build_windows.ps1 first" }
if (-not (Test-Path (Join-Path $Vcpkg "vcpkg.exe"))) { throw "$Vcpkg missing: run recomp\windows\build_windows.ps1 first" }
$Us = $Region -eq "US"
$AotArgs = @()
if (-not $NoAot) {
    $usArgs = Join-Path $Deps "us\cmake_args.txt"
    $gen = Join-Path $Deps "aot\gen"
    # Europe's code (not with -Region US).
    if (-not $Us) {
        if (-not (Test-Path (Join-Path $gen "generated_registry.cpp"))) {
            throw "No generated game code in ${gen}: run recomp\windows\build_windows.ps1 -Aot -Iso <your disc.iso> first (or pass -NoAot)"
        }
        $AotArgs += "-DALJIBAXC_AOT_DIR=$gen"
        foreach ($x in @("pce", "peke")) {
            $xg = Join-Path $Deps "aot_$x\gen"
            if (Test-Path (Join-Path $xg "${x}_registry.cpp")) { $AotArgs += "-DALJIBAXC_AOT_$($x.ToUpper())_DIR=$xg" }
        }
        $psGen = Join-Path $Deps "aot_ps"
        if (Test-Path (Join-Path $psGen "sotn_overlays.inc")) { $AotArgs += "-DALJIBAXC_AOT_PS_DIR=$psGen" }
    } else {
        $AotArgs += @("-DALJIBAXC_AOT_DIR=", "-DALJIBAXC_AOT_PCE_DIR=", "-DALJIBAXC_AOT_PEKE_DIR=", "-DALJIBAXC_AOT_PS_DIR=")
    }
    # The USA's code (Korea runs it), generated by the Windows build (build_windows.ps1 -IsoUs).
    # Sets left out are named empty: CMake keeps them in its cache otherwise.
    if ($Region -ne "EU" -and (Test-Path $usArgs)) {
        $AotArgs += @(Get-Content $usArgs | Where-Object { $_ })
    } elseif ($Us) {
        throw "No generated US game code (${usArgs}): run recomp\windows\build_windows.ps1 -Region US -IsoUs <US disc image> first (or pass -NoAot)"
    } else {
        if ($Region -eq "All") { Write-Host "no US game code generated (build_windows.ps1 -IsoUs): this app runs Europe only" }
        $AotArgs += @("-DALJIBAXC_AOT_US_DIR=", "-DALJIBAXC_AOT_US_PCE_DIR=", "-DALJIBAXC_AOT_US_PEKE_DIR=", "-DALJIBAXC_AOT_US_PS_DIR=")
    }
}
if (-not $NoAot) {
    if ($Jobs -le 0) {
        $gb = [math]::Floor((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB)
        $Jobs = [math]::Max(1, [math]::Floor(($gb - 4) / 2))
    }
    $AotArgs += "-DALJIBAXC_AOT_JOBS=$Jobs"
    Write-Host "game code ($Region): $(@($AotArgs | Where-Object { $_ -match '_DIR=.' }).Count) generated sets, compiled $Jobs at a time"
}

# ---- 3. libmain.so (the host and the game code) with the NDK; SDL3 and FFmpeg from vcpkg
Step "libmain.so (NDK clang, arm64-v8a, Android 10+)"
$build = Join-Path $WorkDir $(if ($Us) { "build-android-us" } else { "build-android" })
$triplets = Join-Path $Here "triplets"
$triplet = "arm64-android-aljibaxc"
# A cache made with other tools (an earlier configure with another CMake, Ninja,
# vcpkg or NDK) is discarded; the tools in use are noted next to it.
$toolsNote = Join-Path $build "aljibaxc_tools.txt"
$tools = "$cmakeExe|$ninjaExe|$Vcpkg|$ndk"
if ((Test-Path (Join-Path $build "CMakeCache.txt")) -and (-not (Test-Path $toolsNote) -or (Get-Content $toolsNote -Raw).Trim() -ne $tools)) {
    Write-Host "discarding the CMake cache of an earlier configure made with other tools"
    Remove-Item (Join-Path $build "CMakeCache.txt") -Force
    Remove-Item -Recurse -Force (Join-Path $build "CMakeFiles") -ErrorAction SilentlyContinue
}
New-Item -ItemType Directory -Force $build | Out-Null
Set-Content -Path $toolsNote -Value $tools
& $cmakeExe -S $Host_ -B $build -G Ninja "-DCMAKE_BUILD_TYPE=Release" "-DCMAKE_MAKE_PROGRAM=$ninjaExe" `
      "-DCMAKE_TOOLCHAIN_FILE=$(Join-Path $Vcpkg 'scripts\buildsystems\vcpkg.cmake')" `
      "-DVCPKG_CHAINLOAD_TOOLCHAIN_FILE=$(Join-Path $ndk 'build\cmake\android.toolchain.cmake')" `
      "-DVCPKG_TARGET_TRIPLET=$triplet" "-DVCPKG_OVERLAY_TRIPLETS=$triplets" `
      "-DANDROID_ABI=arm64-v8a" "-DANDROID_PLATFORM=android-29" `
      "-DPSPRECOMP_DIR=$PspRecomp" "-DALJIBAXC_AOT_PRODUCTION=$(if ($AotProduction) { 'ON' } else { 'OFF' })" @AotArgs `
      "-DALJIBAXC_GRAPHICS_TEST=$(if ($GraphicsTest) { 'ON' } else { 'OFF' })" `
      "-DALJIBAXC_ANDROID_PGO=$($Pgo.ToUpperInvariant())" "-DALJIBAXC_ANDROID_PGO_DATA=$(if ($Pgo -eq 'Use') { $PgoData } else { '' })"
Check "configure"
& $cmakeExe --build $build
Check "build"
$libMain = Join-Path $build "libmain.so"
$installed = Join-Path $build "vcpkg_installed\$triplet"
$libSdl = Join-Path $installed "lib\libSDL3.so"
if (-not (Test-Path $libMain)) { throw "$libMain was not built" }
if (-not (Test-Path $libSdl)) { throw "$libSdl missing (vcpkg's SDL3 for Android)" }

# ---- 4. SDL's Java activity, from the SDL release vcpkg built (they must match)
Step "SDL's Java classes"
$ver = Get-Content (Join-Path $installed "include\SDL3\SDL_version.h") | ForEach-Object {
    if ($_ -match '^#define SDL_(MAJOR|MINOR|MICRO)_VERSION\s+(\d+)') { $matches[2] } }
$sdlVer = $ver -join "."
$sdlSrc = Join-Path $Deps "SDL-$sdlVer"
if (-not (Test-Path (Join-Path $sdlSrc "android-project"))) {
    if (Test-Path $sdlSrc) { Remove-Item -Recurse -Force $sdlSrc }
    git -c advice.detachedHead=false clone --depth 1 --branch "release-$sdlVer" https://github.com/libsdl-org/SDL.git $sdlSrc
    Check "downloading SDL $sdlVer"
}
Write-Host "SDL $sdlVer"

# ---- 4b. Kotlin, for the touch controls (third_party\radialgamepad and java\...\TouchControls.kt):
# JetBrains' compiler package from npm (it brings kotlin-stdlib.jar), pinned and checked.
$kotlinVer = "2.5.0"
$kotlinSha512 = "WRFlLRvVEFslFI511JWwkBGvs3SNSoc28W7WP1jh578VWKU/cznGnZyxy1TzHgTxhAB8UY6vk9HsD3SFfpJBpA=="   # npm's dist.integrity
$kotlin = Join-Path $Deps "kotlin-compiler-$kotlinVer"
if (-not (Test-Path (Join-Path $kotlin "bin\kotlinc.bat"))) {
    Step "Kotlin $kotlinVer (the touch controls' compiler, once)"
    $tgz = Join-Path $Deps "kotlin-compiler-$kotlinVer.tgz"
    Invoke-WebRequest "https://registry.npmjs.org/kotlin-compiler/-/kotlin-compiler-$kotlinVer.tgz" -OutFile $tgz -UseBasicParsing
    $sha512 = [Security.Cryptography.SHA512]::Create()
    $stream = [IO.File]::OpenRead($tgz)
    try { $got = [Convert]::ToBase64String($sha512.ComputeHash($stream)) } finally { $stream.Dispose() }
    if ($got -ne $kotlinSha512) { Remove-Item $tgz; throw "kotlin-compiler-$kotlinVer.tgz: SHA-512 is not the published one" }
    $unpack = Join-Path $Deps "kotlin-unpack"
    if (Test-Path $unpack) { Remove-Item -Recurse -Force $unpack }
    New-Item -ItemType Directory $unpack | Out-Null
    # Windows' own tar (bsdtar): Git's GNU tar takes "D:" for a remote host.
    & (Join-Path $env:SystemRoot "System32\tar.exe") -xzf $tgz -C $unpack
    Check "unpacking Kotlin"
    if (Test-Path $kotlin) { Remove-Item -Recurse -Force $kotlin }
    Move-Item (Join-Path $unpack "package") $kotlin
    Remove-Item -Recurse -Force $unpack
    Remove-Item $tgz
}
Write-Host "Kotlin $kotlinVer"

# ---- 5. The APK: classes, resources (with the icon), libraries; aligned and signed
Step "packing the APK"
$work = Join-Path $build "apk"
if (Test-Path $work) { Remove-Item -Recurse -Force $work }
New-Item -ItemType Directory -Force (Join-Path $work "classes"), (Join-Path $work "dex"), (Join-Path $work "lib\arm64-v8a") | Out-Null

# The touch controls first (Kotlin): RadialGamePad (GPL-3.0-or-later) and TouchControls.kt;
# the Java classes are compiled against them.
$ktFiles = @(Get-ChildItem (Join-Path $Here "third_party\radialgamepad\src"), (Join-Path $Here "java") -Recurse -Filter *.kt | ForEach-Object { $_.FullName })
$ktArgFile = Join-Path $work "kotlinc-files.txt"
[IO.File]::WriteAllLines($ktArgFile, ($ktFiles | ForEach-Object { '"' + ($_ -replace '\\', '/') + '"' }))
$kotlincLog = Join-Path $work "kotlinc.log"
cmd /c "call `"$(Join-Path $kotlin 'bin\kotlinc.bat')`" -nowarn -jvm-target 11 -no-reflect -classpath `"$androidJar`" -d `"$(Join-Path $work 'classes')`" `"@$ktArgFile`" > `"$kotlincLog`" 2>&1"
if ($LASTEXITCODE) { Get-Content $kotlincLog; throw "kotlinc failed" }
$javaFiles = @(Get-ChildItem (Join-Path $sdlSrc "android-project\app\src\main\java"), (Join-Path $Here "java") -Recurse -Filter *.java | ForEach-Object { $_.FullName })
$argFile = Join-Path $work "javac-files.txt"
[IO.File]::WriteAllLines($argFile, ($javaFiles | ForEach-Object { '"' + ($_ -replace '\\', '/') + '"' }))
$javacLog = Join-Path $work "javac.log"
cmd /c "javac -nowarn -encoding UTF-8 -source 11 -target 11 -classpath `"$androidJar;$(Join-Path $work 'classes')`" -d `"$(Join-Path $work 'classes')`" `"@$argFile`" > `"$javacLog`" 2>&1"
if ($LASTEXITCODE) { Get-Content $javacLog; throw "javac failed" }
$classes = @(Get-ChildItem (Join-Path $work "classes") -Recurse -Filter *.class | ForEach-Object { $_.FullName })
$classes += Join-Path $kotlin "lib\kotlin-stdlib.jar"                     # Kotlin's runtime (Apache-2.0)
$d8Args = Join-Path $work "d8-files.txt"
[IO.File]::WriteAllLines($d8Args, $classes)
& (Join-Path $buildTools "d8.bat") --release --min-api 29 --lib $androidJar --output (Join-Path $work "dex") "@$d8Args"
Check "d8"

# Resources: the project's, and the launcher icons made from recomp\icon\aljibaxc_icon.png.
$res = Join-Path $work "res"
Copy-Item (Join-Path $Here "res") $res -Recurse
# The US app's name (the European one keeps the project's strings.xml).
if ($Us) {
    $strings = Join-Path $res "values\strings.xml"
    $text = [IO.File]::ReadAllText($strings)
    if ($text -notmatch '<string name="app_name">AljibaXC</string>') { throw "app_name not found in $strings" }
    [IO.File]::WriteAllText($strings, $text.Replace('<string name="app_name">AljibaXC</string>', '<string name="app_name">AljibaXC US</string>'))
}
Add-Type -AssemblyName System.Drawing
$iconFile = Join-Path $Root "recomp\icon\aljibaxc_icon.png"
if (-not (Test-Path $iconFile)) { throw "the app's icon is missing: $iconFile" }
$source = [System.Drawing.Image]::FromFile($iconFile); Write-Host "icon: $iconFile"
$manifest = Join-Path $Here "AndroidManifest.xml"
function Save-Icon([string]$path, [int]$size, [bool]$round) {
    $bmp = New-Object System.Drawing.Bitmap $size, $size
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.Clear([System.Drawing.Color]::Transparent)
    $clip = New-Object System.Drawing.Drawing2D.GraphicsPath
    if ($round) { $clip.AddEllipse(0, 0, $size, $size) } else {
        $r = [int]($size * 0.18)
        $clip.AddArc(0, 0, 2 * $r, 2 * $r, 180, 90); $clip.AddArc($size - 2 * $r, 0, 2 * $r, 2 * $r, 270, 90)
        $clip.AddArc($size - 2 * $r, $size - 2 * $r, 2 * $r, 2 * $r, 0, 90); $clip.AddArc(0, $size - 2 * $r, 2 * $r, 2 * $r, 90, 90)
        $clip.CloseFigure()
    }
    $g.SetClip($clip)
    $s = [math]::Min($script:source.Width, $script:source.Height)
    $src = New-Object System.Drawing.Rectangle ([int](($script:source.Width - $s) / 2)), ([int](($script:source.Height - $s) / 2)), $s, $s
    $g.DrawImage($script:source, (New-Object System.Drawing.Rectangle 0, 0, $size, $size), $src, [System.Drawing.GraphicsUnit]::Pixel)
    $g.Dispose()
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
}
# Adaptive icon (Android 8+, every device this app runs on): launchers mask it to
# their own shape (a circle, a rounded square...) and show a plain picture
# shrunk inside a white disc otherwise. Layers of 108 dp, of which the mask shows
# about the middle 72: the picture fills the background layer (cropped a little
# by the mask), the foreground stays empty.
function Save-Layer([string]$path, [int]$size, [string]$layer) {
    $bmp = New-Object System.Drawing.Bitmap $size, $size
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.Clear([System.Drawing.Color]::Transparent)
    if ($layer -eq "background") {
        # The picture over 100 of the 108 dp (the mask's 72 show 72% of it), on
        # the same picture over the whole layer so no edge shows.
        $s = [math]::Min($script:source.Width, $script:source.Height)
        $src = New-Object System.Drawing.Rectangle ([int](($script:source.Width - $s) / 2)), ([int](($script:source.Height - $s) / 2)), $s, $s
        $g.DrawImage($script:source, (New-Object System.Drawing.Rectangle 0, 0, $size, $size), $src, [System.Drawing.GraphicsUnit]::Pixel)
        $inner = [int]($size * 100 / 108); $o = [int](($size - $inner) / 2)
        $g.DrawImage($script:source, (New-Object System.Drawing.Rectangle $o, $o, $inner, $inner), $src, [System.Drawing.GraphicsUnit]::Pixel)
    }
    $g.Dispose()
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
}
foreach ($d in @(@("mdpi", 48), @("hdpi", 72), @("xhdpi", 96), @("xxhdpi", 144), @("xxxhdpi", 192))) {
    $dir = Join-Path $res "mipmap-$($d[0])"
    New-Item -ItemType Directory -Force $dir | Out-Null
    Save-Icon (Join-Path $dir "ic_launcher.png") $d[1] $false
}
foreach ($d in @(@("mdpi", 108), @("hdpi", 162), @("xhdpi", 216), @("xxhdpi", 324), @("xxxhdpi", 432))) {
    $dir = Join-Path $res "mipmap-$($d[0])"
    Save-Layer (Join-Path $dir "ic_launcher_background.png") $d[1] "background"
    Save-Layer (Join-Path $dir "ic_launcher_foreground.png") $d[1] "foreground"
}
$anydpi = Join-Path $res "mipmap-anydpi-v26"
New-Item -ItemType Directory -Force $anydpi | Out-Null
[IO.File]::WriteAllText((Join-Path $anydpi "ic_launcher.xml"), @'
<?xml version="1.0" encoding="utf-8"?>
<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">
    <background android:drawable="@mipmap/ic_launcher_background" />
    <foreground android:drawable="@mipmap/ic_launcher_foreground" />
</adaptive-icon>
'@)
$source.Dispose()

$assets = Join-Path $work "assets\licenses"
New-Item -ItemType Directory -Force $assets | Out-Null
Copy-Item (Join-Path $Root "licenses\*") $assets -ErrorAction SilentlyContinue
Copy-Item (Join-Path $sdlSrc "LICENSE.txt") (Join-Path $assets "SDL3-LICENSE.txt")
Copy-Item (Join-Path $kotlin "license\LICENSE.txt") (Join-Path $assets "kotlin-stdlib-LICENSE.txt")
Copy-Item (Join-Path $kotlin "license\NOTICE.txt") (Join-Path $assets "kotlin-stdlib-NOTICE.txt")
Copy-Item (Join-Path $Root "LICENSE") (Join-Path $assets "LICENSE.txt")
Copy-Item (Join-Path $Root "CREDITS.md") $assets
# The licenses of what vcpkg built (SDL3, FFmpeg...).
New-Item -ItemType Directory -Force (Join-Path $assets "third-party") | Out-Null
foreach ($d in Get-ChildItem (Join-Path $installed "share") -Directory -ErrorAction SilentlyContinue) {
    $c = Join-Path $d.FullName "copyright"
    if (Test-Path $c) { Copy-Item $c (Join-Path $assets "third-party\$($d.Name).txt") }
}

$aapt2 = Join-Path $buildTools "aapt2.exe"
& $aapt2 compile --dir $res -o (Join-Path $work "res.zip")
Check "aapt2 compile"
$versionCode = (cmd /c "git -C `"$Root`" rev-list --count HEAD 2>nul")
if (-not $versionCode) { $versionCode = 1 }
$versionName = (cmd /c "git -C `"$Root`" describe --tags --always --dirty 2>nul")
if (-not $versionName) { $versionName = "0.1" }
if ($Release -or $Test) { $versionName = $relVersion; $versionCode = Get-AljibaXCVersionCode $relVersion }
if ($Test) { $versionName = "$relVersion-test" }
$unsigned = Join-Path $work "unsigned.apk"
# The US app has its own app ID, so both can be installed (each with its own saves).
$rename = if ($Us) { @("--rename-manifest-package", "io.github.greenstrangerjr.aljibaxc.us") } else { @() }
& $aapt2 link -I $androidJar --manifest $manifest --min-sdk-version 29 --target-sdk-version 35 `
    --version-name $versionName --version-code $versionCode @rename -A (Join-Path $work "assets") -o $unsigned (Join-Path $work "res.zip")
Check "aapt2 link"

# The libraries, stripped (the game code is several hundred MB with symbols).
$lib = Join-Path $work "lib\arm64-v8a"
$strip = Get-ChildItem (Join-Path $ndk "toolchains\llvm\prebuilt\*\bin\llvm-strip.exe") | Select-Object -First 1
Copy-Item $libMain $lib; Copy-Item $libSdl $lib
# The shared libraries libmain.so needs from vcpkg (FFmpeg's, LGPL: shared so that
# they can be replaced). Android loads only lib*.so files from an APK.
$readelf = Get-ChildItem (Join-Path $ndk "toolchains\llvm\prebuilt\*\bin\llvm-readelf.exe") | Select-Object -First 1
$needed = & $readelf.FullName -d $libMain | ForEach-Object { if ($_ -match 'NEEDED.*\[(.+)\]') { $matches[1] } }
Check "llvm-readelf"
foreach ($n in $needed) {
    $f = Join-Path $installed "lib\$n"
    if (-not (Test-Path $f)) { continue }                     # a system library (libc, liblog, libvulkan...)
    if ($n -notmatch '^lib[^.]+\.so$') { throw "libmain.so needs ${n}: Android loads only lib*.so files from an APK" }
    if ($n -ne "libSDL3.so") { Copy-Item $f $lib; Write-Host "library: $n" }
}
foreach ($so in Get-ChildItem $lib -Filter *.so) {
    & $strip.FullName --strip-unneeded $so.FullName
    Check "llvm-strip $($so.Name)"
    Remove-VcpkgBuildPath $so.FullName                            # also a cached library built in another folder
    Remove-BuildPath $so.FullName "$Root" $env:USERPROFILE
}
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::Open($unsigned, [System.IO.Compression.ZipArchiveMode]::Update)
try {
    [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, (Join-Path $work "dex\classes.dex"), "classes.dex") | Out-Null
    foreach ($so in Get-ChildItem $lib -Filter *.so) {
        [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $so.FullName, "lib/arm64-v8a/$($so.Name)",
            [System.IO.Compression.CompressionLevel]::Optimal) | Out-Null
    }
} finally { $zip.Dispose() }

$aligned = Join-Path $work "aligned.apk"
& (Join-Path $buildTools "zipalign.exe") -f -P 16 4 $unsigned $aligned
Check "zipalign"
# One key for every build of this checkout, kept in deps\: a new APK then installs over
# the old one and keeps the player's data (settings, saves, the copied disc image).
$devKeystore = Join-Path $Deps "android-aljibaxc.keystore"
if (-not (Test-Path $devKeystore)) {
    cmd /c "`"$(Join-Path $Java 'keytool.exe')`" -genkeypair -keystore `"$devKeystore`" -storepass aljibaxc -keypass aljibaxc -alias aljibaxc -keyalg RSA -keysize 2048 -validity 10000 -dname `"CN=AljibaXC recompilation (local build)`" >nul 2>&1"
    Check "keytool"
}
$distDir = Join-Path $Root "dist"
New-Item -ItemType Directory -Force $distDir | Out-Null
$apk = Join-Path $distDir $(if ($Region -eq "All") { "AljibaXC-android-arm64.apk" } else { "AljibaXC-$Region-android-arm64.apk" })
if ($Release -or $Test) {
    if ($Release) { $distDir = Join-Path $Root "dist\release" }
    New-Item -ItemType Directory -Force $distDir | Out-Null
    if ($Test) { $apk = Join-Path $distDir $(if ($Region -eq "All") { "AljibaXC-test-android-arm64.apk" } else { "AljibaXC-test-$Region-android-arm64.apk" }) }
    else { $apk = Join-Path $distDir $(if ($Region -eq "All") { "AljibaXC-$relVersion-android-arm64.apk" } else { "AljibaXC-$relVersion-$Region-android-arm64.apk" }) }
    if ($GraphicsTest) { $apk = $apk.Replace("AljibaXC-test-", "AljibaXC-graphics-test-") }
    $env:ALJIBAXC_KS_PASS = $keyPass                                  # passed by name, not on the command line
    # A key made before the project's rename is stored as dxc-release: the same key, which
    # published APKs need. keytool lists one "<name>, <date>, PrivateKeyEntry" line each.
    $listed = & (Join-Path $Java "keytool.exe") -list -keystore $Keystore -storepass:env ALJIBAXC_KS_PASS
    if ($LASTEXITCODE) { Remove-Item env:ALJIBAXC_KS_PASS; throw "keytool cannot open $Keystore (is the password right?): $listed" }
    $keyAlias = @("aljibaxc-release", "dxc-release") | Where-Object { $listed -match "^$_," } | Select-Object -First 1
    if (-not $keyAlias) { Remove-Item env:ALJIBAXC_KS_PASS; throw "$Keystore holds no aljibaxc-release or dxc-release key" }
    & (Join-Path $buildTools "apksigner.bat") sign --ks $Keystore --ks-pass env:ALJIBAXC_KS_PASS --key-pass env:ALJIBAXC_KS_PASS --ks-key-alias $keyAlias --out $apk $aligned
    $signed = $LASTEXITCODE
    Remove-Item env:ALJIBAXC_KS_PASS
    if ($signed) { throw "apksigner failed (exit code $signed): is the password right?" }
} else {
    & (Join-Path $buildTools "apksigner.bat") sign --ks $devKeystore --ks-pass pass:aljibaxc --key-pass pass:aljibaxc --ks-key-alias aljibaxc --out $apk $aligned
    Check "apksigner"
}
$mb = [math]::Round((Get-Item $apk).Length / 1MB)
Write-Host "`nAPK: $apk ($mb MB, version $versionName ($versionCode), SDL $sdlVer)" -ForegroundColor Green

if ($Release) {
    Step "release checks"
    # All of its output first (stopping the pipeline early kills apksigner). Java's
    # warnings on stderr would stop the script in Windows PowerShell: dropped here.
    $eap = $ErrorActionPreference; $ErrorActionPreference = "Continue"
    $verify = & (Join-Path $buildTools "apksigner.bat") verify --print-certs $apk 2>$null
    $verifyCode = $LASTEXITCODE
    $ErrorActionPreference = $eap
    if ($verifyCode) { throw "apksigner verify failed (exit code $verifyCode)" }
    $verify | Where-Object { $_ -match '^Signer' } | ForEach-Object { Write-Host "  $_" }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $unpacked = Join-Path $work "unpacked"
    if (Test-Path $unpacked) { Remove-Item -Recurse -Force $unpacked }
    [System.IO.Compression.ZipFile]::ExtractToDirectory($apk, $unpacked)
    $checked = Assert-NoGameData $unpacked
    Write-Host "$checked files in the APK checked: no game data"
    Copy-Item (Join-Path $Root "docs\releases\v$relVersion.md") (Join-Path $distDir "release-notes.md") -Force
    $sums = Write-Checksums $distDir @($apk)
    Write-Host "Release: $apk`n         $sums" -ForegroundColor Green
}
Copy-AljibaXCTestBuild $Root "android" $apk                       # ALJIBAXC_BUILDS_DIR\android (when set)

if ($Install) {
    Step "installing on the connected device"
    $adb = Join-Path $Sdk "platform-tools\adb.exe"
    if (-not (Test-Path $adb)) { throw "adb not found: SDK Manager > SDK Tools > Android SDK Platform-Tools" }
    & $adb install -r $apk
    Check "adb install"
}
