#include <raylib.h>
#include "bestiary/Bestiary.hpp"
#include "combat/CombatSystem.hpp"
#include "core/Assets.hpp"
#include "entities/Player.hpp"
#include "entities/SkillTree.hpp"
#include "inventory/Item.hpp"
#include "ui/Renderer.hpp"
#include "ui/TerminalScreen.hpp"
#include "world/DungeonPopulator.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr std::array<PlayerClass, 4> kPlayerClasses = {
    PlayerClass::Warrior, PlayerClass::Mage, PlayerClass::Ranger,
    PlayerClass::Nato
};
constexpr std::array<const char*, 7> kSections = {
    "CLASES", "OBJETOS", "ENEMIGOS", "HABILIDADES", "BESTIARIO", "REGLAS", "BALANCE"
};
constexpr int kSectionCount = 7;

struct Stats {
    int floor = 1;
    int incursion = 1;
    int level = 1;
};

struct ViewLine {
    std::string text;
    Color fg = WHITE;
    uint8_t flags = 0;
    bool separator = false;
    bool selectable = false;
};

using View = std::vector<ViewLine>;

const char* className(PlayerClass c) {
    switch (c) {
        case PlayerClass::Warrior: return "Guerrero";
        case PlayerClass::Mage:    return "Mago";
        case PlayerClass::Ranger:  return "Arquera";
        case PlayerClass::Nato:    return "Nato";
    }
    return "";
}

const char* enemyTypeName(EnemyType t) {
    switch (t) {
        case EnemyType::Goblin:   return "Goblin";
        case EnemyType::Skeleton: return "Skeleton";
        case EnemyType::Orc:      return "Orc";
        case EnemyType::Spider:   return "Spider";
        case EnemyType::Vampire:  return "Vampire";
        case EnemyType::Zombie:   return "Zombie";
        case EnemyType::Demon:    return "Demon";
        case EnemyType::Shadow:   return "Shadow";
        case EnemyType::Mimic:    return "Mimic";
        case EnemyType::Slime:    return "Slime";
    }
    return "?";
}

const char* itemTypeName(ItemType t) {
    switch (t) {
        case ItemType::Weapon:     return "Arma";
        case ItemType::Armor:      return "Armadura";
        case ItemType::Consumable: return "Consumible";
        case ItemType::Bomb:       return "Bomba";
    }
    return "?";
}

int utf8UnitAt(const std::string& s, size_t i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    return 4;
}

int displayWidth(const std::string& s) {
    int w = 0;
    for (size_t i = 0; i < s.size(); i += utf8UnitAt(s, i)) ++w;
    return w;
}

std::string pad(const std::string& s, int width) {
    int used = displayWidth(s);
    return used >= width ? s : s + std::string(width - used, ' ');
}

std::string padLeft(const std::string& s, int width) {
    int used = displayWidth(s);
    return used >= width ? s : std::string(width - used, ' ') + s;
}

std::string fit(const std::string& s, int width) {
    if (displayWidth(s) <= width) return s;
    std::string out;
    int used = 0;
    for (size_t i = 0; i < s.size() && used < width - 1; i += utf8UnitAt(s, i)) {
        out.append(s, i, utf8UnitAt(s, i));
        ++used;
    }
    return out + "~";
}

std::string utf8(int cp) {
    std::string out;
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    return out;
}

std::string str(int v) { return std::to_string(v); }

std::string dec(float v, int digits = 1) {
    std::ostringstream os;
    os << std::fixed << std::setprecision(digits) << v;
    return os.str();
}

ViewLine line(const std::string& text, int pair = 5, uint8_t flags = 0) {
    return {text, Renderer::colorFromPair(pair), flags, false, false};
}

ViewLine row(const std::string& text, int pair = 5, uint8_t flags = 0) {
    return {text, Renderer::colorFromPair(pair), flags, false, true};
}

ViewLine colored(const std::string& text, Color fg, uint8_t flags = 0) {
    return {text, fg, flags, false, false};
}

ViewLine separator() {
    return {"", Renderer::colorFromPair(11), 0, true, false};
}

Player playerAtLevel(PlayerClass cls, int level) {
    Player p("debug", cls);
    while (p.getLevel() < level) p.gainXp(p.getXpToNextLevel());
    return p;
}

