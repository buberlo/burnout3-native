# Android build (quick reference)

**arm64-v8a** APK for Android 12 (API 31), tuned for **Anbernic RG Rotate**. Full documentation: [docs/ANDROID_RG_ROTATE.md](../docs/ANDROID_RG_ROTATE.md).

## Legal

The APK contains **no game data**. You must provide your own **SLUS-21050** NTSC-U disc image.

## Build (Linux)

```bash
tools/android/setup_sdk.sh
export ANDROID_SDK_ROOT=build/android/sdk
export ANDROID_HOME="$ANDROID_SDK_ROOT"
export B3_SDL3_ROOT=ext/SDL3-3.4.2
tools/android/build_apk.sh
```

Or:

```bash
cd android && ./gradlew assembleRelease
```

Output: `android/app/build/outputs/apk/release/app-release.apk`

Native **Release**: `-O3 -march=armv8.2-a+dotprod -mtune=cortex-a75 -flto=thin` (see `app/src/main/cpp/CMakeLists.txt`).

## Install

```bash
adb install -r app-release.apk
```

Copy **your** ISO to:

`/sdcard/PS2/Burnout 3 - Takedown (USA).iso`

## Defaults (profile v7)

On first launch, `pc_settings.ini` gets **Authentic PS2 Sweet Spot**: `render_scale=70`, bloom + full PS2 effects, `ps2_reflection_map=true`, `car_reflections=0`. Details in the main Android guide.

## Logcat

```bash
adb logcat -s b3native | rg 'b3prof|b3fps|b3gpu'
```

User data: `adb shell run-as com.b3port.burnout3`

## Optimization history

[docs/RG_ROTATE_OPTIMIZATION_LOG.md](../docs/RG_ROTATE_OPTIMIZATION_LOG.md)