#if defined(__ANDROID__)

#include "b3port/android_log.h"

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <thread>
#include <unistd.h>

namespace b3port {
namespace {

constexpr const char* kTag = "b3native";

std::atomic<bool> g_reader_done{false};

void reader_loop(int fd) {
    char buf[512];
    std::string line;
    for (;;) {
        const ssize_t n = ::read(fd, buf, sizeof buf);
        if (n <= 0) break;
        for (ssize_t i = 0; i < n; ++i) {
            const char c = buf[i];
            if (c == '\r') continue;
            if (c == '\n') {
                if (!line.empty()) __android_log_write(ANDROID_LOG_INFO, kTag, line.c_str());
                line.clear();
                continue;
            }
            line += c;
            if (line.size() >= 4000) {
                __android_log_write(ANDROID_LOG_INFO, kTag, line.c_str());
                line.clear();
            }
        }
    }
    if (!line.empty()) __android_log_write(ANDROID_LOG_INFO, kTag, line.c_str());
    g_reader_done.store(true, std::memory_order_release);
}

}  // namespace

void install_android_stdio_log() {
    static std::atomic<bool> once{false};
    if (once.exchange(true)) return;
    __android_log_write(ANDROID_LOG_INFO, kTag, "installing stdout/stderr logcat redirect");
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    int pipefd[2] = {-1, -1};
    if (::pipe(pipefd) != 0) {
        __android_log_write(ANDROID_LOG_ERROR, kTag, "pipe failed for stdio redirect");
        return;
    }
    std::thread(reader_loop, pipefd[0]).detach();
    if (::dup2(pipefd[1], STDOUT_FILENO) < 0 || ::dup2(pipefd[1], STDERR_FILENO) < 0)
        __android_log_write(ANDROID_LOG_ERROR, kTag, "dup2 failed for stdio redirect");
    ::close(pipefd[1]);
    __android_log_write(ANDROID_LOG_INFO, kTag, "stdio redirected to logcat");
}

}  // namespace b3port

#endif