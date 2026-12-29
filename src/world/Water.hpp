#pragma once

// Aguas someras (shallow water) en grilla escalonada. No depende del juego ni de
// Raylib. Celda = 1; el nivel medio del mar es la altura 0.
// Los bordes de la grilla son cerrados, salvo donde el terreno queda bajo el nivel
// del mar: por ahí entra el oleaje.

#include <vector>

class Water {
public:
    // heights: altura del terreno por filas, W*H valores. Lanza std::invalid_argument si no cuadra.
    void init(int W, int H, const std::vector<float>& heights);
    void update(float dt);  // paso fijo de 1/60 s, máximo 3 pasos por llamada

    // Fuera de la grilla devuelven 0 / false
    float depth(int x, int y) const { return get(h_, x, y); }
    float foam(int x, int y)  const { return get(foam_, x, y); }
    float wet(int x, int y)   const { return get(wet_, x, y); }
    bool  isWater(int x, int y) const { return depth(x, y) > kMinDepth; }

    void setSwell(float reach, float period);

private:
    static constexpr float kMinDepth = 0.03f;

    int w_ = 0, ht_ = 0;
    // u_/v_: velocidad en la cara derecha/inferior de cada celda
    std::vector<float> h_, b_, u_, v_, foam_, wet_;
    std::vector<float> z_, nu_, nv_, fx_, fy_, nfoam_;  // buffers de trabajo
    float  acc_ = 0.0f;
    double time_ = 0.0;
    float  reach_ = 0.15f, period_ = 6.9f;

    void step();
    float seaLevel(int x, int y) const;
    float get(const std::vector<float>& f, int x, int y) const {
        return x >= 0 && y >= 0 && x < w_ && y < ht_ ? f[y * w_ + x] : 0.0f;
    }
};
