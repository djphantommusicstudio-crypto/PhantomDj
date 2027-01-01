#!/usr/bin/env bash
# PHANTOM — Reproducible Local Android ARM64 (arm64-v8a) APK Build, Sign & Verify Script
#
# Target host: Local x86_64 Linux PC (or WSL2 Ubuntu/Debian) with:
#   - JDK 17 (JAVA_HOME) — official Qt 6.8 Android baseline
#   - Android SDK (ANDROID_HOME) with platforms;android-35 and build-tools;34.0.0
#   - Android NDK r26b (ANDROID_NDK_ROOT) — official Qt 6.8 NDK baseline
#   - Qt 6.8.3 host (QT6_HOST_DIR) + android_arm64_v8a kit (QT6_ANDROID_ARM64_DIR)
#   - Cross-compiled Android arm64-v8a OpenSSL 3, SQLite3 & FFmpeg in PHANTOM_ANDROID_DEPS_DIR
#
# Preserves package ID org.filadj.studio, minSdk 28, targetSdk 35, and never reuses
# another project's signing key or uploads artifacts to any public/cloud service.

set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH="$(uname -m)"
if [ "$ARCH" != "x86_64" ]; then
  echo "ERROR: Official Google Android NDK (r26b/r27c) and Qt 6.8 Android kits require an x86_64 host." >&2
  echo "Detected host architecture: $ARCH" >&2
  echo "Run this script on a local x86_64 Linux/WSL2 workstation. See docs/ANDROID_BUILD_GUIDE.md." >&2
  exit 2
fi

: "${JAVA_HOME:?Set JAVA_HOME to JDK 17}"
: "${ANDROID_HOME:?Set ANDROID_HOME to Android SDK root (android-35, build-tools 34.0.0)}"
: "${ANDROID_NDK_ROOT:?Set ANDROID_NDK_ROOT to Android NDK r26b}"
: "${QT6_HOST_DIR:?Set QT6_HOST_DIR to Qt 6.8.3 gcc_64 host directory}"
: "${QT6_ANDROID_ARM64_DIR:?Set QT6_ANDROID_ARM64_DIR to Qt 6.8.3 android_arm64_v8a directory}"

DEPS_DIR="${PHANTOM_ANDROID_DEPS_DIR:-$ROOT/build/android-deps/arm64-v8a}"
BUILD_DIR="$ROOT/build/native_app_android_arm64"
SMOKE_DIR="$ROOT/build/android_smoke_arm64"
DIST_DIR="$ROOT/dist/android"
KEYSTORE_DIR="${PHANTOM_KEYSTORE_DIR:-$HOME/.phantom-signing}"
KEYSTORE_PATH="$KEYSTORE_DIR/phantom-local-dev.jks"
KEY_ALIAS="${PHANTOM_KEY_ALIAS:-phantom-dev}"
export PHANTOM_ANDROID_VERSION_CODE="${PHANTOM_ANDROID_VERSION_CODE:-${PHANTOM_BUILD_NUMBER:-109}}"
[[ "$PHANTOM_ANDROID_VERSION_CODE" =~ ^[1-9][0-9]*$ ]] || { echo "Invalid Android version code" >&2; exit 2; }
VERSION_BASE="$(sed -nE 's/^project\(djfila_studio VERSION ([0-9.]+).*/\1/p' "$ROOT/native_app/CMakeLists.txt")"
test -n "$VERSION_BASE"
SOURCE_COMMIT="${PHANTOM_SOURCE_COMMIT:-$(git -C "$ROOT" rev-parse HEAD 2>/dev/null || echo unknown)}"
SOURCE_COMMIT="$(printf '%s' "$SOURCE_COMMIT" | tr '[:upper:]' '[:lower:]')"
SHORT_COMMIT="${SOURCE_COMMIT:0:12}"
BUILD_ID="${VERSION_BASE}+${PHANTOM_ANDROID_VERSION_CODE}.g${SHORT_COMMIT}"
VERSION_NAME="${PHANTOM_ANDROID_VERSION_NAME:-$BUILD_ID}"
BUILD_TOOLS="$ANDROID_HOME/build-tools/34.0.0"

echo "=== 1. Toolchain Verification ($BUILD_ID) ==="
"$JAVA_HOME/bin/java" -version
test -x "$QT6_ANDROID_ARM64_DIR/bin/qt-cmake"
test -x "$QT6_HOST_DIR/bin/androiddeployqt"
test -f "$ANDROID_NDK_ROOT/build/cmake/android.toolchain.cmake"
test -x "$BUILD_TOOLS/aapt2"
test -x "$BUILD_TOOLS/apksigner"
test -f "$DEPS_DIR/lib/libcrypto.so" || test -f "$DEPS_DIR/lib/libcrypto_3.so"
test -f "$DEPS_DIR/lib/libsqlite3.so" || test -f "$DEPS_DIR/lib/libsqlite3.a"

export GRADLE_OPTS="${GRADLE_OPTS:--Xmx1536m -Dorg.gradle.daemon=false}"

