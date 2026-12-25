#ifndef B3PORT_ANDROID_LOG_H
#define B3PORT_ANDROID_LOG_H

#if defined(__ANDROID__)
#include <android/log.h>

namespace b3port {

void install_android_stdio_log();

inline void android_log_write(int priority, const char* tag, const char* text) {
    __android_log_write(priority, tag, text ? text : "");
}

}  // namespace b3port
#else
namespace b3port {
inline void install_android_stdio_log() {}
}  // namespace b3port
#endif

#endif