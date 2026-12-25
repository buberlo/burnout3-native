#ifndef B3PORT_ANDROID_CPU_H
#define B3PORT_ANDROID_CPU_H

namespace b3port::android_cpu {

void log_big_cores_and_apply_startup_affinity();
int online_processor_count();
void pin_render_thread();
void pin_game_thread();
void pin_background_thread();

}  // namespace b3port::android_cpu

#endif