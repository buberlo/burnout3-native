#ifndef B3SETTINGS_ANDROID_DEFAULTS_H
#define B3SETTINGS_ANDROID_DEFAULTS_H

#include "b3settings/settings.h"
#include "b3port/fileio.h"
#include "b3port/user_dir.h"

#include <fstream>

namespace b3settings {

constexpr int kRgRotateProfileVersion = 6;

inline void apply_rg_rotate_profile(Settings& s) {
    s.fullscreen = true;
    s.vsync = true;
    s.frame_cap = 60;
    s.hud_wide = true;
    s.fe_layout = 0;
    s.movie_fill = true;
    s.render_scale = 85;
    s.msaa = 1;
    s.filter = Filter::kAniso4;
    s.bloom = true;
    s.bloom_level = 50;
    s.motion_blur = true;
    s.post_pc = false;
    s.ambient_occlusion = false;
    s.shadows = true;
    s.sun = true;
    s.sun_shadows = false;
    s.car_reflections = 0;
    s.road_reflections = 0;
    s.reflect_distance = 0;
    s.reflect_detail = 2;
    s.reflect_update = 1;
    s.car_detail_highest = false;
    s.hd_textures = false;
    s.whole_track = false;
    s.traffic_distance = 0;
    s.upscaling = 0;
    s.specular = true;
    s.coronas = true;
    s.skid_marks = true;
    s.ps2_reflection_map = true;
}

inline int read_rg_rotate_profile_version(const std::filesystem::path& dir) {
    const std::filesystem::path stamp = dir / "rg_rotate_profile.version";
    std::ifstream in(stamp);
    int v = 0;
    if (in) in >> v;
    return v;
}

inline void write_rg_rotate_profile_version(const std::filesystem::path& dir, int v) {
    const std::filesystem::path stamp = dir / "rg_rotate_profile.version";
    std::ofstream out(stamp);
    if (out) out << v << '\n';
}

inline void ensure_rg_rotate_pc_settings() {
    const std::filesystem::path dir = b3io::user_dir();
    if (dir.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path ini = dir / "pc_settings.ini";
    const int have_ver = read_rg_rotate_profile_version(dir);
    if (have_ver >= kRgRotateProfileVersion && std::filesystem::exists(ini, ec)) return;
    Settings s;
    if (std::filesystem::exists(ini, ec)) {
        std::string why;
        load_file(b3io::u8string(ini), s, &why);
    }
    apply_rg_rotate_profile(s);
    std::string why;
    save_file(b3io::u8string(ini), s, &why);
    write_rg_rotate_profile_version(dir, kRgRotateProfileVersion);
}

}  // namespace b3settings

#endif