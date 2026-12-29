#include "Game.hpp"
#include "GameSerializer.hpp"
#include "audio/Sfx.hpp"
#include "core/Assets.hpp"
#include "ai/EnemyAI.hpp"
#include "ui/Renderer.hpp"

#include "entities/Enemy.hpp"
#include "entities/SkillTree.hpp"
#include "combat/MapSpells.hpp"
#include "world/DungeonPopulator.hpp"
#include <raylib.h>
#include <chrono>
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <fstream>
#include <filesystem>
#include <limits>
#include <unordered_map>

// Keycode interno del juego (evita conflicto con KeyboardKey de Raylib)
static constexpr int GKEY_BACKSPACE = 0x1005;

// Vertical menu navigation: wraps selection_ within [0, n)
static inline void navV(int key, int& sel, int n) {
    if (key == 'w') sel = (sel - 1 + n) % n;
    if (key == 's') sel = (sel + 1) % n;
}

static CrtMode nextCrtMode(CrtMode mode, int dir) {
    static constexpr CrtMode modes[] = {
        CrtMode::Off, CrtMode::Captura, CrtMode::Suave, CrtMode::Clasico
    };
    int idx = 0;
    for (int i = 0; i < 4; ++i)
        if (mode == modes[i]) { idx = i; break; }
    idx = (idx + dir + 4) % 4;
    return modes[idx];
}

// Sonido genérico de menú; las acciones con sonido propio (combate, tienda,
// inventario) se excluyen para no solaparse.
static void menuSfx(GameState st, MenuPhase phase, bool villageMenuOpen, int key) {
    bool nav = key == 'w' || key == 's' || key == 'a' || key == 'd';
    switch (st) {
    case GameState::Exploration:
    case GameState::Combat:
        return;
    case GameState::Village:
        if (!villageMenuOpen) return;
        break;
    case GameState::MainMenu:
        if (phase == MenuPhase::NameInput) return;   // inputNameInput pone su propio sonido
        if (phase == MenuPhase::Settings && (key == 'a' || key == 'd')) return;
        break;
    case GameState::QuitDialog:
        if (phase == MenuPhase::Settings && (key == 'a' || key == 'd')) return;
        break;
    default:
        break;
    }
    bool allowSelect = st != GameState::Shop && st != GameState::Inventory;
    if (nav)                               Sfx::play(SfxId::MenuMove);
    else if (key == 27)                    Sfx::play(SfxId::MenuBack);
    else if (key == '\n' && allowSelect)   Sfx::play(SfxId::MenuSelect);
}

// Entidades situacionales de la aldea (tienda, forja, entrenamiento, escalera y farolas)
static std::vector<MapEntity> villageEntities(const VillageLayout& v) {
    std::vector<MapEntity> ents = {
        {v.shop,       'T', 2, true, true},
        {v.forge,      'F', 9, true, true},
        {v.training,   'E', 3, true, true},
        {v.stairsDown, 0x2193, 6, true, true},
    };
    for (const Position& p : v.lanterns)
        ents.push_back({p, 'i', 9, true, true});
    return ents;
}

// Farolas de la aldea: posiciones de luz cálida parpadeante
static std::vector<Position> villageTorches(const VillageLayout& v) {
    return v.lanterns;
}

// Forward declarations of file-local helpers (defined near setState)
static int glyphForEnemy(EnemyType t);
static int colorPairForEnemy(EnemyType t);

// Trampas de la Arquera
static constexpr int kTrapManaCost  = 10;
static constexpr int kTrapMaxActive = 3;
static constexpr int kTrapRange     = 5;   // distancia Chebyshev desde el jugador
static constexpr int kTrapRadius    = 1;   // la explosión alcanza las 8 casillas vecinas
static constexpr int kShopBulkStock = 9;   // unidades de maná/cerveza y bombas por incursión

// Cadáveres que lanza el Guerrero
static constexpr int   kCorpseRange = 6;
static constexpr float kCorpseSpeed = 12.0f;

// Regeneración de maná del Mago: % del MP máximo por segundo al explorar
static constexpr float kMageManaRegenPctPerSec = 1.0f;

Game::Game()
    : menuPhase_(MenuPhase::Title),
      quitRequested_(false),
      menuSelection_(0),
      classSelection_(0),
      hudSelection_(0),
      hudLayout_(HudLayout::Sidebar),
      combatShowingArts_(false),
      combatArtSelection_(0),
      combatActionSelection_(0),
      combatFlashIdx_(-1),
      combatFlashEndTime_(0.0)
{
    aiRunning_ = true;
    aiThread_ = std::thread(&Game::aiLoop, this);
}

Game::~Game()
{
    aiRunning_ = false;
    if (aiThread_.joinable())
        aiThread_.join();
}

