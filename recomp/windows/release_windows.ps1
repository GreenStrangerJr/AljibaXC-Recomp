# SPDX-License-Identifier: GPL-2.0-or-later
<#
.SYNOPSIS
  Packs a Windows release: the portable folder of a finished AOT build as
  AljibaXC-<version>-windows-x64.zip (every release; -Region EU or US: one region,
  AljibaXC-<version>-<EU|US>-windows-x64.zip), checked for game data, with SHA-256 checksums.

.EXAMPLE
  # After a clean AOT build of the commit to release (build_windows.ps1 -Aot ...):
  powershell -ExecutionPolicy Bypass -File recomp\windows\release_windows.ps1


.NOTES
  The package is made from the build's own portable folder (build\dist\AljibaXC, or
  build-us\dist\AljibaXC-US), never from the project's dist\ (which keeps your settings, saves and
  captures). It takes only the program, its DLLs and README.txt from it, adds
  the licenses, the empty game and saves folders and SOURCE.txt, and then:
    - refuses any file named or shaped like game data (disc images, PSP
      executables, BOOT.BIN, PARAM.SFO, saves...) or holding this machine's
      user folder, account name or git e-mail address, or a local folder's path;
    - packs the zip, unpacks it again and repeats the check on what came out;
    - writes SHA256SUMS.txt and copies the release notes next to the zip.
  The version comes from VERSION; the checkout must have no uncommitted changes.
  Result: dist\release\ (the zip, SHA256SUMS.txt, release-notes.md).
#>
param(
    [string]$WorkDir = "",                           # where deps\ and build\ are (default: as build_windows.ps1)
    [ValidateSet("All", "EU", "US")]
    [string]$Region = "All",                         # the releases the build has: All (the default), EU or US (as build_windows.ps1)
    [string]$Out = ""                                # default: dist\release in the project
)
$ErrorActionPreference = "Stop"
$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Root = (Resolve-Path (Join-Path $Here "..\..")).Path
. (Join-Path $Root "recomp\release\release_common.ps1")
if (-not $WorkDir) {
    if ("$Root" -match ' ') { $WorkDir = Join-Path (Split-Path -Qualifier "$Root") "aljibaxc-work" } else { $WorkDir = "$Root" }
}
if (-not $Out) { $Out = Join-Path $Root "dist\release" }
function Step($m) { Write-Host "`n== $m" -ForegroundColor Cyan }

Step "checks"
$version = Get-AljibaXCVersion $Root
Assert-CleanCheckout $Root
$Us = $Region -eq "US"
$build = Join-Path $WorkDir $(if ($Us) { "build-us" } else { "build" })
$dist = Join-Path $build $(if ($Us) { "dist\AljibaXC-US" } else { "dist\AljibaXC" })
$exe = Join-Path $dist "AljibaXC.exe"
if (-not (Test-Path $exe)) { throw "$exe not found: run build_windows.ps1 $(if ($Us) { '-Region US -IsoUs <US disc image>' } else { '-Aot' }) first" }
# The build must hold exactly the releases asked for (its CMake cache names the code sets).
$cacheText = Get-Content (Join-Path $build "CMakeCache.txt") -Raw
$hasEu = $cacheText -match '(?m)^ALJIBAXC_AOT_DIR:[A-Z]+=.+$'
$hasUs = $cacheText -match '(?m)^ALJIBAXC_AOT_US_DIR:[A-Z]+=.+$'
$want = @{ All = @($true, $true); EU = @($true, $false); US = @($false, $true) }[$Region]
if ($hasEu -ne $want[0] -or $hasUs -ne $want[1]) {
    throw "The build in $build has $(if ($hasEu) { 'Europe' } else { 'no Europe' }) and $(if ($hasUs) { 'the USA' } else { 'no USA' }); -Region $Region needs $(if ($want[0]) { 'Europe' } else { 'no Europe' }) and $(if ($want[1]) { 'the USA' } else { 'no USA' }) (build_windows.ps1 -Region $Region)"
}
$euText = "Europe, ULES00841, version 1.03 (the disc or the PSN image)"
$usText = "USA, ULUS10277, version 1.02 (the disc or the PSN image), or Korea, ULKS46155, version 2.00"
if ($Region -eq "US") { $releaseText = $usText; $saveFolder = "ULUS10277 or ULKS46155" }
elseif ($Region -eq "EU") { $releaseText = $euText; $saveFolder = "ULES00841" }
else { $releaseText = "$euText, $usText"; $saveFolder = "ULES00841, ULUS10277 or ULKS46155" }
$exeTime = (Get-Item $exe).LastWriteTime
# Older than the last commit that changed what goes into it (the host, the
# recompiler patches, the build script): rebuild first. Scripts and docs don't count.
$commitTime = [DateTime]::Parse((git -C "$Root" log -1 --format=%cI -- recomp/host recomp/patches recomp/windows/build_windows.ps1 recomp/README_PORTABLE.txt))
if ($exeTime -lt $commitTime) { throw "AljibaXC.exe ($exeTime) is older than the last commit that changed the program ($commitTime): rebuild before packing" }
# The AOT build has the game code compiled in (hundreds of MB); without it the
# game runs in the interpreter only, too slow to release.
$mb = [math]::Round((Get-Item $exe).Length / 1MB)
if ($mb -lt 40) { throw "AljibaXC.exe is only $mb MB: not an AOT build (build_windows.ps1 -Aot)" }
$notes = Join-Path $Root "docs\releases\v$version.md"
if (-not (Test-Path $notes)) { throw "no release notes: $notes" }
$tag = git -C "$Root" tag --points-at HEAD
if ($tag -notcontains "v$version") { Write-Host "note: HEAD is not tagged v$version yet (tag it when you publish: git tag v$version)" -ForegroundColor Yellow }
Write-Host "version $version, AljibaXC.exe $mb MB"

