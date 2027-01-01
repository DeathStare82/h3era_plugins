// MV_SpellsExtender: computer players cast the Multiverse "Recall" (spell 4, in place of Disguise).
//
// The human side of Recall is an ERM script (The Multiverse - 11. Spell of Adventure, !?MG0 / !?MG1): the hero
// picks an own hero, it is put next to him with !!HE:P, and the caster pays the movement points of
// FU(DSP - Calculate the movement points to teleporting hero). The game's own computer player never casts
// Disguise (its only adventure spells are Summon Boat, Fly and Water Walk, 0x42FD47 / 0x430A93), so this file
// decides for the computer players, with the same rules and the same daily count as the script.
//
// When: at the start of a computer player's turn (ERA event OnEveryDay, once for each of its heroes), and after one
// of its heroes has visited an object (the game's object visit 0x4A8160, after it returned).
//
// Recall is only worth its mana and the caster's movement when bringing the hero makes the caster stronger, so a
// hero is brought only when ALL of these hold:
//   1. There is something to gain for the caster (at least one of):
//      - troops that fit his army without hurting its morale: the same creature, or a creature of a town (faction)
//        his army already has, never undead into a living army or the other way round (army_gain_percent);
//      - artifacts he can wear in empty slots (artifact_gain, their price);
//      - spells the two can teach each other through the mod's Training skill (the game's Scholar: the highest
//        Scholar level of the two, each learner limited by his own Wisdom) (spell_gain, sum of spell levels).
//   2. The hero is not busy exploring: few things to pick up or capture near him, little unexplored land around
//      him (explore_radius / explore_pickups / explore_fog_percent).
//   3. The caster keeps enough mana for the battles: after Recall he still has mana_reserve_casts times the cost
//      of his most expensive battle spell.
//   4. Not too many heroes in one place: per_player_day Recalls a day for each computer player, no Recall when
//      nearby_heroes own heroes already stand near the caster, every hero is brought at most once a day.
//   5. The script's own rules: the daily count by mastery, the movement cost, a free tile next to the caster.
// Among the heroes that pass, the one with the most gain per movement point is brought. As for a human player,
// that is all: the game's own AI decides whether the two meet and what they exchange. Only with "transfer" = 1
// the troops that fit, the artifacts and the spells go to the caster at once.
#include "MvSpells.h"
#include <cstdio>
#include <cstring>

