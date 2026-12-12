// Where the action rows come from, besides the game itself: Combat_MvStackAbility (MSA), the mod's ERM settings,
// and the texts of Lang\mv_stack_actions.json. Nothing here is required: a missing piece turns its part off.
#include "pch.h"
#include <tlhelp32.h>
#include <cstring>

namespace switcher
{
LPCSTR Text(LPCSTR key, LPCSTR fallback)
{
    char fullKey[128];
    snprintf(fullKey, sizeof(fullKey), "mv_stack_actions.%s", key);
    bool found = false;
    LPCSTR text = EraJS::read(fullKey, found);
    return found && text && text[0] ? text : fallback;
}

INT JsonInt(LPCSTR key, INT fallback)
{
    char fullKey[128];
    snprintf(fullKey, sizeof(fullKey), "mv_stack_actions.%s", key);
    bool found = false;
    const INT value = EraJS::readInt(fullKey, found);
    return found ? value : fallback;
}

bool CombatCursorHas(INT frame)
{
    // CRCOMBAT.def does not change while the game runs: count its frames once.
    static INT frames = -1;
    if (frames < 0)
    {
        frames = 0;
        if (H3LoadedDef *def = H3LoadedDef::Load("CRCOMBAT.def"))
        {
            if (def->groupsCount && def->groups[0])
                frames = def->groups[0]->count;
            def->Dereference();
        }
    }
    return frame >= 0 && frame < frames;
}

void SetCombatCursor(INT frame)
{
    if (CombatCursorHas(frame))
        P_MouseManager->SetCursor(frame, 2);
}

void ErtValues::Set(LPCSTR token, INT value)
{
    char buffer[24];
    snprintf(buffer, sizeof(buffer), "%d", value);
    items.emplace_back(token, buffer);
}

void ErtValues::Set(LPCSTR token, LPCSTR value)
{
    items.emplace_back(token, value ? value : "");
}

// %Y21, %Z-2, %z-4 ... are replaced by the values given for "Y21", "Z-2", "z-4". The longest matching token wins
// (%Y2 is not taken out of %Y21). Unknown tokens stay as they are, %% becomes %.
std::string FormatErt(LPCSTR text, const ErtValues &values)
{
    std::string out;
    if (!text)
        return out;
    for (LPCSTR p = text; *p;)
    {
        if (*p != '%')
        {
            out += *p++;
            continue;
        }
        if (p[1] == '%')
        {
            out += '%';
            p += 2;
            continue;
        }
        const std::pair<std::string, std::string> *best = nullptr;
        for (const auto &item : values.items)
            if (!std::strncmp(p + 1, item.first.c_str(), item.first.size()) &&
                (!best || item.first.size() > best->first.size()))
                best = &item;
        if (best)
        {
            out += best->second;
            p += 1 + best->first.size();
        }
        else
            out += *p++;
    }
    return out;
}

namespace source
{
namespace
{
typedef INT32(__stdcall *QueryStackFn)(INT32 stackId, INT32 what);
QueryStackFn queryStack = nullptr;
bool querySearched = false;

// MSA's export, wherever the .era/.dll is (any loaded module that has it).
QueryStackFn FindQuery()
{
    if (querySearched)
        return queryStack;
    querySearched = true;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snapshot == INVALID_HANDLE_VALUE)
        return nullptr;
    MODULEENTRY32 entry = {};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Module32First(snapshot, &entry); more && !queryStack; more = Module32Next(snapshot, &entry))
        queryStack = reinterpret_cast<QueryStackFn>(GetProcAddress(entry.hModule, "MSA_QueryStack"));
    CloseHandle(snapshot);
    return queryStack;
}

INT Query(const H3CombatCreature *stack, INT what, INT missing)
{
    if (!stack)
        return missing;
    const QueryStackFn query = FindQuery();
    if (!query)
        return missing;
    const INT value = query(stack->Index(), what);
    return value == -2 ? missing : value;
}

constexpr INT ARCHANGEL_TYPE = 13;
constexpr INT SUPREME_ARCHANGEL_TYPE = 150; // WoG
constexpr INT FAERIE_DRAGON_TYPE = 134;
constexpr INT SANTA_GREMLIN_TYPE = 173;

} // namespace

INT StackKind(const H3CombatCreature *stack)
{
    return Query(stack, 1, -2);
}

INT AreaShotSetting(const H3CombatCreature *stack)
{
    return Query(stack, 2, -1);
}

