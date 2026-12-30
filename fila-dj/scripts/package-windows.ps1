<#
.SYNOPSIS
  PHANTOM DJ — Package Standalone Windows x64 Portable ZIP & Offline Installer.
.DESCRIPTION
  Runs windeployqt --release --compiler-runtime, bundles OpenSSL/SQLite/FFmpeg DLLs,
  verifies clean-PATH startup with zero dev tools, creates dist\PHANTOM-Portable-x64.zip
  and dist\PHANTOM-Setup-x64.exe (via Inno Setup 6), and writes SHA-256 + version metadata.
#>

[CmdletBinding()]
param(
  [string]$QtDir = $env:QT6_WIN_DIR,
  [string]$VcpkgRoot = $env:VCPKG_ROOT,
  [string]$InnoSetup = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
)

$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$BuildDir = Join-Path $Root "build\native_app_windows_x64"
$StageDir = Join-Path $Root "build\windows-stage\PHANTOM"
$DistDir = Join-Path $Root "dist"
$ExePath = Join-Path $BuildDir "PHANTOM.exe"

if (-not (Test-Path $ExePath)) { throw "PHANTOM.exe missing. Run scripts\build-windows.ps1 first." }
if (-not $QtDir -or -not (Test-Path (Join-Path $QtDir "bin\windeployqt.exe"))) {
  throw "Set -QtDir or QT6_WIN_DIR to Qt 6.8.x msvc2022_64."
}

Write-Host "=== 1. Deploying Qt Runtime & Native DLLs into $StageDir ===" -ForegroundColor Cyan
if (Test-Path $StageDir) { Remove-Item -Recurse -Force $StageDir }
New-Item -ItemType Directory -Path $StageDir -Force | Out-Null
Copy-Item $ExePath (Join-Path $StageDir "PHANTOM.exe")
Copy-Item (Join-Path $Root "docs\THIRD_PARTY_LICENSES.txt") (Join-Path $StageDir "THIRD_PARTY_LICENSES.txt")

& (Join-Path $QtDir "bin\windeployqt.exe") `
  --release `
  --compiler-runtime `
  --qmldir (Join-Path $Root "native_app\qml") `
  (Join-Path $StageDir "PHANTOM.exe")
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed." }

$VcpkgBinLocal = Join-Path $Root "build\vcpkg_installed\x64-windows\bin"
$VcpkgBinGlobal = if ($VcpkgRoot) { Join-Path $VcpkgRoot "installed\x64-windows\bin" } else { "" }
$DllSource = if (Test-Path $VcpkgBinLocal) { $VcpkgBinLocal } elseif ($VcpkgBinGlobal -and (Test-Path $VcpkgBinGlobal)) { $VcpkgBinGlobal } else { "" }
if ($DllSource) {
  Get-ChildItem (Join-Path $DllSource "*.dll") | Copy-Item -Destination $StageDir -Force
}

Write-Host "=== 2. Clean-PATH Standalone Verification ===" -ForegroundColor Cyan
$SavedPath = $env:PATH
try {
  $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
  $env:QT_QPA_PLATFORM = "offscreen"
  & (Join-Path $StageDir "PHANTOM.exe") --check-startup
  if ($LASTEXITCODE -ne 0) { throw "Clean-PATH startup check failed (missing runtime DLL!)." }
} finally {
  $env:PATH = $SavedPath
  Remove-Item Env:\QT_QPA_PLATFORM -ErrorAction SilentlyContinue
}

Write-Host "=== 3. Building Portable ZIP & Inno Setup Offline Installer ===" -ForegroundColor Cyan
New-Item -ItemType Directory -Path $DistDir -Force | Out-Null
$PortableZip = Join-Path $DistDir "PHANTOM-Portable-x64.zip"
if (Test-Path $PortableZip) { Remove-Item -Force $PortableZip }
Compress-Archive -Path (Join-Path $StageDir "*") -DestinationPath $PortableZip -CompressionLevel Optimal

$SetupExe = Join-Path $DistDir "PHANTOM-Setup-x64.exe"
if (Test-Path $InnoSetup) {
  & $InnoSetup (Join-Path $Root "scripts\windows\phantom-setup.iss")
  if ($LASTEXITCODE -ne 0) { throw "Inno Setup compilation failed." }
} else {
  Write-Warning "Inno Setup 6 not found at '$InnoSetup' — PHANTOM-Portable-x64.zip created; installer skipped."
}

Write-Host "=== 4. Writing SHA-256 Checksums & Version Metadata ===" -ForegroundColor Cyan
$Artifacts = @()
$HashLines = @()
foreach ($file in @($SetupExe, $PortableZip)) {
  if (Test-Path $file) {
    $h = (Get-FileHash -Algorithm SHA256 $file).Hash.ToLowerInvariant()
    $fi = Get-Item $file
    $HashLines += "$h  dist/$($fi.Name)"
    $Artifacts += [ordered]@{ file = $fi.Name; bytes = $fi.Length; sha256 = $h }
  }
}
$HashLines | Set-Content -Encoding ascii (Join-Path $DistDir "PHANTOM-Windows-x64.sha256")
([ordered]@{
  name = "PHANTOM"
  tagline = "Command the Sound."
  version = "0.7.0"
  build = 109
  platform = "windows-x64"
  builtAtUtc = (Get-Date).ToUniversalTime().ToString("o")
  artifacts = $Artifacts
} | ConvertTo-Json -Depth 4) | Set-Content -Encoding utf8 (Join-Path $DistDir "PHANTOM-Windows-x64.json")

Write-Host "Packaging complete. Artifacts in $DistDir:" -ForegroundColor Green
$HashLines | ForEach-Object { Write-Host "  $_" }
