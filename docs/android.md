# Android build (Anbernic RG Rotate)

Native ARM64 build of Burnout 3: Takedown for Android 12 (API 31), aimed at the Anbernic RG Rotate (720×720, Mali-G52 MP2, Tiger T618). The game binary and renderer ship in one `libmain.so`; SDL 3.4.2 drives the window, gamepads, and Vulkan via SDL GPU.

You must supply your own NTSC-U disc image (`SLUS-21050`). The APK does not contain game data.

## Requirements

- Linux host with ~8 GB free disk (Android SDK, NDK, SDL source, and generated object files)
- JDK 11+
- `curl`, `unzip`, `python3`

## One-shot build

```bash
tools/android/setup_sdk.sh
export ANDROID_SDK_ROOT=build/android/sdk
export ANDROID_HOME="$ANDROID_SDK_ROOT"
export B3_SDL3_ROOT=ext/SDL3-3.4.2
tools/android/build_apk.sh
```

The signed debug APK (suitable for `adb install -r`) is written to:

`/opt/cursor/artifacts/burnout3-rg-rotate-arm64.apk`

## Debugging on device

Release builds are `debuggable` for bring-up: inspect internal storage with `adb shell run-as com.b3port.burnout3`. Native output goes to logcat tag **`b3native`** (stdout/stderr are redirected at startup).

On Mali GPUs, SDL 3.4's Vulkan backend opts out of optional device features (`depthClamp`, clip distance, `drawIndirectFirstInstance`, sampler anisotropy) so `SDL_CreateGPUDevice` can succeed; use `adb logcat -s b3native SDL` and SDL category `GPU` for verbose driver selection.

```bash
adb logcat -s b3native SDL
```

In-race frame rate is logged about every two seconds as `[b3fps]` on stderr (same `b3native` tag).

Per-VBlank CPU phase averages land on stderr every 600 VBlanks as `[b3prof]` (guest / VU0 / gameview hook / audio / pacing wait). Capture with:

```bash
adb logcat -s b3native | rg b3prof
```

Example line:

`[b3prof] vbl=600 avg_ms=22.80 (guest=18.10 vu0=1.20 hook=1.50 audio=0.80 wait=1.20)`

Hotspot samples (`B3_HOT_PROF=1` only: 500 Hz `SIGPROF` on the game thread plus VU0 entry hits) print on the same 600-VBlank cadence as `[b3prof]`:

```bash
adb logcat -s b3native | rg b3hot
```

`[b3prof]` uses the AArch64 virtual counter (`cntvct_el0`) on device. Leave `B3_HOT_PROF` unset during benchmark runs.

GPU pass timing (`[b3gpu]`, every 120 frames) is always on in Android builds:

```bash
adb logcat -s b3native | rg b3gpu
```

Profile stamp version 5 applies the authentic PS2 look preset (bloom, motion blur, shadows, car reflections, and related options) on first install or when upgrading from an older stamp.

### Remote automation (no physical input)

Place files in the app user data folder (see `b3native: user_dir=` in logcat). On device, `adb shell run-as com.b3port.burnout3` then edit under that path.

`android_launch.env` — one `KEY=VALUE` per line (`#` comments allowed). Applied with `setenv` before each launch (including in-process restarts).

`android_args.txt` — extra `native_play` CLI tokens, one argument per whitespace-separated word per non-empty line (`#` comments allowed). Example lines:

```
--keys
9000:41:1,9010:41:0,15500:29:1,15510:29:0,16300:29:1,16310:29:0,17900:81:1,17910:81:0,18300:29:1,18310:29:0,19100:29:1,19110:29:0,19900:29:1,19910:29:0,20400:29:1
--quit-after
120000
```

Scripted pad uses `--keys` with comma-separated `vblank:SDL_scancode:1|0` entries (same as `tools/native/race_check.sh`). Scancode 41 = Start, 29 = Cross (confirm), 81 = D-pad Down. That sequence assumes a memory card with a profile (LOAD PROFILE flow). A brand-new empty card needs `--mouse` and `--text` as in `SCENARIO=profilename` in `race_check.sh`, or create a profile once on the device.

Pull FPS while racing:

```bash
adb logcat -s b3native | rg b3fps
```

## Install on device

1. Copy your ISO to `/sdcard/PS2/Burnout 3 - Takedown (USA).iso` on the device, or set `game_dir` in the app internal storage `b3port/native/launcher.ini` under user data.
2. Grant “All files access” when the app prompts (needed for direct ISO reads on Android 12).
3. Install:

```bash
adb install -r /opt/cursor/artifacts/burnout3-rg-rotate-arm64.apk
```

## Project layout

- `android/` — Gradle app (`minSdk` / `targetSdk` 31, `compileSdk` 34 for current AndroidX, ABI `arm64-v8a` only)
- `android/app/src/main/cpp/CMakeLists.txt` — links `native_play`, renderer (`b3render` objects), and `gen/native` units
- `tools/android/setup_sdk.sh` — downloads SDK platform 31, NDK r26c, and SDL 3.4.2 into `ext/SDL3-3.4.2`

## First-run graphics defaults

On first launch (or when `rg_rotate_profile.version` is below the built-in profile version) the port writes `pc_settings.ini` with RG Rotate defaults (profile v4): `render_scale=85`, MSAA 1, aniso4, bloom and reflections off, wide HUD, `fe_layout=0`, `movie_fill` on, and other low-cost toggles off. Automatic safe mode no longer downgrades settings after an unclean exit (`force-stop`); use `B3_SAFE_MODE=1` or PC SETTINGS safe mode explicitly. All options remain editable in PC SETTINGS or the ini file.

Native code is built as **Release** (`-O3`, `-march=armv8.2-a+dotprod`, `-mtune=cortex-a75`, ThinLTO, stripped `libmain.so`) even though the APK is debuggable for `run-as`. Logcat shows big-core affinity: `b3native: big cores=…`, `game thread affinity`, `render thread affinity`.

## Development notes

- Renderer symbols resolve in-process (`B3_ANDROID_STATIC_RENDER`); no separate `libb3render.so`.
- Restart after “Apply and restart” in settings uses in-process relaunch (exit code 120), not `execv`.
- Default disc path when unset: `/sdcard/PS2/Burnout 3 - Takedown (USA).iso`

## Manual Gradle

```bash
cd android
./gradlew assembleRelease
```

Ensure `local.properties` contains `sdk.dir` and `ndk.dir` (created by `setup_sdk.sh`).