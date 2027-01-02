// EraEditor_MvSpells: the ERA map editor (h3wmaped.exe) learns the spells 81+ of MV_SpellsExtender.
//
// The game plugin (ERA_MvSpellsExtender) makes spells 81+ real spells from Lang\mv_spells.json. The editor has its
// own spell table (sptraits.txt: spells 0..69 and the creature abilities 70..80) and lists only 0..69, so a spell
// scroll, a shrine, a Pandora's box / event or a seer's hut could not get a spell 81+. This plugin:
//   1. copies the editor's table to a bigger one (256 entries) and fills 81..127 from the same JSON
//      ("name", "short_name", "level", "school", the flag keys, "mana", "power", "effect", "desc_0".."desc_3");
//   2. adds those spells to the four lists: spell scroll (combo box), shrine (list of its level), Pandora's box /
//      event "add spell" (list), seer's hut reward "spell" (combo box);
//   3. lets the 70-spell bit sets of the Pandora dialog ignore numbers 70+ (they threw an error).
// Only the editor changes. Map files keep these spells as they always did (one byte per spell), so the game reads
// them with its own code; the game plugin does the rest there. Numbers above 127 are left out: the editor reads those
// bytes with a sign (128 would come back as -128).
// Hero spells, town guild spells and the map's allowed spells are 70-bit fields in the map file: no room for 81+.
//
// v6.1: the plugin needs nothing from eramap.dll. v6 called Eramap::ConnectEra and read the JSON through it; with the
// editor runtime of this ERA that failed, DllMain returned FALSE and the editor stopped ("Failed to load plugin DLL").
// Now the JSON file is read directly (Lang\mv_spells.json, through ERA's mod folders), the setup runs inside an
// exception guard, and the DLL always loads: at worst it does nothing and says why in EraEditor_MvSpells.log.
#include "framework.h"
#include "..\headers\json.hpp"
#include <cstdarg>
#include <deque>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

Patcher *globalPatcher = nullptr;
PatcherInstance *_PI = nullptr;