echo "=== 2. Isolated Qt/QML Android Smoke Test (org.filadj.smoke) ==="
"$QT6_ANDROID_ARM64_DIR/bin/qt-cmake" \
  -S "$ROOT/scripts/android_smoke_test" \
  -B "$SMOKE_DIR" \
  -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DQT_HOST_PATH="$QT6_HOST_DIR" \
  -DANDROID_NDK="$ANDROID_NDK_ROOT" \
  -DANDROID_SDK_ROOT="$ANDROID_HOME" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-28
cmake --build "$SMOKE_DIR" --target apk

echo "=== 3. Configure & Build Native PHANTOM ARM64 APK (org.filadj.studio) ==="
"$QT6_ANDROID_ARM64_DIR/bin/qt-cmake" \
  -S "$ROOT/native_app" \
  -B "$BUILD_DIR" \
  -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DQT_HOST_PATH="$QT6_HOST_DIR" \
  -DANDROID_NDK="$ANDROID_NDK_ROOT" \
  -DANDROID_SDK_ROOT="$ANDROID_HOME" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-28 \
  -DCMAKE_FIND_ROOT_PATH="$DEPS_DIR" \
  -DOPENSSL_ROOT_DIR="$DEPS_DIR" \
  -DPHANTOM_ANDROID_DEPS_DIR="$DEPS_DIR" \
  -DDJFILA_LIBAV=ON \
  -DPHANTOM_BUILD_NUMBER="$PHANTOM_ANDROID_VERSION_CODE" \
  -DPHANTOM_SOURCE_COMMIT="$SOURCE_COMMIT" \
  -DPHANTOM_ANDROID_VERSION_CODE="$PHANTOM_ANDROID_VERSION_CODE" \
  -DPHANTOM_ANDROID_VERSION_NAME="$VERSION_NAME"

cmake --build "$BUILD_DIR" --target apk

RAW_APK="$(find "$BUILD_DIR/android-build/build/outputs/apk" -name '*.apk' | head -n 1)"
test -f "$RAW_APK"

echo "=== 4. Sign with Dedicated Local PHANTOM Keystore ==="
umask 077
mkdir -p "$KEYSTORE_DIR" "$DIST_DIR"
if [ ! -f "$KEYSTORE_PATH" ]; then
  echo "Creating dedicated local PHANTOM development keystore at $KEYSTORE_PATH..."
  "$JAVA_HOME/bin/keytool" -genkeypair -v \
    -keystore "$KEYSTORE_PATH" \
    -alias "$KEY_ALIAS" \
    -keyalg RSA -keysize 2048 -validity 10000 \
    -storepass "${PHANTOM_KS_PASS:-phantom-local-dev}" \
    -keypass "${PHANTOM_KS_PASS:-phantom-local-dev}" \
    -dname "CN=PHANTOM Local Dev, OU=Audio, O=PHANTOM, L=Local, C=US"
fi

ALIGNED_APK="$BUILD_DIR/PHANTOM-$VERSION_BASE-$PHANTOM_ANDROID_VERSION_CODE-arm64-aligned.apk"
SIGNED_APK="$DIST_DIR/PHANTOM-$VERSION_BASE-$PHANTOM_ANDROID_VERSION_CODE-arm64-v8a.apk"
"$BUILD_TOOLS/zipalign" -f -p 4 "$RAW_APK" "$ALIGNED_APK"
"$BUILD_TOOLS/apksigner" sign \
  --ks "$KEYSTORE_PATH" \
  --ks-key-alias "$KEY_ALIAS" \
  --ks-pass "pass:${PHANTOM_KS_PASS:-phantom-local-dev}" \
  --key-pass "pass:${PHANTOM_KS_PASS:-phantom-local-dev}" \
  --out "$SIGNED_APK" \
  "$ALIGNED_APK"

echo "=== 5. Verify APK Integrity, ABI, Badging & Certs ==="
BADGING="$DIST_DIR/$(basename "$SIGNED_APK").badging.txt"
"$BUILD_TOOLS/aapt2" dump badging "$SIGNED_APK" > "$BADGING"
grep -E "package: name='org\.filadj\.studio' versionCode='$PHANTOM_ANDROID_VERSION_CODE'" "$BADGING"
grep -F "versionName='$VERSION_NAME'" "$BADGING"
grep -E 'sdkVersion:|targetSdkVersion:|native-code:' "$BADGING"
grep -F "application-label:'PHANTOM'" "$BADGING"
python3 "$ROOT/scripts/verify-android-package.py" "$SIGNED_APK"
"$BUILD_TOOLS/apksigner" verify --verbose --print-certs "$SIGNED_APK" | tee "$SIGNED_APK.signer.txt"
unzip -l "$SIGNED_APK" | grep 'lib/arm64-v8a/'
(cd "$DIST_DIR" && sha256sum "$(basename "$SIGNED_APK")" | tee "$(basename "$SIGNED_APK").sha256")
(cd "$DIST_DIR" && sha256sum -c "$(basename "$SIGNED_APK").sha256")

# Atomic newest-two retention in dist/android
ls -1t "$DIST_DIR"/PHANTOM-*-arm64-v8a.apk 2>/dev/null | tail -n +3 | xargs -r rm -f --
echo "SUCCESS: Verified native PHANTOM ARM64 APK staged at $SIGNED_APK ($BUILD_ID)"