void Game::run()
{
    // Resolución inicial; se permite resize (ver bloque IsWindowResized más abajo)
    const int SCREEN_W = 1280;
    const int SCREEN_H = 800;

    SetConfigFlags(FLAG_WINDOW_RESIZABLE);
    InitWindow(SCREEN_W, SCREEN_H, "Tenebrarium");
    SetWindowMinSize(900, 500);
    SetTargetFPS(60);
    SetExitKey(0); // desactivar cierre con ESC (lo manejamos nosotros)
    loadSettings();

    // Ruta de assets relativa al ejecutable (funciona sin importar dónde esté el binario)
    assetsDir() = std::string(GetApplicationDirectory()) + "assets/";
    Sfx::init();

    // Limpiar capturas viejas de Raylib que hayan quedado de ejecuciones anteriores
    for (int i = 0; i < 1000; i++) {
        char p[64];
        snprintf(p, sizeof(p), "screenshot%03i.png", i);
        if (!std::filesystem::exists(p)) break;
        std::filesystem::remove(p);
    }
    screenshotCounter_ = 0;

    // Icono de ventana
    Image icon = LoadImage((assetsDir() + "icon.png").c_str());
    if (icon.data)
    {
        SetWindowIcon(icon);
        UnloadImage(icon);
    }

    // Centrar en el monitor principal (índice 0)
    int monX = GetMonitorPosition(0).x;
    int monY = GetMonitorPosition(0).y;
    int monW = GetMonitorWidth(0);
    int monH = GetMonitorHeight(0);
    SetWindowPosition(monX + (monW - SCREEN_W) / 2,
                      monY + (monH - SCREEN_H) / 2);

    if (fullscreen_) {
        windowedW_ = SCREEN_W;
        windowedH_ = SCREEN_H;
        windowedX_ = monX + (monW - SCREEN_W) / 2;
        windowedY_ = monY + (monH - SCREEN_H) / 2;
        SetWindowState(FLAG_BORDERLESS_WINDOWED_MODE);
        SetWindowState(FLAG_WINDOW_MAXIMIZED);
    }

    // Codepoints necesarios: ASCII + dibujo de caja + bloques + algunos CP437
    std::vector<int> codepoints;
    // ASCII imprimible
    for (int i = 32; i < 127; i++)
        codepoints.push_back(i);
    // Dibujo de caja: ─ │ ┌ ┐ └ ┘ ├ ┤ ┬ ┴ ┼  (U+2500–U+257F)
    for (int i = 0x2500; i <= 0x257F; i++)
        codepoints.push_back(i);
    // Elementos de bloque y figuras geométricas: █ ░ ▒ ▓ ▀ ▄ ▲ ▼ ■ ◄ ► ● etc.
    for (int i = 0x2580; i <= 0x25FF; i++)
        codepoints.push_back(i);
    // Símbolos misceláneos usados por CP437 (flechas, caras, etc.)
    int extras[] = {
        0x263A,
        0x263B,
        0x2665,
        0x2666,
        0x2663,
        0x2660,
        0x2022,
        0x25D8,
        0x25CB,
        0x25D9,
        0x2642,
        0x2640,
        0x266A,
        0x266B,
        0x263C,
        0x25BA,
        0x25C4,
        0x2195,
        0x203C,
        0x2191,
        0x2193,
        0x2192,
        0x2190,
        0x221F,
        0x2194,
        0x25B2,
        0x25BC,
        0x2302,
        0x2310,
        0x00AC,
        0x00BD,
        0x00BC,
        0x00AB,
        0x00BB,
        0x03B1,
        0x00DF,
        0x0393,
        0x03C0,
        0x03A3,
        0x03C3,
        0x03C4,
        0x03A6,
        0x0398,
        0x03A9,
        0x03B4,
        0x221E,
        0x03C6,
        0x03B5,
        0x2229,
        0x2261,
        0x00B1,
        0x2265,
        0x2264,
        0x2320,
        0x2321,
        0x00F7,
        0x2248,
        0x00B0,
        0x2219,
        0x00B7,
        0x221A,
        0x207F,
        0x00B2,
        0x25A0,
        // letras latinas extendidas comunes
        0x00C7,
        0x00FC,
        0x00E9,
        0x00E2,
        0x00E4,
        0x00E0,
        0x00E5,
        0x00E7,
        0x00EA,
        0x00EB,
        0x00E8,
        0x00EF,
        0x00EE,
        0x00EC,
        0x00C4,
        0x00C5,
        0x00C9,
        0x00E6,
        0x00C6,
        0x00F4,
        0x00F6,
        0x00F2,
        0x00FB,
        0x00F9,
        0x00FF,
        0x00D6,
        0x00DC,
        0x00A2,
        0x00A3,
        0x00A5,
        0x00E1,
        0x00ED,
        0x00F3,
        0x00FA,
        0x00C1, // Á
        0x00CD, // Í
        0x00D3, // Ó
        0x00DA, // Ú
        0x00F1,
        0x00D1,
        0x00AA,
        0x00BA,
        0x00BF,
        0x00A1,
        // doble línea CP437
        0x2550,
        0x2551,
        0x2552,
        0x2553,
        0x2554,
        0x2555,
        0x2556,
        0x2557,
        0x2558,
        0x2559,
        0x255A,
        0x255B,
        0x255C,
        0x255D,
        0x255E,
        0x255F,
        0x2560,
        0x2561,
        0x2562,
        0x2563,
        0x2564,
        0x2565,
        0x2566,
        0x2567,
        0x2568,
        0x2569,
        0x256A,
        0x256B,
        0x256C,
        // círculos para PA ● ○
        0x25CF,
        0x25CB,
    };
    for (int cp : extras)
        codepoints.push_back(cp);

    static constexpr int kRefFontSize = 18;
    static constexpr int kTargetCols  = 130;
    static constexpr int kTargetRows  = 48;

    auto loadFont = [&](int size) {
        Font f = LoadFontEx((assetsDir() + "fonts/mono.ttf").c_str(), size,
                            codepoints.data(), static_cast<int>(codepoints.size()));
        SetTextureFilter(f.texture, TEXTURE_FILTER_POINT);
        return f;
    };

    auto loadFontItalic = [&](int size) {
        Font f = LoadFontEx((assetsDir() + "fonts/mono-italic.ttf").c_str(), size,
                            codepoints.data(), static_cast<int>(codepoints.size()));
        SetTextureFilter(f.texture, TEXTURE_FILTER_POINT);
        return f;
    };

    Font refFont = loadFont(kRefFontSize);
    Vector2 refGs = MeasureTextEx(refFont, "M", (float)kRefFontSize, 0);
    float refCellW       = refGs.x;
    float refCellH       = refGs.y;
    float cellWperFontPt = refCellW / (float)kRefFontSize;
    float cellHperFontPt = refCellH / (float)kRefFontSize;

    std::unordered_map<int, Font> fontCache;
    fontCache[kRefFontSize] = refFont;
    auto getFont = [&](int size) -> Font& {
        auto it = fontCache.find(size);
        if (it != fontCache.end()) return it->second;
        Font f = loadFont(size);
        fontCache[size] = f;
        return fontCache[size];
    };

    std::unordered_map<int, Font> fontItalicCache;
    auto getFontItalic = [&](int size) -> Font& {
        auto it = fontItalicCache.find(size);
        if (it != fontItalicCache.end()) return it->second;
        Font f = loadFontItalic(size);
        fontItalicCache[size] = f;
        return fontItalicCache[size];
    };

static constexpr int kPadX = 1;
    static constexpr int kPadY = 1;

    // Shader CRT
    Shader crtShader = LoadShader(0, (assetsDir() + "shaders/crt.frag").c_str());
    int brightLoc = GetShaderLocation(crtShader, "brightness");
    int vignetteLoc = GetShaderLocation(crtShader, "vignetteStrength");
    int scanlinesLoc = GetShaderLocation(crtShader, "scanlineStrength");
    int curvatureLoc = GetShaderLocation(crtShader, "curvature");
    int scanlineFreqLoc = GetShaderLocation(crtShader, "scanlineFreq");

    // Atlas CP437 para los retratos con caracteres: el png es blanco sobre negro y el negro pasa a transparente
    Texture2D cp437Atlas{};
    Image cp437 = LoadImage((assetsDir() + "fonts/cp437_16x16.png").c_str());
    if (cp437.data) {
        Image mask = ImageCopy(cp437);
        ImageAlphaMask(&cp437, mask);
        UnloadImage(mask);
        cp437Atlas = LoadTextureFromImage(cp437);
        SetTextureFilter(cp437Atlas, TEXTURE_FILTER_BILINEAR);
        UnloadImage(cp437);
    }
    TerminalScreen::setTileAtlas(cp437Atlas);

    // Render texture offscreen
    RenderTexture2D renderTarget = LoadRenderTexture(SCREEN_W, SCREEN_H);
    SetTextureFilter(renderTarget.texture, TEXTURE_FILTER_POINT);
    int rtW = SCREEN_W, rtH = SCREEN_H;

    while (!WindowShouldClose() && !quitRequested_)
    {
        // El thread de IA escribe pendingCombatEnemy_ y luego activa pendingRedraw_.
        // Aquí consumimos ese evento en el hilo principal para disparar el combate
        // de forma segura (setState no es thread-safe y solo debe llamarse aquí).
        if (pendingRedraw_.load(std::memory_order_acquire))
        {
            pendingRedraw_.store(false, std::memory_order_release);
            int combatIdx = pendingCombatEnemy_.load();
            // El índice puede venir de la mazmorra anterior o de un enemigo ya muerto
            bool validIdx = false;
            if (combatIdx >= 0 && dungeon_) {
                auto acc = dungeon_->lock();
                const auto& es = acc.enemies();
                Position p = acc.playerPos();
                validIdx = combatIdx < static_cast<int>(es.size()) && es[combatIdx].alive
                        && std::abs(es[combatIdx].pos.x - p.x) <= 1
                        && std::abs(es[combatIdx].pos.y - p.y) <= 1;
            }
            if (validIdx && state_.load() == GameState::Exploration)
            {
                combatWorldEnemyIdx_ = combatIdx;
                pendingCombatEnemy_.store(-1);
                setState(GameState::Combat);
            }
            else if (combatIdx >= 0)
            {
                pendingCombatEnemy_.store(-1);
            }
        }

        processInput();
        update();
        Sfx::update();

        // Recalcular grid tras processInput (puede haber cambiado tamaño con F/fullscreen)
        int screenW = GetScreenWidth();
        int screenH = GetScreenHeight();
        if (screenW != rtW || screenH != rtH || fullscreen_ != wasFullscreen_) {
            UnloadRenderTexture(renderTarget);
            renderTarget = LoadRenderTexture(screenW, screenH);
            SetTextureFilter(renderTarget.texture, TEXTURE_FILTER_POINT);
            rtW = screenW;
            rtH = screenH;
            wasFullscreen_ = fullscreen_;
        }

        // Escalar fontSize para mantener ~kTargetCols × kTargetRows
        float cellWideal = (float)screenW / (kTargetCols + 2 * kPadX);
        float cellHideal = (float)screenH / (kTargetRows + 2 * kPadY);
        int fontSizeFromW = (int)(cellWideal / cellWperFontPt);
        int fontSizeFromH = (int)(cellHideal / cellHperFontPt);
        int fontSize = std::clamp(std::min(fontSizeFromW, fontSizeFromH), 10, 24);
        int largeFontSize = std::max(fontSize + 2, static_cast<int>(fontSize * 1.35f));
        Font& font   = getFont(fontSize);
        Font& font2x = getFont(fontSize * 2);
        Font& font3x = getFont(fontSize * 3);

        Vector2 gs = MeasureTextEx(font, "M", (float)fontSize, 0);
        int cellW = static_cast<int>(gs.x);
        int cellH = static_cast<int>(gs.y);

        float scanlineFreq = (float)screenH / std::max(2.0f, (float)cellH / 3.0f);
        SetShaderValue(crtShader, brightLoc, &crtProfile_.brightness, SHADER_UNIFORM_FLOAT);
        SetShaderValue(crtShader, vignetteLoc, &crtProfile_.vignette, SHADER_UNIFORM_FLOAT);
        SetShaderValue(crtShader, scanlinesLoc, &crtProfile_.scanlines, SHADER_UNIFORM_FLOAT);
        SetShaderValue(crtShader, curvatureLoc, &crtProfile_.curvature, SHADER_UNIFORM_FLOAT);
        SetShaderValue(crtShader, scanlineFreqLoc, &scanlineFreq, SHADER_UNIFORM_FLOAT);

        int offX = kPadX * cellW;
        int offY = kPadY * cellH;

        int cols = screenW / cellW - 2 * kPadX;
        int rows = screenH / cellH - 2 * kPadY;
        // HudBar: margen extra inferior para que la barra no quede pegada al borde
        if (hudLayout_ == HudLayout::Bottom) rows -= 1;
        constexpr int kSidebarW = 30;
        constexpr int kHudBarH  = 13;
        if (cols < 1) cols = 1;
        if (rows < 1) rows = 1;

        // Mismo encuadre que drawExploration()/drawMap(): borde de 1 celda alrededor
        // del mapa y, con zoom, celdas ampliadas dentro de ese borde.
        {
            int mapCols = (hudLayout_ == HudLayout::Sidebar) ? cols - kSidebarW - 1 : cols;
            int mapRows = (hudLayout_ == HudLayout::Bottom)  ? rows - kHudBarH      : rows;
            int z = std::max(1, mapZoom_);
            // La aldea es arte de REXPaint: casillas cuadradas como en el editor
            int tileH = (village_ && !dungeon_) ? cellW : cellH;
            mapViewport_.originX = offX + cellW;
            mapViewport_.originY = offY + cellH;
            mapViewport_.cellW   = cellW * z;
            mapViewport_.cellH   = tileH * z;
            mapViewport_.viewW   = (mapCols - 2) * cellW / mapViewport_.cellW;
            mapViewport_.viewH   = (mapRows - 2) * cellH / mapViewport_.cellH;
        }
        updateCamera(GetFrameTime());

        // Combate y configuración usan una cuadrícula entera con la letra ampliada. El resto
        // sigue con fontSize para que las scanlines del CRT no cambien entre pantallas.
        int uiFontSize = fontSize, uiCellW = cellW, uiCellH = cellH;
        int uiCols = cols, uiRows = rows, uiOffX = offX, uiOffY = offY;
        GameState uiState = state_.load();
        if (uiState == GameState::Combat ||
            ((uiState == GameState::MainMenu || uiState == GameState::QuitDialog) &&
             menuPhase_ == MenuPhase::Settings)) {
            uiFontSize = largeFontSize;
            Vector2 uiGs = MeasureTextEx(getFont(uiFontSize), "M", (float)uiFontSize, 0);
            uiCellW = static_cast<int>(uiGs.x);
            uiCellH = static_cast<int>(uiGs.y);
            uiCols  = std::max(1, screenW / uiCellW - 2 * kPadX);
            uiRows  = std::max(1, screenH / uiCellH - 2 * kPadY);
            uiOffX  = (screenW - uiCols * uiCellW) / 2;
            uiOffY  = (screenH - uiRows * uiCellH) / 2;
        }

        TerminalScreen scr(uiCols, uiRows, uiCellW, uiCellH, getFont(uiFontSize),
                           getFontItalic(uiFontSize), uiFontSize,
                           getFont(largeFontSize), largeFontSize);
        scr.clear();
        render(scr);

        // Pipeline de render de dos pasos:
        // 1) Renderizar la escena completa en la RenderTexture offscreen.
        // 2) Aplicar el shader CRT sobre esa textura al presentar.
        // El overlay de zoom se dibuja sobre la textura offscreen antes de cerrarla.
        BeginTextureMode(renderTarget);
        ClearBackground(BLACK);
        scr.render(uiOffX, uiOffY);

        // Menu del título (Raylib directo)
        if (state_.load() == GameState::MainMenu && menuPhase_ == MenuPhase::Title) {
            int cy = scr.rows() / 2;
            bool hs = hasSave();
            const char* opts4[] = { "Continuar", "Nueva Partida", "Configuración", "Créditos", "Salir" };
            const char* opts3[] = { "Nueva Partida", "Configuración", "Créditos", "Salir" };
            int n = hs ? 5 : 4;
            const char** opts = hs ? opts4 : opts3;
            int baseY = offY + (cy + 3) * cellH;
            int selSize = fontSize + 2;
            Font& selFont = getFont(selSize);
            int optH = cellH + 6;

            for (int i = 0; i < n; i++) {
                int py = baseY + i * optH;
                bool sel = (i == menuSelection_);
                if (sel) {
                    bool isSalir = (i == n - 1);
                    Color c = isSalir ? Color{200, 30, 40, 255} : Color{255, 230, 60, 255};
                    Vector2 preSz = MeasureTextEx(selFont, "> ", (float)selSize, 0);
                    Vector2 fullSz = MeasureTextEx(selFont, (std::string("> ") + opts[i]).c_str(), (float)selSize, 0);
                    int px = (screenW - (int)fullSz.x) / 2;
                    DrawTextEx(selFont, "> ", {(float)px, (float)py}, (float)selSize, 0, c);
                    DrawTextEx(selFont, opts[i], {(float)(px + (int)preSz.x), (float)py}, (float)selSize, 0, c);
                } else {
                    std::string text = std::string("  ") + opts[i];
                    Vector2 sz = MeasureTextEx(font, text.c_str(), (float)fontSize, 0);
                    int px = (screenW - (int)sz.x) / 2;
                    DrawTextEx(font, text.c_str(), {(float)px, (float)py}, (float)fontSize, 0, Color{160, 160, 160, 255});
                }
            }
            int hintY = baseY + n * optH + 10;
            const char* hint = "W/S ▲▼ navegar  |  ENTER para confirmar";
            Vector2 hintSz = MeasureTextEx(font, hint, (float)fontSize, 0);
            DrawTextEx(font, hint, {(float)((screenW - (int)hintSz.x) / 2), (float)hintY}, (float)fontSize, 0, Color{160, 160, 160, 255});
        }

        GameState curState = state_.load();
        if (player_
            && (curState == GameState::Exploration || curState == GameState::Village)
            && (dungeon_ || village_)
            && villageMenu_ == VillageMenu::None) {

            int mapPixW, mapPixH;
            if (hudLayout_ == HudLayout::Sidebar) {
                mapPixW = (cols - kSidebarW - 1) * cellW;
                mapPixH = rows * cellH;
            } else {
                mapPixW = cols * cellW;
                mapPixH = (rows - kHudBarH) * cellH;
            }

            // Limpiar solo el interior del mapa, dejando el borde intacto
            DrawRectangle(offX + cellW, offY + cellH,
                          mapPixW - 2 * cellW, mapPixH - 2 * cellH, BLACK);

            int zCellW = mapViewport_.cellW;
            int zCellH = mapViewport_.cellH;
            Font zFont  = (mapZoom_ == 3) ? font3x : (mapZoom_ == 2) ? font2x : font;
            Font zFontItalic = getFontItalic(fontSize * mapZoom_);
            int  zFontH = fontSize * mapZoom_;
            int innerPixW = mapPixW - 2 * cellW;
            int innerPixH = mapPixH - 2 * cellH;
            // Una casilla extra por lado para cubrir el hueco que deja el desplazamiento subcasilla
            float camFX = std::floor(mapViewport_.camX), camFY = std::floor(mapViewport_.camY);
            Position cam{ (int)camFX, (int)camFY };
            int shiftX = (int)std::lround((mapViewport_.camX - camFX) * zCellW);
            int shiftY = (int)std::lround((mapViewport_.camY - camFY) * zCellH);
            TerminalScreen mapScr(innerPixW / zCellW + 1, innerPixH / zCellH + 1,
                                  zCellW, zCellH, zFont, zFontItalic, zFontH);
            mapScr.clear();
            mapScr.setAtlasCells(!dungeon_);

            if (dungeon_) {
                auto acc = dungeon_->lock();
                std::vector<MapEntity> zEntities;
                for (const auto& we : acc.enemies()) {
                    bool isDead = !we.alive;
                    if (we.carried) continue;
                    zEntities.push_back({we.pos, glyphForEnemy(we.type),
                        isDead ? 11 : (we.frozenTicks > 0 ? 3 : colorPairForEnemy(we.type)),
                        true, false, isDead});
                }
                for (const auto& ch : acc.chests())
                    if (!ch.opened)
                        zEntities.push_back({ch.pos, '$', 2, true});
                if (acc.lockedDoorExists() && !acc.lockedDoorOpen())
                    zEntities.push_back({acc.lockedDoorPos(), '+', 1, false});
                if (!acc.lockedDoorExists() || acc.lockedDoorOpen())
                    zEntities.push_back({acc.stairsPos(), '>', 3, true, true});
                if (acc.stairsUpExists() && (acc.lockedDoorOpen() || !acc.lockedDoorExists()))
                    zEntities.push_back({acc.stairsUpPos(), '^', 4, true, true});
                appendAimEntities(acc, zEntities);

                std::vector<Position> zTorchPos;
                for (const auto& t : acc.torches()) {
                    zEntities.push_back({t.pos, 'i', 9, true});
                    zTorchPos.push_back(t.pos);
                }

                Renderer::drawMap(mapScr, 0, 0,
                                   mapScr.cols(), mapScr.rows(),
                                   acc.map(), zEntities, zTorchPos,
                                   Renderer::colorForPlayerClass(player_->getClass()),
                                   player_->getDungeonFloor(), false, DayLight{}, cam);
            } else if (village_) {
                Renderer::drawMap(mapScr, 0, 0,
                                   mapScr.cols(), mapScr.rows(),
                                   village_->map, villageEntities(*village_),
                                   villageTorches(*village_),
                                   Renderer::colorForPlayerClass(player_->getClass()),
                                   player_->getDungeonFloor(), true, dayLight(villageHour_), cam);
            }

            BeginScissorMode(offX + cellW, offY + cellH, innerPixW, innerPixH);
            mapScr.render(offX + cellW - shiftX, offY + cellH - shiftY);
            EndScissorMode();
        }

        EndTextureMode();

    // Shake de la pala (desplaza la textura renderizada)
    float shakeX = 0, shakeY = 0;
    if (shovelDigging_ && GetTime() < shovelDigEndTime_) {
        float progress = (shovelDigEndTime_ - GetTime()) / 0.6f;
        float intensity = 3.0f * progress;
        shakeX = (float)((std::rand() % 7) - 3) * intensity / 3.0f;
        shakeY = (float)((std::rand() % 7) - 3) * intensity / 3.0f;
    } else if (shovelDigging_) {
        shovelDigging_ = false;
    }

    BeginTextureMode(renderTarget);

        // 3) Destello de explosión (bomba, trampa o impacto de hechizo)
        const MapViewport& vp = mapViewport_;
        Font& mapFont      = (mapZoom_ == 3) ? font3x : (mapZoom_ == 2) ? font2x : font;
        float mapFontSize  = (float)(fontSize * std::max(1, mapZoom_));
        if (dungeon_ && dungeon_->explosionActive && GetTime() < dungeon_->explosionEndTime) {
            float camX = vp.camX, camY = vp.camY;

            // Degradado blanco → color medio → color final, según el estilo
            float progress = (GetTime() - (dungeon_->explosionEndTime - 0.5)) / 0.5f;
            Color mid, end;
            switch (static_cast<MapFxStyle>(dungeon_->explosionStyle)) {
            case MapFxStyle::Ice:       mid = { 90, 220, 255, 255}; end = { 40,  90, 255, 255}; break;
            case MapFxStyle::Lightning: mid = {255, 240, 120, 255}; end = {255, 255, 255, 255}; break;
            case MapFxStyle::Drain:     mid = {220,  80, 255, 255}; end = { 90,   0, 140, 255}; break;
            case MapFxStyle::Impact:    mid = {190, 170, 150, 255}; end = {110,  70,  40, 255}; break;
            default:                    mid = {255, 165,   0, 255}; end = {255,   0,   0, 255}; break;
            }
            auto lerpC = [](Color a, Color b, float t) {
                return Color{ (uint8_t)(a.r + (b.r - a.r) * t), (uint8_t)(a.g + (b.g - a.g) * t),
                              (uint8_t)(a.b + (b.b - a.b) * t), 255 };
            };
            Color expColor = progress < 0.5f ? lerpC(WHITE, mid, progress * 2.0f)
                                             : lerpC(mid, end, (progress - 0.5f) * 2.0f);

            const char glyphs[] = {'*', '+', '~', '#', '^', 'X'};
            int frame = (int)(GetTime() * 20) % 6;
            int r = dungeon_->explosionRadius;
            BeginScissorMode(vp.originX, vp.originY, vp.viewW * vp.cellW, vp.viewH * vp.cellH);
            for (int dy = -r; dy <= r; dy++) {
                for (int dx = -r; dx <= r; dx++) {
                    int pixelX = (int)std::lround(vp.originX + (dungeon_->explosionX + dx - camX) * vp.cellW);
                    int pixelY = (int)std::lround(vp.originY + (dungeon_->explosionY + dy - camY) * vp.cellH);
                    // El anillo exterior es más tenue que el centro
                    Color c = expColor;
                    if (dx != 0 || dy != 0) c.a = 150;
                    DrawRectangle(pixelX, pixelY, vp.cellW, vp.cellH, c);
                    int gw = (int)MeasureTextEx(mapFont, "X", mapFontSize, 0).x;
                    DrawTextEx(mapFont, std::string(1, glyphs[(frame + dx * 3 + dy) & 3]).c_str(),
                               {(float)(pixelX + (vp.cellW - gw) / 2), (float)pixelY},
                               mapFontSize, 0, BLACK);
                }
            }
            EndScissorMode();
        } else if (dungeon_) {
            dungeon_->explosionActive = false;
        }

        // 3b) Proyectiles de hechizos: interpolados entre casillas, con halo y estela
        if (dungeon_ && !projectiles_.empty() && state_.load() == GameState::Exploration) {
            float camX = vp.camX, camY = vp.camY;
            double now = GetTime();
            BeginScissorMode(vp.originX, vp.originY, vp.viewW * vp.cellW, vp.viewH * vp.cellH);
            for (const auto& pr : projectiles_) {
                const int n = static_cast<int>(pr.path.size());
                // Punto a 'dist' casillas a lo largo de from → path[0] → … → path[n-1]
                auto pointAt = [&](float dist) {
                    dist = std::clamp(dist, 0.0f, (float)n);
                    int i = std::min((int)dist, n - 1);
                    float t = dist - i;
                    Position a = (i == 0) ? pr.from : pr.path[i - 1];
                    Position b = pr.path[i];
                    float x = a.x + (b.x - a.x) * t, y = a.y + (b.y - a.y) * t;
                    return Vector2{ vp.originX + (x - camX + 0.5f) * vp.cellW,
                                    vp.originY + (y - camY + 0.5f) * vp.cellH };
                };
                float d = (float)((now - pr.start) * pr.speed);
                for (int k = 5; k >= 1; k--) {
                    Color tc = pr.color;
                    tc.a = (uint8_t)(200 * (1.0f - k / 6.0f));
                    DrawCircleV(pointAt(d - k * 0.3f), vp.cellW * (0.35f - k * 0.04f), tc);
                }
                Vector2 head = pointAt(d);
                Color glow = pr.color;
                glow.a = 70;
                DrawCircleV(head, vp.cellW * 0.9f, glow);
                Vector2 gs2 = MeasureTextEx(mapFont, "M", mapFontSize, 0);
                DrawTextCodepoint(mapFont, pr.glyph, {head.x - gs2.x / 2, head.y - gs2.y / 2},
                                  mapFontSize, pr.color);
            }
            EndScissorMode();
        }

        // 4) Dibujar mensaje con Raylib directo (encima de todo, sin shader)
        if (dungeon_ && !dungeon_->message.empty() && GetTime() < dungeon_->messageEndTime) {
            std::string msgText = " " + dungeon_->message + " ";
            int msgPixelW = (int)MeasureTextEx(font, msgText.c_str(), (float)fontSize, 0).x;
            int msgPixelH = cellH;

            // Calcular área del mapa según layout
            int mapPixelW, mapPixelH;
            if (hudLayout_ == HudLayout::Sidebar) {
                mapPixelW = (cols - kSidebarW - 1) * cellW;
                mapPixelH = rows * cellH;
            } else {
                mapPixelW = cols * cellW;
                mapPixelH = (rows - kHudBarH) * cellH;
            }

            // Centrado horizontalmente respecto al área del mapa
            int pixelX = offX + (mapPixelW - msgPixelW) / 2;
            // 5 filas arriba del borde inferior del mapa
            int pixelY = offY + mapPixelH - (5 * cellH) - msgPixelH;

            Color yellowBg = {255, 230, 60, 255};
        DrawRectangle(pixelX, pixelY, msgPixelW, msgPixelH, yellowBg);

            Color blackFg = {0, 0, 0, 255};
            DrawTextEx(font, msgText.c_str(), {(float)pixelX, (float)pixelY}, (float)fontSize, 0, blackFg);
        }

        // Carteles de los edificios del pueblo: tenues de lejos, iluminados al
        // acercarse a la puerta
        if (village_ && state_.load() == GameState::Village && villageMenu_ == VillageMenu::None) {
            const MapViewport& vp = mapViewport_;
            Position pp = village_->map.getPlayerPos();
            float camX = vp.camX, camY = vp.camY;
            // Misma paleta que el mapa; cerca de la puerta recuperan la mitad del color
            const DayLight light = dayLight(villageHour_);
            auto shade = [&](Color c, bool near) {
                return applyDayPalette(light, c, near ? 0.5f : 0.0f);
            };
            BeginScissorMode(vp.originX, vp.originY, vp.viewW * vp.cellW, vp.viewH * vp.cellH);
            for (const VillageSign& sign : village_->signs) {
                bool near = std::max(std::abs(pp.x - sign.door.x), std::abs(pp.y - sign.door.y)) <= 4;
                std::string text = " " + sign.text + " ";
                Vector2 sz = MeasureTextEx(font, text.c_str(), (float)fontSize, 0);
                int px = (int)std::lround(vp.originX + (sign.pos.x - camX) * vp.cellW) + vp.cellW / 2 - (int)sz.x / 2;
                int py = (int)std::lround(vp.originY + (sign.pos.y - camY) * vp.cellH) + (vp.cellH - cellH) / 2;
                Color board  = shade(near ? Color{120, 82, 40, 255}  : Color{70, 48, 26, 230}, near);
                Color frame  = shade(near ? Color{220, 170, 90, 255} : Color{110, 80, 45, 230}, near);
                Color letter = shade(near ? Color{255, 236, 180, 255} : Color{170, 150, 115, 255}, near);
                DrawRectangle(px - 1, py, (int)sz.x + 2, cellH, board);
                DrawRectangleLines(px - 1, py, (int)sz.x + 2, cellH, frame);
                DrawTextEx(font, text.c_str(), {(float)px, (float)py}, (float)fontSize, 0, letter);
            }
            EndScissorMode();
        }

        // Mensaje del pueblo (Raylib directo, encima de todo)
        if (village_ && !villageMessage_.empty() && GetTime() < villageMessageEndTime_) {
            std::string msgText = " " + villageMessage_ + " ";
            int msgPixelW = (int)MeasureTextEx(font, msgText.c_str(), (float)fontSize, 0).x;
            int msgPixelH = cellH;
            int mapPixelW, mapPixelH;
            if (hudLayout_ == HudLayout::Sidebar) {
                mapPixelW = (cols - kSidebarW - 1) * cellW;
                mapPixelH = rows * cellH;
            } else {
                mapPixelW = cols * cellW;
                mapPixelH = (rows - kHudBarH) * cellH;
            }
            int pixelX = offX + (mapPixelW - msgPixelW) / 2;
            int pixelY = offY + mapPixelH - (5 * cellH) - msgPixelH;
            Color yellowBg = {255, 230, 60, 255};
            DrawRectangle(pixelX, pixelY, msgPixelW, msgPixelH, yellowBg);
            Color blackFg = {0, 0, 0, 255};
            DrawTextEx(font, msgText.c_str(), {(float)pixelX, (float)pixelY}, (float)fontSize, 0, blackFg);
        }

        // Mensaje de feedback: captura de pantalla
        if (GetTime() < screenshotMsgEndTime_)
        {
            std::string msg = " Captura guardada ";
            int msgPixelW = (int)MeasureTextEx(font, msg.c_str(), (float)fontSize, 0).x;
            int msgPixelH = cellH;
            int pixelX = (screenW - msgPixelW) / 2;
            int pixelY = screenH - cellH * 2 - msgPixelH;
            Color yellowBg = {255, 230, 60, 255};
            DrawRectangle(pixelX, pixelY, msgPixelW, msgPixelH, yellowBg);
            Color blackFg = {0, 0, 0, 255};
            DrawTextEx(font, msg.c_str(), {(float)pixelX, (float)pixelY}, (float)fontSize, 0, blackFg);
        }

        // Efecto visual de la pala: overlay marrón encima de todo
        if (shovelDigging_ && GetTime() < shovelDigEndTime_) {
            float progress = (shovelDigEndTime_ - GetTime()) / 0.6f;
            uint8_t alpha = (uint8_t)(80 * progress);
            DrawRectangle(0, 0, screenW, screenH, {139, 90, 43, alpha});
        }

        EndTextureMode();

        BeginDrawing();
        ClearBackground(BLACK);
        if (crtMode_ != CrtMode::Off) BeginShaderMode(crtShader);
        DrawTexturePro(
            renderTarget.texture,
            {0, 0, (float)rtW, -(float)rtH},
            {shakeX, shakeY, (float)screenW, (float)screenH},
            {0, 0}, 0.0f, WHITE);
        if (crtMode_ != CrtMode::Off) EndShaderMode();
        EndDrawing();
    }

    UnloadRenderTexture(renderTarget);
    UnloadShader(crtShader);
    TerminalScreen::setTileAtlas({});
    UnloadTexture(cp437Atlas);
    for (auto& [size, f] : fontCache)
        UnloadFont(f);
    Sfx::shutdown();
    CloseWindow();
}

