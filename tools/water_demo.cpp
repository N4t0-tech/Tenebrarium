// Ejemplo de src/world/Water: una isla de 72x72 con el hueco de la Aldea en el centro.
//   ./build/water_demo          ventana (ESC sale)
//   ./build/water_demo --check  simula 5 minutos sin ventana: NaN, profundidades, alcance y costo
#include "world/Island.hpp"
#include <raylib.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace island;

static int check() {
    Water w;
    w.init(kSize, kSize, heights());
    int bad = 0, inland = 0, rowMin[4] = {99, 99, 99, 99}, rowMax[4] = {};
    double total = 0, worst = 0;
    constexpr int kFrames = 5 * 60 * 60;
    for (int f = 0; f < kFrames; f++) {
        auto t0 = std::chrono::steady_clock::now();
        w.update(1.0f / 60.0f);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        total += ms;
        worst = std::max(worst, ms);
        for (int y = 0; y < kSize; y++)
            for (int x = 0; x < kSize; x++) {
                float h = w.depth(x, y);
                if (!std::isfinite(h) || h < 0 || !std::isfinite(w.foam(x, y)) || !std::isfinite(w.wet(x, y))) bad++;
                if (h > 0 && coastDist(x, y) <= 0) inland++;
            }
        if (f < 20 * 60) continue;  // que el oleaje se estabilice
        for (int side = 0; side < 4; side++) {
            int n = 0;
            for (int k = 0; k < 15; k++) {
                int p = side < 2 ? kIn0 - 1 - k : kIn1 + 1 + k;
                int x = side % 2 ? p : 36, y = side % 2 ? 36 : p;
                if (w.isWater(x, y)) break;
                n += coastDist(x, y) > 0;
            }
            rowMin[side] = std::min(rowMin[side], n);
            rowMax[side] = std::max(rowMax[side], n);
        }
    }
    const char* names[4] = { "norte", "oeste", "sur", "este" };
    for (int s = 0; s < 4; s++)
        std::printf("arena visible %-5s: %d a %d filas\n", names[s], rowMin[s], rowMax[s]);
    std::printf("valores no válidos: %d | casillas de hierba con agua: %d\n", bad, inland);
    std::printf("update(): media %.3f ms, peor %.3f ms\n", total / kFrames, worst);
    return bad || inland;
}

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--check") == 0) return check();

    constexpr int kCell = 12;
    InitWindow(kSize * kCell, kSize * kCell, "Water demo");
    SetTargetFPS(60);
    Image img = LoadImage(ASSETS_DIR "fonts/cp437_16x16.png");
    Image mask = ImageCopy(img);
    ImageAlphaMask(&img, mask);
    Texture2D atlas = LoadTextureFromImage(img);
    SetTextureFilter(atlas, TEXTURE_FILTER_BILINEAR);
    UnloadImage(mask);
    UnloadImage(img);
    const float g = atlas.width / 16.0f;

    const std::vector<float> ground = heights();
    Water w;
    w.init(kSize, kSize, ground);

    while (!WindowShouldClose()) {
        w.update(GetFrameTime());
        const float t = (float)GetTime();
        BeginDrawing();
        ClearBackground(BLACK);
        for (int y = 0; y < kSize; y++)
            for (int x = 0; x < kSize; x++) {
                Cell c{ ' ', {}, { 20, 40, 24 } };
                if (coastDist(x, y) > 0) c = cell(w, ground[y * kSize + x], x, y, t);
                Rectangle dst{ (float)x * kCell, (float)y * kCell, kCell, kCell };
                DrawRectangleRec(dst, { c.bg.r, c.bg.g, c.bg.b, 255 });
                DrawTexturePro(atlas, { (c.glyph % 16) * g, (float)(c.glyph / 16) * g, g, g }, dst, { 0, 0 }, 0,
                               { c.fg.r, c.fg.g, c.fg.b, 255 });
            }
        EndDrawing();
    }
    UnloadTexture(atlas);
    CloseWindow();
}
