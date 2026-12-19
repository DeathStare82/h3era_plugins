// Battle rules for ERM: first-turn BG1, one-per-action event, turn start event, real resist rolls, siege wall
// damage. (AI control, first strike and shot blocking are stack abilities: MV_StackAbility.)
#include "MvCore.h"
#include <climits>
#include <cmath>
#include <cstring>
#include <vector>

namespace mvb
{
namespace
{
constexpr INT32 MAX_CREATURE_TYPES = 4096;
constexpr INT32 TRIGGER_BG1 = 30304; // !?BG1 in ERA

// ------------------------------------------------------------------------------------------------
// Settings
// ------------------------------------------------------------------------------------------------
// !?BG1 is the "after an action" trigger: WoG's and mods' BG1 scripts work with what they saved in the BG0 before it.
// Fired for the first turn there was no such action, so those scripts ran on leftovers (from the previous battle) and
// could, for example, end the first stack's turn. So this is off unless a script asks for it; MVB_OnTurnStart is the
// safe way to handle the first turn.
bool firstTurnBg1 = false;
bool firstTurnPending = false;
UINT32 turnSerial = 0;              // changes whenever an action ends a stack's turn
UINT32 turnEventSerial = 0xFFFFFFFF; // turnSerial and stack of the turn MVB_OnTurnStart was last called for
INT32 turnEventStack = -1;

INT32 Clamp(INT32 value, INT32 low, INT32 high)
{
    return value < low ? low : value > high ? high : value;
}

// !!FU(MVB_FirstTurnBG1):P(1 = on, 0 = off (default));
void __stdcall OnFirstTurnBg1(Era::TEvent *) { firstTurnBg1 = Era::x[1] != 0; }

// ------------------------------------------------------------------------------------------------
// MVB_OnBattleActionStart: exactly once for every action the battle really carries out
// ------------------------------------------------------------------------------------------------
bool inActionEvent = false;

bool IsHeroAction(INT32 action)
{
    return action == 1 || action == 4 || action == 5; // cast spell, retreat, surrender
}

// 0x4786B0 carries out combat->ACTION. Its only caller is 0x473F6B, where WoG fires !?BG0 just before it,
// so this runs after every BG0 and right before the action happens.
INT32 __stdcall HookDoAction(HiHook *hook, H3CombatManager *combat, INT32 message, INT32 argument)
{
    if (combat && !Field<UINT8>(combat, cm::TACTICS))
        firstTurnPending = false;
    if (combat && !inActionEvent)
    {
        inActionEvent = true;
        const INT32 side = Field<INT32>(combat, cm::CUR_SIDE);
        const INT32 index = Field<INT32>(combat, cm::CUR_INDEX);
        H3CombatCreature *active = side >= 0 && side <= 1 && index >= 0 && index < SIDE_STACKS
                                       ? StackById(combat, side * SIDE_STACKS + index)
                                       : nullptr;
        INT32 args[9];
        args[0] = Field<INT32>(combat, cm::ACTION);
        args[1] = active ? side * SIDE_STACKS + index : -1;
        args[2] = Field<INT32>(combat, cm::ACTION_TARGET);
        args[3] = Field<INT32>(combat, cm::ACTION_PARAM);
        args[4] = Field<INT32>(combat, cm::ACTION_PARAM2);
        args[5] = Field<INT32>(combat, cm::ACTIVE_SIDE);
        args[6] = active ? INT32(THISCALL_2(BOOL8, fn::IS_AI_CONTROLLED, combat, active) != 0) : 0;
        args[7] = IsHeroAction(args[0]) ? 1 : 0;
        args[8] = Field<UINT8>(combat, cm::TACTICS) ? 1 : 0;
        INT32 results[16];
        if (CallErmFunction("MVB_OnBattleActionStart", args, 9, results))
        {
            // The function may change x1, x3, x4, x5 like BG:A, BG:D, BG:S, BG:X in !?BG0.
            if (results[0] != args[0])
                Field<INT32>(combat, cm::ACTION) = results[0];
            if (results[2] != args[2])
                Field<INT32>(combat, cm::ACTION_TARGET) = results[2];
            if (results[3] != args[3])
                Field<INT32>(combat, cm::ACTION_PARAM) = results[3];
            if (results[4] != args[4])
                Field<INT32>(combat, cm::ACTION_PARAM2) = results[4];
        }
        inActionEvent = false;
    }
    // A hero's spell leaves the stack's turn running; every other action ends it (a morale bonus or a waiting
    // stack gets a new turn afterwards).
    if (combat && !IsHeroAction(Field<INT32>(combat, cm::ACTION)))
        ++turnSerial;
    return THISCALL_3(INT32, hook->GetDefaultFunc(), combat, message, argument);
}

// ------------------------------------------------------------------------------------------------
// MVB_OnTurnStart: the start of every stack's turn, the first turn of the battle included
// ------------------------------------------------------------------------------------------------
bool inTurnEvent = false;

INT32 CurrentStackId(H3CombatManager *combat)
{
    const INT32 side = Field<INT32>(combat, cm::CUR_SIDE);
    const INT32 index = Field<INT32>(combat, cm::CUR_INDEX);
    return side >= 0 && side <= 1 && index >= 0 && index < SIDE_STACKS ? side * SIDE_STACKS + index : -1;
}

void FireFirstTurnBg1()
{
    INT32 *arguments = Era::GetArgXVars ? *Era::GetArgXVars() : nullptr;
    INT32 saved[16];
    if (arguments)
    {
        std::memcpy(saved, arguments, sizeof(saved));
        std::memset(arguments, 0, sizeof(saved));
    }
    Era::v[997] = 0; // ERA sets v997 to the battle round before !?BG1; this is round 0
    Era::FireErmEvent(TRIGGER_BG1);
    if (arguments)
        std::memcpy(arguments, saved, sizeof(saved));
}

// 0x473DA7 "mov eax,[ebx+3Ch]; test eax,eax": the battle loop looks whether an action is already chosen for the
// acting stack; if not it asks the player (0x4746B0) or the AI (0x477810), otherwise it carries the action out.
// Every action passes here; a player's turn passes many times (once per message), so the turn is remembered.
// After an action !?BG1 has already run (it follows the action), so MVB_OnTurnStart comes after it.
int __stdcall HookBeforeTurnDecision(LoHook *, HookContext *c)
{
    if (inTurnEvent)
        return EXEC_DEFAULT;
    H3CombatManager *combat = reinterpret_cast<H3CombatManager *>(c->ebx);
    if (combat != H3CombatManager::Get() || Field<UINT8>(combat, cm::TACTICS) || Field<INT32>(combat, cm::FINISHED) ||
        !Field<INT32>(combat, cm::LOCAL_TURN))
        return EXEC_DEFAULT;
    const INT32 stackId = CurrentStackId(combat);
    if (stackId < 0 || (turnSerial == turnEventSerial && stackId == turnEventStack))
        return EXEC_DEFAULT;
    turnEventSerial = turnSerial;
    turnEventStack = stackId;
    const bool firstTurn = firstTurnPending;
    firstTurnPending = false;

    inTurnEvent = true;
    if (firstTurn && firstTurnBg1 && Field<INT32>(combat, cm::ACTION) == 0 && Era::FireErmEvent)
        FireFirstTurnBg1();
    const INT32 current = CurrentStackId(combat); // a script may have changed it with BG:N
    H3CombatCreature *stack = current >= 0 ? StackById(combat, current) : nullptr;
    if (stack)
    {
        INT32 args[5];
        args[0] = current;
        args[1] = Field<INT32>(combat, cm::ACTIVE_SIDE);
        args[2] = firstTurn ? 1 : 0;
        args[3] = INT32(THISCALL_2(BOOL8, fn::IS_AI_CONTROLLED, combat, stack) != 0);
        args[4] = Field<INT32>(combat, cm::ACTION);
        CallErmFunction("MVB_OnTurnStart", args, 5, nullptr);
    }
    turnEventStack = CurrentStackId(combat);
    inTurnEvent = false;
    return EXEC_DEFAULT; // the original instruction now reads the action a script may have set with BG:A
}

// ------------------------------------------------------------------------------------------------
// MVB_OnSpellResist: the real resist rolls of cast spells (the AI's estimates never get here)
// ------------------------------------------------------------------------------------------------
enum Source : UINT8
{
    FROM_ESI,
    FROM_EDI,
    FROM_EBX,
    FROM_ARG8,  // [ebp+8]
    FROM_ARGC,  // [ebp+0Ch]
    FROM_ARG10, // [ebp+10h]
    FROM_ARG14, // [ebp+14h]
    FROM_ARG18, // [ebp+18h]
    FROM_ARG1C, // [ebp+1Ch]
    FROM_CALLER_ARG10, // [caller's ebp + 10h]: the caster type of CastSpell 0x5A0140
    FROM_FIXED,
};

struct ResistSite
{
    UINT call; // "call RandomRange(1, 100)" right after the success chance was computed by 0x5A83A0
    Source chance, stack, spell;
    INT32 fixedSpell;
    Source caster;
    INT32 fixedCaster;
};

// Every site compares "roll <= chance" -> the spell takes effect (setle / jle / jg).
const ResistSite RESIST_SITES[] = {
    {0x5A0616, FROM_ESI, FROM_EDI, FROM_ARG8, 0, FROM_ARG10, 0},             // CastSpell, single target
    {0x5A1012, FROM_ESI, FROM_EDI, FROM_ARG8, 0, FROM_ARG10, 0},             // CastSpell, Death Ripple
    {0x5A120F, FROM_ESI, FROM_EDI, FROM_ARG8, 0, FROM_ARG10, 0},             // CastSpell, Destroy Undead
    {0x5A2100, FROM_EDI, FROM_ARG14, FROM_ARG8, 0, FROM_ARG10, 0},           // CastSpell, mass spells
    {0x5A4D80, FROM_EBX, FROM_EDI, FROM_ESI, 0, FROM_CALLER_ARG10, 0},       // 0x5A4C80, area spells
    {0x5A4F5A, FROM_EDI, FROM_ESI, FROM_FIXED, 26, FROM_CALLER_ARG10, 0},    // 0x5A4ED0, Armageddon
    {0x5A659E, FROM_ESI, FROM_EDI, FROM_FIXED, 19, FROM_FIXED, -1},          // 0x5A6500, Chain Lightning
    {0x5A6A5C, FROM_EBX, FROM_ESI, FROM_ARGC, 0, FROM_ARG1C, 0},             // 0x5A69E0, mass spell targets
    {0x5A8986, FROM_ESI, FROM_ARG10, FROM_ARG8, 0, FROM_ARG18, 0},           // 0x5A8950, spells of creature hits
};
constexpr INT32 RESIST_SITE_COUNT = INT32(sizeof(RESIST_SITES) / sizeof(RESIST_SITES[0]));
bool inResistEvent = false;

enum ResistMode : UINT8
{
    RESIST_OFF,          // site not hooked
    RESIST_PLAIN,        // the call is the game's own RandomRange(1, 100)
    RESIST_WOG_NO_MAGIC, // WoG pointed the call at its NoMagic: same roll, but types 151 and 155 always roll 100
};
UINT8 resistMode[RESIST_SITE_COUNT] = {};

// WoG's NoMagic (Monsters.cpp) at 0x5A6A5C: "cmp eax,97h ... cmp eax,9Bh ... mov eax,50C7C0h; call eax ... mov eax,64h".
// Recognised by those instructions, whatever prologue the compiler gave it.
bool IsWogNoMagic(UINT function)
{
    if (!function)
        return false;
    const UINT8 *code = reinterpret_cast<const UINT8 *>(function);
    const UINT8 cmp151[] = {0x3D, 0x97, 0x00, 0x00, 0x00};
    const UINT8 cmp155[] = {0x3D, 0x9B, 0x00, 0x00, 0x00};
    const UINT8 random[] = {0xB8, 0xC0, 0xC7, 0x50, 0x00};
    const UINT8 hundred[] = {0xB8, 0x64, 0x00, 0x00, 0x00};
    bool has151 = false, has155 = false, hasRandom = false, hasHundred = false;
    for (INT32 i = 0; i < 64; ++i)
    {
        has151 = has151 || memcmp(code + i, cmp151, 5) == 0;
        has155 = has155 || memcmp(code + i, cmp155, 5) == 0;
        hasRandom = hasRandom || memcmp(code + i, random, 5) == 0;
        hasHundred = hasHundred || memcmp(code + i, hundred, 5) == 0;
        if (code[i] == 0xC3) // ret: end of the function
            break;
    }
    return has151 && has155 && hasRandom && hasHundred;
}

INT32 Read(const HookContext *c, Source source, INT32 fixed)
{
    switch (source)
    {
    case FROM_ESI: return c->esi;
    case FROM_EDI: return c->edi;
    case FROM_EBX: return c->ebx;
    case FROM_ARG8: return Field<INT32>(reinterpret_cast<void *>(c->ebp), 0x8);
    case FROM_ARGC: return Field<INT32>(reinterpret_cast<void *>(c->ebp), 0xC);
    case FROM_ARG10: return Field<INT32>(reinterpret_cast<void *>(c->ebp), 0x10);
    case FROM_ARG14: return Field<INT32>(reinterpret_cast<void *>(c->ebp), 0x14);
    case FROM_ARG18: return Field<INT32>(reinterpret_cast<void *>(c->ebp), 0x18);
    case FROM_ARG1C: return Field<INT32>(reinterpret_cast<void *>(c->ebp), 0x1C);
    case FROM_CALLER_ARG10:
    {
        const UINT callerEbp = Field<UINT>(reinterpret_cast<void *>(c->ebp), 0);
        return callerEbp ? Field<INT32>(reinterpret_cast<void *>(callerEbp), 0x10) : -1;
    }
    default: return fixed;
    }
}

int __stdcall HookResistRoll(LoHook *hook, HookContext *c)
{
    const UINT address = hook->GetAddress();
    INT32 siteIndex = -1;
    for (INT32 i = 0; i < RESIST_SITE_COUNT && siteIndex < 0; ++i)
        if (RESIST_SITES[i].call == address)
            siteIndex = i;
    const H3CombatCreature *target =
        siteIndex >= 0 ? reinterpret_cast<const H3CombatCreature *>(Read(c, RESIST_SITES[siteIndex].stack, 0)) : nullptr;
    // The call this hook replaces: one roll, as before. ERA tells its rolls apart in network battles by the
    // calling address and a number (the stack, 0x50C7C0 hook); the plugin's own calls use the stack and the site.
    INT32 roll = BattleRandom(1, 100, RandomParam(target ? StackId(target) : 0, RANDOM_RESIST + siteIndex));
    for (INT32 i = siteIndex; i >= 0 && i < RESIST_SITE_COUNT; i = RESIST_SITE_COUNT) // the one site, if found
    {
        const ResistSite &site = RESIST_SITES[i];
        const H3CombatCreature *stack = target;
        if (resistMode[i] == RESIST_WOG_NO_MAGIC && stack)
        {
            const INT32 type = Field<INT32>(stack, st::TYPE);
            if (type == 151 || type == 155)
                roll = 100; // what WoG's NoMagic does (the roll above still happened, as in NoMagic)
        }
        if (inResistEvent)
            break;
        const INT32 chance = Read(c, site.chance, 0); // % to take effect
        const bool resisted = roll > chance;
        H3CombatManager *combat = H3CombatManager::Get();
        INT32 args[8];
        args[0] = Read(c, site.spell, site.fixedSpell);
        args[1] = stack ? StackId(stack) : -1;
        args[2] = resisted ? 1 : 0;
        args[3] = Clamp(100 - chance, 0, 100);
        args[4] = roll;
        args[5] = Read(c, site.caster, site.fixedCaster);
        args[6] = i + 1;
        args[7] = combat ? Field<INT32>(combat, cm::ACTIVE_SIDE) : -1;
        INT32 results[16];
        inResistEvent = true;
        const bool called = CallErmFunction("MVB_OnSpellResist", args, 8, results);
        inResistEvent = false;
        if (called && (results[2] != 0) != resisted)
            roll = results[2] ? INT_MAX : INT_MIN; // forces the comparison either way, whatever the chance
        break;
    }
    c->eax = roll;
    c->return_address = address + 5;
    return NO_EXEC_DEFAULT;
}

// ------------------------------------------------------------------------------------------------
// Siege walls
// ------------------------------------------------------------------------------------------------
const UINT8 *CatapultTable() // {INT16 hex, INT16 ?, INT16 x, INT16 y, INT32 fort element} x 8 (0x63BE60)
{
    if (!CodeMatches(0x46558C, "8B B7"))
        return reinterpret_cast<const UINT8 *>(0x63BE60);
    return reinterpret_cast<const UINT8 *>(DwordAt(0x46558E) - 8); // operand of "mov esi,[edi+table.element]"
}

// !!FU(MVB_SiegeDamage):P(target)/(damage)/(redraw: 0/1 = yes, 2 = no)/?(hp left);
//   target = catapult target 0..7: 0 upper tower, 1 upper wall, 2 upper middle wall, 3 gate,
//   4 lower middle wall, 5 lower wall, 6 lower tower, 7 keep
void __stdcall OnSiegeDamage(Era::TEvent *)
{
    H3CombatManager *combat = Combat();
    const INT32 target = Era::x[1];
    Era::x[4] = -1;
    if (!combat || !Field<INT32>(combat, cm::SIEGE) || target < 0 || target > 7)
        return;
    const INT32 element = *reinterpret_cast<const INT32 *>(CatapultTable() + target * 12 + 8);
    if (element < 0 || element >= 18)
        return;
    INT32 &hp = Field<INT32>(combat, cm::WALL_HP + element * 4);
    if (hp > 0 && Era::x[2] > 0)
    {
        // 0x465570 is what catapult shots and Earthquake call: lowers the hit points and, at 0, opens the wall
        // hex, the gate, or kills the arrow tower.
        THISCALL_3(void, fn::DAMAGE_WALL, combat, target, Era::x[2]);
        if (Era::x[3] != 2 && CanAnimate(combat))
            Redraw(combat, 1, 1, 0, 0, 1, 0);
    }
    Era::x[4] = hp;
}

// !!FU(MVB_GetSiegeWall):P(target)/?(hp)/?(standing 0/1)/?(fort element)/?(hex);
void __stdcall OnGetSiegeWall(Era::TEvent *)
{
    H3CombatManager *combat = Combat();
    const INT32 target = Era::x[1];
    Era::x[2] = -1;
    Era::x[3] = 0;
    Era::x[4] = -1;
    Era::x[5] = -1;
    if (!combat || target < 0 || target > 7)
        return;
    const UINT8 *entry = CatapultTable() + target * 12;
    const INT32 element = *reinterpret_cast<const INT32 *>(entry + 8);
    Era::x[4] = element;
    Era::x[5] = *reinterpret_cast<const INT16 *>(entry);
    if (!Field<INT32>(combat, cm::SIEGE) || element < 0 || element >= 18)
        return;
    Era::x[2] = Field<INT32>(combat, cm::WALL_HP + element * 4);
    Era::x[3] = Field<INT32>(combat, cm::WALL_ALIVE + element * 4) ? 1 : 0;
}

// !!FU(MVB_Debug):P?(version)/?(active hooks)/?(resist sites)/?(first-turn BG1 on, 0 by default)/?(combat window x)/?(y)/
//                   ?(luck/morale checks that met changed game code: 1 melee luck, 2 shot luck, 4 good, 8 bad morale)/
//                   ?(spell damage sites, 11; 0 before the first battle);
void __stdcall OnDebug(Era::TEvent *)
{
    Era::x[1] = PLUGIN_VERSION;
    Era::x[2] = INT32(hookBits);
    Era::x[3] = resistSites;
    Era::x[4] = firstTurnBg1 ? 1 : 0;
    INT32 originX = 0, originY = 0; // where the combat window is on the screen (0/0 without HD mod or before battle)
    H3CombatManager *combat = H3CombatManager::Get();
    if (combat && Field<void *>(combat, cm::DLG))
        BattleOrigin(combat, originX, originY);
    Era::x[5] = originX;
    Era::x[6] = originY;
    Era::x[7] = INT32(RollFallbacks());
    Era::x[8] = spellDamageSites;
}

void NewBattleTurns()
{
    firstTurnPending = true;
    turnEventStack = -1;
}

void __stdcall OnBattleStart(Era::TEvent *)
{
    ResetAnimationQueues();
    NewBattleTurns();
    ResetTriggerStats();
}

// Also fired when a battle is started again without OnBeforeBattleUniversal (the BattleReplay plugin).
void __stdcall OnBattlefieldVisible(Era::TEvent *)
{
    NewBattleTurns();
}

void __stdcall OnBattleEnd(Era::TEvent *)
{
    ResetAnimationQueues();
    firstTurnPending = false;
}
} // namespace

void ResetBattleState()
{
    ResetAnimationQueues();
    firstTurnPending = false;
    turnEventStack = -1;
    ResetExtraBattle();
    ResetAiBattle();
}

void ResetGameState()
{
    ResetBattleState();
    ResetExtraGame();
    ResetAiGame();
    ResetAnimationGame();
    ResetSpellDamageGame();
    ResetAreaShotGame();
}

void RegisterRules()
{
    Era::RegisterHandler(OnFirstTurnBg1, "MVB_FirstTurnBG1");
    Era::RegisterHandler(OnSiegeDamage, "MVB_SiegeDamage");
    Era::RegisterHandler(OnGetSiegeWall, "MVB_GetSiegeWall");
    Era::RegisterHandler(OnDebug, "MVB_Debug");
    Era::RegisterHandler(OnTriggerInfo, "MVB_TriggerInfo");
    // ERA calls plugin handlers of an event before the ERM code of it, so per-battle settings made in
    // !?FU(OnBeforeBattleUniversal) by scripts survive this reset.
    Era::RegisterHandler(OnBattleStart, "OnBeforeBattleUniversal");
    Era::RegisterHandler(OnBattlefieldVisible, "OnBattlefieldVisible");
    Era::RegisterHandler(OnBattleEnd, "OnAfterBattleUniversal");
}

void InstallRuleHooks(PatcherInstance *pi)
{
    // Each hook only goes in when the bytes are still the original ones (or a jump another patcher_x86 hook put
    // there, which patcher_x86 chains).
    const auto spliceable = [](UINT address, const char *original) {
        return CodeMatches(address, original) || ByteAt(address) == 0xE9;
    };

    if (spliceable(0x4786B0, "55 8B EC 6A FF") && pi->WriteHiHook(0x4786B0, SPLICE_, THISCALL_, HookDoAction))
        hookBits |= HOOK_ACTION_START;

    if (CodeMatches(0x473DA7, "8B 43 3C 85 C0") && pi->WriteLoHook(0x473DA7, HookBeforeTurnDecision))
        hookBits |= HOOK_FIRST_TURN;

    // A site is only taken over when its call still goes to RandomRange, or to WoG's NoMagic (emulated in the hook);
    // a call another mod redirected elsewhere is left alone.
    for (INT32 i = 0; i < RESIST_SITE_COUNT; ++i)
    {
        const UINT call = RESIST_SITES[i].call;
        ResistMode mode = RESIST_OFF;
        if (IsCallTo(call, fn::RANDOM_RANGE))
            mode = RESIST_PLAIN;
        else if (IsWogNoMagic(CallTarget(call)))
            mode = RESIST_WOG_NO_MAGIC;
        if (mode == RESIST_OFF)
            continue;
        resistMode[i] = mode; // set before the hook can run
        if (pi->WriteLoHook(call, HookResistRoll))
            ++resistSites;
        else
            resistMode[i] = RESIST_OFF;
    }
    if (resistSites)
        hookBits |= HOOK_RESIST;

    // The spell animation position type is read through this instruction (WoG moves the table).
    if (CodeMatches(0x43E500, "8B 04 85"))
        hookBits |= HOOK_MAGIC_TYPE;
}
} // namespace mvb
