#include "b3port/android_hotspot.h"

#include <atomic>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <signal.h>
#include <sys/time.h>
#include <ucontext.h>
#include <unordered_map>
#include <algorithm>
#include <vector>

#if defined(__ANDROID__)

namespace b3port::android_hotspot {

bool g_hot_prof_enabled = [] {
    const char* e = std::getenv("B3_HOT_PROF");
    return e && e[0] == '1' && !e[1];
}();

namespace {

constexpr int kProfHz = 500;
constexpr int kRing = 65536;
constexpr int kVu0Bins = 512;

alignas(64) std::atomic<std::uint64_t> g_ring_head{0};
std::uint64_t g_ring_pc[kRing];
std::atomic<std::uint64_t> g_vu0_hits[kVu0Bins];
std::atomic<bool> g_on{false};
std::uint64_t g_last_ring = 0;

void on_prof(int, siginfo_t*, void* ctx) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    const auto* uc = static_cast<ucontext_t*>(ctx);
#if defined(__aarch64__)
    const std::uint64_t pc = uc->uc_mcontext.pc;
#elif defined(__x86_64__)
    const std::uint64_t pc = static_cast<std::uint64_t>(uc->uc_mcontext.gregs[REG_RIP]);
#else
    const std::uint64_t pc = 0;
#endif
    if (!pc) return;
    const std::uint64_t i = g_ring_head.fetch_add(1, std::memory_order_relaxed);
    g_ring_pc[i % kRing] = pc;
}

struct Top {
    std::uint64_t pc = 0;
    std::uint64_t n = 0;
};

void sym_line(std::uint64_t pc, char* buf, std::size_t cap) {
    Dl_info info{};
    if (dladdr(reinterpret_cast<void*>(pc), &info) && info.dli_sname) {
        std::snprintf(buf, cap, "%s+0x%llx", info.dli_sname,
                      static_cast<unsigned long long>(pc - reinterpret_cast<std::uint64_t>(info.dli_saddr)));
    } else {
        std::snprintf(buf, cap, "pc=0x%llx", static_cast<unsigned long long>(pc));
    }
}

}  // namespace

void start_game_thread_sampler() {
    const char* e = std::getenv("B3_HOT_PROF");
    g_hot_prof_enabled = e && e[0] == '1' && !e[1];
    if (!g_hot_prof_enabled) return;
    if (g_on.exchange(true)) return;
    struct sigaction sa{};
    sa.sa_sigaction = on_prof;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGPROF, &sa, nullptr);
    itimerval tv{};
    tv.it_interval.tv_usec = 1000000 / kProfHz;
    tv.it_value = tv.it_interval;
    setitimer(ITIMER_PROF, &tv, nullptr);
}

void stop_game_thread_sampler() {
    if (!g_on.exchange(false)) return;
    itimerval tv{};
    setitimer(ITIMER_PROF, &tv, nullptr);
    struct sigaction sa{};
    sa.sa_handler = SIG_DFL;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGPROF, &sa, nullptr);
}

void note_vu0_entry(std::uint32_t entry) {
    if (!g_hot_prof_enabled) return;
    g_vu0_hits[entry & 511u].fetch_add(1, std::memory_order_relaxed);
}

void report_every_600_vblanks(std::uint64_t vblank_index) {
    if (!g_hot_prof_enabled) return;
    if (vblank_index < 600 || (vblank_index % 600) != 0) return;
    const std::uint64_t head = g_ring_head.load();
    const std::uint64_t delta = head > g_last_ring ? head - g_last_ring : 0;
    std::unordered_map<std::uint64_t, std::uint64_t> hist;
    hist.reserve(512);
    const std::uint64_t nscan = delta < kRing ? delta : kRing;
    for (std::uint64_t k = 0; k < nscan; ++k) {
        const std::uint64_t i = head - 1 - k;
        ++hist[g_ring_pc[i % kRing]];
    }
    std::vector<Top> guest;
    guest.reserve(hist.size());
    for (const auto& [pc, n] : hist) guest.push_back({pc, n});
    std::sort(guest.begin(), guest.end(), [](const Top& a, const Top& b) { return a.n > b.n; });
  std::uint64_t vu_bins[kVu0Bins];
    for (int i = 0; i < kVu0Bins; ++i) vu_bins[i] = g_vu0_hits[i].exchange(0);
    std::vector<Top> vu;
    for (int e = 0; e < kVu0Bins; ++e)
        if (vu_bins[e]) vu.push_back({std::uint64_t(e), vu_bins[e]});
    std::sort(vu.begin(), vu.end(), [](const Top& a, const Top& b) { return a.n > b.n; });
    std::fprintf(stderr, "[b3hot] vbl=%llu prof_samples=%llu\n", static_cast<unsigned long long>(vblank_index),
                 static_cast<unsigned long long>(delta));
    const int gmin = guest.size() < 8 ? static_cast<int>(guest.size()) : 8;
    for (int k = 0; k < gmin; ++k) {
        char sym[160];
        sym_line(guest[std::size_t(k)].pc, sym, sizeof sym);
        std::fprintf(stderr, "[b3hot] guest#%d hits=%llu %s\n", k + 1, static_cast<unsigned long long>(guest[std::size_t(k)].n), sym);
    }
    const int vmin = vu.size() < 6 ? static_cast<int>(vu.size()) : 6;
    for (int k = 0; k < vmin; ++k) {
        std::fprintf(stderr, "[b3hot] vu0#%d entry=%llu hits=%llu\n", k + 1, static_cast<unsigned long long>(vu[std::size_t(k)].pc),
                     static_cast<unsigned long long>(vu[std::size_t(k)].n));
    }
    g_last_ring = head;
    std::fflush(stderr);
}

}  // namespace b3port::android_hotspot

#else

namespace b3port::android_hotspot {

bool g_hot_prof_enabled = false;

void start_game_thread_sampler() {}
void stop_game_thread_sampler() {}
void note_vu0_entry(std::uint32_t) {}
void report_every_600_vblanks(std::uint64_t) {}

}  // namespace b3port::android_hotspot

#endif