// pcpage.cpp -- the PC SETTINGS page in the native renderer (pcpage.h).
#include "pcpage.h"
#include "glyphset.h"
#include "../b3launcher/showroom.h"
#include "display_box.h" 
#include "b3port/file_url.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <set>
#include <string_view>
#include <system_error>
#include <vector>

#include <SDL3/SDL.h>

#include "b3asset/language.h"   // 1.0.1
#include "b3port/fileio.h"   // fsrobust
#include "b3port/user_dir.h"   // portable mode (1.3.0)
#include "b3asset/hdpack.h"
#include "../native/pcsx2_cards.h"   // 1.1: IMPORT SAVE starts in PCSX2's memory cards
#include "tuneconsole.h"   // tune4: the DEVELOPER tab
#include "nativepad.h"
#include "glyphdraw.h"   // settingsui: the prompt bar's glyphs

namespace b3replay {
namespace {

// The pad model's 32-byte sample (sif::set_pad_sample, NativePad::sample): the buttons first, libpad2 order, active low
// (byte i / 8, bit i % 8), then the sticks RX RY LX LY (0x80 centre) [C native_play's pad log: Start = F7 FF 80 7F 80 7F]
bool pressed(const std::array<std::uint8_t, 32>& r, unsigned i) { return (r[i / 8] & (1u << (i % 8))) == 0; }
enum : unsigned { kStart = 3, kUp = 4, kRight = 5, kDown = 6, kLeft = 7, kL2 = 8, kR2 = 9, kL1 = 10, kR1 = 11, kTriangle = 12, kCircle = 13, kCross = 14, kSquare = 15 };

// devnav1 (2026-11-13): B3_UI_TIMING=1: the page's own cost in the log, every 120 frames (the DEVELOPER tab's rows,
// the whole input-and-rows step, the drawing) and at each focus move (a player report: the DEVELOPER tab took seconds
// a step on a Mac)
struct UiTiming {
    const bool on = [] { const char* e = std::getenv("B3_UI_TIMING"); return e && *e && *e != '0'; }();
    double sum[3] = {}, max[3] = {};
    int n[3] = {};
    std::size_t last_focus = std::size_t(-1), last_tab = std::size_t(-1);
    void add(int k, double ms) {
        sum[k] += ms;
        max[k] = std::max(max[k], ms);
        ++n[k];
    }
    void report(std::size_t tab, std::size_t rows) {
        if (n[1] < 120) return;
        std::printf("[b3ui] PC SETTINGS, %d frames, tab %zu (%zu rows): DEVELOPER rows %.3f ms (max %.3f), the step %.3f ms (max %.3f), "
                    "the drawing %.3f ms (max %.3f, %d)\n", n[1], tab, rows, n[0] ? sum[0] / n[0] : 0.0, max[0], sum[1] / n[1], max[1],
                    n[2] ? sum[2] / n[2] : 0.0, max[2], n[2]);
        std::fflush(stdout);
        for (int k = 0; k < 3; ++k) { sum[k] = max[k] = 0; n[k] = 0; }
    }
};
UiTiming& ui_timing() {
    static UiTiming t;
    return t;
}
double ms_since(std::uint64_t t0) { return double(SDL_GetTicksNS() - t0) * 1e-6; }

// UTF-8 to the game's 16-bit codes (Unicode, as its European text has them: the font's accented letters). A byte
// that does not start a well-formed sequence stands for itself (Latin-1), as before 1.1.
// 1.2.1: a Latin-1 letter the game's font has no glyph for (the US disc's HeadFont has no È: "PARAM□TRES") drawn as its
// base letter(s) instead of the game's fallback box; letters the font has are kept. Our own text only (PC SETTINGS).
std::u16string fit_to_font(const HostFont& f, std::u16string s) {
    static const char* const kBase[64] = {   // U+00C0 .. U+00FF, case kept; "" = no fallback
        "A", "A", "A", "A", "A", "A", "AE", "C", "E", "E", "E", "E", "I", "I", "I", "I", "D", "N", "O", "O", "O", "O", "O", "",
        "O", "U", "U", "U", "U", "Y", "TH", "ss", "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",
        "d", "n", "o", "o", "o", "o", "o", "", "o", "u", "u", "u", "u", "y", "th", "y"};
    const auto has = [&f](char16_t c) {
        for (const HostFontGlyph& g : f.glyphs)
            if (g.code == c) return true;
        return false;
    };
    std::u16string out;
    out.reserve(s.size());
    for (const char16_t c : s) {
        if (c >= 0xC0 && c <= 0xFF && *kBase[c - 0xC0] && !has(c))
            for (const char* b = kBase[c - 0xC0]; *b; ++b) out += char16_t(*b);
        else out += c;
    }
    return out;
}

std::u16string to_u16(std::string_view s) {
    std::u16string o;
    o.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        const auto cont = [&](std::size_t k) { return i + k < s.size() && (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80; };
        if (c >= 0xC2 && c < 0xE0 && cont(1)) {
            o.push_back(char16_t((c & 0x1F) << 6 | (static_cast<unsigned char>(s[i + 1]) & 0x3F)));
            i += 2;
        } else if (c >= 0xE0 && c < 0xF0 && cont(1) && cont(2)) {
            const unsigned v = (c & 0x0Fu) << 12 | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6 | (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
            o.push_back(v >= 0x800 ? char16_t(v) : u'?');
            i += 3;
        } else {
            o.push_back(char16_t(c));
            ++i;
        }
    }
    return o;
}

}  // namespace

std::u16string host_font_text(const HostFont& f, std::string_view utf8) { return fit_to_font(f, to_u16(utf8)); }   // todrace

void PcPage::set_mod_rows(const std::string& text) {   // sdk2b
    std::vector<b3mod::SettingRow> rows = b3mod::rows_from_text(text);
    std::lock_guard<std::mutex> lock(mod_m_);
    mod_rows_ = std::move(rows);
}

void PcPage::set_mod_value(const std::string& qualified, const std::string& value) {
    std::lock_guard<std::mutex> lock(mod_m_);
    for (b3mod::SettingRow& r : mod_rows_)
        if (r.qualified() == qualified)
            if (const int v = b3mod::value_from_text(r, value); v >= 0) r.value = v;
}

int PcPage::take_mod_change(char* out, int n) {
    std::lock_guard<std::mutex> lock(mod_m_);
    if (mod_changes_.empty() || !out || n <= 1) return 0;
    const std::string c = mod_changes_.front();
    mod_changes_.pop_front();
    const int k = std::min(int(c.size()), n - 1);
    std::memcpy(out, c.data(), std::size_t(k));
    out[k] = 0;
    return k;
}

PcPage& PcPage::instance() {
    static PcPage* p = new PcPage();   // never destroyed (the render thread may outlive static destruction)
    return *p;
}

bool PcPage::frame_body(const std::array<std::uint8_t, 32>& pad, float seconds, const std::string& ini, const MenuMouse::PagePointer* mouse,
                   float aspect) {
    publish_music();
    if (open_requested_.exchange(false) && !active_.load()) {
        menu_.open(menu_.tab());
        active_.store(true);
        visit_ = settings_;          // nextstart: what the question box compares with at the close
        visit_capture_ = true;
        ask_open_ = false;
        std::printf("[b3settings] PC SETTINGS opened\n");
        std::fflush(stdout);
    }
    const bool paint_changed = paint_step(ini);   // paintsel
    host_step();                                  // online3
    if (!active_.load()) return paint_changed;
    if (host_open_.load()) {
        host_frame(seconds, mouse);
        return paint_changed;
    }
    if (paint_open_.load()) {
        paint_aspect_ = aspect;   // paint2: the picker's pointer
        return paint_frame(pad, seconds, ini, mouse) || paint_changed;
    }
    UiTiming& timing = ui_timing();
    const std::uint64_t t_frame = timing.on ? SDL_GetTicksNS() : 0;
    b3settings::Input in;
    // the left stick (sample bytes 4 / 5, 0x80 centre) as the D-pad, as the game's menus take it
    const int lx = int(pad[4]) - 0x80, ly = int(pad[5]) - 0x80;
    in.up = pressed(pad, kUp) || ly < -0x40;
    in.down = pressed(pad, kDown) || ly > 0x40;
    in.left = pressed(pad, kLeft) || lx < -0x40;
    in.right = pressed(pad, kRight) || lx > 0x40;
    in.confirm = pressed(pad, kCross);
    in.back = pressed(pad, kTriangle) || pressed(pad, kStart);
    in.previous_tab = pressed(pad, kL1);
    in.next_tab = pressed(pad, kR1);
    in.reset = pressed(pad, kSquare);   // rebind2: the focused control back to its default
    // devnav1: the previous / next section (a long tab: DEVELOPER): PageUp / PageDown, a controller's L2 / R2
    // settingsui: and a controller's right stick up / down (the PS2 report's L2 / R2 carry nothing in the menus on the
    // Xbox layout); the prompt bar shows it
    const int page = NativePad::instance().page_keys() | NativePad::instance().section_stick();
    in.previous_section = (page & 1) != 0 || pressed(pad, kL2);
    in.next_section = (page & 2) != 0 || pressed(pad, kR2);
    in.seconds = std::clamp(seconds, 0.0f, 0.1f);
    if (mouse && mouse->have && aspect > 0.0f) {   // mac5: the pointer in the page's picture (b3settings' pointer rules)
        float fw = 0, fh = 0;
        hud_43_box_fractions(aspect, fw, fh);
        in.pointer = std::array<float, 2>{(mouse->x - 0.5f * (1.0f - fw)) / fw * 640.0f, (mouse->y - 0.5f * (1.0f - fh)) / fh * 448.0f};
        in.pointer_moved = mouse->moved;
        in.click = mouse->click;
        in.click_held = mouse->held;
        in.wheel = mouse->wheel;
        in.back = in.back || mouse->back;
    }
    b3settings::Env env;
#if defined(_WIN32)
    env.graphics_api = true;   // d3d12: the GRAPHICS API row
#endif
    fill_cars(env);   // chooserivals: the RIVAL rows' cars
    env.hd_pack = (std::getenv("B3_HD_PACK") != nullptr && *std::getenv("B3_HD_PACK")) || b3asset::hd_textures() != nullptr;
    env.hd_pack_loaded = b3asset::hd_textures() != nullptr;
    env.xbox_textures = !b3asset::hd_xbox_folder().empty();   // xboximport: the XBOX TEXTURES row
    bool hd_changed = false;
    {   // mac5: a folder chosen in the dialog (its callback may run on another thread)
        std::lock_guard<std::mutex> lock(save_m_);
        if (hd_pending_) {
            hd_pending_ = false;
            if (settings_.hd_pack_dir != hd_pending_dir_) { settings_.hd_pack_dir = hd_pending_dir_; hd_changed = true; }
        }
        env.hd_pack_status = hd_status_;
    }
    bool music_changed = false;
    {   // a music folder chosen in the dialog
        std::lock_guard<std::mutex> lock(save_m_);
        if (music_pending_) {
            music_pending_ = false;
            if (settings_.music_folder != music_pending_dir_) { settings_.music_folder = music_pending_dir_; music_changed = true; }
        }
        env.music_status = music_status_;
    }
    env.music = true;   // native_play plays it (tools/native/custom_soundtrack.h)
    env.game_dj = game_dj_.load();   // issue #20: DJ TALKS shows Never while the game's own DJ option is off
    if (const int h = hdr_state_.load(); h >= 0) {   // hdr (GitHub #44)
        env.hdr = h & 1;
        env.hdr_output = (h >> 1) & 3;
        env.hdr_auto_paper = (h >> 3) & 4095;
        env.hdr_auto_peak = (h >> 15) & 16383;
    }
    bool lang_changed = false;
    {   // langask: a disc chosen in the language question's dialog: its languages imported (<prefs>/languages, as the
        // launcher's IMPORT LANGUAGES does), the language picked chosen when it came with them
        std::string path, wanted;
        {
            std::lock_guard<std::mutex> lock(save_m_);
            if (lang_pending_) { lang_pending_ = false; path = lang_pending_path_; wanted = lang_wanted_; }
        }
        if (!path.empty()) {
            scan_languages();
            std::string why;
            const auto done = languages_root_.empty() ? std::vector<b3asset::language::Language>{}
                                                      : b3asset::language::import_from_disc(b3io::u8path(path), languages_root_.parent_path(), &why);
            languages_scanned_ = false;
            languages_.clear();
            scan_languages();
            const bool got = std::any_of(done.begin(), done.end(), [&](const auto& l) { return l.code == wanted; });
            if (got && settings_.language != wanted) { settings_.language = wanted; lang_changed = true; }
            std::printf("[b3settings] LANGUAGE: %zu languages imported from %s%s%s\n", done.size(), path.c_str(),
                        got ? ("; " + wanted + " chosen (from the next start)").c_str() : "", done.empty() ? (": " + why).c_str() : "");
            std::fflush(stdout);
        }
    }
    scan_languages();
    env.languages = languages_;   // the launcher imports them (IMPORT LANGUAGES)
    // eudisc: a European disc's default language (no US text: no "English" first; English is one to ask about)
    env.disc_language = disc_language_;   // (scan_languages: once)
    // langask: then the others (a pick asks); jpdisc: none on the Japanese disc (its default language JA: its font draws no other)
    env.languages_missing = b3asset::language::missing(languages_, !env.disc_language.empty(), env.disc_language == "JA");
    {
        std::lock_guard<std::mutex> lock(music_m_);
        env.now_playing = now_playing_;   // nowplaying1
    }
    if (save_.info) {   // save1: the SAVES tab
        char folder[1024] = {};
        env.profile = save_.info(folder, int(sizeof folder));
        env.saves_folder = folder;
        if (env.profile > 0) {   // the save files there (save_store.h layout), and the one the next start uses
            namespace fs = std::filesystem;
            std::error_code ec;
            for (std::size_t k = 0; k < env.profile_used.size(); ++k) {
                const std::string n = "profile-" + std::to_string(k + 1);
                env.profile_used[k] = fs::exists(b3io::u8path(folder) / (n + ".sav"), ec) || fs::is_directory(b3io::u8path(folder) / n, ec);
            }
            if (FILE* f = b3io::fopen(b3io::u8path(folder) / "active-slot.txt", "rb")) {
                int v = 0;
                if (std::fscanf(f, "%d", &v) == 1 && v >= 1 && v <= int(env.profile_used.size())) env.next_profile = v;
                std::fclose(f);
            }
        }
        save_profile_ = env.profile;
        save_folder_ = env.saves_folder;
        char text[512] = {};
        const int serial = save_.status ? save_.status(text, int(sizeof text)) : 0;
        std::lock_guard<std::mutex> lock(save_m_);
        if (serial != save_serial_seen_) { save_serial_seen_ = serial; save_local_.clear(); }
        env.save_status = !save_local_.empty() ? save_local_ : serial ? std::string(text) : std::string();
    }
    std::vector<b3mod::SettingRow> mod_rows;   // sdk2b: the MODS tab (a section per mod, then its rows)
    {
        std::lock_guard<std::mutex> lock(mod_m_);
        mod_rows = mod_rows_;
    }
    std::string last_mod;
    for (std::size_t k = 0; k < mod_rows.size(); ++k) {
        const b3mod::SettingRow& m = mod_rows[k];
        auto upper = [](std::string s) {
            for (char& c : s)
                if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
            return s;
        };
        if (m.mod != last_mod) {
            last_mod = m.mod;
            b3settings::Row sec;
            sec.id = b3settings::kSectionModBase + std::uint32_t(k);
            sec.kind = b3settings::RowKind::kSection;
            sec.label = upper(m.mod);
            env.mod_rows.push_back(std::move(sec));
        }
        b3settings::Row r;
        r.id = b3settings::kModRowBase + std::uint32_t(k);
        r.label = upper(m.label);
        r.description = m.description;
        r.value = std::size_t(std::max(m.value, 0));
        if (m.kind == b3mod::SettingKind::kSlider) {
            r.kind = b3settings::RowKind::kSlider;
            r.levels = m.count;
            r.level_text = std::to_string(m.value);
        } else {
            r.kind = m.kind == b3mod::SettingKind::kToggle ? b3settings::RowKind::kToggle : b3settings::RowKind::kChoice;
            r.values = m.values;
        }
        env.mod_rows.push_back(std::move(r));
    }
    const std::uint64_t t_tabs = timing.on ? SDL_GetTicksNS() : 0;
    env.extra_tabs = TuneConsole::instance().tabs(settings_.developer_mods != 0);   // tune4 (tuneconsole.h)
    if (timing.on && !env.extra_tabs.empty()) timing.add(0, ms_since(t_tabs));
    controls_family();                    // padlayout: the layout each player's pad gets (Auto)
    controls_flow(pad, seconds, mouse);   // remap1: a rebind's input, before the rows are built
    controls_env(env);
    portable_scan();
    env.portable = portable_;   // portable mode (1.3.0)
    if (visit_capture_) {   // nextstart: SAVE FILE AT START at the opening (a file: the rows read it)
        visit_capture_ = false;
        visit_next_profile_ = env.next_profile;
    }
    if (const char* t = std::getenv("B3_LANGASK_TEST"); t && *t && !lang_test_done_ && !ask_open_) {
        // checks: B3_LANGASK_TEST=<code> raises the language question at the page's first frame, as a LANGUAGE pick of
        // that (not imported) language does
        lang_test_done_ = true;
        ask_language_ = t;
        ask_open_ = true;
        ask_menu_.open(0);
        ask_menu_.set_panel_pointer(true);
    }
    if (ask_open_ && !ask_language_.empty()) return language_ask_frame(in, env) || lang_changed;   // langask
    if (ask_open_) return ask_frame(in, env, ini);   // nextstart: the question box takes the input until answered
    if (!audit_done_ && b3io::getenv("B3_TEXT_AUDIT")) { audit_env_ = env; audit_env_ready_ = true; }   // textfit
    b3settings::Content content = b3settings::build_content(settings_, env);
    content.text = b3settings::UiText::kSharp;   // sharptext: PC SETTINGS' text sharp at the output's resolution (the first screen on it)
    if (flow_.active()) content.popup = flow_.message(pad_style());   // the menu takes no input while it shows
    // settingsui: the prompt bar follows the last input: the mouse (its words), the keyboard or a controller (glyphs)
    content.prompt_device = MenuMouse::instance().used_last()            ? b3settings::Content::PromptDevice::kMouse
                            : prompt_device_ == PromptDevice::kKeyboard ? b3settings::Content::PromptDevice::kKeyboard
                                                                         : b3settings::Content::PromptDevice::kPad;
    b3settings::translate(content, b3settings::ui_language(settings_, env));   // 1.1: our own text in the player's language
    {   // nextstart: the next-start rows changed since this run's start, marked (SAVE FILE AT START: the one in use then)
        b3settings::Env env_started = env;
        env_started.next_profile = 0;
        b3settings::mark_pending(content, started_, env_started, b3settings::ui_language(settings_, env));
    }
    const b3settings::Frame f = menu_.update(content, in);
    if (timing.on) {
        const double ms = ms_since(t_frame);
        timing.add(1, ms);
        const std::size_t rows = menu_.tab() < content.tabs.size() ? content.tabs[menu_.tab()].rows.size() : 0;
        if (menu_.focus() != timing.last_focus || menu_.tab() != timing.last_tab) {
            if (timing.last_focus != std::size_t(-1))
                std::printf("[b3ui] PC SETTINGS: tab %zu row %zu of %zu (%s%s%s%s), the step %.3f ms\n", menu_.tab(), menu_.focus(), rows,
                            in.up ? "up " : "", in.down ? "down " : "", in.previous_section ? "page up " : "",
                            in.next_section ? "page down " : "", ms);
            timing.last_focus = menu_.focus();
            timing.last_tab = menu_.tab();
        }
        timing.report(menu_.tab(), rows);
    }
    bool changed = false;
    for (const b3settings::Edit& e : f.edits) {
        if (controls_edit(e)) continue;   // remap1
        if (e.id >= b3settings::kModRowBase && e.id < b3settings::kModRowEnd) {   // sdk2b: for native_play (its next VBlank)
            const std::size_t k = e.id - b3settings::kModRowBase;
            std::lock_guard<std::mutex> lock(mod_m_);
            if (k < mod_rows_.size() && e.value < mod_rows_[k].count) {
                mod_rows_[k].value = int(e.value);
                mod_changes_.push_back(mod_rows_[k].qualified() + "=" + b3mod::value_text(mod_rows_[k], int(e.value)));
                ++edits_;
            }
            continue;
        }
        if (TuneConsole::instance().edit(e)) continue;   // tune4: a DEVELOPER row (its edits go to native_play)
        if (e.id == b3settings::kRowDjTiming && game_dj_.load() >= 0) {   // issue #20: Never is the game's own DJ option
            if (e.value == 2) { dj_request_.store(0); game_dj_.store(0); continue; }   // shown at once; native_play sets it
            if (game_dj_.load() == 0) { dj_request_.store(1); game_dj_.store(1); }      // back on, then the timing below
        }
        if (e.action && (e.id == b3settings::kActionExportSave || e.id == b3settings::kActionImportSave ||
                         e.id == b3settings::kActionOpenSaveFolder)) {
            save_action(e.id, env);
            continue;
        }
        if (e.action && e.id == b3settings::kActionChooseHdPack) {   // mac5: the system's folder dialog
            if (const char* given = std::getenv("B3_HD_PACK_DIALOG"); given) { hd_folder_done(given, nullptr); continue; }   // scripted
            const std::string start = settings_.hd_pack_dir.empty() ? std::string() : settings_.hd_pack_dir;
            SDL_ShowOpenFolderDialog([](void* user, const char* const* files, int) {
                                         static_cast<PcPage*>(user)->hd_folder_done(files ? files[0] : nullptr, files ? nullptr : SDL_GetError());
                                     },
                                     this, nullptr, start.empty() ? nullptr : start.c_str(), false);
            continue;
        }
        if (e.action && e.id == b3settings::kActionChooseMusic) {   // the system's folder dialog
            if (const char* given = std::getenv("B3_MUSIC_DIALOG"); given) { music_folder_done(given, nullptr); continue; }   // scripted
            const std::string start = settings_.music_folder;
            SDL_ShowOpenFolderDialog([](void* user, const char* const* files, int) {
                                         static_cast<PcPage*>(user)->music_folder_done(files ? files[0] : nullptr, files ? nullptr : SDL_GetError());
                                     },
                                     this, nullptr, start.empty() ? nullptr : start.c_str(), false);
            continue;
        }
        if (e.action && e.id == b3settings::kActionClearMusic) {
            if (!settings_.music_folder.empty()) { settings_.music_folder.clear(); changed = true; ++edits_; }
            std::lock_guard<std::mutex> lock(save_m_);
            music_status_ = "No music folder: the game's EA TRAX songs.";
            continue;
        }
        if (e.action && e.id == b3settings::kActionClearHdPack) {
            if (!settings_.hd_pack_dir.empty()) { settings_.hd_pack_dir.clear(); changed = true; ++edits_; }
            std::lock_guard<std::mutex> lock(save_m_);
            hd_status_ = "No HD pack from the next start.";
            continue;
        }
        if (e.id == b3settings::kRowSaveFile) {   // active-slot.txt (read at the next start)
            const int slot = int(e.value) + 1;
            const std::filesystem::path file = b3io::u8path(env.saves_folder) / "active-slot.txt";
            const std::string path = b3io::u8string(file);
            const bool ok = b3io::replace_file(file, std::to_string(slot) + "\n");   // fsrobust
            set_local_status(ok ? (slot == env.profile ? "SAVE FILE " + std::to_string(slot) + " STAYS IN USE"
                                                       : "SAVE FILE " + std::to_string(slot) + " FROM THE NEXT START")
                                : "CANNOT WRITE " + path);
            continue;
        }
        if (e.id == b3settings::kRowPortable) {   // portable mode (1.3.0): asked of the launcher (it moves the data)
            if (!portable_.shown || !portable_.disabled.empty()) continue;
            const bool want = e.value != 0;
            if (want == portable_.on) {
                b3io::clear_portable_request(b3io::u8path(portable_dir_));
                portable_.request = -1;
            } else if (b3io::write_portable_request(b3io::u8path(portable_dir_), want)) {
                portable_.request = want ? 1 : 0;
            }
            std::printf("[b3settings] PORTABLE MODE: %s\n", portable_.request < 0 ? "as it is" : portable_.request ? "on at the launcher's next start"
                                                                                                          : "off at the launcher's next start");
            continue;
        }
        if (std::string ask; b3settings::language_edit(settings_, env, e, &ask)) {   // 1.0.1
            if (ask.empty()) { changed = true; ++edits_; continue; }
            ask_language_ = ask;   // langask: not imported -- the box says so and offers the import
            ask_open_ = true;
            ask_menu_.open(0);
            ask_menu_.set_panel_pointer(true);
            ask_menu_.hold_until_released();
            std::printf("[b3settings] LANGUAGE: %s is not imported: asked for the import\n", ask.c_str());
            std::fflush(stdout);
            break;
        }
        if (b3settings::rival_edit(settings_, env, e)) { changed = true; ++edits_; continue; }      // chooserivals
        if (b3settings::apply_edit(settings_, e)) { changed = true; ++edits_; }
    }
    if (hd_changed) { changed = true; ++edits_; }
    if (music_changed) { changed = true; ++edits_; }
    if (lang_changed) { changed = true; ++edits_; }   // langask: the picked language, imported
    if (changed) ++serial_;
    if (f.close && !flow_.active()) {   // nextstart: a next-start row changed in this visit: the question box first
        b3settings::Env env_visit = env;
        env_visit.next_profile = visit_next_profile_;
        std::vector<b3settings::PendingChange> ch = b3settings::next_start_changes(visit_, env_visit, settings_, env);
        if (!ch.empty()) {
            const std::string lang = b3settings::ui_language(settings_, env);
            std::string list;
            for (b3settings::PendingChange& c : ch) {
                list += (list.empty() ? "" : ", ") + c.label + " " + c.before + " > " + c.after;
                c.label = b3settings::translate_text(c.label, lang);
                c.before = b3settings::translate_text(c.before, lang);
                c.after = b3settings::translate_text(c.after, lang);
            }
            ask_changes_ = std::move(ch);
            ask_open_ = true;
            ask_menu_.open(0);
            ask_menu_.set_panel_pointer(true);
            ask_menu_.hold_until_released();   // (the press that closed the page does not answer the box)
            std::printf("[b3settings] PC SETTINGS: settings for the next start changed (%s): asked%s\n", list.c_str(),
                        replay_playback_ ? " (a replay plays: no restart)" : in_race_ ? " (in a race)" : "");
            std::fflush(stdout);
            return changed;
        }
    }
    if (f.close && close_page(ini)) changed = true;
    return changed;
}

bool PcPage::close_page(const std::string& ini) {
    bool changed = false;
    {
        if (flow_.active()) {   // remap1: a rebind left open
            flow_.cancel();
            NativePad::instance().end_capture();
        }
        active_.store(false);
        std::string why;
        if (controls_unsynced_) {   // fsrobust: the edits' controls.ini, flushed to the disk once
            controls_unsynced_ = false;
            if (controls_unread_ || !b3native::input::save_controls(controls_path_, controls_, &why))
                std::printf("[b3controls] controls.ini NOT SAVED at the page's close: %s\n", why.c_str());
        }
        // settingsui: the file read again and only the page's own changes written (the launcher's edits meanwhile stay)
        const b3settings::Settings before = settings_;
        const bool saved = !ini.empty() && b3settings::save_merged(ini, saved_, settings_, &why);
        if (saved) {
            saved_ = settings_;
            if (!(settings_ == before)) ++serial_, changed = true;   // another program's changes taken in: applied too
        }
        std::printf("[b3settings] PC SETTINGS closed (%llu edits in all), preset %s, %s\n", static_cast<unsigned long long>(edits_),
                    b3settings::preset_name(b3settings::matching_preset(settings_)),
                    saved ? ("saved to " + ini).c_str() : ini.empty() ? "no ini" : why.c_str());
        std::fflush(stdout);
    }
    return changed;
}

void PcPage::flush_at_exit(const std::string& ini) {
    if (active_.load() || ask_open_) {
        ask_open_ = false;   // (an unanswered next-start question: KEEP, as Back)
        close_page(ini);
        publish_settings();   // (readfix2 [1]: the game thread may still read them)
        return;
    }
    if (paint_open_.load() || controls_unsynced_ || !(settings_ == saved_)) {
        std::string why;
        if (controls_unsynced_) {
            controls_unsynced_ = false;
            if (controls_unread_ || !b3native::input::save_controls(controls_path_, controls_, &why))
                std::printf("[b3controls] controls.ini NOT SAVED at the end: %s\n", why.c_str());
        }
        const bool saved = !(settings_ == saved_) && save_now(ini, why);
        if (saved) std::printf("[b3settings] PC SETTINGS: the open panel's changes saved at the end to %s\n", ini.c_str());
        std::fflush(stdout);
    }
}

// nextstart: the question box (page.h restart_ask_content): KEEP (also Back), APPLY AND RESTART, REVERT
bool PcPage::ask_frame(const b3settings::Input& in, const b3settings::Env& env, const std::string& ini) {
    const std::string lang = b3settings::ui_language(settings_, env);
    b3settings::Content c = b3settings::restart_ask_content(ask_changes_, in_race_, !replay_playback_);
    c.text = b3settings::UiText::kSharp;   // sharptext: PC SETTINGS' restart question too
    c.prompt_device = MenuMouse::instance().used_last()            ? b3settings::Content::PromptDevice::kMouse
                      : prompt_device_ == PromptDevice::kKeyboard ? b3settings::Content::PromptDevice::kKeyboard
                                                                   : b3settings::Content::PromptDevice::kPad;
    b3settings::translate(c, lang);
    const b3settings::Frame f = ask_menu_.update(c, in);
    int answer = f.close ? 0 : -1;   // 0 keep, 1 restart, 2 revert
    for (const b3settings::Edit& e : f.edits) {
        if (!e.action) continue;
        if (e.id == b3settings::kActionAskKeep) answer = 0;
        else if (e.id == b3settings::kActionAskRestart && !replay_playback_) answer = 1;
        else if (e.id == b3settings::kActionAskRevert) answer = 2;
    }
    if (answer < 0) return false;
    bool changed = false;
    if (answer == 2) {   // the visit's values back (SAVE FILE AT START: active-slot.txt rewritten as it was)
        b3settings::revert_next_start(settings_, visit_);
        if (env.next_profile != visit_next_profile_ && !env.saves_folder.empty()) {
            const int slot = visit_next_profile_ > 0 ? visit_next_profile_ : env.profile;
            if (slot > 0) b3io::replace_file(b3io::u8path(env.saves_folder) / "active-slot.txt", std::to_string(slot) + "\n");
        }
        changed = true;
        ++edits_;
        ++serial_;
    }
    std::printf("[b3settings] PC SETTINGS: the next-start settings: %s\n",
                answer == 0 ? "kept (applied at the next start)" : answer == 1 ? "applied: the game starts again" : "reverted");
    std::fflush(stdout);
    ask_open_ = false;
    if (close_page(ini)) changed = true;
    if (answer == 1) restart_requested_.store(true);   // (after the ini is saved)
    return changed;
}

// langask: the language question (page.h language_ask_content): IMPORT LANGUAGES opens the system's file dialog for a
// European disc image; CANCEL (also Back) leaves the language as it is
bool PcPage::language_ask_frame(const b3settings::Input& in, const b3settings::Env& env) {
    const std::string lang = b3settings::ui_language(settings_, env);
    b3settings::Content c = b3settings::language_ask_content(ask_language_, lang);
    c.text = b3settings::UiText::kSharp;
    c.prompt_device = MenuMouse::instance().used_last()            ? b3settings::Content::PromptDevice::kMouse
                      : prompt_device_ == PromptDevice::kKeyboard ? b3settings::Content::PromptDevice::kKeyboard
                                                                   : b3settings::Content::PromptDevice::kPad;
    b3settings::translate(c, lang);
    const b3settings::Frame f = ask_menu_.update(c, in);
    int answer = f.close ? 0 : -1;   // 0 cancel, 1 import
    for (const b3settings::Edit& e : f.edits) {
        if (!e.action) continue;
        if (e.id == b3settings::kActionLangAskCancel) answer = 0;
        else if (e.id == b3settings::kActionLangAskImport) answer = 1;
    }
    if (answer < 0) return false;
    const std::string code = ask_language_;
    ask_language_.clear();
    ask_open_ = false;
    std::printf("[b3settings] LANGUAGE: %s: %s\n", code.c_str(), answer ? "import: the disc dialog" : "cancelled (the language stays)");
    std::fflush(stdout);
    if (answer == 1) {
        {
            std::lock_guard<std::mutex> lock(save_m_);
            lang_wanted_ = code;
        }
        if (const char* given = std::getenv("B3_LANGUAGE_DIALOG"); given) { language_disc_done(given, nullptr); return false; }   // scripted
        static const SDL_DialogFileFilter kDisc[] = {{"Disc images (.iso, .bin, .chd)", "iso;bin;chd"}};
        SDL_ShowOpenFileDialog([](void* user, const char* const* files, int) {
                                   static_cast<PcPage*>(user)->language_disc_done(files ? files[0] : nullptr, files ? nullptr : SDL_GetError());
                               },
                               this, nullptr, kDisc, 1, nullptr, false);
    }
    return false;
}

void PcPage::language_disc_done(const char* path, const char* error) {
    std::lock_guard<std::mutex> lock(save_m_);
    if (!path || !*path) {   // (cancelled: the picked language forgotten, lead 2026-12-20)
        lang_wanted_.clear();
        std::printf("[b3settings] LANGUAGE: no disc chosen%s%s\n", error && *error ? ": " : "", error ? error : "");
        return;
    }
    lang_pending_ = true;
    lang_pending_path_ = path;
}

// ---- paintsel: the car paint panel on SELECT CAR (pcpage.h panel_open; tools/native/paint_select.h) ----

bool PcPage::save_now(const std::string& ini, std::string& why) {
    if (ini.empty()) { why = "no ini"; return false; }
    if (!b3settings::save_merged(ini, saved_, settings_, &why)) return false;
    saved_ = settings_;
    return true;
}

bool PcPage::paint_step(const std::string& ini) {
    NativePad& np = NativePad::instance();
    bool changed = false;
    {   // eightcol (review): the players' paints through 8 kept per car
        std::vector<EightPick> picks;
        {
            std::lock_guard<std::mutex> lk(eight_m_);
            picks.swap(eight_pending_);
        }
        if (!picks.empty()) {
            for (const EightPick& e : picks)
                settings_.eight_paints = b3settings::eight_paint_set(settings_.eight_paints, e.player, e.car, e.game, e.shown);
            changed = true;
            ++serial_;
            std::string why;
            const bool saved = !active_.load() && save_now(ini, why);
            std::printf("[b3settings] SELECT CAR: paint %d %s for %s (player %d; %s)\n", picks.back().shown + 1,
                        picks.back().shown == picks.back().game ? "(the game's) no longer kept" : "kept", picks.back().car.c_str(),
                        picks.back().player + 1, saved ? "saved" : active_.load() ? "saved at the close" : why.c_str());
            std::fflush(stdout);
        }
    }
    if (const int m = paint_game_pending_.exchange(0)) {   // the game's colour changed on SELECT CAR: Game paint again
        for (int p = 0; p < 2; ++p) {
            int& paint = p == 0 ? settings_.car_paint : settings_.p2_car_paint;
            if (!(m >> p & 1)) continue;
            if (paint != 1) {
                std::printf("[b3settings] SELECT CAR: the game's colour changed (player %d): CAR PAINT stays Game\n", p + 1);
            } else {
                paint = 0;
                changed = true;
                ++serial_;
                std::string why;
                const bool saved = !active_.load() && save_now(ini, why);   // (an open panel saves when it closes)
                std::printf("[b3settings] SELECT CAR: the game's colour changed (player %d): %s back to Game (%s)\n", p + 1,
                            p == 0 ? "CAR PAINT" : "P2 CAR PAINT", saved ? ("saved to " + ini).c_str() : active_.load() ? "saved at the close" : why.c_str());
            }
            std::fflush(stdout);
        }
    }
    if (paint_open_.load() && !paint_laid_) {   // opened by the game thread (paint_toggle): the menu, here
        paint_laid_ = true;
        paint_edits_ = 0;
        paint_last_ = b3native::input::neutral_sample();
        paint_layer_ = b3settings::kLayerBody;   // paint2
        paint_picker_ = b3settings::ColourPicker{};
        paint_menu_.open(0);
        std::printf("[b3settings] car paint panel opened (player %d)\n", paint_player_.load() + 1);
        std::fflush(stdout);
    }
    if (paint_open_.load() && np.paint_page() < 0) paint_close(ini, "SELECT CAR gone");
    return changed;
}

int PcPage::paint_toggle(int player) {
    if (paint_open_.load()) {
        paint_close_asked_.store(true);
        return 0;
    }
    if (active_.load()) return -1;   // PC SETTINGS
    paint_player_.store(player == 1 ? 1 : 0);
    paint_close_asked_.store(false);
    NativePad::instance().panel_feed(true, player == 1 ? 1 : 0);
    paint_open_.store(true);
    active_.store(true);
    return 1;
}

void PcPage::paint_close(const std::string& ini, const char* why_closed) {
    if (!paint_open_.load()) return;
    NativePad::instance().panel_feed(false);
    paint_laid_ = false;
    paint_close_asked_.store(false);
    paint_open_.store(false);
    active_.store(false);
    std::string why;
    const bool saved = save_now(ini, why);
    std::printf("[b3settings] car paint panel closed (%s; player %d, %llu edits): CAR PAINT %s, P2 CAR PAINT %s, FINISH %d, %s\n", why_closed,
                paint_player_.load() + 1, static_cast<unsigned long long>(paint_edits_), settings_.car_paint == 1 ? "Custom" : "Game",
                settings_.p2_car_paint == 1 ? "Custom" : "Game", settings_.paint_finish, saved ? ("saved to " + ini).c_str() : why.c_str());
    std::fflush(stdout);
}

bool PcPage::paint_frame(const std::array<std::uint8_t, 32>&, float seconds, const std::string& ini, const MenuMouse::PagePointer* mouse) {
    if (paint_close_asked_.load()) {   // the panel's button again (native_play, at its VBlank)
        paint_close(ini, "the CAR PAINT PANEL button");
        return false;
    }
    // the reports since the last frame, in VBlank order (player 2's panel: player 2's pad and the keyboard, not player
    // 1's pads: input_keys.h panel_report); none new: the last one held
    std::vector<std::array<std::uint8_t, 32>> reports = NativePad::instance().take_panel_reports();
    if (reports.empty()) reports.push_back(paint_last_);
    else paint_last_ = reports.back();
    bool changed = false;
    const float dt = std::clamp(seconds, 0.0f, 0.1f) / float(reports.size());
    for (const std::array<std::uint8_t, 32>& pad : reports) {
        if (paint_step_report(pad, dt, mouse)) changed = true;
        if (!paint_open_.load()) break;
    }
    if (paint_open_.load() && paint_back_) paint_close(ini, "Back");
    paint_back_ = false;
    return changed;
}

bool PcPage::paint_step_report(const std::array<std::uint8_t, 32>& pad, float seconds, const MenuMouse::PagePointer* mouse) {
    if (paint_back_) return false;
    const int lx = int(pad[4]) - 0x80, ly = int(pad[5]) - 0x80;
    const int player = paint_player_.load();
    if (paint_picker_.on()) {   // paint2: the colour picker takes the pad (and the pointer) until CONFIRM or BACK
        b3settings::PickerInput pi;
        pi.left = pressed(pad, kLeft) || lx < -0x40;
        pi.right = pressed(pad, kRight) || lx > 0x40;
        pi.up = pressed(pad, kUp) || ly < -0x40;
        pi.down = pressed(pad, kDown) || ly > 0x40;
        pi.hue_down = pressed(pad, kL1);
        pi.hue_up = pressed(pad, kR1);
        pi.fine = pressed(pad, kSquare);
        pi.accept = pressed(pad, kCross);
        pi.cancel = pressed(pad, kTriangle) || pressed(pad, kStart) || (mouse && mouse->have && mouse->back);
        pi.seconds = seconds;
        if (mouse && mouse->have && paint_aspect_ > 0.0f) {
            float fw = 0, fh = 0;
            hud_43_box_fractions(paint_aspect_, fw, fh);
            pi.pointer = std::array<float, 2>{(mouse->x - 0.5f * (1.0f - fw)) / fw * 640.0f, (mouse->y - 0.5f * (1.0f - fh)) / fh * 448.0f};
            pi.pointer_held = mouse->held || mouse->click;
        }
        const b3settings::Content shown = b3settings::paint_panel_content(settings_, player, paint_layer_);
        const std::size_t rows = shown.tabs.empty() ? 0 : shown.tabs[0].rows.size();
        const b3settings::Menu::PickerBoxes pb = b3settings::Menu::picker_boxes(b3settings::Menu::panel_detail_y(rows));
        std::copy(std::begin(pb.sq), std::end(pb.sq), pi.sq);
        std::copy(std::begin(pb.bar), std::end(pb.bar), pi.bar);
        const b3settings::ColourPicker::Result r = paint_picker_.step(pi);
        const b3settings::PaintLayerRef L = b3settings::paint_layer(settings_, player, paint_layer_);
        bool changed = false;
        if (r == b3settings::ColourPicker::Result::kChanged) {
            for (int k = 0; k < 3; ++k) *L.rgb[k] = paint_picker_.rgb()[k];
            *L.custom = 1;
            changed = true;
        } else if (r == b3settings::ColourPicker::Result::kCancelled) {   // the colour (and the switch) as before the picker
            for (int k = 0; k < 3; ++k) *L.rgb[k] = paint_picker_.saved()[k];
            *L.custom = paint_saved_custom_;
            changed = true;
        }
        {   // the rows as they now are, the picker drawn over the description (the rows take no input meanwhile)
            b3settings::Content content = b3settings::paint_panel_content(settings_, player, paint_layer_, paint_picker_.view());
            content.prompt_device = prompt_device_ == PromptDevice::kKeyboard ? b3settings::Content::PromptDevice::kKeyboard
                                                                              : b3settings::Content::PromptDevice::kPad;
            b3settings::translate(content, ui_language());
            b3settings::Input idle;
            idle.seconds = seconds;
            paint_menu_.update(content, idle);
        }
        if (r == b3settings::ColourPicker::Result::kAccepted || r == b3settings::ColourPicker::Result::kCancelled) {
            paint_menu_.hold_until_released();   // the press that closed it does not act on the rows
            std::printf("[b3settings] car paint panel: colour picker %s (player %d, layer %d: %02X%02X%02X)\n",
                        r == b3settings::ColourPicker::Result::kAccepted ? "kept" : "cancelled", player + 1, paint_layer_, *L.rgb[0], *L.rgb[1], *L.rgb[2]);
            std::fflush(stdout);
        }
        if (changed) {
            ++edits_;
            ++paint_edits_;
            ++serial_;
        }
        return changed;
    }
    b3settings::Input in;
    in.up = pressed(pad, kUp) || ly < -0x40;
    in.down = pressed(pad, kDown) || ly > 0x40;
    in.left = pressed(pad, kLeft) || lx < -0x40;
    in.right = pressed(pad, kRight) || lx > 0x40;
    in.confirm = pressed(pad, kCross);
    in.back = pressed(pad, kTriangle) || pressed(pad, kStart) || (mouse && mouse->have && mouse->back);
    in.seconds = seconds;
    b3settings::Content content = b3settings::paint_panel_content(settings_, player, paint_layer_);
    content.prompt_device = prompt_device_ == PromptDevice::kKeyboard ? b3settings::Content::PromptDevice::kKeyboard
                                                                      : b3settings::Content::PromptDevice::kPad;
    b3settings::translate(content, ui_language());
    const b3settings::Frame f = paint_menu_.update(content, in);
    bool changed = false;
    for (const b3settings::Edit& e : f.edits) {
        if (e.id == b3settings::kRowPaintLayer && !e.action) {   // paint2: the layer the rows edit (the panel's own)
            paint_layer_ = std::clamp(int(e.value), 0, b3settings::kPaintLayers - 1);
            continue;
        }
        if (e.id == b3settings::kActionPaintPicker && e.action) {   // paint2: the picker, from the layer's colour
            const b3settings::PaintLayerRef L = b3settings::paint_layer(settings_, player, paint_layer_);
            const int rgb[3] = {*L.rgb[0], *L.rgb[1], *L.rgb[2]};
            paint_saved_custom_ = *L.custom;
            paint_picker_.open(rgb);
            std::printf("[b3settings] car paint panel: colour picker opened (player %d, layer %d)\n", player + 1, paint_layer_);
            std::fflush(stdout);
            continue;
        }
        if (b3settings::apply_edit(settings_, e)) {
            changed = true;
            ++edits_;
            ++paint_edits_;
            if (e.id == b3settings::kActionPaintFactory + std::uint32_t(player)) {
                std::printf("[b3settings] car paint panel: factory colours (player %d)\n", player + 1);
                std::fflush(stdout);
            }
        }
    }
    if (changed) ++serial_;
    if (f.close) paint_back_ = true;
    return changed;
}

// ---- online3: the host panel (the ONLINE page's QUICK OPTIONS, FRIENDS: OPTIONS) ----

int PcPage::host_panel_open(const std::string& spec) {
    if (active_.load()) return -1;   // (PC SETTINGS or the paint panel)
    {
        std::lock_guard<std::mutex> l(host_mu_);
        host_spec_ = spec;
        host_events_.clear();
    }
    host_close_asked_.store(false);
    NativePad::instance().panel_feed(true, 0);
    host_open_.store(true);
    active_.store(true);
    return 1;
}

void PcPage::host_panel_rows(const std::string& spec) {
    std::lock_guard<std::mutex> l(host_mu_);
    host_spec_ = spec;
    host_focus_primed_ = false;   // (semsound: the new rows' focus is no move)
}

std::string PcPage::host_panel_take() {
    std::lock_guard<std::mutex> l(host_mu_);
    std::string e;
    e.swap(host_events_);
    return e;
}

void PcPage::host_panel_close() {
    if (host_open_.load()) host_close_asked_.store(true);
}

void PcPage::host_panel_base(const std::string& spec) {
    std::lock_guard<std::mutex> l(host_mu_);
    host_base_spec_ = spec;
}

void PcPage::host_panel_overlay(const std::string& spec) {
    std::lock_guard<std::mutex> l(host_mu_);
    const auto line2 = [](const std::string& x) { const std::size_t a = x.find('\n'); return a == std::string::npos ? std::string() : x.substr(a + 1, x.find('\n', a + 1) - a - 1); };
    if (line2(spec) != line2(host_overlay_spec_)) std::printf("[b3settings] the overlay: '%s'\n", line2(spec).c_str());
    host_overlay_spec_ = spec;
    overlay_on_.store(!spec.empty());
}

b3settings::Content PcPage::host_content() {
    std::string spec;
    {
        std::lock_guard<std::mutex> l(host_mu_);
        spec = host_spec_;
    }
    return host_content_of(spec);
}

b3settings::Content PcPage::host_content_of(const std::string& spec) {
    b3settings::Content c;
    b3settings::Tab t;
    std::size_t at = 0, n = 0;
    while (at <= spec.size()) {
        std::size_t end = spec.find('\n', at);
        if (end == std::string::npos) end = spec.size();
        const std::string line = spec.substr(at, end - at);
        at = end + 1;
        if (n++ == 0) {   // (the title; "\tbig": a message, its text in regular size)
            const std::size_t tab = line.find('\t');
            c.title = line.substr(0, tab);
            // ("\tkeypad\t<entry>\t<cross>\t<square>\t<start>": online's code keypad, 8 keys a row)
            if (tab != std::string::npos && line.compare(tab + 1, 6, "keypad") == 0) {
                std::vector<std::string> kf;
                for (std::size_t a = tab + 1;;) {
                    const std::size_t b = line.find('\t', a);
                    kf.push_back(line.substr(a, b == std::string::npos ? std::string::npos : b - a));
                    if (b == std::string::npos) break;
                    a = b + 1;
                }
                c.grid_cols = 8;
                c.entry = kf.size() > 1 ? kf[1] : std::string();
                for (std::size_t k = 0; k < 3; ++k) c.grid_words[k] = kf.size() > 2 + k ? kf[2 + k] : std::string();
            }
            c.note = tab != std::string::npos && line.substr(tab + 1) == "note";
            c.screen = tab != std::string::npos && (line.substr(tab + 1) == "screen" || line.substr(tab + 1) == "screenwide" || line.substr(tab + 1) == "screenroom");   // (online redesign: a full screen)
            c.room = tab != std::string::npos && line.substr(tab + 1) == "screenroom";   // (the ROOM)
            c.form = tab != std::string::npos && line.substr(tab + 1) == "screenform";   // (CREATE GAME)
            if (c.form) c.screen = true;
            c.wide = tab != std::string::npos && line.substr(tab + 1) == "screenwide";   // (a list screen)
            c.opaque = tab != std::string::npos && (line.substr(tab + 1) == "opaque" || line.substr(tab + 1) == "big");   // (a message: opaque too)
            c.big_description = tab != std::string::npos && (line.substr(tab + 1) == "big" || c.note);
            continue;
        }
        std::vector<std::string> f;
        for (std::size_t a = 0;;) {
            const std::size_t b = line.find('\t', a);
            f.push_back(line.substr(a, b == std::string::npos ? std::string::npos : b - a));
            if (b == std::string::npos) break;
            a = b + 1;
        }
        // (online redesign: a screen's side cards and key strip -- "card\t<title>", "info\t<label>\t<value>\t<rrggbb>",
        // "item\t<rrggbb>\t<name>\t<status>", "note\t<text>", "key\t<pad glyph>\t<key name>\t<word>[\tright]")
        if (f[0] == "card" && f.size() >= 2) { c.cards.push_back({f[1], {}, f.size() > 2 && f[2] == "rows"}); continue; }
        if ((f[0] == "msg" && f.size() >= 3) || (f[0] == "entry" && f.size() >= 2)) {   // (the ROOM's chat: a line, the typed line)
            if (c.cards.empty()) continue;
            b3settings::Content::ScreenLine l;
            l.kind = f[0] == "msg" ? 'm' : 'e';
            l.a = f[1];
            if (f.size() > 2) l.b = f[2];
            c.cards.back().lines.push_back(l);
            continue;
        }
        if (f[0] == "player" && f.size() >= 4 && !c.cards.empty()) {   // ("player\t<picture>\t<name>\t<car>[\t<right>]")
            b3settings::Content::ScreenLine l;
            l.kind = 'p';
            l.pic = f[1];
            l.a = f[2];
            l.b = f[3];
            if (f.size() > 4) l.c = f[4];
            if (f.size() > 5) l.d = f[5];
            c.cards.back().lines.push_back(l);
            continue;
        }
        if ((f[0] == "info" || f[0] == "item" || f[0] == "note") && !c.cards.empty()) {
            b3settings::Content::ScreenLine l;
            l.kind = f[0] == "info" ? 'i' : f[0] == "item" ? 'd' : 'n';
            if (l.kind == 'i' && f.size() >= 3) { l.a = f[1]; l.b = f[2]; l.colour = f.size() > 3 ? std::uint32_t(std::strtoul(f[3].c_str(), nullptr, 16)) : 0u; }
            if (l.kind == 'd' && f.size() >= 4) { l.colour = std::uint32_t(std::strtoul(f[1].c_str(), nullptr, 16)); l.a = f[2]; l.b = f[3]; }
            if (l.kind == 'n' && f.size() >= 2) l.a = f[1];
            c.cards.back().lines.push_back(l);
            continue;
        }
        if (f[0] == "songtext" && f.size() >= 4) { c.song_words = {f[1], f[2], f[3]}; continue; }   // [menus hook] (EA TRAX stalled: its words)
        if (f[0] == "key" && f.size() >= 4) { c.keys.push_back({f[1], f[2], f[3], f.size() > 4 && f[4] == "right"}); continue; }
        if (f[0] == "style" && f.size() >= 2) { c.style = f[1].empty() ? 0 : f[1][0]; continue; }
        if (f[0] == "fullframe") { c.fullframe = true; continue; }
        if (f[0] == "wash") { c.wash = true; continue; }   // [menus hook] (RESULTS over the race's scene: a dark wash under it)
        if (f[0] == "coverprompts") { c.cover_prompts = true; continue; }   // [menus hook] (the band over a held score page)
        if (f[0] == "logo" && f.size() >= 2) { c.logo = f[1]; continue; }        // (our own heading: semodern, shared)
        if (f[0] == "heading" && f.size() >= 2) { c.heading = f[1]; continue; }
        if (f[0] == "sharp") { c.text = b3settings::UiText::kSharp; continue; }   // sharptext: the screen's text sharp
        if (f[0] == "extraid") { c.extra_id = true; continue; }
        if (f[0] == "ccols" && f.size() >= 2) {
            c.c_cols.clear();
            for (std::size_t a = 0; a <= f[1].size();) {
                const std::size_t z = std::min(f[1].find('|', a), f[1].size());
                if (z > a) c.c_cols.push_back(std::strtof(f[1].substr(a, z - a).c_str(), nullptr));
                a = z + 1;
            }
            continue;
        }
        if (f[0] == "focus" && f.size() >= 2) { c.focus_first = std::uint32_t(std::strtoul(f[1].c_str(), nullptr, 10)); continue; }
        if (f[0] == "hint" && f.size() >= 2) { c.hint = f[1]; continue; }
        if (f[0] == "keyfree" && f.size() >= 2) { c.keys_from = std::strtof(f[1].c_str(), nullptr); continue; }
        // (a list screen: "tabs\t<a>|<b>|..\t<current>", "cols\t<x>|<x>|..", "head\t<first>|<column>|..")
        const auto split = [](const std::string& v) { std::vector<std::string> o; for (std::size_t a2 = 0;;) { const std::size_t b2 = v.find('|', a2); o.push_back(v.substr(a2, b2 == std::string::npos ? std::string::npos : b2 - a2)); if (b2 == std::string::npos) break; a2 = b2 + 1; } return o; };
        if (f[0] == "tabs" && f.size() >= 3) { c.screen_tabs = split(f[1]); c.screen_tab = std::size_t(std::strtoul(f[2].c_str(), nullptr, 10)); continue; }
        if (f[0] == "cols" && f.size() >= 2) { for (const std::string& x : split(f[1])) c.columns.push_back(std::strtof(x.c_str(), nullptr)); continue; }
        if (f[0] == "head" && f.size() >= 2) { c.columns_head = split(f[1]); continue; }
        if (f[0] == "tabsright" && f.size() >= 2) { c.tabs_right = f[1]; continue; }
        if (f.size() < 6) continue;
        b3settings::Row r;
        r.id = std::uint32_t(std::strtoul(f[0].c_str(), nullptr, 10));
        r.kind = f[1] == "a" ? b3settings::RowKind::kAction : b3settings::RowKind::kChoice;
        r.value = std::size_t(std::strtoul(f[2].c_str(), nullptr, 10));
        r.label = f[3];
        for (std::size_t a = 0;;) {
            const std::size_t b = f[4].find('|', a);
            r.values.push_back(f[4].substr(a, b == std::string::npos ? std::string::npos : b - a));
            if (b == std::string::npos) break;
            a = b + 1;
        }
        if (r.value >= r.values.size()) r.value = 0;
        r.description = f[5];
        t.rows.push_back(r);
    }
    c.tabs.push_back(t);
    c.prompt_device = prompt_device_ == PromptDevice::kKeyboard ? b3settings::Content::PromptDevice::kKeyboard : b3settings::Content::PromptDevice::kPad;
    b3settings::translate(c, ui_language());   // (the prompts' words; the rows come translated)
    c.title_menu_face = true;                  // (the heading face lacks the colon and accented capitals)
    c.words.close = c.words.close_short;       // (nothing to save: CLOSE)
    return c;
}

void PcPage::host_step() {
    if (host_open_.load() && !host_laid_) {   // opened by the game thread: the menu, here
        host_laid_ = true;
        host_back_ = false;
        host_armed_ = false;
        host_last_ = b3native::input::neutral_sample();
        host_menu_.open(0);
        host_focus_primed_ = false;
        host_menu_.hold_until_released();   // (the press that opened it does not act on the rows)
        host_menu_.set_panel_pointer(true);  // (the mouse on its rows and keys, as on the port's other menus)
        host_frames_ = 0;
        std::printf("[b3settings] host panel opened\n");
        std::fflush(stdout);
    }
    if (host_open_.load() && host_close_asked_.load()) host_close("by the game");
}

void PcPage::host_close(const char* why) {
    if (!host_open_.load()) return;
    NativePad::instance().panel_feed(false);
    host_laid_ = false;
    host_close_asked_.store(false);
    host_open_.store(false);
    active_.store(false);
    {
        std::lock_guard<std::mutex> l(host_mu_);
        if (std::strcmp(why, "Back") == 0) host_events_ += "k\n";   // (closed by the player's Back: its back sound -- online_ui)
        host_events_ += "x\n";
    }
    std::printf("[b3settings] host panel closed (%s)\n", why);
    std::fflush(stdout);
}

void PcPage::host_frame(float seconds, const MenuMouse::PagePointer* mouse) {
    std::vector<std::array<std::uint8_t, 32>> reports = NativePad::instance().take_panel_reports();
    const bool fresh = !reports.empty();   // (only the pad's own reports arm Back: not the one held from before)
    if (reports.empty()) reports.push_back(host_last_);
    else host_last_ = reports.back();
    const float dt = std::clamp(seconds, 0.0f, 0.1f) / float(reports.size());
    const b3settings::Content content = host_content();
    ++host_frames_;
    for (const std::array<std::uint8_t, 32>& pad : reports) {
        const int lx = int(pad[4]) - 0x80, ly = int(pad[5]) - 0x80;
        b3settings::Input in;
        if (&pad == &reports.back() && mouse && mouse->have) {   // (the mouse once a frame; a click only once the panel is up)
            in.pointer = std::array<float, 2>{mouse->x, mouse->y};
            in.pointer_moved = mouse->moved;
            in.click = mouse->click && host_frames_ > 6;
            in.click_held = mouse->held;
        }
        in.up = pressed(pad, kUp) || ly < -0x40;
        in.down = pressed(pad, kDown) || ly > 0x40;
        in.left = pressed(pad, kLeft) || lx < -0x40;
        in.right = pressed(pad, kRight) || lx > 0x40;
        const bool keypad = content.grid_cols != 0;   // (a keypad: Start is its DONE, Square its DELETE)
        // (a screen: Circle is OPTIONS and Square its extra, Triangle and Start (Esc) Back)
        const bool back = pressed(pad, kTriangle) || (!content.screen && pressed(pad, kCircle)) || (!keypad && pressed(pad, kStart));
        if (content.screen) {
            in.options = host_armed_ && pressed(pad, kCircle);
            in.extra = host_armed_ && pressed(pad, kSquare);
            in.tab_prev = host_armed_ && pressed(pad, kL1);
            in.tab_next = host_armed_ && pressed(pad, kR1);
        }
        // (armed by a fresh report with Cross, Triangle, Circle and Start all up: the press that opened the panel, Cross on
        // a row as a message opens, never acts in it, even when it reaches the panel's reports a frame late)
        if (!back && !pressed(pad, kCross) && fresh) host_armed_ = true;
        in.confirm = host_armed_ && pressed(pad, kCross);
        in.back = host_armed_ && (back || (mouse && mouse->have && mouse->back));
        if (keypad) {
            in.reset = host_armed_ && pressed(pad, kSquare);
            in.start = host_armed_ && pressed(pad, kStart);
        }
        in.seconds = dt;
        const b3settings::Frame f = host_menu_.update(content, in);
        {
            std::lock_guard<std::mutex> l(host_mu_);
            for (const b3settings::Edit& e : f.edits)
                host_events_ += e.action ? "a " + std::to_string(e.id) + "\n" : "v " + std::to_string(e.id) + " " + std::to_string(e.value) + "\n";
            if (f.options) host_events_ += "o\n";   // (online redesign: a screen's OPTIONS)
            if (f.extra)   // (and its extra; "extraid" in the spec: with the focused row's id -- FRIENDS' Remove)
                host_events_ += content.extra_id && host_menu_.focused_row_id() ? "s " + std::to_string(host_menu_.focused_row_id()) + "\n" : std::string("s\n");
            if (f.tab_prev) host_events_ += "<\n";  // (its tabs)
            if (f.tab_next) host_events_ += ">\n";
            // semsound (kept for online, whose screens play their move sound on it): the focus moved within the screen
            const std::uint32_t fid = host_menu_.focused_row_id();
            if (!host_focus_primed_.exchange(true)) host_focus_last_ = fid;
            else if (fid != host_focus_last_) {
                host_focus_last_ = fid;
                if (fid) host_events_ += "f " + std::to_string(fid) + "\n";
            }
        }
        if (f.close && content.screen) {   // (a screen's Back: told to the game thread, which leaves the screen itself)
            std::lock_guard<std::mutex> l(host_mu_);
            host_events_ += "b\n";
            continue;
        }
        if (f.close) { host_back_ = true; break; }
    }
    if (host_back_) host_close("Back");
    host_back_ = false;
}

// ---- remap1: the CONTROLS section (src/native/input_bindings.h) ----

void PcPage::controls_start(const std::string& path) {
    namespace in = b3native::input;
    controls_path_ = path;
    std::vector<std::string> warnings;
    const bool found = !path.empty() && in::load_controls(path, controls_, &warnings);
    if (!found) controls_ = in::default_controls();
    std::string text;   // saves160 (L4)
    controls_unread_ = !path.empty() && b3io::read_text(b3io::u8path(path), text) == b3io::ReadText::kFailed;
    if (controls_unread_) std::printf("[b3controls] %s could not be read: the controls are this run's only (the file left as it is)\n", path.c_str());
    for (const std::string& w : warnings) std::printf("[b3controls] %s\n", w.c_str());
    std::printf("[b3controls] %s: %s (controller layout: player 1 %s, player 2 %s)\n", path.empty() ? "no controls file" : path.c_str(),
                !found ? "the default controls" : controls_ == in::default_controls() ? "the default controls" : "custom controls",
                in::pad_layout_key(controls_.player[0].layout), in::pad_layout_key(controls_.player[1].layout));
    std::fflush(stdout);
    NativePad::instance().set_controls(controls_);
}

std::uint32_t PcPage::port_row_id(b3native::input::PortAction a) {
    using PA = b3native::input::PortAction;
    switch (a) {
    case PA::PhotoMotion: return b3settings::kActionCtlPhotoFirst;
    case PA::PhotoShutterFaster: return b3settings::kActionCtlPhotoFirst + 1;
    case PA::PhotoShutterSlower: return b3settings::kActionCtlPhotoFirst + 2;
    case PA::RaceTime: return b3settings::kActionCtlRaceTime;   // todrace
    case PA::PaintPanel: return b3settings::kActionCtlPaint;    // paintsel
    case PA::ShiftUp: return b3settings::kActionCtlShiftUp;     // gearbox
    case PA::ShiftDown: return b3settings::kActionCtlShiftDown;
    case PA::PartyMoonJump: return b3settings::kActionCtlPartyFirst;       // party1
    case PA::PartyCrash: return b3settings::kActionCtlPartyFirst + 1;
    case PA::PartyAiDriver: return b3settings::kActionCtlPartyFirst + 2;
    case PA::Replay: return b3settings::kActionCtlReplay;           // replayview
    case PA::ReplayCameraPrev: return b3settings::kActionCtlReplayFirst;   // replaycams
    case PA::ReplayCameraNext: return b3settings::kActionCtlReplayFirst + 1;
    case PA::ReplayCarPrev: return b3settings::kActionCtlReplayFirst + 2;
    case PA::ReplayCarNext: return b3settings::kActionCtlReplayFirst + 3;
    case PA::ReplayFreeCamera: return b3settings::kActionCtlReplayFirst + 4;
    case PA::RecordsBoard: return b3settings::kActionCtlRecordsBoard;   // records3
    default: return 0;
    }
}

std::vector<b3native::input::PortAction> PcPage::port_list(b3native::input::Device d) {
    std::vector<b3native::input::PortAction> o;
    for (int a = 0; a < b3native::input::kPortActions; ++a)
        if (b3native::input::port_listed(b3native::input::PortAction(a)) &&   // 1.3.0: TIME OF DAY PER RACE held back
            (d == b3native::input::Device::Keyboard || b3native::input::port_has_pad(b3native::input::PortAction(a)))) o.push_back(b3native::input::PortAction(a));
    return o;
}

b3native::input::PadStyle PcPage::pad_style() const {
    switch (prompt_device_) {
    case PromptDevice::kPlayStation: case PromptDevice::kPlayStationModern: return b3native::input::PadStyle::PlayStation;
    case PromptDevice::kXbox: return b3native::input::PadStyle::Xbox;
    case PromptDevice::kNintendo: return b3native::input::PadStyle::Nintendo;
    default: return b3native::input::PadStyle::Generic;
    }
}

void PcPage::controls_env(b3settings::Env& env) const {
    namespace in = b3native::input;
    b3settings::Env::Controls& k = env.controls;
    k.on = true;
    k.player = ctl_player_;
    k.device = ctl_device_;
    k.view = ctl_view_;
    k.status = ctl_status_;
    const in::Device dev = ctl_device_ == 0 ? in::Device::Keyboard : in::Device::Gamepad;
    const in::KeyCtx view = ctl_view_ == 0 ? in::KeyCtx::Drive : in::KeyCtx::Menu;   // padlayout: the controller's too
    if (ctl_player_ < 2) {   // padlayout: CONTROLLER LAYOUT, Auto worded for the player's pad
        const int type = NativePad::instance().pad_type(int(ctl_player_));
        k.layout = std::size_t(controls_.player[ctl_player_].layout);
        k.layout_auto = in::auto_text(in::page_family(controls_, int(ctl_player_)), type >= 0);
    }
    if (ctl_player_ >= 2) {   // rebind2: the shortcuts (port actions)
        for (in::PortAction a : port_list(dev)) {
            b3settings::Env::Controls::Action row;
            row.id = port_row_id(a);   // photoblur: the motion blur's in their own block
            row.label = in::port_label(a);
            row.value = in::bound_port_text(controls_, a, dev, pad_style());
            row.description = std::string(in::port_use(a)) + " Bound: " + row.value + ". CONFIRM: press a new " +
                              (dev == in::Device::Keyboard ? "key" : "button, stick or trigger") +
                              " for it; RIGHT: add one more" + (dev == in::Device::Gamepad ? " (held together with the rest)" : "") +
                              "; LEFT: remove the last; SQUARE: back to the default.";
            k.actions.push_back(std::move(row));
        }
        return;
    }
    for (in::Ds2 a : in::action_order()) {
        b3settings::Env::Controls::Action row;
        row.label = in::action_label(a);
        row.value = in::bound_text(controls_, int(ctl_player_), dev, a, view, pad_style());
        const std::string drive = in::action_use(a, true), menus = in::action_use(a, false);
        std::string use;
        if (!drive.empty()) use += "Driving: " + drive + ". ";
        if (!menus.empty()) use += "Menus: " + menus + ". ";
        row.description = use + "Bound: " + row.value + ". CONFIRM: press a new " +
                          (dev == in::Device::Keyboard ? "key" : "button, stick or trigger") +
                          " for it; RIGHT: add one more; LEFT: remove the last; SQUARE: back to the default.";
        k.actions.push_back(std::move(row));
    }
    if (dev == in::Device::Gamepad) {   // pad1: the player's gyro steering
        const in::GyroControls& g = controls_.player[std::min<std::size_t>(ctl_player_, 1)].gyro;
        k.gyro = true;
        k.gyro_mode = g.mode;
        k.gyro_axis = g.axis;
        k.gyro_sensitivity = std::size_t(std::clamp(g.sensitivity, 25, 300) / 25 - 1);
        k.gyro_dead_zone = std::size_t(std::clamp(g.dead_zone, 0, 10));
        const auto& ch = in::gyro_recentre_choices();
        k.gyro_recentre = std::size_t(std::find(ch.begin(), ch.end(), g.recentre) - ch.begin());
        for (in::PadInput p : ch) k.gyro_recentre_labels.push_back(p == in::PadInput::None ? "NONE" : in::pad_input_label(p, pad_style()));
    }
}

void PcPage::controls_family() {
    namespace in = b3native::input;
    for (int p = 0; p < in::kPlayers; ++p) {
        const int type = NativePad::instance().pad_type(p);
        in::set_page_family(controls_, p, type < 0 ? in::PadStyle::Generic : in::pad_family(type));
    }
}

// polish122: the LAST CHANGE row in the page's language: `shown` is `what` with the port's own words translated (the
// key and button names stay); the log keeps the English `what`
void PcPage::controls_changed(const std::string& what, const std::string& shown) {
    namespace in = b3native::input;
    NativePad::instance().set_controls(controls_);
    std::string why;
    // fsrobust: on every edit, replaced safely but not flushed to the disk (the render thread); once when the page closes
    if (controls_unread_) why = "controls.ini did not read at the start: left as it is";   // saves160 (L4)
    const bool saved = !controls_path_.empty() && !controls_unread_ && in::save_controls(controls_path_, controls_, &why, false);
    controls_unsynced_ = controls_unsynced_ || saved;
    const std::string lang = ui_language();
    const auto tr = [&lang](const std::string& s) { return b3settings::translate_text(s, lang); };
    ctl_status_ = (lang.empty() || shown.empty() ? tr(what) : shown) +   // English: `what` as before
                  (saved ? "" : controls_path_.empty() ? " " + tr("(this run only)")
                                                       : " " + b3settings::translate_format("(NOT SAVED: {})", why, lang));
    std::printf("[b3controls] %s; %s\n", what.c_str(),
                saved ? ("saved to " + controls_path_).c_str() : controls_path_.empty() ? "no controls file: this run only" : why.c_str());
    std::fflush(stdout);
}

bool PcPage::controls_edit(const b3settings::Edit& e) {
    namespace in = b3native::input;
    const in::Device dev = ctl_device_ == 0 ? in::Device::Keyboard : in::Device::Gamepad;
    const in::KeyCtx view = ctl_view_ == 0 ? in::KeyCtx::Drive : in::KeyCtx::Menu;   // padlayout: the controller's too
    const bool port = ctl_player_ >= 2;   // rebind2: the shortcuts
    const std::string who = port ? std::string("SHORTCUTS ") + (dev == in::Device::Keyboard ? "KEYBOARD " : "CONTROLLER ")
                                 : "PLAYER " + std::to_string(ctl_player_ + 1) + (dev == in::Device::Keyboard ? " KEYBOARD" : " CONTROLLER") +
                                       (view == in::KeyCtx::Drive ? " (DRIVING) " : " (MENUS) ");
    // polish122: the same in the page's language (LAST CHANGE)
    const std::string lang = ui_language();
    const auto tr = [&lang](const std::string& s) { return b3settings::translate_text(s, lang); };
    const std::string player_tr = tr("PLAYER") + " " + std::to_string(ctl_player_ + 1);
    const std::string who_tr = port ? tr("SHORTCUTS") + " " + tr(dev == in::Device::Keyboard ? "KEYBOARD" : "CONTROLLER") + " "
                                    : player_tr + " " + tr(dev == in::Device::Keyboard ? "KEYBOARD" : "CONTROLLER") + " (" +
                                          tr(view == in::KeyCtx::Drive ? "DRIVING" : "MENUS") + ") ";
    if (e.id != b3settings::kActionCtlResetAll) reset_all_armed_ = false;
    if (e.id == b3settings::kRowCtlPlayer) { ctl_player_ = std::min<std::size_t>(e.value, 2); return true; }
    if (e.id == b3settings::kRowCtlDevice) { ctl_device_ = std::min<std::size_t>(e.value, 1); return true; }
    if (e.id == b3settings::kRowCtlView) { ctl_view_ = std::min<std::size_t>(e.value, 1); return true; }
    if (e.id == b3settings::kRowCtlLayout && !port) {   // padlayout: the player's CONTROLLER LAYOUT (Custom keeps its bindings)
        const in::PadLayout l = in::PadLayout(std::min<std::size_t>(e.value, in::kPadLayouts - 1));
        if (l != controls_.player[ctl_player_].layout) {
            in::set_layout(controls_, int(ctl_player_), l);
            const int type = NativePad::instance().pad_type(int(ctl_player_));
            const std::string lt = in::layout_text(controls_.player[ctl_player_], in::page_family(controls_, int(ctl_player_)), type >= 0);
            controls_changed("PLAYER " + std::to_string(ctl_player_ + 1) + " CONTROLLER LAYOUT " + lt,
                             player_tr + " " + tr("CONTROLLER LAYOUT") + " " + tr(lt));
        }
        return true;
    }
    if (e.id >= b3settings::kRowCtlGyroMode && e.id <= b3settings::kRowCtlGyroRecentre) {   // pad1: gyro steering
        in::GyroControls& g = controls_.player[std::min<std::size_t>(ctl_player_, 1)].gyro;
        const in::GyroControls before = g;
        const std::size_t v = e.value;
        const auto& ch = in::gyro_recentre_choices();
        static const char* const kModes[] = {"OFF", "MIX", "REPLACE"};
        static const char* const kModeValues[] = {"Off", "Mix", "Replace"};   // the row's values (page.cpp)
        std::string what, shown;
        switch (e.id) {
        case b3settings::kRowCtlGyroMode:
            g.mode = std::uint8_t(std::min<std::size_t>(v, 2));
            what = std::string("GYRO STEERING ") + kModes[g.mode];
            shown = tr("GYRO STEERING") + " " + tr(kModeValues[g.mode]);
            break;
        case b3settings::kRowCtlGyroAxis:
            g.axis = std::uint8_t(std::min<std::size_t>(v, 1));
            what = g.axis ? "GYRO AXIS TURN" : "GYRO AXIS TILT";
            shown = tr("GYRO AXIS") + " " + tr(g.axis ? "Turn" : "Tilt");
            break;
        case b3settings::kRowCtlGyroSensitivity:
            g.sensitivity = int(std::min<std::size_t>(v, 11) + 1) * 25;
            what = "GYRO SENSITIVITY " + std::to_string(g.sensitivity) + "%";
            shown = tr("GYRO SENSITIVITY") + " " + std::to_string(g.sensitivity) + "%";
            break;
        case b3settings::kRowCtlGyroDeadZone:
            g.dead_zone = int(std::min<std::size_t>(v, 10));
            what = "GYRO DEAD ZONE " + std::to_string(g.dead_zone) + " DEG";
            shown = tr("GYRO DEAD ZONE") + " " + b3settings::translate_format("{} DEG", std::to_string(g.dead_zone), lang);
            break;
        default:
            g.recentre = ch[std::min(v, ch.size() - 1)];
            what = "GYRO RECENTRE " + (g.recentre == in::PadInput::None ? std::string("NONE") : in::pad_input_label(g.recentre, pad_style()));
            shown = tr("GYRO RECENTRE") + " " + (g.recentre == in::PadInput::None ? std::string("NONE") : in::pad_input_label(g.recentre, pad_style()));
            break;
        }
        if (!(g == before)) controls_changed("PLAYER " + std::to_string(ctl_player_ + 1) + " " + what, player_tr + " " + shown);
        return true;
    }
    if (e.id == b3settings::kActionCtlReset && e.action) {
        if (e.direction != 0) return true;   // left / right on the button: nothing
        if (port) {
            for (in::PortAction pa : port_list(dev)) in::reset_port(controls_, pa, dev);
        } else {
            in::reset(controls_, int(ctl_player_), dev);
        }
        controls_changed(who + "RESET TO DEFAULTS", who_tr + tr("RESET TO DEFAULTS"));
        return true;
    }
    if (e.id == b3settings::kActionCtlResetAll && e.action) {   // asks first: a second press does it
        if (e.direction != 0) return true;
        if (!reset_all_armed_) {
            reset_all_armed_ = true;
            ctl_status_ = "PRESS RESET ALL CONTROLS AGAIN TO PUT EVERYTHING BACK (ANY OTHER ROW CANCELS)";
            return true;
        }
        reset_all_armed_ = false;
        in::reset_all(controls_);
        controls_changed("ALL CONTROLS RESET TO DEFAULTS", tr("ALL CONTROLS RESET TO DEFAULTS"));
        return true;
    }
    if (!b3settings::is_ctl_action(e.id) || !e.action) return false;
    const std::size_t k = e.id - b3settings::kActionCtlFirst;
    if (port) {   // rebind2: a shortcut or a photo mode control (photoblur: its row id as controls_env gives it)
        const std::vector<in::PortAction> list = port_list(dev);
        std::size_t at = list.size();
        for (std::uint32_t i = 0, next = b3settings::kActionCtlFirst; i < list.size() && at == list.size(); ++i) {
            const std::uint32_t own = port_row_id(list[i]);
            if ((own ? own : next++) == e.id) at = i;
        }
        if (at >= list.size()) return true;
        const in::PortAction pa = list[at];
        if (e.direction == 2) {
            const in::Controls before = controls_;
            in::reset_port(controls_, pa, dev);
            if (!(controls_ == before)) {
                const std::string b = in::bound_port_text(controls_, pa, dev, pad_style());
                controls_changed(who + in::port_label(pa) + ": " + b, who_tr + tr(in::port_label(pa)) + ": " + b);
            }
            return true;
        }
        if (e.direction < 0) {
            const in::Controls before = controls_;
            in::remove_last_port(controls_, pa, dev);
            if (!(controls_ == before)) {
                const std::string b = in::bound_port_text(controls_, pa, dev, pad_style());
                controls_changed(who + in::port_label(pa) + ": " + b, who_tr + tr(in::port_label(pa)) + ": " + b);
            }
            return true;
        }
        flow_.begin_port(pa, dev, e.direction > 0);
        NativePad::instance().begin_capture(dev);
        flow_left_ = flow_right_ = flow_confirm_ = flow_back_ = true;
        std::printf("[b3controls] rebind: %s%s%s\n", who.c_str(), in::port_label(pa), e.direction > 0 ? " (add)" : "");
        std::fflush(stdout);
        return true;
    }
    if (k >= in::action_order().size()) return true;
    const in::Ds2 a = in::action_order()[k];
    if (e.direction == 2) {   // SQUARE: this one back to its default
        const in::Controls before = controls_;
        in::reset_action(controls_, int(ctl_player_), dev, a, view);
        if (!(controls_ == before)) {
            const std::string b = in::bound_text(controls_, int(ctl_player_), dev, a, view, pad_style());
            controls_changed(who + in::action_label(a) + ": " + b, who_tr + tr(in::action_label(a)) + ": " + b);
        }
        return true;
    }
    if (e.direction < 0) {   // LEFT: the last input shown goes
        const in::Controls before = controls_;
        if (in::remove_last(controls_, int(ctl_player_), dev, a, view) == in::Removed::kKeptForMenus) {   // settingsui
            ctl_status_ = tr(in::kKeptForMenusText);
            ++serial_;
            std::printf("[b3controls] %s%s: %s\n", who.c_str(), in::action_label(a), in::kKeptForMenusText);
            std::fflush(stdout);
            return true;
        }
        if (!(controls_ == before)) {
            const std::string b = in::bound_text(controls_, int(ctl_player_), dev, a, view, pad_style());
            controls_changed(who + in::action_label(a) + ": " + b, who_tr + tr(in::action_label(a)) + ": " + b);
        }
        return true;
    }
    flow_.begin(int(ctl_player_), dev, a, view, e.direction > 0);
    NativePad::instance().begin_capture(dev);
    flow_left_ = flow_right_ = flow_confirm_ = flow_back_ = true;   // the press that opened it is not an answer
    std::printf("[b3controls] rebind: %s%s%s\n", who.c_str(), in::action_label(a), e.direction > 0 ? " (add)" : "");
    std::fflush(stdout);
    return true;
}

void PcPage::controls_flow(const std::array<std::uint8_t, 32>& pad, float seconds, const MenuMouse::PagePointer* mouse) {
    namespace in = b3native::input;
    if (!flow_.active()) return;
    using S = in::RebindFlow::State;
    const in::Ds2 a = flow_.action();
    const auto finish = [&]() {
        NativePad::instance().end_capture();
        menu_.hold_until_released();   // settingsui: the input just taken (still held) does not also act on the page
        const std::string lang = ui_language();   // polish122: LAST CHANGE in the page's language
        const auto tr = [&lang](const std::string& s) { return b3settings::translate_text(s, lang); };
        if (flow_.state() == S::Done && flow_.is_port()) {
            const std::string b = in::bound_port_text(controls_, flow_.port_action(), flow_.device(), pad_style());
            controls_changed(std::string("SHORTCUTS ") + in::port_label(flow_.port_action()) + ": " + b,
                             tr("SHORTCUTS") + " " + tr(in::port_label(flow_.port_action())) + ": " + b);
        } else if (flow_.state() == S::Done) {
            const std::string b = in::bound_text(controls_, flow_.player(), flow_.device(), a, flow_.view(), pad_style());
            controls_changed("PLAYER " + std::to_string(flow_.player() + 1) + " " + in::action_label(a) + ": " + b,
                             tr("PLAYER") + " " + std::to_string(flow_.player() + 1) + " " + tr(in::action_label(a)) + ": " + b);
        } else {
            std::printf("[b3controls] rebind cancelled\n");
            std::fflush(stdout);
        }
    };
    if (flow_.state() == S::Waiting) {
        NativePad::Capture c;
        if (NativePad::instance().take_capture(c)) {
            if (c.cancel) flow_.cancel();
            else flow_.input(controls_, c.in);
            if (flow_.state() == S::Conflict) {
                NativePad::instance().end_capture();   // the answer comes from the page's own input
                flow_left_ = flow_right_ = flow_confirm_ = flow_back_ = true;
                std::printf("[b3controls] %s\n", flow_.message(pad_style()).c_str());
                std::fflush(stdout);
            }
        } else {
            flow_.tick(std::clamp(seconds, 0.0f, 0.1f));
        }
        if (!flow_.active()) finish();
        return;
    }
    // the conflict: LEFT / RIGHT choose, CONFIRM (or a click) applies, BACK cancels -- on fresh presses
    const int lx = int(pad[4]) - 0x80;
    const bool left = pressed(pad, kLeft) || lx < -0x40, right = pressed(pad, kRight) || lx > 0x40;
    const bool confirm = pressed(pad, kCross) || (mouse && mouse->click);
    const bool back = pressed(pad, kTriangle) || pressed(pad, kStart) || (mouse && mouse->back);
    if (left && !flow_left_) flow_.step(-1);
    if (right && !flow_right_) flow_.step(1);
    if (back && !flow_back_) flow_.cancel();
    else if (confirm && !flow_confirm_) flow_.choose(controls_);
    flow_left_ = left;
    flow_right_ = right;
    flow_confirm_ = confirm;
    flow_back_ = back;
    if (!flow_.active()) finish();
}

// ---- save1: export / import through the system's file dialog (SDL3); $B3NATIVE_SAVE_DIALOG=<path> answers it
// (scripted checks). Without a dialog (none on this system): export to <saves>/exports, import the first file in
// <saves>/import.
namespace {
struct DialogCall { PcPage* page; int kind; };
void SDLCALL dialog_cb(void* user, const char* const* files, int) {
    auto* c = static_cast<DialogCall*>(user);
    if (!files) c->page->dialog_done(c->kind, nullptr, SDL_GetError());
    else c->page->dialog_done(c->kind, files[0], nullptr);
    delete c;
}
std::string stamp() {
    const std::time_t t = std::time(nullptr);
    char b[32] = "export";
    if (const std::tm* tm = std::localtime(&t)) std::strftime(b, sizeof b, "%Y%m%d-%H%M%S", tm);
    return b;
}
}  // namespace

void PcPage::set_local_status(std::string s) {
    std::printf("[b3settings] SAVES: %s\n", s.c_str());
    std::fflush(stdout);
    std::lock_guard<std::mutex> lock(save_m_);
    save_local_ = std::move(s);
}

void PcPage::save_action(std::uint32_t id, const b3settings::Env& env) {
    if (!save_.request || env.profile <= 0) return;
    if (id == b3settings::kActionOpenSaveFolder) {
        if (const char* given = std::getenv("B3NATIVE_SAVE_DIALOG"); given && *given) {   // scripted: no window opened
            set_local_status("OPEN FOLDER " + env.saves_folder);
            return;
        }
        const std::string url = b3port::file_url(env.saves_folder);   // robust2: percent-encoded ("Application Support")
        // (the run log names every window the game asks the system to open: issue #3's reports of file manager windows)
        std::printf("[b3settings] SAVES: SAVE FOLDER > Open: asking the system to show %s\n", url.c_str());
        std::fflush(stdout);
        if (!SDL_OpenURL(url.c_str())) set_local_status(std::string("CANNOT OPEN THE FOLDER: ") + SDL_GetError());
        return;
    }
    const int kind = id == b3settings::kActionExportSave ? 1 : 2;
    if (const char* given = std::getenv("B3NATIVE_SAVE_DIALOG"); given && *given) {
        dialog_done(kind, given, nullptr);
        return;
    }
    static const SDL_DialogFileFilter kExport[] = {{"Burnout 3 port save", "sav"}};
    static const SDL_DialogFileFilter kImport[] = {{"Saves (.sav, .psu, .max, .xps, .ps2, .zip)", "sav;psu;max;xps;sps;ps2;mcd;mc2;vmc;bin;zip"},   // xboxsave: zip
                                                   {"All files", "*"}};
    const std::string def = (std::filesystem::path(env.saves_folder) / ("Burnout3-profile-" + std::to_string(env.profile) + ".sav")).string();
    if (kind == 1) SDL_ShowSaveFileDialog(dialog_cb, new DialogCall{this, kind}, nullptr, kExport, 1, def.c_str());
    else {   // 1.1: the dialog starts in PCSX2's memory card folder when there is one (pcsx2_cards.h), else the save folder
        b3native::save::Pcsx2Homes h;
        const char* home = SDL_GetUserFolder(SDL_FOLDER_HOME);
        const char* docs = SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS);
        auto from_utf8 = [](const char* t) { const std::string u(t); return std::filesystem::path(std::u8string(u.begin(), u.end())); };
        if (home) h.home = from_utf8(home);
        if (docs) h.documents = from_utf8(docs);
        if (const char* x = std::getenv("XDG_CONFIG_HOME"); x && *x) h.xdg_config = std::filesystem::path(x);
#ifdef _WIN32
        for (const char* v : {"ProgramFiles", "ProgramFiles(x86)"})
            if (const char* p = std::getenv(v); p && *p) h.program_files.push_back(std::filesystem::path(p));
#endif
        std::string start = env.saves_folder;
        if (const auto f = b3native::save::pcsx2_card_folders(h); !f.empty()) {
            const std::u8string u = (f.front().path / "").u8string();
            start.assign(u.begin(), u.end());
        }
        SDL_ShowOpenFileDialog(dialog_cb, new DialogCall{this, kind}, nullptr, kImport, 2, start.c_str(), false);
    }
}

std::string PcPage::save_alert() {
    if (!save_.status) return {};
    char text[512] = {};
    const int serial = save_.status(text, int(sizeof text));
    if (serial == alert_serial_seen_) return {};
    alert_serial_seen_ = serial;
    // (save_store.h ProfileCard kSaveFailed; saveflow: kNotSaved, kSaveWarning, kSaved and fsrobust's "SAVED AGAIN ...")
    for (const char* p : {"SAVE FAILED", "NOT SAVED", "SAVE WARNING", "SAVED", "SAVING"})   // (playerpath: SAVING..., a long write)
        if (std::strncmp(text, p, std::strlen(p)) == 0) return std::string(text);
    return {};
}

void PcPage::dialog_done(int kind, const char* path, const char* error) {
    namespace fs = std::filesystem;
    if (path && *path) {
        save_.request(kind, path);
        set_local_status(kind == 1 ? "EXPORTING..." : "IMPORTING...");
        return;
    }
    if (!error) { set_local_status("NO FILE CHOSEN"); return; }   // cancelled
    // no dialog on this system: the save folder's own export / import folders
    std::error_code ec;
    const fs::path folder(save_folder_);
    if (kind == 1) {
        fs::create_directories(folder / "exports", ec);
        const fs::path out = folder / "exports" / ("profile-" + std::to_string(save_profile_) + "-" + stamp() + ".sav");
        save_.request(kind, out.string().c_str());
        set_local_status("EXPORTING...");
        return;
    }
    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(folder / "import", ec)) files.push_back(e.path());
    std::sort(files.begin(), files.end());
    if (files.empty()) {
        fs::create_directories(folder / "import", ec);
        set_local_status("NO FILE DIALOG (" + std::string(error) + "): PUT THE SAVE IN " + (folder / "import").string() +
                         " AND CHOOSE IMPORT AGAIN");
        return;
    }
    save_.request(kind, files.front().string().c_str());
    set_local_status("IMPORTING " + files.front().filename().string() + "...");
}