namespace
{
constexpr LPCSTR INSTANCE_NAME = "EraPlugin.EraEditor_MvSpells.Multiverse";

// ----------------------------------------------------------------------------------------------------------------
// h3wmaped.exe (the ERA map editor; Eramap::IsMapEditor checks its signature)
// ----------------------------------------------------------------------------------------------------------------
constexpr UINT SPELL_TABLE_PTR = 0x593508;    // the editor's spell table pointer; every user reads it
constexpr UINT SPELL_TABLE_STATIC = 0x590A00; // ... where it points: 81 entries, filled by LOAD_SPTRAITS
constexpr UINT LOAD_SPTRAITS = 0x4B936C;      // cdecl bool(): reads sptraits.txt (called once at start, 0x45C731)
constexpr UINT SELECT_CTOR = 0x40993D;        // TSelectSpellDlg(parent TSpellsDlg *, bitset<70> *, selected)
constexpr UINT SELECT_LIST_END = 0x409B49;    // its OnInitDialog after the spell loop (esi = dialog)
constexpr UINT BITSET_SET_CHECK = 0x40B7E5;   // bitset<70>::set(pos, value): cmp edi, 46h / jb (else: throw)
constexpr UINT BITSET_SET_END = 0x40B820;     // ... its end: mov eax, esi / pop edi / pop esi / ret 8
constexpr UINT SEER_LIST_END = 0x413FEB;      // TRewardSpellDlg::OnInitDialog after the spell loop (esi = dialog)
constexpr UINT SHRINE_LIST_END = 0x4B8B7F;    // TShrinePropsDlg::OnInitDialog after the spell loop (esi, ebp-20h)
constexpr UINT SCROLL_LIST_END = 0x4B9BDB;    // TSpellScrollPropsGeneralPage::OnInitDialog after the loop (esi)

// dialog fields (this = esi)
constexpr UINT SELECT_LIST = 0xC4;      // TSelectSpellDlg: list box HWND
constexpr UINT SELECT_CHOSEN = 0x5C;    // TSelectSpellDlg: the spell to select (-1 none)
constexpr UINT SPELLS_DLG_LIST = 0x9C;  // TSpellsDlg (Pandora's box / event spells): list box HWND
constexpr UINT SEER_COMBO = 0x78;       // TRewardSpellDlg: combo box HWND
constexpr UINT SHRINE_LIST = 0x78;      // TShrinePropsDlg: list box HWND
constexpr INT32 SHRINE_LEVEL = -0x20;   // TShrinePropsDlg::OnInitDialog: [ebp-20h] = level of the shrine
constexpr UINT SHRINE_FIXED = 0xD4;     // TShrinePropsDlg: 1 = the shrine has its own spell (not random)
constexpr UINT SHRINE_SPELL = 0xE0;     // TShrinePropsDlg: that spell
constexpr UINT SCROLL_COMBO = 0xA8;     // TSpellScrollPropsGeneralPage: combo box HWND
constexpr UINT SCROLL_SPELL = 0x114;    // TSpellScrollPropsGeneralPage: the scroll's spell

// list box / combo box messages (the values the editor itself sends)
constexpr UINT MSG_LB_ADDSTRING = 0x180, MSG_LB_SETITEMDATA = 0x19A, MSG_LB_GETCOUNT = 0x18B, MSG_LB_GETITEMDATA = 0x199;
constexpr UINT MSG_CB_ADDSTRING = 0x143, MSG_CB_SETITEMDATA = 0x151;

// H3Spell (0x88 bytes, the same as in the game)
constexpr UINT SPELL_SIZE = 0x88;
constexpr UINT SP_ANIMATION = 0x08, SP_SOUND = 0x04, SP_FLAGS = 0x0C, SP_NAME = 0x10, SP_SHORT = 0x14,
               SP_LEVEL = 0x18, SP_SCHOOL = 0x1C, SP_MANA = 0x20, SP_POWER = 0x30, SP_EFFECT = 0x34,
               SP_CHANCE = 0x44, SP_AI = 0x68, SP_DESCRIPTION = 0x78;
constexpr UINT32 FLAG_ARTIFACT_ONLY = 0x2000; // the editor leaves these out of all its lists

constexpr INT32 NATIVE_COUNT = 81; // 0..69 spells, 70..80 creature abilities
constexpr INT32 FIRST_EXTRA = 81;
constexpr INT32 LAST_EXTRA = 127;  // see the top
constexpr INT32 TABLE_SIZE = 256;  // any byte from a map stays inside the table

alignas(4) BYTE table[TABLE_SIZE * SPELL_SIZE] = {};
bool tableReady = false;

struct Extra
{
    INT32 id;
    bool shrine; // "shrine": "0" keeps it out of shrines
};
std::vector<Extra> extras; // the spells 81..127 the JSON names, by number

void *selectParent = nullptr; // the TSpellsDlg that opened the TSelectSpellDlg now being set up

template <typename T> T &At(void *base, UINT offset)
{
    return *reinterpret_cast<T *>(reinterpret_cast<BYTE *>(base) + offset);
}

// ----------------------------------------------------------------------------------------------------------------
// Log (h3wmaped folder, EraEditor_MvSpells.log)
// ----------------------------------------------------------------------------------------------------------------
void Log(const char *format, ...)
{
    static bool first = true;
    char path[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (!n || n >= MAX_PATH)
        return;
    char *slash = std::strrchr(path, '\\');
    if (!slash)
        return;
    std::strcpy(slash + 1, "EraEditor_MvSpells.log");
    FILE *file = std::fopen(path, first ? "w" : "a");
    first = false;
    if (!file)
        return;
    va_list args;
    va_start(args, format);
    std::vfprintf(file, format, args);
    va_end(args);
    std::fputc('\n', file);
    std::fclose(file);
}

// ----------------------------------------------------------------------------------------------------------------
// JSON: the game plugin's file Lang\mv_spells.json, {"mv_spells": {"85": {"name": "...", "level": "3", ...}}}.
// Read straight from the file (UTF-8), texts turned into the Windows code page the editor shows (Korean: 949).
// ----------------------------------------------------------------------------------------------------------------
nlohmann::json spellsJson;     // the "mv_spells" object
std::deque<std::string> texts; // every text handed to the editor stays here (the table keeps pointers)
std::string jsonPath;

std::string ExeFolder()
{
    char path[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (!n || n >= MAX_PATH)
        return std::string();
    char *slash = std::strrchr(path, '\\');
    if (slash)
        slash[1] = 0;
    return path;
}

bool ReadWholeFile(const std::string &path, std::string &out)
{
    FILE *file = std::fopen(path.c_str(), "rb");
    if (!file)
        return false;
    out.clear();
    char buffer[16384];
    size_t n;
    while ((n = std::fread(buffer, 1, sizeof(buffer), file)) > 0)
        out.append(buffer, n);
    std::fclose(file);
    return true;
}

// Lang\mv_spells.json as the game sees it (ERA shows the mods' folders in the game folder), else the mods' own
// folders: the order of Mods\list.txt first, then any mod.
std::vector<std::string> JsonCandidates()
{
    const std::string root = ExeFolder();
    std::vector<std::string> paths;
    paths.push_back(root + "Lang\\mv_spells.json");
    std::string list;
    if (ReadWholeFile(root + "Mods\\list.txt", list))
    {
        size_t start = 0;
        while (start < list.size())
        {
            size_t end = list.find_first_of("\r\n", start);
            if (end == std::string::npos)
                end = list.size();
            std::string name = list.substr(start, end - start);
            while (!name.empty() && (name.back() == ' ' || name.back() == '\t'))
                name.pop_back();
            if (!name.empty())
                paths.push_back(root + "Mods\\" + name + "\\Lang\\mv_spells.json");
            start = end + 1;
        }
    }
    WIN32_FIND_DATAA found = {};
    const HANDLE search = FindFirstFileA((root + "Mods\\*").c_str(), &found);
    if (search != INVALID_HANDLE_VALUE)
    {
        do
        {
            if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && found.cFileName[0] != '.')
                paths.push_back(root + "Mods\\" + found.cFileName + "\\Lang\\mv_spells.json");
        } while (FindNextFileA(search, &found));
        FindClose(search);
    }
    return paths;
}

bool LoadJson()
{
    spellsJson = nlohmann::json();
    jsonPath.clear();
    for (const std::string &path : JsonCandidates())
    {
        std::string text;
        if (!ReadWholeFile(path, text))
            continue;
        nlohmann::json root = nlohmann::json::parse(text, nullptr, false, true);
        if (root.is_discarded())
        {
            Log("%s: not valid JSON, skipped", path.c_str());
            continue;
        }
        if (!root.is_object() || !root.contains("mv_spells") || !root["mv_spells"].is_object())
            continue;
        spellsJson = root["mv_spells"];
        jsonPath = path;
        Log("JSON: %s", path.c_str());
        return true;
    }
    Log("JSON: Lang\\mv_spells.json not found (no spell 81+ added)");
    return false;
}

const char *Keep(const std::string &utf8)
{
    std::string text = utf8;
    const int wide = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), int(utf8.size()), nullptr, 0);
    if (wide > 0)
    {
        std::wstring w(size_t(wide), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), int(utf8.size()), &w[0], wide);
        const int n = WideCharToMultiByte(CP_ACP, 0, w.c_str(), wide, nullptr, 0, nullptr, nullptr);
        if (n > 0)
        {
            text.assign(size_t(n), '\0');
            WideCharToMultiByte(CP_ACP, 0, w.c_str(), wide, &text[0], n, nullptr, nullptr);
        }
    }
    texts.push_back(text);
    return texts.back().c_str();
}

