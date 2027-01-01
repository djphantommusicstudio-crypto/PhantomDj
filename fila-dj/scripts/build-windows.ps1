<#
.SYNOPSIS
  PHANTOM DJ — Configure & Build Native Windows x64 Application (MSVC 2022 + Ninja + Qt 6.8).
.EXAMPLE
  pwsh -File scripts\build-windows.ps1 -Config Release
#>

[CmdletBinding()]
param(
  [ValidateSet("Release", "RelWithDebInfo", "Debug")]
  [string]$Config = "Release",
  [string]$QtDir = $env:QT6_WIN_DIR,
  [string]$VcpkgRoot = $env:VCPKG_ROOT,
  [int]$BuildNumber = 0,
  [string]$SourceCommit = $env:PHANTOM_SOURCE_COMMIT,
  [switch]$Clean
)

$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$BuildDir = Join-Path $Root "build\native_app_windows_x64"

if (-not $QtDir -or -not (Test-Path (Join-Path $QtDir "lib\cmake\Qt6"))) {
  throw "Set -QtDir or QT6_WIN_DIR to Qt 6.8.x msvc2022_64."
}

if ($Clean -and (Test-Path $BuildDir)) {
  Remove-Item -Recurse -Force $BuildDir
}

if ($BuildNumber -le 0) {
  if ($env:PHANTOM_BUILD_NUMBER -and ($env:PHANTOM_BUILD_NUMBER -match '^[1-9][0-9]*$')) {
    $BuildNumber = [int]$env:PHANTOM_BUILD_NUMBER
  } elseif ($env:GITHUB_RUN_NUMBER -and ($env:GITHUB_RUN_NUMBER -match '^[0-9]+$')) {
    $BuildNumber = 109 + [int]$env:GITHUB_RUN_NUMBER
  } else {
    $BuildNumber = 109
  }
}
if (-not $SourceCommit) { $SourceCommit = $env:GITHUB_SHA }
if (-not $SourceCommit -and (Get-Command git -ErrorAction SilentlyContinue)) {
  $SourceCommit = (& git -C $Root rev-parse HEAD 2>$null)
  if ($LASTEXITCODE -ne 0) { $SourceCommit = $null }
}
if (-not $SourceCommit) { $SourceCommit = "unknown" }
$SourceCommit = $SourceCommit.Trim().ToLowerInvariant()

$VcpkgInstalledLocal = Join-Path $Root "build\vcpkg_installed\x64-windows"
$VcpkgInstalledGlobal = if ($VcpkgRoot) { Join-Path $VcpkgRoot "installed\x64-windows" } else { "" }
$VcpkgInstalled = if (Test-Path $VcpkgInstalledLocal) { $VcpkgInstalledLocal } elseif ($VcpkgInstalledGlobal -and (Test-Path $VcpkgInstalledGlobal)) { $VcpkgInstalledGlobal } else { "" }

$PrefixPath = if ($VcpkgInstalled) { "$QtDir;$VcpkgInstalled" } else { $QtDir }
$ToolchainArgs = @()
if ($VcpkgRoot -and (Test-Path (Join-Path $VcpkgRoot "scripts\buildsystems\vcpkg.cmake"))) {
  $ToolchainArgs += "-DCMAKE_TOOLCHAIN_FILE=$VcpkgRoot\scripts\buildsystems\vcpkg.cmake"
  $ToolchainArgs += "-DVCPKG_TARGET_TRIPLET=x64-windows"
  if (Test-Path $VcpkgInstalledLocal) {
    $ToolchainArgs += "-DVCPKG_INSTALLED_DIR=$(Join-Path $Root 'build\vcpkg_installed')"
  }
}

Write-Host "=== Configuring PHANTOM ($Config, Windows x64, Build $BuildNumber, MSVC + Ninja) ===" -ForegroundColor Cyan
& cmake -S (Join-Path $Root "native_app") -B $BuildDir -G Ninja `
  "-DCMAKE_BUILD_TYPE=$Config" `
  "-DCMAKE_PREFIX_PATH=$PrefixPath" `
  -DDJFILA_LIBAV=ON `
  "-DPHANTOM_BUILD_NUMBER=$BuildNumber" `
  "-DPHANTOM_SOURCE_COMMIT=$SourceCommit" `
  @ToolchainArgs
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }

Write-Host "=== Building PHANTOM.exe & Native Test Suites ===" -ForegroundColor Cyan
& cmake --build $BuildDir --parallel
if ($LASTEXITCODE -ne 0) { throw "CMake build failed." }

$ExePath = Join-Path $BuildDir "PHANTOM.exe"
if (-not (Test-Path $ExePath)) { throw "Expected executable missing: $ExePath" }

Write-Host "Build succeeded: $ExePath" -ForegroundColor Green
