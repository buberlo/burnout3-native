# Android (ARM64)

This guide covers building, installing, and configuring the generic Android ARM64 (`arm64-v8a`) port.

## Requirements

- **Device:** Android 12 or newer (API 31+), `arm64-v8a` CPU, Vulkan 1.1 GPU (Mali or Adreno).
- **Build host:** Linux or macOS with JDK 17, Android SDK (Platform 34, Build-Tools 34.0.0), Android NDK `26.1.10909125`, CMake `3.22.1`, and SDL3 `3.4.2` source tree.

## Building from Source

1. Fetch the SDL3 3.4.2 source tree:

```bash
mkdir -p ext
curl -fsSL https://github.com/libsdl-org/SDL/releases/download/release-3.4.2/SDL3-3.4.2.tar.gz | tar -xz -C ext
```

2. Build the ARM64 release APK:

```bash
cd android
./gradlew assembleRelease
```

Output APK: `android/app/build/outputs/apk/release/app-release.apk`.

### Optional Gradle Properties

| Property | Default | Description |
|---|---|---|
| `-PB3_ANDROID_ARCH_FLAGS="..."` | `-march=armv8-a` | Target CPU architecture/tuning flags |
| `-PB3_ANDROID_THINLTO=ON\|OFF` | `ON` | Enable or disable ThinLTO linking |
| `-PB3_ANDROID_APP_ID=...` | `com.b3port.burnout3` | Override Android application ID |

## Installing and Supplying Game Data

1. Install the APK via `adb install -r android/app/build/outputs/apk/release/app-release.apk` or directly on the device.
2. Place your legally dumped US `SLUS-21050` `.iso`, `.chd`, or extracted disc folder in one of the auto-discovered locations:
   - `/sdcard/PS2/`
   - `/sdcard/Burnout3/`
   - `/sdcard/Download/`
3. On first launch, approve the storage permission prompt so the app can read your disc image.

## Runtime Architecture & Vulkan Notes

- **In-process renderer (`B3_STATIC_RENDER=1`):** The native game runtime and `b3gfx` Vulkan renderer are compiled into `libmain.so` and run in-process without `fork`/`exec` or a separate `libb3render.so`.
- **Mali / Adreno Vulkan compatibility:**
  - `direct_swap` is disabled in `render_scaled()` so `RGBA16F` + depth pipelines never execute inside an 8-bit swapchain render pass.
  - Optional Vulkan features unavailable on mid-range mobile GPUs (`depthClamp`, `shaderClipDistance`, `dualSrcBlend`) are opted out cleanly.
  - `B3_CAR_ENV=sky` paired with `car_reflections=2` provides Fresnel sky/horizon reflections on car bodies and glass without per-frame cubemap render passes.
- **CPU & Audio:**
  - `B3_PS2_FLOAT=1` is kept enabled for bit-exact collision and road physics, paired with bit-exact AArch64 NEON VU0 paths.
  - `B3_SPU2_SPLIT=1` runs the 48-voice SPU2 mixer on efficiency cores while the game and render threads are pinned to high-capacity cores automatically detected via `/sys/devices/system/cpu/`.
  - AAudio uses a cushioned adaptive queue (`kLateFrames=4800`, `kAdaptTarget=8640`) with exact `1.00x` rate tracking (`kMaxAdjust=0.005`).

## Controllers

`GameActivity` forwards both `SOURCE_GAMEPAD` and `SOURCE_CLASS_JOYSTICK` motion events to SDL3, and `input_keys_sdl.h` includes fallback handling for `AXIS_GAS` and `AXIS_BRAKE` triggers. Standard Bluetooth/USB controllers (Xbox, DualSense, DualShock 4, 8BitDo, Backbone, etc.) work out of the box.

## Customizing Settings & Profiles

Place `device_profile.ini` or `android_launch.env` in the app's user directory (`/data/data/com.b3port.burnout3/files/b3port/native/`) to override graphics settings or environment variables. See [device-profiles.md](device-profiles.md).

## Troubleshooting

- View live logs with `adb logcat -s b3native SDL`.
- If you see a black screen on first launch, verify that All Files Access was granted in Android App Settings and that your disc image is valid US `SLUS-21050`.
