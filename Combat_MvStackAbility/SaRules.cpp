// Stack abilities that are rules of the battle: the AI moves the stack, first strike, shot blocking.
#include "SaCore.h"
#include <climits>
#include <cmath>
#include <cstring>
#include <vector>

namespace msa
{
namespace
{
constexpr INT32 MAX_CREATURE_TYPES = 4096;
constexpr INT32 SPELL_STONE = 70;    // 0x441B0D: petrified defenders do not retaliate
constexpr INT32 SPELL_HYPNOTIZE = 60;
constexpr float BLOCK_RADIUS = 20.0f; // pixels from a hex centre; hexes are 44 pixels wide

// ------------------------------------------------------------------------------------------------
// Settings. Unit (creature type): -1 = as the game (no creature has these in the game), kept for the whole
// session. Stack: -1 = as its unit, per battle.
// ------------------------------------------------------------------------------------------------
std::vector<INT8> typeFirstStrike, typeShotBlock, typeAiControl;
INT8 stackFirstStrike[STACK_IDS], stackShotBlock[STACK_IDS], stackAiControl[STACK_IDS];

INT32 TypeValue(const std::vector<INT8> &values, INT32 type)
{
    return type >= 0 && type < INT32(values.size()) ? values[type] : -1;
}

void SetTypeValue(std::vector<INT8> &values, INT32 type, INT32 value)
{
    if (type < 0 || type >= MAX_CREATURE_TYPES)
        return;
    if (INT32(values.size()) <= type)
        values.resize(type + 1, -1);
    values[type] = INT8(value);
}

INT32 Effective(const INT8 *perStack, const std::vector<INT8> &perType, const H3CombatCreature *stack)
{
    const INT32 id = StackId(stack);
    if (id >= 0 && id < STACK_IDS && perStack[id] >= 0)
        return perStack[id];
    const INT32 unit = TypeValue(perType, Field<INT32>(stack, st::TYPE));
    return unit >= 0 ? unit : 0; // the game gives none of these abilities
}

bool AnySet(const INT8 *perStack, const std::vector<INT8> &perType)
{
    for (INT32 i = 0; i < STACK_IDS; ++i)
        if (perStack[i] > 0)
            return true;
    for (const INT8 value : perType)
        if (value > 0)
            return true;
    return false;
}

INT32 ControllingSide(const H3CombatCreature *stack)
{
    const INT32 side = Field<INT32>(stack, st::SIDE);
    return Field<INT32>(stack, st::SPELL_DURATION + SPELL_HYPNOTIZE * 4) ? 1 - side : side; // as 0x4670FA
}

INT32 Clamp(INT32 value, INT32 low, INT32 high)
{
    return value < low ? low : value > high ? high : value;
}


// Unit and stack functions -------------------------------------------------------------------------
// MSA_SetUnit...:  P(creature)/(value, -1 = as the game)
// MSA_GetUnit...:  P(creature)/?(value in effect)/?(setting, -1 = as the game)
// MSA_SetStack...: P(stack)/(value, -1 = as its unit)
// MSA_GetStack...: P(stack)/?(value in effect)/?(stack setting, -1 = as its unit)
void SetUnit(std::vector<INT8> &perType, INT32 high)
{
    SetTypeValue(perType, Era::x[1], Clamp(Era::x[2], -1, high));
}

void GetUnit(const std::vector<INT8> &perType)
{
    const INT32 setting = TypeValue(perType, Era::x[1]);
    Era::x[2] = setting >= 0 ? setting : 0;
    Era::x[3] = setting;
}

void SetStack(INT8 *perStack, INT32 high)
{
    const INT32 id = Era::x[1];
    if (id >= 0 && id < STACK_IDS)
        perStack[id] = INT8(Clamp(Era::x[2], -1, high));
}

void GetStack(const INT8 *perStack, const std::vector<INT8> &perType)
{
    const INT32 id = Era::x[1];
    H3CombatCreature *stack = StackById(Combat(), id);
    Era::x[2] = stack ? Effective(perStack, perType, stack) : 0;
    Era::x[3] = id >= 0 && id < STACK_IDS ? perStack[id] : -1;
}

// AI control: 1 = the AI chooses the stack's actions, 0 = normal
void __stdcall OnSetUnitAiControl(Era::TEvent *) { SetUnit(typeAiControl, 1); }
void __stdcall OnGetUnitAiControl(Era::TEvent *) { GetUnit(typeAiControl); }
void __stdcall OnSetStackAiControl(Era::TEvent *) { SetStack(stackAiControl, 1); }
void __stdcall OnGetStackAiControl(Era::TEvent *) { GetStack(stackAiControl, typeAiControl); }
// First strike: 1 = retaliates before the attacker strikes, 0 = no
void __stdcall OnSetUnitFirstStrike(Era::TEvent *) { SetUnit(typeFirstStrike, 1); }
void __stdcall OnGetUnitFirstStrike(Era::TEvent *) { GetUnit(typeFirstStrike); }
void __stdcall OnSetStackFirstStrike(Era::TEvent *) { SetStack(stackFirstStrike, 1); }
void __stdcall OnGetStackFirstStrike(Era::TEvent *) { GetStack(stackFirstStrike, typeFirstStrike); }
// Shot blocking: 0 = no, 1 = blocks enemy shots, 2 = blocks every shot
void __stdcall OnSetUnitShotBlock(Era::TEvent *) { SetUnit(typeShotBlock, 2); }
void __stdcall OnGetUnitShotBlock(Era::TEvent *) { GetUnit(typeShotBlock); }
void __stdcall OnSetStackShotBlock(Era::TEvent *) { SetStack(stackShotBlock, 2); }
void __stdcall OnGetStackShotBlock(Era::TEvent *) { GetStack(stackShotBlock, typeShotBlock); }

// ------------------------------------------------------------------------------------------------
// AI control
// ------------------------------------------------------------------------------------------------
// 0x474520 answers "does the AI choose this stack's action" (war machines without the skill, auto combat, AI
// players). Every place that asks gets the same answer, so the player cannot move such a stack.
BOOL8 __stdcall HookIsAiControlled(HiHook *hook, H3CombatManager *combat, H3CombatCreature *stack)
{
    const BOOL8 result = THISCALL_2(BOOL8, hook->GetDefaultFunc(), combat, stack);
    if (result || !combat || !stack || Field<UINT8>(combat, cm::TACTICS))
        return result;
    return Effective(stackAiControl, typeAiControl, stack) > 0 ? TRUE : result;
}


// ------------------------------------------------------------------------------------------------
// First strike: the defender retaliates before the attacker hits
// ------------------------------------------------------------------------------------------------
UINT retaliationCall = 0x441330; // read from 0x441B5D at start (WoG puts its MonsterStrikeBack there)
bool inFirstStrike = false;
H3CombatCreature *noRetaliationAfter = nullptr;

bool CanRetaliate(const H3CombatCreature *attacker, const H3CombatCreature *defender)
{
    // The conditions of the game's own retaliation (0x441AF4 .. 0x441B1F).
    return Field<INT32>(defender, st::COUNT) > 0 && !(Field<UINT>(attacker, st::FLAGS) & flag::NO_RETALIATION) &&
           Field<INT32>(defender, st::SPELL_DURATION + SPELL_STONE * 4) == 0 &&
           Field<INT32>(defender, st::RETALIATIONS) > 0;
}

// 0x441AE5 in 0x4419D0 (melee attack): "call strike(attacker = edi, defender = esi, direction)".
// ebx holds the direction from the defender back to the attacker (used by the retaliation at 0x441B4D).
int __stdcall HookBeforeMeleeStrike(LoHook *, HookContext *c)
{
    noRetaliationAfter = nullptr;
    H3CombatCreature *attacker = reinterpret_cast<H3CombatCreature *>(c->edi);
    H3CombatCreature *defender = reinterpret_cast<H3CombatCreature *>(c->esi);
    H3CombatManager *combat = H3CombatManager::Get();
    if (inFirstStrike || !attacker || !defender || !combat)
        return EXEC_DEFAULT;
    if (Effective(stackFirstStrike, typeFirstStrike, defender) <= 0 || !CanRetaliate(attacker, defender))
        return EXEC_DEFAULT;

    inFirstStrike = true;
    INT32 &activeSide = Field<INT32>(combat, cm::ACTIVE_SIDE);
    activeSide = 1 - activeSide; // as 0x441B4F
    THISCALL_3(BOOL8, retaliationCall, defender, attacker, c->ebx);
    activeSide = 1 - activeSide;
    Field<INT32>(defender, st::RETALIATIONS) -= 1;
    inFirstStrike = false;
    noRetaliationAfter = attacker; // the defender has answered already

    if (Field<INT32>(attacker, st::COUNT) <= 0)
    {
        // The attacker died: skip its strike. The skipped thiscall would have taken its two arguments.
        c->esp += 8;
        c->eax = 1;
        c->return_address = 0x441AEA;
        return NO_EXEC_DEFAULT;
    }
    FASTCALL_1(void, fn::DELAY_MS, ScaledDelay(150.0f)); // the pause the game makes between strikes (0x441B25)
    return EXEC_DEFAULT;
}

// 0x441AEA, right after the strike: AL != 0 makes the game skip the normal retaliation (0x441B21).
int __stdcall HookAfterMeleeStrike(LoHook *, HookContext *c)
{
    if (noRetaliationAfter && noRetaliationAfter == reinterpret_cast<H3CombatCreature *>(c->edi))
        c->AL() = 1;
    noRetaliationAfter = nullptr;
    return EXEC_DEFAULT;
}


// ------------------------------------------------------------------------------------------------
// Shot blocking: a blocker standing in the line of fire gives the wall penalty (damage halved, broken arrow)
// ------------------------------------------------------------------------------------------------
bool IgnoresObstacles(H3CombatManager *combat, const H3CombatCreature *shooter)
{
    // The exceptions of the wall check 0x4670F0: Mages, Arch Mages, Enchanters, Sharpshooters, arrow towers,
    // and heroes with Golden Bow (91) or Bow of the Sharpshooter (137).
    const INT32 type = Field<INT32>(shooter, st::TYPE);
    if (type == 34 || type == 35 || type == 136 || type == 137 || type == 149)
        return true;
    H3Hero *hero = Field<H3Hero *>(combat, cm::HERO + ControllingSide(shooter) * 4);
    return hero && (THISCALL_2(BOOL8, fn::HERO_WEARS_ART, hero, 91) || THISCALL_2(BOOL8, fn::HERO_WEARS_ART, hero, 137));
}

bool ShotBlocked(H3CombatManager *combat, const H3CombatCreature *shooter, INT32 fromHex, INT32 toHex)
{
    if (fromHex < 0 || fromHex >= HEXES || toHex < 0 || toHex >= HEXES)
        return false;
    const H3CombatCreature *target = StackOnHex(combat, toHex);
    const float ax = Square(combat, fromHex).x, ay = Square(combat, fromHex).y;
    const float bx = Square(combat, toHex).x, by = Square(combat, toHex).y;
    const float lx = bx - ax, ly = by - ay;
    const float length2 = lx * lx + ly * ly;
    if (length2 <= 1.0f)
        return false;
    const INT32 shooterSide = ControllingSide(shooter);
    for (INT32 id = 0; id < STACK_IDS; ++id)
    {
        const H3CombatCreature *blocker = LiveStack(combat, id);
        if (!blocker || blocker == shooter || blocker == target)
            continue;
        const INT32 mode = Effective(stackShotBlock, typeShotBlock, blocker);
        if (mode <= 0 || (mode == 1 && ControllingSide(blocker) == shooterSide))
            continue;
        const INT32 hexes[2] = {Field<INT32>(blocker, st::POSITION), SecondHex(blocker)};
        for (INT32 h = 0; h < 2; ++h)
        {
            const INT32 hex = hexes[h];
            if (hex < 0 || hex >= HEXES || hex == fromHex || hex == toHex || (h == 1 && hex == hexes[0]))
                continue;
            const float px = Square(combat, hex).x - ax, py = Square(combat, hex).y - ay;
            const float t = (px * lx + py * ly) / length2;
            if (t <= 0.0f || t >= 1.0f)
                continue;
            const float dx = px - t * lx, dy = py - t * ly;
            if (dx * dx + dy * dy < BLOCK_RADIUS * BLOCK_RADIUS)
                return true;
        }
    }
    return false;
}

// 0x4670F0 (combat, shooter, from hex, to hex) -> wall penalty. Used by the damage (0x443999, halves it),
// the cursor (0x476106, broken arrow) and the AI (0x43B713); answering here keeps all three in step and never
// halves twice, because it is one yes/no.
BOOL8 __stdcall HookWallPenalty(HiHook *hook, H3CombatManager *combat, H3CombatCreature *shooter, INT32 fromHex,
                                INT32 toHex)
{
    const BOOL8 wall = THISCALL_4(BOOL8, hook->GetDefaultFunc(), combat, shooter, fromHex, toHex);
    if (wall || !combat || !shooter || !AnySet(stackShotBlock, typeShotBlock) || IgnoresObstacles(combat, shooter))
        return wall;
    return ShotBlocked(combat, shooter, fromHex, toHex) ? TRUE : FALSE;
}

void ResetStacks()
{
    std::memset(stackFirstStrike, -1, sizeof(stackFirstStrike));
    std::memset(stackShotBlock, -1, sizeof(stackShotBlock));
    std::memset(stackAiControl, -1, sizeof(stackAiControl));
    noRetaliationAfter = nullptr;
}

void __stdcall OnBattleStart(Era::TEvent *)
{
    ResetStacks();
}

void __stdcall OnBattleEnd(Era::TEvent *)
{
    ResetStacks();
}
} // namespace

void ResetRuleBattle()
{
    ResetStacks();
}

void ResetRuleGame()
{
    ResetStacks();
    typeFirstStrike.clear();
    typeShotBlock.clear();
    typeAiControl.clear();
}

void RegisterRules()
{
    ResetStacks();
    Era::RegisterHandler(OnSetUnitAiControl, "MSA_SetUnitAIControl");
    Era::RegisterHandler(OnGetUnitAiControl, "MSA_GetUnitAIControl");
    Era::RegisterHandler(OnSetStackAiControl, "MSA_SetStackAIControl");
    Era::RegisterHandler(OnGetStackAiControl, "MSA_GetStackAIControl");
    Era::RegisterHandler(OnSetUnitFirstStrike, "MSA_SetUnitFirstStrike");
    Era::RegisterHandler(OnGetUnitFirstStrike, "MSA_GetUnitFirstStrike");
    Era::RegisterHandler(OnSetStackFirstStrike, "MSA_SetStackFirstStrike");
    Era::RegisterHandler(OnGetStackFirstStrike, "MSA_GetStackFirstStrike");
    Era::RegisterHandler(OnSetUnitShotBlock, "MSA_SetUnitShotBlock");
    Era::RegisterHandler(OnGetUnitShotBlock, "MSA_GetUnitShotBlock");
    Era::RegisterHandler(OnSetStackShotBlock, "MSA_SetStackShotBlock");
    Era::RegisterHandler(OnGetStackShotBlock, "MSA_GetStackShotBlock");
    // ERA calls plugin handlers of an event before the ERM code of it, so per-battle settings made in
    // !?FU(OnBeforeBattleUniversal) by scripts survive this reset.
    Era::RegisterHandler(OnBattleStart, "OnBeforeBattleUniversal");
    Era::RegisterHandler(OnBattleEnd, "OnAfterBattleUniversal");
}

void InstallRuleHooks(PatcherInstance *pi)
{
    Log("Battle rules:");
    if (HookSwitch("ai_control") && SiteReady("is AI controlled", 0x474520, "55 8B EC 56 57", true) &&
        HiHookAt(pi, "is AI controlled", 0x474520, THISCALL_, HookIsAiControlled))
        hookBits |= HOOK_AI_CONTROL;
    LogGroup("ai_control", HOOK_AI_CONTROL);

    if (HookSwitch("shot_block") && SiteReady("wall penalty (block)", 0x4670F0, "55 8B EC 8B 45 08", true) &&
        HiHookAt(pi, "wall penalty (block)", 0x4670F0, THISCALL_, HookWallPenalty))
        hookBits |= HOOK_SHOT_BLOCK;
    LogGroup("shot_block", HOOK_SHOT_BLOCK);

    // The strike at 0x441AE5 is a call (WoG may have redirected it: E8 or E9 both fine), the place after it the
    // original instruction.
    if (HookSwitch("first_strike"))
    {
        const UINT8 strike = ByteAt(0x441AE5);
        Log("  %-24s 0x%06X  %s%s", "melee strike", 0x441AE5, CodeBytes(0x441AE5, 10).c_str(),
            JumpsIn(0x441AE5, 10).c_str());
        if ((strike == 0xE8 || strike == 0xE9) && SiteReady("after melee strike", 0x441AEA, "C7 87 90 04 00 00", false))
        {
            if (const UINT target = CallTarget(0x441B5D))
                retaliationCall = target;
            if (LoHookAt(pi, "melee strike", 0x441AE5, HookBeforeMeleeStrike) &&
                LoHookAt(pi, "after melee strike", 0x441AEA, HookAfterMeleeStrike))
                hookBits |= HOOK_FIRST_STRIKE;
        }
    }
    LogGroup("first_strike", HOOK_FIRST_STRIKE);
}
} // namespace msa
