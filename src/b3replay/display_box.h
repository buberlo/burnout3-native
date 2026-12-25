#ifndef B3REPLAY_DISPLAY_BOX_H
#define B3REPLAY_DISPLAY_BOX_H

#include <algorithm>
#include <cstdlib>

namespace b3replay {

inline bool rg_rotate_square_fill() {
#if defined(__ANDROID__)
    const char* e = std::getenv("B3_RG_ROTATE_PROFILE");
    return e && e[0] == '1' && !e[1];
#else
    return false;
#endif
}

inline void hud_43_box_fractions(float aspect, float& fw, float& fh) {
    fw = std::min(1.0f, (4.0f / 3.0f) / aspect);
    fh = std::min(1.0f, aspect / (4.0f / 3.0f));
    if (rg_rotate_square_fill() && aspect > 0.85f && aspect < 1.18f) {
        fw = 1.0f;
        fh = 1.0f;
    }
}

inline float hud_43_box_fw(float aspect) {
    float fw = 0, fh = 0;
    hud_43_box_fractions(aspect, fw, fh);
    return fw;
}

inline float hud_43_box_fh(float aspect) {
    float fw = 0, fh = 0;
    hud_43_box_fractions(aspect, fw, fh);
    return fh;
}

}  // namespace b3replay

#endif