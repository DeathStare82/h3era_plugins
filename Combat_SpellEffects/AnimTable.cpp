// ERM functions for the battle animation table: which DEF each animation number shows.
//
// The numbers are the ones of !!BM#:V, of the spells' animations and of the game's own effects (18 = the luck
// clover, 48 = Misfortune, ...). The game keeps them in one table of 12-byte rows (homm3-decomp src/cmbtmgr.cpp,
// g_spellEffectTraits; H3API h3::H3MagicAnimation):
//   +0 DEF name      the picture
//   +4 name          the "Immersion" sound effect name (not used here)
//   +8 placement     bits 0..3: where it is drawn on a stack, bit 8 (256): see-through
// WoG moves the table and the game's code finds it through the operand H3API reads (0x43F77B + 3), so the plugin
// reads that operand at every call.
//
// combatManager::loadSpellEffect(effect) (homm3-decomp src/spells.cpp) keeps the last DEF it loaded together with
// its number, and loads again only when the number differs. When a number whose DEF is kept there gets another DEF,
// the kept number is set to -2: the next animation (or the end of the battle) lets the old DEF go and, for the
// animation, loads the new one.
//
// Functions (see README_KO.md, part 7):
//   !!FU(SE_GetAnimDef):P(number)/(z variable)/?(placement)/?(changed);
//   !!FU(SE_SetAnimDef):P(number)/(DEF name)/?(done);
//   !!FU(SE_SetAnimType):P(number)/(placement)/?(done);
//   !!FU(SE_ResetAnimDef):P(number, -1 = all);
//   !!FU(SE_GetAnimCount):P?(count);
#include "SpellEffects.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>

