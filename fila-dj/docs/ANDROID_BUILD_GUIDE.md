# PHANTOM — Phase 10 Android ARM64 Build Audit & Reproducible Local Build Guide

## 1. Preflight Audit on Current PolyDev Host (Verified Directly)

| Item | Observed State on This Host |
| --- | --- |
| Host OS & CPU | Alpine Linux `3.22.8` (`musl` libc), `aarch64` PRoot on Android 14 (`6.1.172`), 7 cores |
| Available RAM / Disk | `1.3 GiB` available RAM (`4.6 / 5.6 GiB` swap in use), `29.7 GiB` free disk |
| RootWise paths (`/workspace/build/...`) | **Not accessible** (each PolyDev workspace is isolated; `/workspace/build` does not exist here) |
| JDK | OpenJDK `17.0.19` (Alpine musl) |
| Build & Qt host tools | CMake `3.31.7`, Ninja `1.9`, ADB `35.0.2` (0 devices attached), `/usr/lib/qt6/bin/{qt-cmake,androiddeployqt}` (Linux ARM64 host only) |
| Android Target Kits | **Absent:** `apk search 'qt6-*android*' 'android-ndk*'` returns zero packages; no `android-sdk`, no `aapt2`, no `apksigner`, no Android `arm64-v8a` Qt6/OpenSSL/SQLite/FFmpeg target `.so` libraries |

## 2. Exact Blocker Explained

An **`arm64-v8a` Android target** is not the same as an **`aarch64` Alpine musl Linux compiler host**:
1. **Official Google Android NDK (`r26b` / `r27c`)** ships only `linux-x86_64` glibc host binaries — Google does not publish an official `linux-aarch64` NDK.
2. **Official Qt 6.8.3 Android Target Kits (`android_arm64_v8a`)** ship only `linux_x86_64` / `windows_x64` / `macos` host packages.
3. Emulating an x86_64 glibc NDK + Qt 6.8 + OpenSSL + SQLite + FFmpeg cross-compile inside an Alpine musl PRoot container with `1.3 GiB` free RAM (and `4.6 GiB` swap already consumed) is impractical and risks OOM/corruption without unverified third-party binaries.

Per Phase 10 rules, **no WebView/Capacitor wrapper was substituted, no unverified third-party ARM64 NDK binary was downloaded, and no fake APK is claimed.**

## 3. Android Readiness Defects Fixed in Source (Ready for First-Pass x86_64 Build)

1. **`qt_add_executable` + Android Deployment Properties ([CMakeLists.txt](file:///workspace/fila-dj/native_app/CMakeLists.txt)):** Switched `djfila_studio` to `qt_add_executable(... MANUAL_FINALIZATION)` + `qt_finalize_executable()`, guarded desktop tests under `if(NOT ANDROID)`, configured `QT_ANDROID_MIN_SDK_VERSION 28`, `QT_ANDROID_TARGET_SDK_VERSION 35`, `QT_ANDROID_ABIS "arm64-v8a"`, `QT_ANDROID_VERSION_CODE 109`, `QT_ANDROID_EXTRA_LIBS`, and embedded all QML/Spectre assets into `qrc:/phantom/`.
2. **Eliminated Desktop `QProcess` on Android ([media.cpp](file:///workspace/fila-dj/native_app/src/media.cpp), [overview.cpp](file:///workspace/fila-dj/native_app/src/overview.cpp)):** Guarded `#include <QProcess>` under `#if !defined(Q_OS_ANDROID)` (Qt 6 Android disables `QT_FEATURE_process`), added in-process `LocalDecoder` (`libav*`) peak overview generation on Android, and added a bounded RIFF WAV fallback when built without `libav*`.
3. **Android SAF, AudioFocus & Local Verified Updater ([android_saf.cpp](file:///workspace/fila-dj/native_app/src/android_saf.cpp), [update_verifier.cpp](file:///workspace/fila-dj/native_app/src/update_verifier.cpp), [PhantomBridge.java](file:///workspace/fila-dj/native_app/android/src/org/filadj/studio/PhantomBridge.java), [AndroidManifest.xml](file:///workspace/fila-dj/native_app/android/AndroidManifest.xml), [build.gradle](file:///workspace/fila-dj/native_app/android/build.gradle)):** Preserved `org.filadj.studio`, updated `compileSdk`/`targetSdk` to `35` (`minSdk 28`), added `FileProvider` (`org.filadj.studio.fileprovider`), `UpdateVerifier` (OpenSSL Ed25519 manifest + SHA-256 APK verification + atomic newest-two-build staging), and `PhantomBridge.installVerifiedApk()`.

## 4. Reproducible Local `x86_64` Linux Build Procedure

On a local `x86_64` Linux PC (or WSL2 Ubuntu/Debian) with JDK 17, Android SDK (`android-35`, `build-tools 34.0.0`), Android NDK `r26b`, and Qt 6.8.3 (`gcc_64` + `android_arm64_v8a`):

```bash
export JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64
export ANDROID_HOME=$HOME/Android/Sdk
export ANDROID_NDK_ROOT=$ANDROID_HOME/ndk/26.1.10909125
export QT6_HOST_DIR=$HOME/Qt/6.8.3/gcc_64
export QT6_ANDROID_ARM64_DIR=$HOME/Qt/6.8.3/android_arm64_v8a
export PHANTOM_ANDROID_DEPS_DIR=$PWD/build/android-deps/arm64-v8a

# 1. Cross-compile SQLite3, OpenSSL 3.5 & FFmpeg (arm64-v8a) into $PHANTOM_ANDROID_DEPS_DIR
# 2. Run isolated smoke test + PHANTOM ARM64 APK build, sign & verify:
bash scripts/build-android-arm64.sh
```

The script verifies `aapt2 dump badging`, `apksigner verify --print-certs`, `lib/arm64-v8a/*.so` contents, SHA-256 digest, and retains the newest two APKs in `dist/android/`.

## 5. Physical Pixel Verification Checklist (Pending First APK)
- `adb install -r dist/android/PHANTOM-0.7.0-109-arm64-v8a.apk`
- Launch from Pixel launcher (verify Spectre adaptive & monochrome icons + `#090B13` launch splash).
- Rotate live between portrait and landscape while Decks A & B play locally imported SAF (`content://`) tracks.
- Verify waveforms, meters, scratching, hot cues, crossfader, headphone cue/Split Cue, recording, offline airplane-mode startup, and LAN Phantom Link host-disconnect resilience.
