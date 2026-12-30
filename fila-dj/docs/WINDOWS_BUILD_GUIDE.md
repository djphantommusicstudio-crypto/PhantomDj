# PHANTOM — Native Windows 10/11 x64 Release Build Guide (`0.7.0`, Build 109)

## 1. Preflight Audit on Current PolyDev Host (Exact Blocker)

The current PolyDev workspace runs **Alpine Linux `3.22.8` (`aarch64`, `musl`)** under PRoot:
- **Missing Windows tools:** No MSVC 2022 (`cl.exe`), no `x86_64-w64-mingw32-g++` (`apk search mingw-w64-gcc` returns zero packages on Alpine `aarch64`), no Windows Qt `6.8.x` x64 kit or `windeployqt.exe`, no Windows SDK/WASAPI headers, no Windows x64 OpenSSL/SQLite/FFmpeg DLLs, and no Inno Setup (`ISCC.exe`) or NSIS (`makensis`).
- **Status:** `dist/PHANTOM-Setup-x64.exe` and `dist/PHANTOM-Portable-x64.zip` have **NOT** been built yet. Linux binaries are never repackaged or misrepresented as Windows executables.

## 2. Windows/MSVC Compatibility Fixes Already Applied in Source

- `native/CMakeLists.txt`: MSVC `/O2 /W3 /permissive- /EHsc /utf-8 /DNOMINMAX /DWIN32_LEAN_AND_MEAN`, vcpkg `unofficial-sqlite3` discovery, Windows OpenSSL system link libs (`ws2_32`, `crypt32`, `bcrypt`).
- `native_app/CMakeLists.txt`: `OUTPUT_NAME "PHANTOM"`, `WIN32_EXECUTABLE TRUE`, embedded `qrc:/phantom/` QML & Spectre branding resources, Windows `phantom.rc` icon + `VS_VERSION_INFO` (`0.7.0.109`), and direct vcpkg FFmpeg library discovery without requiring `pkg-config`.
- `native/tests/audio_engine_tests.cpp`: Guarded Linux `/proc/self/status` RSS read under `#if !defined(_WIN32)`.
- `scripts/windows/phantom-setup.iss` & `scripts/build-windows-x64.ps1`: Offline Inno Setup 6 installer (`Start Menu` + optional `Desktop` shortcut, user data preserved in `%LOCALAPPDATA%\DjFila` & `%USERPROFILE%\Music\DjFila\Recordings`), standalone `windeployqt` portable ZIP, clean-`PATH` startup check, SHA-256 checksums, and release metadata.

## 3. How to Build on a Local Windows 10/11 x64 PC

### Prerequisites
1. **Visual Studio 2022** with *Desktop development with C++* (`MSVC v143 x64`), CMake, and Ninja.
2. **Qt 6.8.3 (`msvc2022_64`)** including `Qt Quick`, `Qt Multimedia`, `Qt Network`, and `Qt Svg`.
3. **vcpkg** x64 dependencies:
   ```powershell
   vcpkg install openssl:x64-windows sqlite3:x64-windows ffmpeg[core,avformat,avcodec,swresample]:x64-windows
   ```
4. **Inno Setup 6** (for `dist\PHANTOM-Setup-x64.exe`).

### Build, Test & Package (One Command)
Open **x64 Native Tools Command Prompt for VS 2022** (or PowerShell with VS 2022 x64 environment initialized):
```powershell
$env:QT6_WIN_DIR = "C:\Qt\6.8.3\msvc2022_64"
$env:VCPKG_ROOT  = "C:\vcpkg"
pwsh -File scripts\build-windows-x64.ps1
```

### Outputs Produced
- `dist\PHANTOM-Setup-x64.exe` — Offline Windows 10/11 x64 installer
- `dist\PHANTOM-Portable-x64.zip` — Standalone portable x64 archive
- `dist\PHANTOM-Windows-x64.sha256` & `dist\PHANTOM-Windows-x64.json`

## 4. Clean-Windows Physical Verification Checklist (Pending Windows Host)
1. Copy `dist\PHANTOM-Setup-x64.exe` or `dist\PHANTOM-Portable-x64.zip` to a clean Windows 10/11 x64 machine without Qt or VS installed.
2. Launch `PHANTOM.exe`, verify Spectre taskbar icon, startup splash, and zero missing-DLL dialogs.
3. Verify WASAPI output enumeration, Deck A & B local file import (WAV/MP3/FLAC/M4A), playback, crossfader, EQ, recording, Phantom Sense, and local LAN Phantom Link pairing.
4. Upgrade over an existing installation and confirm saved tracks, playlists, cues, recordings, and preferences in `%LOCALAPPDATA%\DjFila` remain intact.