View buildClasses(const Stats& s, int sel) {
    View v;
    v.push_back(line(pad("CLASE", 12) + pad("HP (1 → N)", 18) + pad("ATK (1 → N)", 14) +
                     pad("DEF (1 → N)", 14) + pad("MANA (1 → N)", 16) + "XP SIG."));
    for (PlayerClass cls : kPlayerClasses) {
        Player base = playerAtLevel(cls, 1);
        Player cur = playerAtLevel(cls, s.level);
        std::string hp = str(base.getMaxHp()) + " → " + str(cur.getMaxHp());
        std::string atk = str(base.getAttack()) + " → " + str(cur.getAttack());
        std::string def = str(base.getDefense()) + " → " + str(cur.getDefense());
        std::string mana = str(base.getMaxMana()) + " → " + str(cur.getMaxMana());
        v.push_back(row(pad(className(cls), 12) + pad(hp, 18) + pad(atk, 14) +
                         pad(def, 14) + pad(mana, 16) + str(cur.getXpToNextLevel())));
    }
    PlayerClass chosen = kPlayerClasses[std::clamp(sel, 0, 3)];
    v.push_back(separator());
    v.push_back(colored("DETALLE: " + std::string(className(chosen)),
                        Renderer::colorForPlayerClass(chosen), CELL_BOLD));
    for (const SkillChoice& sc : getBaseSkills(chosen))
        v.push_back(line(pad("BASE", 7) + pad("Lv 1", 6) + pad(sc.name, 24) +
                         pad("PA " + str(sc.apCost), 6) + pad("MANA " + str(sc.manaCost), 10) + sc.desc));
    for (const SkillTier& tier : getSkillTree(chosen).tiers)
        for (const SkillChoice& sc : tier.choices)
            v.push_back(line(pad("ARBOL", 7) + pad("Lv " + str(tier.requiredLevel), 6) +
                             pad(sc.name, 24) + pad("PA " + str(sc.apCost), 6) +
                             pad("MANA " + str(sc.manaCost), 10) + sc.desc));
    return v;
}

View buildItems(const Stats& s) {
    View v;
    v.push_back(line(pad("CLASE", 11) + pad("TIPO", 10) + pad("NOMBRE", 31) +
                     pad("TIER", 13) + padLeft("PRECIO", 7) + padLeft("BONO", 7) +
                     padLeft("@PISO", 8)));
    int floorBonus = (s.floor - 1) / 2;
    for (const GearEntry& g : DungeonPopulator::allGear()) {
        v.push_back(row(pad(className(g.cls), 11) + pad(itemTypeName(g.item.type), 10) +
                         pad(g.item.name, 31) + pad(tierName(g.item.tier), 13) +
                         padLeft(str(g.item.value), 7) + padLeft(str(g.item.statBonus), 7) +
                         padLeft(str(g.item.statBonus + floorBonus), 8)));
    }
    v.push_back(separator());
    v.push_back(line("CONSUMIBLES Y ESPECIALES · PISO " + str(s.floor), 3, CELL_BOLD));
    auto add = [&](const Item& it) {
        v.push_back(row(pad(it.name, 22) + pad(itemTypeName(it.type), 12) +
                         padLeft(str(it.value), 7) + padLeft(str(it.statBonus), 7) + "  " + it.description));
    };
    for (const Item& p : DungeonPopulator::potions()) add(p);
    add(DungeonPopulator::pickBeer());
    add(DungeonPopulator::pickManaPotion());
    add(DungeonPopulator::pickBomb(s.floor));
    add(DungeonPopulator::pickShovel(s.floor));
    return v;
}

