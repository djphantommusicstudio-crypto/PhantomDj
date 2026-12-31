<#
.SYNOPSIS
  PHANTOM — Reproducible Local Windows 10/11 x64 Native Release Build, Test & Packaging Script.
.DESCRIPTION
  Builds PHANTOM.exe (C++20 Phantom Core + Qt 6.8 QML + OpenSSL 3 + SQLite3 + FFmpeg)
  using MSVC 2022 x64, deploys all Qt/QML/multimedia/WASAPI/runtime DLLs via windeployqt,
  runs native regression tests and a clean-PATH startup verification, and produces:
    - dist\PHANTOM-Portable-x64.zip
    - dist\PHANTOM-Setup-x64.exe (via Inno Setup 6)
    - dist\PHANTOM-Windows-x64.sha256
    - dist\PHANTOM-Windows-x64.json
.EXAMPLE
  # From a "x64 Native Tools Command Prompt for VS 2022" or PowerShell with MSVC x64 loaded:
  $env:QT6_WIN_DIR = "C:\Qt\6.8.3\msvc2022_64"
  $env:VCPKG_ROOT  = "C:\vcpkg"
  pwsh -File scripts\build-windows-x64.ps1
#>

[CmdletBinding()]
param(
  [string]$QtDir = $env:QT6_WIN_DIR,
  [string]$VcpkgRoot = $env:VCPKG_ROOT,
  [string]$InnoSetup = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
  [switch]$SkipTests
)

$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$BuildDir = Join-Path $Root "build\native_app_windows_x64"
$StageDir = Join-Path $Root "build\windows-stage\PHANTOM"
$DistDir = Join-Path $Root "dist"

Write-Host "=== 1. Preflight Toolchain Verification (Windows x64) ===" -ForegroundColor Cyan
if (-not [Environment]::Is64BitOperatingSystem) { throw "Windows x64 host required." }
if (-not $QtDir -or -not (Test-Path (Join-Path $QtDir "bin\windeployqt.exe"))) {
  throw "Set -QtDir or QT6_WIN_DIR to Qt 6.8.x msvc2022_64 (missing bin\windeployqt.exe)."
}
foreach ($tool in @("cl", "cmake", "ninja")) {
  if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
    throw "Required tool '$tool' not found in PATH. Run from VS 2022 x64 Native Tools Prompt."
  }
}

$LocalVcpkgInstalled = Join-Path $Root "build\vcpkg_installed\x64-windows"
$VcpkgInstalled = if ($LocalVcpkgInstalled -and (Test-Path $LocalVcpkgInstalled)) {
  $LocalVcpkgInstalled
} elseif ($VcpkgRoot) {
  Join-Path $VcpkgRoot "installed\x64-windows"
} else { "" }
$ToolchainArgs = @()
if ($VcpkgRoot -and (Test-Path (Join-Path $VcpkgRoot "scripts\buildsystems\vcpkg.cmake"))) {
  $ToolchainFile = Join-Path $VcpkgRoot "scripts\buildsystems\vcpkg.cmake"
  $ToolchainArgs += "-DCMAKE_TOOLCHAIN_FILE=$ToolchainFile"
  $ToolchainArgs += "-DVCPKG_TARGET_TRIPLET=x64-windows"
  $ToolchainArgs += "-DVCPKG_MANIFEST_MODE=ON"
  $ToolchainArgs += "-DVCPKG_MANIFEST_DIR=$Root"
  $ToolchainArgs += "-DVCPKG_INSTALLED_DIR=$(Join-Path $Root "build\vcpkg_installed")"
}

Write-Host "=== 2. Configure & Build Native PHANTOM.exe (MSVC 2022 x64 Release) ===" -ForegroundColor Cyan
$PrefixPath = if ($VcpkgInstalled -and (Test-Path $VcpkgInstalled)) { "$QtDir;$VcpkgInstalled" } else { $QtDir }
& cmake -S (Join-Path $Root "native_app") -B $BuildDir -G Ninja `
  -DCMAKE_BUILD_TYPE=Release `
  "-DCMAKE_PREFIX_PATH=$PrefixPath" `
  -DDJFILA_LIBAV=ON `
  @ToolchainArgs
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }

& cmake --build $BuildDir
if ($LASTEXITCODE -ne 0) { throw "Native Windows build failed." }
# CMake may have created the manifest install directory during configure/build.
# Re-resolve it now, before tests, runtime deployment and ZIP creation.
if (Test-Path $LocalVcpkgInstalled) { $VcpkgInstalled = $LocalVcpkgInstalled }

