# RG Rotate optimization log

Engineering case study: tuning the native **Burnout 3** port for the **Anbernic RG Rotate** (Tiger T618 + Mali-G52 MP2) on track **`TRACKS/US/C3_V1`** (USA rotation). All CPU numbers are **`[b3prof]`** averages (guest / VU0 / hook / wait in ms per VBlank). GPU numbers are **`[b3fps]`** or isolation tests unless noted.

**Simulation target:** 60.0 VBlanks/s (PS2-equivalent simulation rate). **Display:** 720×720 @ 60 Hz.

## Executive summary

| Milestone | CPU (VBlanks/s @ heavy vbl) | GPU (authentic look) | RSS |
|:--|:--|:--|:--|
| Iter 0a baseline | ~39.3 | — | ~906 MB |
| Iter 8 + profile v7 @ 70% | **60.0 locked** (`vu0` ~2.9 ms, ~2 ms wait headroom) | **50.3–60.4 FPS** full PS2 look @ **504×504** | **~773 MB** |

**Largest wins**

1. **CPU:** kuseg fast paths, VU0 AOT direct dispatch, slim `b3host::load/store`, NEON register copies, `-frounding-math` removed on Android `vu0_aot_gen`, slim `Rt` ctor.
2. **GPU (isolation):** `bloom` alone ~+7.7 ms; PC `car_reflections` cubemap ~+4.6 ms — other PS2 effects essentially free at 60 FPS with sphere map.
3. **GPU (integration):** Deferred + fused bloom, single `sc.scene` pass (no phase-6 `resume()`), RGBA8 quarter bloom, R11G11B10 motion/env where safe.

## Summary table (Iterations 0a → 8)

| Iter | Commit theme | CPU (VBlanks/s) | GPU notes | RSS |
|:--|:--|:--|:--|:--|
| **0a** | Android bring-up | **~39.3** | Unoptimized path | **~906 MB** |
| **0b** | First GPU path | (guest heavy) | **~35.49 FPS** with SSR + bloom | — |
| **1** | Early tuning | **44.6–46.4** | — | — |
| **2** | SPU2 affinity, VU0 lookup skip, kuseg | **51.0–57.9** | **~60.27 FPS** showroom | — |
| **3** | Profiling + guest NEON; **regression** | dipped | `B3_VU_BIND` / I-cache pressure | — |
| **4** | Fix `B3VU_INLINE`; RGBA8 fast bloom | **51.1–54.6** | `[b3gpu]` pass split; env 96 px | — |
| **5** | C1 load/store; G1/G2/G3 Mali | **53.7–59.7** | Bloom +7.7 ms; cubemap +4.6 ms isolated | — |
| **6** | Defer bloom; VU0 flags; env slice | **60.0** @ vbl≥9000 | `vu0` 4.62→**3.08** ms; PS2 sphere map 0 extra passes | — |
| **7** | Fused upscale+bloom SPIR-V | **60.0** | Still ~40 FPS bloom on — **resume() bug** | — |
| **8** | No bloom break+resume; blur ping-pong | **60.0**, **1.99 ms** wait @ vbl=9600 | **50.3–60.4 FPS** @ 70%; profile v7 sweet spot | **~773 MB** |

### Iteration 8 verified GPU matrix (Authentic PS2 look)

| `render_scale` | Internal resolution | FPS range (C3_V1 race) |
|:--|:--|:--|
| **70%** | **504×504** | **50.3–60.4** (bloom ON, full v7 preset) |
| 75% | 540×540 | 45.8–60.4 |
| 85% | 612×612 | 56.6–60.4 (bloom often OFF for headroom) |

## Iteration 0a — Baseline

- **~39.3 VBlanks/s**, **~906 MB** RSS.
- Established Android SDL_GPU path and thread model.

## Iteration 0b — First faithful GPU stack

- **~35.49 FPS** with screen-space style reflections and bloom enabled.
- Proved GPU bandwidth and pass count were the display bottleneck, not CPU alone.

## Iteration 1

- **44.6–46.4 VBlanks/s** — incremental Android and renderer fixes.

## Iteration 2 — CPU breakout

- **51.0–57.9 VBlanks/s**; GPU **~60.27 FPS** in showroom.
- **SPU2** pinned to little cores after RWA init.
- **VU0** `aot_lookup` cache on hot path.
- **kuseg** fast paths in guest load/store.
- **`[b3hot]`** optional profiling.

## Iteration 3 — Measurement and regression lesson

- Added **`cntvct_el0`** `[b3prof]`, FPCR pin on game thread.
- **Regression:** accidental **`B3_VU_BIND`** / always-inline COP2 path blew **32 KiB L1i** on Cortex-A75.
- **Lesson:** keep normal **`B3VU_INLINE`** when bind mode is off.

## Iteration 4 — Recovery + Mali bloom

- Restored inline macros; **51.1–54.6 VBlanks/s**.
- **RGBA8** bloom intermediates; skip half-res downsample on Android.
- **`[b3gpu]`** every 120 frames.
- Profile v4/v5 presets; env faces **96 px**.

