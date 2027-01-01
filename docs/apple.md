# Apple Platforms (macOS, iOS, iPadOS)

All Apple platforms use **native Metal** through SDL3's `SDL_GPU` backend with precompiled MSL shaders embedded in `src/b3gfx/shaders_gen.h`. MoltenVK is not required.

## macOS (Apple Silicon)

### Requirements

- Apple Silicon Mac (M1 or later), macOS 13+
- Xcode Command Line Tools (`xcode-select --install`)
- Homebrew packages: `brew install make sdl3 pkg-config`

### Build & Run

```bash
gmake CXX=clang++ -j"$(sysctl -n hw.ncpu)" mac-tests
gmake CXX=clang++ -j"$(sysctl -n hw.ncpu)" build/b3launcher
tools/mac/native.sh /path/to/Burnout3.iso
```

To assemble a distributable `Burnout 3 Native.app` and `.dmg`:

```bash
bash tools/release/package_mac.sh
```

See [mac.md](mac.md) for detailed macOS developer workflows.

## iOS (iPhone) & iPadOS (iPad)

### Status

The iOS and iPadOS universal `arm64` target builds unsigned in GitHub Actions CI (`CODE_SIGNING_ALLOWED=NO`) using Xcode and native Metal via SDL3. Runtime verification on physical iPhone and iPad hardware is pending user sideload testing.

### Requirements

- macOS with Xcode 15+ and CMake 3.22+
- SDL3 `3.4.2` source tree
- iPhone or iPad running iOS / iPadOS 15.0 or later

### Building from Source

```bash
mkdir -p ext
curl -fsSL https://github.com/libsdl-org/SDL/releases/download/release-3.4.2/SDL3-3.4.2.tar.gz | tar -xz -C ext
B3_IOS_PACKAGE_IPA=1 bash tools/apple/build_ios.sh
```

By default, `tools/apple/build_ios.sh` configures `apple/CMakeLists.txt` with the Xcode generator for `iphoneos` (`arm64`, Universal iPhone + iPad, `TARGETED_DEVICE_FAMILY="1,2"`, deployment target `15.0`) and outputs:

- `apple/build-iphoneos/Release-iphoneos/Burnout3Native.app`
- `apple/build-iphoneos/Burnout3Native-iphoneos-unsigned.ipa`

To build for the iOS Simulator instead:

```bash
B3_IOS_SDK=iphonesimulator bash tools/apple/build_ios.sh
```

### Sideloading & Installing

Because CI builds are unsigned, sign and install the `.app` or `.ipa` using one of:

- **Xcode:** Open `apple/build-iphoneos/burnout3_ios.xcodeproj`, select your Apple Development team under Signing & Capabilities, and deploy to a connected iPhone or iPad.
- **AltStore / SideStore:** Import `Burnout3Native-iphoneos-unsigned.ipa` directly on your device.

### Supplying Game Data

The app enables `UIFileSharingEnabled` and `LSSupportsOpeningDocumentsInPlace`:

1. Open the **Files** app on iPhone or iPad (or connect to Finder on macOS).
2. Navigate to **On My iPhone > Burnout 3** (or **On My iPad > Burnout 3**).
3. Copy your legally dumped US `SLUS-21050` `.iso`, `.chd`, or extracted disc folder into that folder (or a `game/` subfolder).

Saves, settings (`pc_settings.ini`), and logs are stored in `Documents/b3port/native/`.

### Input on iPhone & iPad

- **Game Controllers:** Native `GameController.framework` integration via SDL3 supporting MFi, Xbox Wireless, PlayStation DualSense, DualShock 4, and Switch Pro controllers.
- **iPadOS Keyboard & Pointer:** `UIApplicationSupportsIndirectInputEvents` is enabled for hardware keyboard and trackpad/mouse navigation.
- **Orientation:** Locked to landscape (`UIInterfaceOrientationLandscapeLeft` and `UIInterfaceOrientationLandscapeRight`) with full-screen display and hidden status bar.