const char *ReadText(INT32 id, const char *field)
{
    const std::string key = std::to_string(id);
    if (!spellsJson.is_object() || !spellsJson.contains(key))
        return nullptr;
    const nlohmann::json &spell = spellsJson[key];
    if (!spell.is_object() || !spell.contains(field))
        return nullptr;
    const nlohmann::json &value = spell[field];
    if (value.is_string())
        return Keep(value.get<std::string>());
    if (value.is_number_integer())
        return Keep(std::to_string(value.get<long long>()));
    return nullptr;
}

bool ReadInt(INT32 id, const char *field, INT32 &value)
{
    const char *text = ReadText(id, field);
    if (!text)
        return false;
    char *end = nullptr;
    const long number = std::strtol(text, &end, 10);
    if (end == text)
        return false;
    value = INT32(number);
    return true;
}

// "6/5/5/5" -> up to `count` numbers; one number fills all of them
int ReadList(INT32 id, const char *field, INT32 *out, int count)
{
    const char *text = ReadText(id, field);
    if (!text)
        return 0;
    int got = 0;
    const char *p = text;
    while (*p && got < count)
    {
        char *end = nullptr;
        const long number = std::strtol(p, &end, 10);
        if (end == p)
            break;
        out[got++] = INT32(number);
        p = end;
        while (*p == ' ' || *p == '/')
            ++p;
    }
    if (got == 1)
        for (int i = 1; i < count; ++i)
            out[i] = out[0];
    return got;
}

