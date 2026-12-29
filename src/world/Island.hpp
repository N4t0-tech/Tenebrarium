#pragma once

// Isla que rodea la Aldea: terreno, colores y fundido del mar. Lo comparten el
// juego y tools/water_demo.cpp para que el ejemplo compruebe la misma costa.

#include "Water.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace island {

inline constexpr int kSize = 72;
inline constexpr int kIn0 = 16, kIn1 = 56;  // interior de la Aldea, dentro del marco del arte
inline constexpr int kPadX = 7, kPadY = 6;   // desplazamiento del arte de 60x60 dentro de la isla

struct Rgb { uint8_t r, g, b; };
struct Cell { char glyph; Rgb fg, bg; };

inline constexpr Rgb kVoid{ 8, 10, 16 };  // COL_COLD_BG de Renderer.cpp: lo que hay fuera del mapa

inline Rgb mix(Rgb a, Rgb b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    auto ch = [t](int p, int q) { return static_cast<uint8_t>(p + (q - p) * t); };
    return { ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b) };
}

// Casillas de costa contadas desde donde acaba la hierba: <= 0 es hierba. La hierba
// sobresale del cuadrado de la Aldea en el centro de cada lado para redondear la isla.
inline float coastDist(int x, int y) {
    float dx = static_cast<float>(std::max({ kIn0 - x, x - kIn1, 0 }));
    float dy = static_cast<float>(std::max({ kIn0 - y, y - kIn1, 0 }));
    float a = std::atan2(y - 36.0f, x - 36.0f), c = std::cos(2 * a);
    float grass = 2.2f * c * c + 0.5f * (1 + std::sin(3 * a + 1.0f)) + 0.3f * (1 + std::sin(7 * a + 2.0f));
    return std::sqrt(dx * dx + dy * dy) - grass;
}

// Alturas del terreno; negativo es mar
inline std::vector<float> heights() {
    std::vector<float> b(kSize * kSize);
    for (int y = 0; y < kSize; y++)
        for (int x = 0; x < kSize; x++) {
            float d = 4.4f - coastDist(x, y);  // > 0 tierra adentro
            b[y * kSize + x] = d > 0 ? d * 0.09f : std::max(-1.6f, d * 0.3f);
        }
    return b;
}

// Aspecto de una casilla de arena o mar. ground es su altura y t el tiempo en segundos.
inline Cell cell(const Water& w, float ground, int x, int y, float t) {
    if (!w.isWater(x, y)) {
        uint32_t v = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
        v = (v ^ (v >> 13)) * 1274126177u;
        v ^= v >> 16;
        return { v % 3 ? '.' : ',', mix({ 0xa8, 0x94, 0x6a }, { 0x66, 0x5b, 0x45 }, w.wet(x, y)),
                 mix({ 0x1b, 0x18, 0x13 }, { 0x14, 0x14, 0x12 }, w.wet(x, y)) };
    }
    // Franjas de brillo que siguen el contorno del fondo y avanzan hacia la orilla
    float band = std::sin(ground * 9.0f - t * 2.2f + 0.7f * std::sin(x * 0.31f) + 0.7f * std::sin(y * 0.27f));
    Rgb fg = mix({ 0x66, 0xa5, 0xde }, { 0x24, 0x43, 0x7c }, w.depth(x, y) / 1.3f - 0.22f * band);
    auto dry = [&](int nx, int ny) {
        return nx >= 0 && ny >= 0 && nx < kSize && ny < kSize && !w.isWater(nx, ny);
    };
    bool edge = dry(x + 1, y) || dry(x - 1, y) || dry(x, y + 1) || dry(x, y - 1);
    float foam = std::max(w.foam(x, y), edge ? 0.6f : 0.0f);
    fg = mix(fg, mix({ 0x9c, 0xcd, 0xf2 }, { 0xc3, 0xe2, 0xf7 }, foam), foam * 1.6f);

    // Fundido con el exterior del mapa: el producto redondea las esquinas
    auto fade = [](int p) {
        float f = std::min(1.0f, std::min(p, kSize - 1 - p) / 6.0f);
        return f * f * (3 - 2 * f);
    };
    float k = fade(x) * fade(y);
    return { '~', mix(kVoid, fg, k), mix(kVoid, { 0x0d, 0x13, 0x1c }, k) };
}

} // namespace island
