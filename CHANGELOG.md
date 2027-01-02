# Changelog

## [1.6.1-multiplatform] - 2027-01-01

### Added
- **iOS (iPhone) and iPadOS (iPad) support** (`apple/CMakeLists.txt`, `apple/ios/`, `tools/apple/build_ios.sh`): Universal `arm64` app bundle using native Metal via SDL3 `SDL_GPU`, landscape full-screen UI, Files app document sharing for user-supplied disc images, MFi/Xbox/DualSense controller support, and iPadOS keyboard/pointer input.
- **Generic Android ARM64 port** (`android/`, `tools/android/`): Vulkan 1.1 renderer via SDL3, in-process static renderer (`B3_STATIC_RENDER=1`), automatic big/little CPU core affinity, auto-discovery of user disc images, and `GameActivity` motion/key routing for generic Android gamepads and `AXIS_GAS`/`AXIS_BRAKE` triggers.
- **Device Profile system** (`include/b3settings/device_profile.h`): Built-in `mobile-balanced`, `mobile-performance`, `mobile-quality`, and `apple-mobile` presets plus runtime `device_profile.ini` and `B3_DEVICE_PROFILE` overrides.
- **Multi-platform CI and Release workflows** (`.github/workflows/ci.yml`, `.github/workflows/release.yml`): Automated builds and tests for Linux, macOS, iOS/iPadOS (unsigned), and Android ARM64 (unsigned) without game data.
- **Platform documentation:** `docs/apple.md`, `docs/android.md`, `docs/device-profiles.md`, `docs/architecture.md`, and updated `README.md`.

### Fixed & Optimized
- Disabled `direct_swap` in `render_scaled()` on Android to resolve Mali Vulkan render-pass attachment mismatches.
- Added bit-exact AArch64 NEON paths for VU0 `clamp255`/`far_lanes` and `scene_capture` block comparison while keeping `B3_PS2_FLOAT=1` enabled for exact collision physics.
- Enabled split-thread SPU2 mixing (`B3_SPU2_SPLIT=1`) on mobile with exact `1.00x` AAudio rate tracking and adaptive cushion tuning.
- Added thread-safe `InprocRecord` buffer pooling and overlap-safe fast-path `memcpy_`/`memmove_`/`memcmp_`.
- Guarded macOS-only `<net/route.h>` calls in `src/native/port_map.cpp` for iOS SDK compatibility.