struct FlagKey
{
    const char *key;
    UINT32 bit;
};
// H3Spell::flags, as the game plugin reads them ("battle" is on when the key is missing)
const FlagKey FLAG_KEYS[] = {
    {"battle", 0x1},          {"adventure", 0x2},          {"duration", 0x4},       {"creature", 0x8},
    {"single", 0x10},         {"shooter_only", 0x20},      {"mass_at_expert", 0x40}, {"location", 0x80},
    {"obstacle", 0x100},      {"damage", 0x200},           {"mind", 0x400},         {"friendly_mass", 0x800},
    {"no_siege", 0x1000},     {"from_artifact", 0x2000},   {"ai_defense", 0x4000},  {"ai_damage", 0x8000},
    {"ai_area", 0x10000},     {"ai_mass_damage", 0x20000}, {"ai_effect", 0x40000}, {"ai_creatures", 0x80000},
    {"ai_adventure", 0x100000},
};

// one JSON spell into the table; false when the JSON has no name for it
bool FillExtra(INT32 id)
{
    BYTE *e = table + id * SPELL_SIZE;
    const char *name = ReadText(id, "name");
    if (!name || !*name)
        return false;
    const char *shortName = ReadText(id, "short_name");
    At<const char *>(e, SP_NAME) = name;
    At<const char *>(e, SP_SHORT) = shortName && *shortName ? shortName : name;
    const char *sound = ReadText(id, "sound");
    At<const char *>(e, SP_SOUND) = sound ? sound : "";
    INT32 value = 0;
    At<INT32>(e, SP_ANIMATION) = ReadInt(id, "animation", value) ? value : -1;
    INT32 level = 1;
    ReadInt(id, "level", level);
    At<INT32>(e, SP_LEVEL) = level < 1 ? 1 : level > 5 ? 5 : level;
    INT32 school[4] = {};
    if (ReadList(id, "school", school, 4))
    {
        static const INT32 BITS[4] = {1, 2, 4, 8}; // air, fire, water, earth
        INT32 bits = 0;
        for (int i = 0; i < 4; ++i)
            if (school[i])
                bits |= BITS[i];
        At<INT32>(e, SP_SCHOOL) = bits;
    }
    else
        At<INT32>(e, SP_SCHOOL) = 15; // like the game plugin's default: all schools
    UINT32 flags = 0;
    for (const FlagKey &flag : FLAG_KEYS)
    {
        INT32 on = flag.bit == 0x1 ? 1 : 0;
        ReadInt(id, flag.key, on);
        if (on)
            flags |= flag.bit;
    }
    At<UINT32>(e, SP_FLAGS) = flags;
    ReadList(id, "mana", &At<INT32>(e, SP_MANA), 4);
    if (ReadInt(id, "power", value))
        At<INT32>(e, SP_POWER) = value;
    ReadList(id, "effect", &At<INT32>(e, SP_EFFECT), 4);
    ReadList(id, "guild_chance", &At<INT32>(e, SP_CHANCE), 9);
    ReadList(id, "ai_value", &At<INT32>(e, SP_AI), 4);
    for (UINT m = 0; m < 4; ++m)
    {
        char field[8] = "desc_0";
        field[5] = char('0' + m);
        const char *text = ReadText(id, field);
        At<const char *>(e, SP_DESCRIPTION + m * 4) = text ? text : "";
    }
    INT32 shrine = 1;
    ReadInt(id, "shrine", shrine);
    extras.push_back({id, shrine != 0});
    return true;
}

