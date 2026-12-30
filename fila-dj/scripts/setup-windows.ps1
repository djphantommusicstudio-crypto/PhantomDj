<#
.SYNOPSIS
  PHANTOM DJ — Windows 10/11 x64 Development Environment Setup & Verification.
.DESCRIPTION
  Verifies MSVC 2022 x64, CMake, Ninja, Qt 6.8 (msvc2022_64), vcpkg, and Inno Setup 6,
  and installs native Windows x64 dependencies (OpenSSL 3, SQLite3, FFmpeg) from vcpkg.json.
.EXAMPLE
  $env:QT6_WIN_DIR = "C:\Qt\6.8.3\msvc2022_64"
  $env:VCPKG_ROOT  = "C:\vcpkg"
  pwsh -File scripts\setup-windows.ps1
#>

[CmdletBinding()]
param(
  [string]$QtDir = $env:QT6_WIN_DIR,
  [string]$VcpkgRoot = $env:VCPKG_ROOT,
  [string]$InnoSetup = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
  [switch]$SkipVcpkgInstall
)

$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path

Write-Host "=== PHANTOM Windows x64 Toolchain Preflight ===" -ForegroundColor Cyan
if (-not [Environment]::Is64BitOperatingSystem) {
  throw "64-bit Windows 10/11 (x64) is required."
}

$missing = @()
foreach ($tool in @("cl", "cmake", "ninja")) {
  if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
    $missing += $tool
  }
}
if ($missing.Count -gt 0) {
  throw "Missing build tools in PATH: $($missing -join ', '). Launch from 'x64 Native Tools Command Prompt for VS 2022'."
}

if (-not $QtDir -or -not (Test-Path (Join-Path $QtDir "bin\windeployqt.exe"))) {
  throw "Qt 6.8 MSVC x64 kit not found. Set QT6_WIN_DIR (e.g. C:\Qt\6.8.3\msvc2022_64) with Quick, Multimedia, and Network modules."
}

Write-Host "  [OK] MSVC cl.exe  : $((Get-Command cl).Source)" -ForegroundColor Green
Write-Host "  [OK] CMake        : $((& cmake --version | Select-Object -First 1))" -ForegroundColor Green
Write-Host "  [OK] Ninja        : $((& ninja --version))" -ForegroundColor Green
Write-Host "  [OK] Qt 6.8 kit   : $QtDir" -ForegroundColor Green

if (Test-Path $InnoSetup) {
  Write-Host "  [OK] Inno Setup 6 : $InnoSetup" -ForegroundColor Green
} else {
  Write-Warning "Inno Setup 6 not found at '$InnoSetup'. Portable ZIP will build, but PHANTOM-Setup-x64.exe requires Inno Setup 6."
}

if (-not $SkipVcpkgInstall) {
  if (-not $VcpkgRoot -or -not (Test-Path (Join-Path $VcpkgRoot "vcpkg.exe"))) {
    throw "vcpkg not found. Set VCPKG_ROOT (e.g. C:\vcpkg) and bootstrap it via bootstrap-vcpkg.bat."
  }
  Write-Host "=== Installing Native x64 Dependencies via vcpkg.json ===" -ForegroundColor Cyan
  Push-Location $Root
  try {
    & (Join-Path $VcpkgRoot "vcpkg.exe") install --triplet x64-windows --x-install-root (Join-Path $Root "build\vcpkg_installed")
    if ($LASTEXITCODE -ne 0) { throw "vcpkg manifest install failed." }
  } finally {
    Pop-Location
  }
  Write-Host "  [OK] vcpkg x64-windows dependencies installed." -ForegroundColor Green
}

Write-Host "Windows x64 environment is ready. Next step: pwsh -File scripts\build-windows.ps1" -ForegroundColor Green