void Game::changeZoom(int delta)
{
    int z = std::clamp(mapZoom_ + delta, 1, 3);
    if (z == mapZoom_) return;
    mapZoom_ = z;
    saveSettings();
    Sfx::play(delta > 0 ? SfxId::ZoomIn : SfxId::ZoomOut);
}

void Game::processInput()
{
    // Raylib keycode → código interno del juego
    // Los valores numéricos son los de KeyboardKey en raylib.h
    struct
    {
        int rl;
        int g;
    } mapping[] = {
        {257, '\n'},           // KEY_ENTER
        {335, '\n'},           // KEY_KP_ENTER
        {256, 27},             // KEY_ESCAPE
        {258, '\t'},           // KEY_TAB
        {259, GKEY_BACKSPACE}, // KEY_BACKSPACE
        {32, ' '},             // KEY_SPACE
        // Numeros 1-6 (fila superior)
        {49, '1'},             // KEY_ONE
        {50, '2'},             // KEY_TWO
        {51, '3'},             // KEY_THREE
        {52, '4'},             // KEY_FOUR
        {53, '5'},             // KEY_FIVE
        {54, '6'},             // KEY_SIX
        // Numpad 1-6
        {320, '1'},            // KEY_KP_1
        {321, '2'},            // KEY_KP_2
        {322, '3'},            // KEY_KP_3
        {323, '4'},            // KEY_KP_4
        {324, '5'},            // KEY_KP_5
        {325, '6'},            // KEY_KP_6
    };
    // Zoom del mapa: numpad primero (antes del loop para capturar 333/334)
    if (IsKeyPressed(334)) { changeZoom(+1); return; } // KP_ADD
    if (IsKeyPressed(333)) { changeZoom(-1); return; } // KP_SUBTRACT

    if (aiming_.load() && state_.load() == GameState::Exploration)
        inputAimMouse();

    // Detectar F12 por el archivo screenshot que crea Raylib automaticamente
    {
        char path[64];
        snprintf(path, sizeof(path), "screenshot%03i.png", screenshotCounter_);
        if (std::filesystem::exists(path))
        {
            screenshotMsgEndTime_ = GetTime() + 5.0;
            screenshotCounter_++;
        }
    }

    for (auto &m : mapping)
    {
        if (IsKeyPressed(m.rl))
        {
            dispatchInput(m.g);
            return;
        }
    }

    // Flechas en menús: equivalen a W/A/S/D. En el mapa las gestiona processHeldMovement().
    {
        GameState st = state_.load();
        bool onMap = st == GameState::Exploration
                  || (st == GameState::Village && (arrowMovement_ || villageMenu_ == VillageMenu::None));
        bool typing = st == GameState::MainMenu && menuPhase_ == MenuPhase::NameInput;
        if (!onMap && !typing) {
            static constexpr struct { int rl; int g; } kMenuArrows[] = {
                {265, 'w'}, {263, 'a'}, {264, 's'}, {262, 'd'}, // KEY_UP, KEY_LEFT, KEY_DOWN, KEY_RIGHT
            };
            for (auto &k : kMenuArrows) {
                if (IsKeyPressed(k.rl) || IsKeyPressedRepeat(k.rl)) {
                    dispatchInput(k.g);
                    return;
                }
            }
        }
    }

    if (processHeldMovement())
        return;

    // Carácter Unicode — interceptar +, - y F antes de dispatch
    GameState st = state_.load();
    // En los menús de la aldea WASD sigue navegando aunque el movimiento sea con flechas
    bool moveState = st == GameState::Exploration
                  || (st == GameState::Village && villageMenu_ == VillageMenu::None);
    int cp = GetCharPressed();
    if (cp > 0 && cp < 128) cp = std::tolower(cp);
    while (moveState && (cp == 'w' || cp == 'a' || cp == 's' || cp == 'd')) {
        cp = GetCharPressed();
        if (cp > 0 && cp < 128) cp = std::tolower(cp);
    }
    // GetKeyPressed solo registra pulsaciones nuevas: la autorrepetición del
    // sistema al mantener una tecla no debe repetir acciones de combate
    bool freshPress = GetKeyPressed() != 0;
    if (st == GameState::Combat && !freshPress
        && cp != 'w' && cp != 'a' && cp != 's' && cp != 'd')
        return;
    if (cp == '+') { changeZoom(+1); return; }
    if (cp == '-') { changeZoom(-1); return; }
    if (cp == 'f') {
        if (fullscreen_) {
            ClearWindowState(FLAG_BORDERLESS_WINDOWED_MODE);
            SetWindowSize(windowedW_, windowedH_);
            SetWindowPosition(windowedX_, windowedY_);
        } else {
            windowedW_ = GetScreenWidth();
            windowedH_ = GetScreenHeight();
            windowedX_ = GetWindowPosition().x;
            windowedY_ = GetWindowPosition().y;
            SetWindowState(FLAG_BORDERLESS_WINDOWED_MODE);
            SetWindowState(FLAG_WINDOW_MAXIMIZED);
        }
        fullscreen_ = !fullscreen_;
        saveSettings();
        return;
    }
    if (cp > 0)
        dispatchInput(cp);
}

bool Game::processHeldMovement()
{
    static constexpr double kMoveFirstRepeat = 0.18;
    static constexpr double kMoveRepeat      = 0.10;
    struct MoveKey { int rl; int g; };
    static constexpr MoveKey kWasdKeys[] = {
        {87, 'w'}, {65, 'a'}, {83, 's'}, {68, 'd'},
    };
    static constexpr MoveKey kArrowKeys[] = {
        {265, 'w'}, {263, 'a'}, {264, 's'}, {262, 'd'}, // KEY_UP, KEY_LEFT, KEY_DOWN, KEY_RIGHT
    };
    const auto& kMoveKeys = arrowMovement_ ? kArrowKeys : kWasdKeys;

    GameState st = state_.load();
    if (st != GameState::Exploration && st != GameState::Village) {
        heldMoveKey_ = 0;
        return false;
    }

    double now = GetTime();
    int key = 0;
    for (auto &k : kMoveKeys) {
        if (IsKeyPressed(k.rl)) {
            heldMoveKey_ = k.g;
            heldMoveRl_ = k.rl;
            nextMoveTime_ = now + kMoveFirstRepeat;
            key = k.g;
            break;
        }
    }

    if (!key && heldMoveKey_) {
        if (!IsKeyDown(heldMoveRl_)) {
            heldMoveKey_ = 0;
            for (auto &k : kMoveKeys) {
                if (IsKeyDown(k.rl)) {
                    heldMoveKey_ = k.g;
                    heldMoveRl_ = k.rl;
                    break;
                }
            }
        }
        if (heldMoveKey_ && now >= nextMoveTime_) {
            nextMoveTime_ = now + kMoveRepeat;
            key = heldMoveKey_;
        }
    }

    if (!key)
        return false;

    // Vaciar la cola de caracteres para que la pulsación no llegue al estado siguiente
    // (p. ej. tienda o combate) si este movimiento provoca una transición.
    while (GetCharPressed() > 0) {}
    VillageMenu menuBefore = villageMenu_;
    bool confirmBefore = villageConfirmDescend_;
    dispatchInput(key);
    // Al llegar a la escalera o a un edificio se suelta la tecla mantenida: hace
    // falta volver a pulsarla, para que la repetición no cierre la pregunta o el menú
    if (state_.load() != st || villageMenu_ != menuBefore
        || (villageConfirmDescend_ && !confirmBefore))
        heldMoveKey_ = 0;
    return true;
}