// the bigger table: the editor's 81 entries, then 81..127 from the JSON; every text pointer is at least ""
void BuildTable()
{
    LoadJson();
    extras.clear();
    std::memset(table, 0, sizeof(table));
    std::memcpy(table, reinterpret_cast<const void *>(SPELL_TABLE_STATIC), NATIVE_COUNT * SPELL_SIZE);
    for (INT32 id = NATIVE_COUNT; id < TABLE_SIZE; ++id)
    {
        BYTE *e = table + id * SPELL_SIZE;
        At<const char *>(e, SP_SOUND) = "";
        At<const char *>(e, SP_NAME) = "";
        At<const char *>(e, SP_SHORT) = "";
        for (UINT m = 0; m < 4; ++m)
            At<const char *>(e, SP_DESCRIPTION + m * 4) = "";
        At<INT32>(e, SP_ANIMATION) = -1;
        At<UINT32>(e, SP_FLAGS) = FLAG_ARTIFACT_ONLY; // not a spell: stays out of every list and check
    }
    for (INT32 id = FIRST_EXTRA; id <= LAST_EXTRA; ++id)
        FillExtra(id);
    *reinterpret_cast<BYTE **>(SPELL_TABLE_PTR) = table;
    tableReady = true;
    Log("spell table: 81 entries of the editor + %u spells from mv_spells.json (81..127)", UINT(extras.size()));
    for (const Extra &x : extras)
    {
        BYTE *e = table + x.id * SPELL_SIZE;
        Log("  spell %d: level %d, school %d, flags 0x%X%s", x.id, At<INT32>(e, SP_LEVEL), At<INT32>(e, SP_SCHOOL),
            At<UINT32>(e, SP_FLAGS), x.shrine ? "" : ", not in shrines");
    }
}

// the JSON may be read late (or reloaded): the lists use the table as it is then
void EnsureTable()
{
    if (!tableReady && At<const char *>(reinterpret_cast<void *>(SPELL_TABLE_STATIC), SP_NAME))
        BuildTable();
}

// an extra spell the editor may offer: a school and not artifact-only (the editor's own test for 0..69)
bool Offerable(INT32 id)
{
    BYTE *e = table + id * SPELL_SIZE;
    return At<INT32>(e, SP_SCHOOL) != 0 && !(At<UINT32>(e, SP_FLAGS) & FLAG_ARTIFACT_ONLY);
}

const char *NameOf(INT32 id)
{
    return At<const char *>(table + id * SPELL_SIZE, SP_NAME);
}

void AddListItem(HWND list, INT32 id, bool combo)
{
    if (!list || id < 0 || id >= TABLE_SIZE)
        return;
    const UINT add = combo ? MSG_CB_ADDSTRING : MSG_LB_ADDSTRING;
    const UINT setData = combo ? MSG_CB_SETITEMDATA : MSG_LB_SETITEMDATA;
    const LRESULT index = SendMessageA(list, add, 0, reinterpret_cast<LPARAM>(NameOf(id)));
    if (index >= 0)
        SendMessageA(list, setData, WPARAM(index), LPARAM(id));
}

