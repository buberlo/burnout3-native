#include "b3settings/android_defaults.h"
#include "b3port/android_log.h"
#include "b3port/user_dir.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <jni.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

extern int b3native_play_main(int argc, char** argv);

namespace {

void prepare_android_env() {
    setenv("B3_VU0_AOT", "1", 0);
    setenv("B3_RG_ROTATE_PROFILE", "1", 1);
    b3settings::ensure_rg_rotate_pc_settings();
    if (const char* lib = SDL_GetAndroidInternalStoragePath()) setenv("B3PORT_EXE_DIR", lib, 0);
}

}  // namespace

extern "C" JNIEXPORT int JNI_OnLoad(JavaVM*, void*) { return JNI_VERSION_1_6; }

extern "C" int SDL_main(int argc, char** argv) {
    b3port::install_android_stdio_log();
    std::fprintf(stderr, "b3native: SDL_main begin (argc=%d)\n", argc);
    for (int i = 0; i < argc; ++i) std::fprintf(stderr, "b3native: argv[%d]=%s\n", i, argv[i] ? argv[i] : "");
    prepare_android_env();
    {
        const b3io::UserDirChoice ud = b3io::user_dir_choice();
        std::fprintf(stderr, "b3native: user_dir=%s\n", b3io::u8string(ud.dir).c_str());
        const std::filesystem::path ini = ud.dir / "pc_settings.ini";
        std::fprintf(stderr, "b3native: pc_settings=%s exists=%d\n", b3io::u8string(ini).c_str(),
                    std::filesystem::exists(ini) ? 1 : 0);
    }
    for (;;) {
        const int rc = b3native_play_main(argc, argv);
        std::fprintf(stderr, "b3native: b3native_play_main returned %d\n", rc);
        if (rc != 120) {
            std::fprintf(stderr, "b3native: SDL_main exit rc=%d\n", rc);
            return rc;
        }
        std::fprintf(stderr, "b3native: in-process relaunch (exit code 120)\n");
    }
}