$ExePath = Join-Path $BuildDir "PHANTOM.exe"
if (-not (Test-Path $ExePath)) { throw "Expected executable not found at $ExePath" }

if (-not $SkipTests) {
  Write-Host "=== 3. Run Native C++20, Qt Integration, Phantom Link & Media Tests ===" -ForegroundColor Cyan
  $env:PATH = "$QtDir\bin;$VcpkgInstalled\bin;$env:PATH"
  & ctest --test-dir $BuildDir -R "djfila_qt_integration|djfila_phantom_link|djfila_media" --output-on-failure
  if ($LASTEXITCODE -ne 0) { throw "Native Qt/Phantom Link/Media tests failed." }
  & (Join-Path $BuildDir "native_core\djfila_audio_tests.exe")
  if ($LASTEXITCODE -ne 0) { throw "Native C++20 audio/crypto suite failed." }
}

Write-Host "=== 4. Deploy Standalone PHANTOM Bundle via windeployqt ===" -ForegroundColor Cyan
if (Test-Path $StageDir) { Remove-Item -Recurse -Force $StageDir }
New-Item -ItemType Directory -Path $StageDir -Force | Out-Null
Copy-Item $ExePath (Join-Path $StageDir "PHANTOM.exe")
Copy-Item (Join-Path $Root "docs\THIRD_PARTY_LICENSES.txt") (Join-Path $StageDir "THIRD_PARTY_LICENSES.txt")

& (Join-Path $QtDir "bin\windeployqt.exe") `
  --release `
  --compiler-runtime `
  --qmldir (Join-Path $BuildDir "qml_stage") `
  (Join-Path $StageDir "PHANTOM.exe")
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed." }

# windeployqt deploys qwindows for the desktop executable, but does not
# automatically deploy the offscreen QPA plugin used by our clean startup
# verification. Keep the real windows plugin and explicitly add this one.
$Offscreen = Join-Path $QtDir "plugins\platforms\qoffscreen.dll"
$StagePlatforms = Join-Path $StageDir "platforms"
if (-not (Test-Path $Offscreen)) {
  throw "Qt kit is missing plugins\platforms\qoffscreen.dll; cannot verify offscreen startup."
}
if (-not (Test-Path (Join-Path $StagePlatforms "qwindows.dll"))) {
  throw "windeployqt did not deploy the normal Windows platform plugin."
}
Copy-Item $Offscreen $StagePlatforms -Force
if (-not (Test-Path (Join-Path $StagePlatforms "qoffscreen.dll"))) {
  throw "Failed to stage qoffscreen.dll for clean startup verification."
}


# Bundle OpenSSL 3, SQLite3 & FFmpeg x64 DLLs from vcpkg/build dir so clean Windows PCs need zero dev tools
if ($VcpkgInstalled -and (Test-Path (Join-Path $VcpkgInstalled "bin"))) {
  Get-ChildItem (Join-Path $VcpkgInstalled "bin\*.dll") | Copy-Item -Destination $StageDir -Force
}

Write-Host "=== 5. Package Portable ZIP & Offline Inno Setup Installer ===" -ForegroundColor Cyan
New-Item -ItemType Directory -Path $DistDir -Force | Out-Null
$PortableZip = Join-Path $DistDir "PHANTOM-Portable-x64.zip"
if (Test-Path $PortableZip) { Remove-Item -Force $PortableZip }
Compress-Archive -Path (Join-Path $StageDir "*") -DestinationPath $PortableZip -CompressionLevel Optimal

$SetupExe = Join-Path $DistDir "PHANTOM-Setup-x64.exe"
if (Test-Path $SetupExe) { Remove-Item -Force $SetupExe }
if (Test-Path $InnoSetup) {
  & $InnoSetup (Join-Path $Root "scripts\windows\phantom-setup.iss")
  if ($LASTEXITCODE -ne 0) { throw "Inno Setup compilation failed." }
} else {
  Write-Warning "Inno Setup 6 (ISCC.exe) not found at '$InnoSetup' — Portable ZIP built, Setup EXE skipped."
}

