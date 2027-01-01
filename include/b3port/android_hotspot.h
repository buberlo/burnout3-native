#ifndef B3PORT_ANDROID_HOTSPOT_H
#define B3PORT_ANDROID_HOTSPOT_H

#include <cstdint>

namespace b3port::android_hotspot {

extern bool g_hot_prof_enabled;

void start_game_thread_sampler();
void stop_game_thread_sampler();
void report_every_600_vblanks(std::uint64_t vblank_index);

void note_vu0_entry(std::uint32_t entry);

}  // namespace b3port::android_hotspot

#if defined(__ANDROID__)
#define B3_ANDROID_HOT_VU0_ENTRY(e)                                                                                    \
    do {                                                                                                               \
        if (__builtin_expect(::b3port::android_hotspot::g_hot_prof_enabled, 0))                                        \
            ::b3port::android_hotspot::note_vu0_entry(e);                                                              \
    } while (0)
#define B3_ANDROID_HOT_REPORT(v)                                                                                       \
    do {                                                                                                               \
        if (__builtin_expect(::b3port::android_hotspot::g_hot_prof_enabled, 0))                                        \
            ::b3port::android_hotspot::report_every_600_vblanks(v);                                                    \
    } while (0)
#else
#define B3_ANDROID_HOT_VU0_ENTRY(e) ((void)(e))
#define B3_ANDROID_HOT_REPORT(v) ((void)(v))
#endif

#endif