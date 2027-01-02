#include "MageGuildLevels.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <tlhelp32.h>
#include <vector>

namespace mgl
{
namespace
{
// ---------------------------------------------------------------------------------------------------- game addresses
namespace adr
{
// Code operands that hold the table addresses
constexpr UINT ELIGIBLE_REF = 0x5C0FEB;     // mov edx, [ecx*8 + 0x697740]
constexpr UINT REQUIREMENTS_REF = 0x5D6018; // mov edi, [ecx*8 + 0x6977E8]
constexpr UINT DRAW_ORDER_REF = 0x5C6EB4;   // movsx esi, [edi + edx*4 + 0x642EC4]
constexpr UINT DRAW_ORDER_REF2 = 0x5C6FE8;  // the same table, second loop
constexpr UINT SPRITES_REF = 0x5C6EEC;      // mov ecx, [ecx*4 + 0x643074]
constexpr UINT OUTLINES_REF = 0x5C3396;     // mov ebx, [ebx*4 + 0x68A3DC]
constexpr UINT POSITION_X_REF = 0x5C32E9;   // movsx ecx, word [eax + 0x68AA0E]
constexpr UINT POSITION_Y_REF = 0x5C32F6;   // movsx edx, word [eax + 0x68AA10]

constexpr UINT TOWN_INITIALIZE = 0x5C0A70; // __thiscall (town, map setup), every town when a map starts
constexpr UINT TOWN_SCREEN = 0x5C6C70;     // __thiscall (town manager, fade), loads the town picture
constexpr UINT HALL_NEXT_SLOT = 0x46102B;  // town hall: end of the loop that picks what each slot offers
constexpr UINT HALL_SLOTS = 0x694EC0;      // UINT8: building offered in each slot of the town hall

constexpr UINT MAIN = 0x699538;            // H3Main *
constexpr UINT MAIN_TOWNS = 0x21614;       // first town, one past the last town
} // namespace adr

namespace town
{
constexpr UINT SIZE = 0x168;
constexpr UINT ID = 0x00;       // UINT8
constexpr UINT TYPE = 0x04;     // INT8
constexpr UINT BUILT = 0x150;   // 64 bits
constexpr UINT ACTIVE = 0x158;  // 64 bits: built, with the lower levels
constexpr UINT LEGAL = 0x160;   // 64 bits: buildable in this town
} // namespace town

constexpr INT32 VANILLA_MAX[TOWN_TYPES] = {4, 5, 5, 5, 5, 5, 3, 3, 5};
constexpr LPCSTR TOWN_NAMES[TOWN_TYPES] = {"Castle",  "Rampart",    "Tower",    "Inferno", "Necropolis",
                                           "Dungeon", "Stronghold", "Fortress", "Conflux"};

// The guild levels the game has no town picture entry for.
struct PictureSlot
{
    INT32 town;
    INT32 level;
    LPCSTR outline;     // "TO...": the click area is the same name with Z as the second letter
    INT32 drawAfter;    // building id drawn just before this one
    bool absolute;      // x, y are screen coordinates; otherwise they are added to the previous level's position
    INT32 x, y;
    INT32 emptyX, emptyY; // what the game's table holds in the unused entry
};
constexpr PictureSlot PICTURE_SLOTS[] = {
    {0, 5, "TOCsM501", 3, false, 0, -15, 707, 166},
    {6, 4, "TOSMag4", 2, false, 0, -17, 0, 0},
    {6, 5, "TOSMag5", 3, false, 0, -37, 0, 0},
    {7, 4, "TOFMag4A", 42, true, 0, 0, 0, 0}, // pictures that start in the top left corner of the screen, in front of the tree house (42)
    {7, 5, "TOFMag5A", 3, true, 0, 0, 0, 0},
};
constexpr INT32 PICTURE_COUNT = sizeof(PICTURE_SLOTS) / sizeof(PICTURE_SLOTS[0]);

// ---------------------------------------------------------------------------------------------------- settings
constexpr INT32 AUTO = -2147483647; // no number in the JSON

bool enabled = true;
bool checkFiles = true;                   // look for the picture files before a level is offered
bool codeIsKnown = false;                 // the town picture code reads its tables the way this plugin expects
INT32 wanted[TOWN_TYPES] = {5, 5, 5, 5, 5, 5, 5, 5, 5}; // from the settings
INT32 limit[TOWN_TYPES] = {4, 5, 5, 5, 5, 5, 3, 3, 5};  // what is used: wanted, unless pictures are missing
INT32 jsonX[PICTURE_COUNT];
INT32 jsonY[PICTURE_COUNT];
INT32 pictureState[PICTURE_COUNT] = {};   // 0 not looked at yet, 1 usable, -1 a file is missing
bool placed[PICTURE_COUNT] = {};          // the position was set by this plugin

// Bit L-1: the map lets this town build guild level L. Levels above the limit keep the bit set, so raising the limit
// later opens them in a running game too.
UINT8 mapAllows[256];
bool mapAllowsKnown = false;

void Log(LPCSTR format, ...)
{
    char text[512];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    text[sizeof(text) - 1] = '\0';
    if (Era::WriteLog)
        Era::WriteLog("MageGuildLevels", "", text);
}

template <typename T> T &At(UINT address)
{
    return *reinterpret_cast<T *>(address);
}
template <typename T> T &At(UINT8 *base, UINT offset)
{
    return *reinterpret_cast<T *>(base + offset);
}

UINT32 GuildBit(INT32 level)
{
    return 1u << (level - 1);
}
bool IsTownType(INT32 type)
{
    return type >= 0 && type < TOWN_TYPES;
}

bool CodeMatches(UINT address, std::initializer_list<UINT8> bytes)
{
    const UINT8 *code = reinterpret_cast<const UINT8 *>(address);
    for (UINT8 byte : bytes)
        if (*code++ != byte)
            return false;
    return true;
}

// Writes only what is different, also into read-only parts of the game.
void WriteBytes(UINT address, const void *data, UINT size)
{
    void *target = reinterpret_cast<void *>(address);
    if (!memcmp(target, data, size))
        return;
    DWORD oldProtection = 0;
    if (!VirtualProtect(target, size, PAGE_EXECUTE_READWRITE, &oldProtection))
        return;
    memcpy(target, data, size);
    VirtualProtect(target, size, oldProtection, &oldProtection);
}

// ---------------------------------------------------------------------------------------------------- build editor
// TownsSetup.mop: [9][44] requirements of 8 bytes, then the creatures of the dwellings; 4176 bytes. The changed MTwEdit
// keeps the guild limits in the row of Castle's unused building 29: 'MGL1', then 3 bits per town type.
constexpr DWORD MOP_SIZE = 4176;
constexpr UINT32 MOP_MARK = 0x314C474D; // "MGL1"
constexpr INT32 MOP_ROW = 29;

bool ReadMop(LPCSTR path, INT32 (&levels)[TOWN_TYPES], bool &marked)
{
    const HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    std::vector<UINT8> data(MOP_SIZE + 1); // one more than expected: a longer file is another format
    DWORD read = 0;
    const BOOL ok = ReadFile(file, data.data(), DWORD(data.size()), &read, nullptr);
    CloseHandle(file);
    if (!ok || read != MOP_SIZE)
        return false;

    UINT32 row[2];
    memcpy(row, data.data() + MOP_ROW * 8, sizeof(row));
    marked = row[0] == MOP_MARK;
    if (marked)
        for (INT32 type = 0; type < TOWN_TYPES; ++type)
        {
            const INT32 level = (row[1] >> (3 * type)) & 7;
            levels[type] = level >= 1 && level <= GUILD_LEVELS ? level : GUILD_LEVELS;
        }
    return true;
}

// The folder of a file path, with the backslash.
void FolderOf(LPCSTR path, char (&folder)[MAX_PATH])
{
    lstrcpynA(folder, path, MAX_PATH);
    char *slash = strrchr(folder, '\\');
    if (slash)
        slash[1] = '\0';
    else
        folder[0] = '\0';
}

bool TryMop(LPCSTR folder, LPCSTR relative, INT32 (&levels)[TOWN_TYPES], bool &marked, char (&found)[MAX_PATH])
{
    char path[MAX_PATH];
    if (strlen(folder) + strlen(relative) >= MAX_PATH)
        return false;
    lstrcpynA(path, folder, MAX_PATH);
    lstrcatA(path, relative);
    if (!ReadMop(path, levels, marked))
        return false;
    lstrcpynA(found, path, MAX_PATH);
    return true;
}

// Levels chosen in the build editor. False when there is no file, or it was never saved with the changed editor.
bool ReadEditorLevels(INT32 (&levels)[TOWN_TYPES])
{
    char folder[MAX_PATH] = "";
    char module[MAX_PATH] = "";
    char found[MAX_PATH] = "";
    bool marked = false;

    GetModuleFileNameA(nullptr, module, MAX_PATH);
    FolderOf(module, folder);
    // ERA shows the files of all active mods in the game folder, so this finds the editor in any mod.
    bool ok = TryMop(folder, "EraPlugins\\MTwEdit\\TownsSetup.mop", levels, marked, found) ||
              TryMop(folder, "Data\\MoP\\Tools\\MTwEdit\\TownsSetup.mop", levels, marked, found) ||
              TryMop(folder, "MTwEdit\\TownsSetup.mop", levels, marked, found);
    if (!ok)
    {
        // Next to a loaded plugin.
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, 0);
        if (snapshot != INVALID_HANDLE_VALUE)
        {
            MODULEENTRY32 entry = {};
            entry.dwSize = sizeof(entry);
            for (BOOL more = Module32First(snapshot, &entry); more && !ok; more = Module32Next(snapshot, &entry))
            {
                FolderOf(entry.szExePath, folder);
                ok = folder[0] && (TryMop(folder, "MTwEdit\\TownsSetup.mop", levels, marked, found) ||
                                   TryMop(folder, "TownsSetup.mop", levels, marked, found));
            }
            CloseHandle(snapshot);
        }
    }
    if (!ok)
        Log("Build editor file MTwEdit\\TownsSetup.mop not found: every town may build guild level 5");
    else if (!marked)
        Log("Build editor file %s has no guild levels yet (save it once with the new mtwedit.exe): level 5 for all",
            found);
    else
        Log("Build editor file: %s", found);
    return ok && marked;
}

// ---------------------------------------------------------------------------------------------------- game files
// Is a file in one of the archives the game reads? The arguments are the operands of the game's own search loop.
bool IsInArchives(LPCSTR name, UINT countRef, UINT indexesRef, UINT lodsRef)
{
    const INT32 version = **reinterpret_cast<INT32 **>(0x69928C);
    if (version < 0 || version > 3)
        return false;
    const INT32 count = At<INT32>(At<UINT>(countRef) + version * 24);
    const INT32 *indexes = At<INT32 *>(At<UINT>(indexesRef) + version * 24);
    const UINT lods = At<UINT>(lodsRef) - 4;
    for (INT32 i = 0; i < count; ++i)
        if (reinterpret_cast<H3Lod *>(lods + indexes[i] * sizeof(H3Lod))->FindFileInLod(name))
            return true;
    return false;
}

bool DefExists(LPCSTR name)
{
    return IsInArchives(name, 0x55CA3B, 0x55CA34, 0x55CA56);
}

bool PcxExists(LPCSTR name)
{
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "Data\\%s", name);
    const DWORD attributes = GetFileAttributesA(path);
    if (attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY))
        return true;
    if (Era::PcxPngExists && Era::PcxPngExists(name))
        return true;
    return IsInArchives(name, 0x55AB9F, 0x55AB98, 0x55ABBA);
}

