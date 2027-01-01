<#
.SYNOPSIS
  PHANTOM DJ — Automated Windows Packaging, Installer/Uninstaller, Old-to-New Upgrade & Data-Preservation Acceptance Suite.
.DESCRIPTION
  Verifies:
    1. PE FileVersion / ProductVersion / Comments metadata on PHANTOM.exe and PHANTOM-Setup-x64.exe
    2. Portable ZIP extraction, binary SHA-256 identity, and clean-PATH --check-startup
    3. Disposable-CI & existing-installation safety guard: refuses to execute live install/upgrade/uninstall
       outside a disposable CI environment (unless -AllowLocalInstallTest is explicitly passed) AND always
       refuses if any existing PHANTOM installation is detected under HKCU/HKLM Uninstall keys
    4. Real old-to-new version upgrade test: builds a temporary prior-version (0.6.9 Build 108) installer
       into a scratch directory, silently installs it, then upgrades it in place with the real new
       PHANTOM-Setup-x64.exe (0.7.0 Build N) without /DIR=, proving UsePreviousAppDir, stable AppId,
       single uninstall entry, DisplayVersion/DisplayName transition, and binary replacement
    5. Silent uninstall removing installed binaries and uninstall registry entry cleanly
    6. Byte-exact preservation of %LOCALAPPDATA%\DjFila, %USERPROFILE%\Music\DjFila\Recordings, and
       HKCU\Software\DjFila\Studio across old install, old-to-new upgrade, and uninstall
#>

[CmdletBinding()]
param(
  [string]$ExpectedVersion = $env:PHANTOM_VERSION,
  [int]$ExpectedBuildNumber = 0,
  [string]$ExpectedCommit = $env:PHANTOM_SOURCE_COMMIT,
  [string]$InnoSetup = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
  [switch]$AllowLocalInstallTest
)

$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$StageDir = Join-Path $Root "build\windows-stage\PHANTOM"
$DistDir = Join-Path $Root "dist"
$StageExe = Join-Path $StageDir "PHANTOM.exe"
$PortableZip = Join-Path $DistDir "PHANTOM-Portable-x64.zip"
$SetupExe = Join-Path $DistDir "PHANTOM-Setup-x64.exe"
$MetadataPath = Join-Path $DistDir "PHANTOM-Windows-x64.json"
$IssScript = Join-Path $Root "scripts\windows\phantom-setup.iss"

if (-not (Test-Path $StageExe)) { throw "Staged PHANTOM.exe missing at $StageExe" }
if (-not (Test-Path $PortableZip)) { throw "Portable ZIP missing at $PortableZip" }
if (-not (Test-Path $SetupExe)) { throw "Inno Setup installer missing at $SetupExe" }
if (-not (Test-Path $MetadataPath)) { throw "Metadata JSON missing at $MetadataPath" }

$Meta = Get-Content $MetadataPath -Raw | ConvertFrom-Json
if (-not $ExpectedVersion) { $ExpectedVersion = $Meta.version }
if ($ExpectedBuildNumber -le 0) {
  if ($env:PHANTOM_BUILD_NUMBER -and ($env:PHANTOM_BUILD_NUMBER -match '^[1-9][0-9]*$')) {
    $ExpectedBuildNumber = [int]$env:PHANTOM_BUILD_NUMBER
  } else {
    $ExpectedBuildNumber = [int]$Meta.buildNumber
  }
}
if (-not $ExpectedCommit) { $ExpectedCommit = $Meta.sourceCommit }
$ExpectedCommit = $ExpectedCommit.Trim().ToLowerInvariant()
$ExpectedShort = if ($ExpectedCommit.Length -ge 12) { $ExpectedCommit.Substring(0, 12) } else { $ExpectedCommit }
$ExpectedBuildId = "$ExpectedVersion+$ExpectedBuildNumber.g$ExpectedShort"

