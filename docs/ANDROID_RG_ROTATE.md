# Android ARM64 port — Anbernic RG Rotate

Complete guide to building, installing, and tuning the native **Burnout 3: Takedown** port on **Android 12 (API 31)** for the **Anbernic RG Rotate** handheld and similar **arm64-v8a** Vulkan 1.1 devices.

## Overview and upstream credit

This Android branch is part of the [**burnout3-native**](https://github.com/u0rhs/burnout3-native) project: a static recompilation of *Burnout 3: Takedown* (PS2, **SLUS-21050**, NTSC-U) into portable C++, with a custom renderer and platform layer. There is **no PlayStation 2 emulator** and **no retail PS2 binary** in the tree.

| What you get from this repo | What you must supply yourself |
|:--|:--|
| Port source, Android Gradle project, shaders, build scripts | A **legally dumped** copy of **SLUS-21050** as a disc image (e.g. `.iso`) |
| MIT-licensed port code and documentation | Any BIOS, keys, saves, or personal paths — **not** distributed here |

**Disc verification:** USA retail ISO CRC32 **`BEBF8793`** is commonly cited for SLUS-21050; use your own dump tools to confirm you own the matching disc.

**Legal:** You are responsible for complying with copyright law in your jurisdiction. This port does not include EA or Sony intellectual property.

## Target hardware: Anbernic RG Rotate

| Component | Specification |
|:--|:--|
| SoC | Unisoc Tiger T618 |
| CPU | 2× Cortex-A75 @ 1.87 GHz + 6× Cortex-A55 |
| GPU | Mali-G52 MP2, **Vulkan 1.1** |
| RAM | 2.5 GB (shared with GPU) |
| Display | 720×720, 1:1, **60 Hz** |
| OS | Android 12 (**API 31**) |

The port targets **arm64-v8a** only (`minSdk` / `targetSdk` 31). It is developed and benchmarked on the RG Rotate but may run on other Mali-G52 or Tiger T618 devices with similar constraints.

## Architecture (Android layer)

```
┌─────────────────────────────────────────────────────────────┐
│  Burnout3Activity → SDL3 (window, input, Vulkan SDL_GPU)     │
│  android_entry.cpp → native_play (same game as desktop)      │
└─────────────────────────────────────────────────────────────┘
         │                              │
         ▼                              ▼
  b3settings/android_defaults.h    b3gfx (Vulkan via SDL_GPU)
  rg_rotate_profile.version        Mali-tuned bloom / motion / env
         │                              │
         ▼                              ▼
  pc_settings.ini (user dir)       [b3prof] [b3fps] [b3gpu] [b3hot]
```

### Thread and CPU layout

- **Game thread** and **render thread** pin to the two **big** cores (`cpu6` / `cpu7` on typical T618 layouts).
- **SPU2 / audio** work is offloaded to **little** cores (`cpu0`–`cpu5`) after RWA init to reduce big-core contention.
- **VU0** hot paths use AOT-generated microprograms with Android-specific compile flags (see optimization log).

### Configuration hooks (user data directory)

Paths are under the app internal storage; logcat prints `b3native: user_dir=…` on startup.

| File | Purpose |
|:--|:--|
| `pc_settings.ini` | Graphics and gameplay settings (same schema as desktop PC SETTINGS) |
| `rg_rotate_profile.version` | Stamp; when below built-in `kRgRotateProfileVersion`, RG defaults are merged in |
| `android_launch.env` | `KEY=VALUE` lines applied with `setenv` before each launch / in-process restart |
| `android_args.txt` | Extra `native_play` CLI tokens (one argument per whitespace-separated word per line) |
| `b3port/native/launcher.ini` | Optional `game_dir` override for ISO location |

### Built-in profilers (always or opt-in)

| Tag | Cadence | Measures |
|:--|:--|:--|
| `[b3fps]` | ~2 s | Display frame rate |
| `[b3prof]` | every 600 VBlanks | `guest`, `vu0`, hook, audio, `wait` (ms); uses AArch64 `cntvct_el0` |
| `[b3gpu]` | every 120 frames | `scene_ms`, `bloom_ms`, `refl_ms`, `motion_ms`, `post_ms`, `present_ms` |
| `[b3hot]` | with `B3_HOT_PROF=1` | Hotspot sampling on game thread + VU0 entry hits |

Capture:

```bash
adb logcat -s b3native | rg 'b3prof|b3fps|b3gpu|b3gfx'
```

## Building the APK

### Requirements (Linux host)

- JDK 11+
- ~8 GB free disk (Android SDK, NDK r26c, SDL 3.4.2 source, native objects)
- `curl`, `unzip`, `python3`

### One-shot (recommended)

```bash
tools/android/setup_sdk.sh
export ANDROID_SDK_ROOT=build/android/sdk
export ANDROID_HOME="$ANDROID_SDK_ROOT"
export B3_SDL3_ROOT=ext/SDL3-3.4.2
tools/android/build_apk.sh
```

### Manual Gradle

```bash
cd android
./gradlew assembleRelease
```

Ensure `android/local.properties` contains `sdk.dir` and `ndk.dir` (created by `setup_sdk.sh`).

### Native compiler flags (Release `libmain.so`)

From `android/app/src/main/cpp/CMakeLists.txt`:

- **C/C++:** `-O3 -march=armv8.2-a+dotprod -mtune=cortex-a75 -fomit-frame-pointer -fno-plt -fvisibility=hidden -fno-math-errno -ffunction-sections -fdata-sections`
- **Link:** `-flto=thin` (Thin LTO when supported), `--gc-sections`, stripped shared library

The APK can be **debuggable** for `adb shell run-as` while native code is still **Release**-optimized.

### Renderer

- **SDL_GPU** with **Vulkan 1.1** backend on device.
- On Mali-G52, optional Vulkan features may be disabled at device creation so `SDL_CreateGPUDevice` succeeds (`depthClamp`, clip distance, etc. — see logcat `SDL` / `GPU` categories).
- Renderer is linked **in-process** (`B3_ANDROID_STATIC_RENDER`); there is no separate `libb3render.so`.

## Installation on device

1. **Install the APK**

   ```bash
   adb install -r app-release.apk
   ```

2. **Place your ISO** (you must own the disc):

   Default path:

   ```
   /sdcard/PS2/Burnout 3 - Takedown (USA).iso
   ```

   Or set `game_dir` in internal `b3port/native/launcher.ini`.

3. **Storage permission** — grant “All files access” when prompted (Android 12 direct ISO read).

4. **First launch** — profile **v7** writes **Authentic PS2 Sweet Spot** defaults into `pc_settings.ini` if `rg_rotate_profile.version` &lt; 7.

### User data layout

- Saves, settings, and profile stamp live in the app **user data** directory (not on the public ISO path).
- Inspect with:

  ```bash
  adb shell run-as com.b3port.burnout3
  ```

## Graphics presets and tuning

Internal 3D resolution is **`render_scale` %** of the 720×720 output (square internal buffer, then upscaled).

| Preset | `render_scale` | Internal ~size | Bloom | Typical use (RG Rotate) |
|:--|:--|:--|:--|:--|
| **Authentic PS2 Sweet Spot (default v7)** | **70** | **504×504** | ON | Locked 60 VBlanks/s + **50–60 FPS** with full PS2 look |
| Sharper | 75 | 540×540 | ON | Slightly sharper; **45–60 FPS** in heavy scenes |
| Legacy sharp (no bloom headroom) | 85 | 612×612 | OFF often needed | **56–60 FPS** if bloom disabled |

**Profile v7 defaults (`apply_rg_rotate_profile`):**

- `render_scale = 70`, `msaa = 1`, `filter = Aniso4`, `vsync = true`, `frame_cap = 60`
- `bloom = true`, `bloom_level = 50`, `motion_blur = true`
- `ps2_reflection_map = true`, **`car_reflections = 0`** (authentic PS2 sphere map; PC dynamic cubemap off)
- `shadows`, `specular`, `sun`, `coronas`, `skid_marks` ON

Edit **PC SETTINGS** in-game or `pc_settings.ini` directly. Bump `rg_rotate_profile.version` in user data only if you want to force a re-merge of defaults on next start.

## Benchmarking and automation

### Scripted race (C3_V1)

Example `android_args.txt` fragment (memory card with profile):

```
--keys
9000:41:1,9010:41:0,15500:29:1,…
--quit-after
120000
```

`--keys` uses `vblank:SDL_scancode:1|0` (see `tools/native/race_check.sh`). Scancode **41** = Start, **29** = Cross.

### SurfaceFlinger latency (optional)

```bash
adb shell dumpsys SurfaceFlinger --latency
```

### Safe mode

Automatic downgrade on `force-stop` is disabled. Use explicit `B3_SAFE_MODE=1` or PC SETTINGS safe mode if needed.

## Troubleshooting

| Symptom | Check |
|:--|:--|
| Black screen / no GPU | `adb logcat -s b3native SDL`; confirm Vulkan device creation |
| ISO not found | Path, storage permission, `game_dir` in launcher.ini |
| Low FPS with bloom | Confirm Iter 8+ build; `[b3gpu]` bloom_ms; try `render_scale` 70 |
| Stutter at 40 FPS | Often triple-buffer + GPU bound; compare `[b3fps]` vs `[b3prof] wait` |

## Related documents

- [RG Rotate optimization log](RG_ROTATE_OPTIMIZATION_LOG.md) — iteration-by-iteration measurements
- [android/README.md](../android/README.md) — quick build reference
- Upstream [PLAYING.md](PLAYING.md) — desktop disc ripping and general port concepts

## Security note for redistributors

This repository must **not** ship `.iso`, `.bin`, BIOS, keys, prebuilt APKs with embedded game data, or operator-specific paths. Run `git ls-files` before release; see audit in the optimization log appendix.