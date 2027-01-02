// usable_threads.h -- weakcpu (2026-12-19): the logical processors this process may run on, for every count the port
// sizes by the processor (the frame cap's Auto, the sound's mixing thread, the movie worker, the spark builder's
// workers, the disc image's readers).
//
// std::thread::hardware_concurrency() counts the machine's processors whatever the process is allowed: under an
// affinity limit (Windows' start /affinity or a launcher's, Linux taskset, a CPU-pinned VM) a choice made from it sizes
// for every core (the weak-machine check: on 2 allowed processors the spark builder started 8 workers and the frame cap
// took the PC for 32 threads). Here the affinity mask counts when it allows fewer (Windows GetProcessAffinityMask, Linux
// sched_getaffinity; macOS has no affinity, the machine's count). On a PC with no limit the count is the same as before.
// $B3_AUTO_CAP_THREADS=<n> (dev) stands in for it, to try a small PC's choices on any machine.
#ifndef B3PORT_USABLE_THREADS_H
#define B3PORT_USABLE_THREADS_H

#include <cstdlib>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__ANDROID__)
#include "b3port/android_cpu.h"
#elif defined(__linux__)
#include <sched.h>
#endif

namespace b3port {

// The logical processors this process may use (0: unknown, as hardware_concurrency's 0)
inline int usable_threads() {
    if (const char* e = std::getenv("B3_AUTO_CAP_THREADS"); e && *e) return std::atoi(e);
    #if defined(__ANDROID__)
    int n = b3port::android_cpu::online_processor_count();
#else
    int n = static_cast<int>(std::thread::hardware_concurrency());
#endif
#if defined(_WIN32)
    DWORD_PTR proc = 0, sys = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys) && proc) {
        int k = 0;
        for (DWORD_PTR m = proc; m; m &= m - 1) ++k;
        if (k > 0 && (n <= 0 || k < n)) n = k;
    }
#elif defined(__linux__) && !defined(__ANDROID__)
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof set, &set) == 0) {
        const int k = CPU_COUNT(&set);
        if (k > 0 && (n <= 0 || k < n)) n = k;
    }
#endif
    return n;
}

}  // namespace b3port

#endif
