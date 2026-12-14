// GameSerializer — serialización/deserialización del estado completo del juego.
// Formato: texto plano, un campo por línea o separados por espacios.
//   Cabecera: "1\n" (número de versión — si cambia el formato, incrementar aquí y en load)
//   Strings: se guardan con prefijo de longitud ("5 hola " en vez de "hola") para
//            soportar strings con espacios (wstr/rstr).
// El archivo se guarda en <directorio_ejecutable>/saves/save.dat.
// Para añadir un campo nuevo: añadirlo al final de save() y load() para no romper
// partidas guardadas existentes con versiones anteriores.

#include "GameSerializer.hpp"
#include "Game.hpp"
#include "world/DungeonPopulator.hpp"
#include <raylib.h>
#include <algorithm>
#include <fstream>
#include <filesystem>
#include <sstream>

// ─── helpers ──────────────────────────────────────────────────────────────────

std::string GameSerializer::savePath()
{
    return std::string(GetApplicationDirectory()) + "saves/save.dat";
}

bool GameSerializer::hasSave()
{
    return std::ifstream(savePath()).good();
}

void GameSerializer::deleteSave()
{
    std::filesystem::remove(savePath());
}

void GameSerializer::wstr(std::ostream& o, const std::string& s)
{
    o << s.size() << ' ';
    o.write(s.data(), static_cast<std::streamsize>(s.size()));
    o << ' ';
}

bool GameSerializer::rstr(std::istream& in, std::string& s)
{
    size_t n;
    if (!(in >> n) || n > 100000) return false;
    char sp;
    in.get(sp);
    s.resize(n);
    return n == 0 || in.read(&s[0], static_cast<std::streamsize>(n)).good();
}

void GameSerializer::witem(std::ostream& o, const Item& item)
{
    wstr(o, item.name);
    wstr(o, item.description);
    o << static_cast<int>(item.type) << ' ' << item.value << ' '
      << item.slots << ' ' << item.statBonus << ' ' << item.quantity << ' ' << item.tier
      << ' ' << item.forges << '\n';
}

bool GameSerializer::ritem(std::istream& in, Item& item, int version)
{
    if (!rstr(in, item.name) || !rstr(in, item.description))
        return false;
    int t;
    if (!(in >> t >> item.value >> item.slots >> item.statBonus))
        return false;
    if (t < 0 || t > static_cast<int>(ItemType::Bomb))
        return false;
    item.type = static_cast<ItemType>(t);
    if (version >= 2) {
        if (!(in >> item.quantity))
            return false;
    } else {
        item.quantity = 1; // Default for version 1
    }
    if (version >= 11) {
        if (!(in >> item.tier) || item.tier < 1 || item.tier > kMaxItemTier)
            return false;
    } else if (item.type == ItemType::Weapon || item.type == ItemType::Armor) {
        item.tier = DungeonPopulator::tierForItemName(item.name);
    }
    if (version >= 15) {
        if (!(in >> item.forges) || item.forges < 0)
            return false;
    }
    return true;
}

static char glyphForTile(TileType t)
{
    switch (t) {
    case TileType::Wall:       return '#';
    case TileType::SecretWall: return '#';
    case TileType::Floor:      return '.';
    case TileType::Stairs:     return '>';
    }
    return ' ';
}

// ─── save ─────────────────────────────────────────────────────────────────────