namespace mvs
{
namespace
{
constexpr UINT ACTIVE_PLAYER = 0x69CCF4;  // INT32: the player whose turn it is
constexpr UINT ADV_MANAGER = 0x6992B8;    // H3AdventureManager *
constexpr UINT TELEPORT_HERO = 0x41DAB0;  // thiscall(advManager, hero, mixed position, 0x67775C, 0, 1, 0), as !!HE:P
constexpr UINT TELEPORT_ARGUMENT = 0x67775C;
constexpr UINT OBJECT_VISIT = 0x4A8160;   // thiscall(advManager, hero, cell, mixed position, human)
constexpr UINT SCHOLAR_EXCHANGE = 0x4A25B0; // fastcall(hero, hero): the Scholar (Training) part of a meeting
constexpr UINT SPECIAL_GROUND = 0x4FD470; // thiscall(cell) -> object type of the special ground there (as !!TR:G)
constexpr UINT CURRENT_DAY = 0x7103D2;    // WoG, cdecl: the day number ERM's "c" gives
constexpr UINT CREATURE_COUNT = 0x4A1657; // INT32: WoG's number of creatures
constexpr UINT SPELL_COST = 0x4E54B0;     // thiscall(hero, spell, army, land) -> mana
constexpr UINT HERO_LAND = 0x4E5210;      // thiscall(hero) -> land under the hero
constexpr UINT REMOVE_MANA = 0x4D9540;    // thiscall(hero, mana)
constexpr UINT TILE_VISION = 0x698A48;    // H3TileVision * (2 bytes a tile, in the order of the map tiles)

constexpr INT32 OBJ_ARTIFACT = 5, OBJ_PANDORA = 6, OBJ_BOAT = 8, OBJ_CAMPFIRE = 12, OBJ_DWELLING = 17,
                OBJ_DWELLING4 = 20, OBJ_FLOTSAM = 29, OBJ_HERO = 34, OBJ_LIGHTHOUSE = 42, OBJ_MINE = 53,
                OBJ_RESOURCE = 79, OBJ_SEA_CHEST = 82, OBJ_SURVIVOR = 86, OBJ_SCROLL = 93, OBJ_TOWN = 98,
                OBJ_TREASURE_CHEST = 101;
constexpr INT32 LAND_WATER = 8, LAND_ROCK = 9;
constexpr UINT8 ACCESS_BLOCKED = 0x01, ACCESS_ENTRANCE = 0x10;
constexpr INT32 ART_SPELLBOOK = 0, ART_PARROT = 192, ART_RUNE = 239;
constexpr INT32 SKILL_WISDOM = 7, SKILL_FIRE = 14, SKILL_AIR = 15, SKILL_WATER = 16, SKILL_EARTH = 17,
                SKILL_SCHOLAR = 18;
constexpr INT32 GROUND_MAGIC_PLAINS = 46, GROUND_FIERY = 226, GROUND_LUCID = 228, GROUND_CLOUDS = 229,
                GROUND_ROCKLANDS = 231;
constexpr UINT32 CREATURE_UNDEAD = 0x40000;
constexpr INT32 NEARBY = 3; // tiles around the caster that count as "the same place"

// Objects after which nothing is decided: the hero may go on walking through them (garrisons, gates, border
// guards, quest guards, events), or they moved him (monoliths, gates, whirlpools), or it was a meeting / a boat.
const INT32 SKIP_VISIT[] = {8, 9, 26, 33, 34, 43, 44, 45, 103, 111, 212, 215, 219};
// Hero body slots whose artifacts may change hands: not the war machines (13..16) and the spell book (17).
const INT32 ARTIFACT_SLOTS[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 18};

struct Settings
{
    bool enabled = true;
    INT32 spell = 4;
    bool turnStart = true;
    bool objectVisit = true;
    INT32 minDistance = 6;
    INT32 maxPercent = 100;
    INT32 maxMovePercent = 50;
    INT32 armyGainPercent = 20;
    INT32 artifactGain = 3000;
    INT32 spellGain = 3;
    INT32 spellMinLevel = 2;
    bool mixFactions = false;
    INT32 exploreRadius = 6;
    INT32 explorePickups = 2;
    INT32 exploreFogPercent = 25;
    INT32 manaReserveCasts = 2;
    INT32 perPlayerDay = 1;
    INT32 nearbyHeroes = 1;
    bool transfer = false;
    bool message = false;
    std::string costFunction = "DSP - Calculate the movement points to teleporting hero";
    std::string messageText;
};
Settings settings;
bool busy = false; // a Recall is being done (the teleport must not start another one)

INT32 ReadSetting(const char *key, INT32 fallback)
{
    bool found = false;
    const char *text = EraJS::read((std::string("mv_spells_recall_ai.") + key).c_str(), found);
    INT32 value = fallback;
    if (found && text && !EraJS::ParseNumber(text, value))
    {
        Log("  recall_ai: \"%s\": \"%s\" is not a whole number, %d is used", key, text, fallback);
        value = fallback;
    }
    return value;
}

std::string ReadText(const char *key, const std::string &fallback)
{
    bool found = false;
    const char *text = EraJS::read((std::string("mv_spells_recall_ai.") + key).c_str(), found);
    return found && text ? std::string(text) : fallback;
}

INT32 CellIndex(INT32 x, INT32 y, INT32 z)
{
    H3Main *main = H3Main::Get();
    if (!main)
        return -1;
    const H3MainSetup &setup = main->mainSetup;
    const INT32 size = setup.mapSize;
    if (x < 0 || y < 0 || x >= size || y >= size || z < 0 || z > (setup.hasUnderground ? 1 : 0))
        return -1;
    return (z * size + y) * size + x;
}

H3MapItem *Cell(INT32 x, INT32 y, INT32 z)
{
    const INT32 index = CellIndex(x, y, z);
    return index < 0 ? nullptr : H3Main::Get()->mainSetup.mapitems + index;
}

bool Wears(const H3Hero *hero, INT32 artifact)
{
    for (INT32 i = 0; i < 19; ++i)
        if (hero->bodyArtifacts[i].id == artifact)
            return true;
    return false;
}

INT32 Distance(const H3Hero *a, const H3Hero *b)
{
    if (a->z != b->z)
        return 9999;
    const INT32 dx = a->x > b->x ? a->x - b->x : b->x - a->x;
    const INT32 dy = a->y > b->y ? a->y - b->y : b->y - a->y;
    return dx > dy ? dx : dy;
}

INT32 CurrentDay()
{
    return CDECL_0(INT32, CURRENT_DAY);
}

// The same names the script uses (SN:W / i^...^ variables, kept in the savegame by ERA).
std::string CountKey(INT32 hero, INT32 spell, INT32 day)
{
    char key[96];
    std::snprintf(key, sizeof(key), "The number of times the hero %d cast spell %d in %d", hero, spell, day);
    return key;
}
std::string BroughtKey(INT32 hero)
{
    char key[64];
    std::snprintf(key, sizeof(key), "MVS recall: hero %d brought on day", hero);
    return key;
}
std::string PlayerKey(INT32 player, INT32 day)
{
    char key[64];
    std::snprintf(key, sizeof(key), "MVS recall: player %d, day %d", player, day);
    return key;
}
INT32 Assoc(const std::string &key)
{
    return Era::GetAssocVarIntValue ? Era::GetAssocVarIntValue(key.c_str()) : 0;
}
void SetAssoc(const std::string &key, INT32 value)
{
    if (Era::SetAssocVarIntValue)
        Era::SetAssocVarIntValue(key.c_str(), value);
}

BYTE *SpellEntry(INT32 spell)
{
    return reinterpret_cast<BYTE *>(H3Spell::Get()) + 0x88 * spell;
}
INT32 SpellLevel(INT32 spell)
{
    return *reinterpret_cast<INT32 *>(SpellEntry(spell) + 0x18);
}

// Mastery as the script counts it for the daily limit: the school skill, expert with the Ancient Rune (239) or on
// the school's special ground (46 Magic Plains for all). The school is the spell table's (Recall = water).
INT32 Mastery(const H3Hero *hero, INT32 spell, H3MapItem *cell)
{
    const INT32 school = *reinterpret_cast<const INT32 *>(SpellEntry(spell) + 0x1C);
    const INT32 ground = cell ? THISCALL_1(INT32, SPECIAL_GROUND, cell) : 0;
    const bool rune = Wears(hero, ART_RUNE);
    struct School
    {
        INT32 bit, skill, ground;
    };
    const School schools[] = {{1, SKILL_AIR, GROUND_CLOUDS},
                              {2, SKILL_FIRE, GROUND_FIERY},
                              {4, SKILL_WATER, GROUND_LUCID},
                              {8, SKILL_EARTH, GROUND_ROCKLANDS}};
    INT32 best = 0;
    for (const School &s : schools)
    {
        if (!(school & s.bit))
            continue;
        INT32 level = hero->secSkill[s.skill];
        if (rune || ground == s.ground || ground == GROUND_MAGIC_PLAINS)
            level = 3;
        if (level > best)
            best = level;
    }
    return best < 0 ? 0 : best > 3 ? 3 : best;
}

INT32 CreatureCount()
{
    const INT32 n = *reinterpret_cast<const INT32 *>(CREATURE_COUNT);
    return n >= 145 && n <= 4096 ? n : 197;
}
const H3CreatureInformation *Creature(INT32 type)
{
    const H3CreatureInformation *info = H3CreatureInformation::Get();
    return info && type >= 0 && type < CreatureCount() ? &info[type] : nullptr;
}

// Army value: the creatures' AI value x number (the game's own measure of strength).
long long StackValue(INT32 type, INT32 count)
{
    const H3CreatureInformation *info = Creature(type);
    return info && count > 0 ? static_cast<long long>(info->aiValue) * count : 0;
}
long long ArmyValue(const H3Hero *hero)
{
    long long value = 0;
    for (INT32 i = 0; i < 7; ++i)
        value += StackValue(hero->army.type[i], hero->army.count[i]);
    return value;
}

// ---------------------------------------------------------------------------------------------------------------
// What the caster would get from the hero
// ---------------------------------------------------------------------------------------------------------------
struct TroopMove
{
    INT32 from, to, type, count;
};
struct ArtifactMove
{
    INT32 from, to;
};
struct Gain
{
    long long army = 0;    // AI value of the troops that fit
    long long artifacts = 0; // price of the artifacts the caster can wear
    INT32 spells = 0;        // spell levels the caster learns (+ half of what the other one learns)
    std::vector<TroopMove> troops;
    std::vector<ArtifactMove> artifactMoves;
};

// Troops of the hero that the caster takes without hurting his morale: the same creature, or a creature of a town
// his army already has (the game lowers morale for every further town), and never undead with living troops.
void PlanTroops(const H3Hero *caster, const H3Hero *hero, Gain &gain)
{
    INT32 type[7], count[7];
    bool town[64] = {};
    bool anyTown = false, undead = false, living = false;
    INT32 stacks = 0;
    for (INT32 i = 0; i < 7; ++i)
    {
        type[i] = caster->army.type[i];
        count[i] = caster->army.count[i];
        const H3CreatureInformation *info = Creature(type[i]);
        if (!info || count[i] <= 0)
            continue;
        const INT32 t = info->town + 1; // neutral (-1) counts as a town of its own
        if (t >= 0 && t < 64)
            town[t] = anyTown = true;
        (info->flags & CREATURE_UNDEAD ? undead : living) = true;
    }
    for (INT32 i = 0; i < 7; ++i)
        stacks += hero->army.type[i] >= 0 && hero->army.count[i] > 0 ? 1 : 0;
    INT32 left = stacks;
    for (INT32 from = 0; from < 7; ++from)
    {
        const INT32 t = hero->army.type[from];
        const INT32 n = hero->army.count[from];
        const H3CreatureInformation *info = Creature(t);
        if (!info || n <= 0)
            continue;
        INT32 same = -1, empty = -1;
        for (INT32 to = 0; to < 7; ++to)
        {
            if (same < 0 && type[to] == t && count[to] > 0)
                same = to;
            if (empty < 0 && (type[to] < 0 || count[to] <= 0))
                empty = to;
        }
        if (same < 0)
        {
            const bool isUndead = (info->flags & CREATURE_UNDEAD) != 0;
            const INT32 faction = info->town + 1;
            const bool knownTown = faction >= 0 && faction < 64 && town[faction];
            const bool mixesLife = isUndead ? living : undead;
            if (empty < 0 || mixesLife || (!settings.mixFactions && anyTown && !knownTown))
                continue;
        }
        const INT32 to = same >= 0 ? same : empty;
        const INT32 move = left <= 1 ? n - 1 : n; // the hero keeps at least one creature
        if (move <= 0)
            continue;
        type[to] = t;
        count[to] = (same >= 0 ? count[to] : 0) + move;
        if (move == n)
            --left;
        gain.troops.push_back({from, to, t, move});
        gain.army += StackValue(t, move);
    }
}

// Artifacts the hero wears that the caster can put into an empty slot (combination artifacts stay where they are).
void PlanArtifacts(H3Hero *caster, const H3Hero *hero, Gain &gain)
{
    const H3ArtifactSetup *setup = H3ArtifactSetup::Get();
    if (!setup)
        return;
    bool taken[19] = {};
    for (INT32 from : ARTIFACT_SLOTS)
    {
        const INT32 id = hero->bodyArtifacts[from].id;
        if (id <= ART_SPELLBOOK || id >= 1024 || INT32(setup[id].comboArtifactId) >= 0)
            continue;
        for (INT32 to : ARTIFACT_SLOTS)
        {
            if (taken[to] || caster->bodyArtifacts[to].id != -1 || !caster->CanPlaceArtifact(id, to))
                continue;
            taken[to] = true;
            gain.artifactMoves.push_back({from, to});
            gain.artifacts += setup[id].cost;
            break;
        }
    }
}

// The game's Scholar rule (0x4A25B0): both need a spell book, the higher Scholar level of the two counts, and each
// learner gets spells up to level min(his Wisdom, that Scholar level) + 2 that the other one knows (spells 0..69;
// MapObjects.cpp does the same for spells 70+ with pictures, so they count too).
INT32 LearnableLevels(const H3Hero *learner, const H3Hero *teacher, INT32 scholar)
{
    INT32 limit = learner->secSkill[SKILL_WISDOM] + 2;
    if (scholar + 2 < limit)
        limit = scholar + 2;
    INT32 levels = 0;
    for (INT32 spell = 0; spell < TableSize() && spell < MAX_SPELLS; ++spell)
    {
        if (spell >= HERO_SPELL_BYTES && !(hookBits & HOOK_SCHOLAR))
            break;
        if (spell >= HERO_SPELL_BYTES && !HasGraphics(spell))
            continue;
        if (!HeroLearned(teacher, spell) || HeroLearned(learner, spell))
            continue;
        const INT32 level = SpellLevel(spell);
        if (level <= limit && level >= settings.spellMinLevel)
            levels += level;
    }
    return levels;
}
void PlanSpells(const H3Hero *caster, const H3Hero *hero, Gain &gain)
{
    INT32 scholar = caster->secSkill[SKILL_SCHOLAR];
    if (hero->secSkill[SKILL_SCHOLAR] > scholar)
        scholar = hero->secSkill[SKILL_SCHOLAR];
    if (scholar <= 0 || !Wears(caster, ART_SPELLBOOK) || !Wears(hero, ART_SPELLBOOK))
        return;
    gain.spells = LearnableLevels(caster, hero, scholar) + LearnableLevels(hero, caster, scholar) / 2;
}

// ---------------------------------------------------------------------------------------------------------------
// Is the hero busy where he is?
// ---------------------------------------------------------------------------------------------------------------
bool IsWork(H3Main *main, H3MapItem *cell, INT32 owner)
{
    if (!(cell->access & ACCESS_ENTRANCE))
        return false; // count every object once, at its entrance
    switch (cell->objectType)
    {
    case OBJ_ARTIFACT:
    case OBJ_PANDORA:
    case OBJ_CAMPFIRE:
    case OBJ_FLOTSAM:
    case OBJ_RESOURCE:
    case OBJ_SEA_CHEST:
    case OBJ_SURVIVOR:
    case OBJ_SCROLL:
    case OBJ_TREASURE_CHEST:
        return true; // things to pick up (they are gone once taken)
    case OBJ_MINE:
    case OBJ_LIGHTHOUSE: {
        const UINT index = UINT(cell->setup);
        return index < main->minesLighthouses.Count() && main->minesLighthouses[index].owner != owner;
    }
    case OBJ_DWELLING:
    case OBJ_DWELLING4: {
        const UINT index = UINT(cell->setup);
        return index < main->dwellings.Count() && main->dwellings[index].ownerID != owner;
    }
    case OBJ_TOWN: {
        const UINT index = UINT(cell->setup);
        return index < main->towns.Count() && main->towns[index].owner != owner;
    }
    default:
        return false;
    }
}

bool IsExploring(const H3Hero *hero, INT32 owner, INT32 &work, INT32 &fogPercent)
{
    work = 0;
    fogPercent = 0;
    H3Main *main = H3Main::Get();
    const INT32 r = settings.exploreRadius;
    if (!main || r <= 0)
        return false;
    const UINT8 *vision = *reinterpret_cast<UINT8 *const *>(TILE_VISION);
    INT32 tiles = 0, fog = 0;
    for (INT32 y = hero->y - r; y <= hero->y + r; ++y)
        for (INT32 x = hero->x - r; x <= hero->x + r; ++x)
        {
            const INT32 index = CellIndex(x, y, hero->z);
            if (index < 0)
                continue;
            ++tiles;
            if (vision && !(vision[2 * index] & (1 << owner)))
                ++fog;
            if (IsWork(main, main->mainSetup.mapitems + index, owner))
                ++work;
        }
    fogPercent = tiles > 0 ? fog * 100 / tiles : 0;
    return work >= settings.explorePickups || fogPercent >= settings.exploreFogPercent;
}

// ---------------------------------------------------------------------------------------------------------------
// Costs
// ---------------------------------------------------------------------------------------------------------------

// FU(DSP - Calculate the movement points to teleporting hero) of "11. Spell of Adventure", line by line (used
// only when no script has that function).
INT32 CostLikeScript(const H3Hero *caster, const H3Hero *target)
{
    INT32 power = caster->primarySkill[2];
    if (power < 1)
        power = 1;
    const bool parrot = Wears(caster, ART_PARROT);
    long long gold = 0; // total price of the army / 10 (each creature's price divided first, as the script does)
    for (INT32 i = 0; i < 7; ++i)
        if (const H3CreatureInformation *info = Creature(target->army.type[i]))
            gold += static_cast<long long>(target->army.count[i]) * (info->cost.gold / 10);
    if (gold > 2000000000)
        gold = 2000000000;
    INT32 y6 = INT32(gold);
    char key[64];
    std::snprintf(key, sizeof(key), "Magic Enhancement Level of hero %d", caster->id);
    const INT32 scale = Assoc(key);
    if (scale == 2)
        y6 = y6 * 2 / 3;
    if (scale > 2)
        y6 /= scale - 1;
    const INT32 y9 = -20000000 / (y6 + 200000) + 100;
    const INT32 y10 = y9 - power;
    INT32 cost;
    if (y10 < 5)
    {
        const INT32 y11 = power - y9 + 25;
        cost = 400000 / y11 / y11 + 200;
    }
    else
    {
        const INT32 y11 = power - y9 + 3;
        cost = -100 * y11 + 1000;
    }
    if (parrot)
        cost = -(cost / 2) + cost;
    return cost;
}

INT32 MovementCost(const H3Hero *caster, const H3Hero *target)
{
    if (!settings.costFunction.empty())
    {
        const INT32 args[3] = {caster->id, target->id, 0};
        INT32 results[16] = {};
        if (CallErmFunction(settings.costFunction.c_str(), args, 3, results))
            return results[2];
        static bool told = false;
        if (!told)
        {
            told = true;
            Log("Recall (AI): no script has !?FU(%s), the same formula is computed here",
                settings.costFunction.c_str());
        }
    }
    return CostLikeScript(caster, target);
}

// Mana the caster keeps for battles: mana_reserve_casts x his most expensive battle spell (0 without one).
INT32 ManaReserve(H3Hero *hero, INT32 land)
{
    INT32 best = 0;
    for (INT32 spell = 0; spell < HERO_SPELL_BYTES; ++spell)
    {
        if (!hero->learnedSpells[spell] && !hero->availableSpell[spell])
            continue;
        if (!(*reinterpret_cast<UINT32 *>(SpellEntry(spell) + 0x0C) & 1))
            continue; // not a battle spell
        const INT32 cost = THISCALL_4(INT32, SPELL_COST, hero, spell, static_cast<void *>(nullptr), land);
        if (cost > 1000)
            continue; // the mod's scripts mark spells a hero must not use with a huge cost (03. AI use Spell)
        if (cost > best)
            best = cost;
    }
    return best * settings.manaReserveCasts;
}

// A free land tile next to (x, y, z): left and right first, as the script offers, then the other six.
bool FreeTileNear(INT32 x, INT32 y, INT32 z, INT32 &outX, INT32 &outY)
{
    const INT32 steps[8][2] = {{-1, 0}, {1, 0}, {0, 1}, {0, -1}, {-1, 1}, {1, 1}, {-1, -1}, {1, -1}};
    for (const auto &step : steps)
    {
        const INT32 nx = x + step[0], ny = y + step[1];
        H3MapItem *cell = Cell(nx, ny, z);
        if (!cell || cell->land == LAND_WATER || cell->land == LAND_ROCK)
            continue;
        if (cell->access & (ACCESS_BLOCKED | ACCESS_ENTRANCE))
            continue;
        if (cell->objectType == OBJ_HERO || cell->objectType == OBJ_BOAT)
            continue;
        outX = nx;
        outY = ny;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------------------------
// Doing it
// ---------------------------------------------------------------------------------------------------------------
void Transfer(H3Hero *caster, H3Hero *hero, const Gain &gain)
{
    for (const TroopMove &m : gain.troops)
    {
        if (hero->army.type[m.from] != m.type || hero->army.count[m.from] < m.count)
            continue;
        if (!caster->army.AddStack(m.type, m.count, m.to))
            continue;
        if (hero->army.count[m.from] == m.count)
            hero->army.Clear(m.from);
        else
            hero->army.count[m.from] -= m.count;
    }
    for (const ArtifactMove &m : gain.artifactMoves)
    {
        const H3Artifact artifact = hero->bodyArtifacts[m.from];
        if (artifact.id < 0 || caster->bodyArtifacts[m.to].id != -1 || !caster->CanPlaceArtifact(artifact.id, m.to))
            continue;
        hero->RemoveArtifact(m.from);
        caster->GiveArtifact(artifact, m.to);
    }
    if (gain.spells > 0)
        FASTCALL_2(void, SCHOLAR_EXCHANGE, caster, hero);
}

void Announce(const H3Hero *caster, const H3Hero *target, INT32 cost)
{
    if (!settings.message || !Era::ShowMessage)
        return;
    std::string text = settings.messageText.empty() ? std::string("{caster} -> {target} ({cost})")
                                                    : settings.messageText;
    const auto replace = [&text](const char *what, const std::string &with) {
        const size_t at = text.find(what);
        if (at != std::string::npos)
            text.replace(at, std::strlen(what), with);
    };
    replace("{caster}", caster->name);
    replace("{target}", target->name);
    replace("{cost}", std::to_string(cost));
    Era::ShowMessage(text.c_str());
}

// Decides for one hero and casts when it is worth it. Also used by !!FU(MVS_RecallAI).
bool Think(H3Hero *caster, bool humanToo, const char *when)
{
    if (!settings.enabled || busy || !caster)
        return false;
    H3Main *main = H3Main::Get();
    const INT32 owner = caster->owner;
    if (!main || owner < 0 || owner > 7 || owner != *reinterpret_cast<const INT32 *>(ACTIVE_PLAYER))
        return false;
    const H3Player &player = main->players[owner];
    if (player.isHuman && !humanToo)
        return false;
    const INT32 spell = settings.spell;
    if (spell < 0 || spell >= TableSize() || !HeroUsable(caster, spell) || !Wears(caster, ART_SPELLBOOK))
        return false;
    H3MapItem *here = Cell(caster->x, caster->y, caster->z);
    if (!here || here->land == LAND_WATER)
        return false;

    // 4. not too many in one place
    const INT32 day = CurrentDay();
    const std::string playerKey = PlayerKey(owner, day);
    if (Assoc(playerKey) >= settings.perPlayerDay)
        return false;
    INT32 companions = 0; // (not "near": windows.h defines near and far as empty words)
    for (INT32 i = 0; i < player.numberHeroes && i < 8; ++i)
    {
        const H3Hero *other = HeroById(player.heroIDs[i]);
        if (other && other != caster && other->owner == owner && Distance(caster, other) <= NEARBY)
            ++companions;
    }
    if (settings.nearbyHeroes > 0 && companions >= settings.nearbyHeroes)
        return false;

    // 5. the script's own rules: daily count, mana
    const INT32 mastery = Mastery(caster, spell, here);
    const INT32 limit = mastery < 2 ? 1 : mastery; // the script: basic or less 1, advanced 2, expert 3 a day
    const std::string countKey = CountKey(caster->id, spell, day);
    if (Assoc(countKey) >= limit)
        return false;
    const INT32 land = THISCALL_1(INT32, HERO_LAND, caster);
    const INT32 mana = THISCALL_4(INT32, SPELL_COST, caster, spell, static_cast<void *>(nullptr), land);
    // 3. mana for the battles
    const INT32 reserve = ManaReserve(caster, land);
    if (caster->spellPoints < mana + reserve)
        return false;
    const INT32 movement = caster->movement;
    if (movement <= 0)
        return false;
    const long long casterValue = ArmyValue(caster);
    if (casterValue <= 0)
        return false;

    H3Hero *best = nullptr;
    Gain bestGain;
    INT32 bestCost = 0, bestWork = 0, bestFog = 0;
    long long bestScore = -1;
    for (INT32 i = 0; i < player.numberHeroes && i < 8; ++i)
    {
        H3Hero *target = HeroById(player.heroIDs[i]);
        if (!target || target == caster || target->owner != owner)
            continue;
        H3MapItem *there = Cell(target->x, target->y, target->z);
        if (!there || there->objectType != OBJ_HERO)
            continue; // not standing on the map (e.g. in a town's garrison)
        if (there->land == LAND_WATER)
            continue; // in a boat
        if (target->objectBelow && target->objectTypeUnder == OBJ_TOWN)
            continue; // in a town: it may be guarding it
        if (Assoc(BroughtKey(target->id)) == day)
            continue; // brought once today already
        if (Distance(caster, target) < settings.minDistance)
            continue; // near enough to walk
        if (ArmyValue(target) * 100 > casterValue * settings.maxPercent)
            continue; // the caster should be the main hero

        // 1. something to gain
        Gain gain;
        PlanTroops(caster, target, gain);
        PlanArtifacts(caster, target, gain);
        PlanSpells(caster, target, gain);
        const bool armyWorth = settings.armyGainPercent > 0 && gain.army * 100 >= casterValue * settings.armyGainPercent;
        const bool artifactWorth = settings.artifactGain > 0 && gain.artifacts >= settings.artifactGain;
        const bool spellWorth = settings.spellGain > 0 && gain.spells >= settings.spellGain;
        if (!armyWorth && !artifactWorth && !spellWorth)
            continue;
        // 2. not busy exploring
        INT32 work = 0, fog = 0;
        if (IsExploring(target, owner, work, fog))
            continue;
        const INT32 cost = MovementCost(caster, target);
        if (cost < 0 || cost > movement ||
            static_cast<long long>(cost) * 100 > static_cast<long long>(movement) * settings.maxMovePercent)
            continue;
        // gain per movement point, each part measured against its own threshold
        long long points = 0;
        if (settings.armyGainPercent > 0)
            points += gain.army * 1000 * 100 / (casterValue * settings.armyGainPercent);
        if (settings.artifactGain > 0)
            points += gain.artifacts * 1000 / settings.artifactGain;
        if (settings.spellGain > 0)
            points += static_cast<long long>(gain.spells) * 1000 / settings.spellGain;
        const long long score = points * 100 / (cost + 1);
        if (score > bestScore)
        {
            best = target;
            bestGain = gain;
            bestCost = cost;
            bestWork = work;
            bestFog = fog;
            bestScore = score;
        }
    }
    if (!best)
        return false;
    INT32 toX = 0, toY = 0;
    if (!FreeTileNear(caster->x, caster->y, caster->z, toX, toY))
        return false;

    const INT32 fromX = best->x, fromY = best->y, fromZ = best->z;
    busy = true;
    THISCALL_7(void, TELEPORT_HERO, *reinterpret_cast<void **>(ADV_MANAGER), best,
               H3Position::Pack(toX, toY, caster->z), TELEPORT_ARGUMENT, 0, 1, 0);
    busy = false;
    if (best->x != toX || best->y != toY)
    {
        Log("Recall (AI): the teleport of hero %d to %d/%d/%d did not happen", best->id, toX, toY, caster->z);
        return false;
    }
    caster->movement = movement - bestCost < 0 ? 0 : movement - bestCost;
    THISCALL_2(void, REMOVE_MANA, caster, mana);
    SetAssoc(countKey, Assoc(countKey) + 1);
    SetAssoc(playerKey, Assoc(playerKey) + 1);
    SetAssoc(BroughtKey(best->id), day);
    if (settings.transfer)
        Transfer(caster, best, bestGain);
    Log("Recall (AI, %s): day %d, player %d, hero %d (%d/%d/%d, mastery %d, mana %d, kept %d) brought hero %d from "
        "%d/%d/%d: movement %d, troops %lld of %lld (%d stacks), artifacts %lld gold (%d), spell levels %d, "
        "near him: %d things to do, %d%% unexplored%s",
        when, day, owner, caster->id, caster->x, caster->y, caster->z, mastery, mana, reserve, best->id, fromX, fromY,
        fromZ, bestCost, bestGain.army, casterValue, INT32(bestGain.troops.size()), bestGain.artifacts,
        INT32(bestGain.artifactMoves.size()), bestGain.spells, bestWork, bestFog,
        settings.transfer ? ", handed over" : "");
    Announce(caster, best, bestCost);
    return true;
}

bool SkippedVisit(INT32 type)
{
    for (INT32 skip : SKIP_VISIT)
        if (type == skip)
            return true;
    return false;
}

// After the game's object visit: the hero is where the visit left him.
void __stdcall HookObjectVisit(HiHook *hook, void *manager, H3Hero *hero, H3MapItem *cell, UINT32 position,
                               INT32 human)
{
    const INT32 type = cell ? cell->objectType : -1;
    const INT32 owner = hero ? hero->owner : -1;
    THISCALL_5(void, hook->GetDefaultFunc(), manager, hero, cell, position, human);
    if (!settings.enabled || !settings.objectVisit || busy || !hero || hero->owner != owner || SkippedVisit(type))
        return;
    Think(hero, false, "object visit");
}

// ERA event at the start of every player's turn (the ERM trigger of the same name).
void __stdcall OnEveryDayRecall(Era::TEvent *)
{
    if (!settings.enabled || !settings.turnStart || busy)
        return;
    H3Main *main = H3Main::Get();
    const INT32 player = *reinterpret_cast<const INT32 *>(ACTIVE_PLAYER);
    if (!main || player < 0 || player > 7 || main->players[player].isHuman)
        return;
    INT32 heroes[8];
    const INT32 n = main->players[player].numberHeroes;
    for (INT32 i = 0; i < n && i < 8; ++i)
        heroes[i] = main->players[player].heroIDs[i];
    for (INT32 i = 0; i < n && i < 8; ++i)
        Think(HeroById(heroes[i]), false, "turn start");
}

// !!FU(MVS_RecallAI):P(hero)/?(1 = cast)/(1 = also for a human player's hero, to try the rules);
// The hero must belong to the player whose turn it is.
void __stdcall OnRecallAi(Era::TEvent *)
{
    const INT32 heroId = Era::x[1];
    const bool humanToo = Era::x[3] == 1;
    Era::x[2] = Think(HeroById(heroId), humanToo, "ERM") ? 1 : 0;
}
} // namespace

void LoadRecallSettings()
{
    Settings s;
    s.enabled = ReadSetting("enabled", 1) == 1;
    s.spell = ReadSetting("spell", 4);
    s.turnStart = ReadSetting("turn_start", 1) == 1;
    s.objectVisit = ReadSetting("object_visit", 1) == 1;
    s.minDistance = ReadSetting("min_distance", 6);
    s.maxPercent = ReadSetting("max_percent", 100);
    s.maxMovePercent = ReadSetting("max_move_percent", 50);
    s.armyGainPercent = ReadSetting("army_gain_percent", 20);
    s.artifactGain = ReadSetting("artifact_gain", 3000);
    s.spellGain = ReadSetting("spell_gain", 3);
    s.spellMinLevel = ReadSetting("spell_min_level", 2);
    s.mixFactions = ReadSetting("mix_factions", 0) == 1;
    s.exploreRadius = ReadSetting("explore_radius", 6);
    s.explorePickups = ReadSetting("explore_pickups", 2);
    s.exploreFogPercent = ReadSetting("explore_fog_percent", 25);
    s.manaReserveCasts = ReadSetting("mana_reserve_casts", 2);
    s.perPlayerDay = ReadSetting("per_player_day", 1);
    s.nearbyHeroes = ReadSetting("nearby_heroes", 1);
    s.transfer = ReadSetting("transfer", 0) == 1;
    s.message = ReadSetting("message", 0) == 1;
    s.costFunction = ReadText("cost_function", s.costFunction);
    s.messageText = ReadText("message_text", "");
    if (s.exploreRadius > 20)
        s.exploreRadius = 20;
    settings = s;
    Log("Recall (AI): %s, spell %d, turn start %d, object visit %d, distance >= %d, army <= %d%%, movement <= %d%%, "
        "gain: troops %d%% / artifacts %d / spell levels %d (from level %d), mix factions %d, busy: %d things or "
        "%d%% fog within %d, mana for %d casts, %d a day, nearby %d, transfer %d, cost from \"%s\"",
        s.enabled ? "on" : "off", s.spell, s.turnStart ? 1 : 0, s.objectVisit ? 1 : 0, s.minDistance, s.maxPercent,
        s.maxMovePercent, s.armyGainPercent, s.artifactGain, s.spellGain, s.spellMinLevel, s.mixFactions ? 1 : 0,
        s.explorePickups, s.exploreFogPercent, s.exploreRadius, s.manaReserveCasts, s.perPlayerDay, s.nearbyHeroes,
        s.transfer ? 1 : 0, s.costFunction.c_str());
}

void InstallRecallHooks(PatcherInstance *pi)
{
    // push ebp / mov ebp,esp / push -1 / push (handler); a jump of another mod at the start is fine (both run).
    if ((CodeMatches(OBJECT_VISIT, "55 8B EC 6A FF 68") || ByteAt(OBJECT_VISIT) == 0xE9) &&
        pi->WriteHiHook(OBJECT_VISIT, SPLICE_, THISCALL_, HookObjectVisit))
        hookBits |= HOOK_RECALL_VISIT;
    else
        Log("  object visit hook skipped: computer players decide on Recall only at the start of their turn");
}

void RegisterRecallFunctions()
{
    Era::RegisterHandler(OnEveryDayRecall, "OnEveryDay");
    Era::RegisterHandler(OnRecallAi, "MVS_RecallAI");
}
} // namespace mvs