void PcPage::portable_scan() {
    if (portable_known_) return;
    portable_known_ = true;
    namespace fs = std::filesystem;
    const b3io::UserDirCase c = b3io::this_user_dir_case();
    const b3io::UserDirChoice in_use = b3io::resolve_user_dir(c);
    // the player's own data folder only (an offscreen run, a test, an explicit folder: no row)
    if (controls_path_.empty() || in_use.kind == b3io::UserDirKind::kOverride || in_use.dir.empty() ||
        !b3io::portable_supported(c.apple, c.appimage, c.flatpak) || c.exe_dir.empty())
        return;
    std::error_code ec;
    if (fs::weakly_canonical(b3io::u8path(controls_path_).parent_path(), ec) != fs::weakly_canonical(in_use.dir, ec)) return;
    portable_.shown = true;
    portable_.on = in_use.kind == b3io::UserDirKind::kPortable;
    portable_dir_ = b3io::u8string(in_use.dir);
    if (const auto r = b3io::read_portable_request(in_use.dir)) portable_.request = *r == portable_.on ? -1 : int(*r);
    if (!b3io::dir_writable(c.exe_dir))
        portable_.disabled = "The install folder cannot be written by you: move the game to a folder of your own to use portable mode.";
}

void PcPage::scan_languages() {
    if (languages_scanned_) return;   // 1.0.1: once (a disc scan per frame would cost the frame)
    languages_scanned_ = true;
    // 1.1: the folder native_play reads the game's text from (B3NATIVE_LANGUAGES_DIR, set by native_play for every
    // run); else <prefs>/languages beside the controls file (a window run without native_play's word)
    std::filesystem::path root;
    if (const auto d = b3io::getenv("B3NATIVE_LANGUAGES_DIR")) root = b3io::u8path(*d);   // fsrobust: the wide value
    else if (!controls_path_.empty()) root = b3asset::language::imported_root(std::filesystem::path(controls_path_).parent_path());
    languages_root_ = root;
    // langask: the one availability call (language.h); eudisc: a European disc's own too
    disc_language_ = b3asset::language::disc_default(b3io::u8path(game_dir_));   // eudisc
    for (const auto& l : b3asset::language::available(root, b3io::u8path(game_dir_)))
        languages_.emplace_back(l.code, l.name);
}

