# SPDX-License-Identifier: GPL-2.0-or-later
# Shared by the release scripts (recomp\windows\release_windows.ps1 and
# recomp\android\build_android.ps1 -Release): the version, the check that a
# package holds no game data and nothing of the build machine, checksums, and
# the copy for testing on devices (ALJIBAXC_BUILDS_DIR).
# Dot-source it: . (Join-Path $Root "recomp\release\release_common.ps1")

Add-Type -TypeDefinition @"
using System;
using System.IO;
public static class AljibaXCReleaseScan {
    // Index of the first needle found in the file, or -1. Streams the file in
    // blocks that overlap by the longest needle, so large executables are fine.
    public static int FindAny(string path, byte[][] needles) {
        int longest = 1;
        foreach (byte[] n in needles) if (n.Length > longest) longest = n.Length;
        byte[] buf = new byte[(4 << 20) + longest];
        using (FileStream f = File.OpenRead(path)) {
            int kept = 0;
            while (true) {
                int got = f.Read(buf, kept, buf.Length - kept);
                int len = kept + got;
                for (int k = 0; k < needles.Length; k++) {
                    byte[] n = needles[k];
                    if (n.Length == 0 || n.Length > len) continue;
                    byte first = n[0];
                    for (int i = 0; i + n.Length <= len; i++) {
                        if (buf[i] != first) continue;
                        int j = 1;
                        while (j < n.Length && buf[i + j] == n[j]) j++;
                        if (j == n.Length) return k;
                    }
                }
                if (got == 0) return -1;
                kept = Math.Min(longest - 1, len);
                Buffer.BlockCopy(buf, len - kept, buf, 0, kept);
            }
        }
    }
    public static byte[] Head(string path, int count) {
        using (FileStream f = File.OpenRead(path)) {
            byte[] b = new byte[(int)Math.Min((long)count, f.Length)];
            int o = 0;
            while (o < b.Length) { int r = f.Read(b, o, b.Length - o); if (r <= 0) break; o += r; }
            return b;
        }
    }
}
"@

function Get-AljibaXCVersion([string]$Root) {
    $v = (Get-Content (Join-Path $Root "VERSION") -TotalCount 1).Trim()
    if ($v -notmatch '^\d+\.\d+\.\d+$' -and $v -notmatch '^\d+\.\d{2}$') { throw "VERSION must be MAJOR.MINOR.PATCH (0.10.1) or MAJOR.NN (1.00, 1.01, ...), not '$v'" }
    return $v
}

# Android's versionCode: 0.1.0 -> 1000, 1.2.3 -> 1002003; MAJOR.NN counts as
# MAJOR.NN.0 (1.00 -> 1000000, 1.01 -> 1001000), so it always goes up.
function Get-AljibaXCVersionCode([string]$Version) {
    $p = $Version.Split('.')
    $patch = if ($p.Count -gt 2) { [int]$p[2] } else { 0 }
    return [int]$p[0] * 1000000 + [int]$p[1] * 1000 + $patch
}

