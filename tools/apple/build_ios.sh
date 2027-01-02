#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SDK="${B3_IOS_SDK:-iphoneos}"
CONFIG="${B3_IOS_CONFIG:-Release}"
BUILD_DIR="${B3_IOS_BUILD_DIR:-$ROOT/apple/build-$SDK}"
SDL3_ROOT="${B3_SDL3_ROOT:-$ROOT/ext/SDL3-3.4.2}"
JOBS="${JOBS:-$(sysctl -n hw.ncpu)}"

if [ ! -d "$SDL3_ROOT" ]; then
  echo "SDL3 source tree not found at $SDL3_ROOT" >&2
  echo "Download SDL3 3.4.2 to $SDL3_ROOT or set B3_SDL3_ROOT." >&2
  exit 1
fi

cmake -S "$ROOT/apple" -B "$BUILD_DIR" -G Xcode   -DCMAKE_SYSTEM_NAME=iOS   -DCMAKE_OSX_SYSROOT="$SDK"   -DCMAKE_OSX_ARCHITECTURES=arm64   -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0   -DSDL3_ROOT="$SDL3_ROOT"

cmake --build "$BUILD_DIR" --config "$CONFIG" --   -sdk "$SDK"   -jobs "$JOBS"   CODE_SIGNING_ALLOWED=NO   CODE_SIGNING_REQUIRED=NO   CODE_SIGN_IDENTITY=""

APP_PATH="$BUILD_DIR/$CONFIG-$SDK/Burnout3Native.app"
echo "Built unsigned app: $APP_PATH"

if [ "${B3_IOS_PACKAGE_IPA:-0}" = "1" ]; then
  STAGE="$BUILD_DIR/ipa-stage"
  rm -rf "$STAGE"
  mkdir -p "$STAGE/Payload"
  cp -R "$APP_PATH" "$STAGE/Payload/"
  IPA_OUT="$BUILD_DIR/Burnout3Native-$SDK-unsigned.ipa"
  (cd "$STAGE" && zip -qry "$IPA_OUT" Payload)
  echo "Packaged unsigned IPA: $IPA_OUT"
fi
