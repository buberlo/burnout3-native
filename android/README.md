# Android Build

This directory contains the Gradle + CMake project for the generic Android ARM64 (`arm64-v8a`, API 31+) port.

## Quick Build

```bash
mkdir -p ../ext
curl -fsSL https://github.com/libsdl-org/SDL/releases/download/release-3.4.2/SDL3-3.4.2.tar.gz | tar -xz -C ../ext
./gradlew assembleRelease
```

Output: `app/build/outputs/apk/release/app-release.apk`.

See [../docs/android.md](../docs/android.md) and [../docs/device-profiles.md](../docs/device-profiles.md) for full instructions, controller notes, and device profile overrides.
