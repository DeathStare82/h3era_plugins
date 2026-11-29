#include "MvCore.h"
#include <cstring>
#include <cstdlib>

namespace mvb
{
UINT hookBits = 0;
INT32 resistSites = 0;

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

bool CallErmFunction(const char *name, const INT32 *args, INT32 argCount, INT32 *results)
{
    if (!Era::FireErmEvent || !Era::GetArgXVars || !Era::GetRetXVars || !Era::GetAssocVarIntValue)
        return false;
    // ERA keeps the number of every named ERM function in a variable of the same name (i^name^).
    // This works on old ERA versions too, which have no AllocErmFunc for plugins.
    const INT32 functionId = Era::GetAssocVarIntValue(name);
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
    Era::FireErmEvent(functionId);
    if (results)
        std::memcpy(results, returned, 16 * sizeof(INT32));
    std::memcpy(arguments, savedArguments, sizeof(savedArguments));
    std::memcpy(returned, savedReturned, sizeof(savedReturned));
    return true;
}

bool ErmFunctionExists(const char *name)
{
    return Era::GetAssocVarIntValue && Era::GetAssocVarIntValue(name) > 0;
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
} // namespace mvb
