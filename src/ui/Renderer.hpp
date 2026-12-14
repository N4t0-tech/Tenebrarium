#pragma once

#include <optional>

// Renderer — todos los métodos son estáticos y reciben un TerminalScreen& donde dibujar.
// No llaman a Raylib directamente; usan scr.putStr/put/putCell para llenar el buffer.
// Esto permite testar el layout sin ventana y hace el renderer stateless (fácil de extender).
// Para agregar una pantalla nueva: agregar método drawXxx() aquí, implementarlo en Renderer.cpp
// y llamarlo desde Game::render() en el case correspondiente.

#include "ui/CrtProfile.hpp"
#include "ui/TerminalScreen.hpp"
#include "world/Map.hpp"
#include "world/Village.hpp"
#include "world/DayCycle.hpp"
#include "entities/Player.hpp"
#include "combat/CombatSystem.hpp"
#include "ui/HudLayout.hpp"
#include "core/ShopItem.hpp"
#include "quests/Quest.hpp"
#include "bestiary/Bestiary.hpp"
#include <string>
#include <vector>

class Renderer {
public:
    // ── Primitivas de layout ─────────────────────────────────────────────────
    static void drawBorder(TerminalScreen& scr, int col, int row, int w, int h,
                           Color c = WHITE);

    // ── Menús ────────────────────────────────────────────────────────────────
    static void drawTitle(TerminalScreen& scr);
    static void drawCredits(TerminalScreen& scr);
    static void drawNameInput(TerminalScreen& scr, const std::string& name, bool blink);
    static void drawClassSelect(TerminalScreen& scr, int category,
                                bool secretUnlocked = false);
    static void drawSkillTree(TerminalScreen& scr, const Player& player,
                              int tierCursor, int choiceCursor);
    static void drawHudSelect(TerminalScreen& scr, int selection);
    static void drawSettings(TerminalScreen& scr, int selection, HudLayout hud,
                             int mapZoom, CrtMode crtMode, const CrtProfile& crtProfile,
                             bool arrowMovement, int sfxVolume);

    // ── Pantallas de juego ───────────────────────────────────────────────────
    static void drawExploration(TerminalScreen& scr, const Map& map,
                                const Player& player, HudLayout layout,
                                const std::vector<MapEntity>& entities,
                                const std::vector<Position>& torches,
                                const std::string& message = "",
                                int mapZoom = 1, int scrollTick = 0,
                                bool isVillage = false, const DayLight& light = DayLight{},
                                bool arrowMovement = false);
    static Color colorForPlayerClass(PlayerClass pc);
    static Color colorFromPair(int pair);
    static void drawMap(TerminalScreen& scr, int col, int row, int viewW, int viewH,
                         const Map& map, const std::vector<MapEntity>& entities,
                         const std::vector<Position>& torches,
                         Color playerColor, int floor = 1,
                         bool isVillage = false, const DayLight& light = DayLight{},
                         std::optional<Position> cam = std::nullopt);
    static void drawCombat(TerminalScreen& scr, const CombatSystem& combat,
                           const Player& player, bool showingArts, int artSelection,
                           bool isBoss = false, int flashIdx = -1,
                           int actionSelection = 0);
    static void drawInventory(TerminalScreen& scr, const Player& player, int selection);
    static void drawQuestLog(TerminalScreen& scr, const std::vector<Quest>& quests, int selection);
    static void drawSkills(TerminalScreen& scr, const Player& player, int selection);
    static void drawBestiary(TerminalScreen& scr,
                             const std::array<BestiaryEntry, kBestiaryEntryCount>& bestiary,
                             int selection);
    static void drawGameOver(TerminalScreen& scr, bool victory = false);
    static void drawQuitDialog(TerminalScreen& scr, int selection);
    static void drawShop(TerminalScreen& scr, const std::vector<ShopItem>& stock,
                         int selection, const Player& player,
                         const std::string& message,
                         bool sellMode = false, int sellSelection = 0,
                         int quantity = 1);
    static void drawVillageMenu(TerminalScreen& scr, VillageMenu menu, int selection,
                                const Player& player, int incursions, int trainingTab = 0,
                                bool forgeHelp = false);

private:
    // Línea de una ventana auto-ajustable (drawFitBox). sep dibuja ╠═╣,
    // header dibuja una cabecera de sección dentro del borde.
    struct BoxLine {
        std::string text;
        Color       fg     = WHITE;
        uint8_t     flags  = 0;
        bool        sep    = false;
        bool        center = false;
        bool        header = false;
        static BoxLine separator() { BoxLine l; l.sep = true; return l; }
    };
    // Ventana centrada en horizontal cuyo ancho se ajusta a la línea más larga,
    // entre minW y el ancho de pantalla; lo que no cabe se recorta con '~'.
    static void drawFitBox(TerminalScreen& scr, int row, const std::vector<BoxLine>& lines,
                           Color border, int minW = 40);
    static void drawHSep(TerminalScreen& scr, int col, int row, int w,
                         Color c = WHITE);
    static void drawVSep(TerminalScreen& scr, int col, int row, int h,
                         Color c = WHITE);
    static void drawCentered(TerminalScreen& scr, int row, int col0, int w,
                             const std::string& text, Color fg, uint8_t flags = 0);
    // drawStatBar: rellena barW celdas con █ (llenas) o ░ (vacías) según value/max
    static void drawStatBar(TerminalScreen& scr, int col, int row,
                            int value, int max, int barW, Color c);

    static void  drawHudPanel(TerminalScreen& scr, int col, int row,
                               const Player& player, int mapZoom = 1,
                               int scrollTick = 0, bool arrowMovement = false);
    static void  drawHudBar(TerminalScreen& scr, int row,
                             const Player& player, int mapZoom = 1,
                             bool arrowMovement = false);
    static void  drawPortrait(TerminalScreen& scr, int col, int row,
                               const char* filename, float scale = 1.0f,
                               Color tint = WHITE, bool useGlyphs = false);
    static void  drawItemViewer(TerminalScreen& scr, const Item& item,
                                int col, int row, int w, int h,
                                bool equipped = false);
    static const char* className(const Player& p);
};
