# Device Profiles

Mobile builds support a layered profile mechanism so per-device tuning can be supplied at runtime or by external device repositories without modifying core source files.

## Resolution Order

On startup, `b3settings::ensure_device_profile_settings()` initializes or updates `pc_settings.ini` in the user data directory in the following order:

1. **Built-in profile:** Selected by `B3_DEVICE_PROFILE` environment variable, or the platform default (`mobile-balanced` on Android, `apple-mobile` on iOS/iPadOS).
2. **External profile file:** If `B3_DEVICE_PROFILE_FILE` is set or `<user_dir>/device_profile.ini` exists, every key in that file is applied on top of the built-in profile.

## Built-In Profiles

| Profile | `render_scale` | `vsync` | `frame_cap` | `filter` | Target Class |
|---|---|---|---|---|---|
| `mobile-performance` | `65` | `false` | `60` | `aniso4` | Entry-level ARM64 / mobile Mali GPUs |
| `mobile-balanced` | `75` | `false` | `60` | `aniso4` | Mid-range Android phones and handhelds |
| `mobile-quality` | `100` | `false` | `60` | `aniso8` | Flagship Android SoCs |
| `apple-mobile` | `100` | `true` | `60` | `aniso4` | iPhone & iPad (Apple Silicon Metal) |

All mobile profiles default to `car_reflections=2`, `bloom=true`, `motion_blur=true`, `shadows=true`, `sun=true`, `sun_shadows=false`, `msaa=1`, `hud_wide=true`, and `movie_fill=true`.

## `device_profile.ini` Schema

Lines starting with `#` or `;` are ignored. Supported keys:

```ini
profile = mobile-balanced
render_scale = 75
frame_cap = 60
vsync = false
msaa = 1
filter = aniso4
bloom = true
bloom_level = 50
motion_blur = true
shadows = true
sun = true
sun_shadows = false
car_reflections = 2
road_reflections = 0
hud_wide = true
fe_layout = 0
movie_fill = true
specular = true
coronas = true
skid_marks = true
ps2_reflection_map = true

# Runtime environment overrides (prefix with env.)
env.B3_CAR_ENV = sky
env.B3_SPU2_SPLIT = 1
env.B3_SQUARE_FILL = 0
```

## Runtime Environment Variables

| Variable | Values | Purpose |
|---|---|---|
| `B3_DEVICE_PROFILE` | profile name | Choose a built-in profile |
| `B3_DEVICE_PROFILE_FILE` | file path | Load a custom `device_profile.ini` |
| `B3_CAR_ENV` | `sky` / default | Use Fresnel sky reflection path without dynamic cubemap pass |
| `B3_SPU2_SPLIT` | `1` / `0` | Run SPU2 ADPCM mixer on dedicated worker thread |
| `B3_SQUARE_FILL` | `1` / `0` | Fill 1:1 / near-square displays instead of 4:3 letterboxing |
| `B3_DISPLAY_SIZE` | `WxH` | Override initial Android render window size |
