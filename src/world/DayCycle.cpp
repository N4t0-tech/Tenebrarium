#include "DayCycle.hpp"
#include <algorithm>
#include <cstdint>
#include <cmath>

namespace {

struct Keyframe {
    float    hour;
    DayLight light;
};

// Recorrido de un día: noche azul, amanecer rosado, día neutro, atardecer
// naranja y vuelta a la noche. Se interpola entre fotogramas.
//   sombra (R,G,B)    luz (R,G,B)     paleta oscuridad
const Keyframe kKeys[] = {
    {  0.0f, { 12, 16, 42,  165, 178, 235,  0.80f, 1.00f, DayPhase::Night } },
    {  4.5f, { 12, 16, 42,  165, 178, 235,  0.80f, 1.00f, DayPhase::Night } },
    {  6.0f, { 40, 22, 48,  255, 214, 222,  0.35f, 0.35f, DayPhase::Dawn  } },
    {  7.5f, {  0,  0,  0,  255, 255, 255,  0.00f, 0.00f, DayPhase::Day   } },
    { 17.0f, {  0,  0,  0,  255, 255, 255,  0.00f, 0.00f, DayPhase::Day   } },
    { 18.5f, { 48, 18, 20,  255, 190, 128,  0.35f, 0.30f, DayPhase::Dusk  } },
    { 20.0f, { 26, 16, 44,  205, 160, 210,  0.60f, 0.75f, DayPhase::Dusk  } },
    { 21.0f, { 12, 16, 42,  165, 178, 235,  0.80f, 1.00f, DayPhase::Night } },
    { 24.0f, { 12, 16, 42,  165, 178, 235,  0.80f, 1.00f, DayPhase::Night } },
};

float lerp(float a, float b, float t) { return a + (b - a) * t; }

} // namespace

DayLight dayLight(float hour)
{
    hour = advanceHour(hour, 0.0f);
    constexpr int n = sizeof(kKeys) / sizeof(kKeys[0]);
    for (int i = 0; i + 1 < n; i++) {
        const Keyframe& a = kKeys[i];
        const Keyframe& b = kKeys[i + 1];
        if (hour > b.hour) continue;
        float t = (b.hour > a.hour) ? (hour - a.hour) / (b.hour - a.hour) : 0.0f;
        t = t * t * (3 - 2 * t);
        DayLight l;
        l.shadowR = lerp(a.light.shadowR, b.light.shadowR, t);
        l.shadowG = lerp(a.light.shadowG, b.light.shadowG, t);
        l.shadowB = lerp(a.light.shadowB, b.light.shadowB, t);
        l.lightR = lerp(a.light.lightR, b.light.lightR, t);
        l.lightG = lerp(a.light.lightG, b.light.lightG, t);
        l.lightB = lerp(a.light.lightB, b.light.lightB, t);
        l.amount = lerp(a.light.amount, b.light.amount, t);
        l.darkness = lerp(a.light.darkness, b.light.darkness, t);
        l.phase = (t < 0.5f) ? a.light.phase : b.light.phase;
        l.hour = hour;
        return l;
    }
    return kKeys[0].light;
}

Color applyDayPalette(const DayLight& l, Color c, float lit)
{
    float k = l.amount * (1.0f - std::clamp(lit, 0.0f, 1.0f));
    if (k <= 0.0f) return c;
    float lum = (0.30f * c.r + 0.59f * c.g + 0.11f * c.b) / 255.0f;
    auto ch = [&](uint8_t v, float sh, float hi) {
        float pal = sh + (hi - sh) * lum;
        return (uint8_t)std::clamp(v + (pal - v) * k, 0.0f, 255.0f);
    };
    return { ch(c.r, l.shadowR, l.lightR), ch(c.g, l.shadowG, l.lightG),
             ch(c.b, l.shadowB, l.lightB), c.a };
}

float incursionHours(int deepestFloor)
{
    return std::min(12.0f, 2.0f + 1.5f * std::max(1, deepestFloor));
}

float advanceHour(float hour, float hours)
{
    float h = std::fmod(hour + hours, 24.0f);
    return h < 0.0f ? h + 24.0f : h;
}

const char* dayPhaseName(DayPhase p)
{
    switch (p) {
    case DayPhase::Night: return "Noche";
    case DayPhase::Dawn:  return "Amanecer";
    case DayPhase::Day:   return "Día";
    case DayPhase::Dusk:  return "Atardecer";
    }
    return "";
}
