# Architecture Overview

Burnout 3 Native is a static recompilation of the PlayStation 2 retail executable (`SLUS-21050`) into portable C++20, paired with a native host runtime and modern GPU renderer.

## Major Subsystems

1. **Recompiled Game Units (`gen/native/units/`):**
   - ~4,900 C++ translation units generated from the PS2 Emotion Engine (MIPS R5900) retail code.
   - Compiled with `-fno-strict-aliasing -ffp-contract=off -fno-fast-math -DB3_PS2_FLOAT=1` to preserve PS2 floating-point and memory semantics.
2. **Host & PS2 Runtime (`src/b3host/`, `src/native/`):**
   - Implements EE kernel threads/fibers (`fiber.cpp`, `fiber_tls.cpp`), SIF/IOP RPC, disc filesystem (`discfs.cpp`, ISO and CHD via `libchdr`), save cards, and MPEG-2 FMV decoding.
   - **VU0 AOT (`gen/native/vu0/`, `src/native/vu0_unit.cpp`):** Ahead-of-time compiled VU0 microprograms with bit-exact ARM64 NEON helpers in `include/b3host/ps2float_hw.h`.
   - **SPU2 Audio (`src/audio/`):** 48-voice ADPCM + reverb mixer with split-thread execution (`spu2_split.cpp`) and adaptive `OutputQueue` rate control (`audio_queue.h`).
3. **Renderer (`src/b3gfx/`, `src/b3view/`, `src/b3replay/`):**
   - Built on **SDL3 `SDL_GPU`**: native **Metal** on macOS/iOS/iPadOS, **Vulkan** on Android/Linux/Windows, and **D3D12** on Windows.
   - Shaders (`src/b3gfx/shaders/`) are precompiled into SPIR-V, MSL, and DXIL inside `src/b3gfx/shaders_gen.h`, verified by `tools/render/embed_shaders.py --check`.
   - Scene capture (`src/gameview/scene_capture.cpp`) transfers frame state over an in-process ring buffer (`include/b3live/inproc.h`) with AArch64 NEON block diffing.
4. **Desktop vs. Mobile Packaging:**
   - **Desktop (macOS, Linux, Windows):** `native_play` dynamically loads `libb3render.so` / `b3render.dll` and is launched via `b3launcher`.
   - **Mobile (Android, iOS, iPadOS):** Compiled with `-DB3_STATIC_RENDER=1`, linking the game runtime and `b3gfx` renderer into a single binary (`libmain.so` on Android, `Burnout3Native` app executable on iOS/iPadOS) with in-process relaunch handling (`relaunch.h`).