// ----------------------------------------------------------------------------------------------------------------
// Hooks
// ----------------------------------------------------------------------------------------------------------------
char __stdcall HookLoadSptraits(HiHook *hook)
{
    const char loaded = CDECL_0(char, hook->GetDefaultFunc());
    if (loaded)
    {
        tableReady = false;
        BuildTable();
    }
    return loaded;
}

// TSelectSpellDlg(parent, bitset, selected): remember the parent, whose list holds the spells already chosen
_LHF_(HookSelectCtor)
{
    selectParent = *reinterpret_cast<void **>(c->esp + 4);
    return EXEC_DEFAULT;
}

// Pandora's box / event "add spell": the extra spells that are not in the box yet (and the one being changed)
_LHF_(HookSelectList)
{
    EnsureTable();
    BYTE *dialog = reinterpret_cast<BYTE *>(c->esi);
    const HWND list = At<HWND>(dialog, SELECT_LIST);
    const INT32 chosen = At<INT32>(dialog, SELECT_CHOSEN);
    std::vector<INT32> inBox;
    if (selectParent)
    {
        const HWND boxList = At<HWND>(selectParent, SPELLS_DLG_LIST);
        const LRESULT count = boxList ? SendMessageA(boxList, MSG_LB_GETCOUNT, 0, 0) : 0;
        for (LRESULT i = 0; i < count; ++i)
            inBox.push_back(INT32(SendMessageA(boxList, MSG_LB_GETITEMDATA, WPARAM(i), 0)));
    }
    bool chosenAdded = false;
    for (const Extra &x : extras)
    {
        if (!Offerable(x.id))
            continue;
        bool there = false;
        for (INT32 s : inBox)
            there |= s == x.id;
        if (!there || x.id == chosen)
        {
            AddListItem(list, x.id, false);
            chosenAdded |= x.id == chosen;
        }
    }
    if (chosen >= NATIVE_COUNT && !chosenAdded)
        AddListItem(list, chosen, false); // the editor looks for it in the list until it finds it
    return EXEC_DEFAULT;
}

// bitset<70>::set(pos, value) with pos 70+: nothing to keep, no error (the Pandora dialog keeps its 70 spells there)
_LHF_(HookBitsetSet)
{
    if (UINT(c->edi) < 0x46)
        return EXEC_DEFAULT;
    c->return_address = BITSET_SET_END;
    return NO_EXEC_DEFAULT;
}

// seer's hut reward "spell"
_LHF_(HookSeerList)
{
    EnsureTable();
    const HWND combo = At<HWND>(reinterpret_cast<void *>(c->esi), SEER_COMBO);
    for (const Extra &x : extras)
        if (Offerable(x.id))
            AddListItem(combo, x.id, true);
    return EXEC_DEFAULT;
}

// shrine: the extra spells of its level (before the editor looks for the shrine's own spell in the list)
_LHF_(HookShrineList)
{
    EnsureTable();
    const HWND list = At<HWND>(reinterpret_cast<void *>(c->esi), SHRINE_LIST);
    const INT32 level = *reinterpret_cast<INT32 *>(c->ebp + SHRINE_LEVEL);
    BYTE *dialog = reinterpret_cast<BYTE *>(c->esi);
    const INT32 current = At<INT32>(dialog, SHRINE_FIXED) ? At<INT32>(dialog, SHRINE_SPELL) : -1;
    bool currentAdded = false;
    for (const Extra &x : extras)
        if (x.shrine && Offerable(x.id) && At<INT32>(table + x.id * SPELL_SIZE, SP_LEVEL) == level)
        {
            AddListItem(list, x.id, false);
            currentAdded |= x.id == current;
        }
    if (current >= NATIVE_COUNT && !currentAdded)
        AddListItem(list, current, false); // the editor looks for it in the list until it finds it
    return EXEC_DEFAULT;
}