# A release is built from a clean checkout, so its source is exactly the tagged commit.
function Assert-CleanCheckout([string]$Root) {
    $dirty = git -C "$Root" status --porcelain --untracked-files=no
    if ($dirty) { throw "the checkout has uncommitted changes; a release is built from committed source only:`n$($dirty -join "`n")" }
}

# Text that must never be in a release: the build machine's user folder and
# account, and the git identity. Searched as ASCII/UTF-8 and as UTF-16 (Windows).
function Get-PrivateNeedles() {
    $texts = New-Object System.Collections.Generic.List[string]
    if ($env:USERNAME) {
        $texts.Add("\Users\$($env:USERNAME)\"); $texts.Add("/Users/$($env:USERNAME)/")
        $texts.Add("\Users\$($env:USERNAME.ToLower())\"); $texts.Add("\USERS\$($env:USERNAME.ToUpper())\")
    }
    if ($env:USERPROFILE) { $texts.Add($env:USERPROFILE) }
    # This project's folder, in both spellings.
    $project = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path.TrimEnd('\')
    $texts.Add($project); $texts.Add($project.Replace('\', '/'))
    $mail = git config user.email 2>$null
    if ($mail) { $texts.Add($mail.Trim()) }
    $needles = New-Object System.Collections.Generic.List[object]
    $labels = New-Object System.Collections.Generic.List[string]
    foreach ($t in ($texts | Select-Object -Unique)) {
        $needles.Add([System.Text.Encoding]::UTF8.GetBytes($t)); $labels.Add("'$t'")
        $needles.Add([System.Text.Encoding]::Unicode.GetBytes($t)); $labels.Add("'$t' (UTF-16)")
    }
    return @{ Needles = [byte[][]]$needles.ToArray(); Labels = $labels.ToArray() }
}

# A path with a drive letter inside a program or library. Not counted: the Windows
# folder, web addresses, the neutral text below (-libpath:/build//...), and the build folder in Microsoft's own runtime DLLs (D:\a\_work\...).
$script:LocalPathPattern = [regex]'(?<=[A-Za-z]):(?:/(?!/)|\\+)(?![Ww][Ii][Nn][Dd][Oo][Ww][Ss][\\/]|a[\\/]+_work[\\/]|build//)[A-Za-z0-9_. ()-]{2,}[\\/]+[A-Za-z0-9_. ()-]{2,}'
$script:Latin1 = [Text.Encoding]::GetEncoding(28591)                # one byte, one character, both ways

# vcpkg's libraries keep the folder they were built in (source names in messages,
# FFmpeg's configure line, the name of the PDB): everything before "vcpkg" in such a
# path becomes neutral text of the same length, so nothing in the file moves.
function Remove-VcpkgBuildPath([string]$File) {
    $text = $script:Latin1.GetString([IO.File]::ReadAllBytes($File))
    $new = [regex]::Replace($text, '[A-Za-z]:[\\/][^\x00-\x1f:"''<>|?*]{0,200}?(?=(?<=[\\/])vcpkg(_installed)?[\\/])', {
        param($m) ("/build" + "/" * $m.Length).Substring(0, $m.Length)
    })
    # The same as UTF-16 (FFmpeg's assertion messages on Windows).
    $new = [regex]::Replace($new, '[A-Za-z]\x00:\x00[\\/]\x00(?:[^\x00-\x1f:"''<>|?*]\x00){0,200}?(?=(?<=[\\/]\x00)v\x00c\x00p\x00k\x00g\x00)', {
        param($m) $n = $m.Length / 2; (("/build" + "/" * $n).Substring(0, $n).ToCharArray() -join "`0") + "`0"
    })
    if ($new -cne $text) { [IO.File]::WriteAllBytes($File, $script:Latin1.GetBytes($new)) }
}

# True when a program or library names a local folder, as text or UTF-16.
function Test-LocalPath([string]$File) {
    $text = $script:Latin1.GetString([IO.File]::ReadAllBytes($File))
    if ($script:LocalPathPattern.IsMatch($text)) { return $true }
    return [regex]::IsMatch($text, '(?<=[A-Za-z]\x00):\x00(?:/\x00(?!/)|(?:\\\x00)+)(?!(?i:w\x00i\x00n\x00d\x00o\x00w\x00s\x00)[\\/])(?:[A-Za-z0-9_. ()-]\x00){2,}(?:[\\/]\x00)+(?:[A-Za-z0-9_. ()-]\x00){2,}')
}

# Refuses a folder (an unpacked package) holding anything named or shaped like
# game data, or anything of the build machine. Returns the number of files checked.
function Assert-NoGameData([string]$Dir) {
    $badNames = '(?i)(^|[\\/])(EBOOT[^\\/]*|BOOT\.BIN|DATA\.BIN|PARAM\.SFO|[^\\/]*\.(iso|cso|pbp|prx|elf|bin|sfo|res|pmf|at3|umd))$|(?i)(^|[\\/])(SAVEDATA|ULES00841|ULUS10277|memstick|ms0|PSP_GAME|USRDIR|captures)([\\/]|$)|(?i)(^|[\\/])(settings\.ini|aljibaxc\.log)$'
    $private = Get-PrivateNeedles
    $files = @(Get-ChildItem -LiteralPath $Dir -Recurse -File -Force)
    $problems = New-Object System.Collections.Generic.List[string]
    foreach ($f in $files) {
        $rel = $f.FullName.Substring($Dir.Length).TrimStart('\', '/')
        if ($rel -match $badNames) { $problems.Add("$rel`: named like game data or player files"); continue }
        $h = [AljibaXCReleaseScan]::Head($f.FullName, 0x8006)
        $ascii = [System.Text.Encoding]::ASCII
        if ($h.Length -ge 20 -and $h[0] -eq 0x7F -and $h[1] -eq 0x45 -and $h[2] -eq 0x4C -and $h[3] -eq 0x46 -and $h[18] -eq 8 -and $h[19] -eq 0) {
            $problems.Add("$rel`: a MIPS ELF (a PSP executable)"); continue
        }
        if ($h.Length -ge 4) {
            $m = $ascii.GetString($h, 0, 4)
            if ($m -eq "`0PBP" -or $m -eq "~PSP" -or $m -eq "`0PSF" -or $m -eq "CISO" -or $m -eq "PSAR") { $problems.Add("$rel`: a PSP file ($m)"); continue }
        }
        if ($h.Length -ge 0x8006 -and $ascii.GetString($h, 0x8001, 5) -eq "CD001") { $problems.Add("$rel`: a disc image (ISO 9660)"); continue }
        if ($private.Needles.Length) {
            $k = [AljibaXCReleaseScan]::FindAny($f.FullName, $private.Needles)
            if ($k -ge 0) { $problems.Add("$rel`: contains $($private.Labels[$k]) (the build machine's folders or account)"); continue }
        }
        if ($f.Extension -in ".exe", ".dll", ".so" -and (Test-LocalPath $f.FullName)) { $problems.Add("$rel`: names a local folder (X:\...)") }
    }
    if ($problems.Count) { throw "the package was refused:`n  " + ($problems -join "`n  ") }
    return $files.Count
}

