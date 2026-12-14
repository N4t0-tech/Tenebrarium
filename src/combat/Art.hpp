#pragma once

// Habilidades especiales (Arts). Cada clase tiene 3 base y 6 en su árbol (SkillTree.cpp);
// el jugador lleva 3 equipadas (Player::getAvailableArts()).
// La lógica de resolución está en CombatSystem::resolveArt().
// Para añadir una habilidad nueva: agregar valor AL FINAL (el guardado usa el número),
// caso en resolveArt() y entrada en SkillTree.cpp. Los huecos son habilidades retiradas.

#include <string>

enum class ArtEffect {
    GolpeDemoledor = 0,  // Guerrero: ATK*1.4 ignorando mitad de la DEF enemiga
    GritoDeGuerra = 1,   // Guerrero: +ATK durante 2 turnos
    EscudoTotal = 2,     // Guerrero: -70% en el próximo golpe recibido (consumible)
    BolaDeFuego = 3,     // Mago: daño mágico igual a ATK+10 a TODOS los enemigos
    Congelar = 4,        // Mago: enemigo objetivo pierde 1 PA en su próximo turno
    Drenaje = 5,         // Mago: daño + recupera HP igual al daño infligido
    DisparoDoble = 6,    // Ranger: 2 ataques normales seguidos al objetivo
    Trampa = 7,          // Ranger: daño retardado (se aplica al inicio del siguiente turno enemigo)
    Veneno = 8,          // Ranger: DoT 3 turnos (magnitud = ATK/3)
    LluviaEstelar = 9,   // Nato: ATK*1.5 raw dmg a TODOS los enemigos
    Creacion = 10,       // Nato: recupera 50% HP máximo
    PresenciaDivina = 11,// Nato: +ATK/2+5 por 3 turnos
    // Árbol de habilidades
    BerserkWarrior = 15, // Guerrero: +50% ATK y -30% DEF 3 turnos
    Fortaleza = 16,      // Guerrero: regenera 10% HP por turno 3 turnos
    Rayo = 17,           // Mago: ATK*1.8 ignora DEF
    TormentaArcana = 18, // Mago: ATK/2 a todos + congela
    EscudoArcano = 19,   // Mago: absorbe el próximo golpe
    LluviaFlechas = 20,  // Arquera: 3 flechas a enemigos al azar
    GolpeCritico = 21,   // Arquera (Tiro Certero): ATK*2.5
    Sombra = 22,         // Arquera (Paso Sombrío): esquiva el próximo golpe y contraataca
    Terremoto = 26,      // Guerrero: ATK*1.2 a todos
    Ejecutar = 27,       // Guerrero: ATK*1.5, x3 si el enemigo tiene <30% de vida
    Rompecorazas = 28,   // Guerrero: daño y -50% DEF del enemigo 3 turnos
    UltimoBastion = 29,  // Guerrero: no baja de 1 HP durante 2 turnos
    CadenaRayos = 30,    // Mago: rayo que salta a hasta 3 enemigos
    Meteoro = 31,        // Mago: ATK*2.2 a todos
    Maldicion = 32,      // Mago: enemigo recibe +30% de daño 3 turnos
    FlechaPerforante = 33, // Arquera: ATK*1.6 ignora DEF
    Red = 34,            // Arquera: enemigo -1 PA durante 2 turnos
    MarcaCazador = 35,   // Arquera: enemigo recibe +50% de daño 3 turnos
    LanzaLuz = 39,       // Nato: ATK*2.0 ignora mitad DEF
    Bendicion = 40,      // Nato: regenera vida y +DEF 3 turnos
    Exilio = 41,         // Nato: enemigo pierde sus turnos durante 2 turnos
    Supernova = 42,      // Nato: ATK*2.0 a todos ignora DEF
    Genesis = 43,        // Nato: revive con 50% de vida (una vez por combate)
    MundoNuevo = 44,     // Nato: cura 25%, quita efectos negativos y +2 PA
};

inline constexpr int kArtEffectCount = static_cast<int>(ArtEffect::MundoNuevo) + 1;

// Rangos de habilidad (sala de entrenamiento): I base, II +20% efecto,
// III +40% efecto y -25% de coste de maná.
inline constexpr int kMaxArtRank = 3;
inline int artRankBonusPct(int rank)      { return rank >= 3 ? 40 : rank == 2 ? 20 : 0; }
inline int artRankRequiredLevel(int rank) { return rank >= 3 ? 20 : rank == 2 ? 10 : 1; }
inline const char* artRankRoman(int rank) { return rank >= 3 ? "III" : rank == 2 ? "II" : "I"; }

struct Art {
    std::string name;
    int         apCost;
    int         manaCost;     // ya con el descuento del rango III
    ArtEffect   effect;
    std::string description;
    int         rank = 1;

    // Nombre con el rango cuando está mejorada: "Bola de Fuego II"
    std::string label() const {
        return rank > 1 ? name + " " + artRankRoman(rank) : name;
    }
};