function Invoke-CleanStartupCheck([string]$ExeFile, [string]$WorkDir) {
  $SavedPath = $env:PATH
  try {
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    $env:QT_QPA_PLATFORM = "offscreen"
    $env:QT_QUICK_BACKEND = "software"
    $proc = Start-Process -FilePath $ExeFile -ArgumentList "--check-startup" -WorkingDirectory $WorkDir -PassThru
    try {
      if (-not $proc.WaitForExit(120000)) {
        $proc.Kill()
        $proc.WaitForExit()
        throw "$ExeFile --check-startup exceeded 120 seconds."
      }
      if ($proc.ExitCode -ne 0) {
        throw "$ExeFile --check-startup failed with exit code $($proc.ExitCode)."
      }
    } finally {
      $proc.Dispose()
    }
  } finally {
    $env:PATH = $SavedPath
    Remove-Item Env:\QT_QPA_PLATFORM,Env:\QT_QUICK_BACKEND -ErrorAction SilentlyContinue
  }
}

Write-Host "=== 1. Verify PE Version Metadata ($ExpectedBuildId) ===" -ForegroundColor Cyan
$ExeInfo = (Get-Item $StageExe).VersionInfo
$ExpectedFileVersion = "$ExpectedVersion.$ExpectedBuildNumber"
Write-Host "PHANTOM.exe FileVersion='$($ExeInfo.FileVersion)' ProductVersion='$($ExeInfo.ProductVersion)' Comments='$($ExeInfo.Comments)'"
if ($ExeInfo.FileVersion -ne $ExpectedFileVersion) {
  throw "PHANTOM.exe FileVersion mismatch: got '$($ExeInfo.FileVersion)', expected '$ExpectedFileVersion'."
}
if ($ExeInfo.ProductVersion -ne $ExpectedBuildId) {
  throw "PHANTOM.exe ProductVersion mismatch: got '$($ExeInfo.ProductVersion)', expected '$ExpectedBuildId'."
}
if ($ExeInfo.Comments -notlike "*$ExpectedCommit*") {
  throw "PHANTOM.exe Comments missing exact source commit '$ExpectedCommit': got '$($ExeInfo.Comments)'."
}

$SetupInfo = (Get-Item $SetupExe).VersionInfo
$SetupFileVer = ([string]$SetupInfo.FileVersion).Trim()
$SetupProductVer = ([string]$SetupInfo.ProductVersion).Trim()
Write-Host "PHANTOM-Setup-x64.exe FileVersion='$SetupFileVer' ProductVersion='$SetupProductVer'"
if ($SetupFileVer -ne $ExpectedFileVersion) {
  throw "PHANTOM-Setup-x64.exe FileVersion mismatch: got '$SetupFileVer', expected '$ExpectedFileVersion'."
}
if ($SetupProductVer -ne $ExpectedBuildId) {
  throw "PHANTOM-Setup-x64.exe ProductVersion mismatch: got '$SetupProductVer', expected '$ExpectedBuildId'."
}

$StageExeHash = (Get-FileHash -Algorithm SHA256 $StageExe).Hash.ToLowerInvariant()
$SetupExeHashBefore = (Get-FileHash -Algorithm SHA256 $SetupExe).Hash.ToLowerInvariant()
$TempRoot = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { [System.IO.Path]::GetTempPath() }
$RunScratch = Join-Path $TempRoot ("phantom-pkg-accept-" + [guid]::NewGuid().ToString("N").Substring(0, 8))
$PortableExtractDir = Join-Path $RunScratch "portable"
$InstallDir = Join-Path $RunScratch "installed"

