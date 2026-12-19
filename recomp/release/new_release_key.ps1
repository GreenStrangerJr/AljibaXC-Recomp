# SPDX-License-Identifier: GPL-2.0-or-later
<#
.SYNOPSIS
  Makes the Android release key once: the key every published APK is signed
  with. Android installs an update only over an APK signed with the same key,
  so keep this file and its password safe and backed up, outside the project,
  and never commit or share them. Losing the key means players must uninstall
  (and lose the app's data) to install a later release.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File recomp\release\new_release_key.ps1

.NOTES
  Default location: %USERPROFILE%\.aljibaxc-release\aljibaxc-release.keystore (alias
  aljibaxc-release, RSA 4096, valid for 30 years). build_android.ps1 -Release finds
  it there, or where ALJIBAXC_RELEASE_KEYSTORE points. Uses Android Studio's JDK.
#>
param(
    [string]$Keystore = "",
    [string]$Name = "AljibaXC",  # the certificate's name (CN), shown by apksigner
    [string]$Java = ""                               # a JDK's bin folder (default: Android Studio's own)
)
$ErrorActionPreference = "Stop"
if (-not $Keystore) { $Keystore = Join-Path $env:USERPROFILE ".aljibaxc-release\aljibaxc-release.keystore" }
if (Test-Path $Keystore) { throw "$Keystore exists already: keep using it (a new key cannot update APKs signed with the old one)" }
if (-not $Java) {
    foreach ($c in @("$env:ProgramFiles\Android\Android Studio\jbr\bin", "$env:ProgramFiles\Android\Android Studio\jre\bin")) {
        if (Test-Path (Join-Path $c "keytool.exe")) { $Java = $c; break }
    }
}
$keytool = if ($Java) { Join-Path $Java "keytool.exe" } else { "keytool" }
if (-not (Get-Command $keytool -ErrorAction SilentlyContinue)) { throw "keytool not found: pass -Java with a JDK's bin folder" }

$a = Read-Host "New password for the release key (12+ characters)" -AsSecureString
$b = Read-Host "The same password again" -AsSecureString
$pa = [Runtime.InteropServices.Marshal]::PtrToStringAuto([Runtime.InteropServices.Marshal]::SecureStringToBSTR($a))
$pb = [Runtime.InteropServices.Marshal]::PtrToStringAuto([Runtime.InteropServices.Marshal]::SecureStringToBSTR($b))
if ($pa -ne $pb) { throw "the passwords differ" }
if ($pa.Length -lt 12) { throw "use at least 12 characters" }

New-Item -ItemType Directory -Force (Split-Path -Parent $Keystore) | Out-Null
$env:ALJIBAXC_KS_PASS = $pa
try {
    & $keytool -genkeypair -keystore $Keystore -storetype PKCS12 -alias aljibaxc-release -keyalg RSA -keysize 4096 -validity 10950 `
        -dname "CN=$Name" -storepass:env ALJIBAXC_KS_PASS -keypass:env ALJIBAXC_KS_PASS
    if ($LASTEXITCODE) { throw "keytool failed (exit code $LASTEXITCODE)" }
} finally { Remove-Item env:ALJIBAXC_KS_PASS -ErrorAction SilentlyContinue }
Write-Host "`nRelease key: $Keystore" -ForegroundColor Green
Write-Host "Back up this file and its password now (e.g. a password manager and an offline copy)."
Write-Host "Never commit it or share it."
