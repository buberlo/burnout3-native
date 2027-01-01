# Burnout 3: Takedown — Multi-Platform Static Recompilation

Native static recompilation port of *Burnout 3: Takedown* (PlayStation 2, US retail `SLUS-21050`) built on [u0rhs/burnout3-native](https://github.com/u0rhs/burnout3-native), extended for **macOS**, **iOS (iPhone)**, **iPadOS (iPad)**, and **Android (ARM64)** alongside upstream Linux and Windows support.

> **No game data is included in this repository.** You must supply your own legally dumped *Burnout 3: Takedown* PlayStation 2 disc image (`.iso`, `.chd`) or extracted disc folder.

## Supported Platforms

| Platform | Architecture | Graphics Backend | Audio Backend | Status |
|---|---|---|---|---|
| **macOS** | Apple Silicon (`arm64`) | Metal (via SDL3 GPU) | CoreAudio (via SDL3) | Supported, CI tested |
| **iOS (iPhone)** | `arm64` (iOS 15.0+) | Metal (via SDL3 GPU) | CoreAudio (via SDL3) | Unsigned CI build; device testing pending |
| **iPadOS (iPad)** | `arm64` (iPadOS 15.0+) | Metal (via SDL3 GPU) | CoreAudio (via SDL3) | Unsigned CI build; device testing pending |
| **Android** | `arm64-v8a` (API 31+) | Vulkan 1.1 (via SDL3 GPU) | AAudio (via SDL3) | Supported, CI tested & hardware verified |
| **Linux** | `x86_64` / `arm64` | Vulkan (via SDL3 GPU) | PipeWire / PulseAudio / ALSA | Upstream supported, CI tested |
| **Windows** | `x86_64` | D3D12 / Vulkan (via SDL3 GPU) | WASAPI (via SDL3) | Upstream supported |

## Requirements

- A legally dumped US PlayStation 2 disc of *Burnout 3: Takedown* (`SLUS-21050`, `ISO`, `CHD`, or extracted directory containing `SLUS_210.50`, `DATA/`, `TRACKS/`, `PVEH/`).
- **macOS:** Apple Silicon Mac (M1 or later), macOS 13+, Xcode Command Line Tools, Homebrew (`brew install make sdl3 pkg-config`).
- **iOS / iPadOS:** Xcode 15+ on macOS, CMake 3.22+, SDL3 3.4.2 source tree, iPhone or iPad running iOS/iPadOS 15.0+ (for sideloading unsigned builds).
- **Android:** Android 12+ (API 31) ARM64 device with Vulkan 1.1 support; Android NDK `26.1.10909125`, CMake `3.22.1`, JDK 17, and SDL3 3.4.2 source tree for building from source.

## Quick Start

### macOS (Apple Silicon)

```bash
brew install make sdl3 pkg-config
gmake CXX=clang++ -j"$(sysctl -n hw.ncpu)" mac-tests
tools/mac/native.sh /path/to/Burnout3.iso
```

To build a standalone `.app` and `.dmg`, run `tools/release/package_mac.sh`. See [docs/apple.md](docs/apple.md) and [docs/mac.md](docs/mac.md).

### iOS (iPhone) & iPadOS (iPad)

```bash
mkdir -p ext
curl -fsSL https://github.com/libsdl-org/SDL/releases/download/release-3.4.2/SDL3-3.4.2.tar.gz | tar -xz -C ext
B3_IOS_PACKAGE_IPA=1 bash tools/apple/build_ios.sh
```

1. Sideload the resulting unsigned `.ipa` using Xcode, AltStore, or SideStore.
2. Open the **Files** app on iPhone/iPad (or Finder on macOS) and copy your `SLUS-21050` `.iso`, `.chd`, or extracted disc folder into **On My iPhone / iPad > Burnout 3**.
3. Launch the app in landscape orientation with a paired MFi, Xbox, DualSense, or DualShock 4 controller (iPadOS also supports hardware keyboards and pointer input).

See [docs/apple.md](docs/apple.md) for full instructions.

### Android (ARM64)

```bash
mkdir -p ext
curl -fsSL https://github.com/libsdl-org/SDL/releases/download/release-3.4.2/SDL3-3.4.2.tar.gz | tar -xz -C ext
cd android
./gradlew assembleRelease
```

1. Install `android/app/build/outputs/apk/release/app-release.apk` on an ARM64 Android 12+ device.
2. Grant storage access when prompted on first launch.
3. Place your legally dumped `.iso`, `.chd`, or extracted disc folder in `/sdcard/PS2/` or `/sdcard/Burnout3/`.

See [docs/android.md](docs/android.md) for details.

### Linux

```bash
make test -j"$(nproc)"
```

See [docs/BUILDING.md](docs/BUILDING.md) for full Linux and Windows build instructions.

## Game Data Locations

| Platform | Default Disc / ISO Search Path | User Data (Saves, Settings, Logs) |
|---|---|---|
| **macOS** | Configured in launcher or `B3_GAME_DIR` | `~/Library/Application Support/b3port/native/` |
| **iOS / iPadOS** | App `Documents/` or `Documents/game/` | App `Documents/b3port/native/` |
| **Android** | `/sdcard/PS2/`, `/sdcard/Burnout3/`, `/sdcard/Download/` | App internal storage `b3port/native/` |
| **Linux** | Configured in launcher or `B3_GAME_DIR` | `${XDG_DATA_HOME:-~/.local/share}/b3port/native/` |

You can override the disc path on any platform with the `B3_GAME_DIR` environment variable.

## Controls

- **Controllers (all platforms):** PlayStation DualSense / DualShock 4, Xbox Wireless, Nintendo Switch Pro, MFi, and generic HID / Android gamepads via SDL3.
  - Default PlayStation layout on mobile: `Cross` / `R2` Accelerate, `Square` / `L2` Brake, `R1` Boost, `Circle` Aftertouch / Back, `Triangle` Camera, `Start` Pause.
  - Android input routing supports both standard `SOURCE_GAMEPAD` and combined `SOURCE_CLASS_JOYSTICK` devices as well as `AXIS_GAS` / `AXIS_BRAKE` triggers.
- **Keyboard & Pointer (macOS, iPadOS, Linux, Windows):** Full keyboard bindings and pointer navigation in menus; customizable in the in-game PC Settings menu.

## Settings & Device Profiles

Settings are stored in `pc_settings.ini` inside the platform user data directory. Mobile builds support layered device profiles without modifying source code:

- Select a built-in profile via `B3_DEVICE_PROFILE`: `mobile-balanced` (default on Android), `mobile-performance`, `mobile-quality`, or `apple-mobile` (default on iOS/iPadOS).
- Override any setting or runtime environment variable by placing a `device_profile.ini` file in the user data directory (or pointing `B3_DEVICE_PROFILE_FILE` to it).

See [docs/device-profiles.md](docs/device-profiles.md) for the full schema.

## Performance Notes

- **Bit-exact PS2 float physics (`B3_PS2_FLOAT=1`):** Always enabled to preserve exact road and collision physics; ARM64 builds use bit-exact NEON VU0 paths (`clamp255`, `far_lanes`) and AOT VU0 codegen.
- **Split SPU2 audio thread (`B3_SPU2_SPLIT=1`):** Offloads 48-voice ADPCM mixing and reverb to a background thread (pinned to efficiency cores on Android) with exact 1.00x rate tracking.
- **Mobile GPU defaults:** `car_reflections=2` (Fresnel sky/horizon reflections with `B3_CAR_ENV=sky`), `direct_swap=false` on Android for Mali Vulkan compatibility, and configurable `render_scale`.

## Troubleshooting

- **Game does not find disc data:** Confirm your file is a valid US `SLUS-21050` `.iso`, `.chd`, or extracted folder containing `SLUS_210.50`, and verify storage permissions on Android or Files app placement on iOS/iPadOS.
- **Android controller triggers or axes not responding:** Ensure the controller is paired before launching; check `adb logcat -s b3native SDL` for controller enumeration logs.
- **macOS Gatekeeper warning on unsigned builds:** Run `xattr -dr com.apple.quarantine "/Applications/Burnout 3 Native.app"` or allow the app in **System Settings > Privacy & Security**.

## Documentation

- [docs/apple.md](docs/apple.md) — macOS, iOS, and iPadOS build & usage guide
- [docs/android.md](docs/android.md) — Android ARM64 build, Vulkan, and controller guide
- [docs/device-profiles.md](docs/device-profiles.md) — Device profile configuration & overrides
- [docs/architecture.md](docs/architecture.md) — High-level runtime and renderer architecture
- [docs/BUILDING.md](docs/BUILDING.md) — Upstream desktop build guide
- [docs/PLAYING.md](docs/PLAYING.md) — Player guide and settings reference
- [CONTRIBUTING.md](CONTRIBUTING.md) — Contribution guidelines
- [CHANGELOG.md](CHANGELOG.md) — Release history

## Credits & License

Built on the upstream static recompilation project **[u0rhs/burnout3-native](https://github.com/u0rhs/burnout3-native)** and its contributors. Licensed under the terms in [LICENSE](LICENSE) and [LICENSING.md](LICENSING.md). *Burnout 3: Takedown* is a trademark of Criterion Games / Electronic Arts; this project is an independent, non-commercial technical preservation effort containing no copyrighted game assets.