namespace spell_effects
{
namespace
{
constexpr LPCSTR LOG_SOURCE = "SpellEffects";

constexpr UINT TABLE_OPERAND = 0x43F77B + 3; // H3API H3MagicAnimation::Get: the table's address in the code
constexpr UINT TYPE_OPERAND = 0x43E503;      // army::drawToBuffer: mov eax, [eax*4 + &table[0].placement]
constexpr INT32 MAX_ROWS = 1024;             // the rows are counted until one is not a row (see CountRows)
constexpr INT32 PLACEMENT_BITS = 0x10F;      // bits 0..3 and 256: anything else is no placement

constexpr UINT COMBAT_MANAGER = 0x699420;    // pointer to combatManager (H3API H3CombatManager::Get)
constexpr UINT CM_ANIM_ID = 0x132EC;         // combatManager: number of the DEF loadSpellEffect keeps
constexpr UINT LOAD_DEF = 0x55C9C0;          // ResourceManager::GetSprite(name) -> DEF or nullptr (H3API Load)

constexpr UINT ERT_STRING = 0x776620;        // cdecl (index) -> text of a string argument > 1000 (^text^)
constexpr UINT LOCAL_Z = 0xA46D28;           // z-1 .. z-10 of the running ERM function (Combat_MvBattleErm)
constexpr size_t Z_SIZE = sizeof(Era::TErmZVar);

struct Row
{
    LPCSTR def;
    LPCSTR name;
    INT32 placement;
};
static_assert(sizeof(Row) == 12, "a row of the animation table is 12 bytes");

struct Original
{
    LPCSTR def;
    INT32 placement;
};

Row *countedTable = nullptr;
INT32 countedRows = 0;
std::map<INT32, Original> originals; // rows the plugin changed, as they were before
Row *originalsTable = nullptr;       // the table those rows belong to
std::set<std::string> names;         // every DEF name set so far: the rows point into it for good

void Log(LPCSTR operation, LPCSTR text)
{
    if (Era::WriteLog)
        Era::WriteLog(LOG_SOURCE, operation, text);
}

void Error(LPCSTR function, LPCSTR text, LPCSTR detail = nullptr)
{
    char line[512];
    std::snprintf(line, sizeof(line), "%s: %s%s%s", function, text, detail ? ": " : "", detail ? detail : "");
    Log("ERM", line);
}

bool Readable(const void *address, size_t size)
{
    UINT_PTR at = reinterpret_cast<UINT_PTR>(address);
    const UINT_PTR end = at + size;
    if (!at || end < at)
        return false;
    constexpr DWORD READ = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                           PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    while (at < end)
    {
        MEMORY_BASIC_INFORMATION info;
        if (!VirtualQuery(reinterpret_cast<LPCVOID>(at), &info, sizeof(info)) || info.State != MEM_COMMIT ||
            (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !(info.Protect & READ))
            return false;
        at = reinterpret_cast<UINT_PTR>(info.BaseAddress) + info.RegionSize;
    }
    return true;
}

// A short printable text; with needDef it has to end in ".def" as every animation of the game does.
bool IsName(LPCSTR text, bool needDef)
{
    size_t length = 0;
    for (;; ++length)
    {
        const bool newPage = length == 0 || ((reinterpret_cast<UINT_PTR>(text) + length) & 0xFFF) == 0;
        if (length > 100 || (newPage && !Readable(text + length, 1)))
            return false;
        const UINT8 c = static_cast<UINT8>(text[length]);
        if (!c)
            break;
        if (c < 0x20 || c == 0x7F)
            return false;
    }
    return !needDef || (length > 4 && _stricmp(text + length - 4, ".def") == 0);
}

bool IsRow(const Row *row)
{
    return Readable(row, sizeof(Row)) && row->def && IsName(row->def, true) &&
           (!row->name || IsName(row->name, false)) && (row->placement & ~PLACEMENT_BITS) == 0;
}

Row *Table()
{
    if (!Readable(reinterpret_cast<const void *>(TABLE_OPERAND), 4))
        return nullptr;
    Row *const table = *reinterpret_cast<Row *const *>(TABLE_OPERAND);
    static bool checked = false;
    if (!checked)
    {
        checked = true;
        const UINT placement = Readable(reinterpret_cast<const void *>(TYPE_OPERAND), 4)
                                   ? *reinterpret_cast<const UINT *>(TYPE_OPERAND)
                                   : 0;
        char text[160];
        std::snprintf(text, sizeof(text), "animation table at 0x%X (the placement read at 0x%X points to 0x%X%s)",
                      reinterpret_cast<UINT>(table), TYPE_OPERAND, placement,
                      placement == reinterpret_cast<UINT>(table) + 8 ? ", the same table" : ", ANOTHER place");
        Log("ERM", text);
    }
    return table;
}

// Rows from the first one on, as long as they look like rows (a DEF name, a name, a placement). The game's own
// table has 83 (0..82); what follows it in the game is a list of names, which fails the placement test.
INT32 CountRows(Row *table)
{
    if (!table)
        return 0;
    if (table != countedTable)
    {
        INT32 count = 0;
        while (count < MAX_ROWS && IsRow(table + count))
            ++count;
        countedTable = table;
        countedRows = count;
        char text[96];
        std::snprintf(text, sizeof(text), "animation table: %d numbers (0..%d)", count, count - 1);
        Log("ERM", text);
    }
    return countedRows;
}

Row *RowOf(LPCSTR function, INT32 number)
{
    Row *const table = Table();
    const INT32 count = CountRows(table);
    if (!count)
    {
        Error(function, "the animation table was not found");
        return nullptr;
    }
    if (number < 0 || number >= count)
    {
        char detail[64];
        std::snprintf(detail, sizeof(detail), "%d (0..%d)", number, count - 1);
        Error(function, "no such animation number", detail);
        return nullptr;
    }
    return table + number;
}

// String argument: ^text^ (index > 1000), z1..z1000, z-1..z-10 (as Combat_MvBattleErm reads them).
LPCSTR ErmString(INT32 index)
{
    LPCSTR text = nullptr;
    if (index >= 1 && index <= 1000)
        text = Era::z[index];
    else if (index <= -1 && index >= -10)
        text = reinterpret_cast<LPCSTR>(LOCAL_Z + (-index - 1) * Z_SIZE);
    else if (index > 1000)
        text = CDECL_1(LPCSTR, ERT_STRING, index);
    if (!text || !text[0] || std::strcmp(text, "STRING NOT FOUND") == 0)
        return nullptr;
    return text;
}

// The z variable to write into: z1..z1000 or z-1..z-10.
char *ErmZ(INT32 index)
{
    if (index >= 1 && index <= 1000)
        return Era::z[index];
    if (index <= -1 && index >= -10)
        return reinterpret_cast<char *>(LOCAL_Z + (-index - 1) * Z_SIZE);
    return nullptr;
}

void Remember(Row *table, INT32 number, const Row *row)
{
    if (table != originalsTable)
    {
        originals.clear();
        originalsTable = table;
    }
    if (originals.find(number) == originals.end())
        originals[number] = Original{row->def, row->placement};
}

bool Write(Row *row, LPCSTR def, INT32 placement)
{
    DWORD old = 0;
    if (!VirtualProtect(row, sizeof(Row), PAGE_EXECUTE_READWRITE, &old))
        return false;
    row->def = def;
    row->placement = placement;
    DWORD unused = 0;
    VirtualProtect(row, sizeof(Row), old, &unused);
    return true;
}

// The battle keeps the DEF of the last animation it showed, by number; that number gets the new DEF next time.
void ForgetLoaded(INT32 number)
{
    if (!Readable(reinterpret_cast<const void *>(COMBAT_MANAGER), 4))
        return;
    const UINT_PTR combat = *reinterpret_cast<const UINT_PTR *>(COMBAT_MANAGER);
    if (!combat)
        return;
    INT32 &kept = *reinterpret_cast<INT32 *>(combat + CM_ANIM_ID);
    if (kept == number)
        kept = -2; // neither a number nor the "nothing" (-1) the end of the battle asks for: both let it go
}

bool DefExists(LPCSTR name)
{
    H3LoadedDef *const def = THISCALL_1(H3LoadedDef *, LOAD_DEF, name);
    if (!def)
        return false;
    def->Dereference();
    return true;
}

bool Set(LPCSTR function, INT32 number, LPCSTR def, INT32 placement)
{
    Row *const row = RowOf(function, number);
    if (!row)
        return false;
    Remember(Table(), number, row);
    if (!Write(row, def, placement))
    {
        Error(function, "the animation table cannot be written");
        return false;
    }
    ForgetLoaded(number);
    return true;
}

// x1 number, x2 z variable for the DEF name (0: none), out x3 placement (-1: no such number),
// out x4 1 = changed by this plugin (SE_ResetAnimDef takes it back), 0 = as it was
void __stdcall GetAnimDef(Era::TEvent *)
{
    const INT32 number = Era::x[1];
    const INT32 zIndex = Era::x[2];
    Era::x[3] = -1;
    Era::x[4] = 0;
    char *const z = zIndex ? ErmZ(zIndex) : nullptr;
    if (zIndex && !z)
        Error("SE_GetAnimDef", "the second value must be a z variable (z1..z1000, z-1..z-10)");
    if (z)
        z[0] = 0;
    Row *const row = RowOf("SE_GetAnimDef", number);
    if (!row)
        return;
    if (z)
    {
        std::strncpy(z, row->def, Z_SIZE - 1);
        z[Z_SIZE - 1] = 0;
    }
    Era::x[3] = row->placement;
    Era::x[4] = Table() == originalsTable && originals.count(number) ? 1 : 0;
}

// x1 number, x2 DEF name (^name.def^ or a z variable), out x3 1 = done
void __stdcall SetAnimDef(Era::TEvent *)
{
    constexpr LPCSTR FUNCTION = "SE_SetAnimDef";
    const INT32 number = Era::x[1];
    LPCSTR const text = ErmString(Era::x[2]);
    Era::x[3] = 0;
    if (!text)
    {
        Error(FUNCTION, "the DEF name is missing");
        return;
    }
    std::string name(text);
    while (!name.empty() && (name.back() == ' ' || name.back() == '\t'))
        name.pop_back();
    while (!name.empty() && (name.front() == ' ' || name.front() == '\t'))
        name.erase(0, 1);
    if (name.size() < 5 || name.size() > 100 || _stricmp(name.c_str() + name.size() - 4, ".def") != 0)
    {
        Error(FUNCTION, "the name must end in .def", text);
        return;
    }
    Row *const row = RowOf(FUNCTION, number);
    if (!row)
        return;
    if (!DefExists(name.c_str()))
    {
        Error(FUNCTION, "DEF not found", name.c_str());
        return;
    }
    LPCSTR const kept = names.insert(name).first->c_str();
    if (Set(FUNCTION, number, kept, row->placement))
        Era::x[3] = 1;
}

// x1 number, x2 placement (0..4 or 15, + 256 see-through), out x3 1 = done
void __stdcall SetAnimType(Era::TEvent *)
{
    constexpr LPCSTR FUNCTION = "SE_SetAnimType";
    const INT32 number = Era::x[1];
    const INT32 placement = Era::x[2];
    Era::x[3] = 0;
    if ((placement & ~PLACEMENT_BITS) != 0)
    {
        char detail[32];
        std::snprintf(detail, sizeof(detail), "%d", placement);
        Error(FUNCTION, "no such placement (0..15, + 256)", detail);
        return;
    }
    Row *const row = RowOf(FUNCTION, number);
    if (row && Set(FUNCTION, number, row->def, placement))
        Era::x[3] = 1;
}

// x1 number, or -1: every number the plugin changed
void __stdcall ResetAnimDef(Era::TEvent *)
{
    const INT32 number = Era::x[1];
    Row *const table = Table();
    if (!table || table != originalsTable)
        return; // nothing changed in this table
    for (auto it = originals.begin(); it != originals.end();)
    {
        if (number != -1 && it->first != number)
        {
            ++it;
            continue;
        }
        if (Write(table + it->first, it->second.def, it->second.placement))
            ForgetLoaded(it->first);
        it = originals.erase(it);
    }
}

// out x1 how many numbers the table has (0..x1-1)
void __stdcall GetAnimCount(Era::TEvent *)
{
    Era::x[1] = CountRows(Table());
}
} // namespace

void RegisterErmFunctions()
{
    Era::RegisterHandler(GetAnimDef, "SE_GetAnimDef");
    Era::RegisterHandler(SetAnimDef, "SE_SetAnimDef");
    Era::RegisterHandler(SetAnimType, "SE_SetAnimType");
    Era::RegisterHandler(ResetAnimDef, "SE_ResetAnimDef");
    Era::RegisterHandler(GetAnimCount, "SE_GetAnimCount");
}
} // namespace spell_effects
