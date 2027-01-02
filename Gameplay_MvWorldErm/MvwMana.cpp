// Mana from Magic Wells, Magic Springs, a night in a town with a mage guild, the Mana Vortex of a Dungeon and the
// Wizard's Well: how many percent of the hero's mana, by his level of Mysticism, and how many times.
//
// The game (homm3-decomp, GOG Complete 4.0) fills everybody up: a well to 100 %, a spring and the vortex to 200 %, the
// night (game::perDay) to 100 %. The visit of a well and of a spring is done here instead (the game's functions do
// nothing else than this), the night and the town's buildings run as before and the mana is set right after them.
//
// Computer players (philai.cpp): aiSetHeroBonuses writes into every hero what a well and a spring would be worth to
// him, from the mana he is missing; he walks there when it is worth the way. With the real targets written there
// instead, he stops going to a well that cannot give him anything, and goes when it can. Towns count too.
#include "MvwCore.h"
#include <algorithm>
#include <map>
#include <vector>

namespace mvw
{
namespace
{
enum Kind : INT32
{
    WELL = 1,
    SPRING = 2,
    NIGHT = 3,    // in a town with a mage guild
    VORTEX = 4,   // building 21 of a Dungeon
    ARTIFACT = 5, // a night with the Wizard's Well
    BOTH = 6,     // a night in such a town with the Wizard's Well
    KINDS = 7,
};

enum Who : INT32
{
    EVERY_HERO = 1,  // each hero has his own count, wherever the object is
    EVERY_PLACE = 2, // each object (town) has its own count, whoever comes
};

constexpr INT32 LEVELS = 4; // no Mysticism, basic, advanced, expert
constexpr INT32 FOLLOWS = -1;
constexpr INT32 BUILDING_VORTEX = 21;
constexpr INT32 TOWN_DUNGEON = 5;
constexpr INT32 WIZARDS_WELL = 138;
constexpr INT32 MYSTICISM = eSecondary::MYSTICISM;
constexpr INT32 KNOWLEDGE = 3;
constexpr INT32 PICTURE_MANA = 35;
constexpr INT32 MAX_MANA = 32000;
constexpr INT32 SPRING_FULL = 1 << 6;
constexpr INT32 SAVE_VERSION = 1;
constexpr LPCSTR SAVE_SECTION = "DeathStare.MvWorldErm.Mana";
constexpr LPCSTR ON_RESTORE = "MVW_OnManaRestore";

struct Source
{
    INT32 percent[LEVELS];
    INT32 week; // times a week, 0 = no limit
    INT32 day;  // times a day, 0 = no limit
    INT32 who;
};
const Source DEFAULTS[KINDS] = {
    {},
    {{70, 80, 90, 100}, 0, 1, EVERY_HERO},
    {{FOLLOWS, FOLLOWS, FOLLOWS, FOLLOWS}, 1, 0, EVERY_PLACE}, // twice the well
    {{70, 80, 90, 100}, 0, 0, EVERY_HERO},
    {{FOLLOWS, FOLLOWS, FOLLOWS, FOLLOWS}, 0, 1, EVERY_HERO}, // the well
    {{FOLLOWS, FOLLOWS, FOLLOWS, FOLLOWS}, 0, 0, EVERY_HERO}, // the night in a town
    {{100, 100, 100, 100}, 0, 0, EVERY_HERO},
};
constexpr INT32 DEFAULT_BONUS = 3; // for every level of a hero whose speciality is Mysticism

Source sources[KINDS];
INT32 specialistBonus = DEFAULT_BONUS;
float pointValue[HEROES] = {}; // computer: what one more point of mana is worth to the hero

struct Used
{
    INT32 week = 0, inWeek = 0;
    INT32 day = 0, inDay = 0;
};
std::map<INT32, Used> usedList; // by Key()

INT32 Percent(INT32 kind, INT32 level)
{
    const INT32 own = sources[kind].percent[level];
    if (own != FOLLOWS)
        return own;
    switch (kind)
    {
    case SPRING:
        return 2 * Percent(WELL, level);
    case VORTEX:
        return Percent(WELL, level);
    case ARTIFACT:
        return Percent(NIGHT, level);
    default:
        return DEFAULTS[kind].percent[level];
    }
}

INT32 MaxMana(const H3Hero *hero) // hero::getMaxMana()
{
    return INT32(float(hero->GetHeroPrimary(KNOWLEDGE) * 10) * hero->GetIntelligencePower());
}

INT32 MysticismLevel(const H3Hero *hero)
{
    const INT32 level = hero->secSkill[MYSTICISM];
    return level < 0 ? 0 : (level >= LEVELS ? LEVELS - 1 : level);
}

// The mod marks its heroes with !!SN:W^(number)_Hero_Has_Special_Ability_about_Mysticism^/1; the game with its table.
bool IsSpecialist(const H3Hero *hero)
{
    char mark[80];
    sprintf(mark, "%d_Hero_Has_Special_Ability_about_Mysticism", int(hero->id));
    if (Era::GetAssocVarIntValue && Era::GetAssocVarIntValue(mark) > 0)
        return true;
    const H3HeroSpecialty &speciality = P_HeroSpecialty[hero->id];
    return INT32(speciality.type) == 0 && INT32(speciality.bonusId) == MYSTICISM;
}

INT32 Target(INT32 kind, const H3Hero *hero)
{
    const INT32 maximum = MaxMana(hero);
    const INT32 percent = Percent(kind, MysticismLevel(hero));
    INT64 target = INT64(maximum) * percent / 100;
    if (percent > 0 && IsSpecialist(hero))
        target += INT64(hero->level) * specialistBonus;
    if (percent <= 100 && target > maximum)
        target = maximum;
    return INT32(target > MAX_MANA ? MAX_MANA : target);
}

// ------------------------------------------------------------------------------------------------
// How many times
// ------------------------------------------------------------------------------------------------

INT32 Key(INT32 kind, const H3Hero *hero, INT32 place)
{
    const bool byPlace = sources[kind].who == EVERY_PLACE;
    return (kind << 24) | (byPlace ? 1 << 23 : 0) | ((byPlace ? place : hero->id) & 0x7FFFFF);
}

INT32 Week()
{
    return (Today() - 1) / 7 + 1;
}

Used UsedNow(INT32 key)
{
    const auto entry = usedList.find(key);
    Used used = entry == usedList.end() ? Used() : entry->second;
    if (used.week != Week())
        used.week = Week(), used.inWeek = 0;
    if (used.day != Today())
        used.day = Today(), used.inDay = 0;
    return used;
}

bool Allowed(INT32 kind, const H3Hero *hero, INT32 place)
{
    const Source &source = sources[kind];
    const Used used = UsedNow(Key(kind, hero, place));
    if (source.day && used.inDay >= source.day)
        return false;
    if (kind == SPRING && source.who == EVERY_PLACE) // the game's own mark says whether there is water in it
        return true;
    if (source.week && used.inWeek >= source.week)
        return false;
    // The game's mark "has drunk from a well today", which scripts use too (!!HE:R7).
    return !(kind == WELL && source.day == 1 && source.who == EVERY_HERO && hero->well);
}

void Count(INT32 kind, const H3Hero *hero, INT32 place)
{
    const INT32 key = Key(kind, hero, place);
    Used used = UsedNow(key);
    ++used.inWeek;
    ++used.inDay;
    usedList[key] = used;
}

// Both entrances of a spring, and every other object, have the number of the object on the map in common.
INT32 PlaceOf(const H3MapItem *cell)
{
    return cell->drawnObjectIndex;
}

template <typename F> void EverySpringCell(const H3MapItem *spring, F &&visit) // the two entrances lie side by side
{
    const H3Point at = spring->GetCoordinates();
    for (INT32 x = at.x - 2; x <= at.x + 2; ++x)
    {
        H3MapItem *cell = CellAt(x, at.y, at.z);
        if (cell && TypeOnMap(cell) == eObject::MAGIC_SPRING && cell->drawnObjectIndex == spring->drawnObjectIndex)
            visit(cell);
    }
}

void FillSpring(H3MapItem *cell, bool full)
{
    const UINT32 setup = SetupOnMap(cell);
    SetSetupOnMap(cell, full ? setup | SPRING_FULL : setup & ~UINT32(SPRING_FULL));
}

// After the number of times was changed: springs that may give again are filled.
void RefreshSprings()
{
    H3Main *game = Game();
    if (!game)
        return;
    const Source &source = sources[SPRING];
    const INT32 size = game->mainSetup.mapSize;
    for (INT32 z = 0; z <= (game->mainSetup.hasUnderground ? 1 : 0); ++z)
        for (INT32 y = 0; y < size; ++y)
            for (INT32 x = 0; x < size; ++x)
            {
                H3MapItem *cell = CellAt(x, y, z);
                if (!cell || TypeOnMap(cell) != eObject::MAGIC_SPRING || !cell->IsEntrance())
                    continue;
                const bool byHero = source.who == EVERY_HERO;
                const Used used = UsedNow((SPRING << 24) | (1 << 23) | (PlaceOf(cell) & 0x7FFFFF));
                if (byHero || !source.week || (used.inWeek > 0 && used.inWeek < source.week))
                    FillSpring(cell, true);
                else if (used.inWeek >= source.week && used.inWeek > 0)
                    FillSpring(cell, false);
            }
}

// ------------------------------------------------------------------------------------------------
// Giving mana
// ------------------------------------------------------------------------------------------------

void Say(LPCSTR key, LPCSTR english, const H3Hero *hero, INT32 percent, INT32 gain)
{
    std::string text = Text(key, english);
    char number[16];
    Replace(text, "{hero}", hero->name);
    sprintf(number, "%d", int(percent));
    Replace(text, "{percent}", number);
    sprintf(number, "%d", int(gain));
    Replace(text, "{gain}", number);
    FASTCALL_12(VOID, fn::MESSAGE_WINDOW, text.c_str(), 1, -1, -1, gain > 0 ? PICTURE_MANA : -1, gain, -1, 0, -1, 0, -1,
                0);
}

struct Result
{
    INT32 gain = 0;
    bool say = false;
};

// !?FU(MVW_OnManaRestore); x1 hero, x2 kind, x3 mana before, x4 mana after (may be set), x5 percent, x6 maximum,
// x7 1 = the plugin shows its message (may be set to 0)
Result Give(INT32 kind, H3Hero *hero, INT32 target, bool say)
{
    Result given;
    const INT32 before = hero->spellPoints;
    INT32 x[16] = {hero->id, kind, before, target, Percent(kind, MysticismLevel(hero)), MaxMana(hero), say ? 1 : 0};
    if (ErmFunctionExists(ON_RESTORE) && AskErmFunction(ON_RESTORE, x))
    {
        target = x[3] < 0 ? 0 : (x[3] > MAX_MANA ? MAX_MANA : x[3]);
        say = say && x[6] != 0;
    }
    hero->spellPoints = INT16(target);
    given.gain = target - before;
    given.say = say;
    return given;
}

// What the game keeps besides the mana: the player and his allies know now what the object does (its hint says so), and
// which springs the player has seen.
void KeepKnown(INT32 kind, H3MapItem *cell)
{
    constexpr UINT KNOWN = 0x4E344; // game::m_globalInfoFlags[32], a byte with a bit for each player
    constexpr INT32 KNOWN_SPRING = 15, KNOWN_WELL = 25, PLAYERS = 8;
    H3Main *game = Game();
    const INT32 player = ActivePlayer();
    if (!game || player < 0 || player >= PLAYERS)
        return;
    UINT8 &known =
        *reinterpret_cast<UINT8 *>(reinterpret_cast<UINT>(game) + KNOWN + (kind == WELL ? KNOWN_WELL : KNOWN_SPRING));
    for (INT32 i = 0; i < PLAYERS; ++i)
        if (i == player || game->mapInfo.playerTeam[i] == game->mapInfo.playerTeam[player])
            known |= UINT8(1 << i);
    if (kind == WELL)
        SetSetupOnMap(cell, 0);
    else
    {
        constexpr UINT SEEN_SPRINGS = 0xBC; // playerData::m_magicSpringFlags
        *reinterpret_cast<UINT32 *>(reinterpret_cast<UINT>(&game->players[player]) + SEEN_SPRINGS) |=
            1u << (SetupOnMap(cell) & 31);
    }
}

INT32 DrinkFromWell(H3Hero *hero, H3MapItem *cell, bool say) // the mana he got
{
    KeepKnown(WELL, cell);
    const INT32 percent = Percent(WELL, MysticismLevel(hero));
    const INT32 target = Target(WELL, hero);
    if (!Allowed(WELL, hero, PlaceOf(cell)))
    {
        if (say)
            Say("mana_well_used", "{Magic Well}\n\n{hero} has already drunk from it as often as it helps.", hero,
                percent, 0);
        return 0;
    }
    if (hero->spellPoints >= target)
    {
        if (say)
            Say("mana_well_enough", "{Magic Well}\n\n{hero} has enough spell points, the well has no effect.", hero,
                percent, 0);
        return 0;
    }
    Count(WELL, hero, PlaceOf(cell));
    if (sources[WELL].day == 1 && sources[WELL].who == EVERY_HERO)
        hero->well = 1;
    const Result given = Give(WELL, hero, target, say);
    if (given.say)
        Say("mana_well_done", "{Magic Well}\n\n{hero} drinks: up to {percent}% of the spell points are back.", hero,
            percent, given.gain);
    return given.gain;
}

INT32 DrinkFromSpring(H3Hero *hero, H3MapItem *cell, bool say)
{
    KeepKnown(SPRING, cell);
    const INT32 place = PlaceOf(cell);
    const INT32 percent = Percent(SPRING, MysticismLevel(hero));
    const INT32 target = Target(SPRING, hero);
    if (!(SetupOnMap(cell) & SPRING_FULL) || !Allowed(SPRING, hero, place))
    {
        if (say)
            Say("mana_spring_empty", "{Magic Spring}\n\nThere is no magic water in the spring now.", hero, percent, 0);
        return 0;
    }
    if (hero->spellPoints >= target)
    {
        if (say)
            Say("mana_spring_enough", "{Magic Spring}\n\n{hero} has enough spell points, the spring has no effect.",
                hero, percent, 0);
        return 0;
    }
    Count(SPRING, hero, place);
    const Source &source = sources[SPRING];
    if (source.who == EVERY_PLACE && source.week && UsedNow(Key(SPRING, hero, place)).inWeek >= source.week)
        EverySpringCell(cell, [](H3MapItem *entrance) { FillSpring(entrance, false); });
    const Result given = Give(SPRING, hero, target, say);
    if (given.say)
        Say("mana_spring_done", "{Magic Spring}\n\n{hero} drinks: the spell points rise to {percent}%.", hero, percent,
            given.gain);
    return given.gain;
}

// advManager::doEventMagicWell(hero, cell, human)
void __stdcall Well_Visit(HiHook *, H3AdventureManager *, H3Hero *hero, H3MapItem *cell, INT32 human)
{
    DrinkFromWell(hero, cell, (human & 0xFF) != 0);
}

// advManager::doEventMagicSpring(hero, cell, human)
void __stdcall Spring_Visit(HiHook *, H3AdventureManager *, H3Hero *hero, H3MapItem *cell, INT32 human)
{
    DrinkFromSpring(hero, cell, (human & 0xFF) != 0);
}

void Vortex(H3Town *town, H3Hero *hero)
{
    if (!town || !hero || town->type != TOWN_DUNGEON || !IsBuilt(town, BUILDING_VORTEX))
        return;
    const INT32 target = Target(VORTEX, hero);
    const INT32 number = TownNumber(town);
    if (hero->spellPoints >= target || !Allowed(VORTEX, hero, number))
        return;
    Count(VORTEX, hero, number);
    const bool say = IsHumanPlayer(hero->owner) && hero->owner == ActivePlayer();
    const Result given = Give(VORTEX, hero, target, say);
    if (given.say)
        Say("mana_vortex_done", "{Mana Vortex}\n\nThe vortex gives {hero} back up to {percent}% of the spell points.",
            hero, Percent(VORTEX, MysticismLevel(hero)), given.gain);
}

// town::applySpecialBuildingEffect(hero): vortex, stables and the buildings that teach once
void __stdcall Town_Bonus(HiHook *hook, H3Town *town, H3Hero *hero)
{
    if (town->type == TOWN_DUNGEON)
    {
        Vortex(town, hero);
        town->manaVortexAvailable = FALSE; // the game's own: to 200 %, once a week for the first hero
    }
    THISCALL_2(VOID, hook->GetDefaultFunc(), town, hero);
    if (town->type == TOWN_DUNGEON)
        town->manaVortexAvailable = TRUE;
}

// ------------------------------------------------------------------------------------------------
// The night
// ------------------------------------------------------------------------------------------------

bool HasGuild(const H3Town *town) // any level
{
    return IsBuilt(town, 0, true);
}

struct Sleeper
{
    INT32 hero;
    INT32 kind;
    INT32 town; // -1 = not in a town with a mage guild
    INT32 mana;
};

std::vector<Sleeper> Sleepers()
{
    std::map<INT32, INT32> inTown; // hero -> town
    for (INT32 i = 0; i < TownCount(); ++i)
    {
        const H3Town *town = TownByNumber(i);
        if ((town->visitingHero >= 0 || town->garrisonHero >= 0) && HasGuild(town))
        {
            inTown[town->visitingHero] = i;
            inTown[town->garrisonHero] = i;
        }
    }
    std::vector<Sleeper> list;
    for (INT32 i = 0; i < HEROES; ++i)
    {
        const H3Hero *hero = HeroByNumber(i);
        if (!hero || hero->owner < 0 || hero->owner > 7)
            continue;
        const auto place = inTown.find(i);
        const bool guild = place != inTown.end();
        const bool artifact = (hero->WearsArtifact(WIZARDS_WELL) & 0xFF) != 0;
        if (guild || artifact)
            list.push_back(Sleeper{i, guild && artifact ? BOTH : (guild ? NIGHT : ARTIFACT),
                                   guild ? place->second : -1, hero->spellPoints});
    }
    return list;
}

// game::perDay(): these heroes are full after it, all others have got what Mysticism and artifacts give every day.
void __stdcall Day_Mana(HiHook *hook, H3Main *game)
{
    const std::vector<Sleeper> list = Sleepers();
    THISCALL_1(VOID, hook->GetDefaultFunc(), game);
    for (const Sleeper &sleeper : list)
    {
        H3Hero *hero = HeroByNumber(sleeper.hero);
        if (!hero || hero->owner < 0)
            continue;
        const INT32 maximum = MaxMana(hero);
        const INT32 rested = (std::min)(sleeper.mana + hero->GetSpellPointsRestored(), maximum);
        const INT32 natural = (std::max)(sleeper.mana, rested);
        const INT32 target = Target(sleeper.kind, hero);
        hero->spellPoints = INT16(natural);
        if (target <= natural || !Allowed(sleeper.kind, hero, sleeper.town))
            continue;
        Count(sleeper.kind, hero, sleeper.town);
        Give(sleeper.kind, hero, target, false);
    }
}

// ------------------------------------------------------------------------------------------------
// Computer players
// ------------------------------------------------------------------------------------------------

UINT Worth(float value)
{
    return value <= 0 ? 0 : (value > 1e9f ? 1000000000u : UINT(value));
}

// aiSetHeroBonuses(hero); its only parameter is in ecx, so it is hooked as thiscall. The game has written what the
// mana up to 100 % (well) and 200 % (spring) is worth to him.
void __stdcall AI_HeroValues(HiHook *hook, H3Hero *hero)
{
    THISCALL_1(VOID, hook->GetDefaultFunc(), hero);
    if (!hero || hero->id < 0 || hero->id >= HEROES)
        return;
    const INT32 mana = hero->spellPoints;
    const INT32 maximum = MaxMana(hero);
    const float well = mana < maximum ? float(INT32(hero->aiExtraSpellPointsEffectiveness)) / (maximum - mana) : 0;
    const float spring =
        mana < 2 * maximum ? float(INT32(hero->aiDoubleSpellPointsEffectiveness)) / (2 * maximum - mana) : 0;
    const float point = well > 0 ? well : spring;
    pointValue[hero->id] = point > 0 ? point : 0;
    hero->aiExtraSpellPointsEffectiveness = Worth(point * (Target(WELL, hero) - mana));
    hero->aiDoubleSpellPointsEffectiveness = Worth((spring > 0 ? spring : point) * (Target(SPRING, hero) - mana));
}

// aiValueOfEvent(hero, distance, position): a well or spring that he has used up is worth nothing.
INT32 __stdcall AI_ObjectValue(HiHook *hook, H3Hero *hero, INT32 *distance, UINT32 position)
{
    const INT32 value = FASTCALL_3(INT32, hook->GetDefaultFunc(), hero, distance, position);
    if (value <= 0 || !hero)
        return value;
    const H3MapItem *cell = CellAt(INT32(H3Position::UnpackX(position)), INT32(H3Position::UnpackY(position)),
                                   H3Position::UnpackZ(position));
    if (!cell || (cell->objectType != eObject::MAGIC_WELL && cell->objectType != eObject::MAGIC_SPRING))
        return value;
    const INT32 kind = cell->objectType == eObject::MAGIC_WELL ? WELL : SPRING;
    return Allowed(kind, hero, PlaceOf(cell)) ? value : 0;
}

// valueOfTownVisitBonuses(hero, town): the vortex now, and a bed for the night when his day is nearly over.
INT32 __stdcall AI_TownValue(HiHook *hook, H3Hero *hero, H3Town *town)
{
    const INT32 value = FASTCALL_2(INT32, hook->GetDefaultFunc(), hero, town);
    if (!hero || !town || town->owner != hero->owner || hero->id < 0 || hero->id >= HEROES ||
        town->visitingHero == hero->id || town->garrisonHero == hero->id)
        return value;
    const float point = pointValue[hero->id];
    if (point <= 0)
        return value;
    const INT32 number = TownNumber(town);
    const INT32 mana = hero->spellPoints;
    float more = 0;
    if (town->type == TOWN_DUNGEON && IsBuilt(town, BUILDING_VORTEX) && Allowed(VORTEX, hero, number))
        more = point * (Target(VORTEX, hero) - mana);
    if (more <= 0 && hero->movement * 2 < hero->maxMovement && HasGuild(town) && Allowed(NIGHT, hero, number))
        more = point * (Target(NIGHT, hero) - mana - hero->GetSpellPointsRestored()) / 2;
    return more > 0 ? INT32(Worth(float(value) + more)) : value;
}

// ------------------------------------------------------------------------------------------------
// ERM
// ------------------------------------------------------------------------------------------------

bool KindFromX(LPCSTR function)
{
    if (Era::x[1] >= WELL && Era::x[1] <= BOTH)
        return true;
    ShowError(function, "mana_kind",
              "1 well, 2 spring, 3 night in a town, 4 vortex, 5 Wizard's Well, 6 town and Wizard's Well");
    return false;
}

// !!FU(MVW_Mana):P(kind)/(no Mysticism)/(basic)/(advanced)/(expert);   percent, or ? to ask
//   -1 = by default: spring = twice the well, vortex = the well, Wizard's Well = the night in a town
void __stdcall OnMana(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_Mana";
    if (!KindFromX(NAME))
        return;
    const INT32 kind = Era::x[1];
    Source wanted = sources[kind];
    for (INT32 i = 0; i < LEVELS; ++i)
    {
        INT32 percent;
        if (!Given(i + 2, Percent(kind, i), percent))
            continue;
        if (percent < FOLLOWS || percent > 1000)
            return ShowError(NAME, "mana_percent", "percent: 0 to 1000, or -1 = by default");
        if (percent != Percent(kind, i) || Era::x[i + 2]) // a mere d leaves it as it is
            wanted.percent[i] = percent;
    }
    sources[kind] = wanted;
    for (INT32 i = 0; i < LEVELS; ++i)
        Era::x[i + 2] = Percent(kind, i);
}

// !!FU(MVW_ManaTimes):P(kind)/(times a week)/(times a day)/(counted for 1 = every hero, 2 = every object or town);
//   0 = no limit; ? asks
void __stdcall OnManaTimes(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_ManaTimes";
    if (!KindFromX(NAME))
        return;
    const INT32 kind = Era::x[1];
    Source wanted = sources[kind];
    INT32 *const values[] = {&wanted.week, &wanted.day, &wanted.who};
    bool changed = false;
    for (INT32 i = 0; i < 3; ++i)
        changed |= Given(i + 2, *values[i], *values[i]);
    if (wanted.week < 0 || wanted.week > 1000 || wanted.day < 0 || wanted.day > 1000)
        return ShowError(NAME, "mana_times", "times: 0 (no limit) to 1000");
    if (wanted.who != EVERY_HERO && wanted.who != EVERY_PLACE)
        return ShowError(NAME, "mana_who", "counted for 1 = every hero, 2 = every object");
    sources[kind] = wanted;
    if (changed && kind == SPRING)
        RefreshSprings();
    Era::x[2] = wanted.week;
    Era::x[3] = wanted.day;
    Era::x[4] = wanted.who;
}

// !!FU(MVW_ManaSpecialist):P(mana for every level of a hero with Mysticism as speciality, ? = ask);
void __stdcall OnManaSpecialist(Era::TEvent *)
{
    if (IsQuestion(1))
        Era::x[1] = specialistBonus;
    else if (Era::x[1] < 0 || Era::x[1] > 100)
        ShowError("MVW_ManaSpecialist", "mana_bonus", "0 to 100");
    else
        specialistBonus = Era::x[1];
}

// !!FU(MVW_ManaInfo):P(kind)/(hero, -1 = the active one)/?(mana now)/?(mana it would give him)/?(maximum)
//   /?(1 = it may help him now)/?(times used this week)/?(times used today);
void __stdcall OnManaInfo(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_ManaInfo";
    if (!KindFromX(NAME))
        return;
    const INT32 kind = Era::x[1];
    const H3Hero *hero = Era::x[2] == -1 ? ActiveHero() : HeroByNumber(Era::x[2]);
    if (!hero)
        return ShowError(NAME, "battle_hero", "this hero is not on the map");
    INT32 place = -1;
    if (const H3MapItem *cell = CellAt(hero->x, hero->y, hero->z))
        place = TypeOnMap(cell) == eObject::TOWN ? INT32(SetupOnMap(cell)) : PlaceOf(cell);
    const Used used = UsedNow(Key(kind, hero, place));
    Era::x[2] = hero->id;
    Era::x[3] = hero->spellPoints;
    Era::x[4] = Target(kind, hero);
    Era::x[5] = MaxMana(hero);
    Era::x[6] = Era::x[3] < Era::x[4] && Allowed(kind, hero, place) ? 1 : 0;
    Era::x[7] = used.inWeek;
    Era::x[8] = used.inDay;
}

// !!FU(MVW_ManaDrink):P(hero, -1 = the active one)/(x)/(y)/(z)/(1 = with the message)/?(mana he got);
//   as if the hero visited the Magic Well or Magic Spring at this place, wherever he is
void __stdcall OnManaDrink(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_ManaDrink";
    if (!(hookBits & HOOK_MANA))
        return ShowError(NAME, "hook", "this part is not connected to the game, see MvWorldErm.log");
    H3Hero *hero = Era::x[1] == -1 ? ActiveHero() : HeroByNumber(Era::x[1]);
    if (!hero)
        return ShowError(NAME, "battle_hero", "this hero is not on the map");
    H3MapItem *cell = CellAt(Era::x[2], Era::x[3], Era::x[4]);
    const INT32 type = cell ? TypeOnMap(cell) : 0;
    const bool say = Era::x[5] == 1;
    if (type == eObject::MAGIC_WELL)
        Era::x[6] = DrinkFromWell(hero, cell, say);
    else if (type == eObject::MAGIC_SPRING)
        Era::x[6] = DrinkFromSpring(hero, cell, say);
    else
        ShowError(NAME, "mana_place", "there is no Magic Well or Magic Spring at this place");
}

void __stdcall OnSavegameWrite(Era::TEvent *)
{
    std::vector<INT32> data = {SAVE_VERSION, specialistBonus, 0};
    constexpr size_t NUMBERS = sizeof(sources) / (sizeof(INT32));
    const INT32 *numbers = reinterpret_cast<const INT32 *>(sources);
    data.insert(data.end(), numbers, numbers + NUMBERS);
    for (const auto &entry : usedList)
        if (entry.second.week == Week())
        {
            const INT32 line[] = {entry.first, entry.second.week, entry.second.inWeek, entry.second.day,
                                  entry.second.inDay};
            data.insert(data.end(), line, line + 5);
            ++data[2];
        }
    Era::WriteSavegameSection(INT32(data.size() * sizeof(INT32)), data.data(), SAVE_SECTION);
}

void __stdcall OnSavegameRead(Era::TEvent *)
{
    constexpr INT32 MAX_USED = 100000;
    ResetMana();
    INT32 head[3] = {};
    if (Era::ReadSavegameSection(sizeof(head), head, SAVE_SECTION) != sizeof(head) || head[0] != SAVE_VERSION ||
        head[2] < 0 || head[2] > MAX_USED)
        return;
    Source saved[KINDS];
    if (Era::ReadSavegameSection(sizeof(saved), saved, SAVE_SECTION) != sizeof(saved))
        return;
    std::copy(saved, saved + KINDS, sources);
    specialistBonus = head[1];
    for (INT32 i = 0; i < head[2]; ++i)
    {
        INT32 line[5] = {};
        if (Era::ReadSavegameSection(sizeof(line), line, SAVE_SECTION) != sizeof(line))
            return;
        Used used;
        used.week = line[1];
        used.inWeek = line[2];
        used.day = line[3];
        used.inDay = line[4];
        usedList[line[0]] = used;
    }
}

#define MVW_MANA HOOK_MANA, "mana"
#define MVW_AI HOOK_AI_MANA, "ai_mana"
const Signature VISIT_WELL = {
    MVW_MANA, fn::WELL_VISIT, {{0x11A, adr::CURRENT_PLAYER_ID}, {0x11F, adr::MAIN}}, {}};
const Signature VISIT_SPRING = {
    MVW_MANA,
    fn::SPRING_VISIT,
    {{0x05, adr::MAIN}, {0x0E, adr::CURRENT_PLAYER_ID}, {0x50, adr::CURRENT_PLAYER}},
    {}};
const Signature BONUS = {MVW_MANA, fn::TOWN_BONUS, {{0x78, adr::MAIN}, {0x87, adr::GENERAL_TEXT}}, {}};
const Signature DAY = {MVW_MANA, fn::PER_DAY, {{0x14, adr::GAME_OVER}}, {fn::PER_WEEK, fn::PER_MONTH}};
// push ebp; mov ebp,esp; push -1; push (handler)
const Signature HERO_VALUES = {MVW_AI, fn::AI_HERO_VALUES, {{0, 0x6AEC8B55}, {2, 0x68FF6AEC}}, {}};
const Signature OBJECT_VALUE = {MVW_AI, fn::AI_OBJECT_VALUE, {{0x14, adr::ADVENTURE_MANAGER}}, {}};
const Signature TOWN_VALUE = {MVW_AI, fn::AI_TOWN_VALUE, {{0x83, adr::CURRENT_PLAYER}}, {}};
#undef MVW_MANA
#undef MVW_AI
} // namespace

void ManaInTown(H3Town *town)
{
    if (!(hookBits & HOOK_MANA) || !town)
        return;
    Vortex(town, HeroByNumber(town->garrisonHero));
    Vortex(town, HeroByNumber(town->visitingHero));
}

void InstallManaHooks(PatcherInstance *pi)
{
    Log("Mana from wells, springs and towns:");
    bool all = InstallHook(pi, VISIT_WELL, THISCALL_, reinterpret_cast<void *>(Well_Visit));
    all &= InstallHook(pi, VISIT_SPRING, THISCALL_, reinterpret_cast<void *>(Spring_Visit));
    all &= InstallHook(pi, BONUS, THISCALL_, reinterpret_cast<void *>(Town_Bonus));
    all &= InstallHook(pi, DAY, THISCALL_, reinterpret_cast<void *>(Day_Mana));
    if (!all)
        hookBits &= ~UINT(HOOK_MANA);
    if (!(hookBits & HOOK_MANA))
        return; // computer players go by the game's own rules then
    bool ai = InstallHook(pi, HERO_VALUES, THISCALL_, reinterpret_cast<void *>(AI_HeroValues));
    ai &= InstallHook(pi, OBJECT_VALUE, FASTCALL_, reinterpret_cast<void *>(AI_ObjectValue));
    ai &= InstallHook(pi, TOWN_VALUE, FASTCALL_, reinterpret_cast<void *>(AI_TownValue));
    if (!ai)
        hookBits &= ~UINT(HOOK_AI_MANA);
}

void ResetMana()
{
    std::copy(DEFAULTS, DEFAULTS + KINDS, sources);
    specialistBonus = DEFAULT_BONUS;
    usedList.clear();
    std::fill(pointValue, pointValue + HEROES, 0.0f);
}

void RegisterMana()
{
    ResetMana();
    Era::RegisterHandler(OnMana, "MVW_Mana");
    Era::RegisterHandler(OnManaTimes, "MVW_ManaTimes");
    Era::RegisterHandler(OnManaSpecialist, "MVW_ManaSpecialist");
    Era::RegisterHandler(OnManaInfo, "MVW_ManaInfo");
    Era::RegisterHandler(OnManaDrink, "MVW_ManaDrink");
    Era::RegisterHandler(OnSavegameWrite, "OnSavegameWrite");
    Era::RegisterHandler(OnSavegameRead, "OnSavegameRead");
}
} // namespace mvw
