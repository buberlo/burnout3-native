#!/usr/bin/env bash
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
PORT=$(cd "$HERE/../.." && pwd)
SDK_ROOT=${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$PORT/build/android/sdk}}
NDK_VER=${B3_ANDROID_NDK:-26.1.10909125}
SDL_VER=3.4.2
SDL_SHA256=ef39a2e3f9a8a78296c40da701967dd1b0d0d6e267e483863ce70f8a03b4050c
mkdir -p "$SDK_ROOT"
if [ ! -x "$SDK_ROOT/cmdline-tools/latest/bin/sdkmanager" ]; then
  TMP=$(mktemp -d)
  curl -fsSL -o "$TMP/cmdline-tools.zip" "https://dl.google.com/android/repository/commandlinetools-linux-11076708_latest.zip"
  unzip -q "$TMP/cmdline-tools.zip" -d "$TMP"
  mkdir -p "$SDK_ROOT/cmdline-tools/latest"
  mv "$TMP/cmdline-tools/bin" "$TMP/cmdline-tools/lib" "$SDK_ROOT/cmdline-tools/latest/"
  rm -rf "$TMP"
fi
export ANDROID_SDK_ROOT="$SDK_ROOT"
export ANDROID_HOME="$SDK_ROOT"
yes | "$SDK_ROOT/cmdline-tools/latest/bin/sdkmanager" --sdk_root="$SDK_ROOT" --licenses >/dev/null || true
yes | "$SDK_ROOT/cmdline-tools/latest/bin/sdkmanager" --sdk_root="$SDK_ROOT" \
  "platform-tools" "platforms;android-31" "platforms;android-34" "build-tools;34.0.0" "ndk;$NDK_VER" >/dev/null || true
SDL_DST="$PORT/ext/SDL3-$SDL_VER"
if [ ! -f "$SDL_DST/CMakeLists.txt" ]; then
  mkdir -p "$PORT/ext"
  TGZ="$PORT/build/android/SDL3-$SDL_VER.tar.gz"
  mkdir -p "$(dirname "$TGZ")"
  curl -fsSL -o "$TGZ" "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VER/SDL3-$SDL_VER.tar.gz"
  echo "$SDL_SHA256  $TGZ" | sha256sum --check
  rm -rf "$SDL_DST"
  mkdir -p "$SDL_DST"
  tar -xzf "$TGZ" -C "$SDL_DST" --strip-components=1
fi
if [ ! -f "$PORT/android/gradlew" ]; then
  (cd "$PORT/android" && curl -fsSL -o gradle/wrapper/gradle-wrapper.jar \
    https://raw.githubusercontent.com/gradle/gradle/v8.9.0/gradle/wrapper/gradle-wrapper.jar)
fi
cat >"$PORT/android/local.properties" <<EOF
sdk.dir=$SDK_ROOT
ndk.dir=$SDK_ROOT/ndk/$NDK_VER
EOF
echo "ANDROID_SDK_ROOT=$SDK_ROOT"
echo "B3_SDL3_ROOT=$SDL_DST"