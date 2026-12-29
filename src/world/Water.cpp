#include "Water.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {
constexpr float kDt       = 1.0f / 60.0f;
constexpr int   kMaxSteps = 3;
constexpr float kG        = 20.0f;
constexpr float kSeaDepth = 1.6f;
constexpr float kDryFace  = 0.004f;
constexpr float kMaxVel   = 30.0f;
constexpr float kFoamLife = 1.5f;
constexpr float kDryTime  = 4.0f;
constexpr double kTau     = 6.283185307179586;
}

void Water::init(int W, int H, const std::vector<float>& heights)
{
    if (W <= 0 || H <= 0 || heights.size() != static_cast<size_t>(W) * H)
        throw std::invalid_argument("Water::init: las alturas no coinciden con W x H");
    w_ = W;
    ht_ = H;
    b_ = heights;
    const size_t n = heights.size();
    for (auto* f : { &h_, &u_, &v_, &foam_, &wet_, &z_, &nu_, &nv_, &fx_, &fy_, &nfoam_ })
        f->assign(n, 0.0f);
    for (size_t i = 0; i < n; i++) {
        h_[i] = std::max(0.0f, -b_[i]);
        wet_[i] = h_[i] > kMinDepth ? 1.0f : 0.0f;
    }
    acc_ = 0.0f;
    time_ = 0.0;
}

void Water::setSwell(float reach, float period)
{
    reach_ = std::max(0.0f, reach);
    period_ = std::max(0.1f, period);
}

void Water::update(float dt)
{
    if (w_ == 0 || !(dt > 0.0f)) return;
    // El tiempo que exceda el máximo de pasos se descarta: tras un tirón no se recupera
    acc_ = std::min(acc_ + dt, kMaxSteps * kDt);
    // Tolerancia: a 60 FPS el redondeo no debe alternar entre 0 y 2 pasos
    while (acc_ >= kDt * 0.999f) {
        step();
        acc_ = std::max(0.0f, acc_ - kDt);
    }
}

// x + y es continuo a lo largo de todo el perímetro, así las esquinas no tienen saltos
float Water::seaLevel(int x, int y) const
{
    const double s = x + y, t = time_;
    return static_cast<float>(
        reach_ * (1.02 * std::sin(kTau * t / period_ - 0.012 * s) + 0.12)
        + 0.32 * reach_ * (std::sin(1.9 * t + 0.05 * s) + 0.5 * std::sin(3.1 * t - 0.11 * s)));
}

void Water::step()
{
    const int W = w_, H = ht_;
    time_ += kDt;
    for (size_t i = 0; i < h_.size(); i++) z_[i] = h_[i] + b_[i];

    // q: velocidad previa de la cara; adv: su advección upwind
    auto faceVel = [&](int i, int j, float q, float adv) {
        float d = std::max(z_[i], z_[j]) - std::max(b_[i], b_[j]);
        if (d <= kDryFace) return 0.0f;
        float vel = (q - kDt * (kG * (z_[j] - z_[i]) + adv))
                  / (1.0f + kDt * (0.03f * std::fabs(q) / std::max(d, 0.05f) + 0.02f));
        return std::clamp(vel, -kMaxVel, kMaxVel);
    };
    auto upwind = [](float vel, float prev, float cur, float next) {
        return vel > 0.0f ? vel * (cur - prev) : vel * (next - cur);
    };

    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            const int i = y * W + x;
            const float u = u_[i], v = v_[i];
            const float uL = x > 0 ? u_[i - 1] : 0.0f, uR = x + 1 < W ? u_[i + 1] : 0.0f;
            const float vT = y > 0 ? v_[i - W] : 0.0f, vB = y + 1 < H ? v_[i + W] : 0.0f;
            const float uT = y > 0 ? u_[i - W] : u,    uB = y + 1 < H ? u_[i + W] : u;
            const float vL = x > 0 ? v_[i - 1] : v,    vR = x + 1 < W ? v_[i + 1] : v;
            if (x + 1 < W) {
                float vAvg = 0.25f * (v + v_[i + 1] + vT + (y > 0 ? v_[i + 1 - W] : 0.0f));
                nu_[i] = faceVel(i, i + 1, u, upwind(u, uL, u, uR) + upwind(vAvg, uT, u, uB));
            }
            if (y + 1 < H) {
                float uAvg = 0.25f * (u + u_[i + W] + uL + (x > 0 ? u_[i + W - 1] : 0.0f));
                nv_[i] = faceVel(i, i + W, v, upwind(v, vT, v, vB) + upwind(uAvg, vL, v, vR));
            }
        }
    }
    u_.swap(nu_);
    v_.swap(nv_);

    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            const int i = y * W + x;
            fx_[i] = x + 1 < W ? u_[i] * (u_[i] > 0.0f ? h_[i] : h_[i + 1]) : 0.0f;
            fy_[i] = y + 1 < H ? v_[i] * (v_[i] > 0.0f ? h_[i] : h_[i + W]) : 0.0f;
        }
    }

    const float inflow = std::sqrt(kG / kSeaDepth) * kSeaDepth;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            const int i = y * W + x;
            const float uL = x > 0 ? u_[i - 1] : 0.0f, vT = y > 0 ? v_[i - W] : 0.0f;
            float div = fx_[i] - (x > 0 ? fx_[i - 1] : 0.0f)
                      + fy_[i] - (y > 0 ? fy_[i - W] : 0.0f);
            if ((x == 0 || y == 0 || x == W - 1 || y == H - 1) && b_[i] < 0.0f)
                div -= inflow * (seaLevel(x, y) - z_[i]);
            float h = std::max(0.0f, h_[i] - kDt * div);
            if (h < 0.09f) h = std::max(0.0f, h - 0.018f * kDt);
            h_[i] = h;

            const bool water = h > kMinDepth;
            wet_[i] = water ? 1.0f : std::max(0.0f, wet_[i] - kDt / kDryTime);

            const float f = foam_[i];
            const float carried = f - kDt * (
                upwind(0.5f * (u_[i] + uL), x > 0 ? foam_[i - 1] : f, f, x + 1 < W ? foam_[i + 1] : f)
              + upwind(0.5f * (v_[i] + vT), y > 0 ? foam_[i - W] : f, f, y + 1 < H ? foam_[i + W] : f));
            const float squeeze = -(u_[i] - uL + v_[i] - vT);
            const float born = squeeze > 0.5f ? 4.0f * kDt * (squeeze - 0.5f) : 0.0f;
            nfoam_[i] = water ? std::clamp(carried + born - kDt / kFoamLife, 0.0f, 1.0f) : 0.0f;
        }
    }
    foam_.swap(nfoam_);
}
