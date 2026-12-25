#!/usr/bin/env bash
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
PORT=$(cd "$HERE/../.." && pwd)
"$HERE/setup_sdk.sh"
source <("$HERE/setup_sdk.sh" | tail -2 | sed 's/^/export /')
export B3_SDL3_ROOT=${B3_SDL3_ROOT:-$PORT/ext/SDL3-3.4.2}
export ANDROID_SDK_ROOT ANDROID_HOME
cd "$PORT/android"
if [ ! -f gradlew ]; then
  curl -fsSL -o gradlew https://raw.githubusercontent.com/gradle/gradle/v8.9.0/gradlew
  chmod +x gradlew
  mkdir -p gradle/wrapper
  curl -fsSL -o gradle/wrapper/gradle-wrapper.properties \
    https://raw.githubusercontent.com/gradle/gradle/v8.9.0/gradle/wrapper/gradle-wrapper.properties
  curl -fsSL -o gradle/wrapper/gradle-wrapper.jar \
    https://raw.githubusercontent.com/gradle/gradle/v8.9.0/gradle/wrapper/gradle-wrapper.jar
fi
./gradlew --no-daemon assembleRelease
APK=$(find app/build/outputs/apk/release -name '*.apk' | head -1)
test -n "$APK"
mkdir -p /opt/cursor/artifacts
cp "$APK" /opt/cursor/artifacts/burnout3-rg-rotate-arm64.apk
SO=$(find app/build/intermediates -path '*/lib/arm64-v8a/libmain.so' 2>/dev/null | head -1)
if [ -z "$SO" ]; then SO=$(find app/build -path '*/arm64-v8a/libmain.so' | head -1); fi
if [ -n "$SO" ]; then
  unzip -l /opt/cursor/artifacts/burnout3-rg-rotate-arm64.apk | rg 'lib/arm64-v8a/' || true
  NDK="${ANDROID_NDK_HOME:-${ANDROID_SDK_ROOT:-}/ndk/26.1.10909125}"
  llvm-readelf -d "$SO" 2>/dev/null | rg NEEDED || \
    "$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf" -d "$SO" | rg NEEDED || true
  ls -la "$SO"
  file "$SO"
fi
echo "APK: /opt/cursor/artifacts/burnout3-rg-rotate-arm64.apk"