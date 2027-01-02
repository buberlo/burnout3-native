#include "b3port/android_vblank_prof.h"

#include <cstdio>
#include <ctime>

#if defined(__ANDROID__)

namespace b3port::android_vblank_prof {
namespace {

#if defined(__aarch64__)
std::uint64_t cntfrq() {
    static const std::uint64_t freq = [] {
        std::uint64_t f = 0;
        __asm__ __volatile__("mrs %0, cntfrq_el0" : "=r"(f));
        return f ? f : 19200000ull;
    }();
    return freq;
}
double ns_per_tick() { return 1000000000.0 / double(cntfrq()); }
std::uint64_t ticks_to_ns(std::uint64_t ticks) { return ticks * 1000000000ull / cntfrq(); }
#else
double ns_per_tick() { return 1.0; }
std::uint64_t ticks_to_ns(std::uint64_t ticks) { return ticks; }
#endif

struct Period {
    std::uint64_t guest = 0;
    std::uint64_t vu0_ticks = 0;
    std::uint64_t hook = 0;
    std::uint64_t audio = 0;
    std::uint64_t wait = 0;
    int n = 0;
};

struct VblankSlice {
    std::uint64_t guest = 0;
    std::uint64_t vu0_ticks = 0;
    std::uint64_t hook = 0;
    std::uint64_t audio = 0;
    std::uint64_t wait = 0;
};

Period g_period;
VblankSlice g_slice;
std::uint64_t g_guest_phase_start = 0;
std::uint64_t g_hook_body_start = 0;
bool g_have_guest_start = false;

void flush_slice() {
    if (!g_have_guest_start) return;
    const std::uint64_t now = mono_ns();
    std::uint64_t guest = 0;
    if (now > g_guest_phase_start) {
        const std::uint64_t total = now - g_guest_phase_start;
        const std::uint64_t other_ns = (g_slice.vu0_ticks ? ticks_to_ns(g_slice.vu0_ticks) : 0) + g_slice.hook + g_slice.audio;
        guest = total > other_ns ? total - other_ns : 0;
    }
    g_period.guest += guest;
    g_period.vu0_ticks += g_slice.vu0_ticks;
    g_period.hook += g_slice.hook;
    g_period.audio += g_slice.audio;
    g_period.wait += g_slice.wait;
    ++g_period.n;
    g_slice = {};
    if (g_period.n >= 600) {
        const double inv = g_period.n > 0 ? 1.0 / double(g_period.n) : 0.0;
        const double guest_ms = double(g_period.guest) * inv * 1e-6;
        const double vu0_ms = double(g_period.vu0_ticks) * inv * ns_per_tick() * 1e-6;
        const double hook_ms = double(g_period.hook) * inv * 1e-6;
        const double audio_ms = double(g_period.audio) * inv * 1e-6;
        const double wait_ms = double(g_period.wait) * inv * 1e-6;
        const double avg_ms = guest_ms + vu0_ms + hook_ms + audio_ms + wait_ms;
        static std::uint64_t printed_vbl = 0;
        printed_vbl += std::uint64_t(g_period.n);
        std::fprintf(stderr, "[b3prof] vbl=%llu avg_ms=%.2f (guest=%.2f vu0=%.2f hook=%.2f audio=%.2f wait=%.2f)\n",
                     static_cast<unsigned long long>(printed_vbl), avg_ms, guest_ms, vu0_ms, hook_ms, audio_ms, wait_ms);
        std::fflush(stderr);
        g_period = {};
    }
}

}  // namespace

std::uint64_t mono_ticks() {
#if defined(__aarch64__)
    std::uint64_t ticks = 0;
    __asm__ __volatile__("mrs %0, cntvct_el0" : "=r"(ticks));
    return ticks;
#else
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return std::uint64_t(ts.tv_sec) * 1000000000ull + std::uint64_t(ts.tv_nsec);
#endif
}

std::uint64_t mono_ns() {
#if defined(__aarch64__)
    std::uint64_t ticks = 0;
    __asm__ __volatile__("mrs %0, cntvct_el0" : "=r"(ticks));
    return ticks * 1000000000ull / ([] {
                 std::uint64_t f = 0;
                 __asm__ __volatile__("mrs %0, cntfrq_el0" : "=r"(f));
                 return f ? f : 19200000ull;
             }());
#else
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return std::uint64_t(ts.tv_sec) * 1000000000ull + std::uint64_t(ts.tv_nsec);
#endif
}

void hook_start() {
    flush_slice();
    g_hook_body_start = mono_ns();
}

void add_vu0(std::uint64_t ns) { (void)ns; }
void add_vu0_ticks(std::uint64_t ticks) { g_slice.vu0_ticks += ticks; }
void add_hook(std::uint64_t ns) { g_slice.hook += ns; }
void add_audio(std::uint64_t ns) { g_slice.audio += ns; }
void add_wait(std::uint64_t ns) { g_slice.wait += ns; }

void hook_guest_phase_begin() {
    const std::uint64_t now = mono_ns();
    if (g_hook_body_start) {
        const std::uint64_t body = now > g_hook_body_start ? now - g_hook_body_start : 0;
        const std::uint64_t hook_ns = body > g_slice.wait ? body - g_slice.wait : 0;
        add_hook(hook_ns);
        g_hook_body_start = 0;
    }
    g_guest_phase_start = now;
    g_have_guest_start = true;
}

ScopeTimer::ScopeTimer(void (*sink)(std::uint64_t)) : sink_(sink), t0_(mono_ns()) {}
ScopeTimer::~ScopeTimer() {
    if (sink_) sink_(delta_ns(t0_, mono_ns()));
}

}  // namespace b3port::android_vblank_prof

#else

namespace b3port::android_vblank_prof {

std::uint64_t mono_ns() { return 0; }
void hook_start() {}
void add_vu0(std::uint64_t) {}
void add_vu0_ticks(std::uint64_t) {}
std::uint64_t mono_ticks() { return 0; }
void add_hook(std::uint64_t) {}
void add_audio(std::uint64_t) {}
void add_wait(std::uint64_t) {}
void hook_guest_phase_begin() {}
ScopeTimer::ScopeTimer(void (*)(std::uint64_t)) : sink_(nullptr), t0_(0) {}
ScopeTimer::~ScopeTimer() {}

}  // namespace b3port::android_vblank_prof

#endif