void Game::dispatchInput(int key)
{
    menuSfx(state_.load(), menuPhase_, villageMenu_ != VillageMenu::None, key);
    switch (state_)
    {
    case GameState::MainMenu:
        switch (menuPhase_)
        {
        case MenuPhase::Title:
            inputTitle(key);
            break;
        case MenuPhase::Credits:
            inputCredits(key);
            break;
        case MenuPhase::NameInput:
            inputNameInput(key);
            break;
        case MenuPhase::ClassSelect:
            inputClassSelect(key);
            break;
        case MenuPhase::HudSelect:
            inputHudSelect(key);
            break;
        case MenuPhase::Settings:
            inputSettings(key);
            break;
        }
        break;
    case GameState::Village:
        inputVillage(key);
        break;
    case GameState::Exploration:
    {
        if (aiming_.load() && dungeon_ && player_)
        {
            inputAiming(key);
            break;
        }
        // No limpiar mensaje aquí, se oculta solo tras 2 segundos
        if (key == 27)
        {
            menuSelection_ = 0;
            setState(GameState::QuitDialog);
            break;
        }
        if (!dungeon_)
            break;
        Position pos = dungeon_->lock().playerPos();

        // Use a potion
        if (key == 'p' || key == 'P')
        {
            int healed = player_->useConsumable();
            Sfx::play(healed > 0 ? SfxId::Drink : SfxId::Denied);
            if (healed > 0)
                dungeon_->message = "Usas una poción: +" + std::to_string(healed) + " HP!";
            else if (player_->countConsumables() > 0)
                dungeon_->message = "Ya tienes la vida al máximo!";
            else
                dungeon_->message = "No tienes pociones.";
            dungeon_->messageEndTime = GetTime() + 2.0;
            break;
        }

        // Use beer (Warrior) or mana potion (Mage/Ranger)
        if (key == 'r' || key == 'R')
        {
            bool used = false;
            for (const auto& item : player_->getInventory().items())
            {
                if (item.type == ItemType::Consumable && item.statBonus == 0)
                {
                    int restored = player_->getMaxMana() / 2;
                    player_->restoreMana(restored);
                    player_->getInventory().removeItem(item.name);
                    Sfx::play(player_->getClass() == PlayerClass::Warrior ? SfxId::Drink : SfxId::Mana);
                    std::string label = player_->getClass() == PlayerClass::Warrior ? "Aguante" : "MP";
                    dungeon_->message = "Bebes " + item.name + ": +" + std::to_string(restored) + " " + label + "!";
                    dungeon_->messageEndTime = GetTime() + 2.0;
                    used = true;
                    break;
                }
            }
            if (!used)
                Sfx::play(SfxId::Denied);
            if (!used)
                dungeon_->message = player_->getClass() == PlayerClass::Warrior
                    ? "No tienes cerveza." : "No tienes poción de mana.";
            dungeon_->messageEndTime = GetTime() + 2.0;
            break;
        }

        // Colocar trampa (habilidad "Trampa" del árbol)
        if (key == 't')
        {
            if (!canUseMapAbility(*player_, ArtEffect::Trampa)) {
                dungeon_->message = player_->getClass() == PlayerClass::Ranger
                    ? "Equipa Trampa con [H] para usarla en el mapa."
                    : "No sabes colocar trampas.";
            } else if (static_cast<int>(dungeon_->lock().traps().size()) >= kTrapMaxActive) {
                dungeon_->message = "Ya tienes " + std::to_string(kTrapMaxActive) + " trampas activas.";
            } else if (player_->getMana() < kTrapManaCost) {
                dungeon_->message = "Necesitas " + std::to_string(kTrapManaCost) + " MP para una trampa.";
            } else {
                beginAim(AimKind::Trap);
                break;
            }
            dungeon_->messageEndTime = GetTime() + 2.0;
            break;
        }

        // Habilidad de mapa: el Guerrero levanta y lanza cadáveres; el resto lanza hechizos
        if (key == 'q' && canThrowCorpses())
        {
            pickUpOrAimCorpse();
            break;
        }

        if (key == 'q')
        {
            auto spells = unlockedMapSpells();
            if (spells.empty()) {
                dungeon_->message = player_->getClass() == PlayerClass::Ranger
                    ? "Tu habilidad de mapa es la trampa: usa T."
                    : "Equipa un hechizo de mapa con [H] para usarlo con Q.";
                dungeon_->messageEndTime = GetTime() + 2.0;
                break;
            }
            if (std::find(spells.begin(), spells.end(), spellSelection_) == spells.end())
                spellSelection_ = spells.front();
            if (spells.size() == 1 && kMapSpells[spellSelection_].selfCast) {
                std::string err = spellTargetError(dungeon_->lock(), pos);
                if (err.empty()) {
                    castSpell(pos);
                } else {
                    dungeon_->message = err;
                    dungeon_->messageEndTime = GetTime() + 2.0;
                }
                break;
            }
            beginAim(AimKind::Spell);
            break;
        }

        // Open inventory
        if (key == 'i' || key == 'I')
        {
            inventorySelection_ = 0;
            setState(GameState::Inventory);
            break;
        }

        // Open quest log
        if (key == 'm' || key == 'M')
        {
            questLogSelection_ = 0;
            setState(GameState::QuestLog);
            break;
        }

        // Open bestiary
        if (key == 'b' || key == 'B')
        {
            bestiarySelection_ = 0;
            setState(GameState::Bestiary);
            break;
        }

        if (key == 'h' || key == 'H')
        {
            openSkills();
            break;
        }

        // Search adjacent tiles for secret walls / use bomb
        if (key == 'e' || key == 'E')
        {
            const int sdx[] = {0, 0, -1, 1};
            const int sdy[] = {-1, 1, 0, 0};
            bool found = false;
            for (int i = 0; i < 4; i++)
            {
                int ax = pos.x + sdx[i], ay = pos.y + sdy[i];
                auto acc = dungeon_->lock();
                if (acc.isSecretWall(ax, ay))
                {
                    // Try to use bomb first, if none available reveal normally
                    int bombCount = 0;
                    for (const auto& item : player_->getInventory().items())
                        if (item.type == ItemType::Bomb) bombCount += item.quantity;
                    if (bombCount > 0) {
                        acc.map().destroyTile(ax, ay);
                        player_->getInventory().removeItem("Bomba");
                        // Activar efecto visual de explosión
                        triggerExplosion({ax, ay}, 0, static_cast<int>(MapFxStyle::Fire));
                        acc.map().updateFov();
                        dungeon_->message = "BOOM! La pared se hace polvo!";
                    } else {
                        dungeon_->message = "No tienes bombas.";
                        Sfx::play(SfxId::Denied);
                        dungeon_->messageEndTime = GetTime() + 2.0;
                        return;
                    }
                    dungeon_->messageEndTime = GetTime() + 2.0;
                    found = true;
                    break;
                }
            }
            if (!found)
                dungeon_->message = "No hay nada aquí...";
            dungeon_->messageEndTime = GetTime() + 2.0;
            break;
        }

        // Movement
        int nx = pos.x, ny = pos.y;
        if (key == 'w')
            ny--;
        else if (key == 's')
            ny++;
        else if (key == 'a')
            nx--;
        else if (key == 'd')
            nx++;
        if (nx == pos.x && ny == pos.y)
            break;

        // All movement checks under a single lock to prevent AI race conditions.
        // setState(Combat) must be called AFTER releasing the lock to avoid deadlock.
        bool combatTriggered = false;
        {
            auto acc = dungeon_->lock();

            if (!acc.isWalkable(nx, ny))
                break;

            if (acc.lockedDoorExists() && !acc.lockedDoorOpen() &&
                acc.lockedDoorPos().x == nx && acc.lockedDoorPos().y == ny)
            {
                dungeon_->message = "La puerta permanece sellada. Algo en las sombras aún respira.";
                Sfx::play(SfxId::Denied);
                dungeon_->messageEndTime = GetTime() + 2.0;
                break;
            }

            int idx = 0;
            for (auto &we : acc.enemies())
            {
                if (we.alive && we.pos.x == nx && we.pos.y == ny)
                {
                    combatWorldEnemyIdx_ = idx;
                    combatTriggered = true;
                    break;
                }
                idx++;
            }
            if (!combatTriggered)
            {
                acc.setPlayerPos(nx, ny);
                acc.map().updateFov();
                Sfx::play(SfxId::Step);
            }
        }
        if (combatTriggered)
        {
            setState(GameState::Combat);
            break;
        }

        // Chest on new tile
        {
            auto acc = dungeon_->lock();
            for (auto &ch : acc.chests())
            {
                if (!ch.opened && ch.pos.x == nx && ch.pos.y == ny)
                {
                    if (ch.isMimic) {
                        ch.opened = true;
                        mimicCombat_ = true;
                        setState(GameState::Combat);
                    } else {
                        openChest(ch);
                    }
                    break;
                }
            }
        }

        // Stairs on new tile
        {
            bool descend = false;
            bool victory = false;
            {
                auto acc = dungeon_->lock();
                descend = (!acc.lockedDoorExists() || acc.lockedDoorOpen()) &&
                    acc.stairsPos().x == nx && acc.stairsPos().y == ny;
                victory = descend && player_->getDungeonFloor() >= 20;
            }
            if (descend) {
                if (victory) {
                    victory_ = true;
                    setState(GameState::GameOver);
                } else {
                    player_->descendFloor();
                    setState(GameState::Exploration);
                    dungeon_->message = "Desciendes al piso " +
                                       std::to_string(player_->getDungeonFloor()) + "...";
                    dungeon_->messageEndTime = GetTime() + 2.0;
                    saveGame();
                }
            }
        }

        // Stairs up → volver al pueblo (solo con el piso libre de monstruos)
        {
            bool goVillage = false;
            {
                auto acc = dungeon_->lock();
                goVillage = acc.stairsUpExists() &&
                    (acc.lockedDoorOpen() || !acc.lockedDoorExists()) &&
                    acc.stairsUpPos().x == nx && acc.stairsUpPos().y == ny;
            }
            if (goVillage) {
                saveGame();
                villageHour_ = advanceHour(villageHour_, incursionHours(player_->getDungeonFloor()));
                setState(GameState::Village);
                villageMessage_ = std::string("Regresas al pueblo. ") +
                                  dayPhaseName(dayLight(villageHour_).phase) + ".";
                villageMessageEndTime_ = GetTime() + 2.0;
            }
        }
        break;
    }
    case GameState::Combat:
        inputCombat(key);
        break;
    case GameState::Inventory:
        inputInventory(key);
        break;
    case GameState::QuestLog:
        inputQuestLog(key);
        break;
    case GameState::Bestiary:
        inputBestiary(key);
        break;
    case GameState::GameOver:
        if (key == '\n' || key == 27)
            setState(GameState::MainMenu);
        break;
    case GameState::Shop:
        inputShop(key);
        break;
    case GameState::QuitDialog:
        inputQuitDialog(key);
        break;
    case GameState::SkillTree:
        inputSkillTree(key);
        break;
    case GameState::Skills:
        inputSkills(key);
        break;
    }
}

void Game::inputTitle(int key)
{
    const bool hs = hasSave();
    const int n = hs ? 5 : 4;
    switch (key)
    {
    case 'w':
    case 'a':
        menuSelection_ = (menuSelection_ - 1 + n) % n;
        break;
    case 's':
    case 'd':
        menuSelection_ = (menuSelection_ + 1) % n;
        break;
    case '\n':
        if (hs)
        {
            if (menuSelection_ == 0)
            {
                loadGame();
                loadSettings();
            }
            else if (menuSelection_ == 1)
            {
                playerName_.clear();
                menuPhase_ = MenuPhase::NameInput;
            }
            else if (menuSelection_ == 2)
            {
                menuPhase_ = MenuPhase::Settings;
            }
            else if (menuSelection_ == 3)
            {
                menuPhase_ = MenuPhase::Credits;
            }
            else
            {
                quitRequested_ = true;
            }
        }
        else
        {
            if (menuSelection_ == 0)
            {
                playerName_.clear();
                menuPhase_ = MenuPhase::NameInput;
            }
            else if (menuSelection_ == 1)
            {
                menuPhase_ = MenuPhase::Settings;
            }
            else if (menuSelection_ == 2)
            {
                menuPhase_ = MenuPhase::Credits;
            }
            else
            {
                quitRequested_ = true;
            }
        }
        break;
    case 'q':
    case 'Q':
        quitRequested_ = true;
        break;
    }
}

void Game::inputCredits(int key)
{
    if (key == 27 || key == '\n')
    {
        menuSelection_ = 0;
        menuPhase_ = MenuPhase::Title;
    }
}

void Game::inputSettings(int key)
{
    static constexpr int n = 10;
    static constexpr int kModeRow = 2;
    static constexpr int kEffectsRow = 8;
    switch (key)
    {
    case 'w':
        settingsSelection_ = (settingsSelection_ - 1 + n) % n;
        break;
    case 's':
        settingsSelection_ = (settingsSelection_ + 1) % n;
        break;
    case 'a':
    case 'd':
    {
        int dir = (key == 'd') ? 1 : -1;
        if (settingsSelection_ == kModeRow) {
            crtMode_ = nextCrtMode(crtMode_, dir);
            crtProfile_ = crtProfileFor(crtMode_);
            saveSettings();
            Sfx::play(SfxId::MenuMove);
        } else if (settingsSelection_ >= 3 && settingsSelection_ <= 6) {
            float CrtProfile::* field = nullptr;
            float step = 0.05f;
            switch (settingsSelection_) {
            case 3: field = &CrtProfile::brightness; break;
            case 4: field = &CrtProfile::vignette; break;
            case 5: field = &CrtProfile::scanlines; step = 0.005f; break;
            case 6: field = &CrtProfile::curvature; break;
            }
            if (field) {
                crtProfile_.*field += dir * step;
                clampCrtProfile(crtProfile_);
                crtMode_ = CrtMode::Personalizado;
                saveSettings();
            }
            Sfx::play(SfxId::MenuMove);
        } else if (settingsSelection_ == kEffectsRow) {
            Sfx::setVolume(Sfx::volume() + dir * 10);
            saveSettings();
            Sfx::play(SfxId::MenuMove);
        } else {
            Sfx::play(SfxId::MenuMove);
            settingsSelection_ = (settingsSelection_ + dir + n) % n;
        }
        break;
    }
    case '\n':
    case ' ':
        if (settingsSelection_ == 0) {
            hudLayout_ = (hudLayout_ == HudLayout::Sidebar) ? HudLayout::Bottom : HudLayout::Sidebar;
            saveSettings();
        } else if (settingsSelection_ == 1) {
            changeZoom(mapZoom_ == 3 ? -2 : +1);
        } else if (settingsSelection_ == kModeRow) {
            crtMode_ = nextCrtMode(crtMode_, 1);
            crtProfile_ = crtProfileFor(crtMode_);
            saveSettings();
        } else if (settingsSelection_ == 7) {
            arrowMovement_ = !arrowMovement_;
            saveSettings();
        } else if (settingsSelection_ == kEffectsRow) {
            Sfx::setVolume(Sfx::volume() >= 100 ? 0 : Sfx::volume() + 10);
            saveSettings();
        } else {
            menuSelection_ = (state_.load() == GameState::QuitDialog) ? 1 : 0;
            settingsSelection_ = 0;
            menuPhase_ = MenuPhase::Title;
        }
        break;
    case 27:
        menuSelection_ = (state_.load() == GameState::QuitDialog) ? 1 : 0;
        settingsSelection_ = 0;
        menuPhase_ = MenuPhase::Title;
        break;
    }
}

void Game::inputQuitDialog(int key)
{
    if (menuPhase_ == MenuPhase::Settings) {
        inputSettings(key);
        return;
    }
    switch (key)
    {
    case 'w':
    case 'a':
        menuSelection_ = (menuSelection_ - 1 + 3) % 3;
        break;
    case 's':
    case 'd':
        menuSelection_ = (menuSelection_ + 1) % 3;
        break;
    case '\n':
        if (menuSelection_ == 0)
            setState(GameState::MainMenu);
        else if (menuSelection_ == 1)
            menuPhase_ = MenuPhase::Settings;
        else
            quitRequested_ = true;
        break;
    case 27: // ESC — cancelar
        returnToExploration();
        break;
    }
}

void Game::inputNameInput(int key)
{
    if (key == '\n')
    {
        Sfx::play(playerName_.empty() ? SfxId::Denied : SfxId::KeyEnter);
        if (!playerName_.empty())
        {
            secretEasterEgg_ = (playerName_ == "nato");
            classSelection_ = 0;
            classSelectCategory_ = 0;
            menuPhase_ = MenuPhase::ClassSelect;
        }
        return;
    }
    if (key == GKEY_BACKSPACE || key == 127 || key == 8)
    {
        if (!playerName_.empty()) {
            playerName_.pop_back();
            Sfx::play(SfxId::Key);
        }
        return;
    }
    if (key == 27)
    {
        Sfx::play(SfxId::MenuBack);
        menuPhase_ = MenuPhase::Title;
        return;
    }
    if (key >= 32 && key <= 126 && static_cast<int>(playerName_.size()) < 16) {
        playerName_ += static_cast<char>(key);
        Sfx::play(SfxId::Key);
    }
}

void Game::inputClassSelect(int key)
{
    if (secretEasterEgg_) {
        switch (key) {
        case 27:
            secretEasterEgg_ = false;
            menuPhase_ = MenuPhase::NameInput;
            return;
        case '\n':
            hudSelection_ = 0;
            menuPhase_ = MenuPhase::HudSelect;
            return;
        }
    } else {
        switch (key) {
        case 'w':
            classSelectCategory_ = (classSelectCategory_ - 1 + 3) % 3;
            break;
        case 's':
            classSelectCategory_ = (classSelectCategory_ + 1) % 3;
            break;
        case 27:
            menuPhase_ = MenuPhase::NameInput;
            break;
        case '\n':
            hudSelection_ = 0;
            menuPhase_ = MenuPhase::HudSelect;
            break;
        }
    }
}

void Game::inputHudSelect(int key)
{
    switch (key)
    {
    case 'a':
    case 'd':
        hudSelection_ = (hudSelection_ + 1) % 2;
        break;
    case 27:
        menuPhase_ = MenuPhase::ClassSelect;
        break;
    case '\n':
    {
        hudLayout_ = (hudSelection_ == 0) ? HudLayout::Sidebar : HudLayout::Bottom;
        PlayerClass cls;
        if (secretEasterEgg_) {
            cls = PlayerClass::Nato;
        } else {
            static const PlayerClass kNormal[3] = {
                PlayerClass::Warrior, PlayerClass::Mage, PlayerClass::Ranger };
            cls = kNormal[classSelectCategory_];
        }
        player_ = std::make_unique<Player>(playerName_, cls);
        // Dar 2 bombas iniciales (como 1 item con quantity=2)
        {
            Item bomba = DungeonPopulator::pickBomb(1);
            bomba.quantity = 2;
            player_->getInventory().addItem(bomba);
        }
        initBestiary();
        initQuests();
        villageHour_ = kStartHour;
        setState(GameState::Village);
        villageMessage_ = "Bienvenido a la aldea, " + playerName_ + ".";
        villageMessageEndTime_ = GetTime() + 3.0;
        break;
    }
    }
}

void Game::inputSkillTree(int key)
{
    if (!player_) return;
    int pendingTier = player_->nextPendingTier();

    const auto& tiers = getSkillTree(player_->getClass()).tiers;
    int choiceCount = (pendingTier >= 0 && pendingTier < static_cast<int>(tiers.size()))
                          ? static_cast<int>(tiers[pendingTier].choices.size()) : 0;

    switch (key) {
    case 'a':
    case 'd':
        if (choiceCount > 1)
            skillTreeChoiceCursor_ = (skillTreeChoiceCursor_ + 1) % choiceCount;
        break;
    case '\n':
        if (pendingTier >= 0 && player_->unlockSkill(pendingTier, skillTreeChoiceCursor_)) {
            const auto& choice = tiers[pendingTier].choices[skillTreeChoiceCursor_];
            showMessage("Nueva habilidad: " + choice.name + ". Equípala con [H].", 3.0);
        }
        // Volver al estado anterior
        state_.store(preSkillTreeState_);
        break;
    case 27: // ESC — cerrar sin elegir (solo si no es obligatorio)
        if (pendingTier < 0) {
            state_.store(preSkillTreeState_);
        }
        break;
    }
}

void Game::update()
{
    if (state_.load() != GameState::Exploration) {
        if (aiming_.load()) {
            aiming_.store(false);
            if (dungeon_) dungeon_->message.clear();
        }
        projectiles_.clear();
    }
    updateProjectiles();
    resolveTrapTriggers();
    updateManaRegen();
    if (state_.load() == GameState::Village) {
        villageHour_ = advanceHour(villageHour_, GetFrameTime() * 24.0f / kDayLengthSeconds);
        if (village_) updateSea(*village_, GetFrameTime());
    }
    checkQuestProgress();

    if (player_) {
        if (player_->getLevel() > lastLevel_ && lastLevel_ > 0)
            Sfx::play(SfxId::LevelUp, 0.3f);
        lastLevel_ = player_->getLevel();
    } else {
        lastLevel_ = 0;
    }

    // Abrir árbol de habilidades cuando hay un desbloqueo pendiente
    if (player_ && player_->nextPendingTier() >= 0
        && state_.load() != GameState::SkillTree
        && state_.load() != GameState::MainMenu)
    {
        preSkillTreeState_ = state_.load();
        skillTreeChoiceCursor_ = 0;
        // Determinar el tier que se va a desbloquear
        skillTreeTierCursor_ = player_->nextPendingTier();
        state_.store(GameState::SkillTree);
    }

    // Abrir puerta bloqueada cuando todos los enemigos del piso estén muertos
    if (dungeon_ && state_.load() == GameState::Exploration && dungeon_->allEnemiesDead())
    {
        dungeon_->openLockedDoor();
        dungeon_->message = "El silencio se apodera del Tenebrarium... algo cede en la oscuridad.";
        dungeon_->messageEndTime = GetTime() + 2.0;
    }
}

