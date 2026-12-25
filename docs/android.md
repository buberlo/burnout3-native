# Android (legacy short doc)

The full **Anbernic RG Rotate** port guide lives here:

- **[ANDROID_RG_ROTATE.md](ANDROID_RG_ROTATE.md)** — build, install, tuning, profiling, architecture
- **[RG_ROTATE_OPTIMIZATION_LOG.md](RG_ROTATE_OPTIMIZATION_LOG.md)** — performance case study
- **[android/README.md](../android/README.md)** — quick build reference

**Profile v7** (Authentic PS2 Sweet Spot): `render_scale=70`, bloom and PS2 sphere reflections on, `car_reflections=0`. Applied when `rg_rotate_profile.version` in user data is below 7.

For automated benchmarks, use `android_args.txt` and `android_launch.env` in the app user directory (see ANDROID_RG_ROTATE.md).