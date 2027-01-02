// Objects of the adventure map: what really stands under a hero, names, contents, Refugee Camps.
//
// A hero on an object hides it (hero.cpp, type_obscuring_object): the tile then says "hero", and the object's type, its
// entrance mark and its contents are kept inside the hero. Only the subtype stays in the tile. The selected hero of the
// player whose turn it is hides nothing, so !!OB:T answers sometimes this and sometimes that. Here both are looked up.
//
// Refugee Camps (game.cpp, randomizeRefugeeCamp) get a new creature on the first day of a week: the tile's subtype is
// the creature, its contents the number. The game draws from all creatures of its own list except six, among them the
// Enchanters and the Sharpshooters. Right after the game's draw the camps are filled again by the rules of this file.
#include "MvwCore.h"
#include <algorithm>
#include <map>
#include <tuple>
#include <vector>

namespace mvw
{
namespace
{
constexpr INT32 NONE_HERE = -1;
constexpr INT32 NOTHING = 0; // type of a tile without an object

// ------------------------------------------------------------------------------------------------
// Tiles
// ------------------------------------------------------------------------------------------------

// The start of every hero (type_obscuring_object). In H3API: [6] isVisible, [C] objectTypeUnder, [14] objectBelowSetup.
constexpr UINT HIDES = 0x06;      // bool: an object is kept
constexpr UINT HIDDEN_TYPE = 0x0C;
constexpr UINT HIDDEN_ENTRANCE = 0x10; // bool
constexpr UINT HIDDEN_SETUP = 0x14;

template <typename T> T &Part(H3Hero *hero, UINT offset)
{
    return *reinterpret_cast<T *>(reinterpret_cast<UINT>(hero) + offset);
}

H3Hero *HeroOver(const H3MapItem *cell) // who hides the object of this tile, nullptr = nobody
{
    H3Hero *hero = cell->objectType == eObject::HERO ? HeroByNumber(INT32(cell->setup)) : nullptr;
    return hero && Part<BOOL8>(hero, HIDES) ? hero : nullptr;
}

// Who stands on the tile: the one who hides the object, or the selected hero, or any other one of the map.
INT32 HeroOn(const H3MapItem *cell, INT32 x, INT32 y, INT32 z)
{
    if (const H3Hero *hero = HeroOver(cell))
        return hero->id;
    const auto here = [=](const H3Hero *hero) {
        return hero && hero->owner >= 0 && hero->x == x && hero->y == y && hero->z == z;
    };
    const H3Hero *active = ActiveHero();
    if (here(active))
        return active->id;
    for (INT32 i = 0; i < HEROES; ++i)
    {
        const H3Hero *hero = HeroByNumber(i);
        if (!here(hero))
            continue;
        bool garrison = false; // the hero inside the walls has the place of the town too
        for (INT32 town = 0; town < TownCount() && !garrison; ++town)
            garrison = TownByNumber(town)->garrisonHero == i;
        if (!garrison)
            return i;
    }
    return NONE_HERE;
}

bool Movable(INT32 type) // a town, a hero or a boat is more than the type of a tile
{
    return type != eObject::TOWN && type != eObject::HERO && type != eObject::BOAT;
}

void SetTypeOnMap(H3MapItem *cell, INT32 type)
{
    if (H3Hero *hero = HeroOver(cell))
    {
        Part<INT32>(hero, HIDDEN_TYPE) = type;
        Part<BOOL8>(hero, HIDDEN_ENTRANCE) = type != NOTHING;
        return;
    }
    cell->objectType = INT16(type);
    if (type != NOTHING)
        cell->access |= 0x10;
    else
        cell->access &= ~0x10;
}

// A tile from x1/x2/x3 of an ERM function. x1 = -1: where the active hero stands; x1..x3 then get his place.
H3MapItem *TileFromX(LPCSTR function)
{
    if (!Game())
    {
        ShowError(function, "no_map", "no map is open yet");
        return nullptr;
    }
    if (Era::x[1] == -1)
    {
        const H3Hero *hero = ActiveHero();
        if (!hero)
        {
            ShowError(function, "no_active_hero", "no hero is selected");
            return nullptr;
        }
        Era::x[1] = hero->x;
        Era::x[2] = hero->y;
        Era::x[3] = hero->z;
    }
    H3MapItem *cell = CellAt(Era::x[1], Era::x[2], Era::x[3]);
    if (!cell)
        ShowError(function, "place", "this place is outside the map");
    return cell;
}

// ------------------------------------------------------------------------------------------------
// Names
// ------------------------------------------------------------------------------------------------

std::string FromTable(const LPCSTR *table, INT32 index)
{
    if (index < 0 || !table || IsBadReadPtr(table + index, sizeof(LPCSTR)) || !table[index] ||
        IsBadStringPtrA(table[index], 256))
        return std::string();
    return table[index];
}

std::string FromText(LPCSTR text)
{
    return text && !IsBadStringPtrA(text, 256) ? std::string(text) : std::string();
}

INT32 CreatureCount()
{
    return IntAt(0x4A1657);
}

std::string NameOf(INT32 type, INT32 subtype)
{
    std::string name;
    switch (type)
    {
    case eObject::ARTIFACT:
        if (subtype >= 0 && subtype < IntAt(adr::ARTIFACT_COUNT))
            name = FromText(P_ArtifactSetup[subtype].name);
        break;
    case eObject::MONSTER:
        if (subtype >= 0 && subtype < CreatureCount())
            name = FromText(P_CreatureInformation[subtype].nameSingular);
        break;
    case eObject::RESOURCE:
        name = subtype < 7 ? FromTable(H3ResourceName::Get(), subtype) : name;
        break;
    case eObject::CREATURE_GENERATOR1:
        name = FromTable(H3DwellingNames1::Get(), subtype);
        break;
    case eObject::CREATURE_GENERATOR4:
        name = FromTable(H3DwellingNames4::Get(), subtype);
        break;
    case eObject::MINE:
        name = subtype < 8 ? FromTable(H3MineNames::Get(), subtype) : name;
        break;
    default:
        break;
    }
    if (name.empty()) // banks and the objects of HotA, WoG and other packs
    {
        bool found = false;
        char key[64];
        sprintf(key, "RMG.objectGeneration.%d.%d.name", int(type), int(subtype));
        const LPCSTR text = EraJS::read(key, found);
        if (found && text)
            name = text;
    }
    if (name.empty() && type == eObject::CREATURE_BANK && subtype >= 0)
    {
        const H3CreatureBankSetup *setup = H3CreatureBankSetup::Get() + subtype;
        if (!IsBadReadPtr(setup, sizeof(*setup)))
            name = FromText(setup->name.String());
    }
    if (name.empty() && type >= 0 && type < 232)
        name = FromTable(H3ObjectName::Get(), type);
    return name;
}

// The name goes into the z variable with this number (0 = none) and always into i^MVW_ObjectName^.
void GiveName(LPCSTR function, const std::string &name, INT32 zIndex)
{
    if (Era::SetAssocVarStrValue)
        Era::SetAssocVarStrValue("MVW_ObjectName", name.c_str());
    if (!zIndex)
        return;
    char *z = ErmZ(zIndex);
    if (!z)
        return ShowError(function, "z_variable", "the z variable must be 1 to 1000 (z1 to z1000)");
    std::strncpy(z, name.c_str(), sizeof(Era::TErmZVar) - 1);
    z[sizeof(Era::TErmZVar) - 1] = 0;
}

// ------------------------------------------------------------------------------------------------
// Refugee Camps
// ------------------------------------------------------------------------------------------------

constexpr INT32 SAVE_VERSION = 1;
constexpr LPCSTR SAVE_SECTION = "DeathStare.MvWorldErm.Camps";
constexpr INT32 MAX_CREATURES = 2048;
constexpr INT32 BY_DEFAULT = -1;
constexpr INT32 MAX_WEIGHT = 1000;
constexpr INT32 SOD_CREATURES = 145; // after them: war machines, then WoG's creatures

enum Week : INT32
{
    WEEK_STAYS = 0,  // nothing changes, an empty camp stays empty
    WEEK_NEW = 1,    // a new creature, as in the game
    WEEK_REFILL = 2, // the same creature, a full camp again
};

struct CampRules
{
    INT32 percent = 100; // of the creature's weekly growth
    INT32 week = WEEK_NEW;
};
CampRules rules;
std::map<INT32, INT32> weights; // creature -> how often it comes; not in the list = by default
std::vector<UINT> setByScript;  // camps a script filled before the map began: the first draw leaves them alone
bool freshMap = false;

INT32 DefaultWeight(INT32 creature)
{
    constexpr INT32 AZURE_DRAGON = 132, RUST_DRAGON = 135;
    if (creature < 0 || creature >= SOD_CREATURES || (creature >= AZURE_DRAGON && creature <= RUST_DRAGON))
        return 0;
    const H3CreatureInformation &info = P_CreatureInformation[creature];
    return info.level >= 0 && info.level <= 6 && info.grow > 0 ? 1 : 0; // the four unused ones have no growth
}

INT32 Weight(INT32 creature)
{
    const auto own = weights.find(creature);
    return own != weights.end() ? own->second : DefaultWeight(creature);
}

INT32 CampNumber(INT32 creature)
{
    const INT32 growth = P_CreatureInformation[creature].grow;
    const INT64 number = INT64(growth > 0 ? growth : 1) * rules.percent / 100;
    return INT32(number < 1 ? 1 : (number > 32000 ? 32000 : number)); // the game counts them with a short
}

INT32 DrawCreature()
{
    const INT32 count = CreatureCount() < MAX_CREATURES ? CreatureCount() : MAX_CREATURES;
    INT32 sum = 0;
    for (INT32 i = 0; i < count; ++i)
        sum += Weight(i);
    if (!sum)
        return -1;
    INT32 drawn = H3Random::Rand(1, sum);
    for (INT32 i = 0; i < count; ++i)
    {
        drawn -= Weight(i);
        if (drawn <= 0)
            return i;
    }
    return -1;
}

void FillCamp(H3MapItem *cell)
{
    const INT32 creature = DrawCreature();
    if (creature < 0)
        return;
    cell->objectSubtype = INT16(creature);
    SetSetupOnMap(cell, UINT32(CampNumber(creature)));
}

bool IsCamp(const H3MapItem *cell)
{
    if (const H3Hero *hero = HeroOver(cell))
        return TypeOnMap(cell) == eObject::REFUGEE_CAMP && Part<BOOL8>(const_cast<H3Hero *>(hero), HIDDEN_ENTRANCE);
    return cell->objectType == eObject::REFUGEE_CAMP && cell->IsEntrance();
}

template <typename F> void EveryCamp(F &&visit)
{
    H3Main *game = Game();
    if (!game)
        return;
    const INT32 size = game->mainSetup.mapSize;
    for (INT32 z = 0; z <= (game->mainSetup.hasUnderground ? 1 : 0); ++z)
        for (INT32 y = 0; y < size; ++y)
            for (INT32 x = 0; x < size; ++x)
            {
                H3MapItem *cell = CellAt(x, y, z);
                if (cell && IsCamp(cell))
                    visit(cell, H3Position::Pack(x, y, z));
            }
}

struct Camp
{
    H3MapItem *cell;
    INT32 creature;
    UINT32 number;
};

// game::perDay(): on the first day of a week it has drawn new creatures for all camps.
void __stdcall Day_Camps(HiHook *hook, H3Main *game)
{
    std::vector<Camp> before;
    if (rules.week != WEEK_NEW && (Today() % 7) == 0) // tomorrow a week begins
        EveryCamp([&](H3MapItem *cell, UINT) {
            before.push_back(Camp{cell, cell->objectSubtype, SetupOnMap(cell)});
        });
    THISCALL_1(VOID, hook->GetDefaultFunc(), game);
    if (!FirstDayOfWeek())
        return;
    if (rules.week == WEEK_NEW)
        return EveryCamp([](H3MapItem *cell, UINT) { FillCamp(cell); });
    for (const Camp &camp : before)
    {
        camp.cell->objectSubtype = INT16(camp.creature);
        SetSetupOnMap(camp.cell, rules.week == WEEK_REFILL ? UINT32(CampNumber(camp.creature)) : camp.number);
    }
}

// ------------------------------------------------------------------------------------------------
// ERM: any object
// ------------------------------------------------------------------------------------------------

// !!FU(MVW_Object):P(x, -1 = the active hero's place)/(y)/(z)/?(type)/?(subtype)/?(hero on it, -1 = none)/?(contents);
//   type, subtype and contents can be set as well: write a number instead of ?
void __stdcall OnObject(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_Object";
    H3MapItem *cell = TileFromX(NAME);
    if (!cell)
        return;
    const INT32 type = TypeOnMap(cell);
    INT32 newType, newSubtype, newSetup;
    Given(4, type, newType);
    const bool setSubtype = Given(5, cell->objectSubtype, newSubtype);
    const bool setSetup = Given(7, INT32(SetupOnMap(cell)), newSetup);
    if (newType != type)
    {
        if (!Movable(type) || !Movable(newType) || newType < 0 || newType > 255)
            return ShowError(NAME, "object_type", "towns (98), heroes (34) and boats (8) cannot be made or changed");
        SetTypeOnMap(cell, newType);
    }
    if (setSubtype)
        cell->objectSubtype = INT16(newSubtype);
    if (setSetup)
        SetSetupOnMap(cell, UINT32(newSetup));
    Era::x[4] = TypeOnMap(cell);
    Era::x[5] = cell->objectSubtype;
    Era::x[6] = HeroOn(cell, Era::x[1], Era::x[2], Era::x[3]);
    Era::x[7] = INT32(SetupOnMap(cell));
}

// !!FU(MVW_HeroObject):P(hero)/?(type)/?(subtype)/?(x)/?(y)/?(z)/?(contents);   no hero there: all -1
void __stdcall OnHeroObject(Era::TEvent *)
{
    const H3Hero *hero = Era::x[1] == -1 ? ActiveHero() : HeroByNumber(Era::x[1]);
    const H3MapItem *cell = hero && hero->owner >= 0 ? CellAt(hero->x, hero->y, hero->z) : nullptr;
    if (!cell)
    {
        std::fill(&Era::x[2], &Era::x[8], -1);
        return;
    }
    Era::x[1] = hero->id;
    Era::x[2] = TypeOnMap(cell);
    Era::x[3] = cell->objectSubtype;
    Era::x[4] = hero->x;
    Era::x[5] = hero->y;
    Era::x[6] = hero->z;
    Era::x[7] = INT32(SetupOnMap(cell));
}

// !!FU(MVW_ObjectName):P(x)/(y)/(z)/(number of a z variable, 0 = only !!SN:W^MVW_ObjectName^/?z);
void __stdcall OnObjectName(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_ObjectName";
    const INT32 zIndex = Era::x[4];
    const H3MapItem *cell = TileFromX(NAME);
    if (!cell)
        return;
    const INT32 type = TypeOnMap(cell);
    const INT32 setup = INT32(SetupOnMap(cell));
    std::string name;
    if (type == eObject::TOWN && TownByNumber(setup))
        name = FromText(TownByNumber(setup)->name.String());
    else if (type == eObject::SPELL_SCROLL && (setup & 0xFF) < 200)
        name = FromText(P_Spell[setup & 0xFF].name);
    if (name.empty())
        name = NameOf(type, cell->objectSubtype);
    GiveName(NAME, name, zIndex);
}

// !!FU(MVW_ObjectTypeName):P(type)/(subtype)/(number of a z variable);
void __stdcall OnObjectTypeName(Era::TEvent *)
{
    GiveName("MVW_ObjectTypeName", NameOf(Era::x[1], Era::x[2]), Era::x[3]);
}

// ------------------------------------------------------------------------------------------------
// ERM: Refugee Camps
// ------------------------------------------------------------------------------------------------

H3MapItem *CampFromX(LPCSTR function)
{
    H3MapItem *cell = TileFromX(function);
    if (cell && !IsCamp(cell))
    {
        ShowError(function, "no_camp", "there is no Refugee Camp at this place (give its entrance)");
        return nullptr;
    }
    return cell;
}

// !!FU(MVW_Camp):P(x, -1 = the active hero's place)/(y)/(z)/?(creature)/?(number);   a number instead of ? sets it
void __stdcall OnCamp(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_Camp";
    H3MapItem *cell = CampFromX(NAME);
    if (!cell)
        return;
    INT32 creature, number;
    const bool setCreature = Given(4, cell->objectSubtype, creature);
    const bool setNumber = Given(5, INT32(SetupOnMap(cell)), number);
    if (setCreature && (creature < 0 || creature >= CreatureCount()))
        return ShowError(NAME, "creature", "no such creature");
    if (setNumber && (number < 0 || number > 32000))
        return ShowError(NAME, "camp_number", "the number must be 0 to 32000");
    if (setCreature && !setNumber)
        number = CampNumber(creature);
    if (setCreature)
        cell->objectSubtype = INT16(creature);
    if (setCreature || setNumber)
        SetSetupOnMap(cell, UINT32(number));
    if (freshMap && (setCreature || setNumber))
        setByScript.push_back(H3Position::Pack(Era::x[1], Era::x[2], Era::x[3]));
    Era::x[4] = cell->objectSubtype;
    Era::x[5] = INT32(SetupOnMap(cell));
}

// !!FU(MVW_CampUnit):P(creature, -1 = all)/?(how often: 0 = never, 1 = normal, 2 = twice ..., -1 = by default);
void __stdcall OnCampUnit(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_CampUnit";
    const INT32 creature = Era::x[1];
    if (creature < -1 || creature >= CreatureCount() || creature >= MAX_CREATURES)
        return ShowError(NAME, "creature", "no such creature");
    INT32 weight;
    if (!Given(2, creature < 0 ? 0 : Weight(creature), weight))
    {
        Era::x[2] = weight;
        return;
    }
    if (weight < BY_DEFAULT || weight > MAX_WEIGHT)
        return ShowError(NAME, "camp_weight", "how often: -1 to 1000");
    if (creature >= 0)
    {
        if (weight == BY_DEFAULT)
            weights.erase(creature);
        else
            weights[creature] = weight;
        return;
    }
    weights.clear();
    if (weight != BY_DEFAULT)
        for (INT32 i = 0; i < CreatureCount() && i < MAX_CREATURES; ++i)
            if (weight == 0 || DefaultWeight(i))
                weights[i] = weight;
}

// !!FU(MVW_CampRule):P?(percent of the weekly growth)/?(every week: 1 = new creature, 2 = refilled, 0 = nothing);
void __stdcall OnCampRule(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_CampRule";
    CampRules wanted = rules;
    Given(1, rules.percent, wanted.percent);
    Given(2, rules.week, wanted.week);
    if (wanted.percent < 1 || wanted.percent > 10000)
        return ShowError(NAME, "camp_percent", "percent of the growth: 1 to 10000");
    if (wanted.week < WEEK_STAYS || wanted.week > WEEK_REFILL)
        return ShowError(NAME, "camp_week", "every week: 0, 1 or 2");
    rules = wanted;
    Era::x[1] = rules.percent;
    Era::x[2] = rules.week;
}

// !!FU(MVW_CampRenew):P(x)/(y)/(z);   draws a new creature for this camp now; P-2 = for all camps of the map
void __stdcall OnCampRenew(Era::TEvent *)
{
    if (Era::x[1] == -2)
        return EveryCamp([](H3MapItem *cell, UINT) { FillCamp(cell); });
    if (H3MapItem *cell = CampFromX("MVW_CampRenew"))
        FillCamp(cell);
}

// ------------------------------------------------------------------------------------------------
// ERM: contents of objects that have no receiver of their own
// ------------------------------------------------------------------------------------------------

// !!FU(MVW_ObjectItem):P(x)/(y)/(z)/?(first)/?(second);
//   82 Sea Chest: first 0 = empty, 1 = 1500 gold, 2 = 1000 gold and an artifact; second = the artifact
//   29 Flotsam: 0 = nothing, 1 = 5 wood, 2 = 5 wood and 200 gold, 3 = 10 wood and 500 gold
//   86 Shipwreck Survivor: the artifact     30 Fountain of Fortune: luck -1..3     62 Prison: the hero (only asked)
//   78 Refugee Camp: creature and number
void __stdcall OnObjectItem(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_ObjectItem";
    H3MapItem *cell = TileFromX(NAME);
    if (!cell)
        return;
    const INT32 type = TypeOnMap(cell);
    UINT32 setup = SetupOnMap(cell);
    const auto field = [&](UINT shift, UINT bits, bool isSigned) {
        const UINT32 raw = (setup >> shift) & ((1u << bits) - 1);
        return isSigned && (raw >> (bits - 1)) ? INT32(raw) - INT32(1u << bits) : INT32(raw);
    };
    const auto put = [&](UINT shift, UINT bits, INT32 value) {
        const UINT32 mask = ((1u << bits) - 1) << shift;
        setup = (setup & ~mask) | ((UINT32(value) << shift) & mask);
    };
    const auto isArtifact = [](INT32 id) { return id > 1 && id < IntAt(adr::ARTIFACT_COUNT) && id < 1024; };
    INT32 first = -1, second = -1; // what is there
    switch (type)
    {
    case eObject::SEA_CHEST:
        first = field(0, 3, true);
        second = first == 2 ? field(3, 10, true) : -1;
        break;
    case eObject::FLOTSAM:
    case eObject::SHIPWRECK_SURVIVOR:
    case eObject::PRISON:
        first = INT32(setup);
        break;
    case eObject::FOUNTAIN_OF_FORTUNE:
        first = field(13, 4, true);
        break;
    case eObject::REFUGEE_CAMP:
        return OnCamp(nullptr);
    default:
        return ShowError(NAME, "item_object", "this function does not know this object");
    }
    INT32 newFirst, newSecond;
    const bool setFirst = Given(4, first, newFirst);
    const bool setSecond = Given(5, second, newSecond);
    const auto between = [&](INT32 low, INT32 high) { return newFirst >= low && newFirst <= high; };
    bool right = true;
    switch (type)
    {
    case eObject::SEA_CHEST:
        if (newFirst == 2 && !isArtifact(newSecond))
            return ShowError(NAME, "artifact", "no such artifact");
        right = between(0, 2);
        put(0, 3, newFirst);
        put(3, 10, newFirst == 2 ? newSecond : -1);
        break;
    case eObject::FLOTSAM:
        right = between(0, 3);
        setup = UINT32(newFirst);
        break;
    case eObject::SHIPWRECK_SURVIVOR:
        if (setFirst && !isArtifact(newFirst))
            return ShowError(NAME, "artifact", "no such artifact");
        setup = UINT32(newFirst);
        break;
    case eObject::FOUNTAIN_OF_FORTUNE:
        right = between(-1, 3);
        put(13, 4, newFirst);
        break;
    default: // the hero in a prison is only asked for
        break;
    }
    if (setFirst || setSecond)
    {
        if (!right)
            return ShowError(NAME, "item_value", "this value does not exist for this object");
        if (type != eObject::PRISON)
        {
            SetSetupOnMap(cell, setup);
            first = newFirst;
            second = type == eObject::SEA_CHEST && newFirst == 2 ? newSecond : -1;
        }
    }
    Era::x[4] = first;
    Era::x[5] = second;
}

// Objects that help every hero once: 32 marks inside the hero, one for each object of the kind.
struct OnceForAHero
{
    INT32 type;
    UINT offset;
    UINT32 mask; // of the object's number in its contents
};
const OnceForAHero ONCE[] = {
    {eObject::ARENA, 0x73, 31},          {eObject::MARLETTO_TOWER, 0x5B, 31},
    {eObject::GARDEN_OF_REVELATION, 0x5F, 31}, {eObject::LIBRARY_OF_ENLIGHTENMENT, 0x6F, 31},
    {eObject::SCHOOL_OF_MAGIC, 0x77, 31}, {eObject::MERCENARY_CAMP, 0x63, 31},
    {eObject::STAR_AXIS, 0x67, 31},      {eObject::LEARNING_STONE, 0x57, 31},
    {eObject::TREE_OF_KNOWLEDGE, 0x6B, 31}, {eObject::SCHOOL_OF_WAR, 0x7B, 31},
};

// !!FU(MVW_HeroVisited):P(hero, -1 = the active one)/(x)/(y)/(z)/?(1 = he had its bonus already, 0 = not yet);
void __stdcall OnHeroVisited(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_HeroVisited";
    H3Hero *hero = Era::x[1] == -1 ? ActiveHero() : HeroByNumber(Era::x[1]);
    if (!hero)
        return ShowError(NAME, "battle_hero", "this hero is not on the map");
    const H3MapItem *cell = CellAt(Era::x[2], Era::x[3], Era::x[4]);
    if (!cell)
        return ShowError(NAME, "place", "this place is outside the map");
    const INT32 type = TypeOnMap(cell);
    for (const OnceForAHero &kind : ONCE)
    {
        if (kind.type != type)
            continue;
        UINT32 &marks = Part<UINT32>(hero, kind.offset);
        const UINT32 mark = 1u << (SetupOnMap(cell) & kind.mask);
        if (IsQuestion(5))
            Era::x[5] = marks & mark ? 1 : 0;
        else if (Era::x[5] == 0)
            marks &= ~mark;
        else if (Era::x[5] == 1)
            marks |= mark;
        else
            ShowError(NAME, "zero_one", "the value must be 1 or 0");
        return;
    }
    ShowError(NAME, "visited_object", "this object does not keep which heroes had its bonus");
}

// !!FU(MVW_KeyTent):P(colour of the tent 0..7)/(player 0..7)/?(1 = has visited the Keymaster's Tent);
void __stdcall OnKeyTent(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_KeyTent";
    constexpr UINT TENTS = 0x4E364; // H3API: keymasterVisited[8]; homm3-decomp: game::m_borderTentVisitFlags
    H3Main *game = Game();
    if (!game)
        return ShowError(NAME, "no_map", "no map is open yet");
    if (Era::x[1] < 0 || Era::x[1] > 7 || Era::x[2] < 0 || Era::x[2] > 7)
        return ShowError(NAME, "tent", "colour and player are 0 to 7");
    UINT8 &players = *reinterpret_cast<UINT8 *>(reinterpret_cast<UINT>(game) + TENTS + Era::x[1]);
    const UINT8 player = UINT8(1 << Era::x[2]);
    if (IsQuestion(3))
        Era::x[3] = players & player ? 1 : 0;
    else if (Era::x[3] == 0)
        players &= ~player;
    else if (Era::x[3] == 1)
        players |= player;
    else
        ShowError(NAME, "zero_one", "the value must be 1 or 0");
}

// ------------------------------------------------------------------------------------------------
// Saved games
// ------------------------------------------------------------------------------------------------

void __stdcall OnSavegameWrite(Era::TEvent *)
{
    std::vector<INT32> data = {SAVE_VERSION, rules.percent, rules.week, INT32(weights.size())};
    for (const auto &own : weights)
    {
        data.push_back(own.first);
        data.push_back(own.second);
    }
    Era::WriteSavegameSection(INT32(data.size() * sizeof(INT32)), data.data(), SAVE_SECTION);
}

void __stdcall OnSavegameRead(Era::TEvent *)
{
    rules = CampRules();
    weights.clear();
    setByScript.clear();
    freshMap = false;
    INT32 head[4] = {};
    if (Era::ReadSavegameSection(sizeof(head), head, SAVE_SECTION) != sizeof(head) || head[0] != SAVE_VERSION ||
        head[3] < 0 || head[3] > MAX_CREATURES)
        return;
    std::vector<INT32> list(size_t(head[3]) * 2 + 1);
    const INT32 size = head[3] * 2 * INT32(sizeof(INT32));
    if (size && Era::ReadSavegameSection(size, list.data(), SAVE_SECTION) != size)
        return;
    rules.percent = head[1];
    rules.week = head[2];
    for (INT32 i = 0; i < head[3]; ++i)
        weights[list[size_t(i) * 2]] = list[size_t(i) * 2 + 1];
}

const Signature DAY = {
    HOOK_CAMPS, "refugee_camps", fn::PER_DAY, {{0x14, adr::GAME_OVER}}, {fn::PER_WEEK, fn::PER_MONTH}};
} // namespace

INT32 TypeOnMap(const H3MapItem *cell)
{
    H3Hero *hero = HeroOver(cell);
    return hero ? Part<INT32>(hero, HIDDEN_TYPE) : cell->objectType;
}

UINT32 SetupOnMap(const H3MapItem *cell)
{
    H3Hero *hero = HeroOver(cell);
    return hero ? Part<UINT32>(hero, HIDDEN_SETUP) : cell->setup;
}

void SetSetupOnMap(H3MapItem *cell, UINT32 setup)
{
    if (H3Hero *hero = HeroOver(cell))
        Part<UINT32>(hero, HIDDEN_SETUP) = setup;
    else
        cell->setup = setup;
}

H3MapItem *CellAt(INT32 x, INT32 y, INT32 z)
{
    H3Main *game = Game();
    if (!game)
        return nullptr;
    const INT32 size = game->mainSetup.mapSize;
    if (x < 0 || y < 0 || x >= size || y >= size || z < 0 || z > (game->mainSetup.hasUnderground ? 1 : 0))
        return nullptr;
    return game->mainSetup.mapitems + (z * size + y) * size + x;
}

void InstallObjectHooks(PatcherInstance *pi)
{
    Log("Refugee Camps:");
    InstallHook(pi, DAY, THISCALL_, reinterpret_cast<void *>(Day_Camps));
}

void ResetObjects()
{
    rules = CampRules();
    weights.clear();
    setByScript.clear();
    freshMap = true;
}

// The game filled the camps before the scripts could say who may come. Called again and again, works once.
void StartObjects()
{
    if (freshMap && (hookBits & HOOK_CAMPS) && Today() == 1)
        EveryCamp([](H3MapItem *cell, UINT place) {
            if (std::find(setByScript.begin(), setByScript.end(), place) == setByScript.end())
                FillCamp(cell);
        });
    freshMap = false;
    setByScript.clear();
}

void RegisterObjects()
{
    Era::RegisterHandler(OnObject, "MVW_Object");
    Era::RegisterHandler(OnHeroObject, "MVW_HeroObject");
    Era::RegisterHandler(OnObjectName, "MVW_ObjectName");
    Era::RegisterHandler(OnObjectTypeName, "MVW_ObjectTypeName");
    Era::RegisterHandler(OnCamp, "MVW_Camp");
    Era::RegisterHandler(OnCampUnit, "MVW_CampUnit");
    Era::RegisterHandler(OnCampRule, "MVW_CampRule");
    Era::RegisterHandler(OnCampRenew, "MVW_CampRenew");
    Era::RegisterHandler(OnObjectItem, "MVW_ObjectItem");
    Era::RegisterHandler(OnHeroVisited, "MVW_HeroVisited");
    Era::RegisterHandler(OnKeyTent, "MVW_KeyTent");
    Era::RegisterHandler(OnSavegameWrite, "OnSavegameWrite");
    Era::RegisterHandler(OnSavegameRead, "OnSavegameRead");
}
} // namespace mvw
