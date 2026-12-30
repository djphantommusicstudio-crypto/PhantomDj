# PHANTOM DJ — Windows 10/11 x64 Native Build Guide

This document describes the reproducible native Windows x64 build, test, and packaging pipeline for **PHANTOM** (`0.7.0`, Build `109`). The resulting desktop application is 100% native (`C++20` + `Qt 6.8 QML`) and offline-first, requiring no browser, Node.js, or internet connection after installation.

## 1. Prerequisites (Windows 10/11 x64)

1. **Visual Studio 2022** (Community, Professional, or Enterprise) with the **Desktop development with C++** workload (MSVC v143 x64 toolset + Windows 10/11 SDK).
2. **CMake >= 3.20** and **Ninja** (included with Visual Studio 2022 C++ CMake tools or installable via `winget`).
3. **Qt 6.8.3 (`msvc2022_64`)** with modules: `Core`, `Gui`, `Qml`, `Quick`, `QuickControls2`, `Multimedia`, `Network`, `Test`.
4. **vcpkg** (manifest mode via [`vcpkg.json`](../vcpkg.json)) providing `openssl`, `sqlite3`, and `ffmpeg` (`avcodec`, `avformat`, `swresample`, `mp3lame`, `opus`, `vorbis`) for `x64-windows`.
5. **Inno Setup 6** (optional; required only to compile `dist\PHANTOM-Setup-x64.exe`).

## 2. Exact Commands to Build on Windows

Open an **x64 Native Tools Command Prompt for VS 2022** (or PowerShell with `vcvars64.bat` loaded) in the project root and run:

```powershell
$env:QT6_WIN_DIR = "C:\Qt\6.8.3\msvc2022_64"
$env:VCPKG_ROOT  = "C:\vcpkg"

# 1. Verify toolchain & install OpenSSL 3, SQLite3, FFmpeg via vcpkg.json
pwsh -File scripts\setup-windows.ps1

# 2. Configure & compile PHANTOM.exe + all native test binaries (MSVC + Ninja)
pwsh -File scripts\build-windows.ps1 -Config Release

# 3. Run C++20 DSP/MIDI/Crypto, Qt Integration, Phantom Link & Media test suites
pwsh -File scripts\test-windows.ps1

# 4. Deploy Qt/vcpkg DLLs via windeployqt, verify clean-PATH startup, and package ZIP + Setup EXE
pwsh -File scripts\package-windows.ps1
```

## 3. Outputs

- `build\native_app_windows_x64\PHANTOM.exe` — Native Windows x64 executable with embedded QRC UI, Spectre icon (`phantom.ico`), and `VS_VERSION_INFO`.
- `dist\PHANTOM-Portable-x64.zip` — Self-contained portable directory (runs on clean Windows 10/11 PCs without Qt or VS installed).
- `dist\PHANTOM-Setup-x64.exe` — Offline Inno Setup 6 installer with Start Menu / optional Desktop shortcuts. Preserves user data outside `{app}` (`%LOCALAPPDATA%\DjFila`, `%USERPROFILE%\Music\DjFila\Recordings`, `HKCU\Software\DjFila\Studio`).
- `dist\PHANTOM-Windows-x64.sha256` & `dist\PHANTOM-Windows-x64.json` — Checksums and build metadata.

## 4. Automated CI Build (GitHub Actions)

[`.github/workflows/windows-build.yml`](../.github/workflows/windows-build.yml) runs the exact same four scripts on `windows-latest` (`MSVC 2022 x64` + `Qt 6.8.3`) and uploads private workflow artifacts for testing. It does **not** publish public releases.