# Safety guard: live installer/uninstaller tests use PHANTOM's production AppId and uninstall key.
# Refuse to run outside a disposable CI environment (unless explicitly opted in) AND always refuse
# if any existing PHANTOM installation is present on the machine.
$UninstallKeyId = "{8D6B2A14-4C9E-4B18-9F52-7B01A5C4D109}_is1"
$UninstallRegPath = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\$UninstallKeyId"
$ExistingInstallKeys = @(
  $UninstallRegPath,
  "HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\$UninstallKeyId",
  "HKLM:\Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\$UninstallKeyId"
)
$IsDisposableCi = ($env:GITHUB_ACTIONS -eq "true") -or ($env:CI -eq "true")
foreach ($existingKey in $ExistingInstallKeys) {
  if (Test-Path $existingKey) {
    $existingLoc = (Get-ItemProperty -Path $existingKey -ErrorAction SilentlyContinue).InstallLocation
    throw "Refusing to run installer acceptance test: an existing PHANTOM installation was detected at '$existingKey' (InstallLocation='$existingLoc'). Never run automated install/uninstall tests against an existing installation."
  }
}
if (-not $IsDisposableCi -and -not $AllowLocalInstallTest) {
  throw "Refusing to run live Windows installer/uninstaller acceptance test outside a disposable CI environment (GITHUB_ACTIONS/CI unset). Pass -AllowLocalInstallTest only on a disposable machine with no existing PHANTOM installation."
}
if (-not (Test-Path $InnoSetup)) {
  throw "Inno Setup 6 (ISCC.exe) is required at '$InnoSetup' to compile the temporary prior-version installer for old-to-new upgrade verification."
}

$AppDataDir = Join-Path $env:LOCALAPPDATA "DjFila"
$RecordingsDir = Join-Path $env:USERPROFILE "Music\DjFila\Recordings"
$RegPath = "HKCU:\Software\DjFila\Studio"
$AppDataSentinel = Join-Path $AppDataDir ".phantom-packaging-audit-sentinel.txt"
$RecordingsSentinel = Join-Path $RecordingsDir ".phantom-packaging-audit-sentinel.txt"
$SentinelPayload = "PHANTOM-DATA-PRESERVATION-SENTINEL-$ExpectedBuildNumber-$ExpectedShort"
$RegSentinelName = "PhantomPackagingAuditSentinel"

$CreatedAppDataDir = -not (Test-Path $AppDataDir)
$CreatedRecordingsDir = -not (Test-Path $RecordingsDir)
$CreatedRegKey = -not (Test-Path $RegPath)
$InstalledByThisTest = $false

function Assert-UserDataPreserved([string]$Phase) {
  if (-not (Test-Path $AppDataSentinel)) {
    throw "[$Phase] AppData sentinel missing: $AppDataSentinel"
  }
  if ((Get-Content $AppDataSentinel -Raw).Trim() -ne $SentinelPayload) {
    throw "[$Phase] AppData sentinel contents altered."
  }
  if (-not (Test-Path $RecordingsSentinel)) {
    throw "[$Phase] Recordings sentinel missing: $RecordingsSentinel"
  }
  if ((Get-Content $RecordingsSentinel -Raw).Trim() -ne $SentinelPayload) {
    throw "[$Phase] Recordings sentinel contents altered."
  }
  $RegValue = (Get-ItemProperty -Path $RegPath -Name $RegSentinelName -ErrorAction Stop).$RegSentinelName
  if ($RegValue -ne $SentinelPayload) {
    throw "[$Phase] QSettings registry sentinel altered: got '$RegValue'."
  }
  Write-Host "[$Phase] Verified all external user data locations preserved (AppData, Recordings, HKCU QSettings)."
}

