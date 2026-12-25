#include "b3settings/android_defaults.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <jni.h>

#include <cstdlib>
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
    prepare_android_env();
    for (;;) {
        const int rc = b3native_play_main(argc, argv);
        if (rc != 120) return rc;
    }
}