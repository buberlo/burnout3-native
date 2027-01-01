#include "b3port/android_gpu_prof.h"

#include "b3port/android_vblank_prof.h"

#include <cstdio>

#if defined(__ANDROID__)

namespace b3port::android_gpu_prof {
namespace {

struct Acc {
    std::uint64_t scene = 0;
    std::uint64_t refl = 0;
    std::uint64_t bloom = 0;
    std::uint64_t motion = 0;
    std::uint64_t post = 0;
    std::uint64_t present = 0;
    std::uint64_t nested = 0;
    int n = 0;
};

Acc g_acc;
Acc g_sum;

void tick_log() {
    if (g_acc.n == 0) return;
    const double inv = 1.0 / double(g_acc.n);
    const double scene_ms = double(g_sum.scene) * inv * 1e-6;
    const double refl_ms = double(g_sum.refl) * inv * 1e-6;
    const double bloom_ms = double(g_sum.bloom) * inv * 1e-6;
    const double post_ms = double(g_sum.post) * inv * 1e-6;
    const double motion_ms = double(g_sum.motion) * inv * 1e-6;
    const double present_ms = double(g_sum.present) * inv * 1e-6;
    std::fprintf(stderr, "[b3gpu] frames=%d scene_ms=%.2f refl_ms=%.2f bloom_ms=%.2f motion_ms=%.2f post_ms=%.2f present_ms=%.2f\n", g_acc.n, scene_ms,
                 refl_ms, bloom_ms, motion_ms, post_ms, present_ms);
    std::fflush(stderr);
    g_acc = {};
    g_sum = {};
}

}  // namespace

void frame_begin() {}

void add_refl(std::uint64_t ns) {
    g_sum.refl += ns;
    g_sum.nested += ns;
}
void add_bloom(std::uint64_t ns) {
    g_sum.bloom += ns;
    g_sum.nested += ns;
}
void add_motion(std::uint64_t ns) {
    g_sum.motion += ns;
    g_sum.nested += ns;
}
void add_post(std::uint64_t ns) {
    g_sum.post += ns;
    g_sum.nested += ns;
}
void scene_end(std::uint64_t total_ns) {
    const std::uint64_t scene = total_ns > g_sum.nested ? total_ns - g_sum.nested : 0;
    g_sum.scene += scene;
    g_sum.nested = 0;
}
void add_present(std::uint64_t ns) { g_sum.present += ns; }

void frame_end() {
    if (++g_acc.n >= 120) tick_log();
}

}  // namespace b3port::android_gpu_prof

#else

namespace b3port::android_gpu_prof {

void frame_begin() {}
void add_refl(std::uint64_t) {}
void add_bloom(std::uint64_t) {}
void add_motion(std::uint64_t) {}
void add_post(std::uint64_t) {}
void scene_end(std::uint64_t) {}
void add_present(std::uint64_t) {}
void frame_end() {}

}  // namespace b3port::android_gpu_prof

#endif