## Iteration 5 — CPU record + GPU isolation

### CPU

- **C1:** single-bound RAM `b3host::load/store` on Android.
- **C3-lite:** direct `img->run`, NEON VF/ACC in masked paths.
- **C6:** tick-only VU0 prof; ms every 600 vblanks.
- **53.7–59.7 VBlanks/s** (`guest` ~11.8–12.7 ms, `vu0` ~4.1–4.6 ms).

### GPU isolation (C3_V1, other effects ON)

| Configuration | FPS |
|:--|:--|
| shadows + specular + sun + coronas + motion (bloom off, no cubemap) | **~60.3** |
| **`bloom=true` alone** | **~40.07** (~+7.7 ms) |
| **`car_reflections=1` alone** | **~47.76** (~+4.6 ms) |

### Mali format probes

- **R11G11B10** motion accum + env color, **D16** env depth, motion-only MSAA1 depth sample path.

## Iteration 6 — Locked 60 VBlanks/s CPU

- **`Rt` ctor** slim init; **no `-frounding-math`** on Android `vu0_aot_gen.cpp`.
- Deferred bloom (skip in-scene composite on scaled path); compact 2-tap blur; env **64 px**, 2 faces/frame.
- **60.0 VBlanks/s** at vbl 9000/9600; **`vu0` 4.62 → 3.08 ms**.
- **Discovery:** `ps2_reflection_map=true` is authentic PS2 sphere map (**0** extra cubemap passes); `car_reflections=1` is PC-only dynamic cubemap.

## Iteration 7 — Fused upscale + bloom (SPIR-V)

- **`post.frag` mode 4** fusion: scene upscale + bloom in one swapchain draw (`a.y=1`).
- Regenerated **`post_frag`** SPIR-V; removed second swapchain bloom blit.
- **`sc.scene` stays RGBA16F** — full-screen specular uses **`DST_ALPHA`**; **R11G11B10** scene rejected.
- **Bug remained:** phase-6 bloom still **`EndRenderPass` → `bloom_chain` → `resume()`** → ~5–7 ms **RGBA16F+D32F** reload despite deferred composite.

## Iteration 8 — Root-cause GPU fix

### Problem

Even with deferred composite, `render_scene` phase 6 did:

1. `SDL_EndGPURenderPass` on **612×612 RGBA16F** + depth store  
2. `bloom_chain`  
3. **`resume()`** — **LOAD** color + depth for `draw_sun` only  
4. Second store at end of pass  

### Fix

- When **`android_defer_bloom`**: **do not** break the pass for bloom-only; run **`draw_sun`** inside the same pass; **`bloom_chain`** after final `EndGPURenderPass`.
- **`bloom_break`** — bloom no longer forces depth resume storage on defer path.
- **Blur ping-pong:** `q = t.bq[blur_passes & 1]` (1-pass fast bloom read wrong buffer before).

### Verified (Iter 8)

- **CPU:** vbl=9000 **16.39 ms** (60.0, wait 0.56); vbl=9600 **16.60 ms** (guest 10.73, **vu0 2.92**, wait **1.98**).
- **GPU:** **50.3–60.4 FPS** @ **70%** with **full** Authentic PS2 look; **~773 MB** RSS.

## Profile versioning

| Version | `render_scale` | Notes |
|:--|:--|:--|
| v4–v5 | 85 | Early RG defaults; bloom/reflection experiments |
| v6 | 85 | `car_reflections=0`, `ps2_reflection_map=true` |
| **v7** | **70** | **Authentic PS2 Sweet Spot** — public release default |

Defined in `include/b3settings/android_defaults.h`; stamp file `rg_rotate_profile.version` in user data.

## Appendix A — Security / release audit

Checked with:

```bash
git ls-files | rg -i '\.(iso|bin|elf|sav|apk|key|bios)$'
```

**Result:** No game ISO, BIOS, keys, or release APK tracked. Tracked `.bin` files are **developer ABI probe fixtures** under `tools/abi_probe/` (not retail assets). No personal paths or secrets in tracked sources.

Redistributors must **not** add disc images, BIOS, or signed APKs with embedded game data to git.

## Appendix B — Key source files

| Area | Files |
|:--|:--|
| Android defaults | `include/b3settings/android_defaults.h` |
| Renderer / defer bloom | `src/b3gfx/b3gfx_sdl.cpp` |
| Guest fast path | `include/b3host/host.h` |
| VU0 | `src/native/vu0_unit.cpp`, `gen/native/vu0/vu0_aot_gen.cpp` |
| Fused bloom shader | `src/b3gfx/shaders/post.frag`, `shaders_gen.h` |
| Build | `android/app/src/main/cpp/CMakeLists.txt`, `tools/android/*` |

## Appendix C — Further reading

- [ANDROID_RG_ROTATE.md](ANDROID_RG_ROTATE.md) — user and builder guide
- [android/README.md](../android/README.md) — quick build