void GameSerializer::save(Game& g)
{
    std::filesystem::create_directories(
        std::string(GetApplicationDirectory()) + "saves");

    std::ofstream f(savePath());
    if (!f || !g.player_)
        return;

    const bool inDungeon = (g.dungeon_ != nullptr);

    f << 15 << '\n'; // version 15: forjas por objeto
    f << (inDungeon ? 1 : 0) << '\n'; // lastPlace: 1 = mazmorra, 0 = pueblo

    // Player
    wstr(f, g.player_->name_);
    f << '\n' << static_cast<int>(g.player_->class_) << '\n';
    f << g.player_->level_ << ' ' << g.player_->xp_ << ' ' << g.player_->xpToNextLevel_ << ' '
      << g.player_->hp_ << ' ' << g.player_->maxHp_ << ' '
      << g.player_->mana_ << ' ' << g.player_->maxMana_ << ' '
      << g.player_->coins_ << ' ' << g.player_->dungeonFloor_ << ' '
      << g.player_->attack_ << ' ' << g.player_->defense_ << ' '
      << g.player_->baseAttack_ << ' ' << g.player_->baseDefense_ << ' '
      << g.player_->incursions_ << '\n';

    f << (g.player_->equippedWeapon_.has_value() ? 1 : 0) << '\n';
    if (g.player_->equippedWeapon_)
        witem(f, *g.player_->equippedWeapon_);

    f << (g.player_->equippedArmor_.has_value() ? 1 : 0) << '\n';
    if (g.player_->equippedArmor_)
        witem(f, *g.player_->equippedArmor_);

    const auto& invItems = g.player_->getInventory().items();
    f << invItems.size() << '\n';
    for (const auto& item : invItems)
        witem(f, item);

    if (inDungeon)
    {
        auto acc = g.dungeon_->lock();

        // Map
        f << acc.map().width() << ' ' << acc.map().height() << '\n';
        Position pp = acc.playerPos();
        f << pp.x << ' ' << pp.y << '\n';
        for (int y = 0; y < acc.map().height(); y++) {
            for (int x = 0; x < acc.map().width(); x++) {
                const Tile& t = acc.map().at(x, y);
                f << static_cast<int>(t.type) << ' '
                  << static_cast<int>(t.explored) << ' '
                  << static_cast<int>(t.visible);
                f << (x < acc.map().width() - 1 ? ' ' : '\n');
            }
        }

        // World enemies
        f << acc.enemies().size() << '\n';
        for (const auto& we : acc.enemies())
            f << we.pos.x << ' ' << we.pos.y << ' '
              << we.spawnPos.x << ' ' << we.spawnPos.y << ' '
              << static_cast<int>(we.type) << ' '
              << static_cast<int>(we.alive) << ' '
              << static_cast<int>(we.isBoss) << '\n';

        // World chests
        f << acc.chests().size() << '\n';
        for (const auto& ch : acc.chests()) {
            f << ch.pos.x << ' ' << ch.pos.y << ' '
              << static_cast<int>(ch.opened) << ' '
              << static_cast<int>(ch.isMimic) << ' '
              << static_cast<int>(ch.loot) << ' '
              << ch.coins << ' ';
            witem(f, ch.item);
        }

        // Locked door
        f << static_cast<int>(acc.lockedDoorExists()) << ' ';
        if (acc.lockedDoorExists())
            f << acc.lockedDoorPos().x << ' ' << acc.lockedDoorPos().y << ' '
              << static_cast<int>(acc.lockedDoorOpen());
        f << '\n';

        // Stairs
        f << acc.stairsPos().x << ' ' << acc.stairsPos().y << '\n';

        // Stairs up (v5)
        f << static_cast<int>(acc.stairsUpExists()) << ' ';
        if (acc.stairsUpExists())
            f << acc.stairsUpPos().x << ' ' << acc.stairsUpPos().y;
        f << '\n';
    }

    // Tienda del pueblo
    f << g.shopStock_.size() << '\n';
    for (const auto& s : g.shopStock_) {
        f << static_cast<int>(s.sold) << ' ' << s.price << ' ';
        witem(f, s.item);
    }

    // Quests
    f << (g.dungeon_ ? g.dungeon_->enemiesKilled : 0) << ' '
      << (g.dungeon_ ? g.dungeon_->chestsOpened : 0) << '\n';
    f << g.quests_.size() << '\n';
    for (const auto& q : g.quests_) {
        f << static_cast<int>(q.status) << ' ' << q.objectives.size();
        for (const auto& obj : q.objectives)
            f << ' ' << static_cast<int>(obj.completed);
        f << '\n';
    }

    // Bestiary
    f << kBestiaryEntryCount << '\n';
    for (const auto& be : g.bestiary_)
        f << be.kills << ' ' << be.encountered << ' '
          << be.firstSeenFloor << ' ' << be.discovered << '\n';

    // HUD layout
    f << static_cast<int>(g.hudLayout_) << '\n';

    // Árbol de habilidades desbloqueadas (v6)
    const auto& skills = g.player_->getUnlockedSkills();
    f << skills.size() << '\n';
    for (const auto& us : skills)
        f << us.tier << ' ' << us.choiceIdx << '\n';
    f << static_cast<int>(g.player_->hasPendingSkillUnlock()) << '\n';

    // Habilidades equipadas (v12)
    const auto& equipped = g.player_->getEquippedArts();
    f << equipped.size() << '\n';
    for (ArtEffect e : equipped)
        f << static_cast<int>(e) << ' ';
    f << '\n';

    // Rangos de habilidad (v13): solo las mejoradas
    std::vector<std::pair<int, int>> ranks;
    for (int e = 0; e < kArtEffectCount; e++) {
        int rank = g.player_->getArtRank(static_cast<ArtEffect>(e));
        if (rank > 1) ranks.push_back({ e, rank });
    }
    f << ranks.size() << '\n';
    for (const auto& [e, rank] : ranks)
        f << e << ' ' << rank << '\n';

    // Trampas y HP restante de enemigos (v7)
    if (inDungeon) {
        auto acc = g.dungeon_->lock();
        f << acc.traps().size() << '\n';
        for (const auto& t : acc.traps())
            f << t.pos.x << ' ' << t.pos.y << '\n';
        for (const auto& we : acc.enemies())
            f << we.remainingHp << ' ';
        f << '\n';
    }

    // Hora del pueblo (v9)
    f << g.villageHour_ << '\n';
}