View buildEnemies(const Stats& s, int sel) {
    View v;
    v.push_back(line(pad("TIPO", 10) + pad("NOMBRE", 15) + padLeft("%", 5) +
                     padLeft("HP", 6) + padLeft("ATK", 6) + padLeft("DEF", 6) +
                     padLeft("PA", 4) + padLeft("XP", 8) + "  " +
                     pad("JEFE", 20) + padLeft("HP", 6) + padLeft("ATK", 6) +
                     padLeft("DEF", 6) + padLeft("XP x5", 8)));
    auto weights = DungeonPopulator::spawnWeights(s.floor);
    std::array<int, kBestiaryEntryCount> weightByType{};
    for (const auto& [type, weight] : weights)
        weightByType[static_cast<size_t>(type)] = weight;
    int total = 0;
    for (const auto& w : weights) total += w.second;
    for (size_t i = 0; i < kBestiaryData.size(); ++i) {
        EnemyType t = static_cast<EnemyType>(i);
        auto e = DungeonPopulator::makeEnemy(t, s.floor, s.incursion);
        auto b = DungeonPopulator::makeEnemy(t, s.floor, s.incursion, true);
        int xp = DungeonPopulator::xpForEnemy(t, s.floor, s.incursion);
        int pct = total > 0 ? weightByType[i] * 100 / total : 0;
        v.push_back(row(pad(enemyTypeName(t), 10) + pad(kBestiaryData[i].name, 15) +
                         padLeft(str(pct) + "%", 5) + padLeft(str(e->getMaxHp()), 6) +
                         padLeft(str(e->getAttack()), 6) + padLeft(str(e->getDefense()), 6) +
                         padLeft(str(e->getBasePa()), 4) + padLeft(str(xp), 8) + "  " +
                         pad(b->getName(), 20) + padLeft(str(b->getMaxHp()), 6) +
                         padLeft(str(b->getAttack()), 6) + padLeft(str(b->getDefense()), 6) +
                         padLeft(str(xp * 5), 8)));
    }
    size_t pick = static_cast<size_t>(std::clamp(sel, 0, kBestiaryEntryCount - 1));
    const BestiaryInfo& info = kBestiaryData[pick];
    v.push_back(separator());
    v.push_back(line("DETALLE: " + info.name + " · aparece desde el piso " +
                     str(info.firstFloor) + " · " +
                     (info.special.empty() ? "sin habilidad especial" : info.special),
                     3, CELL_BOLD));
    v.push_back(line("Peso de spawn en piso " + str(s.floor) + ": " + str(weightByType[pick]) +
                     " / " + str(total) + " (" + str(total > 0 ? weightByType[pick] * 100 / total : 0) + "%)" +
                     " · Mímico: solo cofres"));
    v.push_back(line("Multiplicador de dificultad x" +
                     dec(DungeonPopulator::difficultyFactor(s.floor, s.incursion), 3) +
                     " (piso " + str(s.floor) + ", incursión " + str(s.incursion) + ")"));
    return v;
}

View buildSkills(const Stats& s) {
    View v;
    v.push_back(line(pad("CLASE", 12) + pad("NIV", 6) + pad("HABILIDAD", 25) +
                     padLeft("ID", 5) + padLeft("PA", 4) + padLeft("MANA", 6) +
                     padLeft("III", 5) + "  DESCRIPCIÓN"));
    for (PlayerClass cls : kPlayerClasses) {
        Color c = Renderer::colorForPlayerClass(cls);
        v.push_back(colored("── " + std::string(className(cls)) + " ──", c, CELL_BOLD));
        auto add = [&](const SkillChoice& sc, int level) {
            v.push_back(row(pad("", 12) + pad("Lv " + str(level), 6) + pad(sc.name, 25) +
                             padLeft(str(static_cast<int>(sc.effect)), 5) + padLeft(str(sc.apCost), 4) +
                             padLeft(str(sc.manaCost), 6) + padLeft(str(sc.manaCost * 3 / 4), 5) +
                             "  " + sc.desc));
        };
        for (const SkillChoice& sc : getBaseSkills(cls)) add(sc, 1);
        for (const SkillTier& tier : getSkillTree(cls).tiers)
            for (const SkillChoice& sc : tier.choices) add(sc, tier.requiredLevel);
    }
    v.push_back(separator());
    v.push_back(line("RANGOS: I (Lv 1, +0%)  II (Lv 10, +20%)  III (Lv 20, +40% y -25% maná)", 2));
    v.push_back(line("Escalado por nivel: x" + dec(CombatSystem::artLevelScale(s.level), 3) +
                     " · las artes usan ATK * escalado * bonus de rango"));
    return v;
}

