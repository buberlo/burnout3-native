#ifndef B3PORT_ANDROID_GPU_PROF_H
#define B3PORT_ANDROID_GPU_PROF_H

#include <cstdint>

namespace b3port::android_gpu_prof {

void frame_begin();
void add_refl(std::uint64_t ns);
void add_bloom(std::uint64_t ns);
void add_motion(std::uint64_t ns);
void add_post(std::uint64_t ns);
void scene_end(std::uint64_t total_ns);
void add_present(std::uint64_t ns);
void frame_end();

}  // namespace b3port::android_gpu_prof

#endif