# SHA256SUMS.txt in $Dir: the given files' lines are added or replaced, the
# others' kept (the Windows and Android scripts share one file).
function Write-Checksums([string]$Dir, [string[]]$Files) {
    $out = Join-Path $Dir "SHA256SUMS.txt"
    $entries = [ordered]@{}
    if (Test-Path $out) {
        foreach ($l in Get-Content $out) { if ($l -match '^([0-9a-f]{64})  (.+)$') { $entries[$matches[2]] = $matches[1] } }
    }
    foreach ($f in $Files) { $entries[(Split-Path -Leaf $f)] = (Get-FileHash -Algorithm SHA256 -LiteralPath $f).Hash.ToLower() }
    $lines = foreach ($k in $entries.Keys) { if (Test-Path (Join-Path $Dir $k)) { "$($entries[$k])  $k" } }
    [IO.File]::WriteAllLines($out, [string[]]$lines)
    $lines | ForEach-Object { Write-Host "  $_" }
    return $out
}

# A copy for testing on devices, when ALJIBAXC_BUILDS_DIR names the folder that holds
# android\, linux\ and windows\ (docs\RELEASING.md, "Testing before pushing"):
# <Platform>\<name>-<commit><extension> ("-dirty" after the commit when the
# checkout has uncommitted changes) and its .sha256, in sha256sum's format.
# Without ALJIBAXC_BUILDS_DIR nothing happens.
function Copy-AljibaXCTestBuild([string]$Root, [string]$Platform, [string]$File) {
    $dir = $env:ALJIBAXC_BUILDS_DIR
    if (-not $dir) { return }
    $target = Join-Path $dir $Platform
    if (-not (Test-Path -LiteralPath $target -PathType Container)) { throw "ALJIBAXC_BUILDS_DIR is $dir, which has no $Platform folder" }
    $rev = (git -C "$Root" rev-parse --short=7 HEAD).Trim()
    if (git -C "$Root" status --porcelain --untracked-files=no) { $rev += "-dirty" }
    $leaf = [IO.Path]::GetFileNameWithoutExtension($File) + "-$rev" + [IO.Path]::GetExtension($File)
    $copy = Join-Path $target $leaf
    Copy-Item -LiteralPath $File -Destination $copy -Force
    $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $copy).Hash.ToLower()
    [IO.File]::WriteAllText("$copy.sha256", "$hash  $leaf`n")
    Write-Host "For testing: $copy (and .sha256)" -ForegroundColor Green
}

# The source of a release (GPL): the repository at the version's tag.
function Get-AljibaXCSourceUrl([string]$Root, [string]$Version) {
    $url = (git -C "$Root" remote get-url origin 2>$null)
    if (-not $url) { return "" }
    $url = $url.Trim() -replace '^git@github\.com:', 'https://github.com/' -replace '\.git$', ''
    return "$url/tree/v$Version"
}