View buildBestiary() {
    View v;
    v.push_back(line(padLeft("ID", 3) + " " + pad("GLIFO", 7) + pad("NOMBRE", 16) +
                     padLeft("HP", 6) + padLeft("ATK", 6) + padLeft("DEF", 6) +
                     padLeft("PA", 4) + padLeft("PISO", 6) + "  ESPECIAL"));
    for (size_t i = 0; i < kBestiaryData.size(); ++i) {
        const BestiaryInfo& b = kBestiaryData[i];
        v.push_back(row(padLeft(str(static_cast<int>(i)), 3) + " " + pad(utf8(b.glyph), 7) +
                         pad(b.name, 16) + padLeft(str(b.baseHp), 6) + padLeft(str(b.baseAtk), 6) +
                         padLeft(str(b.baseDef), 6) + padLeft(str(b.basePa), 4) +
                         padLeft(str(b.firstFloor), 6) + "  " + b.special));
    }
    return v;
}

View buildRules(const Stats& s) {
    View v;
    v.push_back(line("REGLAS DE ESCALADO Y COMBATE", 3, CELL_BOLD));
    v.push_back(line("Dificultad: (1 + 0.09*(piso-1)) * (1 + 0.10*(inc-1)) = x" +
                     dec(DungeonPopulator::difficultyFactor(s.floor, s.incursion), 3) +
                     "  (piso " + str(s.floor) + ", incursión " + str(s.incursion) + ")"));
    v.push_back(line("Habilidades: 1 + 4% por nivel -> x" +
                     dec(CombatSystem::artLevelScale(s.level), 3) + " en nivel " + str(s.level)));
    v.push_back(line("XP por nivel: umbral * 1.5 (tope 999999) · subir de nivel cura todo y da +10 HP, +2 ATK, +1 DEF, +5 maná"));
    v.push_back(separator());
    v.push_back(line("MITIGACIÓN: max(1, daño * 25%, daño - DEF)", 2));
    v.push_back(line(padLeft("DAÑO", 7) + padLeft("DEF 0", 9) + padLeft("DEF 5", 9) +
                     padLeft("DEF 10", 9) + padLeft("DEF 20", 9) + padLeft("DEF 50", 9)));
    for (int raw : {20, 50, 100, 200}) {
        std::string row = padLeft(str(raw), 7);
        for (int def : {0, 5, 10, 20, 50})
            row += padLeft(str(CombatSystem::mitigate(raw, def)), 9);
        v.push_back(line(row));
    }
    v.push_back(separator());
    v.push_back(line("PROBABILIDAD DE TIER (%) — Común / Raro / Épico / Legendario", 2));
    auto addOdds = [&](int floor) {
        auto odds = DungeonPopulator::tierOdds(floor);
        std::string row = "Piso " + padLeft(str(floor), 3) + " : ";
        for (int v : odds) row += padLeft(str(v) + "%", 6);
        v.push_back(line(row));
    };
    for (int floor : {1, 6, 11, 16}) addOdds(floor);
    v.push_back(separator());
    v.push_back(line("FORJA POR TIER — forjas x paso = bono máximo · oro = paso * (50 + 25*bono + 20*(inc-1))", 2));
    for (int t = 1; t <= kMaxItemTier; ++t)
        v.push_back(line(pad(tierName(t), 12) + padLeft(str(maxForges(t)), 3) + " x +" +
                         str(forgeStep(t)) + " = +" + str(maxForges(t) * forgeStep(t))));
    v.push_back(separator());
    v.push_back(line("CURVA DE XP — umbral del siguiente nivel (Guerrero)", 2));
    Player p("debug", PlayerClass::Warrior);
    std::string row;
    for (int lv = 1; lv <= 20; ++lv) {
        row += pad("Lv" + str(lv), 10) + padLeft(str(p.getXpToNextLevel()), 8) + "  ";
        if (lv % 4 == 0) {
            v.push_back(line(row));
            row.clear();
        }
        p.gainXp(p.getXpToNextLevel());
    }
    return v;
}

int enemyDamagePerTurn(const Enemy& e, int def) {
    int perHit = CombatSystem::mitigate(e.getAttack(), def);
    if (e.getType() == EnemyType::Orc) perHit = std::max(1, perHit * 60 / 100);
    return perHit * std::max(1, e.getBasePa());
}

int enemiesPerFloor(int floor) {
    constexpr int kEstimatedRooms = 24;
    double p1 = std::min(85, 50 + (floor - 1) * 8) / 100.0;
    double p2 = (15 + 3 * floor) / 100.0;
    double p3 = floor >= 2 ? (3.0 * floor) / 100.0 : 0.0;
    return static_cast<int>(std::lround(kEstimatedRooms * (p1 + p2 + p3)));
}