// spell scroll
_LHF_(HookScrollList)
{
    EnsureTable();
    BYTE *page = reinterpret_cast<BYTE *>(c->esi);
    const HWND combo = At<HWND>(page, SCROLL_COMBO);
    const INT32 current = At<INT32>(page, SCROLL_SPELL);
    bool currentAdded = false;
    for (const Extra &x : extras)
        if (Offerable(x.id))
        {
            AddListItem(combo, x.id, true);
            currentAdded |= x.id == current;
        }
    if (current >= NATIVE_COUNT && !currentAdded)
        AddListItem(combo, current, true); // the editor looks for it in the list until it finds it
    return EXEC_DEFAULT;
}

bool CodeMatches(UINT address, const char *hexBytes)
{
    const BYTE *code = reinterpret_cast<const BYTE *>(address);
    for (const char *p = hexBytes; *p;)
    {
        while (*p == ' ')
            ++p;
        if (!*p)
            break;
        const char pair[3] = {p[0], p[1], 0};
        if (*code != BYTE(std::strtoul(pair, nullptr, 16)))
            return false;
        ++code;
        p += 2;
    }
    return true;
}

void Install()
{
    globalPatcher = GetPatcher();
    _PI = globalPatcher ? globalPatcher->CreateInstance(INSTANCE_NAME) : nullptr;
    if (!_PI)
    {
        Log("patcher_x86.dll not found: nothing changed");
        return;
    }
    // The one editor build this plugin knows (the pointer and the code at each place are checked).
    if (*reinterpret_cast<const UINT *>(SPELL_TABLE_PTR) != SPELL_TABLE_STATIC ||
        !CodeMatches(LOAD_SPTRAITS, "57 68 E8 38 59 00") || !CodeMatches(SELECT_CTOR, "B8 21 EB 51 00") ||
        !CodeMatches(SELECT_LIST_END, "83 7E 5C FF 74") || !CodeMatches(BITSET_SET_CHECK, "83 FF 46 72 05") ||
        !CodeMatches(BITSET_SET_END, "8B C6 5F 5E C2 08 00") || !CodeMatches(SEER_LIST_END, "33 ED BB 50 01 00 00") ||
        !CodeMatches(SHRINE_LIST_END, "39 9E D4 00 00 00") || !CodeMatches(SCROLL_LIST_END, "55 55 33 DB BD 50 01"))
    {
        Log("this h3wmaped.exe is not the one the plugin knows: nothing changed");
        return;
    }
    _PI->WriteHiHook(LOAD_SPTRAITS, SPLICE_, CDECL_, HookLoadSptraits);
    _PI->WriteLoHook(SELECT_CTOR, HookSelectCtor);
    _PI->WriteLoHook(SELECT_LIST_END, HookSelectList);
    _PI->WriteLoHook(BITSET_SET_CHECK, HookBitsetSet);
    _PI->WriteLoHook(SEER_LIST_END, HookSeerList);
    _PI->WriteLoHook(SHRINE_LIST_END, HookShrineList);
    _PI->WriteLoHook(SCROLL_LIST_END, HookScrollList);
    // The table is normally built when the editor reads sptraits.txt, just after the plugins are loaded.
    EnsureTable();
    Log("hooks on (spell scroll, shrine, Pandora's box / event, seer's hut)");
}

// Any failure while setting up is written to the log; the DLL itself always loads (the editor stops otherwise).
void SafeInstall()
{
    __try
    {
        Install();
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        Log("setup stopped by an error 0x%08X: nothing more changed", UINT(GetExceptionCode()));
    }
}
} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
    static bool initialized = false;
    if (ul_reason_for_call == DLL_PROCESS_ATTACH && !initialized)
    {
        // ERA also looks into this folder from the game: stay inert there (the check only reads the exe header).
        if (!Eramap::IsMapEditor())
            return TRUE;
        initialized = true;
        Log("EraEditor_MvSpells v6.1 loaded");
        SafeInstall();
    }
    return TRUE;
}