Write-Host "=== 6. Generate SHA-256 Checksums & Version Metadata ===" -ForegroundColor Cyan
$Artifacts = @()
$HashLines = @()
foreach ($file in @($SetupExe, $PortableZip)) {
  if (Test-Path $file) {
    $h = (Get-FileHash -Algorithm SHA256 $file).Hash.ToLowerInvariant()
    $fi = Get-Item $file
    $HashLines += "$h  dist/$($fi.Name)"
    $Artifacts += [ordered]@{
      file = $fi.Name
      bytes = $fi.Length
      sha256 = $h
    }
  }
}
$HashLines | Set-Content -Encoding ascii (Join-Path $DistDir "PHANTOM-Windows-x64.sha256")
$SourceCommit = $env:GITHUB_SHA
if (-not $SourceCommit -and (Get-Command git -ErrorAction SilentlyContinue)) {
  $SourceCommit = & git -C $Root rev-parse HEAD 2>$null
  if ($LASTEXITCODE -ne 0) { $SourceCommit = $null }
}
$VersionMatch = [regex]::Match((Get-Content (Join-Path $Root 'native_app\CMakeLists.txt') -Raw), 'project\(djfila_studio VERSION ([0-9.]+)')
if (-not $VersionMatch.Success) { throw "Unable to identify PHANTOM source version" }
([ordered]@{
  name = "PHANTOM"
  tagline = "Command the Sound."
  version = $VersionMatch.Groups[1].Value
  sourceCommit = $SourceCommit
  build = 109
  automatedTests = $(if ($SkipTests) { "not-run-in-package-script" } else { "passed" })
  startupVerification = "pending"
  hardwareVerified = $false
  platform = "windows-x64"
  builtAtUtc = (Get-Date).ToUniversalTime().ToString("o")
  artifacts = $Artifacts
} | ConvertTo-Json -Depth 4) | Set-Content -Encoding utf8 (Join-Path $DistDir "PHANTOM-Windows-x64.json")