View buildBalance(const Stats& s) {
    View v;
    v.push_back(line("BALANCE · piso " + str(s.floor) + " · incursión " + str(s.incursion) +
                     " · nivel " + str(s.level), 3, CELL_BOLD));
    v.push_back(line("DAÑO RECIBIDO POR TURNO (mitigate: suelo 25% del bruto)"));
    v.push_back(line(pad("TIPO", 10) + padLeft("ATK", 5) + padLeft("DEF 8", 7) +
                     padLeft("DEF 18", 8) + padLeft("DEF 28", 8) + "  NOTAS"));
    for (size_t i = 0; i < kBestiaryData.size(); ++i) {
        EnemyType t = static_cast<EnemyType>(i);
        auto e = DungeonPopulator::makeEnemy(t, s.floor, s.incursion);
        std::string notes;
        if (t == EnemyType::Orc) notes = "2 golpes x60%";
        if (t == EnemyType::Shadow) notes = "2 golpes";
        if (t == EnemyType::Spider) notes = "+15 veneno/combate";
        if (t == EnemyType::Vampire) notes = "robo vida 30%";
        if (t == EnemyType::Zombie) notes = "tanque";
        if (t == EnemyType::Slime) notes = "se divide";
        v.push_back(line(pad(enemyTypeName(t), 10) + padLeft(str(e->getAttack()), 5) +
                         padLeft(str(enemyDamagePerTurn(*e, 8)), 7) +
                         padLeft(str(enemyDamagePerTurn(*e, 18)), 8) +
                         padLeft(str(enemyDamagePerTurn(*e, 28)), 8) + "  " + notes));
    }
    v.push_back(separator());

    int bossFloor = s.floor % 5 == 0 ? s.floor : ((s.floor / 5) + 1) * 5;
    if (bossFloor > 20) bossFloor = 20;
    EnemyType bossType = DungeonPopulator::bossTypeForFloor(bossFloor);
    auto boss = DungeonPopulator::makeEnemy(bossType, bossFloor, s.incursion, true);
    v.push_back(line("JEFE " + (s.floor % 5 == 0 ? "DE ESTE PISO" : "DEL PISO " + str(bossFloor)) +
                     ": " + boss->getName() + " · HP " + str(boss->getMaxHp()) +
                     " · ATK " + str(boss->getAttack()) + " · DEF " + str(boss->getDefense()),
                     2, CELL_BOLD));
    v.push_back(line("Daño del jefe por turno: DEF 18 -> " +
                     str(enemyDamagePerTurn(*boss, 18)) + " · DEF 28 -> " +
                     str(enemyDamagePerTurn(*boss, 28)) +
                     " · multiplicadores x" + dec(DungeonPopulator::kBossHpMult, 1) + "/" +
                     dec(DungeonPopulator::kBossAtkMult, 1) + "/" +
                     dec(DungeonPopulator::kBossDefMult, 1)));

    v.push_back(separator());
    int perFloor = enemiesPerFloor(s.floor);
    double potionsPerEnemy = 0.5 + 0.10;
    v.push_back(line("POCIONES · saqueo 1 intento/enemigo (50%) + drop al matar 10% (jefes 30%)"));
    v.push_back(line("Enemigos/piso (≈24 salas): " + str(perFloor) +
                     " · esperadas/piso: " + dec(perFloor * potionsPerEnemy, 1) +
                     " · referencia 10 min (8 enemigos): " + dec(8 * potionsPerEnemy, 1)));
    v.push_back(line("Tope de stack: 10 · se consume la poción mínima que cubre la vida faltante"));
    v.push_back(line("DEF · +1 entrenamiento = " + str(70 + 25 * s.incursion) +
                     " oro · Poción Mayor = 50 oro / 80 HP · +1 DEF evita 1 punto de bruto por golpe"));
    return v;
}

View buildView(int section, const Stats& s, int sel) {
    switch (section) {
        case 0: return buildClasses(s, sel);
        case 1: return buildItems(s);
        case 2: return buildEnemies(s, sel);
        case 3: return buildSkills(s);
        case 4: return buildBestiary();
        case 5: return buildRules(s);
        default: return buildBalance(s);
    }
}

