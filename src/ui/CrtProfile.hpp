#pragma once

#include <algorithm>

enum class CrtMode { Off, Captura, Suave, Clasico, Personalizado };

struct CrtProfile {
    float brightness{1.0f};
    float vignette{0.0f};
    float scanlines{0.0f};
    float curvature{0.0f};
};

inline CrtProfile crtProfileFor(CrtMode mode) {
    switch (mode) {
    case CrtMode::Captura: return {1.05f, 0.0f,  0.0f,   0.0f};
    case CrtMode::Suave:   return {1.05f, 0.25f, 0.010f, 0.5f};
    case CrtMode::Clasico: return {1.0f,  1.0f,  0.030f, 1.0f};
    default:               return {1.0f,  0.0f,  0.0f,   0.0f};
    }
}

inline void clampCrtProfile(CrtProfile& p) {
    p.brightness = std::clamp(p.brightness, 0.8f, 1.5f);
    p.vignette   = std::clamp(p.vignette, 0.0f, 1.0f);
    p.scanlines  = std::clamp(p.scanlines, 0.0f, 0.06f);
    p.curvature  = std::clamp(p.curvature, 0.0f, 1.0f);
}
