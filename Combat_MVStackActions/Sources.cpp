// Where the action rows come from, besides the game itself: Combat_MvStackAbility (MSA), the mod's ERM settings,
// and the texts of Lang\mv_stack_actions.json. Nothing here is required: a missing piece turns its part off.
#include "pch.h"
#include <tlhelp32.h>
#include <cstdarg>
#include <cstring>
#include <map>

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

INT ResurrectHitPoints(const H3CombatCreature *stack)
{
    if (!stack)
        return 100;
    const INT fromQuery = Query(stack, 3, -1);
    if (fromQuery > 0)
        return fromQuery;
    // Older Combat_MvStackAbility: its ERM function (x4 = hit points per creature, already 100 when unset).
    const INT function = ErmFunctionId("MSA_GetStackResurrector");
    if (function > 0 && StackKind(stack) == 2)
    {
        const INT args[1] = {stack->Index()};
        INT results[16] = {};
        if (CallErm(function, args, 1, results) && results[3] > 0)
            return results[3];
    }
    return 100;
}

INT CastSource(const H3CombatCreature *stack)
{
    if (!stack)
        return CAST_NONE;
    // Lang json: "cast_units": { "131": "0" } never gives the spell row, "1" always does.
    char key[64];
    snprintf(key, sizeof(key), "cast_units.%d", stack->type);
    const INT forced = JsonInt(key, -1);
    if (forced == 0)
        return CAST_NONE;
    if (forced == 1)
        return CAST_ENEMY;
    // Raising the dead (Archangels, Combat_MvStackAbility resurrectors) is cast on allies' corpses: no row, the
    // spell cursor comes in the ordinary modes, as in the game.
    if (CanResurrect(stack))
        return CAST_FRIENDLY;
    const INT kind = StackKind(stack);
    if (kind == -1)
        return CAST_NONE;
    // The Faerie Dragon's (and WoG's Santa Gremlin's) attack spells.
    const INT type = stack->type;
    if (type == FAERIE_DRAGON_TYPE || type == SANTA_GREMLIN_TYPE)
        return CAST_ENEMY;
    // Combat_MvStackAbility casters and the Typhon editor's spells: the game says where they can be cast; a stack
    // gets the row once it can cast on an enemy. A spell count alone (the Phoenix's rebirth...) is no spell.
    return CAST_ASK;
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

namespace
{
// MvStackActions.log next to the game's exe, started on the first line of a game session.
std::string DebugLogPath()
{
    char path[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    std::string dir(path, n);
    const size_t slash = dir.find_last_of("\\/");
    dir = slash == std::string::npos ? std::string() : dir.substr(0, slash + 1);
    return dir + "MvStackActions.log";
}
} // namespace

bool DebugEnabled()
{
    // Read every time: at game start the Lang json may not be loaded yet.
    return JsonInt("debug", 0) == 1;
}

void DebugLog(const char *format, ...)
{
    if (!format || !DebugEnabled())
        return;
    static bool started = false;
    FILE *file = nullptr;
    if (fopen_s(&file, DebugLogPath().c_str(), started ? "a" : "w") != 0 || !file)
        return;
    if (!started)
    {
        started = true;
        SYSTEMTIME t;
        GetLocalTime(&t);
        fprintf(file, "Combat_MVStackActions log, %04d-%02d-%02d %02d:%02d:%02d\n", t.wYear, t.wMonth, t.wDay, t.wHour,
                t.wMinute, t.wSecond);
    }
    va_list args;
    va_start(args, format);
    vfprintf(file, format, args);
    va_end(args);
    fputc('\n', file);
    fclose(file);
}

namespace
{
// "number<TAB>text" lines of the mod's .ert files (as Interface_AdventureInfoPanel reads them): Data\s\*.ert, then
// Mods\*\Data\s\*.ert. Read once, when the first number is not found otherwise.
std::map<INT, std::string> ertFileTexts;
bool ertFilesRead = false;

void ReadErtFile(const std::string &path)
{
    FILE *file = fopen(path.c_str(), "rb");
    if (!file)
        return;
    char line[4096];
    while (fgets(line, sizeof(line), file))
    {
        char *end = nullptr;
        const long id = strtol(line, &end, 10);
        if (end == line || id <= 0)
            continue;
        std::string text(end);
        const size_t first = text.find_first_not_of(" \t\r\n");
        const size_t last = text.find_last_not_of(" \t\r\n");
        text = first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
        if (text.size() >= 2 && text.front() == '"' && text.back() == '"')
            text = text.substr(1, text.size() - 2);
        if (!text.empty())
            ertFileTexts.emplace(static_cast<INT>(id), text); // the first file that has a number keeps it
    }
    fclose(file);
}

void ReadErtFolder(const std::string &folder)
{
    WIN32_FIND_DATAA found;
    HANDLE handle = FindFirstFileA((folder + "*.ert").c_str(), &found);
    if (handle == INVALID_HANDLE_VALUE)
        return;
    do
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            ReadErtFile(folder + found.cFileName);
    while (FindNextFileA(handle, &found));
    FindClose(handle);
}

std::string ErtFromFiles(INT index)
{
    if (!ertFilesRead)
    {
        ertFilesRead = true;
        ReadErtFolder("Data\\s\\");
        WIN32_FIND_DATAA found;
        HANDLE handle = FindFirstFileA("Mods\\*", &found);
        if (handle != INVALID_HANDLE_VALUE)
        {
            do
                if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && found.cFileName[0] != '.')
                    ReadErtFolder(std::string("Mods\\") + found.cFileName + "\\Data\\s\\");
            while (FindNextFileA(handle, &found));
            FindClose(handle);
        }
    }
    const auto text = ertFileTexts.find(index);
    return text != ertFileTexts.end() ? text->second : std::string();
}
} // namespace

// An .ert string by its number (z202291 ...): from the mod's .ert files, else the way ERM reads it (ERA copies it
// into a global named string: !!SN:W^MVA_Ert^/z202291;, and the plugin reads that).
std::string ErtText(INT index)
{
    if (index <= 1000)
        return std::string();
    std::string text = ErtFromFiles(index);
    if (!text.empty())
        return text;
    if (Era::ExecErmCmd && Era::GetAssocVarStrValue && Era::SetAssocVarStrValue)
    {
        Era::SetAssocVarStrValue("MVA_Ert", "");
        char command[64];
        snprintf(command, sizeof(command), "SN:W^MVA_Ert^/z%d;", index);
        Era::ExecErmCmd(command);
        Era::era_str value = Era::GetAssocVarStrValue("MVA_Ert");
        if (value && value[0] && std::strcmp(value, "STRING NOT FOUND") != 0)
            text = value;
        if (value && Era::MemFree)
            Era::MemFree(value);
        Era::SetAssocVarStrValue("MVA_Ert", "");
    }
    return text;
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
    if (text && text[0] && std::strcmp(text, "STRING NOT FOUND") != 0)
        return std::string(text);
    if (index > 1000)
        return ErtText(index);
    return std::string();
}
} // namespace source
namespace option
{
namespace
{
constexpr LPCSTR kIni = "Runtime\\mv_stack_actions.ini";
constexpr LPCSTR kSection = "ActionButton";
constexpr LPCSTR kKey = "ShowNextAction";
INT showNext = -1; // -1 not read yet
} // namespace

bool ButtonShowsNext()
{
    if (showNext < 0)
    {
        showNext = 0;
        static char value[1024]; // ERA writes the whole entry: a buffer as large as the game's text buffer
        value[0] = '\0';
        if (Era::ReadStrFromIni && Era::ReadStrFromIni(kKey, kSection, kIni, value))
            showNext = atoi(value) == 1 ? 1 : 0;
    }
    return showNext == 1;
}

void SetButtonShowsNext(bool next)
{
    showNext = next ? 1 : 0;
    if (Era::WriteStrToIni && Era::SaveIni)
    {
        Era::WriteStrToIni(kKey, next ? "1" : "0", kSection, kIni);
        Era::SaveIni(kIni);
    }
}
} // namespace option
} // namespace switcher
