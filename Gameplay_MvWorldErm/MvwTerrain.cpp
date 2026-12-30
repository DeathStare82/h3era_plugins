// Native terrain of the nine town types: in battle, on the adventure map and on random maps.
//
// How the game does it (homm3-decomp, GOG Complete 4.0):
//   * townmgr.cpp s_townNativeTerrains: one terrain for "no town" and each town type. Exactly three functions read it:
//     army::initialize (+1 attack, defense and speed in battle), armyGroup::getNativeTerrain (no terrain penalty for a
//     hero whose whole army is native) and town::getNativeTerrain (the terrain of a battle for a town).
//   * rmg.cpp g_rmgTownNativeTerrains: a table of its own for random maps. TRmgZone::chooseTerrain uses it for zones
//     whose template says "match terrain to town". Underground everything but lava becomes subterranean afterwards.
//     Dungeon has dirt here, because the surface has no subterranean terrain.
//   Both tables were also found by hand for a .bin file of this mod (conflux_tr5.bin: Conflux = 0x6436C8, 0x6408F8).
//   * rmg.cpp selectObjectPrototype: an object only comes into a zone if objects.txt recommends it for its terrain.
//     Without help a town type on a new terrain could lose the dwellings of its creatures there.
//
// Order at the start of the game: OnAfterWoG, then the .bin files of EraPlugins\AfterWoG, then OnAfterCreateWindow.
// The tables are read and written in the last one, so the values of .bin files are what "-1" in the json keeps.
#include "MvwCore.h"
#include <cstdlib>
#include <cstring>