// chooserivals: the game's car names (the showroom's reading of the disc's string table, once) and the unlocked bytes
void PcPage::fill_cars(b3settings::Env& env) {
    std::lock_guard<std::mutex> l(cars_m_);
    if (!car_names_tried_ && !game_dir_.empty()) {
        car_names_tried_ = true;
        std::vector<std::string> strings;
        for (const b3launcher::showroom::CarEntry& c : b3launcher::showroom::list_cars(game_dir_, nullptr, &strings)) car_names_.push_back(c.name);
        if (car_names_.size() > 67) car_names_.resize(67);   // (the race vehicle list's 67)
    }
    env.car_names = car_names_;
    env.car_unlocked = car_unlocked_;
}

std::string PcPage::ui_language() {
    scan_languages();
    b3settings::Env env;
    env.languages = languages_;
    env.disc_language = disc_language_;   // (as the page's own: a Japanese or European disc's player with no LANGUAGE chosen)
    return b3settings::ui_language(settings_, env);
}

// mac5: the HD pack folder: a PCSX2 replacement folder has image files (dds / png) somewhere below it; the renderer's
// index decides at the next start (b3asset::hd_enable)
void PcPage::hd_folder_done(const char* path, const char* error) {
    std::lock_guard<std::mutex> lock(save_m_);
    if (!path || !*path) {
        hd_status_ = error && *error ? std::string("No folder dialog on this system (") + error + "): use the launcher or --hd-pack."
                                     : std::string("No folder chosen.");
        return;
    }
    namespace fs = std::filesystem;
    std::error_code ec;
    bool images = false;
    std::size_t seen = 0;
    for (fs::recursive_directory_iterator it(path, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end && seen < 200000;
         it.increment(ec), ++seen) {
        std::string ext = it->path().extension().string();
        for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (ext == ".dds" || ext == ".png") { images = true; break; }
    }
    hd_pending_ = true;
    hd_pending_dir_ = path;
    hd_status_ = images ? "Folder chosen: in use from the next start." : "Chosen, but no .dds / .png images were found in it.";
    std::printf("[b3settings] HD pack folder %s (%s)\n", path, images ? "images found" : "no images");
    std::fflush(stdout);
}

void PcPage::music_folder_done(const char* path, const char* error) {
    std::lock_guard<std::mutex> lock(save_m_);
    if (!path || !*path) {
        music_status_ = error && *error ? std::string("No folder dialog on this system (") + error + ")." : std::string("No folder chosen.");
        return;
    }
    namespace fs = std::filesystem;
    std::error_code ec;
    std::size_t songs = 0, seen = 0;
    for (fs::recursive_directory_iterator it(fs::path(std::u8string(path, path + std::strlen(path))), fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end && seen < 200000; it.increment(ec), ++seen) {
        std::string ext = it->path().extension().string();
        for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (ext == ".mp3" || ext == ".flac" || ext == ".ogg" || ext == ".oga" || ext == ".wav") ++songs;
    }
    music_pending_ = true;
    music_pending_dir_ = path;
    music_status_ = songs ? std::to_string(songs) + " songs found: in use from the next song (PLAYLIST: Custom only or Mixed)."
                          : "Chosen, but no MP3, FLAC, Ogg Vorbis or WAV files were found in it.";
    std::printf("[b3settings] music folder %s (%zu songs)\n", path, songs);
    std::fflush(stdout);
}

// the custom soundtrack's values for the game's thread (b3r_music): at each frame, and as the settings are loaded
// (extrastart: the game asks from its first VBlank)
void PcPage::publish_music() {
    std::lock_guard<std::mutex> lock(music_m_);
    if (music_folder_pub_ != settings_.music_folder) music_folder_pub_ = settings_.music_folder;
    playlist_mode_pub_ = settings_.playlist_mode;
    music_volume_pub_ = settings_.custom_music_volume;
    music_loudness_pub_ = settings_.custom_music_loudness;   // musicloud
    sound_output_pub_ = settings_.sound_output;   // audioq
}

int PcPage::music_volume() {
    std::lock_guard<std::mutex> lock(music_m_);
    return music_volume_pub_;
}

int PcPage::music_loudness() {   // musicloud
    std::lock_guard<std::mutex> lock(music_m_);
    return music_loudness_pub_;
}

int PcPage::sound_output() {
    std::lock_guard<std::mutex> lock(music_m_);
    return sound_output_pub_;
}

int PcPage::music(char* folder, int n) {
    std::lock_guard<std::mutex> lock(music_m_);
    if (folder && n > 0) {
        const std::size_t k = std::min(music_folder_pub_.size(), std::size_t(n - 1));
        std::memcpy(folder, music_folder_pub_.data(), k);
        folder[k] = 0;
    }
    return playlist_mode_pub_;
}

// ---- drawing the page's items (include/b3settings/page.h: the item vocabulary) with the game's captured fonts

// The face a text item asks for, by its font texture's name; a font whose texture is not captured yet: the first one.
const HostFont* PcPage::font_for(std::uint8_t flags, const HostFonts& fonts,
                                 const std::map<std::uint64_t, std::shared_ptr<const HudTexture>>& textures) const {
    const char* want = (flags & b3settings::kHeadingFont) ? "HeadFont"
                     : (flags & b3settings::kTextSizeMask) == b3settings::kTextSmall ? "SmallFont" : "GlobalFont";
    const HostFont* first = nullptr;
    for (const HostFont& f : fonts.fonts) {
        if (f.glyphs.empty()) continue;
        if (!first) first = &f;
        for (const auto& [key, t] : textures)
            if (t && t->raster == f.raster && t->name == want) return &f;
    }
    return first;
}

namespace {

std::uint32_t with_alpha(std::uint32_t c, float scale) {
    const float a = std::clamp(float(c >> 24) * scale, 0.0f, 255.0f);
    return (c & 0x00FFFFFFu) | (std::uint32_t(std::lround(a)) << 24);
}
std::uint32_t darker(std::uint32_t c, float f) {
    std::uint32_t o = c & 0xFF000000u;
    for (int k = 0; k < 3; ++k) o |= std::uint32_t(std::lround(float((c >> (8 * k)) & 0xFF) * f)) << (8 * k);
    return o;
}

}  // namespace


// ---- settingsui: the prompt bar's glyphs ----

PromptKeys PcPage::page_prompt_keys() const {
    PromptKeys k = prompt_keys_;
    if (prompt_device_ == PromptDevice::kKeyboard) {   // the section keys (the shortcuts SECTION PREV / NEXT: Page Up / Down)
        const auto& prev = controls_.port.keys[std::size_t(b3native::input::PortAction::SectionPrev)];
        const auto& next = controls_.port.keys[std::size_t(b3native::input::PortAction::SectionNext)];
        k.scancode[std::size_t(PadButton::kL2)] = prev.empty() ? 0 : prev.front();
        k.scancode[std::size_t(PadButton::kR2)] = next.empty() ? 0 : next.front();
    }
    return k;
}

void PcPage::build_glyphs(const std::set<int>& heights) {
    namespace g = glyph;
    const PromptKeys keys = page_prompt_keys();
    if (glyph_image_ && glyph_device_ == prompt_device_ && glyph_keys_ == keys && glyph_heights_ == heights) return;
    glyph_device_ = prompt_device_;
    glyph_keys_ = keys;
    glyph_heights_ = heights;
    const PromptDevice d = prompt_device_;
    const bool kb = d == PromptDevice::kKeyboard;
    constexpr float H = 64;   // pixels (drawn 12-16 picture units high: about 30-40 pixels at 1080p)
    struct Want { std::string name; int button; };   // button: a PadButton, or -1..-4 the D-pad / arrows, -5..-7 the mouse
    std::vector<Want> want = {{"cross", int(PadButton::kCross)},   {"circle", int(PadButton::kCircle)},
                              {"square", int(PadButton::kSquare)}, {"triangle", int(PadButton::kTriangle)},
                              {"l1", int(PadButton::kL1)},         {"r1", int(PadButton::kR1)},
                              {"l2", int(PadButton::kL2)},         {"r2", int(PadButton::kR2)},
                              {"l3", int(PadButton::kL3)},         {"r3", int(PadButton::kR3)},
                              {"start", int(PadButton::kStart)},   {"select", int(PadButton::kSelect)},
                              {"dpad-ud", -1}, {"dpad-lr", -2}, {"dpad-l", -3}, {"dpad-r", -4},   // (arrowkeys: the inverted T)
                              {"mouse-l", -5}, {"mouse-r", -6}, {"mouse-wheel", -7}};              // (the mouse's footer)
    // the section keys: the keyboard's (L2 / R2 here: Page Up / Down), a controller's right stick (R3's glyph, once)
    want.push_back({"section-up", kb ? int(PadButton::kL2) : int(PadButton::kR3)});
    if (kb) want.push_back({"section-down", int(PadButton::kR2)});
    // one glyph `h` px high at (x, y) (glyphs, 2026-12-17: the set's icons -- glyphset.h -- through prompts.h's
    // painters, which draw the old glyph for a name the set lacks); returns its width
    const auto paint = [&](g::Canvas& c, float x, float y, float h, int button) -> float {
        if (button >= 0) return paint_prompt_glyph(c, x, y, h, d, PadButton(button), keys);
        if (button <= -5) return paint_mouse(c, x, y, h, -5 - button);   // the mouse: its left button, the right, the wheel
        if (kb) {   // arrowkeys (2026-12-16): the arrow keys as on a keyboard, the keys that act lit; one key for
                    // Left or Right alone
            if (button == -1) return paint_arrow_keys(c, x, y, h, 1u | 2u);
            if (button == -2) return paint_arrow_keys(c, x, y, h, 4u | 8u);
            return paint_arrow_key(c, x, y, h, button == -3 ? 2 : 3);
        }
        // a D-pad: its cross, the arms that act lit
        return paint_dpad(c, x, y, h, button == -1 ? 1u | 2u : button == -2 ? 4u | 8u : button == -3 ? 4u : 8u);
    };
    // whether a glyph is the set's icon (its own colours: drawn untinted, with the words' shadow) or the drawn one
    const auto is_icon = [&](int button) {
        if (button >= 0) {
            const bool bound = !kb || keys.scancode[std::size_t(button)] != 0;
            return bound && glyphset::has(prompt_icon_name(d, PadButton(button), keys));
        }
        return glyphset::has(button <= -5 ? "mouse_left" : kb ? (button >= -2 ? "key_arrows" : "key_left") : "dpad");
    };
    // glyphs (2026-12-18): the icons drawn in today's blue (the PlayStation's rings, the d-pad, the keyboard's
    // keys and arrow keys) take the page's prompt colour there, as the drawn glyphs did (white, tinted with the item's
    // colour): the set's #5796bd is the game's bars' blue, darker than the page's prompt blue
    const auto tintable = [&](int button) {
        if (!is_icon(button) || button <= -5) return false;
        if (button < 0) return true;   // the d-pad, the arrow keys
        const std::string n = prompt_icon_name(d, PadButton(button), keys);
        return n == "ps_cross" || n == "ps_circle" || n == "ps_square" || n == "ps_triangle" || n.rfind("key_", 0) == 0;
    };
    // keyweights: the keyboard's arrow-key cluster drawn kArrowClusterScale times the row's height, centred on it
    // (prompts.h paint_arrow_keys): each row leaves that room above and below, and the cluster's cell covers it (`grow`)
    const auto cluster = [&](int button) { return kb && (button == -1 || button == -2) && is_icon(button); };
    // (the keyboard's only: the other devices' picture stays as it was, row for row)
    const auto row_pad = [&](int rh) { return kb ? int(std::ceil(float(rh) * (kArrowClusterScale - 1.0f) * 0.5f)) : 0; };
    // the rows: 64 px (the widths the layout measures by), then each height drawn on screen
    std::vector<int> rows = {int(H)};
    for (int h : heights) if (h > 0 && h != int(H) && h <= 512) rows.push_back(h);
    std::vector<std::vector<float>> widths(rows.size());
    float total_w = 0, total_h = 0;
    for (std::size_t r = 0; r < rows.size(); ++r) {
        float rw = 0;
        for (const Want& w : want) {
            g::Canvas probe(1, 1);
            const float ww = paint(probe, 0, 0, float(rows[r]), w.button);
            widths[r].push_back(ww);
            rw += std::ceil(ww) + 4;
        }
        total_w = std::max(total_w, rw);
        total_h += float(rows[r] + 2 * row_pad(rows[r])) + (r ? 4.0f : 0.0f);
    }
    // the picture: the rows, then below them (from tint_y) the same rows' today's-blue parts, white, for the item's colour
    const int tint_y = static_cast<int>(total_h) + 4;
    g::Canvas c(static_cast<int>(total_w), 2 * tint_y);
    glyph_cells_.clear();
    glyph_px_.clear();
    // move a painted cell's today's-blue pixels (#5796bd times any brightness: the outline, and the outline over the
    // keys' black shade) to the tint rows as white at that brightness; returns whether there were any
    const auto split = [&](int x0, int y0, int w, int h) {
        constexpr float kB[3] = {87 / 255.0f, 150 / 255.0f, 189 / 255.0f};
        constexpr float kBB = kB[0] * kB[0] + kB[1] * kB[1] + kB[2] * kB[2];
        bool any = false;
        for (int yy = y0; yy < std::min(y0 + h, tint_y); ++yy)
            for (int xx = x0; xx < std::min(x0 + w, c.w); ++xx) {
                auto& p = c.px[std::size_t(yy) * std::size_t(c.w) + std::size_t(xx)];
                const float a = p[3];
                if (a <= 0) continue;
                const float col[3] = {p[0] / a, p[1] / a, p[2] / a};
                const float k = (col[0] * kB[0] + col[1] * kB[1] + col[2] * kB[2]) / kBB;
                if (k > 1.05f) continue;
                bool on = true;
                for (int ch = 0; ch < 3 && on; ++ch) on = std::fabs(col[ch] - k * kB[ch]) <= 6 / 255.0f;
                if (!on) continue;
                auto& t = c.px[std::size_t(yy + tint_y) * std::size_t(c.w) + std::size_t(xx)];
                const float v = std::min(k, 1.0f) * a;
                t = {v, v, v, a};
                p = {0, 0, 0, 0};
                any = true;
            }
        return any;
    };
    float y = 0;
    for (std::size_t r = 0; r < rows.size(); ++r) {
        const float rh = float(rows[r]);
        const int pad = row_pad(rows[r]);
        float x = 0;
        for (std::size_t i = 0; i < want.size(); ++i) {
            const float ww = widths[r][i];
            const int b = want[i].button;
            paint(c, x, y + float(pad), rh, b);
            const bool big = cluster(b);   // (its cell: the row with its room above and below)
            const float cy0 = big ? y : y + float(pad), ch = big ? rh + float(2 * pad) : rh;
            GlyphCell cell{x / float(c.w), cy0 / float(c.h), (x + ww) / float(c.w), (cy0 + ch) / float(c.h), ww / rh, int(std::lround(ww)),
                           int(std::lround(ch)), is_icon(b)};
            cell.grow = ch / rh;
            if (tintable(b) && split(int(x), int(cy0), int(std::ceil(ww)), int(std::lround(ch)))) cell.tint_dv = float(tint_y) / float(c.h);
            if (r == 0) glyph_cells_[want[i].name] = cell;
            else glyph_px_[{want[i].name, rows[r]}] = cell;
            x += std::ceil(ww) + 4;
        }
        y += rh + float(2 * pad) + 4;
    }
    auto im = std::make_shared<HostUi::Image>();
    im->name = "pcglyphs-" + std::to_string(++glyph_serial_);
    im->w = c.w;
    im->h = c.h;
    im->rgba.resize(std::size_t(c.w) * std::size_t(c.h) * 4);
    c.store(im->rgba.data(), c.w, 0, 0);
    glyph_image_ = std::move(im);
}

// textfit (1.4.1): every text of the page in every language against its box. Each tab is laid out with the focus on each of
// its rows in turn (the focused row's description shows), once per value index k with every row showing its k-th value
// (so every choice of every row is drawn), as Menu::items lays them out; a text item whose measured width exceeds its
// box is written as "<language>\t<tab>\t<width>\t<box>\t<text>" (English as "EN"). The paint panel the same way.
void PcPage::text_audit(const char* path, const b3settings::Measure& measure,
                        const std::function<std::u16string(std::string_view, std::uint8_t)>& lacks) {
    using namespace b3settings;
    std::FILE* out = std::fopen(path, "w");
    if (!out) { std::printf("[textfit] cannot write %s\n", path); return; }
    std::vector<std::string> codes = {""};
    for (const auto& l : audit_env_.languages) codes.push_back(l.first);
    std::size_t over = 0, checked = 0, missing = 0;
    std::set<std::string> seen;
    const auto check = [&](const std::string& lang, const std::string& where, const std::vector<Item>& items) {
        for (const Item& it : items) {
            if (it.kind != ItemKind::kText || it.text.empty() || (it.flags & kGlyph) || it.w <= 0) continue;
            ++checked;
            if (const std::u16string no = lacks(it.text, it.flags); !no.empty()) {   // jpdisc: a character the font lacks
                std::string chars;
                for (const char16_t c : no) {
                    char b[8];
                    std::snprintf(b, sizeof b, " U+%04X", unsigned(c));
                    chars += b;
                }
                const std::string rec = (lang.empty() ? std::string("EN") : lang) + "\t" + where + "\tMISSING" + chars + "\t\t" + it.text;
                if (seen.insert(rec).second) { std::fprintf(out, "%s\n", rec.c_str()); ++missing; }
            }
            const float w = measure(it.text, it.h, it.flags);
            if (w <= it.w + 0.5f) continue;
            char line[64];
            std::snprintf(line, sizeof line, "\t%.1f\t%.1f\t", double(w), double(it.w));
            const std::string rec = (lang.empty() ? std::string("EN") : lang) + "\t" + where + line + it.text;
            if (seen.insert(rec).second) { std::fprintf(out, "%s\n", rec.c_str()); ++over; }
        }
    };
    const auto sweep = [&](const std::string& lang, const Content& base, bool panel) {
        std::size_t kmax = 1;
        for (const Tab& t : base.tabs) for (const Row& r : t.rows) kmax = std::max(kmax, r.values.size());
        for (std::size_t k = 0; k < kmax; ++k) {
            Content c = base;
            for (Tab& t : c.tabs) for (Row& r : t.rows) if (!r.values.empty()) r.value = std::min(k, r.values.size() - 1);
            for (std::size_t tab = 0; tab < (panel ? std::size_t(1) : c.tabs.size()); ++tab) {
                Menu m;
                m.open(tab);
                Input none;
                m.update(c, none);
                const std::string where = panel ? std::string("(paint panel)") : c.tabs[tab].label;
                const std::size_t rows = c.tabs[tab].rows.size();
                for (std::size_t step = 0; step <= rows; ++step) {
                    check(lang, where, panel ? m.panel_items("", "", measure) : m.items("", "", measure));
                    Input down;
                    down.down = true;
                    m.update(c, down);
                    m.update(c, none);
                }
            }
        }
    };
    for (const std::string& code : codes) {
        Settings s = settings_;
        s.language = code;
        Content page = build_content(s, audit_env_), paint = paint_panel_content(s, 0);
        translate(page, code);   // (as the page does: build_content is English, then translated)
        translate(paint, code);
        sweep(code, page, false);
        sweep(code, paint, true);
        // nextstart: the question box, with the longest next-start rows' labels as the changes it names
        std::vector<PendingChange> changes;
        for (const char* l : {"GRAPHICS API", "HD TEXTURE MEMORY", "FRAMES IN FLIGHT", "ANTI-ALIASING"})
            changes.push_back(PendingChange{0, translate_text(l, code), translate_text("Auto", code), translate_text("Compressed", code)});
        Content ask = restart_ask_content(changes, true, true);
        translate(ask, code);
        sweep(code, ask, true);
    }
    std::fclose(out);
    std::printf("[textfit] %zu texts checked in %zu languages: %zu wider than their box, %zu with characters the font lacks (written to %s)\n",
                checked, codes.size(), over, missing, path);
    std::fflush(stdout);
}

std::shared_ptr<const HostUi> PcPage::ui(const std::shared_ptr<const HostFonts>& fonts,
                                         const std::map<std::uint64_t, std::shared_ptr<const HudTexture>>& textures) {
    using namespace b3settings;
    std::string overlay;   // online redesign (the ROOM): a screen drawn over the game's page with no panel open, the game
                           // keeping the input; dimmed under a popup when one opens (as the base layer)
    {
        std::lock_guard<std::mutex> l(host_mu_);
        overlay = host_overlay_spec_;
    }
    const bool overlay_only = !active_.load() && !overlay.empty();
    if (!overlay_only) {   // (no ROOM overlay this frame: the game's own page takes the mouse)
        std::lock_guard<std::mutex> l(host_mu_);
        overlay_drawn_ = false;
        overlay_keys_.clear();
    }
    if (!active_.load() && !overlay_only) return nullptr;
    if (!fonts || fonts->fonts.empty()) {
        if (!warned_) {
            warned_ = true;
            std::printf("[b3settings] PC SETTINGS: the game's fonts are not captured yet: the page is not drawn\n");
        }
        return nullptr;
    }
    if (built_fonts_ != fonts->serial) {   // the fonts the page uses, once per capture
        built_fonts_ = fonts->serial;
        for (const HostFont& f : fonts->fonts) {
            std::string name = "(texture not captured yet)";
            for (const auto& [key, t] : textures)
                if (t && t->raster == f.raster) { name = t->name; break; }
            std::printf("[b3settings] PC SETTINGS font %08x %s: %zu glyphs, cell %.4f x %.4f\n", f.raster, name.c_str(), f.glyphs.size(),
                        double(f.scale_x), double(f.scale_y));
        }
    }
    const std::uint64_t t_ui = ui_timing().on ? SDL_GetTicksNS() : 0;
    auto ui = std::make_shared<HostUi>();
    ui->serial = std::uint32_t(++built_serial_);
    ui->paths.push_back(std::string());   // path 0: plain colour
    build_glyphs(glyph_heights_);   // settingsui: the prompt bar's glyphs, for the device in use (glyphs: at last build's heights)
    std::uint32_t glyph_path = 0;
    if (glyph_image_) {
        ui->images.push_back(glyph_image_);
        glyph_path = std::uint32_t(ui->paths.size());
        ui->paths.push_back("img:" + glyph_image_->name);
    }
    std::map<std::uint32_t, std::uint32_t> path_index;   // font raster -> path
    const auto path_of = [&](std::uint32_t raster) {
        auto it = path_index.find(raster);
        if (it == path_index.end()) {
            char name[32];
            std::snprintf(name, sizeof name, "hudtex:%08x", raster);
            it = path_index.emplace(raster, std::uint32_t(ui->paths.size())).first;
            ui->paths.push_back(name);
        }
        return it->second;
    };
    const auto texture_of = [&](std::uint32_t raster) -> const HudTexture* {
        for (const auto& [key, t] : textures)
            if (t && t->raster == raster && t->ok) return t.get();
        return nullptr;
    };
    const auto add = [&](const float (&x)[4], const float (&y)[4], const float (&u)[4], const float (&v)[4], std::uint32_t c,
                         std::uint32_t path, std::uint8_t cover = 0) {
        HostUiQuad q;
        q.cover = cover;
        for (int k = 0; k < 4; ++k) { q.x[k] = x[k]; q.y[k] = y[k]; q.u[k] = u[k]; q.v[k] = v[k]; }
        q.rgba = c;
        q.path = path;
        ui->quads.push_back(q);
    };
    const auto flat = [&](const float (&x)[4], const float (&y)[4], std::uint32_t c, std::uint8_t cover = 0) {
        const float z[4] = {0, 0, 0, 0};
        add(x, y, z, z, c, 0, cover);
    };
    // the size argument that makes a font's line (its tallest glyph cell) `h` picture units tall
    const auto size_for = [](const HostFont& f, float h) {
        float line = 0;
        for (const HostFontGlyph& g : f.glyphs) line = std::max(line, g.oy + g.h);
        return line > 0 && f.scale_y > 0 ? h / (line * f.scale_y) : 0.0f;
    };
    const auto widen = [](std::uint8_t flags) { return (flags & kTextSizeMask) == kItalic ? kItalicWidth : 1.0f; };
    const auto measure = [&](std::string_view text, float h, std::uint8_t flags) {
        if (flags & kGlyph) {   // settingsui: a button glyph's width at that height (none: no room)
            const auto it = glyph_cells_.find(std::string(text));
            return it == glyph_cells_.end() || !glyph_path ? 0.0f : it->second.aspect * h;
        }
        const HostFont* f = font_for(flags, *fonts, textures);
        if (!f) return fallback_measure(text, h, flags);
        return f->width(fit_to_font(*f, to_u16(text)), size_for(*f, h)) * widen(flags);
    };
    if (!audit_done_ && audit_env_ready_)   // textfit: once, with the fonts the page draws with
        if (const auto p = b3io::getenv("B3_TEXT_AUDIT")) {
            audit_done_ = true;
            const auto lacks = [&](std::string_view text, std::uint8_t flags) {   // jpdisc: what the text's font has no glyph for
                std::u16string no;
                if (flags & kGlyph) return no;
                const HostFont* f = font_for(flags, *fonts, textures);
                if (!f) return no;
                for (const char16_t c : fit_to_font(*f, to_u16(text))) {
                    if (c < 0x20 || no.find(c) != std::u16string::npos) continue;
                    bool has = false;
                    for (const HostFontGlyph& g : f->glyphs) has = has || g.code == c;
                    if (!has) no += c;
                }
                return no;
            };
            text_audit(p->c_str(), measure, lacks);
        }
    // One line of glyphs from `x` (the first glyph's left edge), clipped to [clip0, clip1) in x; with `slant`, every
    // point moves right by slant x its height above `bottom`.
    std::uint8_t text_cover = 0;   // [menus hook] (a wide text's glyphs: drawn as laid, past the 4:3 box -- Item::wide)
    float text_xscale = 1.0f;     // [menus hook] (Item::stretch)
    const auto glyph_run = [&](const HostFont& f, const HudTexture& t, std::u16string_view s, float x, float y, float size,
                               float stretch, float clip0, float clip1, float slant, float bottom, std::uint32_t c, bool sharp = false) {
        if (s.empty() || t.w <= 0 || t.h <= 0) return;
        const float sx = f.scale_x * size * stretch, sy = f.scale_y * size;
        const float nu = float(t.tw) / float(t.w), nv = float(t.th) / float(t.h);   // texel coordinates -> the decoded image
        const std::uint32_t path = path_of(f.raster);
        const HostFontGlyph* g = f.find(s[0]);
        float pen = x - g->ox * sx;
        for (std::size_t k = 0; k < s.size(); ++k) {
            if (k > 0) {
                pen += g->advance * sx;
                g = f.find(s[k]);
            }
            if (g->u < 0.0f || g->w <= 0.0f) continue;   // a space
            float x0 = pen + g->ox * sx, x1 = x0 + g->w * sx;
            float u0 = g->u, u1 = g->u + g->w;
            if (x1 <= clip0 || x0 >= clip1) continue;
            if (x0 < clip0) { u0 += (clip0 - x0) / sx; x0 = clip0; }
            if (x1 > clip1) { u1 -= (x1 - clip1) / sx; x1 = clip1; }
            const float y0 = y + g->oy * sy, y1 = y0 + g->h * sy;
            const float lean0 = slant * (bottom - y0), lean1 = slant * (bottom - y1);
            const float qx[4] = {x0 + lean0, x1 + lean0, x1 + lean1, x0 + lean1}, qy[4] = {y0, y0, y1, y1};
            const float qu[4] = {u0 * nu, u1 * nu, u1 * nu, u0 * nu}, qv[4] = {g->v * nv, g->v * nv, (g->v + g->h) * nv, (g->v + g->h) * nv};
            add(qx, qy, qu, qv, c, path, text_cover);
            ui->quads.back().font = sharp;   // sharptext: its edges sharpened as the HUD's fonts are
        }
    };
    // A text in its box: aligned, clipped to the box, the menu face slanted and widened, a soft drop shadow unless
    // kNoOutline.
    // semodern (kGameHeading): a heading text drawn as the game's heading draws it, from the same font data, rules and
    // constants -- the red section word as CB3HeadingComponent::Prepare(type 14) sets it up (func_00447E50: at 30, 18,
    // 60 high, at most 384 wide) and func_00447AB0 / func_00447640 lay it out and draw it (four black outline passes,
    // then three gradient passes, the last subtracting: the chrome); the title as Prepare(text, type) sets it up (right
    // edge 597.4, centred on y 48, 42 high or less to fit beside the word) and func_003816E0 / func_00381030 draw it
    // (flags 0x12: a 75 % black pass 2.5 below-right, then the page manager's colours 4 to 5 down the text). The game
    // works in 640 x 480; these items' units are 640 x 448 (y x 448 / 480). The colours as the game's are 1.0 = GS
    // 0x40 = 255 here. `bx`, `by`, `bw`, `bh` are not used: the game's own places
    float heading_word_right = -1.0f;   // (the word's object's right edge, x + its width: the title fits beside it)
    const auto game_heading = [&](std::string_view str, std::uint8_t flags) {
        const bool word = (flags & kHeadingFont) != 0;
        const HostFont* global = font_for(kTextRegular, *fonts, textures);
        const HostFont* f = word ? font_for(kHeadingFont, *fonts, textures) : global;
        const HudTexture* t = f ? texture_of(f->raster) : nullptr;
        if (!f || !global || !t || str.empty() || t->w <= 0 || t->h <= 0) return;
        const std::u16string s = fit_to_font(*f, to_u16(str));
        const std::u16string sg = fit_to_font(*global, to_u16(str));
        if (s.empty()) return;
        const float ky = 448.0f / 480.0f, nu = float(t->tw) / float(t->w), nv = float(t->th) / float(t->h);
        const std::uint32_t path = path_of(f->raster);
        const auto col = [](float r, float g, float b, float a) {
            const auto u8 = [](float v) { return std::uint32_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
            return u8(r) | u8(g) << 8 | u8(b) << 16 | u8(a) << 24;
        };
        struct V4 { float r, g, b, a; };
        const auto lerp = [](const V4& a, const V4& b, float k) { return V4{a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k, a.a + (b.a - a.a) * k}; };
        struct GQ { float x[4], y[4], u[4], v[4]; };   // a glyph: TL, TR, BL, BR in the game's 640 x 480
        std::vector<GQ> glyphs;
        const auto put = [&](const GQ& g, float dx, float dy, std::uint32_t c_top, std::uint32_t c_bottom, std::uint8_t blend) {
            const int order[4] = {0, 1, 3, 2};   // (TL, TR, BR, BL)
            float qx[4], qy[4], qu[4], qv[4];
            for (int k = 0; k < 4; ++k) {
                qx[k] = g.x[order[k]] + dx;
                qy[k] = (g.y[order[k]] + dy) * ky;
                qu[k] = g.u[order[k]] * nu;
                qv[k] = g.v[order[k]] * nv;
            }
            add(qx, qy, qu, qv, c_top, path);
            ui->quads.back().rgba_bottom = c_bottom;
            ui->quads.back().blend = blend;
            ui->quads.back().font = true;
        };
        const auto glyph_at = [&](const HostFontGlyph& g, float px, float top, float scx, float scy, float shear, float base) {
            GQ q;
            const float x0 = px + g.ox * scx, y0 = top + g.oy * scy, x1 = x0 + g.w * scx, y1 = y0 + g.h * scy;
            const float st = shear * (base - y0), sb = shear * (base - y1);
            const float xs[4] = {x0 + st, x1 + st, x0 + sb, x1 + sb}, ys[4] = {y0, y0, y1, y1};
            const float us[4] = {g.u, g.u + g.w, g.u, g.u + g.w}, vs[4] = {g.v, g.v, g.v + g.h, g.v + g.h};
            for (int k = 0; k < 4; ++k) { q.x[k] = xs[k]; q.y[k] = ys[k]; q.u[k] = us[k]; q.v[k] = vs[k]; }
            return q;
        };
        if (word) {
            // func_00447E50: the width as measured (the game measures with the menu font, with the -0.2 space step)
            const HostFontGlyph* sp = global->find(u' ');
            const float spacing_g = -0.2f * sp->advance;
            const HostFontGlyph* g = global->find(sg[0]);
            bool any = g->u >= 0.0f;
            float wd = -g->ox;
            for (std::size_t k = 1; k < sg.size(); ++k) {
                wd += g->advance + spacing_g;
                g = global->find(sg[k]);
                any = any || g->u >= 0.0f;
            }
            const float w = any ? (wd + g->ox + g->w) * global->scale_x : 0.0f;
            if (w <= 0.0f) return;
            const float size = 60.0f, inv = 1.0f / w;
            float sx = w * size, ratio = 1.0f;
            if (!(sx <= 384.0f)) { ratio = 384.0f / sx; sx = 384.0f; }
            const float left = 30.0f, top = -158.0f + 176.0f;
            heading_word_right = left + sx;
            // func_00447AB0: the glyphs (HeadFont)
            const float shear = 0.2f * inv * sx / size, base = top + size * f->baseline;
            const float scx = ratio * (inv * f->scale_x * sx), scy = f->scale_y * size;
            const HostFontGlyph* h = f->find(s[0]);
            float px = left - h->ox * scx;
            const float spacing = -0.2f * (f->find(u' ')->advance * scx);
            for (std::size_t k = 0;;) {
                if (h->u >= 0.0f) glyphs.push_back(glyph_at(*h, px, top, scx, scy, shear, base));
                if (++k >= s.size()) break;
                px = spacing + (px + h->advance * scx);
                h = f->find(s[k]);
            }
            if (glyphs.empty()) return;
            // func_00447640: the outline, then the three gradient passes
            const float ox = 0.0315f * inv * sx, oy = 0.0315f * size, sh = -0.0063f * inv * sx, st = -0.005f * inv * sx;
            const float offs[4][2] = {{sh + ox, oy}, {(sh - ox) + st, oy}, {(sh - ox) + st + st, -oy}, {-(sh - ox), -oy}};
            const std::uint32_t black = col(0, 0, 0, 1);
            for (const auto& o : offs)
                for (const GQ& q : glyphs) put(q, o[0], o[1], black, black, 0x44);
            const float wbox = glyphs.back().x[0] - glyphs.front().x[0], ih = 0.990099f / size, y0 = top - 0.005f * size;
            const float iw = wbox > 0 ? 0.990099f / wbox : 0.0f, x0 = glyphs.front().x[0] - 0.005f * wbox;
            const struct { V4 top, bottom; float p0[2], p1[2]; std::uint8_t blend; } passes[3] = {
                {{0.85f, 0.14f, 0.12f, 1}, {0.5f, 0.02f, 0.06f, 1}, {-0.005f, 0}, {-0.05f, 0}, 0x44},
                {{1, 1, 1, 1}, {0.8f, 0.21f, 0.25f, 1}, {0, 0}, {0, 0}, 0x44},
                {{0.15f, 0.86f, 0.88f, 1}, {0.3f, 0.19f, 0.19f, 1}, {0.0224f, 0.0112f}, {0.0224f, 0.0112f}, 0x42},
            };
            for (const auto& pass : passes) {
                const float p0x = pass.p0[0] * inv * sx, p0y = pass.p0[1] * size, p1x = pass.p1[0] * inv * sx, p1y = pass.p1[1] * size;
                for (auto it = glyphs.rbegin(); it != glyphs.rend(); ++it) {
                    const float kx = iw * (it->x[0] - x0);
                    const V4 ct = lerp(pass.top, pass.bottom, ih * (it->y[0] - y0)), cb = lerp(pass.top, pass.bottom, ih * (it->y[2] - y0));
                    put(*it, p0x + (p1x - p0x) * kx, p0y + (p1y - p0y) * kx, col(ct.r, ct.g, ct.b, ct.a), col(cb.r, cb.g, cb.b, cb.a), pass.blend);
                }
            }
            return;
        }
        // the title: Prepare(text, type)'s fit, then func_003824D0 (right-aligned at 597.4, centred on 48)
        const float gw = f->width(s, 1.0f);
        float h = 42.0f;
        const float avail = heading_word_right >= 0 ? 597.4f - heading_word_right - 12.0f : 597.4f - 160.0f;
        if (gw * h > avail) h = avail / gw;
        const float w = gw;   // (func_003827B0 with flags 0x12: the same sum as GetStringWidth)
        if (w <= 0.0f) return;
        const float sxz = w * h, left = 597.4f - sxz, top = 48.0f - 0.5f * h;
        // func_003816E0
        const float ratio = 0.3f, base = top + f->baseline * h, scx = (1.0f / w) * f->scale_x * sxz, scy = f->scale_y * h;
        const HostFontGlyph* g = f->find(s[0]);
        float px = left - g->ox * scx;
        for (std::size_t k = 0;;) {
            if (!(g->u < 0.0f)) glyphs.push_back(glyph_at(*g, px, top, scx, scy, ratio, base));
            if (++k >= s.size()) break;
            px = px + g->advance * scx;
            g = f->find(s[k]);
        }
        // func_00381030: the 75 % black pass 2.5 below-right, then the page manager's colours 4 (193, 239, 255) to
        // 5 (36, 62, 78) down the text's box
        const std::uint32_t shadow = col(0, 0, 0, 0.75f);
        for (const GQ& q : glyphs) put(q, 2.5f, 2.5f, shadow, shadow, 0x44);
        const V4 a{193.0f / 255, 239.0f / 255, 255.0f / 255, 1}, b{36.0f / 255, 62.0f / 255, 78.0f / 255, 1};
        const float kk = 0.990099f / h, o = top - 0.005f * h;
        for (auto it = glyphs.rbegin(); it != glyphs.rend(); ++it) {
            const V4 ct = lerp(a, b, kk * (it->y[0] - o)), cb = lerp(a, b, kk * (it->y[2] - o));
            put(*it, 0, 0, col(ct.r, ct.g, ct.b, 1), col(cb.r, cb.g, cb.b, 1), 0x44);
        }
    };
    const auto text = [&](std::string_view str, float bx, float by, float bw, float bh, std::uint8_t flags, std::uint32_t c, bool sharp = false) {
        if (flags & kGameHeading) { game_heading(str, flags); return; }   // (its own path: the game's passes, never the sharp text's)
        const HostFont* f = font_for(flags, *fonts, textures);
        const HudTexture* t = f ? texture_of(f->raster) : nullptr;
        if (!f || !t || str.empty() || bh <= 0) return;
        const std::u16string s = fit_to_font(*f, to_u16(str));
        const float size = size_for(*f, bh), stretch = widen(flags) * text_xscale;
        const float w = f->width(s, size) * stretch;
        float x = bx;
        if (w < bw && (flags & kAlignRight)) x = bx + bw - w;
        else if (w < bw && (flags & kAlignCentre)) x = bx + 0.5f * (bw - w);
        const float slant = (flags & kTextSizeMask) == kItalic ? kItalicSlant : 0.0f, bottom = by + bh;
        if (!(flags & kNoOutline)) {
            const float d = std::max(0.75f, bh * 0.07f);
            glyph_run(*f, *t, s, x + d, by + d, size, stretch, bx + d, bx + bw + d, slant, bottom + d, with_alpha(0xB4000000u, float(c >> 24) / 255.0f), sharp);
        }
        glyph_run(*f, *t, s, x, by, size, stretch, bx, bx + bw, slant, bottom, c, sharp);
    };
    std::vector<Item> host_items;
    if (overlay_only) {   // (the overlay alone, undimmed: laid out as the base layer, still)
        if (overlay != host_base_laid_) {
            host_base_laid_ = overlay;
            host_base_menu_.open(0);
        }
        b3settings::Input none;
        none.seconds = 1.0f;
        host_base_menu_.update(host_content_of(overlay), none);
        host_items = host_base_menu_.panel_items("", "", measure);
        std::vector<OverlayKey> keys;   // (its key strip: the mouse's targets while the game keeps the input)
        for (const b3settings::Menu::KeySpan& k : host_base_menu_.key_spans())
            keys.push_back({k.x0, k.x1, b3settings::Menu::kKeyStripY0, b3settings::Menu::kKeyStripY1, k.glyph});
        std::lock_guard<std::mutex> l(host_mu_);
        overlay_drawn_ = true;
        overlay_keys_ = std::move(keys);
    } else if (!ask_open_ && !paint_open_.load() && host_open_.load()) {   // online3; the redesign: a screen dimmed under a popup
        std::string base;
        bool own_frame = false;   // (§8 stage 2: a screen of ours over the game's framing -- the keypad in C: nothing under it)
        {
            std::lock_guard<std::mutex> l(host_mu_);
            base = host_base_spec_.empty() ? host_overlay_spec_ : host_base_spec_;
            own_frame = host_spec_.find("\nfullframe") != std::string::npos;
        }
        if (!base.empty() && !own_frame) {
            if (base != host_base_laid_) {   // (its menu laid out again, its focus as the screen left it: the first row)
                host_base_laid_ = base;
                host_base_menu_.open(0);
            }
            b3settings::Input none;
            none.seconds = 1.0f;   // (a still screen under the popup: fully open at once, no opening animation)
            host_base_menu_.update(host_content_of(base), none);
            host_items = host_base_menu_.panel_items("", "", measure);
            Item dim;
            dim.kind = ItemKind::kRect;
            dim.x = 0; dim.y = 0; dim.w = 640; dim.h = 448;
            dim.colour = 0x8C000000u;   // (black, 55 %)
            host_items.push_back(dim);
        }
        for (const Item& it : host_menu_.panel_items("", "", measure)) host_items.push_back(it);
    }
    // [menus hook] checks only (B3NATIVE_HOST_TEXT_AUDIT=1): every text the online screens draw -- a host panel, its base,
    // the ROOM / band / RESULTS overlay -- measured against its box, an overflow logged once ("[hostfit]"), in whatever
    // language runs; the text-fit pass of every online screen in every language
    if (host_open_.load() || overlay_only) {
        static const bool audit = [] { const char* e = std::getenv("B3NATIVE_HOST_TEXT_AUDIT"); return e && *e == '1'; }();
        static std::set<std::string> said;
        static std::size_t audited = 0;   // (the texts measured so far: logged at the first and every million more -- the audit is live)
        if (audit)
            for (const Item& it : host_items) {
                if (it.kind == ItemKind::kText && !it.text.empty() && ++audited % 1000000 == 1)
                    std::printf("[hostfit-audit] %zu texts measured\n", audited);
                if (it.kind != ItemKind::kText || it.text.empty() || (it.flags & kGlyph) || it.w <= 0) continue;
                if (const HostFont* f = font_for(it.flags, *fonts, textures)) {   // (onlscreens W3: a character the font that
                    std::string no;                                               //  draws it has no glyph for -- the Japanese disc)
                    for (const char16_t c : fit_to_font(*f, to_u16(it.text))) {
                        if (c < 0x20) continue;
                        bool has = false;
                        for (const HostFontGlyph& g : f->glyphs) has = has || g.code == c;
                        if (!has) no += "U+" + [&] { char h[8]; std::snprintf(h, sizeof h, "%04X", unsigned(c)); return std::string(h); }() + " ";
                    }
                    if (!no.empty() && said.insert("lacks:" + it.text).second) std::printf("[hostfit-lacks] %s: %s\n", no.c_str(), it.text.c_str());
                }
                const float w = measure(it.text, it.h, it.flags);
                if (w <= it.w + 0.5f) continue;
                char b[96];
                std::snprintf(b, sizeof b, "%.1f > %.1f at x %.0f y %.0f h %.0f: ", double(w), double(it.w), double(it.x), double(it.y), double(it.h));
                if (said.insert(std::string(b) + it.text).second) std::printf("[hostfit] %s%s\n", b, it.text.c_str());
            }
    }
    const std::vector<Item> page_items = ask_open_           ? ask_menu_.panel_items("", "", measure)     // nextstart: the question box
                                         : paint_open_.load() ? paint_menu_.panel_items("", "", measure)   // paintsel
                                         : host_open_.load() || overlay_only ? host_items                  // online3; the ROOM's overlay
                                                              : menu_.items("", "", measure);
    // glyphs (2026-12-17): a button glyph's key in glyph_cells_ ("" none) and its height in the window's pixels
    const auto glyph_key = [&](const Item& it) -> std::string {
        if (it.kind != ItemKind::kImage) return "";
        const std::string_view n = it.text;
        const auto ends = [&](const char* name) { const std::string_view e(name); return n.size() >= e.size() && n.substr(n.size() - e.size()) == e; };
        if (n.rfind(kGlyphPrefix, 0) == 0) return std::string(n.substr(std::strlen(kGlyphPrefix)));
        if ((ends(kImagePromptL1) || ends(kImagePromptR1)) && glyph_path && glyph_cells_.count(ends(kImagePromptL1) ? "l1" : "r1"))
            return ends(kImagePromptL1) ? "l1" : "r1";
        return "";
    };
    const auto glyph_px = [&](const Item& it, const GlyphCell& gc) {
        float gh = it.h;
        const float gw = gc.aspect * gh;
        if (gw > it.w && gw > 0) gh *= it.w / gw;
        return glyphset::snap_height(int(std::lround(gh * out_ppy_)));   // (a design height up to 8 % taller, as drawn)
    };
    if (out_ppy_ > 0 && glyph_image_) {   // the icons at the heights they are drawn at: a row each in the picture
        std::set<int> heights;
        for (const Item& it : page_items)
            if (const std::string key = glyph_key(it); !key.empty())
                if (const auto c = glyph_cells_.find(key); c != glyph_cells_.end()) heights.insert(glyph_px(it, c->second));
        if (heights != glyph_heights_) {
            const std::shared_ptr<const HostUi::Image> old = glyph_image_;
            build_glyphs(heights);
            for (auto& im : ui->images) if (im == old) im = glyph_image_;
            if (glyph_path) ui->paths[glyph_path] = "img:" + glyph_image_->name;
        }
    }
    for (const Item& it : page_items) {
        switch (it.kind) {
        case ItemKind::kRect: {
            if (it.w <= 0 || it.h <= 0) break;
            // a parallelogram inside its box (the bottom edge from x, the top edge to x + w), in bands when shaded
            const float lean = (it.flags & kRectSlant) ? kItalicSlant * it.h : 0.0f;
            const int bands = (it.flags & kRectShade) ? std::clamp(int(it.h / 3.0f), 2, 8) : 1;
            const float bottom = it.y + it.h;
            // widescreen: a rect that spans the picture (the backdrop, its wash, a dialog's shade, the grid's lines) is drawn out to
            // the window's edges; the grid's lines repeat sideways (the picture's 640-unit period) so the sides carry the grid too
            constexpr float kPicW = 640.0f, kPicH = 448.0f;
            const std::uint8_t cover = (it.flags & kRectWide) ? std::uint8_t(4)   // [menus hook] (unclipped, as laid)
                                                              : std::uint8_t((it.x <= 0 && it.w >= kPicW ? 1 : 0) | (it.y <= 0 && it.h >= kPicH ? 2 : 0));
            if (cover == 2 && it.w <= 1.5f && lean == 0) {
                for (int j : {-2, -1, 1, 2}) {
                    const float x = it.x + kPicW * float(j);
                    const float qx[4] = {x, x + it.w, x + it.w, x}, qy[4] = {it.y, it.y, it.y + it.h, it.y + it.h};
                    flat(qx, qy, it.colour, cover);
                }
            }
            for (int k = 0; k < bands; ++k) {
                const float y0 = it.y + it.h * float(k) / float(bands), y1 = it.y + it.h * float(k + 1) / float(bands);
                const float l0 = lean > 0 ? kItalicSlant * (bottom - y0) : 0.0f, l1 = lean > 0 ? kItalicSlant * (bottom - y1) : 0.0f;
                const float qx[4] = {it.x + l0, it.x + it.w - lean + l0, it.x + it.w - lean + l1, it.x + l1}, qy[4] = {y0, y0, y1, y1};
                const float f = bands > 1 ? 1.0f - 0.38f * (float(k) + 0.5f) / float(bands) : 1.0f;
                flat(qx, qy, bands > 1 ? darker(it.colour, f) : it.colour, cover);
            }
            break;
        }
        case ItemKind::kImage: {
            const std::string_view n = it.text;
            const auto named = [&](const char* name) {
                const std::string_view s(name);
                return n.size() >= s.size() && n.substr(n.size() - s.size()) == s;
            };
            const float x0 = it.x, x1 = it.x + it.w, y0 = it.y, y1 = it.y + it.h, mx = 0.5f * (x0 + x1), my = 0.5f * (y0 + y1);
            if (named(kImageArrowLeft)) {
                const float qx[4] = {x1, x1, x0, x0}, qy[4] = {y0, y1, my, my};
                flat(qx, qy, it.colour);
            } else if (named(kImageArrowRight)) {
                const float qx[4] = {x0, x1, x1, x0}, qy[4] = {y0, my, my, y1};
                flat(qx, qy, it.colour);
            } else if (named(kImageArrowUp)) {
                const float qx[4] = {mx, mx, x1, x0}, qy[4] = {y0, y0, y1, y1};
                flat(qx, qy, it.colour);
            } else if (named(kImageArrowDown)) {
                const float qx[4] = {x0, x1, mx, mx}, qy[4] = {y0, y0, y1, y1};
                flat(qx, qy, it.colour);
            } else if (named(kImageTick)) {   // [menus hook] the online screens' tick (online_screens.h): a disc in the colour, a white tick on it
                const float rx = 0.5f * it.w, ry = 0.5f * it.h;
                for (int k = 0; k < 16; ++k) {
                    const float a0 = 6.2831853f * float(k) / 16.0f, a1 = 6.2831853f * float(k + 1) / 16.0f;
                    const float qx[4] = {mx, mx + rx * std::cos(a0), mx + rx * std::cos(a1), mx}, qy[4] = {my, my + ry * std::sin(a0), my + ry * std::sin(a1), my};
                    flat(qx, qy, it.colour);
                }
                const std::uint32_t white = 0x00FFFFFFu | (it.colour & 0xFF000000u);
                const auto stroke = [&](float ax, float ay, float bx, float by, float th) {   // (a thick line a -> b, the item's units)
                    const float dx = bx - ax, dy = by - ay, l = std::sqrt(dx * dx + dy * dy);
                    if (l <= 0) return;
                    const float nx = -dy / l * th * 0.5f, ny = dx / l * th * 0.5f;
                    const float qx[4] = {ax + nx, bx + nx, bx - nx, ax - nx}, qy[4] = {ay + ny, by + ny, by - ny, ay - ny};
                    flat(qx, qy, white);
                };
                const float th = 0.15f * it.w;
                stroke(x0 + 0.24f * it.w, y0 + 0.52f * it.h, x0 + 0.44f * it.w, y0 + 0.72f * it.h, th);
                stroke(x0 + 0.40f * it.w, y0 + 0.74f * it.h, x0 + 0.78f * it.w, y0 + 0.30f * it.h, th);
            } else if (named(kImageCheck)) {   // [menus hook] the READY / loaded check: two strokes, a soft edge
                // (its box: the check's height h; the strokes 0.17 h thick)
                const auto px = [&](float u, float /*v*/) { return x0 + u * it.w; };
                const auto py = [&](float v) { return y0 + v * it.h; };
                const auto stroke = [&](float ax, float ay, float bx, float by, float th, std::uint32_t c) {
                    const float dx = bx - ax, dy = by - ay, l = std::sqrt(dx * dx + dy * dy);
                    if (l <= 0) return;
                    const float ux = dx / l * th * 0.5f, uy = dy / l * th * 0.5f, nx = -uy, ny = ux;   // (each end out by half the width: a closed joint)
                    const float qx[4] = {ax - ux + nx, bx + ux + nx, bx + ux - nx, ax - ux - nx}, qy[4] = {ay - uy + ny, by + uy + ny, by + uy - ny, ay - uy - ny};
                    flat(qx, qy, c);
                };
                const float ax = px(0.06f, 0.56f), ay = py(0.56f), bx = px(0.36f, 0.90f), by = py(0.90f), cx = px(0.96f, 0.10f), cy = py(0.10f);
                const float th = 0.17f * it.h, soft = 0.45f;   // (the soft edge: half a unit wider at 45 % of the colour's alpha)
                stroke(ax, ay, bx, by, th + soft, with_alpha(it.colour, 0.45f));
                stroke(bx, by, cx, cy, th + soft, with_alpha(it.colour, 0.45f));
                stroke(ax, ay, bx, by, th, it.colour);
                stroke(bx, by, cx, cy, th, it.colour);
            } else if (named(kImageRing)) {   // [menus hook] the not-ready mark: a small ring, a soft edge
                const float r = 0.5f * std::min(it.w, it.h), in = std::max(0.0f, r - std::max(1.0f, 0.24f * it.h));
                const auto band = [&](float r0, float r1, std::uint32_t c) {
                    for (int k = 0; k < 24; ++k) {
                        const float a0 = 6.2831853f * float(k) / 24.0f, a1 = 6.2831853f * float(k + 1) / 24.0f;
                        const float qx[4] = {mx + r0 * std::cos(a0), mx + r1 * std::cos(a0), mx + r1 * std::cos(a1), mx + r0 * std::cos(a1)};
                        const float qy[4] = {my + r0 * std::sin(a0), my + r1 * std::sin(a0), my + r1 * std::sin(a1), my + r0 * std::sin(a1)};
                        flat(qx, qy, c);
                    }
                };
                band(r, r + 0.25f, with_alpha(it.colour, 0.45f));
                if (in > 0) band(std::max(0.0f, in - 0.25f), in, with_alpha(it.colour, 0.45f));
                band(in, r, it.colour);
            } else if (n.rfind(kGlyphPrefix, 0) == 0 || ((named(kImagePromptL1) || named(kImagePromptR1)) && glyph_path &&
                                                           glyph_cells_.count(named(kImagePromptL1) ? "l1" : "r1"))) {
                // settingsui: a button glyph (the prompt bar; the tab bar's L1 / R1 too), fitted in its box
                const std::string key = n.rfind(kGlyphPrefix, 0) == 0 ? std::string(n.substr(std::strlen(kGlyphPrefix)))
                                                                    : named(kImagePromptL1) ? "l1" : "r1";
                const auto cell = glyph_cells_.find(key);
                if (cell == glyph_cells_.end() || !glyph_path) break;
                const GlyphCell* gc = &cell->second;
                float gh = it.h, gw = gc->aspect * gh;
                if (gw > it.w && gw > 0) { gh *= it.w / gw; gw = it.w; }
                gh *= gc->grow;   // keyweights: the arrow-key cluster taller than its row, centred on it
                float gx = x0 + 0.5f * (it.w - gw), gy = y0 + 0.5f * (it.h - gh);
                // glyphs (2026-12-17): the icon made at its height on screen, one texel a pixel, its edges between the
                // window's pixels (the 2D maps x * ppx + whole pixels and a half: host_ui_list's half-pixel move)
                if (const auto px = glyph_px_.find({key, glyph_px(it, *gc)}); out_ppy_ > 0 && px != glyph_px_.end()) {
                    gc = &px->second;
                    const float ppy = out_ppy_, ppx = out_ppy_ * 448.0f / 480.0f;
                    const float wx = float(gc->w_px), hy = float(gc->h_px);
                    gx = (std::round(0.5f * (x0 + x1) * ppx - 0.5f * wx + 0.5f) - 0.5f) / ppx;
                    gy = (std::round(0.5f * (y0 + y1) * ppy - 0.5f * hy + 0.5f) - 0.5f) / ppy;
                    gw = wx / ppx;
                    gh = hy / ppy;
                }
                const float qu[4] = {gc->u0, gc->u1, gc->u1, gc->u0}, qv[4] = {gc->v0, gc->v0, gc->v1, gc->v1};
                std::uint32_t colour = it.colour;
                if (gc->icon) {
                    // glyphs: the icon in its own colours (white at the item's alpha), over the words' shadow (text():
                    // max(0.75, 7 % of the box's height) below-right, black at 0xB4 of the alpha), on whole pixels
                    colour = with_alpha(0xFFFFFFFFu, float(it.colour >> 24) / 255.0f);
                    float sdx = std::max(0.75f, it.h * 0.07f), sdy = sdx;
                    if (out_ppy_ > 0) {
                        const float ppx = out_ppy_ * 448.0f / 480.0f, dpx = std::max(1.0f, std::round(sdx * out_ppy_));
                        sdx = dpx / ppx;
                        sdy = dpx / out_ppy_;
                    }
                    const float sx[4] = {gx + sdx, gx + gw + sdx, gx + gw + sdx, gx + sdx}, sy[4] = {gy + sdy, gy + sdy, gy + gh + sdy, gy + gh + sdy};
                    add(sx, sy, qu, qv, with_alpha(0xB4000000u, float(it.colour >> 24) / 255.0f), glyph_path);
                    if (gc->tint_dv > 0) {   // (the today's-blue parts' shadow)
                        const float tv[4] = {qv[0] + gc->tint_dv, qv[1] + gc->tint_dv, qv[2] + gc->tint_dv, qv[3] + gc->tint_dv};
                        add(sx, sy, qu, tv, with_alpha(0xB4000000u, float(it.colour >> 24) / 255.0f), glyph_path);
                    }
                }
                const float qx[4] = {gx, gx + gw, gx + gw, gx}, qy[4] = {gy, gy, gy + gh, gy + gh};
                add(qx, qy, qu, qv, colour, glyph_path);
                if (gc->icon && gc->tint_dv > 0) {   // the today's-blue parts in the item's colour (the drawn glyphs' tint)
                    const float tv[4] = {qv[0] + gc->tint_dv, qv[1] + gc->tint_dv, qv[2] + gc->tint_dv, qv[3] + gc->tint_dv};
                    add(qx, qy, qu, tv, it.colour, glyph_path);
                }
            } else if (n.rfind("hudtex:", 0) == 0) {
                // online redesign (the ROOM): a game picture, "hudtex:<raster>[:<palette>]" (a car's thumbnail in its paint),
                // drawn once the HUD capture has it (View::host_ui_list resolves the path), fitted in its box keeping its shape
                std::uint32_t pi = 0;
                for (std::uint32_t k = 1; k < ui->paths.size() && !pi; ++k) if (ui->paths[k] == n) pi = k;
                if (!pi) { pi = std::uint32_t(ui->paths.size()); ui->paths.emplace_back(n); }
                float pw = it.w, ph = it.h;
                const std::uint32_t raster = std::uint32_t(std::strtoul(std::string(n.substr(7)).c_str(), nullptr, 16));
                if (const HudTexture* t = texture_of(raster); t && t->w > 0 && t->h > 0) {
                    const float a = float(t->w) / float(t->h);
                    if (pw / ph > a) pw = ph * a; else ph = pw / a;
                }
                const float gx = x0 + 0.5f * (it.w - pw), gy = y0 + 0.5f * (it.h - ph);
                const float qx[4] = {gx, gx + pw, gx + pw, gx}, qy[4] = {gy, gy, gy + ph, gy + ph};
                const float qu[4] = {0, 1, 1, 0}, qv[4] = {0, 0, 1, 1};
                add(qx, qy, qu, qv, it.colour, pi);
            } else if (named(kImagePromptL1) || named(kImagePromptR1)) {
                // the tab prompts: the prompt device's own L1 / R1 label (LB / RB, L / R, the bound keys), fitted in the box
                const std::string label = prompt_label(prompt_device_, named(kImagePromptL1) ? PadButton::kL1 : PadButton::kR1, prompt_keys_);
                float h = it.h;
                const float w = measure(label, h, kTextRegular);
                if (w > it.w && w > 0) h = std::max(it.h * 0.5f, h * it.w / w);
                text(label, it.x, it.y + 0.5f * (it.h - h), it.w, h, kTextRegular | kAlignCentre, it.colour);
            }
            break;
        }
        case ItemKind::kText:
            text_cover = it.wide ? 4 : 0;
            text_xscale = it.stretch > 0 ? it.stretch : 1.0f;
            text(it.text, it.x, it.y, it.w, it.h, it.flags, it.colour, it.sharp);
            text_cover = 0;
            text_xscale = 1.0f;
            break;
        case ItemKind::kFontDirectory:
            break;
        }
    }
    built_ = ui;
    if (ui_timing().on) ui_timing().add(2, ms_since(t_ui));
    return ui;
}

}  // namespace b3replay