std::vector<int> selectableIndices(const View& view) {
    std::vector<int> indices;
    for (size_t i = 0; i < view.size(); ++i)
        if (!view[i].separator && view[i].selectable) indices.push_back(static_cast<int>(i));
    return indices;
}

void center(TerminalScreen& scr, int row, const std::string& text, Color fg, uint8_t flags = 0) {
    int col = std::max(0, (scr.cols() - displayWidth(text)) / 2);
    scr.putStr(col, row, text, fg, BLACK, flags);
}

void drawScreen(TerminalScreen& scr, int section, const Stats& s, int param,
                const std::array<int, kSectionCount>& selections) {
    Color cyan = Renderer::colorFromPair(3);
    Color yellow = Renderer::colorFromPair(2);
    Color gray = Renderer::colorFromPair(7);
    Color dark = Renderer::colorFromPair(11);

    scr.putStr(2, 0, "TENEBRARIUM", cyan, BLACK, CELL_BOLD);
    scr.putStr(15, 0, "// DEBUG STATS", gray);

    int tabsWidth = 0;
    for (const char* name : kSections) tabsWidth += displayWidth(name) + 4;
    int x = std::max(2, (scr.cols() - tabsWidth) / 2);
    for (int i = 0; i < kSectionCount; ++i) {
        std::string label = str(i + 1) + " " + kSections[i];
        x += scr.putStr(x, 1, label, i == section ? WHITE : gray, BLACK,
                        i == section ? CELL_INVERTED : 0) + 3;
    }

    x = 3;
    auto paramLabel = [&](const std::string& name, int value, int idx) {
        std::string text = name + " " + str(value);
        x += scr.putStr(x, 2, text, param == idx ? yellow : gray, BLACK,
                        param == idx ? CELL_INVERTED : 0) + 3;
    };
    paramLabel("PISO", s.floor, 0);
    paramLabel("INC", s.incursion, 1);
    paramLabel("NIVEL", s.level, 2);
    x += scr.putStr(x, 2, "[+] [-] ajustar", gray) + 2;
    scr.putStr(std::min(x, scr.cols() - 20), 2, "[TAB] parametro", dark);

    int panelW = scr.cols() - 4;
    int bodyRows = scr.rows() - 10;
    if (panelW < 20 || bodyRows < 3) return;
    Renderer::drawBorder(scr, 2, 4, panelW, scr.rows() - 8, dark);

    View view = buildView(section, s, selections[section]);
    std::vector<int> indices = selectableIndices(view);
    int count = static_cast<int>(indices.size());
    int sel = std::clamp(selections[section], 0, std::max(0, count - 1));
    int top = 0;
    if (count > bodyRows) top = std::clamp(sel - bodyRows / 2, 0, count - bodyRows);
    for (int k = 0; k < bodyRows; ++k) {
        int idx = top + k;
        if (idx >= static_cast<int>(view.size())) break;
        const ViewLine& vl = view[idx];
        bool highlighted = !vl.separator && !indices.empty() && indices[sel] == idx;
        std::string text;
        if (vl.separator) {
            for (int c = 0; c < panelW - 2; ++c) text += utf8(0x2550);
        } else {
            text = fit(vl.text, panelW - 2);
        }
        uint8_t flags = vl.flags | (highlighted ? CELL_INVERTED : 0);
        scr.putStr(3, 5 + k, text, vl.fg, BLACK, flags);
    }
    if (top > 0) scr.put(2 + panelW - 1, 5, 0x2191, gray);
    if (top + bodyRows < count) scr.put(2 + panelW - 1, 4 + bodyRows, 0x2193, gray);

    center(scr, scr.rows() - 3,
           "W/S o ^/v seleccionar   A/D o </> seccion   1-7 saltos   TAB parametro   +/- ajustar",
           gray);
    center(scr, scr.rows() - 2, "R reiniciar   ESC/Q salir", dark);
}