void Game::initBestiary()
{
    for (int i = 0; i < kBestiaryEntryCount; i++) {
        bestiary_[i].type = static_cast<EnemyType>(i);
        bestiary_[i].name = kBestiaryData[i].name;
        bestiary_[i].kills = 0;
        bestiary_[i].encountered = 0;
        bestiary_[i].firstSeenFloor = 999;
        bestiary_[i].discovered = false;
    }
}

void Game::initQuests()
{
    quests_.clear();
    if (dungeon_) {
        dungeon_->enemiesKilled = 0;
        dungeon_->chestsOpened = 0;
    }

    quests_.push_back({"primer_sangre", "Primer Sangre", "Derrota a tu primer enemigo en el Tenebrarium.", QuestStatus::InProgress, {{"Mata 1 enemigo", false}}, 50, 0});
    quests_.push_back({"cazador", "Cazador", "Los monstruos del Tenebrarium son peligrosos. Demuestra que no te amedrentan.", QuestStatus::InProgress, {{"Mata 5 enemigos", false}}, 150, 20});
    quests_.push_back({"buscador", "Buscador de Tesoros", "Las criptas están llenas de riquezas olvidadas. Encuéntralas.", QuestStatus::InProgress, {{"Abre 3 cofres", false}}, 100, 30});
    quests_.push_back({"descenso", "Descenso a las Profundidades", "Las criaturas más peligrosas habitan los pisos inferiores.", QuestStatus::InProgress, {{"Llega al piso 2", false}, {"Llega al piso 3", false}}, 200, 50});
}

void Game::checkQuestProgress()
{
    if (!player_ || !dungeon_)
        return;
    int floor = player_->getDungeonFloor();

    for (auto &q : quests_)
    {
        if (q.status == QuestStatus::Completed || q.status == QuestStatus::Failed)
            continue;
        if (q.id == "primer_sangre")
        {
            q.objectives[0].completed = (dungeon_->enemiesKilled >= 1);
        }
        else if (q.id == "cazador")
        {
            q.objectives[0].completed = (dungeon_->enemiesKilled >= 5);
        }
        else if (q.id == "buscador")
        {
            q.objectives[0].completed = (dungeon_->chestsOpened >= 3);
        }
        else if (q.id == "descenso")
        {
            q.objectives[0].completed = (floor >= 2);
            q.objectives[1].completed = (floor >= 3);
        }
        if (q.allObjectivesComplete() && q.status == QuestStatus::InProgress)
        {
            q.status = QuestStatus::Completed;
            player_->gainXp(q.xpReward);
            player_->addCoins(q.goldReward);
            dungeon_->message = "Misión completada: " + q.title + "!";
            Sfx::play(SfxId::Quest);
            dungeon_->messageEndTime = GetTime() + 2.0;
        }
    }
}

void Game::render(TerminalScreen &scr)
{
    switch (state_)
    {
    case GameState::MainMenu:
        switch (menuPhase_)
        {
        case MenuPhase::Title:
            Renderer::drawTitle(scr);
            break;
        case MenuPhase::Credits:
            Renderer::drawCredits(scr);
            break;
        case MenuPhase::NameInput:
            Renderer::drawNameInput(scr, playerName_,
                                    std::fmod(GetTime(), 0.8) < 0.4);
            break;
        case MenuPhase::ClassSelect:
            Renderer::drawClassSelect(scr, classSelectCategory_,
                                      secretEasterEgg_);
            break;
        case MenuPhase::HudSelect:
            Renderer::drawHudSelect(scr, hudSelection_);
            break;
        case MenuPhase::Settings:
            Renderer::drawSettings(scr, settingsSelection_, hudLayout_, mapZoom_, crtMode_,
                                   crtProfile_, arrowMovement_, Sfx::volume());
            break;
        }
        break;
    case GameState::Exploration:
        if (dungeon_ && player_)
        {
            std::vector<MapEntity> entities;
            {
                auto acc = dungeon_->lock();
                for (const auto &we : acc.enemies()) {
                    bool isDead = !we.alive;
                    if (we.carried) continue;
                    entities.push_back({we.pos, glyphForEnemy(we.type),
                        isDead ? 11 : (we.frozenTicks > 0 ? 3 : colorPairForEnemy(we.type)),
                        true, false, isDead});
                }
                for (const auto &ch : acc.chests())
                    if (!ch.opened)
                        entities.push_back({ch.pos, '$', 2, true});
                if (acc.lockedDoorExists() && !acc.lockedDoorOpen())
                    entities.push_back({acc.lockedDoorPos(), '+', 1, false});
                if (!acc.lockedDoorExists() || acc.lockedDoorOpen())
                    entities.push_back({acc.stairsPos(), '>', 3, true, true});
                if (acc.stairsUpExists() && (acc.lockedDoorOpen() || !acc.lockedDoorExists()))
                    entities.push_back({acc.stairsUpPos(), '^', 4, true, true});
                appendAimEntities(acc, entities);

                std::vector<Position> torchPos;
                for (const auto& t : acc.torches()) {
                    entities.push_back({t.pos, 'i', 9, true});
                    torchPos.push_back(t.pos);
                }

                Renderer::drawExploration(scr, acc.map(), *player_, hudLayout_,
                                           entities, torchPos, "", mapZoom_, scrollTick_,
                                           false, DayLight{}, arrowMovement_);
                scrollTick_++;
             }
         }
        break;
    case GameState::Village:
        if (village_ && player_)
        {
            if (villageMenu_ != VillageMenu::None) {
                Renderer::drawVillageMenu(scr, villageMenu_, villageSelection_,
                                          *player_, player_->getIncursions(), trainingTab_,
                                          forgeHelp_);
            } else {
                Renderer::drawExploration(scr, village_->map, *player_, hudLayout_,
                                          villageEntities(*village_), villageTorches(*village_),
                                          "", mapZoom_, scrollTick_, true, dayLight(villageHour_),
                                          arrowMovement_);
            }
        }
        break;
    case GameState::Combat:
        if (combat_ && player_ && dungeon_)
        {
            bool boss = false;
            if (!combatEnemyIndices_.empty()) {
                auto acc = dungeon_->lock();
                for (int idx : combatEnemyIndices_) {
                    if (idx < static_cast<int>(acc.enemies().size())
                        && acc.enemies()[idx].isBoss) {
                        boss = true;
                        break;
                    }
                }
            }
            int flashIdx = (GetTime() < combatFlashEndTime_) ? combatFlashIdx_ : -1;
            Renderer::drawCombat(scr, *combat_, *player_,
                                 combatShowingArts_, combatArtSelection_, boss, flashIdx,
                                 combatActionSelection_);
        }
        break;
    case GameState::Shop:
        if (player_)
            Renderer::drawShop(scr, shopStock_, shopSelection_,
                               *player_, dungeon_ ? dungeon_->message : villageMessage_,
                               shopSellMode_, shopSellSelection_, shopQuantity_);
        break;
    case GameState::Inventory:
        if (player_)
            Renderer::drawInventory(scr, *player_, inventorySelection_);
        break;
    case GameState::QuestLog:
        Renderer::drawQuestLog(scr, quests_, questLogSelection_);
        break;
    case GameState::Bestiary:
        Renderer::drawBestiary(scr, bestiary_, bestiarySelection_);
        break;
    case GameState::GameOver:
        Renderer::drawGameOver(scr, victory_);
        break;
    case GameState::QuitDialog:
        if (menuPhase_ == MenuPhase::Settings)
            Renderer::drawSettings(scr, settingsSelection_, hudLayout_, mapZoom_, crtMode_,
                                   crtProfile_, arrowMovement_, Sfx::volume());
        else
            Renderer::drawQuitDialog(scr, menuSelection_);
        break;
    case GameState::SkillTree:
        if (player_)
            Renderer::drawSkillTree(scr, *player_,
                                    skillTreeTierCursor_, skillTreeChoiceCursor_);
        break;
    case GameState::Skills:
        if (player_)
            Renderer::drawSkills(scr, *player_, skillsSelection_);
        break;
    }
}

// ─── helpers ─────────────────────────────────────────────────────────────────

static int glyphForEnemy(EnemyType t)
{
    switch (t)
    {
    case EnemyType::Goblin:   return 'g';
    case EnemyType::Skeleton: return 's';
    case EnemyType::Orc:      return 'o';
    case EnemyType::Spider:   return 'a';
    case EnemyType::Vampire:  return 'V';
    case EnemyType::Zombie:   return 'z';
    case EnemyType::Demon:    return 'd';
    case EnemyType::Shadow:   return 'S';
    case EnemyType::Mimic:    return 'M';
    case EnemyType::Slime:    return 0x25CF; // ●
    }
    return '?';
}

static int colorPairForEnemy(EnemyType t)
{
    switch (t)
    {
    case EnemyType::Goblin:   return 10; // COL_DK_GREEN
    case EnemyType::Skeleton: return  7; // COL_GRAY
    case EnemyType::Orc:      return  9; // COL_ORANGE
    case EnemyType::Spider:   return  8; // COL_MAGENTA
    case EnemyType::Vampire:  return  6; // COL_RED
    case EnemyType::Zombie:   return 10; // COL_DK_GREEN
    case EnemyType::Demon:    return  6; // COL_RED
    case EnemyType::Shadow:   return 11; // COL_DK_GRAY
    case EnemyType::Mimic:    return 9; // COL_ORANGE
    case EnemyType::Slime:    return 10; // COL_DK_GREEN
    }
    return 6; // COL_RED fallback
}

// ─── AI movement ─────────────────────────────────────────────────────────────

void Game::aiLoop() { EnemyAI::run(*this); }

// ─── state transitions ────────────────────────────────────────────────────────

// setState() es el único lugar donde se crean/destruyen el mapa, los enemigos
// y el sistema de combate. Centralizar aquí evita estados inconsistentes.
// NOTA: returnToExploration() NO pasa por aquí — vuelve al mapa existente.
void Game::setState(GameState newState)
{
    aiming_.store(false);
    projectiles_.clear();
    if (newState == GameState::MainMenu)
    {
        // Guardar antes de limpiar (permitir continuar después)
        // No guardar si venimos de GameOver (muerte/victoria) — ya se borró el save
        if (state_.load() != GameState::GameOver && player_ && (dungeon_ || village_))
            saveGame();
        pendingCombatEnemy_.store(-1);
        victory_ = false;
        menuPhase_ = MenuPhase::Title;
        menuSelection_ = 0;
        secretEasterEgg_ = false;
        classSelection_ = 0;
        classSelectCategory_ = 0;
        hudSelection_ = 0;
        playerName_.clear();
        player_.reset();
        std::atomic_store(&dungeon_, std::shared_ptr<Dungeon>{});
        village_.reset();
        combat_.reset();
    }

    if (newState == GameState::Village && state_.load() == GameState::Exploration)
        Sfx::play(SfxId::Stairs);
    if (newState == GameState::Village)
    {
        // Pueblo hub: no hay mazmorra ni IA activa mientras estás aquí.
        pendingCombatEnemy_.store(-1);
        mimicCombat_ = false;
        combat_.reset();
        std::atomic_store(&dungeon_, std::shared_ptr<Dungeon>{});
        villageMenu_ = VillageMenu::None;
        villageConfirmDescend_ = false;
        villageMessage_.clear();
        villageMessageEndTime_ = 0.0;
        village_ = std::make_unique<VillageLayout>(buildVillage());
        if (player_)
            village_->map.setPlayerPos(village_->spawn.x, village_->spawn.y);
    }

    if (newState == GameState::Exploration)
    {
        pendingCombatEnemy_.store(-1);
        mimicCombat_ = false;
        combat_.reset();
        shopStock_.clear();  // el stock del pueblo se regenera al empezar una incursión

        int floor = player_ ? player_->getDungeonFloor() : 1;
        PlayerClass cls = player_ ? player_->getClass() : PlayerClass::Warrior;
        int inc = player_ ? player_->getIncursions() : 0;

        // El hilo de IA lee dungeon_ a la vez: se cambia de forma atómica
        auto next = std::make_shared<Dungeon>();
        next->generate(floor, cls, inc);
        std::atomic_store(&dungeon_, next);
        Sfx::play(SfxId::Stairs);
    }

    if (newState == GameState::Combat && player_ && dungeon_)
    {
        combatShowingArts_ = false;
        combatArtSelection_ = 0;
        combatActionSelection_ = 0;

        // Instanciar el Enemy de combate a partir del WorldEnemy del mundo.
        // Si combatWorldEnemyIdx_ == -1 (caso raro/debug) se usan dos enemigos por defecto.
        std::vector<std::unique_ptr<Enemy>> enemies;
        int fl = player_ ? player_->getDungeonFloor() : 1;
        int inc = player_ ? player_->getIncursions() : 1;
        if (mimicCombat_) {
            enemies.push_back(DungeonPopulator::makeEnemy(EnemyType::Mimic, fl, inc));
            mimicCombat_ = false;
        } else if (combatWorldEnemyIdx_ >= 0)
        {
            auto acc = dungeon_->lock();
            auto& worldEnemies = acc.enemies();
            if (combatWorldEnemyIdx_ < static_cast<int>(worldEnemies.size())) {
                int cx = worldEnemies[combatWorldEnemyIdx_].pos.x;
                int cy = worldEnemies[combatWorldEnemyIdx_].pos.y;

                combatEnemyIndices_.clear();
                for (int i = 0; i < static_cast<int>(worldEnemies.size())
                     && static_cast<int>(combatEnemyIndices_.size()) < 5; i++)
                {
                    if (!worldEnemies[i].alive) continue;
                    if (std::abs(worldEnemies[i].pos.x - cx) <= 2
                        && std::abs(worldEnemies[i].pos.y - cy) <= 2)
                        combatEnemyIndices_.push_back(i);
                }

                for (int idx : combatEnemyIndices_) {
                    bool boss = worldEnemies[idx].isBoss;
                    auto e = DungeonPopulator::makeEnemy(worldEnemies[idx].type, fl, inc, boss);
                    if (worldEnemies[idx].remainingHp > 0)
                        e->takeDamageRaw(e->getMaxHp() - worldEnemies[idx].remainingHp);
                    if (!boss && e->getType() == EnemyType::Spider && (std::rand() % 100) < 1)
                        e->setName("Ariatña");
                    enemies.push_back(std::move(e));
                }
            }
        }
        else
        {
            enemies.push_back(DungeonPopulator::makeEnemy(EnemyType::Goblin, fl, inc));
            enemies.push_back(DungeonPopulator::makeEnemy(EnemyType::Skeleton, fl, inc));
        }
        combat_ = std::make_unique<CombatSystem>(*player_, std::move(enemies));
        Sfx::play(SfxId::CombatStart);

        // Bestiary: marcar enemigos como encontrados
        for (const auto& e : combat_->getEnemies()) {
            int idx = static_cast<int>(e->getType());
            if (idx >= 0 && idx < kBestiaryEntryCount) {
                auto& be = bestiary_[idx];
                if (!be.discovered) {
                    be.discovered = true;
                    be.firstSeenFloor = player_->getDungeonFloor();
                }
                be.encountered++;
            }
        }
    }

    if (newState == GameState::GameOver)
        GameSerializer::deleteSave();

    state_.store(newState);
}

void Game::openChest(WorldChest& chest)
{
    chest.opened = true;
    if (!dungeon_) return;
    dungeon_->chestsOpened++;
    Sfx::play(chest.loot == ChestLoot::Coins ? SfxId::Coin : SfxId::Chest);

    switch (chest.loot)
    {
    case ChestLoot::Coins:
        player_->addCoins(chest.coins);
        dungeon_->message = "Cofre: +" + std::to_string(chest.coins) + " monedas de oro!";
        dungeon_->messageEndTime = GetTime() + 2.0;
        break;
    case ChestLoot::Item:
        if (chest.item.type == ItemType::Consumable)
        {
            player_->pickupItem(chest.item);
            dungeon_->message = "Cofre: encontraste " + chest.item.name + "!";
        }
        else
        {
            player_->pickupItem(chest.item);
            dungeon_->message = "Cofre: encontraste " + chest.item.name +
                " [" + tierName(chest.item.tier) + "]!  (+" +
                std::to_string(chest.item.statBonus) +
                (chest.item.type == ItemType::Weapon ? " ATK" : " DEF") + ")";
        }
        dungeon_->messageEndTime = GetTime() + 2.0;
        break;
    }
}


void Game::returnToExploration()
{
    // Vuelve al mapa sin regenerar, limpiando el estado de combate.
    // Si no hay mazmorra activa (estamos en el pueblo) se regresa al pueblo.
    combat_.reset();
    combatWorldEnemyIdx_ = -1;
    combatEnemyIndices_.clear();
    if (dungeon_) dungeon_->message.clear();
    state_.store(dungeon_ ? GameState::Exploration : GameState::Village);
}

