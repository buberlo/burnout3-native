#include "b3settings/device_profile.h"
#include "b3port/android_cpu.h"
#include "b3port/android_log.h"
#include "b3port/user_dir.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <jni.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

extern int b3native_play_main(int argc, char** argv);

namespace {

void prepare_android_env() {
    setenv("B3_VU0_AOT", "1", 0);
    setenv("B3_SPU2_SPLIT", "1", 0);
    setenv("B3_CAR_ENV", "sky", 0);
    b3settings::ensure_device_profile_settings("mobile-balanced");
    if (const char* lib = SDL_GetAndroidInternalStoragePath()) setenv("B3PORT_EXE_DIR", lib, 0);
}

void trim_in_place(std::string& s) {
    std::size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t')) ++b;
    std::size_t e = s.size();
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r')) --e;
    s = s.substr(b, e - b);
}

void apply_android_launch_env(const std::filesystem::path& path) {
    if (!std::filesystem::exists(path)) return;
    std::ifstream in(path);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        trim_in_place(line);
        if (line.empty() || line[0] == '#') continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string val = line.substr(eq + 1);
        trim_in_place(key);
        trim_in_place(val);
        if (key.empty()) continue;
        setenv(key.c_str(), val.c_str(), 1);
        std::fprintf(stderr, "b3native: android_launch.env %s=%s\n", key.c_str(), val.c_str());
    }
}

void append_tokens_from_line(std::string_view line, std::vector<std::string>& out) {
    for (std::size_t i = 0; i < line.size();) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
        if (i >= line.size()) break;
        const std::size_t j = line.find_first_of(" \t", i);
        if (j == std::string_view::npos) {
            out.emplace_back(line.substr(i));
            break;
        }
        out.emplace_back(line.substr(i, j - i));
        i = j;
    }
}

void append_android_args(const std::filesystem::path& path, std::vector<std::string>& argv_storage) {
    if (!std::filesystem::exists(path)) return;
    std::ifstream in(path);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        trim_in_place(line);
        if (line.empty() || line[0] == '#') continue;
        append_tokens_from_line(line, argv_storage);
    }
}

int play_main_with_android_hooks(int argc, char** argv) {
    const b3io::UserDirChoice ud = b3io::user_dir_choice();
    apply_android_launch_env(ud.dir / "android_launch.env");
    std::vector<std::string> storage;
    storage.reserve(std::size_t(argc) + 16);
    for (int i = 0; i < argc; ++i) storage.emplace_back(argv[i]);
    const std::size_t before = storage.size();
    append_android_args(ud.dir / "android_args.txt", storage);
    if (storage.size() != before) std::fprintf(stderr, "b3native: android_args.txt added %zu argv entries\n", storage.size() - before);
    std::vector<char*> ptrs;
    ptrs.reserve(storage.size());
    for (std::string& s : storage) ptrs.push_back(s.data());
    return b3native_play_main(static_cast<int>(ptrs.size()), ptrs.data());
}

}  // namespace

extern "C" __attribute__((visibility("default"))) JNIEXPORT int JNI_OnLoad(JavaVM*, void*) { return JNI_VERSION_1_6; }

extern "C" __attribute__((visibility("default"))) int SDL_main(int argc, char** argv) {
    b3port::install_android_stdio_log();
    std::fprintf(stderr, "b3native: SDL_main begin (argc=%d)\n", argc);
    for (int i = 0; i < argc; ++i) std::fprintf(stderr, "b3native: argv[%d]=%s\n", i, argv[i] ? argv[i] : "");
    prepare_android_env();
    b3port::android_cpu::log_big_cores_and_apply_startup_affinity();
    std::fprintf(stderr, "b3native: processors=%d\n", b3port::android_cpu::online_processor_count());
    {
        const b3io::UserDirChoice ud = b3io::user_dir_choice();
        std::fprintf(stderr, "b3native: user_dir=%s\n", b3io::u8string(ud.dir).c_str());
        const std::filesystem::path ini = ud.dir / "pc_settings.ini";
        std::fprintf(stderr, "b3native: pc_settings=%s exists=%d\n", b3io::u8string(ini).c_str(),
                    std::filesystem::exists(ini) ? 1 : 0);
    }
    for (;;) {
        const int rc = play_main_with_android_hooks(argc, argv);
        std::fprintf(stderr, "b3native: b3native_play_main returned %d\n", rc);
        if (rc != 120) {
            std::fprintf(stderr, "b3native: SDL_main exit rc=%d\n", rc);
            return rc;
        }
        std::fprintf(stderr, "b3native: in-process relaunch (exit code 120)\n");
    }
}