try {
  New-Item -ItemType Directory -Path $PortableExtractDir -Force | Out-Null

  Write-Host "=== 2. Verify Portable ZIP Extraction & Clean-PATH Startup ===" -ForegroundColor Cyan
  Expand-Archive -Path $PortableZip -DestinationPath $PortableExtractDir -Force
  $PortableExe = Join-Path $PortableExtractDir "PHANTOM.exe"
  if (-not (Test-Path $PortableExe)) { throw "Portable ZIP missing PHANTOM.exe" }
  if (-not (Test-Path (Join-Path $PortableExtractDir "THIRD_PARTY_LICENSES.txt"))) { throw "Portable ZIP missing THIRD_PARTY_LICENSES.txt" }
  if (-not (Test-Path (Join-Path $PortableExtractDir "platforms\qwindows.dll"))) { throw "Portable ZIP missing platforms\qwindows.dll" }
  $PortableHash = (Get-FileHash -Algorithm SHA256 $PortableExe).Hash.ToLowerInvariant()
  if ($PortableHash -ne $StageExeHash) {
    throw "Portable PHANTOM.exe SHA-256 mismatch against staged binary."
  }
  Invoke-CleanStartupCheck -ExeFile $PortableExe -WorkDir $PortableExtractDir
  Write-Host "Portable ZIP extracted, hash-matched, and passed clean-PATH startup check."

  Write-Host "=== 3. Seed Synthetic User-Data Sentinels ===" -ForegroundColor Cyan
  New-Item -ItemType Directory -Path $AppDataDir -Force | Out-Null
  New-Item -ItemType Directory -Path $RecordingsDir -Force | Out-Null
  New-Item -Path $RegPath -Force | Out-Null
  Set-Content -Path $AppDataSentinel -Value $SentinelPayload -Encoding utf8
  Set-Content -Path $RecordingsSentinel -Value $SentinelPayload -Encoding utf8
  Set-ItemProperty -Path $RegPath -Name $RegSentinelName -Value $SentinelPayload
  Assert-UserDataPreserved -Phase "pre-install"

  Write-Host "=== 4. Compile & Silently Install Synthetic Prior Version (0.6.9 Build 108) ===" -ForegroundColor Cyan
  $PrevStageDir = Join-Path $RunScratch "prev-stage"
  $PrevDistDir = Join-Path $RunScratch "prev-dist"
  New-Item -ItemType Directory -Path (Join-Path $PrevStageDir "platforms") -Force | Out-Null
  New-Item -ItemType Directory -Path $PrevDistDir -Force | Out-Null
  Set-Content -Path (Join-Path $PrevStageDir "PHANTOM.exe") -Value "PHANTOM-SYNTHETIC-PRIOR-VERSION-0.6.9-BUILD-108" -Encoding ascii
  Set-Content -Path (Join-Path $PrevStageDir "THIRD_PARTY_LICENSES.txt") -Value "PHANTOM prior license stub" -Encoding ascii
  Set-Content -Path (Join-Path $PrevStageDir "platforms\qwindows.dll") -Value "PHANTOM prior plugin stub" -Encoding ascii
  $PrevStubHash = (Get-FileHash -Algorithm SHA256 (Join-Path $PrevStageDir "PHANTOM.exe")).Hash.ToLowerInvariant()
  if ($PrevStubHash -eq $StageExeHash) { throw "Synthetic prior stub unexpectedly matched new PHANTOM.exe hash." }

  & $InnoSetup `
    "/O$PrevDistDir" `
    "/DStageDir=$PrevStageDir" `
    "/DMyAppVersion=0.6.9" `
    "/DMyAppBuild=108" `
    "/DMyAppCommit=000000000000" `
    "/DMyAppBuildId=0.6.9+108.g000000000000" `
    $IssScript
  if ($LASTEXITCODE -ne 0) { throw "Failed to compile temporary prior-version installer (0.6.9 Build 108)." }
  $PrevSetupExe = Join-Path $PrevDistDir "PHANTOM-Setup-x64.exe"
  if (-not (Test-Path $PrevSetupExe)) { throw "Temporary prior-version installer missing at $PrevSetupExe" }

  # Verify the real release Setup EXE was not modified by compiling the temporary prior installer.
  $SetupExeHashAfterPrev = (Get-FileHash -Algorithm SHA256 $SetupExe).Hash.ToLowerInvariant()
  if ($SetupExeHashAfterPrev -ne $SetupExeHashBefore) {
    throw "Real dist\PHANTOM-Setup-x64.exe hash changed during temporary prior installer compilation!"
  }

  $InstalledByThisTest = $true
  $installArgs = @("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/CURRENTUSER", "/NOICONS", "/DIR=`"$InstallDir`"")
  $inst = Start-Process -FilePath $PrevSetupExe -ArgumentList $installArgs -PassThru -Wait
  if ($inst.ExitCode -ne 0) {
    throw "Silent install of prior version (0.6.9 Build 108) failed with exit code $($inst.ExitCode)."
  }
  $InstalledExe = Join-Path $InstallDir "PHANTOM.exe"
  $Uninstaller = Join-Path $InstallDir "unins000.exe"
  if (-not (Test-Path $InstalledExe)) { throw "Prior installed PHANTOM.exe missing at $InstalledExe" }
  if (-not (Test-Path $Uninstaller)) { throw "Inno Setup uninstaller missing at $Uninstaller" }
  if (-not (Test-Path $UninstallRegPath)) {
    throw "Expected Inno Setup uninstall registry entry missing after prior install: $UninstallRegPath"
  }
  $PrevUninstallProps = Get-ItemProperty -Path $UninstallRegPath
  if ($PrevUninstallProps.DisplayVersion -ne "0.6.9") {
    throw "Prior install DisplayVersion mismatch: got '$($PrevUninstallProps.DisplayVersion)', expected '0.6.9'."
  }
  $InstalledPrevHash = (Get-FileHash -Algorithm SHA256 $InstalledExe).Hash.ToLowerInvariant()
  if ($InstalledPrevHash -ne $PrevStubHash) {
    throw "Prior installed PHANTOM.exe hash mismatch."
  }
  Assert-UserDataPreserved -Phase "post-prior-install-0.6.9"

  Write-Host "=== 5. Real Old-to-New In-Place Upgrade Acceptance Test (0.6.9 Build 108 -> $ExpectedVersion Build $ExpectedBuildNumber) ===" -ForegroundColor Cyan
  # Omit /DIR intentionally so Inno Setup must resolve the previous installation directory via AppId + UsePreviousAppDir=yes.
  $upgradeArgs = @("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/CURRENTUSER", "/NOICONS")
  $upg = Start-Process -FilePath $SetupExe -ArgumentList $upgradeArgs -PassThru -Wait
  if ($upg.ExitCode -ne 0) {
    throw "Silent in-place upgrade to $ExpectedBuildId failed with exit code $($upg.ExitCode)."
  }
  $PhantomUninstallKeys = @(Get-ChildItem "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall" -ErrorAction SilentlyContinue |
    Where-Object { (Get-ItemProperty $_.PSPath -ErrorAction SilentlyContinue).DisplayName -like "PHANTOM*" })
  if ($PhantomUninstallKeys.Count -ne 1) {
    throw "Expected exactly 1 PHANTOM uninstall registry entry after old-to-new upgrade, found $($PhantomUninstallKeys.Count)."
  }
  $UpgradedProps = Get-ItemProperty -Path $UninstallRegPath
  $UpgradedLoc = ([string]$UpgradedProps.InstallLocation).TrimEnd('\')
  if ($UpgradedLoc -ne $InstallDir.TrimEnd('\')) {
    throw "In-place upgrade did not reuse previous InstallLocation: got '$UpgradedLoc', expected '$InstallDir'."
  }
  if ($UpgradedProps.DisplayVersion -ne $ExpectedVersion) {
    throw "Upgraded DisplayVersion mismatch: got '$($UpgradedProps.DisplayVersion)', expected '$ExpectedVersion'."
  }
  $ExpectedDisplayName = "PHANTOM $ExpectedVersion (Build $ExpectedBuildNumber)"
  if ($UpgradedProps.DisplayName -ne $ExpectedDisplayName) {
    throw "Upgraded DisplayName mismatch: got '$($UpgradedProps.DisplayName)', expected '$ExpectedDisplayName'."
  }
  if (-not (Test-Path (Join-Path $InstallDir "THIRD_PARTY_LICENSES.txt"))) { throw "Upgraded bundle missing THIRD_PARTY_LICENSES.txt" }
  if (-not (Test-Path (Join-Path $InstallDir "platforms\qwindows.dll"))) { throw "Upgraded bundle missing platforms\qwindows.dll" }
  $UpgradedHash = (Get-FileHash -Algorithm SHA256 $InstalledExe).Hash.ToLowerInvariant()
  if ($UpgradedHash -ne $StageExeHash) {
    throw "Upgraded PHANTOM.exe SHA-256 did not transition to new staged binary ($UpgradedHash != $StageExeHash)."
  }
  Invoke-CleanStartupCheck -ExeFile $InstalledExe -WorkDir $InstallDir
  Assert-UserDataPreserved -Phase "post-upgrade-$ExpectedVersion"

  Write-Host "=== 6. Silent Uninstall & Data-Preservation Acceptance Test ===" -ForegroundColor Cyan
  $uninst = Start-Process -FilePath $Uninstaller -ArgumentList @("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART") -PassThru -Wait
  if ($uninst.ExitCode -ne 0) {
    throw "Silent uninstall exited with code $($uninst.ExitCode)."
  }
  # Inno Setup spawns a temporary copy of unins000.exe that completes cleanup asynchronously.
  $Deadline = (Get-Date).AddSeconds(45)
  while (((Test-Path $InstalledExe) -or (Test-Path $UninstallRegPath)) -and ((Get-Date) -lt $Deadline)) {
    Start-Sleep -Milliseconds 500
  }
  if (Test-Path $InstalledExe) {
    throw "Silent uninstall left behind PHANTOM.exe at $InstalledExe."
  }
  if (Test-Path $UninstallRegPath) {
    throw "Silent uninstall left behind uninstall registry key $UninstallRegPath."
  }
  $InstalledByThisTest = $false
  Assert-UserDataPreserved -Phase "post-uninstall"
  Write-Host "ALL WINDOWS PACKAGING, OLD-TO-NEW UPGRADE, UNINSTALL & DATA-PRESERVATION ACCEPTANCE CHECKS PASSED." -ForegroundColor Green
} finally {
  # Only attempt cleanup uninstall if this test actually performed the install (never touch a pre-existing install).
  if ($InstalledByThisTest -and (Test-Path $UninstallRegPath)) {
    $fallbackUninst = Join-Path $InstallDir "unins000.exe"
    if (Test-Path $fallbackUninst) {
      Start-Process -FilePath $fallbackUninst -ArgumentList @("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART") -Wait -ErrorAction SilentlyContinue
    }
  }
  Remove-Item $AppDataSentinel -Force -ErrorAction SilentlyContinue
  Remove-Item $RecordingsSentinel -Force -ErrorAction SilentlyContinue
  if (Test-Path $RegPath) {
    Remove-ItemProperty -Path $RegPath -Name $RegSentinelName -ErrorAction SilentlyContinue
  }
  if ($CreatedRegKey -and (Test-Path $RegPath)) {
    $props = Get-ItemProperty -Path $RegPath -ErrorAction SilentlyContinue
    $userProps = @($props.PSObject.Properties | Where-Object { $_.Name -notlike "PS*" })
    if ($userProps.Count -eq 0) { Remove-Item -Path $RegPath -ErrorAction SilentlyContinue }
  }
  if ($CreatedAppDataDir -and (Test-Path $AppDataDir) -and (@(Get-ChildItem $AppDataDir -Force).Count -eq 0)) {
    Remove-Item $AppDataDir -Force -ErrorAction SilentlyContinue
  }
  if ($CreatedRecordingsDir -and (Test-Path $RecordingsDir) -and (@(Get-ChildItem $RecordingsDir -Force).Count -eq 0)) {
    Remove-Item $RecordingsDir -Force -ErrorAction SilentlyContinue
  }
  if (Test-Path $RunScratch) {
    Remove-Item -Recurse -Force $RunScratch -ErrorAction SilentlyContinue
  }
}