void Game::inputInventory(int key)
{
    if (!player_)
        return;
    const int bagSize = static_cast<int>(player_->getInventory().items().size());
    const int equippedCount =
        (player_->getEquippedWeapon() ? 1 : 0) +
        (player_->getEquippedArmor()  ? 1 : 0);
    const int total = bagSize + equippedCount;

    auto clampSelection = [&]() {
        int newBag = static_cast<int>(player_->getInventory().items().size());
        int newEq  = (player_->getEquippedWeapon() ? 1 : 0) +
                     (player_->getEquippedArmor()  ? 1 : 0);
        int newTotal = newBag + newEq;
        if (newTotal <= 0) inventorySelection_ = 0;
        else if (inventorySelection_ >= newTotal) inventorySelection_ = newTotal - 1;
        else if (inventorySelection_ < 0) inventorySelection_ = 0;
    };

    switch (key)
    {
    case 'w':
    case 's':
        if (total > 0) navV(key, inventorySelection_, total);
        break;
    case 'e':
    case 'E':
    case '\n':
    {
        if (inventorySelection_ >= 0 && inventorySelection_ < bagSize)
        {
            player_->equipItem(inventorySelection_);
            Sfx::play(SfxId::Equip);
            clampSelection();
        }
        else if (inventorySelection_ >= bagSize && inventorySelection_ < total)
        {
            int eqIdx = inventorySelection_ - bagSize;
            if (player_->getEquippedWeapon() && eqIdx == 0)
                player_->unequipWeapon();
            else
                player_->unequipArmor();
            Sfx::play(SfxId::Equip);
            clampSelection();
        }
        break;
    }
    case 'u':
    case 'U':
    {
        int bagIdx = inventorySelection_;
        if (bagIdx >= 0 && bagIdx < bagSize)
        {
            auto& items = player_->getInventory().items();
            const auto& item = items[bagIdx];
            if (item.type == ItemType::Consumable && item.statBonus > 0)
            {
                int healed = std::min(item.statBonus, player_->getMaxHp() - player_->getHp());
                if (healed > 0) {
                    std::string itemName = item.name;
                    player_->heal(healed);
                    player_->getInventory().removeItem(itemName);
                    Sfx::play(SfxId::Drink);
                    if (dungeon_) {
                        dungeon_->message = "Usas " + itemName + ": +" + std::to_string(healed) + " HP!";
                        dungeon_->messageEndTime = GetTime() + 2.0;
                    }
                }
            }
            if (bagIdx < bagSize && player_->getInventory().items()[bagIdx].name == "Pala")
            {
                useShovel();
                return;
            }
        }
        break;
    }
    case 27:
    case 'q':
    case 'Q':
        state_.store(dungeon_ ? GameState::Exploration : GameState::Village, std::memory_order_release);
        break;
    }
}

void Game::inputQuestLog(int key)
{
    int n = static_cast<int>(quests_.size());
    switch (key)
    {
    case 'w':
    case 's':
        if (n > 0) navV(key, questLogSelection_, n);
        break;
    case 27:
    case 'q':
    case 'Q':
        state_ = dungeon_ ? GameState::Exploration : GameState::Village;
        break;
    }
}

void Game::inputBestiary(int key)
{
    switch (key)
    {
    case 'w':
    case 's':
        navV(key, bestiarySelection_, kBestiaryEntryCount);
        break;
    case 27:
    case 'q':
    case 'Q':
        state_ = dungeon_ ? GameState::Exploration : GameState::Village;
        break;
    }
}

void Game::openSkills()
{
    preSkillsState_  = state_.load();
    skillsSelection_ = 0;
    setState(GameState::Skills);
}

void Game::inputSkills(int key)
{
    if (!player_) return;
    auto known = player_->getKnownArts();
    int n = static_cast<int>(known.size());
    switch (key)
    {
    case 'w':
    case 's':
        navV(key, skillsSelection_, n);
        break;
    case '1': case '2': case '3':
        if (skillsSelection_ >= 0 && skillsSelection_ < n)
            player_->equipArt(key - '1', known[skillsSelection_].effect);
        break;
    case 27:
    case 'q':
    case 'Q':
    case 'h':
    case 'H':
        state_ = preSkillsState_;
        break;
    }
}

void Game::inputVillage(int key)
{
    if (!player_ || !village_) return;

    const int inc = player_->getIncursions();

    // Confirmación de la escalera: ENTER desciende; cualquier otra tecla cancela
    // y, si es de movimiento, se procesa con normalidad más abajo.
    if (villageConfirmDescend_) {
        villageConfirmDescend_ = false;
        villageMessage_.clear();
        if (key == '\n') {
            player_->beginIncursion();
            setState(GameState::Exploration);
            dungeon_->message = "Incursión " + std::to_string(player_->getIncursions()) +
                                ": desciendes al Tenebrarium...";
            dungeon_->messageEndTime = GetTime() + 2.0;
            saveGame();
            return;
        }
        if (key == 27 || key == 'n' || key == 'q') return;
    }

    // Submenú de forja: mejorar arma/armadura equipada
    if (villageMenu_ == VillageMenu::Forge)
    {
        switch (key)
        {
        case 'w':
        case 's':
            navV(key, villageSelection_, 2);
            break;
        case 'h':
            forgeHelp_ = !forgeHelp_;
            Sfx::play(SfxId::MenuMove);
            break;
        case '\n':
        {
            const bool weaponSlot = (villageSelection_ == 0);
            const auto& opt = weaponSlot ? player_->getEquippedWeapon()
                                         : player_->getEquippedArmor();
            if (!opt) {
                showMessage(weaponSlot ? "No tienes arma equipada."
                                       : "No tienes armadura equipada.");
                break;
            }
            if (!canForge(*opt)) {
                showMessage("Ya no se puede forjar más.");
                break;
            }
            int cost = forgeCost(*opt, inc);
            if (player_->getCoins() < cost) {
                showMessage("No tienes suficiente oro para forjar.");
                break;
            }
            const int step = forgeStep(opt->tier);
            bool ok = weaponSlot ? player_->upgradeEquippedWeapon()
                                 : player_->upgradeEquippedArmor();
            if (ok) {
                player_->addCoins(-cost);
                showMessage("Forjas: +" + std::to_string(step) + (weaponSlot ? " ATK!" : " DEF!"));
            }
            break;
        }
        case 27:
        case 'q':
        case 'Q':
            villageMenu_ = VillageMenu::None;
            break;
        }
        return;
    }

    // Submenú de entrenamiento: gastar oro en mejoras permanentes
    if (villageMenu_ == VillageMenu::Training)
    {
        auto known = player_->getKnownArts();
        int rowCount = trainingTab_ == 0 ? kTrainingOptions : static_cast<int>(known.size());
        switch (key)
        {
        case 'w':
        case 's':
            navV(key, villageSelection_, rowCount);
            break;
        case 'a':
        case 'd':
            trainingTab_ = 1 - trainingTab_;
            villageSelection_ = 0;
            break;
        case '\n':
            if (trainingTab_ == 1) {
                if (villageSelection_ >= rowCount) break;
                const Art& art = known[villageSelection_];
                int next = art.rank + 1;
                if (art.rank >= kMaxArtRank) {
                    showMessage(art.name + " ya está al máximo.");
                } else if (player_->getLevel() < artRankRequiredLevel(next)) {
                    showMessage("Necesitas nivel " + std::to_string(artRankRequiredLevel(next))
                                + " para el rango " + artRankRoman(next) + ".");
                } else if (player_->getCoins() < artRankCost(next, inc)) {
                    showMessage("No tienes suficiente oro para entrenar.");
                } else {
                    player_->addCoins(-artRankCost(next, inc));
                    player_->upgradeArt(art.effect);
                    showMessage("Entrenas: " + art.name + " sube a rango " + artRankRoman(next) + "!");
                }
                break;
            }
        {
            int sel = villageSelection_;
            int cost = trainingCost(sel, inc);
            if (player_->getCoins() < cost) {
                showMessage("No tienes suficiente oro para entrenar.");
                break;
            }
            player_->addCoins(-cost);
            switch (sel) {
            case 0: player_->trainHealth(10); showMessage("Entrenas: +10 de vida maxima!"); break;
            case 1: player_->trainAttack(2);  showMessage("Entrenas: +2 de ataque!");       break;
            case 2: player_->trainDefense(1); showMessage("Entrenas: +1 de defensa!");      break;
            case 3: player_->trainMana(5);    showMessage("Entrenas: +5 de mana maximo!");  break;
            }
            break;
        }
        case 27:
        case 'q':
        case 'Q':
            villageMenu_ = VillageMenu::None;
            break;
        }
        return;
    }

    // Caminando por el pueblo
    if (key == 27) {
        menuSelection_ = 0;
        setState(GameState::QuitDialog);
        return;
    }
    if (key == 'i' || key == 'I') { inventorySelection_ = 0; setState(GameState::Inventory); return; }
    if (key == 'm' || key == 'M') { questLogSelection_ = 0;  setState(GameState::QuestLog);  return; }
    if (key == 'b' || key == 'B') { bestiarySelection_ = 0;  setState(GameState::Bestiary);  return; }
    if (key == 'h' || key == 'H') { openSkills(); return; }

    if (key == 'p' || key == 'P') {
        int healed = player_->useConsumable();
        Sfx::play(healed > 0 ? SfxId::Drink : SfxId::Denied);
        if (healed > 0)               showMessage("Usas una poción: +" + std::to_string(healed) + " HP!");
        else if (player_->countConsumables() > 0) showMessage("Ya tienes la vida al máximo!");
        else                          showMessage("No tienes pociones.");
        return;
    }
    if (key == 'r' || key == 'R') {
        bool used = false;
        for (const auto& item : player_->getInventory().items()) {
            if (item.type == ItemType::Consumable && item.statBonus == 0) {
                int restored = player_->getMaxMana() / 2;
                player_->restoreMana(restored);
                player_->getInventory().removeItem(item.name);
                Sfx::play(player_->getClass() == PlayerClass::Warrior ? SfxId::Drink : SfxId::Mana);
                std::string label = player_->getClass() == PlayerClass::Warrior ? "Aguante" : "MP";
                showMessage("Bebes " + item.name + ": +" + std::to_string(restored) + " " + label + "!");
                used = true;
                break;
            }
        }
        if (!used)
            Sfx::play(SfxId::Denied);
        if (!used)
            showMessage(player_->getClass() == PlayerClass::Warrior
                ? "No tienes cerveza." : "No tienes poción de mana.");
        return;
    }

    // Movimiento
    Position pos = village_->map.getPlayerPos();
    int nx = pos.x, ny = pos.y;
    if      (key == 'w') ny--;
    else if (key == 's') ny++;
    else if (key == 'a') nx--;
    else if (key == 'd') nx++;
    else return;

    if (!village_->map.isWalkable(nx, ny)) return;
    village_->map.setPlayerPos(nx, ny);
    Sfx::play(SfxId::Step);

    if (nx == village_->shop.x && ny == village_->shop.y) {
        generateShopStock();
        shopSelection_ = 0;
        shopQuantity_ = 1;
        shopSellMode_ = false;
        setState(GameState::Shop);
        return;
    }
    if (nx == village_->forge.x && ny == village_->forge.y) {
        villageSelection_ = player_->getEquippedWeapon() ? 0
                          : (player_->getEquippedArmor() ? 1 : 0);
        villageMenu_ = VillageMenu::Forge;
        return;
    }
    if (nx == village_->training.x && ny == village_->training.y) {
        villageSelection_ = 0;
        trainingTab_ = 0;
        villageMenu_ = VillageMenu::Training;
        return;
    }
    if (nx == village_->stairsDown.x && ny == village_->stairsDown.y) {
        villageConfirmDescend_ = true;
        villageMessage_ = "¿Descender al Tenebrarium?  [ENTER] Sí   [ESC] No";
        villageMessageEndTime_ = std::numeric_limits<double>::infinity();
        return;
    }
}

void Game::inputShop(int key)
{
    int n = static_cast<int>(shopStock_.size());
    if (n == 0)
    {
        state_ = dungeon_ ? GameState::Exploration : GameState::Village;
        return;
    }

    if (shopSellMode_)
    {
        switch (key)
        {
        case 'w':
        case 's':
        {
            auto& inv = player_->getInventory().items();
            int dir = (key == 'w') ? -1 : 1;
            int cur = shopSellSelection_;
            int steps = 0;
            while (steps < static_cast<int>(inv.size()))
            {
                cur += dir;
                if (cur < 0) cur = static_cast<int>(inv.size()) - 1;
                if (cur >= static_cast<int>(inv.size())) cur = 0;
                if (inv[cur].type == ItemType::Weapon || inv[cur].type == ItemType::Armor)
                {
                    shopSellSelection_ = cur;
                    break;
                }
                steps++;
            }
            break;
        }
        case '\n':
        {
            auto& inv = player_->getInventory().items();
            int idx = shopSellSelection_;
            if (idx >= 0 && idx < static_cast<int>(inv.size()))
            {
                auto& item = inv[idx];
                if (item.type == ItemType::Weapon || item.type == ItemType::Armor)
                {
                    int sellPrice = item.value / 2;
                    std::string itemName = item.name;
                    player_->addCoins(sellPrice);
                    player_->getInventory().removeItem(itemName);
                    Sfx::play(SfxId::Coin);
                    showMessage("Vendiste " + itemName + " por " +
                                std::to_string(sellPrice) + " monedas!");
                    if (shopSellSelection_ >= static_cast<int>(inv.size()))
                        shopSellSelection_ = std::max(0, static_cast<int>(inv.size()) - 1);
                }
            }
            break;
        }
        case 'v':
        case 'V':
            shopSellMode_ = false;
            break;
        case 27:
        case 'q':
        case 'Q':
            shopSellMode_ = false;
            state_ = dungeon_ ? GameState::Exploration : GameState::Village;
            break;
        }
        return;
    }

    switch (key)
    {
    case 'w':
    case 's':
        navV(key, shopSelection_, n);
        shopQuantity_ = 1;
        break;
    case 'a':
    case 'd':
    {
        const auto &s = shopStock_[shopSelection_];
        // Tope: lo que queda en la tienda y lo que alcanza el oro (al menos 1)
        int affordable = s.price > 0 ? player_->getCoins() / s.price : s.item.quantity;
        int maxQty = std::max(1, std::min(s.item.quantity, affordable));
        shopQuantity_ += (key == 'd') ? 1 : -1;
        if (shopQuantity_ < 1) shopQuantity_ = maxQty;
        if (shopQuantity_ > maxQty) shopQuantity_ = 1;
        break;
    }
    case '\n':
    {
        auto &s = shopStock_[shopSelection_];
        if (s.sold)
        {
            showMessage("Ya vendido.");
            Sfx::play(SfxId::Denied);
            break;
        }
        int qty = std::clamp(shopQuantity_, 1, std::max(1, s.item.quantity));
        int cost = s.price * qty;
        if (player_->getCoins() < cost)
        {
            showMessage("No tienes suficiente oro.");
            Sfx::play(SfxId::Denied);
            break;
        }
        Item bought = s.item;
        bought.quantity = qty;
        bool added = (s.item.type == ItemType::Consumable || s.item.type == ItemType::Bomb)
                         ? player_->getInventory().addItem(bought)
                         : player_->pickupItem(bought);
        if (!added)
        {
            showMessage("Inventario lleno.");
            Sfx::play(SfxId::Denied);
            break;
        }
        player_->addCoins(-cost);
        s.item.quantity -= qty;
        if (s.item.quantity <= 0)
            s.sold = true;
        shopQuantity_ = 1;
        Sfx::play(SfxId::Buy);
        showMessage("Compraste: " + (qty > 1 ? std::to_string(qty) + "x " : "") + s.item.name + "!");
        break;
    }
    case 'v':
    case 'V':
        shopSellMode_ = true;
        shopSellSelection_ = 0;
        // Ajustar al primer item vendible
        {
            auto& inv = player_->getInventory().items();
            for (int i = 0; i < static_cast<int>(inv.size()); i++)
            {
                if (inv[i].type == ItemType::Weapon || inv[i].type == ItemType::Armor)
                {
                    shopSellSelection_ = i;
                    break;
                }
            }
        }
        break;
    case 27:
    case 'q':
    case 'Q':
        state_ = dungeon_ ? GameState::Exploration : GameState::Village;
        break;
    }
}

void Game::generateShopStock()
{
    // Stock lazy: se genera la primera vez que se entra a la tienda del pueblo.
    // shopStock_.clear() se llama en setState(Exploration) al empezar una incursión.
    if (!shopStock_.empty())
        return;
    PlayerClass cls = player_->getClass();
    int tier = std::max(1, player_->getIncursions());
    Item p1 = DungeonPopulator::pickPotion(tier);
    Item p2 = DungeonPopulator::pickPotion(tier);
    shopStock_.push_back({p1, p1.value, false});
    shopStock_.push_back({p2, p2.value, false});
    if (cls == PlayerClass::Warrior) {
        Item beer = DungeonPopulator::pickBeer();
        beer.quantity = kShopBulkStock;
        shopStock_.push_back({beer, 2, false});
    } else {
        Item manaPot = DungeonPopulator::pickManaPotion();
        manaPot.quantity = kShopBulkStock;
        shopStock_.push_back({manaPot, 3, false});
    }
    Item bomb = DungeonPopulator::pickBomb(tier);
    bomb.quantity = kShopBulkStock;
    shopStock_.push_back({bomb, std::max(1, bomb.value / 3), false});
    Item shovel = DungeonPopulator::pickShovel(tier);
    shopStock_.push_back({shovel, shovel.value, false});
    // La tienda vende comunes y raros; de vez en cuando, un épico
    int shopMaxTier = (std::rand() % 10 == 0) ? 3 : 2;
    Item w = DungeonPopulator::pickWeapon(cls, tier, 1, shopMaxTier);
    shopStock_.push_back({w, w.value + tier * 5, false});
    Item a = DungeonPopulator::pickArmor(cls, tier, 1, shopMaxTier);
    shopStock_.push_back({a, a.value + tier * 5, false});
}