// ---------------------------------------------------------------------------------------------------- town picture
INT32 SlotIndex(INT32 type, INT32 level)
{
    return type * BUILDINGS + level - 1;
}
LPCSTR &OutlineName(INT32 type, INT32 level)
{
    return At<LPCSTR>(At<UINT>(adr::OUTLINES_REF) + 4 * SlotIndex(type, level));
}
INT16 &PositionX(INT32 type, INT32 level)
{
    return At<INT16>(At<UINT>(adr::POSITION_X_REF) + 6 * SlotIndex(type, level));
}
INT16 &PositionY(INT32 type, INT32 level)
{
    return At<INT16>(At<UINT>(adr::POSITION_Y_REF) + 6 * SlotIndex(type, level));
}

// Puts a building into the draw order of a town, right after another one.
bool AddToDrawOrder(UINT tableRef, INT32 type, INT8 building, INT8 after)
{
    const UINT row = At<UINT>(tableRef) + type * BUILDINGS;
    INT8 order[BUILDINGS];
    memcpy(order, reinterpret_cast<const void *>(row), sizeof(order));

    INT32 used = BUILDINGS;
    while (used > 0 && order[used - 1] == -1)
        --used;
    INT32 place = used; // at the end (in front of everything) if the other building is not there
    for (INT32 i = 0; i < used; ++i)
    {
        if (order[i] == building)
            return true;
        if (order[i] == after)
            place = i + 1;
    }
    if (used == BUILDINGS)
        return false;
    memmove(order + place + 1, order + place, used - place);
    order[place] = building;
    WriteBytes(row, order, sizeof(order));
    return true;
}