Step "staging"
$name = if ($Region -eq "All") { "AljibaXC-$version-windows-x64" } else { "AljibaXC-$version-$Region-windows-x64" }
$stageRoot = Join-Path $Out "stage"
$stage = Join-Path $stageRoot $name
if (Test-Path $stageRoot) { Remove-Item -Recurse -Force $stageRoot }
New-Item -ItemType Directory -Force $stage, (Join-Path $stage "game"), (Join-Path $stage "saves"), (Join-Path $stage "textures"), (Join-Path $stage "licenses\third-party") | Out-Null
Copy-Item $exe $stage
Get-ChildItem (Join-Path $dist "*.dll") | Copy-Item -Destination $stage
Get-ChildItem (Join-Path $stage "*.dll") | ForEach-Object { Remove-VcpkgBuildPath $_.FullName }
Copy-Item (Join-Path $dist "README.txt") $stage
Copy-Item (Join-Path $Root "recomplauncher.json") $stage          # for RecompLauncher
Set-Content -Path (Join-Path $stage "game\PUT YOUR ISO HERE.txt") -Value "Put your disc image (.iso) of Castlevania: The Dracula X Chronicles ($releaseText) in this folder. Any file name works."
Set-Content -Path (Join-Path $stage "textures\PUT TEXTURE PACKS HERE.txt") -Value 'Put an HD texture pack (PPSSPP format) here, in a folder named after your disc ID: ULES00841 (Europe), ULUS10277 (USA) or ULKS46155 (Korea), with the pack''s textures.ini directly inside it. OPTIONS > EXTRA > TEXTURE PACK turns it on or off.'
Set-Content -Path (Join-Path $stage "saves\SAVES GO HERE.txt") -Value "Your saves are kept here (PSP\SAVEDATA\$saveFolder). Saves from a real PSP can be copied in."
Copy-Item (Join-Path $Root "LICENSE") (Join-Path $stage "LICENSE.txt")
Copy-Item (Join-Path $Root "CREDITS.md") (Join-Path $stage "licenses\CREDITS.md")
Copy-Item (Join-Path $Root "licenses\*") (Join-Path $stage "licenses")
# The licenses of what vcpkg built into the DLLs (SDL3, FFmpeg, the Vulkan loader...).
$share = Join-Path $build "vcpkg_installed\x64-windows\share"
$n3 = 0
if (Test-Path $share) {
    foreach ($d in Get-ChildItem $share -Directory) {
        $c = Join-Path $d.FullName "copyright"
        if (Test-Path $c) { Copy-Item $c (Join-Path $stage "licenses\third-party\$($d.Name).txt"); $n3++ }
    }
}
if (-not $n3) { throw "no third-party licenses found in $share" }
$src = Get-AljibaXCSourceUrl $Root $version
$sourceText = @(
    "AljibaXC - a recompilation of Castlevania: The Dracula X Chronicles, version $version",
    "",
    "Source code of this release (GNU GPL v3; the project is GPL v2 or later, PPSSPP's KIRK code in it GPL v3 or later): $src",
    "Commit: $(git -C "$Root" rev-parse HEAD)",
    "",
    "FFmpeg (avcodec-*.dll, avutil-*.dll) is used under the LGPL 2.1 or later",
    "(licenses\third-party\ffmpeg.txt); its source is at https://ffmpeg.org/ and the",
    "build recipe in vcpkg (https://github.com/microsoft/vcpkg, ports/ffmpeg).",
    "You may replace those DLLs with your own build of the same FFmpeg version.",
    "",
    "This package contains no game data. It contains the game's program code",
    "recompiled to run natively; the game itself runs from your own disc image."
)
[IO.File]::WriteAllLines((Join-Path $stage "SOURCE.txt"), [string[]]$sourceText)
$checked = Assert-NoGameData $stage
Write-Host "$checked files staged and checked"

Step "packing"
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$zip = Join-Path $Out "$name.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
[System.IO.Compression.ZipFile]::CreateFromDirectory($stage, $zip, [System.IO.Compression.CompressionLevel]::Optimal, $true)
# Unpack it again and check what a player will get.
$again = Join-Path $stageRoot "unpacked"
[System.IO.Compression.ZipFile]::ExtractToDirectory($zip, $again)
$checked2 = Assert-NoGameData (Join-Path $again $name)
if ($checked2 -ne $checked) { throw "the zip holds $checked2 files, the staging folder $checked" }
Remove-Item -Recurse -Force $stageRoot
Copy-Item $notes (Join-Path $Out "release-notes.md") -Force

Step "checksums"
$sums = Write-Checksums $Out @($zip)
$zmb = [math]::Round((Get-Item $zip).Length / 1MB)
Write-Host "`nRelease: $zip ($zmb MB)`n         $sums" -ForegroundColor Green
Copy-AljibaXCTestBuild $Root "windows" $zip                       # ALJIBAXC_BUILDS_DIR\windows (when set)
