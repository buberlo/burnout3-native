#ifndef B3SETTINGS_DEVICE_PROFILE_H
#define B3SETTINGS_DEVICE_PROFILE_H

#include "b3port/fileio.h"
#include "b3port/user_dir.h"
#include "b3settings/settings.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace b3settings {

constexpr int kMobileProfileVersion = 1;

inline std::string trim_profile_str(std::string_view sv) {
    std::size_t b = 0;
    while (b < sv.size() && (sv[b] == ' ' || sv[b] == '\t' || sv[b] == '\r' || sv[b] == '\n')) ++b;
    std::size_t e = sv.size();
    while (e > b && (sv[e - 1] == ' ' || sv[e - 1] == '\t' || sv[e - 1] == '\r' || sv[e - 1] == '\n')) --e;
    return std::string(sv.substr(b, e - b));
}

inline std::string lower_profile_str(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline void apply_named_device_profile(Settings& s, std::string_view name) {
    const std::string p = lower_profile_str(std::string(name));
    if (p == "apple-mobile") {
        s.vsync = true;
        s.frame_cap = 60;
        s.hud_wide = true;
        s.fe_layout = 0;
        s.movie_fill = true;
        s.render_scale = 100;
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
        s.car_reflections = 2;
        s.road_reflections = 0;
        s.reflect_distance = 0;
        s.reflect_detail = 0;
        s.reflect_update = 0;
        s.car_detail_highest = false;
        s.hd_textures = false;
        s.whole_track = false;
        s.traffic_distance = 0;
        s.upscaling = 0;
        s.specular = true;
        s.coronas = true;
        s.skid_marks = true;
        s.ps2_reflection_map = true;
        return;
    }
    if (p == "mobile-performance") {
        s.vsync = false;
        s.frame_cap = 60;
        s.hud_wide = true;
        s.fe_layout = 0;
        s.movie_fill = true;
        s.render_scale = 65;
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
        s.car_reflections = 2;
        s.road_reflections = 0;
        s.reflect_distance = 0;
        s.reflect_detail = 0;
        s.reflect_update = 0;
        s.car_detail_highest = false;
        s.hd_textures = false;
        s.whole_track = false;
        s.traffic_distance = 0;
        s.upscaling = 0;
        s.specular = true;
        s.coronas = true;
        s.skid_marks = true;
        s.ps2_reflection_map = true;
        return;
    }
    if (p == "mobile-quality") {
        s.vsync = false;
        s.frame_cap = 60;
        s.hud_wide = true;
        s.fe_layout = 0;
        s.movie_fill = true;
        s.render_scale = 100;
        s.msaa = 1;
        s.filter = Filter::kAniso8;
        s.bloom = true;
        s.bloom_level = 50;
        s.motion_blur = true;
        s.post_pc = false;
        s.ambient_occlusion = false;
        s.shadows = true;
        s.sun = true;
        s.sun_shadows = false;
        s.car_reflections = 2;
        s.road_reflections = 0;
        s.reflect_distance = 0;
        s.reflect_detail = 0;
        s.reflect_update = 0;
        s.car_detail_highest = false;
        s.hd_textures = false;
        s.whole_track = false;
        s.traffic_distance = 0;
        s.upscaling = 0;
        s.specular = true;
        s.coronas = true;
        s.skid_marks = true;
        s.ps2_reflection_map = true;
        return;
    }
    s.vsync = false;
    s.frame_cap = 60;
    s.hud_wide = true;
    s.fe_layout = 0;
    s.movie_fill = true;
    s.render_scale = 75;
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
    s.car_reflections = 2;
    s.road_reflections = 0;
    s.reflect_distance = 0;
    s.reflect_detail = 0;
    s.reflect_update = 0;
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

inline bool parse_profile_bool(const std::string& v) {
    const std::string l = lower_profile_str(v);
    return l == "1" || l == "true" || l == "yes" || l == "on";
}

inline void apply_device_profile_file(const std::filesystem::path& path, Settings& s) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return;
    std::ifstream in(path);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        const std::string t = trim_profile_str(line);
        if (t.empty() || t[0] == '#' || t[0] == ';') continue;
        const std::size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim_profile_str(std::string_view(t).substr(0, eq));
        const std::string val = trim_profile_str(std::string_view(t).substr(eq + 1));
        if (key.empty()) continue;
        if (key.rfind("env.", 0) == 0) {
            const std::string env_name = key.substr(4);
            if (!env_name.empty()) {
#if !defined(_WIN32)
                setenv(env_name.c_str(), val.c_str(), 1);
#endif
            }
            continue;
        }
        const std::string lk = lower_profile_str(key);
        if (lk == "profile") apply_named_device_profile(s, val);
        else if (lk == "vsync") s.vsync = parse_profile_bool(val);
        else if (lk == "frame_cap") s.frame_cap = std::atoi(val.c_str());
        else if (lk == "render_scale") s.render_scale = std::atoi(val.c_str());
        else if (lk == "msaa") s.msaa = std::atoi(val.c_str());
        else if (lk == "bloom") s.bloom = parse_profile_bool(val);
        else if (lk == "bloom_level") s.bloom_level = std::atoi(val.c_str());
        else if (lk == "motion_blur") s.motion_blur = parse_profile_bool(val);
        else if (lk == "post_pc") s.post_pc = parse_profile_bool(val);
        else if (lk == "ambient_occlusion") s.ambient_occlusion = parse_profile_bool(val);
        else if (lk == "shadows") s.shadows = parse_profile_bool(val);
        else if (lk == "sun") s.sun = parse_profile_bool(val);
        else if (lk == "sun_shadows") s.sun_shadows = parse_profile_bool(val);
        else if (lk == "car_reflections") s.car_reflections = std::atoi(val.c_str());
        else if (lk == "road_reflections") s.road_reflections = std::atoi(val.c_str());
        else if (lk == "hud_wide") s.hud_wide = parse_profile_bool(val);
        else if (lk == "fe_layout") s.fe_layout = std::atoi(val.c_str());
        else if (lk == "movie_fill") s.movie_fill = parse_profile_bool(val);
        else if (lk == "car_detail_highest") s.car_detail_highest = parse_profile_bool(val);
        else if (lk == "hd_textures") s.hd_textures = parse_profile_bool(val);
        else if (lk == "whole_track") s.whole_track = parse_profile_bool(val);
        else if (lk == "traffic_distance") s.traffic_distance = std::atoi(val.c_str());
        else if (lk == "upscaling") s.upscaling = std::atoi(val.c_str());
        else if (lk == "specular") s.specular = parse_profile_bool(val);
        else if (lk == "coronas") s.coronas = parse_profile_bool(val);
        else if (lk == "skid_marks") s.skid_marks = parse_profile_bool(val);
        else if (lk == "ps2_reflection_map") s.ps2_reflection_map = parse_profile_bool(val);
        else if (lk == "filter") {
            const std::string lv = lower_profile_str(val);
            if (lv == "aniso16") s.filter = Filter::kAniso16;
            else if (lv == "aniso8") s.filter = Filter::kAniso8;
            else if (lv == "aniso4") s.filter = Filter::kAniso4;
            else if (lv == "trilinear") s.filter = Filter::kTrilinear;
            else if (lv == "bilinear") s.filter = Filter::kBilinear;
            else if (lv == "nearest" || lv == "point") s.filter = Filter::kPoint;
        }
    }
}

