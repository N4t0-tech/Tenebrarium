#pragma once

#include <raylib.h>

// Ciclo día/noche de la aldea. La hora (0–24) avanza en tiempo real solo
// mientras el jugador está en la aldea y salta varias horas por cada incursión.
// Toda la iluminación del pueblo sale de dayLight(): no calcular la noche a mano.

inline constexpr float kDayLengthSeconds = 480.0f;  // un día completo en tiempo real
inline constexpr float kStartHour        = 8.0f;    // hora de una partida nueva

enum class DayPhase { Night, Dawn, Day, Dusk };

struct DayLight {
    // Paleta de la hora: cada color se lleva hacia un degradado sombra→luz según
    // su luminancia, así lo claro sigue claro y solo cambia el tono (no el brillo)
    float shadowR = 0, shadowG = 0, shadowB = 0;
    float lightR = 255, lightG = 255, lightB = 255;
    float amount = 0.0f;    // 0 = colores originales, 1 = solo la paleta
    float darkness = 0.0f;  // 0 = pleno día, 1 = noche cerrada (farolas y caída de luz)
    DayPhase phase = DayPhase::Day;
    float hour = 12.0f;
};

DayLight dayLight(float hour);

// Color con la paleta de la hora. lit (0–1) = cuánto lo ilumina una farola:
// recupera su color original
Color applyDayPalette(const DayLight& l, Color c, float lit = 0.0f);

// Horas que pasan en una incursión según el piso más profundo alcanzado
float incursionHours(int deepestFloor);

// Suma horas y normaliza a [0, 24)
float advanceHour(float hour, float hours);

const char* dayPhaseName(DayPhase p);