namespace mvw
{
namespace
{
constexpr INT32 TOWN_TYPES = 9;
constexpr INT32 DIRT = 0;
constexpr INT32 SUBTERRANEAN = 6;
constexpr INT32 LAST_TERRAIN = 7; // lava; water (8) and rock (9) cannot be native
constexpr INT32 KEEP = -1;        // not set here
constexpr INT32 SAVE_VERSION = 1;
constexpr LPCSTR SAVE_SECTION = "DeathStare.MvWorldErm.NativeTerrain";

struct TownType
{
    LPCSTR key;      // in Lang json
    INT32 randomMap; // what the game itself uses for random maps
};
const TownType TOWNS[TOWN_TYPES] = {
    {"castle", 2},  {"rampart", 2},    {"tower", 3},    {"inferno", 7}, {"necropolis", 0},
    {"dungeon", 0}, {"stronghold", 5}, {"fortress", 4}, {"conflux", 2},
};

constexpr LPCSTR TERRAINS[LAST_TERRAIN + 1] = {"dirt",  "sand",  "grass",        "snow",
                                               "swamp", "rough", "subterranean", "lava"};

// One table of the game. "entry" is the instruction mov reg,[index*4 + table], whose last four bytes are the address.
struct Table
{
    HookBit bit;
    LPCSTR name; // switch in Lang json "mv_world_erm.hooks"
    UINT entry;
    UINT usual;              // address of the table if no mod has moved it
    INT32 *values;           // nullptr = not connected
    INT32 found[TOWN_TYPES]; // before the plugin changed anything
};
Table nativeTable = {HOOK_NATIVE_TERRAIN, "native_terrain", fn::TOWN_NATIVE_TERRAIN + 4, adr::NATIVE_TERRAIN, nullptr, {}};
Table randomTable = {HOOK_RANDOM_TERRAIN, "random_map_terrain", fn::RANDOM_MAP_TERRAIN + 0x1E, adr::RANDOM_TERRAIN, nullptr, {}};

INT32 nativeSetting[TOWN_TYPES]; // Lang json "native_terrain"
INT32 randomSetting[TOWN_TYPES]; // Lang json "random_map_terrain"
INT32 byScript[TOWN_TYPES];      // MVW_NativeTerrain in this game, goes into the saved game

std::string ListOf(const INT32 *values)
{
    std::string text;
    for (INT32 i = 0; i < TOWN_TYPES; ++i)
    {
        const bool known = values[i] >= 0 && values[i] <= LAST_TERRAIN;
        text += (i ? ", " : "") + std::string(TOWNS[i].key) + " " + std::to_string(values[i]) + " " +
                (known ? TERRAINS[values[i]] : "?");
    }
    return text;
}

void Connect(Table &table)
{
    if (!HookAllowed(table.name))
        return;
    const bool known = ByteAt(table.entry) == 0x8B && (ByteAt(table.entry + 1) & 0xC7) == 0x04 &&
                       (ByteAt(table.entry + 2) & 0xC7) == 0x85;
    const UINT address = known ? UINT(IntAt(table.entry + 3)) : table.usual;
    if (address != table.usual)
        Log("    a mod has moved this table from 0x%X to 0x%X", table.usual, address);
    INT32 *values = reinterpret_cast<INT32 *>(address);
    bool terrains = true;
    for (INT32 i = 0; terrains && i < TOWN_TYPES; ++i)
        terrains = values[i] >= -1 && values[i] <= 9;
    Log("  %-18s 0x%06X  %s  %s", table.name, table.entry, CodeBytes(table.entry, 7).c_str(),
        terrains ? "connected" : "NOT connected: there are no terrains at the usual address");
    if (!terrains)
        return;
    std::memcpy(table.found, values, sizeof(table.found));
    table.values = values;
    hookBits |= table.bit;
    Log("    found: %s", ListOf(table.found).c_str());
}

void Write(const Table &table, const INT32 (&wanted)[TOWN_TYPES])
{
    if (!table.values || !std::memcmp(table.values, wanted, sizeof(wanted)))
        return;
    DWORD protection = 0;
    if (!VirtualProtect(table.values, sizeof(wanted), PAGE_EXECUTE_READWRITE, &protection))
        return;
    std::memcpy(table.values, wanted, sizeof(wanted));
    VirtualProtect(table.values, sizeof(wanted), protection, &protection);
    Log("%s: %s", table.name, ListOf(wanted).c_str());
}

void ApplyNative()
{
    INT32 wanted[TOWN_TYPES];
    for (INT32 i = 0; i < TOWN_TYPES; ++i)
        wanted[i] = byScript[i] != KEEP        ? byScript[i]
                    : nativeSetting[i] != KEEP ? nativeSetting[i]
                                               : nativeTable.found[i];
    Write(nativeTable, wanted);
}

// -1 in "random_map_terrain" follows "native_terrain", with dirt for subterranean as in the game.
void ApplyRandomMap()
{
    INT32 wanted[TOWN_TYPES];
    for (INT32 i = 0; i < TOWN_TYPES; ++i)
    {
        if (randomSetting[i] != KEEP)
            wanted[i] = randomSetting[i];
        else if (nativeSetting[i] != KEEP)
            wanted[i] = nativeSetting[i] == SUBTERRANEAN ? DIRT : nativeSetting[i];
        else
            wanted[i] = randomTable.found[i];
    }
    Write(randomTable, wanted);
}

// "5" or "rough".
INT32 Setting(LPCSTR section, LPCSTR town)
{
    const std::string key = std::string("mv_world_erm.") + section + "." + town;
    bool found = false;
    LPCSTR text = EraJS::read(key.c_str(), found);
    if (!found || !text || !*text)
        return KEEP;
    for (INT32 i = 0; i <= LAST_TERRAIN; ++i)
        if (!_stricmp(text, TERRAINS[i]))
            return i;
    char *end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (*end == 0 && value >= KEEP && value <= LAST_TERRAIN)
        return INT32(value);
    Log("Lang json: %s = \"%s\" is not a terrain (0 to %d or its name, -1 = leave it)", key.c_str(), text, LAST_TERRAIN);
    return KEEP;
}

void ReadSettings()
{
    for (INT32 i = 0; i < TOWN_TYPES; ++i)
    {
        nativeSetting[i] = Setting("native_terrain", TOWNS[i].key);
        randomSetting[i] = Setting("random_map_terrain", TOWNS[i].key);
    }
}

void ForgetScripts()
{
    for (INT32 &terrain : byScript)
        terrain = KEEP;
}

// type_random_map_generator::selectObjectPrototype(terrain, object type, subtype): nullptr = nothing fits the terrain.
// A dwelling is then looked for once more on the usual terrain of the town types that were moved here. The generator
// has already checked that its creatures belong to the town type of the zone (type_map_dwelling_def::getValue).
void *__stdcall RandomMap_Prototype(HiHook *hook, void *generator, INT32 terrain, INT32 type, INT32 subtype)
{
    void *prototype = THISCALL_4(void *, hook->GetDefaultFunc(), generator, terrain, type, subtype);
    const bool dwelling = type == eObject::CREATURE_GENERATOR1 || type == eObject::CREATURE_GENERATOR4;
    for (INT32 i = 0; !prototype && dwelling && randomTable.values && i < TOWN_TYPES; ++i)
    {
        const INT32 usual = TOWNS[i].randomMap;
        const INT32 now = randomTable.values[i];
        if (now != usual && terrain != usual && (terrain == now || terrain == SUBTERRANEAN))
            prototype = THISCALL_4(void *, hook->GetDefaultFunc(), generator, usual, type, subtype);
    }
    return prototype;
}

// push ebp; mov ebp,esp; push -1; push (handler)
const Signature DWELLINGS = {
    HOOK_RANDOM_DWELLINGS, "random_map_dwellings", fn::RANDOM_MAP_PROTOTYPE, {{0, 0x6AEC8B55}, {2, 0x68FF6AEC}}, {}};

// !!FU(MVW_NativeTerrain):P(town type 0..8)/(terrain 0..7, -1 = as at the start of the map, ? = ask);
void __stdcall OnNativeTerrain(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_NativeTerrain";
    const INT32 town = Era::x[1];
    const INT32 terrain = Era::x[2];
    const bool question = IsQuestion(2);
    if (!nativeTable.values)
        ShowError(NAME, "hook", "this part is not connected to the game, see MvWorldErm.log");
    else if (town < 0 || town >= TOWN_TYPES)
        ShowError(NAME, "town_type", "the town type must be 0 (Castle) to 8 (Conflux)");
    else if (question)
        Era::x[2] = nativeTable.values[town];
    else if (terrain < KEEP || terrain > LAST_TERRAIN)
        ShowError(NAME, "terrain", "the terrain must be 0 to 7, or -1 for the value the map began with");
    else
    {
        byScript[town] = terrain;
        ApplyNative();
    }
}

void __stdcall OnSavegameWrite(Era::TEvent *)
{
    INT32 data[1 + TOWN_TYPES] = {SAVE_VERSION};
    std::memcpy(data + 1, byScript, sizeof(byScript));
    Era::WriteSavegameSection(sizeof(data), data, SAVE_SECTION);
}

void __stdcall OnSavegameRead(Era::TEvent *)
{
    ResetTerrain();
    INT32 data[1 + TOWN_TYPES] = {};
    if (Era::ReadSavegameSection(sizeof(data), data, SAVE_SECTION) != sizeof(data) || data[0] != SAVE_VERSION)
        return;
    for (INT32 i = 0; i < TOWN_TYPES; ++i)
        if (data[1 + i] >= 0 && data[1 + i] <= LAST_TERRAIN)
            byScript[i] = data[1 + i];
    ApplyNative();
}

void __stdcall OnAfterReloadLanguageData(Era::TEvent *)
{
    ReadSettings();
    ApplyNative();
    ApplyRandomMap();
}
} // namespace

// A new map or the main menu: the settings of Lang json count again.
void ResetTerrain()
{
    ForgetScripts();
    ReadSettings();
    ApplyNative();
    ApplyRandomMap();
}

// Before the first map, because random maps are made in the menu.
void InstallTerrain(PatcherInstance *pi)
{
    static bool done = false;
    if (done || !pi)
        return;
    done = true;
    Log("Native terrain:");
    Connect(nativeTable);
    Connect(randomTable);
    InstallHook(pi, DWELLINGS, THISCALL_, reinterpret_cast<void *>(RandomMap_Prototype));
    ResetTerrain();
}

void RegisterTerrain()
{
    ForgetScripts();
    Era::RegisterHandler(OnNativeTerrain, "MVW_NativeTerrain");
    Era::RegisterHandler(OnSavegameWrite, "OnSavegameWrite");
    Era::RegisterHandler(OnSavegameRead, "OnSavegameRead");
    Era::RegisterHandler(OnAfterReloadLanguageData, "OnAfterReloadLanguageData");
}
} // namespace mvw