// ─── load ─────────────────────────────────────────────────────────────────────

bool GameSerializer::load(Game& g)
{
    std::ifstream f(savePath());
    if (!f) return false;

    int version;
    if (!(f >> version) || version < 1 || version > 15)
        return false;

    // v5+: lastPlace (1 = mazmorra, 0 = pueblo). v1-4 siempre mazmorra.
    int inDungeon = 1;
    if (version >= 5) {
        if (!(f >> inDungeon)) return false;
    }

    // Player
    std::string name;
    if (!rstr(f, name)) return false;
    int cls;
    if (!(f >> cls)) return false;

    int level, xp, xpNext, hp, maxHp, mana, maxMana, coins, floor,
        atk, def, baseAtk, baseDef;
    if (!(f >> level >> xp >> xpNext >> hp >> maxHp >> mana >> maxMana
            >> coins >> floor >> atk >> def >> baseAtk >> baseDef))
        return false;

    int incursions = 1; // v1-4 no guardaba incursiones
    if (version >= 5) {
        if (!(f >> incursions)) return false;
    }

    // v6-9 guardaban el enum con subclases: cada subclase pasa a su clase original.
    if (version >= 6 && version <= 9) {
        static const int kLegacyClass[8] = { 0, 0, 1, 1, 2, 2, 3, 4 };
        if (cls < 0 || cls > 7) return false;
        cls = kLegacyClass[cls];
    }
    // El valor 3 pertenecía a una clase retirada: esos guardados ya no son válidos.
    if (cls != 0 && cls != 1 && cls != 2 && cls != 4) return false;
    PlayerClass playerClass = static_cast<PlayerClass>(cls);
    g.player_ = std::make_unique<Player>(name, playerClass);
    g.player_->level_          = level;
    g.player_->xp_             = xp;
    g.player_->xpToNextLevel_  = xpNext;
    g.player_->hp_             = hp;
    g.player_->maxHp_          = maxHp;
    g.player_->mana_           = mana;
    g.player_->maxMana_        = maxMana;
    g.player_->coins_          = coins;
    g.player_->dungeonFloor_   = floor;
    g.player_->attack_         = atk;
    g.player_->defense_        = def;
    g.player_->baseAttack_     = baseAtk;
    g.player_->baseDefense_    = baseDef;
    g.player_->incursions_     = incursions;

    int hasWeapon;
    if (!(f >> hasWeapon)) return false;
    if (hasWeapon) {
        Item w;
        if (!ritem(f, w, version)) return false;
        g.player_->equippedWeapon_ = w;
    }

    int hasArmor;
    if (!(f >> hasArmor)) return false;
    if (hasArmor) {
        Item a;
        if (!ritem(f, a, version)) return false;
        g.player_->equippedArmor_ = a;
    }

    size_t invCount;
    if (!(f >> invCount)) return false;
    for (size_t i = 0; i < invCount; i++) {
        Item item;
        if (!ritem(f, item, version)) return false;
        g.player_->getInventory().addItem(item);
    }

    // Recreate dungeon (solo si el save estaba en la mazmorra)
    std::atomic_store(&g.dungeon_, inDungeon ? std::make_shared<Dungeon>()
                                             : std::shared_ptr<Dungeon>{});

    if (inDungeon)
    {
        // Map
        int mapW, mapH, px, py;
        if (!(f >> mapW >> mapH >> px >> py)) return false;

        {
            auto acc = g.dungeon_->lock();
            auto& map = acc.map();
            map = Map(mapW, mapH);
            acc.setPlayerPos(px, py);
            for (int y = 0; y < mapH; y++) {
                for (int x = 0; x < mapW; x++) {
                    int type, explored, visible;
                    if (!(f >> type >> explored >> visible)) return false;
                    Tile& t = map.at(x, y);
                    t.type     = static_cast<TileType>(type);
                    t.glyph    = glyphForTile(t.type);
                    t.explored = explored;
                    t.visible  = visible;
                }
            }
            map.updateFov();
        }

        // World enemies
        size_t enemyCount;
        if (!(f >> enemyCount)) return false;
        {
            auto acc = g.dungeon_->lock();
            auto& enemies = acc.enemies();
            enemies.resize(enemyCount);
            for (auto& we : enemies) {
                int type, alive, boss;
                if (!(f >> we.pos.x >> we.pos.y >> we.spawnPos.x >> we.spawnPos.y
                        >> type >> alive >> boss))
                    return false;
                we.type   = static_cast<EnemyType>(type);
                if (type < 0 || type >= kBestiaryEntryCount)
                    we.type = EnemyType::Goblin;
                we.alive  = alive;
                we.isBoss = boss;
            }
        }

        // World chests
        size_t chestCount;
        if (!(f >> chestCount)) return false;
        {
            auto acc = g.dungeon_->lock();
            auto& chests = acc.chests();
            chests.resize(chestCount);
            for (auto& ch : chests) {
                int opened, loot;
                if (!(f >> ch.pos.x >> ch.pos.y >> opened))
                    return false;
                ch.opened = opened;
                if (version >= 3) {
                    int mimic;
                    if (!(f >> mimic)) return false;
                    ch.isMimic = mimic != 0;
                }
                if (!(f >> loot >> ch.coins)) return false;
                ch.loot   = static_cast<ChestLoot>(loot);
                if (!ritem(f, ch.item, version)) return false;
            }
        }

        // Locked door
        int ldExists;
        if (!(f >> ldExists)) return false;
        {
            auto acc = g.dungeon_->lock();
            acc.self.lockedDoorExists_ = ldExists;
            acc.self.lockedDoorOpen_   = false;
            if (acc.lockedDoorExists()) {
                int ldOpen;
                if (!(f >> acc.self.lockedDoorPos_.x >> acc.self.lockedDoorPos_.y >> ldOpen))
                    return false;
                acc.self.lockedDoorOpen_ = ldOpen;
            }
        }

        // Stairs
        Position stairsPos;
        if (!(f >> stairsPos.x >> stairsPos.y)) return false;
        {
            auto acc = g.dungeon_->lock();
            acc.self.stairsPos_ = stairsPos;
        }

        // Stairs up (v5)
        if (version >= 5) {
            int suExists;
            if (!(f >> suExists)) return false;
            auto acc = g.dungeon_->lock();
            acc.self.stairsUpExists_ = suExists != 0;
            if (acc.stairsUpExists()) {
                if (!(f >> acc.self.stairsUpPos_.x >> acc.self.stairsUpPos_.y))
                    return false;
            }
        }
    }

    // Tienda del pueblo: el bloque "shop del piso" solo existía en v1-4.
    if (version < 5 && inDungeon) {
        int shopEx;
        if (!(f >> shopEx)) return false;
        if (shopEx) {
            // Consumir datos del shop del piso (ya no se usa en el pueblo hub).
            int x, y, rx, ry, rw, rh;
            if (!(f >> x >> y >> rx >> ry >> rw >> rh)) return false;
        }
    }
    size_t shopCount;
    if (!(f >> shopCount)) return false;
    g.shopStock_.resize(shopCount);
    for (auto& s : g.shopStock_) {
        int sold;
        if (!(f >> sold >> s.price)) return false;
        s.sold = sold;
        if (!ritem(f, s.item, version)) return false;
        // Antes de v14 los paquetes de 3 tenían precio por paquete
        if (version < 14 && s.item.quantity > 1)
            s.price = std::max(1, s.price / s.item.quantity);
    }

    // Quests
    int savedKilled = 0, savedChests = 0;
    if (!(f >> savedKilled >> savedChests)) return false;
    size_t questCount;
    if (!(f >> questCount)) return false;
    g.initQuests();
    if (g.dungeon_) {
        g.dungeon_->enemiesKilled = savedKilled;
        g.dungeon_->chestsOpened  = savedChests;
    }
    for (size_t i = 0; i < std::min(questCount, g.quests_.size()); i++) {
        int status, objCount;
        if (!(f >> status >> objCount)) return false;
        g.quests_[i].status = static_cast<QuestStatus>(status);
        for (int j = 0; j < objCount && j < static_cast<int>(g.quests_[i].objectives.size()); j++) {
            int completed;
            if (!(f >> completed)) return false;
            g.quests_[i].objectives[j].completed = completed;
        }
    }

    // Bestiary (version 4+)
    g.initBestiary();
    if (version >= 4) {
        int bc;
        if (!(f >> bc)) return false;
        for (int i = 0; i < bc && i < kBestiaryEntryCount; i++) {
            int kills, encountered, firstSeen, discovered;
            if (!(f >> kills >> encountered >> firstSeen >> discovered))
                return false;
            g.bestiary_[i].kills = kills;
            g.bestiary_[i].encountered = encountered;
            g.bestiary_[i].firstSeenFloor = firstSeen;
            g.bestiary_[i].discovered = discovered != 0;
        }
    }

    // HUD
    int hud;
    if (!(f >> hud)) return false;
    g.hudLayout_ = static_cast<HudLayout>(hud);

    // Árbol de habilidades (v6)
    if (version >= 6 && g.player_) {
        size_t skillCount;
        if (!(f >> skillCount)) return false;
        for (size_t i = 0; i < skillCount; i++) {
            int tier, choiceIdx;
            if (!(f >> tier >> choiceIdx)) return false;
            // Antes de v8 los árboles tenían otro orden: esas elecciones se
            // descartan y el jugador vuelve a elegir con el árbol nuevo.
            if (version >= 8)
                g.player_->unlockSkill(tier, choiceIdx);
        }
        int pending;
        if (!(f >> pending)) return false;
    }

    // Habilidades equipadas (v12); antes se llevaban siempre las 3 base
    if (version >= 12 && g.player_) {
        size_t count;
        if (!(f >> count) || count > static_cast<size_t>(Player::kEquippedArtSlots)) return false;
        for (size_t i = 0; i < count; i++) {
            int e;
            if (!(f >> e) || e < 0 || e > static_cast<int>(ArtEffect::MundoNuevo)) return false;
            g.player_->equipArt(static_cast<int>(i), static_cast<ArtEffect>(e));
        }
    }

    // Rangos de habilidad (v13)
    if (version >= 13 && g.player_) {
        size_t count;
        if (!(f >> count) || count > static_cast<size_t>(kArtEffectCount)) return false;
        for (size_t i = 0; i < count; i++) {
            int e, rank;
            if (!(f >> e >> rank) || e < 0 || e >= kArtEffectCount || rank < 1 || rank > kMaxArtRank)
                return false;
            for (int r = 1; r < rank; r++)
                g.player_->upgradeArt(static_cast<ArtEffect>(e));
        }
    }
    if (g.player_)
        g.player_->refreshPendingSkillUnlock();

    // Trampas y HP restante de enemigos (v7)
    if (version >= 7 && g.dungeon_) {
        auto acc = g.dungeon_->lock();
        size_t trapCount;
        if (!(f >> trapCount)) return false;
        acc.traps().resize(trapCount);
        for (auto& t : acc.traps())
            if (!(f >> t.pos.x >> t.pos.y)) return false;
        for (auto& we : acc.enemies())
            if (!(f >> we.remainingHp)) return false;
    }

    // Hora del pueblo (v9); partidas anteriores empiezan por la mañana
    g.villageHour_ = kStartHour;
    if (version >= 9) {
        float hour;
        if (!(f >> hour)) return false;
        g.villageHour_ = advanceHour(hour, 0.0f);
    }

    // Restore runtime state
    g.combat_.reset();
    g.combatWorldEnemyIdx_ = -1;
    g.combatEnemyIndices_.clear();
    g.pendingCombatEnemy_  = -1;
    g.village_.reset();
    g.villageMenu_ = VillageMenu::None;
    g.villageConfirmDescend_ = false;
    g.villageMessage_.clear();
    g.villageMessageEndTime_ = 0.0;
    if (inDungeon) {
        g.dungeon_->message.clear();
        g.state_.store(GameState::Exploration);
    } else {
        std::atomic_store(&g.dungeon_, std::shared_ptr<Dungeon>{});
        g.village_ = std::make_unique<VillageLayout>(buildVillage());
        if (g.player_)
            g.village_->map.setPlayerPos(g.village_->spawn.x, g.village_->spawn.y);
        g.state_.store(GameState::Village);
    }

    return true;
}