inline int read_device_profile_version(const std::filesystem::path& dir) {
    const std::filesystem::path stamp = dir / "device_profile.version";
    std::ifstream in(stamp);
    int v = 0;
    if (in) in >> v;
    return v;
}

inline void write_device_profile_version(const std::filesystem::path& dir, int v) {
    const std::filesystem::path stamp = dir / "device_profile.version";
    std::ofstream out(stamp);
    if (out) out << v << '\n';
}

inline void ensure_device_profile_settings(std::string_view default_profile) {
    const std::filesystem::path dir = b3io::user_dir();
    if (dir.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path ini = dir / "pc_settings.ini";
    const char* env_profile = std::getenv("B3_DEVICE_PROFILE");
    const std::string active_profile = (env_profile && *env_profile) ? std::string(env_profile) : std::string(default_profile);
    const char* env_file = std::getenv("B3_DEVICE_PROFILE_FILE");
    const std::filesystem::path profile_file = (env_file && *env_file) ? std::filesystem::path(env_file) : (dir / "device_profile.ini");
    const bool has_profile_file = std::filesystem::exists(profile_file, ec);
    const int have_ver = read_device_profile_version(dir);
    if (!has_profile_file && have_ver >= kMobileProfileVersion && std::filesystem::exists(ini, ec)) return;
    Settings s;
    if (std::filesystem::exists(ini, ec)) {
        std::string why;
        load_file(b3io::u8string(ini), s, &why);
    }
    apply_named_device_profile(s, active_profile);
    if (has_profile_file) apply_device_profile_file(profile_file, s);
    std::string why;
    save_file(b3io::u8string(ini), s, &why);
    write_device_profile_version(dir, kMobileProfileVersion);
}

}  // namespace b3settings

#endif