std::vector<int> codepoints() {
    std::vector<int> cps;
    for (int i = 32; i < 127; ++i) cps.push_back(i);
    for (int i = 0x2500; i <= 0x257F; ++i) cps.push_back(i);
    for (int i = 0x2580; i <= 0x25FF; ++i) cps.push_back(i);
    const int extras[] = {
        0x00E1, 0x00E9, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00C1, 0x00CD,
        0x00D3, 0x00DA, 0x00D1, 0x00E7, 0x00C7, 0x00EF, 0x00FC, 0x00D6,
        0x00F6, 0x00E4, 0x00C4, 0x00F2, 0x00D2, 0x00E0, 0x00C0, 0x00B1,
        0x00B0, 0x00A1, 0x00BF, 0x2191, 0x2193, 0x2192, 0x2190, 0x25CF,
        0x25CB, 0x25A0, 0x2022, 0x203C, 0x00F7
    };
    for (int cp : extras) cps.push_back(cp);
    return cps;
}

bool pressed(int key) { return IsKeyPressed(key) || IsKeyPressedRepeat(key); }

} // namespace

int main() {
    SetConfigFlags(FLAG_WINDOW_RESIZABLE);
    InitWindow(1280, 800, "Tenebrarium · Debug Stats");
    SetWindowMinSize(900, 500);
    SetTargetFPS(60);
    SetExitKey(0);
    assetsDir() = std::string(GetApplicationDirectory()) + "assets/";

    Image icon = LoadImage((assetsDir() + "icon.png").c_str());
    if (icon.data) {
        SetWindowIcon(icon);
        UnloadImage(icon);
    }

    std::vector<int> cps = codepoints();
    Font font = LoadFontEx((assetsDir() + "fonts/mono.ttf").c_str(), 18, cps.data(),
                           static_cast<int>(cps.size()));
    SetTextureFilter(font.texture, TEXTURE_FILTER_POINT);
    Vector2 gs = MeasureTextEx(font, "M", 18, 0);
    int cellW = std::max(1, static_cast<int>(std::round(gs.x)));
    int cellH = std::max(1, static_cast<int>(std::round(gs.y)));

    Stats s;
    int section = 0;
    int param = 0;
    std::array<int, kSectionCount> selections{};
    bool quit = false;

    while (!WindowShouldClose() && !quit) {
        int screenW = GetScreenWidth();
        int screenH = GetScreenHeight();

        if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_Q)) quit = true;
        if (pressed(KEY_LEFT) || pressed(KEY_A)) section = (section + kSectionCount - 1) % kSectionCount;
        if (pressed(KEY_RIGHT) || pressed(KEY_D)) section = (section + 1) % kSectionCount;
        for (int k = 0; k < kSectionCount; ++k)
            if (IsKeyPressed(KEY_ONE + k)) section = k;
        if (IsKeyPressed(KEY_TAB)) param = (param + 1) % 3;
        if (pressed(KEY_EQUAL) || pressed(KEY_KP_ADD)) {
            if (param == 0) s.floor = std::min(20, s.floor + 1);
            if (param == 1) s.incursion = std::min(99, s.incursion + 1);
            if (param == 2) s.level = std::min(99, s.level + 1);
        }
        if (pressed(KEY_MINUS) || pressed(KEY_KP_SUBTRACT)) {
            if (param == 0) s.floor = std::max(1, s.floor - 1);
            if (param == 1) s.incursion = std::max(1, s.incursion - 1);
            if (param == 2) s.level = std::max(1, s.level - 1);
        }
        if (IsKeyPressed(KEY_R)) s = Stats{};

        View view = buildView(section, s, selections[section]);
        int count = static_cast<int>(selectableIndices(view).size());
        if (count > 0) {
            int step = pressed(KEY_PAGE_DOWN) ? 10 : 1;
            if (pressed(KEY_DOWN) || pressed(KEY_S) || pressed(KEY_PAGE_DOWN))
                selections[section] = (selections[section] + step) % count;
            if (pressed(KEY_UP) || pressed(KEY_W) || pressed(KEY_PAGE_UP))
                selections[section] = (selections[section] - step + count * 2) % count;
        }

        int cols = std::max(20, (screenW - cellW) / cellW - 1);
        int rows = std::max(12, (screenH - cellH) / cellH - 1);
        TerminalScreen scr(cols, rows, cellW, cellH, font);
        scr.clear();
        drawScreen(scr, section, s, param, selections);

        BeginDrawing();
        ClearBackground(BLACK);
        scr.render(cellW, cellH);
        EndDrawing();
    }

    UnloadFont(font);
    CloseWindow();
    return 0;
}
