#ifndef B3PORT_ANDROID_VBLANK_PROF_H
#define B3PORT_ANDROID_VBLANK_PROF_H

#include <cstdint>

namespace b3port::android_vblank_prof {

std::uint64_t mono_ns();
std::uint64_t mono_ticks();
inline std::uint64_t delta_ns(std::uint64_t t0, std::uint64_t t1) { return t1 > t0 ? t1 - t0 : 0; }
inline std::uint64_t delta_ticks(std::uint64_t t0, std::uint64_t t1) { return t1 > t0 ? t1 - t0 : 0; }

void hook_start();
void add_vu0(std::uint64_t ns);
void add_vu0_ticks(std::uint64_t ticks);
void add_hook(std::uint64_t ns);
void add_audio(std::uint64_t ns);
void add_wait(std::uint64_t ns);
void hook_guest_phase_begin();

class ScopeTimer {
public:
    explicit ScopeTimer(void (*sink)(std::uint64_t));
    ~ScopeTimer();
    ScopeTimer(const ScopeTimer&) = delete;
    ScopeTimer& operator=(const ScopeTimer&) = delete;

private:
    void (*const sink_)(std::uint64_t);
    std::uint64_t t0_;
};

}  // namespace b3port::android_vblank_prof

#if defined(__ANDROID__)
#define B3_ANDROID_PROF_HOOK_START() ::b3port::android_vblank_prof::hook_start()
#define B3_ANDROID_PROF_GUEST_BEGIN() ::b3port::android_vblank_prof::hook_guest_phase_begin()
#define B3_ANDROID_PROF_ADD_WAIT(ns) ::b3port::android_vblank_prof::add_wait(ns)
#define B3_ANDROID_PROF_SCOPE_HOOK() ::b3port::android_vblank_prof::ScopeTimer _b3prof_hook(::b3port::android_vblank_prof::add_hook)
#define B3_ANDROID_PROF_SCOPE_VU0() ::b3port::android_vblank_prof::ScopeTimer _b3prof_vu0(::b3port::android_vblank_prof::add_vu0)
#define B3_ANDROID_PROF_SCOPE_AUDIO() ::b3port::android_vblank_prof::ScopeTimer _b3prof_audio(::b3port::android_vblank_prof::add_audio)
#else
#define B3_ANDROID_PROF_HOOK_START() ((void)0)
#define B3_ANDROID_PROF_GUEST_BEGIN() ((void)0)
#define B3_ANDROID_PROF_ADD_WAIT(ns) ((void)(ns))
#define B3_ANDROID_PROF_SCOPE_HOOK() ((void)0)
#define B3_ANDROID_PROF_SCOPE_VU0() ((void)0)
#define B3_ANDROID_PROF_SCOPE_AUDIO() ((void)0)
#endif

#endif