// The game stops with an error when one of these files is missing, so a level without them is not offered at all.
bool FilesExist(const PictureSlot &slot)
{
    LPCSTR sprite = At<LPCSTR>(At<UINT>(adr::SPRITES_REF) + 4 * SlotIndex(slot.town, slot.level));
    LPCSTR outline = OutlineName(slot.town, slot.level);
    if (!outline || !*outline)
        outline = slot.outline;

    char def[32], border[32], area[32];
    snprintf(def, sizeof(def), "%s.def", sprite);
    snprintf(border, sizeof(border), "%s.pcx", outline);
    snprintf(area, sizeof(area), "%s.pcx", outline);
    area[1] = 'Z';
    bool ok = true;
    if (!DefExists(def))
        Log("%s guild level %d: %s is missing", TOWN_NAMES[slot.town], slot.level, def), ok = false;
    if (!PcxExists(border))
        Log("%s guild level %d: %s is missing", TOWN_NAMES[slot.town], slot.level, border), ok = false;
    if (!PcxExists(area))
        Log("%s guild level %d: %s is missing", TOWN_NAMES[slot.town], slot.level, area), ok = false;
    return ok;
}

bool PreparePicture(INT32 index)
{
    const PictureSlot &slot = PICTURE_SLOTS[index];
    if (!pictureState[index])
        pictureState[index] = !checkFiles || FilesExist(slot) ? 1 : -1;
    if (pictureState[index] < 0)
        return false;
    if (!AddToDrawOrder(adr::DRAW_ORDER_REF, slot.town, INT8(slot.level - 1), INT8(slot.drawAfter)))
    {
        Log("%s guild level %d: no room in the draw order", TOWN_NAMES[slot.town], slot.level);
        pictureState[index] = -1;
        return false;
    }

    LPCSTR &outline = OutlineName(slot.town, slot.level);
    if (!outline || !*outline || (slot.absolute && outline != slot.outline))
        WriteBytes(UINT(&outline), &slot.outline, sizeof(slot.outline));

    INT16 &x = PositionX(slot.town, slot.level);
    INT16 &y = PositionY(slot.town, slot.level);
    const bool unset = x == slot.emptyX && y == slot.emptyY;
    if (slot.absolute || unset || placed[index] || jsonX[index] != AUTO || jsonY[index] != AUTO)
    {
        const INT32 baseX = slot.absolute ? 0 : PositionX(slot.town, slot.level - 1);
        const INT32 baseY = slot.absolute ? 0 : PositionY(slot.town, slot.level - 1);
        const INT16 newX = INT16(jsonX[index] != AUTO ? jsonX[index] : baseX + slot.x);
        const INT16 newY = INT16(jsonY[index] != AUTO ? jsonY[index] : baseY + slot.y);
        if (!placed[index])
            Log("%s guild level %d: picture at %d, %d", TOWN_NAMES[slot.town], slot.level, newX, newY);
        WriteBytes(UINT(&x), &newX, sizeof(newX));
        WriteBytes(UINT(&y), &newY, sizeof(newY));
        placed[index] = true;
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------- all tables
// Cheap when nothing changed. Called whenever the tables are about to be used, because the build editor's own plugin
// and other mods write them too, at moments this plugin does not know.
void ApplyTables()
{
    if (!enabled)
        return;

    for (INT32 type = 0; type < TOWN_TYPES; ++type)
        limit[type] = codeIsKnown || wanted[type] <= VANILLA_MAX[type] ? wanted[type] : VANILLA_MAX[type];
    if (codeIsKnown)
        for (INT32 i = 0; i < PICTURE_COUNT; ++i)
        {
            const PictureSlot &slot = PICTURE_SLOTS[i];
            if (limit[slot.town] >= slot.level && !PreparePicture(i))
                limit[slot.town] = slot.level - 1;
        }

    UINT32 *eligible = At<UINT32 *>(adr::ELIGIBLE_REF);
    UINT32 *requirements = At<UINT32 *>(adr::REQUIREMENTS_REF);
    if (requirements[2 * MOP_ROW] == MOP_MARK) // the editor's note, copied into the game with the rest of the file
        requirements[2 * MOP_ROW] = requirements[2 * MOP_ROW + 1] = 0;
    for (INT32 type = 0; type < TOWN_TYPES; ++type)
        for (INT32 level = 1; level <= GUILD_LEVELS; ++level)
        {
            UINT32 &has = eligible[2 * type];
            const UINT32 bit = GuildBit(level);
            const bool allowed = level <= limit[type];
            if (allowed != ((has & bit) != 0))
                has ^= bit;
            // A guild level always needs the levels below it. Other requirements set in the editor stay.
            if (allowed)
                requirements[2 * SlotIndex(type, level)] |= bit - 1;
        }
}

// ---------------------------------------------------------------------------------------------------- towns
// A map cannot say anything about the levels its town type never had, so they follow the last level it did have.
UINT32 WithNewLevels(UINT32 legal, INT32 type)
{
    if (legal & GuildBit(VANILLA_MAX[type]))
        for (INT32 level = VANILLA_MAX[type] + 1; level <= limit[type]; ++level)
            legal |= GuildBit(level);
    return legal;
}

void RememberMapLimits(UINT8 *townData)
{
    const INT32 type = At<INT8>(townData, town::TYPE);
    if (!IsTownType(type))
        return;
    UINT8 &allows = mapAllows[At<UINT8>(townData, town::ID)];
    const UINT32 legal = At<UINT32>(townData, town::LEGAL);
    for (INT32 level = 1; level <= limit[type]; ++level)
        allows = UINT8(legal & GuildBit(level) ? allows | GuildBit(level) : allows & ~GuildBit(level));
}

template <typename Function> void ForEachTown(Function function)
{
    UINT8 *main = At<UINT8 *>(adr::MAIN);
    if (!main)
        return;
    UINT8 *first = At<UINT8 *>(main, adr::MAIN_TOWNS);
    UINT8 *last = At<UINT8 *>(main, adr::MAIN_TOWNS + 4);
    if (!first)
        return;
    for (UINT8 *current = first; current + town::SIZE <= last; current += town::SIZE)
        function(current);
}

void __stdcall TownInitializeHook(HiHook *hook, UINT8 *townData, void *setup)
{
    ApplyTables();
    THISCALL_2(void, hook->GetDefaultFunc(), townData, setup);
    const INT32 type = At<INT8>(townData, town::TYPE);
    if (!enabled || !IsTownType(type))
        return;
    UINT32 &legal = At<UINT32>(townData, town::LEGAL);
    legal = WithNewLevels(legal, type);
    mapAllows[At<UINT8>(townData, town::ID)] = 0xFF;
    RememberMapLimits(townData);
}

void __stdcall TownScreenHook(HiHook *hook, void *townManager, INT32 fade)
{
    ApplyTables();
    THISCALL_2(void, hook->GetDefaultFunc(), townManager, fade);
}

// Town hall: which guild level the guild slot offers. Runs after the game has chosen (and stopped at 3 or 4).
_LHF_(HallSlotHook)
{
    UINT8 &building = At<UINT8>(adr::HALL_SLOTS + At<INT32>(UINT(c->ebp) + 8));
    if (!enabled || building >= GUILD_LEVELS)
        return EXEC_DEFAULT;
    UINT8 *townData = At<UINT8 *>(UINT(c->esi) + 0x38);
    const INT32 type = At<INT8>(townData, town::TYPE);
    if (!IsTownType(type))
        return EXEC_DEFAULT;

    const UINT32 built = At<UINT32>(townData, town::BUILT) | At<UINT32>(townData, town::ACTIVE);
    INT32 level = GUILD_LEVELS;
    while (level > 0 && !(built & GuildBit(level)))
        --level;
    if (level < limit[type])
        ++level;
    building = UINT8(level - 1);
    return EXEC_DEFAULT;
}

INT32 ReadCoordinate(const PictureSlot &slot, char axis)
{
    char key[96];
    snprintf(key, sizeof(key), "mage_guild_levels.position.%d.%d.%c", slot.town, slot.level, axis);
    bool found = false;
    const INT32 value = EraJS::readInt(key, found); // "auto" is not a number
    return found ? value : AUTO;
}

constexpr LPCSTR SAVE_SECTION = "MageGuildLevels.Towns";
} // namespace

// ---------------------------------------------------------------------------------------------------- plugin events
void LoadConfig()
{
    bool found = false;
    const INT32 on = EraJS::readInt("mage_guild_levels.enabled", found);
    enabled = !found || on != 0;
    const INT32 check = EraJS::readInt("mage_guild_levels.check_files", found);
    checkFiles = !found || check != 0;

    INT32 editor[TOWN_TYPES] = {5, 5, 5, 5, 5, 5, 5, 5, 5};
    ReadEditorLevels(editor);
    char summary[256] = "";
    for (INT32 type = 0; type < TOWN_TYPES; ++type)
    {
        char key[64];
        snprintf(key, sizeof(key), "mage_guild_levels.max_level.%d", type);
        const INT32 level = EraJS::readInt(key, found);
        const bool forced = found && level >= 1 && level <= GUILD_LEVELS;
        wanted[type] = forced ? level : editor[type];
        const size_t length = strlen(summary);
        snprintf(summary + length, sizeof(summary) - length, " %s %d%s", TOWN_NAMES[type], wanted[type],
                 forced ? " (json)" : "");
    }
    for (INT32 i = 0; i < PICTURE_COUNT; ++i)
    {
        jsonX[i] = ReadCoordinate(PICTURE_SLOTS[i], 'x');
        jsonY[i] = ReadCoordinate(PICTURE_SLOTS[i], 'y');
    }
    Log("Version %d, %s. Highest guild levels:%s", PLUGIN_VERSION, enabled ? "on" : "off", summary);
}

void InstallHooks(PatcherInstance *pi)
{
    if (!enabled)
        return;
    memset(mapAllows, 0xFF, sizeof(mapAllows));

    // The instructions around the table addresses. Another mod may have moved the tables, but not changed the code.
    codeIsKnown = CodeMatches(adr::DRAW_ORDER_REF - 4, {0x0F, 0xBE, 0xB4, 0x97}) &&
                  CodeMatches(adr::DRAW_ORDER_REF2 - 4, {0x0F, 0xBE, 0xB4, 0x87}) &&
                  At<UINT>(adr::DRAW_ORDER_REF) == At<UINT>(adr::DRAW_ORDER_REF2) &&
                  CodeMatches(adr::SPRITES_REF - 3, {0x8B, 0x0C, 0x8D}) &&
                  CodeMatches(adr::OUTLINES_REF - 3, {0x8B, 0x1C, 0x9D}) &&
                  CodeMatches(adr::POSITION_X_REF - 3, {0x0F, 0xBF, 0x88}) &&
                  CodeMatches(adr::POSITION_Y_REF - 3, {0x0F, 0xBF, 0x90});
    if (!codeIsKnown)
        Log("The town screen code was changed by another mod: guild levels the game has no picture for stay off");

    if (!CodeMatches(adr::ELIGIBLE_REF - 3, {0x8B, 0x14, 0xCD}) ||
        !CodeMatches(adr::REQUIREMENTS_REF - 3, {0x8B, 0x3C, 0xCD}))
    {
        Log("The building code was changed by another mod: plugin off");
        enabled = false;
        return;
    }
    const bool townHook = pi->WriteHiHook(adr::TOWN_INITIALIZE, SPLICE_, EXTENDED_, THISCALL_,
                                          reinterpret_cast<void *>(TownInitializeHook)) != nullptr;
    const bool screenHook = pi->WriteHiHook(adr::TOWN_SCREEN, SPLICE_, EXTENDED_, THISCALL_,
                                            reinterpret_cast<void *>(TownScreenHook)) != nullptr;
    const bool hallHook = CodeMatches(adr::HALL_NEXT_SLOT, {0x8B, 0x46, 0x38, 0x33, 0xD2}) &&
                          pi->WriteLoHook(adr::HALL_NEXT_SLOT, HallSlotHook) != nullptr;
    Log("Hooks: towns %d, town screen %d, town hall %d (all 1 = fine)", townHook, screenHook, hallHook);
}

void OnSaveGame()
{
    if (!enabled)
        return;
    ForEachTown(RememberMapLimits);
    Era::WriteSavegameSection(sizeof(mapAllows), mapAllows, SAVE_SECTION);
}

void OnReadSave()
{
    memset(mapAllows, 0xFF, sizeof(mapAllows));
    mapAllowsKnown = Era::ReadSavegameSection(sizeof(mapAllows), mapAllows, SAVE_SECTION) == sizeof(mapAllows);
}

void OnGameLoaded()
{
    if (!enabled)
        return;
    ApplyTables();
    ForEachTown([](UINT8 *townData) {
        const INT32 type = At<INT8>(townData, town::TYPE);
        if (!IsTownType(type))
            return;
        UINT32 &legal = At<UINT32>(townData, town::LEGAL);
        // A game saved before the plugin was installed: what the town allows now, plus the new levels.
        const UINT32 allows = mapAllowsKnown ? mapAllows[At<UINT8>(townData, town::ID)] : WithNewLevels(legal, type);
        const UINT32 built = At<UINT32>(townData, town::BUILT) | At<UINT32>(townData, town::ACTIVE);
        for (INT32 level = 1; level <= GUILD_LEVELS; ++level)
        {
            const UINT32 bit = GuildBit(level);
            if ((level <= limit[type] && (allows & bit)) || (built & bit))
                legal |= bit;
            else
                legal &= ~bit;
        }
    });
    if (!mapAllowsKnown)
        ForEachTown(RememberMapLimits);
    mapAllowsKnown = false;
}
} // namespace mgl
