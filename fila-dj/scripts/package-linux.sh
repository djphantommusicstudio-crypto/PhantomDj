#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
build=build/native_app_linux
name=PHANTOM-0.7.0-109-linux-$(uname -m)-musl
test "$(uname -s)" = Linux
test -f /etc/alpine-release
mkdir -p dist
stage=$(mktemp -d build/release.XXXXXX)
cmake --install "$build" --prefix "$stage/$name"
ln -sf djfila_studio "$stage/$name/phantom_studio"
printf '%s\n' 'PHANTOM 0.7.0 build 109 (Command the Sound) · native engineering build' \
  'Requires Alpine Linux with Qt 6.8.3 (qtbase, qtdeclarative, qtmultimedia, platform and audio plugins), OpenSSL 3 (libcrypto), SQLite and local ffmpeg/ffprobe.' \
  'Keep qml_stage beside djfila_studio / phantom_studio. 100% offline — no web server required.' > "$stage/$name/README.txt"
QT_QPA_PLATFORM=offscreen "$stage/$name/phantom_studio" --check-startup
tar -czf "dist/$name.tar.gz" -C "$stage" "$name"
sha256sum "dist/$name.tar.gz" > "dist/$name.tar.gz.sha256"
