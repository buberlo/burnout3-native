#ifndef B3PORT_RENDER_LIB_H
#define B3PORT_RENDER_LIB_H

#include <cstring>

#if (defined(B3_STATIC_RENDER) || defined(B3_ANDROID_STATIC_RENDER))
#include <dlfcn.h>
#endif

namespace b3port {

inline constexpr const char* kRenderSelf = "@self";

inline bool render_path_is_self(const char* path) {
    return path != nullptr && path[0] == '@' && std::strcmp(path, kRenderSelf) == 0;
}

#if (defined(B3_STATIC_RENDER) || defined(B3_ANDROID_STATIC_RENDER))
inline void* self_renderer_module() {
    static int tag;
    return &tag;
}
inline bool renderer_module_is_self(void* module) { return module == self_renderer_module(); }
inline void* open_renderer_module(const char* path) {
    if (path == nullptr || path[0] == '\0' || render_path_is_self(path)) return self_renderer_module();
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
}
inline void* renderer_symbol(void* module, const char* name) {
    if (renderer_module_is_self(module)) return dlsym(RTLD_DEFAULT, name);
    return module ? dlsym(module, name) : nullptr;
}
#endif

}  // namespace b3port

#endif