#include "b3port/android_cpu.h"

#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace b3port::android_cpu {
namespace {

int read_int_file(const std::string& path) {
    std::ifstream in(path);
    int v = -1;
    if (in) in >> v;
    return v;
}

std::vector<int> big_core_cpus() {
    std::vector<std::pair<int, int>> cpus;
    for (int cpu = 0; cpu < 256; ++cpu) {
        const std::string base = "/sys/devices/system/cpu/cpu" + std::to_string(cpu);
        const int online = read_int_file(base + "/online");
        if (online == 0) continue;
        int cap = read_int_file(base + "/cpu_capacity");
        if (cap <= 0) {
            const std::string freq = base + "/cpufreq/cpuinfo_max_freq";
            cap = read_int_file(freq);
        }
        if (cap <= 0) {
            if (online < 0 && cpu >= 8) continue;
            if (online < 0 && cpu > 0) {
                const std::string prev = "/sys/devices/system/cpu/cpu" + std::to_string(cpu - 1);
                if (read_int_file(prev + "/cpu_capacity") < 0 && read_int_file(prev + "/online") < 0) break;
            }
            if (online < 0) continue;
        }
        cpus.emplace_back(cap > 0 ? cap : 1, cpu);
    }
    if (cpus.empty()) return {0, 1};
    int max_cap = cpus[0].first;
    for (const auto& p : cpus) max_cap = std::max(max_cap, p.first);
    const int threshold = max_cap * 95 / 100;
    std::vector<int> out;
    for (const auto& p : cpus)
        if (p.first >= threshold) out.push_back(p.second);
    std::sort(out.begin(), out.end());
    if (out.empty()) out.push_back(0);
    return out;
}

std::vector<int> g_big;
bool g_logged = false;

void ensure_big() {
    if (!g_big.empty()) return;
    g_big = big_core_cpus();
}

bool pin_self_to(int cpu) {
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (sched_setaffinity(0, sizeof(set), &set) != 0) return false;
    return CPU_ISSET(cpu, &set);
}

void try_nice(int delta) {
    if (setpriority(PRIO_PROCESS, 0, delta) != 0) {}
}

}  // namespace

void log_big_cores_and_apply_startup_affinity() {
    ensure_big();
    if (g_logged) return;
    g_logged = true;
    std::fprintf(stderr, "b3native: big cores=");
    for (std::size_t i = 0; i < g_big.size(); ++i) std::fprintf(stderr, "%s%d", i ? "," : "", g_big[i]);
    std::fprintf(stderr, " (count=%zu)\n", g_big.size());
    std::fflush(stderr);
}

void pin_render_thread() {
    ensure_big();
    const int cpu = g_big.size() >= 2 ? g_big[1] : g_big[0];
    const bool ok = pin_self_to(cpu);
    std::fprintf(stderr, "b3native: render thread affinity cpu%d %s\n", cpu, ok ? "ok" : "failed");
    std::fflush(stderr);
}

void pin_game_thread() {
    ensure_big();
    const int cpu = g_big[0];
    const bool ok = pin_self_to(cpu);
    try_nice(-10);
    std::fprintf(stderr, "b3native: game thread affinity cpu%d nice=-10 %s\n", cpu, ok ? "ok" : "failed");
    std::fflush(stderr);
}

}  // namespace b3port::android_cpu