bool HasStrikeAndReturn(const H3CombatCreature *stack)
{
    if (!stack)
        return false;
    const INT type = stack->type;
    // The harpy comparisons use imm8; the darkness dragon comparison uses imm32. 0x71E433: WoG / Typhon ability.
    if (type == static_cast<signed char>(ByteAt(0x75E05B)) || type == static_cast<signed char>(ByteAt(0x75E060)) ||
        type == IntAt(0x75E064) || CDECL_1(BOOL, 0x71E433, stack))
        return true;
    // The mod lists its own units in ERM: !!SN:W^<type> Monster's has Strike and Return^/1;
    char name[64];
    snprintf(name, sizeof(name), "%d Monster's has Strike and Return", type);
    return Era::GetAssocVarIntValue && Era::GetAssocVarIntValue(name) == 1;
}

bool CanResurrect(const H3CombatCreature *stack)
{
    if (!stack)
        return false;
    const INT kind = StackKind(stack);
    if (kind == 2)
        return true;
    if (kind == 1 || kind == -1)
        return false;
    return stack->type == ARCHANGEL_TYPE || stack->type == SUPREME_ARCHANGEL_TYPE;
}

INT CastSource(const H3CombatCreature *stack)
{
    if (!stack)
        return 0;
    // Combat_MvStackAbility's own setting comes first: it changes the creature spell itself.
    const INT kind = StackKind(stack);
    if (kind == 1 || kind == 2)
        return 1;
    if (kind == -1)
        return 0;
    // Lang json: "cast_units": { "131": "0" } hides the row, "1" always shows it.
    char key[64];
    snprintf(key, sizeof(key), "cast_units.%d", stack->type);
    const INT forced = JsonInt(key, -1);
    if (forced == 0 || forced == 1)
        return forced;
    // The game's own creature spells: the Faerie Dragon's (and WoG's Santa Gremlin's) attack spells, the
    // Archangel's resurrection. A spell count alone (the mod's Phoenix rebirth...) is not a spell to cast.
    const INT type = stack->type;
    if (type == FAERIE_DRAGON_TYPE || type == SANTA_GREMLIN_TYPE || type == ARCHANGEL_TYPE ||
        type == SUPREME_ARCHANGEL_TYPE)
        return 1;
    // Anything else casts only when the game (with the Typhon editor's spells) says it can somewhere.
    return -1;
}

INT ErmFunctionId(LPCSTR name)
{
    // ERA keeps the number of every named ERM function in a variable of the same name (i^name^).
    return Era::GetAssocVarIntValue && name ? Era::GetAssocVarIntValue(name) : 0;
}

void SetErmInt(LPCSTR name, INT value)
{
    if (Era::SetAssocVarIntValue && name)
        Era::SetAssocVarIntValue(name, value);
}

bool CallErm(INT functionId, const INT *args, INT count, INT *results)
{
    if (functionId <= 0 || !Era::FireErmEvent || !Era::GetArgXVars || !Era::GetRetXVars)
        return false;
    Era::TXVars *argVars = Era::GetArgXVars();
    Era::TXVars *retVars = Era::GetRetXVars();
    if (!argVars || !retVars)
        return false;
    INT *arguments = *argVars;
    INT *returned = *retVars;
    INT savedArguments[16], savedReturned[16];
    memcpy(savedArguments, arguments, sizeof(savedArguments));
    memcpy(savedReturned, returned, sizeof(savedReturned));
    memset(arguments, 0, sizeof(savedArguments));
    for (INT i = 0; i < count && i < 16; ++i)
        arguments[i] = args[i];
    memcpy(returned, arguments, sizeof(savedReturned));
    // ERM commands may use the game's text buffer.
    char text[512];
    strncpy(text, h3_TextBuffer, sizeof(text) - 1);
    text[sizeof(text) - 1] = '\0';
    Era::FireErmEvent(functionId);
    if (results)
        memcpy(results, returned, 16 * sizeof(INT));
    memcpy(arguments, savedArguments, sizeof(savedArguments));
    memcpy(returned, savedReturned, sizeof(savedReturned));
    strcpy(h3_TextBuffer, text);
    return true;
}

std::string ErmString(INT index)
{
    // As Combat_MvStackAbility reads them: z1..z1000, the function's z-1..z-10, and ERA's temporary strings
    // (a ^literal^ in !!FU:P arrives as an index over 1000).
    constexpr UINT LOCAL_Z = 0xA46D28;   // z-1 .. z-10 of the current ERM function
    constexpr UINT ERT_STRING = 0x776620; // cdecl (index) -> char*
    const char *text = nullptr;
    if (index >= 1 && index <= 1000 && Era::z)
        text = Era::z[index];
    else if (index <= -1 && index >= -10)
        text = reinterpret_cast<const char *>(LOCAL_Z + (-index - 1) * sizeof(Era::TErmZVar));
    else if (index > 1000)
        text = CDECL_1(const char *, ERT_STRING, index);
    if (!text || !text[0] || std::strcmp(text, "STRING NOT FOUND") == 0)
        return std::string();
    return std::string(text);
}
} // namespace source
} // namespace switcher
