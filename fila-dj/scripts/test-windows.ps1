<#
.SYNOPSIS
  PHANTOM DJ — Run Native Windows x64 Automated Regression & Signal Tests.
.EXAMPLE
  pwsh -File scripts\test-windows.ps1
#>

[CmdletBinding()]
param(
  [string]$QtDir = $env:QT6_WIN_DIR,
  [string]$VcpkgRoot = $env:VCPKG_ROOT
)

$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$BuildDir = Join-Path $Root "build\native_app_windows_x64"

if (-not (Test-Path (Join-Path $BuildDir "PHANTOM.exe"))) {
  throw "Build not found at $BuildDir. Run scripts\build-windows.ps1 first."
}

$VcpkgBinLocal = Join-Path $Root "build\vcpkg_installed\x64-windows\bin"
$VcpkgBinGlobal = if ($VcpkgRoot) { Join-Path $VcpkgRoot "installed\x64-windows\bin" } else { "" }
$ExtraPath = @()
if ($QtDir -and (Test-Path (Join-Path $QtDir "bin"))) { $ExtraPath += (Join-Path $QtDir "bin") }
if (Test-Path $VcpkgBinLocal) { $ExtraPath += $VcpkgBinLocal }
elseif ($VcpkgBinGlobal -and (Test-Path $VcpkgBinGlobal)) { $ExtraPath += $VcpkgBinGlobal }

$SavedPath = $env:PATH
try {
  if ($ExtraPath.Count -gt 0) {
    $env:PATH = ($ExtraPath -join ";") + ";" + $env:PATH
  }
  $env:QT_QPA_PLATFORM = "offscreen"
  $env:QT_QUICK_BACKEND = "software"

  Write-Host "=== 1. C++20 Audio, DSP, MIDI, Smart Engine & Crypto Suite ===" -ForegroundColor Cyan
  & (Join-Path $BuildDir "native_core\djfila_audio_tests.exe")
  if ($LASTEXITCODE -ne 0) { throw "djfila_audio_tests.exe failed." }

  Write-Host "=== 2. Qt 6.8 Integration, Phantom Link & Media Decode Suites ===" -ForegroundColor Cyan
  & ctest --test-dir $BuildDir -R "djfila_qt_integration|djfila_phantom_link|djfila_media" --output-on-failure
  $CTestExit = $LASTEXITCODE
  $QtResult = Join-Path $BuildDir "qt-integration-results.txt"
  if (Test-Path $QtResult) { Get-Content $QtResult }
  if ($CTestExit -ne 0) { throw "Native Qt/Phantom Link/Media tests failed." }

  Write-Host "=== 3. Native PHANTOM.exe Headless Startup Check ===" -ForegroundColor Cyan
  # PHANTOM.exe is a Windows GUI executable: direct invocation can return
  # before the program exits. Wait for the real process, with a bounded timeout.
  $startup = Start-Process -FilePath (Join-Path $BuildDir "PHANTOM.exe") `
    -ArgumentList "--check-startup" -WorkingDirectory $BuildDir -PassThru
  try {
    if (-not $startup.WaitForExit(120000)) {
      $startup.Kill()
      $startup.WaitForExit()
      throw "PHANTOM.exe --check-startup exceeded 120 seconds."
    }
    if ($startup.ExitCode -ne 0) {
      throw "PHANTOM.exe --check-startup failed with exit code $($startup.ExitCode)."
    }
  } finally {
    $startup.Dispose()
  }
} finally {
  $env:PATH = $SavedPath
  Remove-Item Env:\QT_QPA_PLATFORM,Env:\QT_QUICK_BACKEND -ErrorAction SilentlyContinue
}

Write-Host "ALL WINDOWS x64 AUTOMATED TESTS PASSED." -ForegroundColor Green