Write-Host "=== 7. Clean-Environment Standalone Startup Verification ===" -ForegroundColor Cyan
$SavedPath = $env:PATH
$Trace = Join-Path $DistDir "PHANTOM-startup-trace.txt"
$Stdout = Join-Path $DistDir "PHANTOM-startup-stdout.txt"
$Stderr = Join-Path $DistDir "PHANTOM-startup-stderr.txt"
Remove-Item $Trace,$Stdout,$Stderr -Force -ErrorAction SilentlyContinue
$Metadata = Join-Path $DistDir "PHANTOM-Windows-x64.json"
$StartupResult = "failed"
try {
  $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
  $env:QT_QPA_PLATFORM = "offscreen"
  $env:QT_QUICK_BACKEND = "software"
  $env:PHANTOM_STARTUP_TRACE = $Trace
  $env:QT_DEBUG_PLUGINS = "1"
  $startup = Start-Process -FilePath (Join-Path $StageDir "PHANTOM.exe") `
    -ArgumentList "--check-startup" -WorkingDirectory $StageDir -PassThru `
    -RedirectStandardOutput $Stdout -RedirectStandardError $Stderr
  try {
    if (-not $startup.WaitForExit(120000)) {
      $startup.Kill()
      $startup.WaitForExit()
      throw "PHANTOM.exe --check-startup exceeded 120 seconds."
    }
    if ($startup.ExitCode -ne 0) {
      $OffscreenExit = $startup.ExitCode
      # Distinguish an offscreen-only teardown defect from the actual Windows
      # application platform. This diagnostic never overrides the failed gate.
      if ($env:GITHUB_ACTIONS -eq "true") {
        try {
          $env:QT_QPA_PLATFORM = "windows"
          $env:PHANTOM_STARTUP_TRACE = Join-Path $DistDir "PHANTOM-startup-windows-trace.txt"
          $normal = Start-Process -FilePath (Join-Path $StageDir "PHANTOM.exe") `
            -ArgumentList "--check-startup" -WorkingDirectory $StageDir -PassThru `
            -RedirectStandardOutput (Join-Path $DistDir "PHANTOM-startup-windows-stdout.txt") `
            -RedirectStandardError (Join-Path $DistDir "PHANTOM-startup-windows-stderr.txt")
          try {
            if (-not $normal.WaitForExit(120000)) {
              $normal.Kill()
              $normal.WaitForExit()
              Write-Warning "Normal Windows platform diagnostic timed out."
            } else {
              Write-Host "Normal Windows platform diagnostic exit: $($normal.ExitCode)"
            }
          } finally { $normal.Dispose() }
        } catch { Write-Warning "Normal Windows platform diagnostic failed: $_" }
        finally {
          $env:QT_QPA_PLATFORM = "offscreen"
          $env:PHANTOM_STARTUP_TRACE = Join-Path $DistDir "PHANTOM-startup-debugger-trace.txt"
        }
        # Ask the Windows application event log for the actual faulting DLL and
        # exception offset. Do not upload memory dumps or any user machine data.
        try {
          Get-WinEvent -FilterHashtable @{LogName="Application"; Id=1000; StartTime=(Get-Date).AddMinutes(-5)} -ErrorAction Stop |
            Where-Object { $_.Message -match 'PHANTOM\.exe' } |
            Select-Object -First 3 -ExpandProperty Message |
            Tee-Object -FilePath (Join-Path $DistDir "PHANTOM-startup-fault.txt")
        } catch { Write-Warning "Application fault event not available: $_" }
        # If the runner includes Windows SDK Debugging Tools, capture exception
        # and stack addresses at second chance. Preserve the exit failure.
        $Cdb = Join-Path ${env:ProgramFiles(x86)} "Windows Kits\10\Debuggers\x64\cdb.exe"
        if (Test-Path $Cdb) {
          try {
            $DebugLog = Join-Path $DistDir "PHANTOM-startup-cdb.txt"
            $exe = Join-Path $StageDir "PHANTOM.exe"
            $commands = 'sxd av; g; .lastevent; .ecxr; kb; lm; q'
            $debugger = Start-Process -FilePath $Cdb -WorkingDirectory $StageDir -PassThru `
              -ArgumentList "-logo `"$DebugLog`" -c `"$commands`" `"$exe`" --check-startup"
            try {
              if (-not $debugger.WaitForExit(120000)) {
                # Kill the debugger and its debuggee if the diagnostic hangs.
                & "$env:SystemRoot\System32\taskkill.exe" /PID $debugger.Id /T /F | Out-Null
                Write-Warning "Crash debugger timed out."
              }
            } finally { $debugger.Dispose() }
            if (Test-Path $DebugLog) { Get-Content $DebugLog -Tail 100 }
          } catch { Write-Warning "Crash debugger unavailable: $_" }
        } else { Write-Warning "Windows SDK cdb.exe not installed on this runner." }
      }
      throw "PHANTOM.exe --check-startup failed with exit code $OffscreenExit."
    }
  } finally {
    $startup.Dispose()
  }
  # The traced offscreen gate must succeed. Also verify the actual Windows
  # platform plugin without the temporary logging handler. Neither gate
  # substitutes for the physical audio/MIDI acceptance test.
  $env:QT_QPA_PLATFORM = "windows"
  Remove-Item Env:\PHANTOM_STARTUP_TRACE,Env:\QT_DEBUG_PLUGINS -ErrorAction SilentlyContinue
  $nativeStartup = Start-Process -FilePath (Join-Path $StageDir "PHANTOM.exe") `
    -ArgumentList "--check-startup" -WorkingDirectory $StageDir -PassThru `
    -RedirectStandardOutput (Join-Path $DistDir "PHANTOM-startup-native-stdout.txt") `
    -RedirectStandardError (Join-Path $DistDir "PHANTOM-startup-native-stderr.txt")
  try {
    if (-not $nativeStartup.WaitForExit(120000)) {
      $nativeStartup.Kill()
      $nativeStartup.WaitForExit()
      throw "PHANTOM.exe normal Windows startup exceeded 120 seconds."
    }
    if ($nativeStartup.ExitCode -ne 0) {
      throw "PHANTOM.exe normal Windows startup exited $($nativeStartup.ExitCode)."
    }
    Write-Host "Both traced offscreen and native Windows platform startup checks exited 0."
    $StartupResult = "passed"
  } finally {
    $nativeStartup.Dispose()
  }
} finally {
  $env:PATH = $SavedPath
  Remove-Item Env:\QT_QPA_PLATFORM,Env:\QT_QUICK_BACKEND,Env:\PHANTOM_STARTUP_TRACE,Env:\QT_DEBUG_PLUGINS -ErrorAction SilentlyContinue
  $record = Get-Content $Metadata -Raw | ConvertFrom-Json
  $record.startupVerification = $StartupResult
  $record | ConvertTo-Json -Depth 4 | Set-Content -Encoding utf8 $Metadata
  if (Test-Path $Trace) { Write-Host "Startup trace (last 80 lines):"; Get-Content $Trace -Tail 80 }
  else { Write-Warning "Native startup did not reach the first trace marker." }
  if (Test-Path $Stderr) { Get-Content $Stderr -Tail 40 }
}

Write-Host "DONE. Verified Windows x64 artifacts in ${DistDir}:" -ForegroundColor Green
$HashLines | ForEach-Object { Write-Host "  $_" }