void Game::useShovel()
{
    player_->getInventory().removeItem("Pala");
    player_->descendFloor();
    if (player_->getDungeonFloor() > 20) {
        victory_ = true;
        setState(GameState::GameOver);
        return;
    }
    setState(GameState::Exploration);
    shovelDigging_ = true;
    shovelDigEndTime_ = GetTime() + 0.6;
    if (dungeon_) {
        dungeon_->message = "Excavas hacia el piso " + std::to_string(player_->getDungeonFloor()) + "...";
        dungeon_->messageEndTime = GetTime() + 2.0;
    }
    saveGame();
}

std::string Game::rewardEnemyKill(WorldEnemy& we)
{
    int ei = static_cast<int>(we.type);
    if (ei >= 0 && ei < kBestiaryEntryCount) {
        bestiary_[ei].kills++;
        bestiary_[ei].discovered = true;
    }
    int baseXp = DungeonPopulator::xpForEnemy(we.type, player_->getDungeonFloor(),
                                              player_->getIncursions());
    player_->gainXp(we.isBoss ? baseXp * 5 : baseXp);
    we.alive = false;
    we.remainingHp = -1;
    dungeon_->enemiesKilled++;
    std::string loot;
    if (we.isBoss) {
        // Los jefes sueltan siempre un arma o armadura épica o legendaria
        int fl = player_->getDungeonFloor();
        PlayerClass cls = player_->getClass();
        Item gear = (std::rand() % 2 == 0) ? DungeonPopulator::pickWeapon(cls, fl, 3)
                                           : DungeonPopulator::pickArmor(cls, fl, 3);
        if (player_->pickupItem(gear))
            loot = gear.name + " [" + tierName(gear.tier) + "]";
    }
    int lootChance = we.isBoss ? 30 : 10;
    if (std::rand() % 100 < lootChance)
    {
        Item pot = DungeonPopulator::pickPotion(player_->getDungeonFloor());
        if (player_->getInventory().addItem(pot))
            loot += (loot.empty() ? "" : ", ") + pot.name;
    }
    return loot;
}

// ─── Habilidades en el mapa: trampas y hechizos ──────────────────────────────

static int chebyshev(Position a, Position b)
{
    return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y));
}

std::string Game::trapPlacementError(const Dungeon::Lock& acc, Position p) const
{
    Position pp = acc.playerPos();
    if (chebyshev(p, pp) > kTrapRange)
        return "Fuera de alcance.";
    const Map& map = acc.map();
    if (p.x < 0 || p.y < 0 || p.x >= map.width() || p.y >= map.height()
        || !map.at(p.x, p.y).visible || !acc.isWalkable(p.x, p.y))
        return "No puedes colocarla ahí.";
    if (p.x == pp.x && p.y == pp.y)
        return "No sobre ti misma.";
    auto at = [&](Position q) { return q.x == p.x && q.y == p.y; };
    for (const auto& we : acc.enemies())
        if (we.alive && at(we.pos)) return "Hay un enemigo ahí.";
    for (const auto& ch : acc.chests())
        if (!ch.opened && at(ch.pos)) return "Hay un cofre ahí.";
    for (const auto& t : acc.traps())
        if (at(t.pos)) return "Ya hay una trampa ahí.";
    if (at(acc.stairsPos()) || (acc.stairsUpExists() && at(acc.stairsUpPos()))
        || (acc.lockedDoorExists() && at(acc.lockedDoorPos())))
        return "No puedes colocarla ahí.";
    return "";
}

std::vector<int> Game::unlockedMapSpells() const
{
    std::vector<int> out;
    if (!player_) return out;
    for (int i = 0; i < kMapSpellCount; i++)
        if (canUseMapAbility(*player_, kMapSpells[i].effect)) out.push_back(i);
    return out;
}

// Línea de Bresenham desde el jugador (excluido) hasta el objetivo, cortada en
// la primera pared: el proyectil impacta en la última casilla transitable.
std::vector<Position> Game::spellPath(const Dungeon::Lock& acc, Position target) const
{
    std::vector<Position> path;
    Position p = acc.playerPos();
    int dx = std::abs(target.x - p.x), dy = -std::abs(target.y - p.y);
    int sx = p.x < target.x ? 1 : -1, sy = p.y < target.y ? 1 : -1;
    int err = dx + dy;
    while (p.x != target.x || p.y != target.y) {
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; p.x += sx; }
        if (e2 <= dx) { err += dx; p.y += sy; }
        if (!acc.isWalkable(p.x, p.y)) break;
        path.push_back(p);
    }
    return path;
}

std::string Game::spellTargetError(const Dungeon::Lock& acc, Position p) const
{
    const MapSpellDef& sp = kMapSpells[spellSelection_];
    if (player_->getMana() < player_->artManaCost(sp.effect))
        return "No tienes suficiente MP.";
    if (sp.selfCast)
        return "";
    Position pp = acc.playerPos();
    if (p.x == pp.x && p.y == pp.y)
        return "Apunta lejos de ti.";
    if (chebyshev(p, pp) > sp.range)
        return "Fuera de alcance.";
    if (spellPath(acc, p).empty())
        return "No hay línea de tiro.";
    return "";
}

std::string Game::aimHint() const
{
    if (aimKind_ == AimKind::Trap)
        return "Trampa: apunta con el mouse  |  clic colocar  |  clic der. cancelar";
    if (aimKind_ == AimKind::Throw)
        return "Lanzar cadáver: apunta con el mouse  |  clic lanzar  |  clic der. cancelar";
    const MapSpellDef& sp = kMapSpells[spellSelection_];
    std::string s = std::string(sp.name) + " ("
                  + std::to_string(player_->artManaCost(sp.effect))
                  + (sp.selfCast ? " MP)  |  clic usar" : " MP)  |  clic lanzar");
    if (unlockedMapSpells().size() > 1) s += "  |  Q cambiar";
    return s + "  |  clic der. cancelar";
}

void Game::beginAim(AimKind kind)
{
    aimKind_   = kind;
    aimCursor_ = dungeon_->lock().playerPos();
    aiming_.store(true);
    dungeon_->message = aimHint();
    dungeon_->messageEndTime = GetTime() + 3600.0;
}

void Game::endAim(const std::string& msg, double duration)
{
    aiming_.store(false);
    dungeon_->message = msg;
    dungeon_->messageEndTime = GetTime() + duration;
}

void Game::inputAiming(int key)
{
    auto showError = [&](const std::string& err) {
        dungeon_->message = err;
        dungeon_->messageEndTime = GetTime() + 3600.0;
    };

    if (aimKind_ == AimKind::Spell && (key == 'q' || (key >= '1' && key <= '4'))) {
        auto spells = unlockedMapSpells();
        if (spells.empty()) return;
        auto it  = std::find(spells.begin(), spells.end(), spellSelection_);
        int  cur = it == spells.end() ? 0 : static_cast<int>(it - spells.begin());
        int  next = key == 'q' ? (cur + 1) % static_cast<int>(spells.size()) : key - '1';
        if (next < static_cast<int>(spells.size()))
            spellSelection_ = spells[next];
        showError(aimHint());
        return;
    }

    switch (key) {
    case 'w': case 'a': case 's': case 'd': {
        Position next = aimCursor_;
        if (key == 'w') next.y--;
        if (key == 's') next.y++;
        if (key == 'a') next.x--;
        if (key == 'd') next.x++;
        int range = aimKind_ == AimKind::Trap  ? kTrapRange
                  : aimKind_ == AimKind::Throw ? kCorpseRange
                  : kMapSpells[spellSelection_].range;
        if (chebyshev(next, dungeon_->lock().playerPos()) <= range)
            aimCursor_ = next;
        showError(aimHint());
        break;
    }
    case '\n':
    case 't':
        if (key == 't' && aimKind_ != AimKind::Trap) break;
        if (aimKind_ == AimKind::Trap) {
            std::string err;
            {
                auto acc = dungeon_->lock();
                err = trapPlacementError(acc, aimCursor_);
                if (err.empty()) {
                    acc.traps().push_back({aimCursor_});
                    player_->useMana(kTrapManaCost);
                }
            }
            if (err.empty())
                Sfx::play(SfxId::Trap);
            if (err.empty())
                endAim("Trampa colocada. (-" + std::to_string(kTrapManaCost) + " MP)", 2.0);
            else
                showError(err);
        } else if (aimKind_ == AimKind::Throw) {
            std::string err = throwTargetError(dungeon_->lock(), aimCursor_);
            if (err.empty())
                throwCorpse(aimCursor_);
            else
                showError(err);
        } else {
            std::string err;
            {
                auto acc = dungeon_->lock();
                err = spellTargetError(acc, aimCursor_);
            }
            if (err.empty())
                castSpell(aimCursor_);
            else
                showError(err);
        }
        break;
    case 27:
        endAim(aimKind_ == AimKind::Trap  ? "Cancelas la trampa."
             : aimKind_ == AimKind::Throw ? "Sigues cargando el cadáver."
             : "Cancelas el hechizo.");
        break;
    }
}

void Game::updateCamera(float dt)
{
    static constexpr float kCamSpeed    = 14.0f;
    static constexpr float kCamSnapDist = 4.0f;

    const Map* map = nullptr;
    Position pp{};
    GameState st = state_.load();
    if (st == GameState::Village && village_) {
        map = &village_->map;
        pp = village_->map.getPlayerPos();
    } else if (dungeon_) {
        auto acc = dungeon_->lock();
        map = &acc.map();
        pp = acc.playerPos();
    } else {
        camMap_ = nullptr;
        return;
    }

    MapViewport& vp = mapViewport_;
    float tx = (float)(pp.x - vp.viewW / 2);
    float ty = (float)(pp.y - vp.viewH / 2);
    bool snap = map != camMap_ || vp.viewW != camViewW_ || vp.viewH != camViewH_
             || std::abs(tx - vp.camX) > kCamSnapDist || std::abs(ty - vp.camY) > kCamSnapDist;
    camMap_ = map;
    camViewW_ = vp.viewW;
    camViewH_ = vp.viewH;
    if (snap) {
        vp.camX = tx;
        vp.camY = ty;
        return;
    }

    float k = 1.0f - std::exp(-kCamSpeed * dt);
    vp.camX += (tx - vp.camX) * k;
    vp.camY += (ty - vp.camY) * k;
    if (std::abs(tx - vp.camX) < 0.01f) vp.camX = tx;
    if (std::abs(ty - vp.camY) < 0.01f) vp.camY = ty;
}

bool Game::screenToMap(Vector2 px, Position& out) const
{
    if (!dungeon_) return false;
    const MapViewport& vp = mapViewport_;
    int sw = GetScreenWidth(), sh = GetScreenHeight();
    if (crtMode_ != CrtMode::Off && crtProfile_.curvature > 0.0f && sw > 0 && sh > 0) {
        // El shader CRT muestrea la textura en mix(uv, crtCurve(uv), 0.25);
        // se aplica lo mismo al mouse para apuntar a la casilla que se ve.
        float u = px.x / sw * 2.0f - 1.0f;
        float v = px.y / sh * 2.0f - 1.0f;
        float ov = std::abs(v) / 7.0f * crtProfile_.curvature;
        float ou = std::abs(u) / 5.0f * crtProfile_.curvature;
        float cu = u + u * ov * ov;
        float cv = v + v * ou * ou;
        u += (cu - u) * 0.25f;
        v += (cv - v) * 0.25f;
        px = { (u + 1.0f) * 0.5f * sw, (v + 1.0f) * 0.5f * sh };
    }
    float fx = (px.x - vp.originX) / vp.cellW;
    float fy = (px.y - vp.originY) / vp.cellH;
    if (fx < 0 || fy < 0 || fx >= vp.viewW || fy >= vp.viewH) return false;
    out = { static_cast<int>(std::floor(vp.camX + fx)), static_cast<int>(std::floor(vp.camY + fy)) };
    return true;
}

void Game::inputAimMouse()
{
    if (!dungeon_) return;
    Position tile;
    bool over = screenToMap(GetMousePosition(), tile);
    Vector2 d = GetMouseDelta();
    // Solo sigue al mouse cuando se mueve, así WASD sigue funcionando
    if (over && (d.x != 0.0f || d.y != 0.0f))
        aimCursor_ = tile;
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && over) {
        aimCursor_ = tile;
        inputAiming('\n');
    } else if (IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) {
        inputAiming(27);
    }
}

// ATK del jugador con el mismo escalado por nivel que las artes del combate,
// más el bonus del rango de la habilidad (si la hay; los cadáveres no tienen).
static int mapAbilityPower(const Player& p, int rankBonusPct = 0)
{
    int power = static_cast<int>(p.getAttack() * CombatSystem::artLevelScale(p.getLevel()));
    return power * (100 + rankBonusPct) / 100;
}

Game::AreaHit Game::damageEnemiesAround(Dungeon::Lock& acc, Position c, int radius,
                                        int pctNormal, int pctBoss, int flat, int freezeTicks)
{
    AreaHit hit;
    const int fl  = player_->getDungeonFloor();
    const int inc = player_->getIncursions();
    for (auto& we : acc.enemies()) {
        if (!we.alive || chebyshev(we.pos, c) > radius) continue;
        // Daño por % de vida para que siga siendo útil en pisos altos;
        // los jefes resisten mucho más.
        auto e = DungeonPopulator::makeEnemy(we.type, fl, inc, we.isBoss);
        int maxHp = e->getMaxHp();
        int hp    = we.remainingHp > 0 ? we.remainingHp : maxHp;
        int dmg   = maxHp * (we.isBoss ? pctBoss : pctNormal) / 100 + flat;
        hit.hits++;
        hit.damage += std::min(hp, dmg);
        hp -= dmg;
        if (hp <= 0) {
            hit.killed.push_back(e->getName());
            std::string loot = rewardEnemyKill(we);
            if (!loot.empty()) {
                if (!hit.loot.empty()) hit.loot += ", ";
                hit.loot += loot;
            }
        } else {
            we.remainingHp = hp;
            if (freezeTicks > 0) {
                we.frozenTicks = we.isBoss ? freezeTicks / 2 : freezeTicks;
                hit.frozen++;
            }
        }
    }
    return hit;
}

std::string Game::describeHit(const std::string& prefix, const AreaHit& hit)
{
    std::string msg = prefix;
    if (hit.killed.size() == 1)
        msg += " " + hit.killed[0] + " cae.";
    else if (hit.killed.size() > 1)
        msg += " " + std::to_string(hit.killed.size()) + " enemigos caen.";
    else if (hit.hits > 0 && hit.frozen == 0)
        msg += " " + std::to_string(hit.hits) + " enemigo(s) herido(s).";
    if (hit.frozen > 0)
        msg += " " + std::to_string(hit.frozen) + " congelado(s).";
    if (!hit.loot.empty())
        msg += " Botín: " + hit.loot + ".";
    return msg;
}

void Game::triggerExplosion(Position c, int radius, int style)
{
    Sfx::play(SfxId::Explosion);
    dungeon_->explosionActive  = true;
    dungeon_->explosionEndTime = GetTime() + 0.5;
    dungeon_->explosionX       = c.x;
    dungeon_->explosionY       = c.y;
    dungeon_->explosionRadius  = radius;
    dungeon_->explosionStyle   = style;
}

void Game::castSpell(Position target)
{
    const MapSpellDef& sp = kMapSpells[spellSelection_];
    if (sp.selfCast) {
        player_->useMana(player_->artManaCost(sp.effect));
        aiming_.store(false);
        resolveSpellImpact(spellSelection_, dungeon_->lock().playerPos(), true);
        return;
    }
    Projectile pr;
    {
        auto acc = dungeon_->lock();
        pr.from = acc.playerPos();
        pr.path = spellPath(acc, target);
    }
    pr.start    = GetTime();
    pr.speed    = sp.speed;
    pr.glyph    = sp.glyph;
    pr.color    = sp.color;
    pr.spellIdx = spellSelection_;
    player_->useMana(player_->artManaCost(sp.effect));
    projectiles_.push_back(std::move(pr));
    Sfx::play(SfxId::Spell);
    endAim(std::string("¡") + sp.name + "!", 1.0);
}

bool Game::canThrowCorpses() const
{
    return player_ && player_->getClass() == PlayerClass::Warrior;
}

int Game::carriedCorpse(const Dungeon::Lock& acc) const
{
    const auto& enemies = acc.enemies();
    // Un cadáver en vuelo sigue marcado como cargado hasta el impacto
    auto inFlight = [&](int i) {
        return std::any_of(projectiles_.begin(), projectiles_.end(),
                           [i](const Projectile& p) { return p.corpseIdx == i; });
    };
    for (int i = 0; i < static_cast<int>(enemies.size()); i++)
        if (enemies[i].carried && !inFlight(i)) return i;
    return -1;
}

