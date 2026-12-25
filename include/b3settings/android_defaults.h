#ifndef B3SETTINGS_ANDROID_DEFAULTS_H
#define B3SETTINGS_ANDROID_DEFAULTS_H

#include "b3settings/settings.h"
#include "b3port/fileio.h"
#include "b3port/user_dir.h"

#include <fstream>

namespace b3settings {

inline void apply_rg_rotate_profile(Settings& s) {
    s.fullscreen = true;
    s.vsync = true;
    s.frame_cap = 60;
    s.render_scale = 75;
    s.msaa = 1;
    s.bloom = false;
    s.motion_blur = false;
    s.post_pc = false;
    s.ambient_occlusion = false;
    s.shadows = false;
    s.sun = false;
    s.car_reflections = 0;
    s.reflect_distance = 0;
    s.reflect_detail = 0;
    s.reflect_update = 1;
    s.car_detail_highest = false;
    s.hd_textures = false;
    s.whole_track = false;
    s.traffic_distance = 0;
    s.filter = Filter::kAniso4;
    s.upscaling = 0;
    s.specular = false;
    s.coronas = false;
    s.skid_marks = true;
}

inline void ensure_rg_rotate_pc_settings() {
    const std::filesystem::path dir = b3io::user_dir();
    if (dir.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path ini = dir / "pc_settings.ini";
    if (std::filesystem::exists(ini, ec)) return;
    Settings s;
    apply_rg_rotate_profile(s);
    std::string why;
    save_file(b3io::u8string(ini), s, &why);
}

}  // namespace b3settings

#endif