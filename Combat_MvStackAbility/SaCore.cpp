#include "SaCore.h"
#include <cstring>
#include <cstdlib>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace msa
{
UINT hookBits = 0;

H3CombatManager *Combat()
{
    H3CombatManager *combat = H3CombatManager::Get();
    if (!combat || !Field<void *>(combat, cm::DLG))
        return nullptr;
    return combat;
}

bool CanAnimate(H3CombatManager *combat)
{
    return combat && !Field<INT32>(combat, cm::FINISHED) && Field<INT32>(combat, cm::VISIBLE) &&
           !THISCALL_1(BOOL8, fn::IS_HIDDEN_BATTLE, combat);
}

H3CombatCreature *StackById(H3CombatManager *combat, INT32 id)
{
    if (!combat || id < 0 || id >= STACK_IDS)
        return nullptr;
    const INT32 side = id / SIDE_STACKS;
    const INT32 index = id % SIDE_STACKS;
    return reinterpret_cast<H3CombatCreature *>(reinterpret_cast<UINT>(combat) + cm::STACKS +
                                                (side * SIDE_STACKS + index) * sizeof(H3CombatCreature));
}

bool IsLive(const H3CombatCreature *stack)
{
    if (!stack)
        return false;
    const INT32 position = Field<INT32>(stack, st::POSITION);
    return Field<INT32>(stack, st::COUNT) > 0 && !(Field<UINT>(stack, st::FLAGS) & flag::DEAD) && position >= 0 &&
           position < HEXES;
}

H3CombatCreature *LiveStack(H3CombatManager *combat, INT32 id)
{
    H3CombatCreature *stack = StackById(combat, id);
    // The game only looks at slots below the side's stack count (0x5A6AD0 loops up to combat+0x54BC[side]).
    if (!stack || id % SIDE_STACKS >= Field<INT32>(combat, cm::STACK_COUNT + (id / SIDE_STACKS) * 4))
        return nullptr;
    return IsLive(stack) ? stack : nullptr;
}

INT32 StackId(const H3CombatCreature *stack)
{
    return stack ? Field<INT32>(stack, st::SIDE) * SIDE_STACKS + Field<INT32>(stack, st::INDEX) : -1;
}

INT32 SecondHex(const H3CombatCreature *stack)
{
    return THISCALL_1(INT32, fn::STACK_SECOND_HEX, stack);
}

H3CombatSquare &Square(H3CombatManager *combat, INT32 hex)
{
    return combat->squares[hex];
}

H3CombatCreature *StackOnHex(H3CombatManager *combat, INT32 hex)
{
    if (!combat || hex < 0 || hex >= HEXES)
        return nullptr;
    return combat->squares[hex].GetCreature();
}

const char *ErmString(INT32 index)
{
    const char *text = nullptr;
    if (index >= 1 && index <= 1000)
        text = Era::z[index];
    else if (index <= -1 && index >= -10)
        text = reinterpret_cast<const char *>(adr::LOCAL_Z + (-index - 1) * sizeof(Era::TErmZVar));
    else if (index > 1000)
        text = CDECL_1(const char *, fn::ERT_STRING, index); // ERA answers "STRING NOT FOUND" for unknown ones
    if (!text || !text[0] || std::strcmp(text, "STRING NOT FOUND") == 0)
        return nullptr;
    return text;
}

void Redraw(H3CombatManager *combat, INT32 show, INT32 recalc, INT32 full, INT32 delayMs, INT32 background,
            INT32 wait)
{
    // Arguments as the game passes them: 0x4963C0 uses (1,0,0,delay,1,1) for each animation frame,
    // 0x496590 uses (0,0,0,delay,1,1) and draws on the screen buffer itself before showing it.
    THISCALL_7(void, fn::REDRAW, combat, show, recalc, full, delayMs, background, wait);
}

void BattleOrigin(H3CombatManager *combat, INT32 &x, INT32 &y)
{
    x = 0;
    y = 0;
    const H3BaseDlg *dlg = combat ? reinterpret_cast<const H3BaseDlg *>(Field<void *>(combat, cm::DLG)) : nullptr;
    if (dlg)
    {
        x = dlg->GetX();
        y = dlg->GetY();
    }
}

void ShowBattlefield(H3CombatManager *combat)
{
    if (!combat || THISCALL_1(BOOL8, fn::IS_HIDDEN_BATTLE, combat) || !Field<INT32>(combat, cm::VISIBLE))
        return;
    const INT32 *rect = reinterpret_cast<const INT32 *>(adr::BATTLE_RECT);
    INT32 originX, originY;
    BattleOrigin(combat, originX, originY);
    THISCALL_5(void, fn::SCREEN_REDRAW, H3WindowManager::Get(), rect[0] + originX, rect[1] + originY,
               rect[2] - rect[0] + 1, rect[3] - rect[1] + 1);
}

INT32 ScaledDelay(float baseMs)
{
    INT32 speed = IntAt(adr::COMBAT_SPEED);
    if (speed < 0 || speed > 2)
        speed = 0;
    const float factor = reinterpret_cast<const float *>(adr::COMBAT_SPEED_FACTOR)[speed];
    return INT32(baseMs * factor + 0.5f);
}

void PlaySoundName(const char *wavName)
{
    if (wavName && wavName[0])
        H3SoundManager::Get()->PlaySoundAsync(wavName);
}

namespace
{
// For MVB_TriggerInfo: how often in this battle the plugin came to a trigger and how often it really called it.
struct TriggerStats
{
    INT32 reached = 0;
    INT32 called = 0;
};
std::map<std::string, TriggerStats> triggerStats;
} // namespace

INT32 ErmFunctionId(const char *name)
{
    // ERA keeps the number of every named ERM function in a variable of the same name (i^name^), set when a
    // script with that name is compiled. This works on old ERA versions too, which have no AllocErmFunc.
    return Era::GetAssocVarIntValue && name ? Era::GetAssocVarIntValue(name) : 0;
}

void ResetTriggerStats()
{
    triggerStats.clear();
}

bool CallErmFunction(const char *name, const INT32 *args, INT32 argCount, INT32 *results)
{
    TriggerStats &stats = triggerStats[name];
    ++stats.reached;
    if (!Era::FireErmEvent || !Era::GetArgXVars || !Era::GetRetXVars)
        return false;
    const INT32 functionId = ErmFunctionId(name);
    if (functionId <= 0)
        return false;
    Era::TXVars *argVars = Era::GetArgXVars();
    Era::TXVars *retVars = Era::GetRetXVars();
    if (!argVars || !retVars)
        return false;
    INT32 *arguments = *argVars;
    INT32 *returned = *retVars;
    INT32 savedArguments[16];
    INT32 savedReturned[16];
    std::memcpy(savedArguments, arguments, sizeof(savedArguments));
    std::memcpy(savedReturned, returned, sizeof(savedReturned));
    std::memset(arguments, 0, sizeof(savedArguments));
    for (INT32 i = 0; i < argCount && i < 16; ++i)
        arguments[i] = args[i];
    // When nothing in the function changes x, ERA gives back the arguments (RetXVars = x at the end).
    std::memcpy(returned, arguments, sizeof(savedReturned));
    ++stats.called;
    Era::FireErmEvent(functionId);
    if (results)
        std::memcpy(results, returned, 16 * sizeof(INT32));
    std::memcpy(arguments, savedArguments, sizeof(savedArguments));
    std::memcpy(returned, savedReturned, sizeof(savedReturned));
    return true;
}

// !!FU(MVB_TriggerInfo):P^function name^/?(ERM function number, 0 = no such function loaded)/
//                       ?(times the plugin came to it in this battle)/?(times it was called in this battle)
void __stdcall OnTriggerInfo(Era::TEvent *)
{
    const char *name = ErmString(Era::x[1]);
    Era::x[2] = name ? ErmFunctionId(name) : 0;
    Era::x[3] = 0;
    Era::x[4] = 0;
    if (name)
    {
        const auto found = triggerStats.find(name);
        if (found != triggerStats.end())
        {
            Era::x[3] = found->second.reached;
            Era::x[4] = found->second.called;
        }
    }
}

bool ErmFunctionExists(const char *name)
{
    if (ErmFunctionId(name) > 0)
        return true;
    ++triggerStats[name].reached; // the plugin came to it, but there is nothing to call
    return false;
}

INT32 RandomParam(INT32 stackId, INT32 purpose)
{
    return stackId * 64 + purpose;
}

INT32 BattleRandom(INT32 minValue, INT32 maxValue, INT32 freeParam)
{
    using FreeRandom = int(__stdcall *)(int, int, int);
    static FreeRandom freeRandom = nullptr;
    static bool looked = false;
    if (!looked)
    {
        looked = true; // era.h fills missing exports with stubs, so look the real one up
        if (HMODULE era = GetModuleHandleA("era.dll"))
            freeRandom = reinterpret_cast<FreeRandom>(GetProcAddress(era, "RandomRangeWithFreeParam"));
    }
    if (freeRandom)
        return freeRandom(minValue, maxValue, freeParam);
    return FASTCALL_2(INT32, fn::RANDOM_RANGE, minValue, maxValue);
}

bool CodeMatches(UINT address, const char *hexBytes)
{
    const UINT8 *code = reinterpret_cast<const UINT8 *>(address);
    const char *p = hexBytes;
    while (*p)
    {
        while (*p == ' ')
            ++p;
        if (!*p)
            break;
        if (p[0] != '?') // "??" = any byte (constants a mod may have changed)
        {
            char pair[3] = {p[0], p[1], 0};
            const UINT8 expected = UINT8(std::strtoul(pair, nullptr, 16));
            if (*code != expected)
                return false;
        }
        ++code;
        p += 2;
    }
    return true;
}

UINT CallTarget(UINT address)
{
    if (ByteAt(address) != 0xE8)
        return 0;
    return address + 5 + UINT(IntAt(address + 1));
}

bool IsCallTo(UINT address, UINT target)
{
    return CallTarget(address) == target;
}

// ------------------------------------------------------------------------------------------------
// Diagnostics: MvStackAbility.log next to the game's exe, one line at a time (opened, written, closed), so that
// the lines written before a crash are on disk.
// ------------------------------------------------------------------------------------------------
namespace
{
std::string LogPath()
{
    char path[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    std::string dir(path, n);
    const size_t slash = dir.find_last_of("\\/");
    dir = slash == std::string::npos ? std::string() : dir.substr(0, slash + 1);
    return dir + "MvStackAbility.log";
}

struct Watched
{
    std::string name;
    UINT address;
    UINT8 bytes[5];
};
std::vector<Watched> watched;
} // namespace

void Log(const char *format, ...)
{
    static bool started = false;
    FILE *file = nullptr;
    if (fopen_s(&file, LogPath().c_str(), started ? "a" : "w") != 0 || !file)
        return;
    if (!started)
    {
        started = true;
        SYSTEMTIME t;
        GetLocalTime(&t);
        fprintf(file, "MV_StackAbility %d, %04d-%02d-%02d %02d:%02d:%02d\n", PLUGIN_VERSION, t.wYear, t.wMonth, t.wDay,
                t.wHour, t.wMinute, t.wSecond);
    }
    va_list args;
    va_start(args, format);
    vfprintf(file, format, args);
    va_end(args);
    fputc('\n', file);
    fclose(file);
}

std::string CodeBytes(UINT address, INT32 count)
{
    std::string text;
    char hex[4];
    for (INT32 i = 0; i < count; ++i)
    {
        sprintf_s(hex, "%02X", ByteAt(address + i));
        if (i)
            text += ' ';
        text += hex;
    }
    return text;
}

std::string ModuleName(UINT address)
{
    HMODULE module = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCSTR>(address), &module) ||
        !module)
        return "no file (a hook bridge, e.g. patcher_x86)";
    char path[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameA(module, path, MAX_PATH);
    std::string name(path, n);
    const size_t slash = name.find_last_of("\\/");
    return slash == std::string::npos ? name : name.substr(slash + 1);
}

// The jumps and calls in the first bytes: where another mod sends the game from there.
std::string JumpsIn(UINT address, INT32 count)
{
    std::string text;
    char line[128];
    for (INT32 i = 0; i < count; ++i)
    {
        const UINT8 op = ByteAt(address + i);
        if (op != 0xE9 && op != 0xE8)
            continue;
        const UINT target = address + i + 5 + UINT(IntAt(address + i + 1));
        sprintf_s(line, "; %s at +%d to 0x%08X (%s)", op == 0xE9 ? "jmp" : "call", i, target,
                  ModuleName(target).c_str());
        text += line;
    }
    return text;
}

bool SiteReady(const char *name, UINT address, const char *original, bool sharedJump)
{
    const bool same = CodeMatches(address, original);
    const bool shared = !same && sharedJump && ByteAt(address) == 0xE9;
    Log("  %-24s 0x%06X  %s  %s%s", name, address, CodeBytes(address, 10).c_str(),
        same ? "original" : shared ? "hooked by another mod first (shared)" : "CHANGED by another mod: not hooked",
        same ? "" : JumpsIn(address, 10).c_str());
    return same || shared;
}

bool SiteReadyAfter(const char *name, UINT address, const char *before, const char *original)
{
    INT32 length = 0;
    for (const char *p = before; *p; ++p)
        if (*p != ' ' && (p == before || p[-1] == ' '))
            ++length;
    const UINT start = address - UINT(length);
    const bool beforeSame = CodeMatches(start, before);
    const bool same = beforeSame && CodeMatches(address, original);
    const bool shared = beforeSame && !same && ByteAt(address) == 0xE9;
    char where[48];
    sprintf_s(where, "(+%d of 0x%06X)", length, start);
    Log("  %-24s 0x%06X  %s  %s %s%s", name, address, CodeBytes(start, 10).c_str(),
        same     ? "original"
        : shared ? "another mod's jump here too (shared)"
        : beforeSame ? "CHANGED by another mod: not hooked"
                     : "CHANGED by another mod (the instruction before it): not hooked",
        where, same ? "" : JumpsIn(start, 10).c_str());
    return same || shared;
}

void WatchSite(const char *name, UINT address)
{
    Watched w{name, address, {}};
    for (INT32 i = 0; i < 5; ++i)
        w.bytes[i] = ByteAt(address + i);
    watched.push_back(w);
}

void CheckWatchedSites(const char *when)
{
    for (const Watched &w : watched)
    {
        bool same = true;
        for (INT32 i = 0; i < 5; ++i)
            same = same && ByteAt(w.address + i) == w.bytes[i];
        if (same)
            continue;
        Log("CHANGED after MV_StackAbility hooked it (%s): %s 0x%06X now %s%s", when, w.name.c_str(), w.address,
            CodeBytes(w.address, 10).c_str(), JumpsIn(w.address, 10).c_str());
    }
}

bool LoHookAt(PatcherInstance *pi, const char *name, UINT address, int(__stdcall *hook)(LoHook *, HookContext *))
{
    if (!pi->WriteLoHook(address, hook))
    {
        Log("  %-24s 0x%06X  patcher_x86 refused the hook", name, address);
        return false;
    }
    WatchSite(name, address);
    return true;
}

void ResetGameState()
{
    ResetRuleGame();
    ResetTeleportGame();
    ResetAbilityGame();
    ResetAnimationGame();
}

void LogGroup(const char *key, UINT bit)
{
    Log("  -> %s: %s", key, (hookBits & bit) ? "on" : "OFF");
}

void InstallLateHooks(PatcherInstance *pi)
{
    static bool done = false;
    static INT32 battles = 0;
    ++battles;
    if (done)
    {
        CheckWatchedSites("battle start");
        if (battles <= 20)
            Log("battle %d", battles);
        return;
    }
    done = true;
    Log("First battle: all hooks (every other mod has put its patches in by now)");
    // The spell animation position table is read through this instruction (WoG moves the table): teleport effects.
    if (CodeMatches(0x43E500, "8B 04 85"))
        hookBits |= HOOK_MAGIC_TYPE;
    InstallRuleHooks(pi);
    InstallTeleportHooks(pi);
    InstallAbilityHooks(pi);
    Log("All hooks: bits %u (all on = %u)", hookBits & HOOK_ALL, UINT(HOOK_ALL));
    Log("battle %d", battles);
}

bool HookSwitch(const char *key)
{
    bool found = false;
    const std::string full = std::string("mv_stack_ability.hooks.") + key;
    const INT32 value = EraJS::readInt(full.c_str(), found);
    if (found && value == 0)
    {
        Log("  %-24s off in Lang/mv_stack_ability.json (hooks.%s = 0)", key, key);
        return false;
    }
    return true;
}
} // namespace msa