void Game::pickUpOrAimCorpse()
{
    if (!canThrowCorpses()) {
        dungeon_->message = "No tienes fuerza para cargar cadáveres.";
        dungeon_->messageEndTime = GetTime() + 2.0;
        return;
    }

    std::string msg;
    {
        auto acc = dungeon_->lock();
        if (carriedCorpse(acc) >= 0) {
            // Ya carga uno: Q pasa a apuntar el lanzamiento
            msg.clear();
        } else {
            // El más cercano entre la casilla propia y las 8 vecinas
            Position pp = acc.playerPos();
            int best = -1, bestDist = 2;
            auto& enemies = acc.enemies();
            for (int i = 0; i < static_cast<int>(enemies.size()); i++) {
                const auto& we = enemies[i];
                int d = chebyshev(we.pos, pp);
                if (!we.alive && !we.carried && d < bestDist) { best = i; bestDist = d; }
            }
            if (best < 0) {
                msg = "No hay cadáveres a tu alcance.";
            } else {
                auto& we = enemies[best];
                we.carried = true;
                auto e = DungeonPopulator::makeEnemy(we.type, player_->getDungeonFloor(),
                                                     player_->getIncursions(), we.isBoss);
                msg = "Levantas el cadáver de " + e->getName() + ". Q para lanzarlo.";
            }
        }
    }
    if (msg.empty()) {
        beginAim(AimKind::Throw);
    } else {
        dungeon_->message = msg;
        dungeon_->messageEndTime = GetTime() + 2.5;
    }
}

std::string Game::throwTargetError(const Dungeon::Lock& acc, Position p) const
{
    Position pp = acc.playerPos();
    if (p.x == pp.x && p.y == pp.y)
        return "Apunta lejos de ti.";
    if (chebyshev(p, pp) > kCorpseRange)
        return "Fuera de alcance.";
    if (spellPath(acc, p).empty())
        return "No hay línea de tiro.";
    return "";
}

void Game::throwCorpse(Position target)
{
    Projectile pr;
    {
        auto acc = dungeon_->lock();
        int idx = carriedCorpse(acc);
        if (idx < 0) { endAim(); return; }
        const auto& we = acc.enemies()[idx];
        pr.from      = acc.playerPos();
        pr.path      = spellPath(acc, target);
        pr.glyph     = glyphForEnemy(we.type);
        pr.color     = Renderer::colorFromPair(colorPairForEnemy(we.type));
        pr.corpseIdx = idx;
    }
    pr.start = GetTime();
    pr.speed = kCorpseSpeed;
    projectiles_.push_back(std::move(pr));
    Sfx::play(SfxId::Throw);
    endAim("¡Allá va!", 1.0);
}

void Game::resolveCorpseImpact(int corpseIdx, Position at)
{
    AreaHit hit;
    std::string name;
    int radius = 0;
    {
        auto acc = dungeon_->lock();
        auto& enemies = acc.enemies();
        if (corpseIdx < 0 || corpseIdx >= static_cast<int>(enemies.size())) return;
        auto& corpse = enemies[corpseIdx];
        // Los cuerpos grandes golpean también alrededor del impacto
        bool heavy = corpse.isBoss || corpse.type == EnemyType::Orc
                  || corpse.type == EnemyType::Zombie || corpse.type == EnemyType::Demon;
        radius = heavy ? 1 : 0;
        name = DungeonPopulator::makeEnemy(corpse.type, player_->getDungeonFloor(),
                                           player_->getIncursions(), corpse.isBoss)->getName();
        // El cadáver queda tirado donde cae y se puede volver a levantar
        corpse.carried = false;
        corpse.pos     = at;
        hit = damageEnemiesAround(acc, at, radius, heavy ? 25 : 15, heavy ? 10 : 5,
                                  mapAbilityPower(*player_));
    }
    triggerExplosion(at, radius, static_cast<int>(MapFxStyle::Impact));
    dungeon_->message = describeHit("¡El cadáver de " + name + " se estrella!", hit);
    dungeon_->messageEndTime = GetTime() + 2.5;
}

void Game::updateManaRegen()
{
    if (!player_ || player_->getClass() != PlayerClass::Mage
        || state_.load() != GameState::Exploration
        || player_->getMana() >= player_->getMaxMana()) {
        manaRegenAcc_ = 0.0f;
        return;
    }
    manaRegenAcc_ += GetFrameTime() * player_->getMaxMana() * kMageManaRegenPctPerSec / 100.0f;
    int whole = static_cast<int>(manaRegenAcc_);
    if (whole > 0) {
        player_->restoreMana(whole);
        manaRegenAcc_ -= whole;
    }
}

void Game::updateProjectiles()
{
    if (projectiles_.empty() || !dungeon_ || !player_) return;
    const double now = GetTime();

    for (auto it = projectiles_.begin(); it != projectiles_.end(); ) {
        int target = std::min(static_cast<int>(it->path.size()),
                              static_cast<int>((now - it->start) * it->speed) + 1);
        bool impact = false;
        Position at = it->path.back();
        {
            auto acc = dungeon_->lock();
            while (!impact && it->reached < target) {
                Position c = it->path[it->reached++];
                for (const auto& we : acc.enemies())
                    if (we.alive && we.pos.x == c.x && we.pos.y == c.y) { impact = true; at = c; break; }
            }
            if (!impact && it->reached >= static_cast<int>(it->path.size()))
                impact = true;
        }
        if (!impact) { ++it; continue; }

        if (it->corpseIdx >= 0)
            resolveCorpseImpact(it->corpseIdx, at);
        else
            resolveSpellImpact(it->spellIdx, at, false);
        it = projectiles_.erase(it);
    }
}

void Game::resolveSpellImpact(int spellIdx, Position at, bool alwaysReport)
{
    const MapSpellDef& sp = kMapSpells[spellIdx];
    AreaHit hit;
    {
        auto acc = dungeon_->lock();
        hit = damageEnemiesAround(acc, at, sp.radius, sp.pctNormal, sp.pctBoss,
                                  mapAbilityPower(*player_, artRankBonusPct(player_->getArtRank(sp.effect))) * sp.atkMult2 / 2,
                                  sp.freezeTicks);
    }
    triggerExplosion(at, sp.radius, static_cast<int>(sp.style));
    std::string msg = describeHit(std::string(sp.name) + ":", hit);
    if (sp.drainPct > 0 && hit.damage > 0) {
        int healed = hit.damage * sp.drainPct / 100;
        player_->heal(healed);
        msg += " +" + std::to_string(healed) + " HP.";
    }
    if (hit.hits == 0 && alwaysReport)
        msg = std::string("¡") + sp.name + "! No hay nadie cerca.";
    if (hit.hits > 0 || alwaysReport) {
        dungeon_->message = msg;
        dungeon_->messageEndTime = GetTime() + 2.5;
    }
}

void Game::resolveTrapTriggers()
{
    if (!dungeon_ || !player_) return;

    std::string msg;
    {
        auto acc = dungeon_->lock();
        auto& triggered = acc.triggeredTraps();
        if (triggered.empty()) return;
        for (Position tp : triggered) {
            triggerExplosion(tp, kTrapRadius, static_cast<int>(MapFxStyle::Fire));
            AreaHit hit = damageEnemiesAround(acc, tp, kTrapRadius, 40, 15,
                mapAbilityPower(*player_, artRankBonusPct(player_->getArtRank(ArtEffect::Trampa))));
            msg = describeHit("¡Una trampa estalla!", hit);
        }
        triggered.clear();
    }
    dungeon_->message = msg;
    dungeon_->messageEndTime = GetTime() + 2.5;
}

void Game::appendAimEntities(const Dungeon::Lock& acc, std::vector<MapEntity>& out) const
{
    for (const auto& t : acc.traps())
        out.push_back({t.pos, 0x25CA, 9, true, true});
    if (!aiming_.load()) return;

    bool ok;
    if (aimKind_ == AimKind::Trap) {
        ok = trapPlacementError(acc, aimCursor_).empty();
    } else if (aimKind_ == AimKind::Throw) {
        ok = throwTargetError(acc, aimCursor_).empty();
        for (Position p : spellPath(acc, aimCursor_))
            out.push_back({p, 0x00B7, ok ? 7 : 6, false});
    } else {
        const MapSpellDef& sp = kMapSpells[spellSelection_];
        ok = spellTargetError(acc, aimCursor_).empty();
        if (sp.selfCast) {
            // Área alrededor del jugador; no hay cursor que mover
            Position pp = acc.playerPos();
            for (int dy = -sp.radius; dy <= sp.radius; dy++)
                for (int dx = -sp.radius; dx <= sp.radius; dx++)
                    if ((dx || dy) && acc.isWalkable(pp.x + dx, pp.y + dy))
                        out.push_back({{pp.x + dx, pp.y + dy}, 0x00B7, ok ? sp.colorPair : 6, false});
            return;
        }
        // Vista previa de la trayectoria (los enemigos y objetos se dibujan encima)
        for (Position p : spellPath(acc, aimCursor_))
            out.push_back({p, 0x00B7, ok ? sp.colorPair : 6, false});
    }
    // Amarillo si se puede, rojo si no
    out.push_back({aimCursor_, 'X', ok ? 2 : 6, true, true, false, true});
}

void Game::inputCombat(int key)
{
    if (!combat_)
        return;

    auto strike = [&](auto&& action) {
        int target = combat_->getCurrentTarget();
        action();
        combatFlashIdx_ = target;
        combatFlashEndTime_ = GetTime() + 0.25;
    };

    // If combat is over, any key returns to exploration or game over
    if (combat_->isOver())
    {
        if (combat_->playerFled())
        {
            returnToExploration();
        }
        else if (combat_->playerWon())
        {
            if (!combatEnemyIndices_.empty())
            {
                auto acc = dungeon_->lock();
                std::string lootMsg;
                for (int idx : combatEnemyIndices_)
                {
                    std::string loot = rewardEnemyKill(acc.enemies()[idx]);
                    if (!loot.empty()) {
                        if (!lootMsg.empty()) lootMsg += ", ";
                        lootMsg += loot;
                    }
                }
                if (!lootMsg.empty()) {
                    dungeon_->message = "Botín: " + lootMsg + ".";
                    dungeon_->messageEndTime = GetTime() + 2.0;
                }
            }

        dungeon_->messageEndTime = GetTime() + 2.0;
            returnToExploration();
        }
        else
        {
            setState(GameState::GameOver);
        }
        return;
    }

    if (combatShowingArts_)
    {
        // Arts submenu navigation
        auto arts = player_->getAvailableArts();
        int n = static_cast<int>(arts.size());
        switch (key)
        {
        case 'w':
        case 's':
            navV(key, combatArtSelection_, n);
            Sfx::play(SfxId::MenuMove);
            break;
        case '1': case '2': case '3': case '4': case '5':
        case '6': case '7': case '8': case '9': {
            int idx = key - '1';
            if (idx < n) {
                strike([&] { combat_->doArt(idx); });
                combatShowingArts_ = false;
            }
            break;
        }
        case '\n':
            strike([&] { combat_->doArt(combatArtSelection_); });
            combatShowingArts_ = false;
            break;
        case 27: // ESC
            Sfx::play(SfxId::MenuBack);
            combatShowingArts_ = false;
            break;
        }
        return;
    }

    auto executeAction = [&](int action) {
        switch (action) {
        case 0: strike([&] { combat_->doAttack(); }); break;
        case 1: strike([&] { combat_->doHeavyAttack(); }); break;
        case 2:
            Sfx::play(SfxId::MenuSelect);
            combatShowingArts_ = true;
            combatArtSelection_ = 0;
            break;
        case 3: combat_->doDefend(); break;
        case 4: combat_->doUseItem(); break;
        case 5: combat_->doFlee(); break;
        case 6: strike([&] { combat_->doLoot(); }); break;
        default: break;
        }
    };

    switch (key)
    {
    case 'w':
        { int c = combatActionSelection_ % 3, up = combatActionSelection_ - 3;
          combatActionSelection_ = up >= 0 ? up : c + 3 * ((6 - c) / 3); }
        Sfx::play(SfxId::MenuMove);
        break;
    case 's':
        { int down = combatActionSelection_ + 3;
          combatActionSelection_ = down < 7 ? down : combatActionSelection_ % 3; }
        Sfx::play(SfxId::MenuMove);
        break;
    case 'a':
        combatActionSelection_ = (combatActionSelection_ + 6) % 7;
        Sfx::play(SfxId::MenuMove);
        break;
    case 'd':
        combatActionSelection_ = (combatActionSelection_ + 1) % 7;
        Sfx::play(SfxId::MenuMove);
        break;
    case '\n':
        executeAction(combatActionSelection_);
        break;
    case '1': case '2': case '3': case '4':
    case '5': case '6': case '7':
        executeAction(key - '1');
        break;
    case ' ':
        combat_->doEndTurn();
        break;
    case '\t': // TAB
        Sfx::play(SfxId::MenuMove);
        combat_->cycleTarget();
        break;
    }
}

// ─── save / load ──────────────────────────────────────────────────────────────

std::string Game::savePath() const { return GameSerializer::savePath(); }
bool        Game::hasSave()  const { return GameSerializer::hasSave();  }

void Game::saveGame() { GameSerializer::save(*this); }
bool Game::loadGame() { return GameSerializer::load(*this); }

void Game::saveSettings() const {
    std::string dir = std::string(GetApplicationDirectory()) + "saves";
    std::filesystem::create_directories(dir);
    std::ofstream f(dir + "/settings.dat");
    if (f) {
        f << "mapZoom=" << mapZoom_ << "\n";
        f << "hudLayout=" << static_cast<int>(hudLayout_) << "\n";
        f << "crtMode=" << static_cast<int>(crtMode_) << "\n";
        f << "crtBrightness=" << crtProfile_.brightness << "\n";
        f << "crtVignette=" << crtProfile_.vignette << "\n";
        f << "crtScanlines=" << crtProfile_.scanlines << "\n";
        f << "crtCurvature=" << crtProfile_.curvature << "\n";
        f << "fullscreen=" << static_cast<int>(fullscreen_) << "\n";
        f << "arrowMovement=" << static_cast<int>(arrowMovement_) << "\n";
        f << "sfxVolume=" << Sfx::volume() << "\n";
    }
}

void Game::loadSettings() {
    std::ifstream f(std::string(GetApplicationDirectory()) + "saves/settings.dat");
    std::string line;
    bool hasCrtMode = false;
    bool legacyShaderEnabled = true;
    while (std::getline(f, line)) {
        if (line.rfind("mapZoom=", 0) == 0) {
            try { mapZoom_ = std::clamp(std::stoi(line.substr(8)), 1, 3); }
            catch (...) {}
        } else if (line.rfind("hudLayout=", 0) == 0) {
            try { hudLayout_ = static_cast<HudLayout>(std::stoi(line.substr(10))); }
            catch (...) {}
        } else if (line.rfind("shaderEnabled=", 0) == 0) {
            try { legacyShaderEnabled = std::stoi(line.substr(14)) != 0; }
            catch (...) {}
        } else if (line.rfind("crtMode=", 0) == 0) {
            try {
                int m = std::stoi(line.substr(8));
                if (m >= 0 && m <= 4) {
                    crtMode_ = static_cast<CrtMode>(m);
                    hasCrtMode = true;
                }
            } catch (...) {}
        } else if (line.rfind("crtBrightness=", 0) == 0) {
            try { crtProfile_.brightness = std::stof(line.substr(14)); }
            catch (...) {}
        } else if (line.rfind("crtVignette=", 0) == 0) {
            try { crtProfile_.vignette = std::stof(line.substr(12)); }
            catch (...) {}
        } else if (line.rfind("crtScanlines=", 0) == 0) {
            try { crtProfile_.scanlines = std::stof(line.substr(13)); }
            catch (...) {}
        } else if (line.rfind("crtCurvature=", 0) == 0) {
            try { crtProfile_.curvature = std::stof(line.substr(13)); }
            catch (...) {}
        } else if (line.rfind("fullscreen=", 0) == 0) {
            try { fullscreen_ = std::stoi(line.substr(11)) != 0; }
            catch (...) {}
        } else if (line.rfind("arrowMovement=", 0) == 0) {
            try { arrowMovement_ = std::stoi(line.substr(14)) != 0; }
            catch (...) {}
        } else if (line.rfind("sfxVolume=", 0) == 0) {
            try { Sfx::setVolume(std::stoi(line.substr(10))); }
            catch (...) {}
        }
    }
    if (!hasCrtMode) {
        crtMode_ = legacyShaderEnabled ? CrtMode::Suave : CrtMode::Off;
        crtProfile_ = crtProfileFor(crtMode_);
    }
    clampCrtProfile(crtProfile_);
}

void Game::showMessage(const std::string& msg, double duration) {
    if (dungeon_) {
        dungeon_->message = msg;
        dungeon_->messageEndTime = GetTime() + duration;
    } else {
        villageMessage_ = msg;
        villageMessageEndTime_ = GetTime() + duration;
    }
}
