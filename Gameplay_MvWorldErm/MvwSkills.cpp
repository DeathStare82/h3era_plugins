// Secondary skills: how strong each level of a skill is.
//
// How the game does it (homm3-decomp, GOG Complete 4.0): hero.cpp has one function per skill (getArcheryFactor and so
// on). Each reads a table of its own with four entries, one per level: none, basic, advanced, expert. A hero who
// specializes in the skill gets 5% of the entry more per hero level, artifacts are added afterwards. Other places:
//   * Navigation: movement points at sea from movement.txt, kept in memory with four entries of the same kind.
//   * Pathfinding: the cost of a step for nine terrains and four levels (findpath.cpp g_terrainCost).
//   * Artillery: the chance of the Ballista to do double damage (army.cpp g_artilleryDoubleChances).
//   * Intelligence is also read by five functions of the hero screen and the like, from the same table.
//
// The tables themselves are changed, not the functions: then every reader sees the new value, and scripts that write
// into a table with !!UN:C (this mod does so for Scouting, 0x63E9D8) keep working.
//
// No number to change: Wisdom (MvwWisdom.cpp), the four schools of magic, Scholar and Tactics (sums inside the code),
// Ballistics (ballist.txt).
#include "MvwCore.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace mvw
{
namespace
{
constexpr INT32 SKILLS = 28;
constexpr INT32 LEVELS = 4; // none, basic, advanced, expert
constexpr INT32 TERRAINS = 9;
constexpr INT32 ORIGINAL = -1; // the value the game started with (with .bin files and data files of the mods)
constexpr INT32 EASY_STEP = 100; // a step on grass
constexpr INT32 TENT = 25;       // what a First Aid Tent heals at most without the skill
constexpr INT32 SAVE_VERSION = 1;
constexpr LPCSTR SAVE_SECTION = "DeathStare.MvWorldErm.SecSkills";

enum class Unit
{
    PERCENT, // float, 0.1 = 10%
    NUMBER,  // INT32
    HEALING, // float f: the tent heals up to (1 + f) * 25
    SEA,     // INT32 movement points, here in percent more than without the skill
    TERRAIN, // INT32 costs, one row of four per terrain, here in points less than without the skill
};

struct SkillTable
{
    INT32 skill;
    LPCSTR name; // for the log
    Unit unit;
    INT32 highest;
    UINT entry;  // the last four bytes of the instruction that reads the table: its address
    UINT usual;  // the address if no mod has moved the table
    INT32 *cells;                    // nullptr = not connected
    INT32 found[TERRAINS * LEVELS];  // before any script
    INT32 script[LEVELS];            // set by a script, ORIGINAL = not set; goes into the saved game

    INT32 Cells() const
    {
        return unit == Unit::TERRAIN ? TERRAINS * LEVELS : LEVELS;
    }
    bool IsFloat() const
    {
        return unit == Unit::PERCENT || unit == Unit::HEALING;
    }
    // At sea and for terrains the other levels are counted from "none".
    bool HasNone() const
    {
        return unit != Unit::SEA && unit != Unit::TERRAIN;
    }
};

SkillTable tables[] = {
    {0, "Pathfinding", Unit::TERRAIN, 100, 0x4B14A0 + 0x67, 0x63E510},
    {1, "Archery", Unit::PERCENT, 1000, 0x4E43D0 + 0x17, 0x63E9E8},
    {2, "Logistics", Unit::PERCENT, 1000, 0x4E4C00 + 0x2E9, 0x63EA68},
    {3, "Scouting", Unit::NUMBER, 50, 0x4E42E0 + 0x18, 0x63E9D8},
    {4, "Diplomacy", Unit::PERCENT, 100, 0x4E47F0 + 0x17, 0x63EA38},
    {5, "Navigation", Unit::SEA, 1000, 0x4E4C00 + 0x3F, 0x698B3C},
    {6, "Leadership", Unit::NUMBER, 100, 0x4E3C20 + 0x2B, 0x63E9A8},
    {8, "Mysticism", Unit::NUMBER, 9999, 0x4E41B0 + 0x18, 0x63E9C8},
    {9, "Luck", Unit::NUMBER, 100, 0x4E3930 + 0xC6, 0x63E998},
    {11, "Eagle Eye", Unit::PERCENT, 100, 0x4E4690 + 0x17, 0x63EA28},
    {12, "Necromancy", Unit::PERCENT, 100, 0x4E3F40 + 0x19, 0x63E9B8},
    {13, "Estates", Unit::NUMBER, 1000000, 0x4E4600 + 0x1E, 0x63EA18},
    {20, "Artillery", Unit::NUMBER, 100, 0x443560 + 0xA5, 0x63B810},
    {21, "Learning", Unit::PERCENT, 1000, 0x4E4AB0 + 0x14, 0x63EA58},
    {22, "Offense", Unit::PERCENT, 1000, 0x4E4520 + 0x14, 0x63E9F8},
    {23, "Armorer", Unit::PERCENT, 100, 0x4E4580 + 0x14, 0x63EA08},
    {24, "Intelligence", Unit::PERCENT, 1000, 0x4E4B20 + 0x14, 0x63EA88},
    {25, "Sorcery", Unit::PERCENT, 1000, 0x4E59D0 + 0x15C, 0x63EA78},
    {26, "Resistance", Unit::PERCENT, 100, 0x4E4950 + 0x17, 0x63EA48},
    {27, "First Aid", Unit::HEALING, 10000, 0x4E4B90 + 0x14, 0x63EA98},
};

SkillTable *TableOf(INT32 skill)
{
    for (SkillTable &table : tables)
        if (table.skill == skill)
            return &table;
    return nullptr;
}

float AsFloat(INT32 bits)
{
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

INT32 AsBits(float value)
{
    INT32 bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

INT32 Rounded(double value)
{
    return INT32(std::floor(value + 0.5));
}

// ------------------------------------------------------------------------------------------------
// Values as scripts see them
// ------------------------------------------------------------------------------------------------

// cells: the table of the game or table.found
INT32 Value(const SkillTable &table, const INT32 *cells, INT32 level)
{
    switch (table.unit)
    {
    case Unit::PERCENT:
        return Rounded(AsFloat(cells[level]) * 100.0);
    case Unit::HEALING:
        return Rounded((AsFloat(cells[level]) + 1.0) * TENT);
    case Unit::SEA:
        return cells[0] > 0 ? Rounded(cells[level] * 100.0 / cells[0]) - 100 : 0;
    case Unit::TERRAIN: {
        INT32 less = 0; // the worst terrain shows it best: the others reach 100 earlier
        for (INT32 row = 0; row < TERRAINS; ++row)
            less = (std::max)(less, cells[row * LEVELS] - cells[row * LEVELS + level]);
        return less;
    }
    default:
        return cells[level];
    }
}

INT32 CurrentValue(const SkillTable &table, INT32 level)
{
    // A reduction greater than the worst terrain needs cannot be read from the costs.
    if (table.unit == Unit::TERRAIN && table.script[level] != ORIGINAL)
        return table.script[level];
    return Value(table, table.cells, level);
}

void WriteCells(const SkillTable &table, const INT32 (&wanted)[TERRAINS * LEVELS])
{
    const size_t size = table.Cells() * sizeof(INT32);
    DWORD protection = 0;
    if (!std::memcmp(table.cells, wanted, size) ||
        !VirtualProtect(table.cells, size, PAGE_EXECUTE_READWRITE, &protection))
        return;
    std::memcpy(table.cells, wanted, size);
    VirtualProtect(table.cells, size, protection, &protection);
}

// Only the cells of this level are written: the others may belong to a script that uses !!UN:C.
void SetLevel(SkillTable &table, INT32 level, INT32 value)
{
    INT32 wanted[TERRAINS * LEVELS];
    std::memcpy(wanted, table.cells, table.Cells() * sizeof(INT32));
    for (INT32 cell = level; cell < table.Cells(); cell += LEVELS)
    {
        const INT32 none = table.found[cell - level];
        INT32 &target = wanted[cell];
        if (value == ORIGINAL)
            target = table.found[cell];
        else if (table.unit == Unit::PERCENT)
            target = AsBits(float(value) / 100.0f);
        else if (table.unit == Unit::HEALING)
            target = AsBits((float(value) + 0.01f) / TENT - 1.0f); // the game cuts off the fraction
        else if (table.unit == Unit::SEA)
            target = Rounded(none * (100.0 + value) / 100.0);
        else if (table.unit == Unit::TERRAIN)
            target = none > EASY_STEP ? (std::max)(none - value, EASY_STEP) : none;
        else
            target = value;
    }
    WriteCells(table, wanted);
    table.script[level] = value;
}

// ------------------------------------------------------------------------------------------------
// Finding the tables
// ------------------------------------------------------------------------------------------------

bool Readable(UINT address, UINT size)
{
    MEMORY_BASIC_INFORMATION info = {};
    if (!VirtualQuery(reinterpret_cast<void *>(address), &info, sizeof(info)) || info.State != MEM_COMMIT ||
        (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    return address + size <= reinterpret_cast<UINT>(info.BaseAddress) + info.RegionSize;
}

// Something else than a table of this skill would show numbers out of all proportion.
bool Plausible(const SkillTable &table, const INT32 *cells)
{
    for (INT32 i = 0; i < table.Cells(); ++i)
    {
        if (table.IsFloat())
        {
            const float value = AsFloat(cells[i]);
            const bool tiny = value != 0.0f && std::fabs(value) < 0.0001f; // what a whole number looks like
            if (!(value >= -100.0f && value <= 1000.0f) || tiny)
                return false;
        }
        else if (cells[i] < -1000000 || cells[i] > 1000000)
            return false;
    }
    return table.unit != Unit::SEA || cells[0] > 0;
}

std::string ListOf(const SkillTable &table, const INT32 *cells)
{
    std::string text;
    for (INT32 level = 0; level < LEVELS; ++level)
        text += (level ? " / " : "") + std::to_string(Value(table, cells, level));
    return text;
}

bool Connect(SkillTable &table)
{
    // mov or fld or cmp with [register * 4 + table]: the byte before the address holds the factor 4.
    const bool known = (ByteAt(table.entry - 1) & 0xC0) == 0x80;
    const UINT address = known ? UINT(IntAt(table.entry)) : table.usual;
    const UINT size = table.Cells() * sizeof(INT32);
    INT32 *cells = reinterpret_cast<INT32 *>(address);
    const bool right = Readable(address, size) && Plausible(table, cells);
    Log("  %2d %-13s %s", table.skill, table.name,
        right ? ListOf(table, cells).c_str() : "NOT connected: there is no such table");
    if (!known || address != table.usual || !right)
        Log("     0x%X: %s, table 0x%X, usually 0x%X", table.entry - 3, CodeBytes(table.entry - 3, 7).c_str(), address,
            table.usual);
    if (!right)
        return false;
    std::memcpy(table.found, cells, size);
    table.cells = cells;
    return true;
}

// ------------------------------------------------------------------------------------------------
// ERM
// ------------------------------------------------------------------------------------------------

// The table for a call, or nullptr after an error message.
SkillTable *TableFor(LPCSTR function, INT32 skill)
{
    SkillTable *table = TableOf(skill);
    if (skill < 0 || skill >= SKILLS)
        ShowError(function, "skill", "the skill must be 0 to 27");
    else if (!table)
        ShowError(function, "skill_without_value", "this skill has no number to set");
    else if (!table->cells)
        ShowError(function, "hook", "this part is not connected to the game, see MvWorldErm.log");
    else
        return table;
    return nullptr;
}

// false after an error message. Checked for all levels of a call before the first one is set.
bool MaySet(LPCSTR function, const SkillTable &table, INT32 level, INT32 value)
{
    const INT32 lowest = table.unit == Unit::HEALING ? 1 : 0;
    if (!level && !table.HasNone())
        ShowError(function, "skill_none", "without the skill this value cannot be set");
    else if (value != ORIGINAL && (value < lowest || value > table.highest))
        ShowError(function, "skill_range", "the value is out of range, see the table in README_KO.md (-1 = original)");
    else
        return true;
    return false;
}

// !!FU(MVW_SecSkill):P(skill)/(basic)/(advanced)/(expert)/(none);   ? asks, -1 = original. Levels left out stay.
void __stdcall OnSecSkill(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_SecSkill";
    constexpr INT32 ORDER[LEVELS] = {1, 2, 3, 0}; // x2, x3, x4, x5
    INT32 value[LEVELS];
    bool ask[LEVELS];
    const INT32 skill = Era::x[1];
    for (INT32 i = 0; i < LEVELS; ++i)
        value[i] = Era::x[2 + i];
    const INT32 given = ParameterCount() - 1;
    if (given < 1 || given > LEVELS)
        return ShowError(NAME, "skill_values", "write P(skill)/(basic)/(advanced)/(expert)/(without the skill)");
    SkillTable *table = TableFor(NAME, skill);
    if (!table)
        return;
    for (INT32 i = 0; i < given; ++i)
        ask[i] = IsQuestion(2 + i);
    for (INT32 i = 0; i < given; ++i)
        if (!ask[i] && !MaySet(NAME, *table, ORDER[i], value[i]))
            return;
    for (INT32 i = 0; i < given; ++i)
        if (!ask[i])
            SetLevel(*table, ORDER[i], value[i]);
    for (INT32 i = 0; i < given; ++i)
        if (ask[i])
            Era::x[2 + i] = CurrentValue(*table, ORDER[i]);
}

// !!FU(MVW_SecSkillLevel):P(skill)/(level 0..3)/(value);   ? instead of the value asks.
void __stdcall OnSecSkillLevel(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_SecSkillLevel";
    const INT32 skill = Era::x[1];
    const INT32 level = Era::x[2];
    const INT32 value = Era::x[3];
    if (ParameterCount() != 3)
        return ShowError(NAME, "skill_level_values", "write P(skill)/(level 0 to 3)/(value)");
    SkillTable *table = TableFor(NAME, skill);
    if (!table)
        return;
    if (level < 0 || level >= LEVELS)
        return ShowError(NAME, "skill_level", "the level must be 0 (none) to 3 (expert)");
    if (IsQuestion(3))
        Era::x[3] = CurrentValue(*table, level);
    else if (MaySet(NAME, *table, level, value))
        SetLevel(*table, level, value);
}

struct SaveData
{
    INT32 version;
    INT32 script[SKILLS][LEVELS];
};

void __stdcall OnSavegameWrite(Era::TEvent *)
{
    SaveData data;
    data.version = SAVE_VERSION;
    std::fill(&data.script[0][0], &data.script[0][0] + SKILLS * LEVELS, ORIGINAL);
    for (const SkillTable &table : tables)
        std::copy(table.script, table.script + LEVELS, data.script[table.skill]);
    Era::WriteSavegameSection(sizeof(data), &data, SAVE_SECTION);
}

void __stdcall OnSavegameRead(Era::TEvent *)
{
    ResetSkills();
    SaveData data = {};
    if (Era::ReadSavegameSection(sizeof(data), &data, SAVE_SECTION) != sizeof(data) || data.version != SAVE_VERSION)
        return;
    for (SkillTable &table : tables)
        for (INT32 level = 0; table.cells && level < LEVELS; ++level)
        {
            const INT32 value = data.script[table.skill][level];
            if (value >= 0 && value <= table.highest && (level || table.HasNone()))
                SetLevel(table, level, value);
        }
}
} // namespace

// A new map, the main menu, or before the values of a saved game.
void ResetSkills()
{
    for (SkillTable &table : tables)
        for (INT32 level = 0; level < LEVELS; ++level)
            if (table.cells && table.script[level] != ORIGINAL)
                SetLevel(table, level, ORIGINAL);
}

void InstallSkills()
{
    Log("Secondary skills (none / basic / advanced / expert before any script):");
    if (!HookAllowed("skill_values"))
        return;
    bool all = true;
    for (SkillTable &table : tables)
        all = Connect(table) && all;
    if (all)
        hookBits |= HOOK_SKILL_VALUES;
}

void RegisterSkills()
{
    for (SkillTable &table : tables)
        std::fill(table.script, table.script + LEVELS, ORIGINAL);
    Era::RegisterHandler(OnSecSkill, "MVW_SecSkill");
    Era::RegisterHandler(OnSecSkillLevel, "MVW_SecSkillLevel");
    Era::RegisterHandler(OnSavegameWrite, "OnSavegameWrite");
    Era::RegisterHandler(OnSavegameRead, "OnSavegameRead");
}
} // namespace mvw
