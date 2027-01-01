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
  [string]$InnoSetup = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
  [int]$BuildNumber = 0,
  [string]$SourceCommit = $env:PHANTOM_SOURCE_COMMIT,
  [switch]$RequireInstaller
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
if ($RequireInstaller -and -not (Test-Path $InnoSetup)) {
  throw "Inno Setup 6 (ISCC.exe) is required (-RequireInstaller) but was not found at '$InnoSetup'."
}

$VersionMatch = [regex]::Match((Get-Content (Join-Path $Root 'native_app\CMakeLists.txt') -Raw), 'project\(djfila_studio VERSION ([0-9.]+)')
if (-not $VersionMatch.Success) { throw "Unable to identify PHANTOM source version from native_app/CMakeLists.txt" }
$Version = $VersionMatch.Groups[1].Value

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
$ShortCommit = if ($SourceCommit.Length -ge 12) { $SourceCommit.Substring(0, 12) } else { $SourceCommit }
$BuildId = "$Version+$BuildNumber.g$ShortCommit"
$RefName = if ($env:GITHUB_REF_NAME) { $env:GITHUB_REF_NAME } elseif (Get-Command git -ErrorAction SilentlyContinue) { (& git -C $Root rev-parse --abbrev-ref HEAD 2>$null) } else { "local" }
$RunId = if ($env:GITHUB_RUN_ID) { $env:GITHUB_RUN_ID } else { "local" }

Write-Host "=== 1. Deploying Qt Runtime & Native DLLs into $StageDir ($BuildId) ===" -ForegroundColor Cyan
if (Test-Path $StageDir) { Remove-Item -Recurse -Force $StageDir }
New-Item -ItemType Directory -Path $StageDir -Force | Out-Null
Copy-Item $ExePath (Join-Path $StageDir "PHANTOM.exe")
Copy-Item (Join-Path $Root "docs\THIRD_PARTY_LICENSES.txt") (Join-Path $StageDir "THIRD_PARTY_LICENSES.txt")

$QmlDir = Join-Path $BuildDir "qml_stage"
if (-not (Test-Path $QmlDir)) { $QmlDir = Join-Path $Root "native_app\qml" }
& (Join-Path $QtDir "bin\windeployqt.exe") `
  --release `
  --compiler-runtime `
  --qmldir $QmlDir `
  (Join-Path $StageDir "PHANTOM.exe")
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed." }

$Offscreen = Join-Path $QtDir "plugins\platforms\qoffscreen.dll"
$StagePlatforms = Join-Path $StageDir "platforms"
if (-not (Test-Path (Join-Path $StagePlatforms "qwindows.dll"))) {
  throw "windeployqt did not deploy qwindows.dll."
}
if (-not (Test-Path $Offscreen)) {
  throw "Qt kit is missing plugins\platforms\qoffscreen.dll."
}
Copy-Item $Offscreen $StagePlatforms -Force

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
  $env:QT_QUICK_BACKEND = "software"
  $startup = Start-Process -FilePath (Join-Path $StageDir "PHANTOM.exe") `
    -ArgumentList "--check-startup" -WorkingDirectory $StageDir -PassThru
  try {
    if (-not $startup.WaitForExit(120000)) {
      $startup.Kill()
      $startup.WaitForExit()
      throw "Clean-PATH startup check exceeded 120 seconds."
    }
    if ($startup.ExitCode -ne 0) {
      throw "Clean-PATH startup check failed (exit code $($startup.ExitCode))."
    }
  } finally {
    $startup.Dispose()
  }
} finally {
  $env:PATH = $SavedPath
  Remove-Item Env:\QT_QPA_PLATFORM,Env:\QT_QUICK_BACKEND -ErrorAction SilentlyContinue
}

Write-Host "=== 3. Building Portable ZIP & Inno Setup Offline Installer ===" -ForegroundColor Cyan
New-Item -ItemType Directory -Path $DistDir -Force | Out-Null
$PortableZip = Join-Path $DistDir "PHANTOM-Portable-x64.zip"
if (Test-Path $PortableZip) { Remove-Item -Force $PortableZip }
Compress-Archive -Path (Join-Path $StageDir "*") -DestinationPath $PortableZip -CompressionLevel Optimal

$SetupExe = Join-Path $DistDir "PHANTOM-Setup-x64.exe"
if (Test-Path $SetupExe) { Remove-Item -Force $SetupExe }
if (Test-Path $InnoSetup) {
  & $InnoSetup `
    "/DMyAppVersion=$Version" `
    "/DMyAppBuild=$BuildNumber" `
    "/DMyAppCommit=$ShortCommit" `
    "/DMyAppBuildId=$BuildId" `
    (Join-Path $Root "scripts\windows\phantom-setup.iss")
  if ($LASTEXITCODE -ne 0) { throw "Inno Setup compilation failed." }
  if (-not (Test-Path $SetupExe)) { throw "Inno Setup succeeded but did not produce $SetupExe." }
} elseif ($RequireInstaller) {
  throw "Inno Setup 6 not found at '$InnoSetup'."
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
    $HashLines += "$h  $($fi.Name)"
    $Artifacts += [ordered]@{ file = $fi.Name; bytes = $fi.Length; sha256 = $h }
  }
}
$HashLines | Set-Content -Encoding ascii (Join-Path $DistDir "PHANTOM-Windows-x64.sha256")
([ordered]@{
  name = "PHANTOM"
  tagline = "Command the Sound."
  platform = "windows-x64"
  version = $Version
  build = $BuildNumber
  buildNumber = $BuildNumber
  buildId = $BuildId
  sourceCommit = $SourceCommit
  shortCommit = $ShortCommit
  refName = $RefName
  runId = $RunId
  installerAppId = "{8D6B2A14-4C9E-4B18-9F52-7B01A5C4D109}"
  automatedTests = "not-run-in-package-script"
  startupVerification = "passed"
  packageAcceptanceChecks = "pending"
  releaseCandidateVerified = $false
  hardwareVerified = $false
  builtAtUtc = (Get-Date).ToUniversalTime().ToString("o")
  artifacts = $Artifacts
} | ConvertTo-Json -Depth 4) | Set-Content -Encoding utf8 (Join-Path $DistDir "PHANTOM-Windows-x64.json")

Write-Host "Packaging complete ($BuildId). Artifacts in ${DistDir}:" -ForegroundColor Green
$HashLines | ForEach-Object { Write-Host "  $_" }
