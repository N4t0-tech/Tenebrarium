// Comprueba el generador BSP: salas aisladas, rodeo promedio y tiempo.
// No está en CMake; compilar a mano desde la raíz:
//   g++ -std=c++17 -O2 -pthread -Isrc/world tools/bsp_check.cpp src/world/BSPDungeon.cpp src/world/Map.cpp -o /tmp/bsp_check
//   /tmp/bsp_check          50.000 mapas (falla si hay salas aisladas)
//   /tmp/bsp_check 784      dibuja el mapa de esa semilla
#include "BSPDungeon.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

static constexpr int W = 80, H = 40, kMaps = 50000, kTimedMaps = 5000;

struct Stats { int isolated = 0; long pairs = 0; double detour = 0; std::vector<int> seeds; };

static std::vector<int> walk(const Map& m, int sx, int sy) {
    std::vector<int> d(W * H, -1), q{sy * W + sx};
    d[q[0]] = 0;
    for (size_t i = 0; i < q.size(); i++) {
        int c = q[i];
        for (int n : {c - 1, c + 1, c - W, c + W}) {  // el borde del mapa siempre es muro
            if (d[n] != -1 || m.at(n % W, n / W).type != TileType::Floor) continue;
            d[n] = d[c] + 1;
            q.push_back(n);
        }
    }
    return d;
}

static void check(int seed, Stats& s) {
    Map m(W, H);
    BSPDungeon g(W, H);
    g.generate(m, seed);
    auto& r = g.getRooms();
    bool isolated = false;
    for (size_t i = 0; i < r.size(); i++) {
        auto d = walk(m, r[i].centerX(), r[i].centerY());
        for (size_t j = i + 1; j < r.size(); j++) {
            int steps = d[r[j].centerY() * W + r[j].centerX()];
            if (steps < 0) { isolated |= i == 0; continue; }
            s.detour += double(steps) / (std::abs(r[i].centerX() - r[j].centerX()) +
                                         std::abs(r[i].centerY() - r[j].centerY()));
            s.pairs++;
        }
    }
    if (isolated) { s.isolated++; s.seeds.push_back(seed); }
}

static void draw(int seed) {
    Map m(W, H);
    BSPDungeon g(W, H);
    g.generate(m, seed);
    auto& r = g.getRooms();
    for (int y = 0; y < H; y++) {
        std::string line;
        for (int x = 0; x < W; x++) {
            char c = m.at(x, y).type == TileType::Floor ? '.' : '#';
            if (x == r[0].centerX() && y == r[0].centerY()) c = '@';
            if (r.size() >= 2) {
                auto& e = r.back();
                if (x == e.centerX() && y == e.centerY()) c = '>';
            }
            line += c;
        }
        std::puts(line.c_str());
    }
}

int main(int argc, char** argv) {
    if (argc > 1) { draw(std::atoi(argv[1])); return 0; }

    auto t0 = std::chrono::steady_clock::now();
    for (int s = 1; s <= kTimedMaps; s++) {
        Map m(W, H);
        BSPDungeon(W, H).generate(m, s);
    }
    double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();

    int n = std::max(1u, std::thread::hardware_concurrency() / 2);
    std::vector<Stats> part(n);
    std::vector<std::thread> threads;
    for (int t = 0; t < n; t++)
        threads.emplace_back([&, t] { for (int s = 1 + t; s <= kMaps; s += n) check(s, part[t]); });
    for (auto& t : threads) t.join();

    Stats all;
    for (auto& p : part) {
        all.isolated += p.isolated; all.pairs += p.pairs; all.detour += p.detour;
        all.seeds.insert(all.seeds.end(), p.seeds.begin(), p.seeds.end());
    }
    std::sort(all.seeds.begin(), all.seeds.end());
    std::printf("aislados: %d de %d\nrodeo promedio: %.3f\ntiempo: %.1f us/mapa\n",
                all.isolated, kMaps, all.detour / all.pairs, us / kTimedMaps);
    for (int s : all.seeds) std::printf("%d ", s);
    if (all.isolated) std::puts("");
    return all.isolated ? 1 : 0;
}
