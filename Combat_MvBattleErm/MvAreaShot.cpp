// Area shots (the Magogs' fireball, the Liches' death cloud, the "physical" area shots of other plugins):
//   - the trigger MV_OnAfterAreaShoot, right after such a shot (WoG's own after-shot functions never come there);
//   - how much of an area shot's damage a stack or a creature type takes, apart for the aimed hex and the hexes
//     around it.
//
// How the game shoots (homm3-decomp src/army.cpp, army::rangeAttack(target), 100% matched to the retail code; army.obj
// is 0x2E0 lower in ERA's executable, spells.obj 0x310 higher): missile, one shot less, then by the creature type
//   Magog:  explosion, clearEffects(), then the six hexes around the aimed one and the aimed one last: every stack
//           found there once is damaged. NOTHING is asked about fire immunity: in the original game a fireball shot
//           hurts Efreet, Phoenixes and Fire Elementals as everyone else.
//   Lich:   the same with the death cloud, but around the aimed hex creatures without the "living" flag (0x10) are
//           left out; on the aimed hex they are hit.
//   others: one target.
// Fire-immune creatures being spared around the aimed hex is the rule of HotA; Combat_MVStackActions adds it with its
// hook at 0x43F8E7 (creature flag 0x4000 "immune to fire spells").
//
// clearEffects() empties combat->effected[side][index], the list of stacks this shot has already dealt with. The plugin
// takes that call over in both loops, so it knows the kind of the shot, and right after the call it
//   - marks stacks that take 0 % as already dealt with: the loop passes them by (no damage, no "getting hit"
//     animation, Blind and Stone stay, as for a Phoenix around the aimed hex now);
//   - for stacks with a setting above 0 % that the rules above would leave out, changes that one creature flag until
//     the loop has reached them (it is put back before their damage is worked out, at the latest when the shot ends).
// Percentages are put into the last multiplier of the damage (MvExtras.cpp), so OnStackToStackDamage sees them.
#include "MvCore.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <tlhelp32.h>
#include <vector>

namespace mvb
{
namespace
{
constexpr UINT RANGE_ATTACK = 0x43F620;      // army::rangeAttack(target), thiscall: one shot
constexpr UINT RANGE_ATTACK_SIZE = 0x7F9;
constexpr UINT DEATH_CLOUD_BRANCH = 0x43FB27; // between the two loops
constexpr UINT FIRE_RULE = 0x43F8E7;          // in the fireball loop: Combat_MVStackActions spares fire-immune stacks
constexpr UINT CLEAR_EFFECTS = 0x5A69C0;      // combatManager::clearEffects()
constexpr UINT CLEAR_EFFECTS_SIZE = 0x14;
constexpr UINT EFFECTED = 0x547C;             // combat: BOOL8[2][20]
constexpr INT32 EFFECTED_PER_SIDE = 20;
constexpr INT32 SHOT_EFFECT = -0x14;          // [ebp-14h]: the Fireball spell's animation number in the first loop.
                                              // -1 = a physical shot (other plugins put it there), but also a fireball
                                              // in a game whose Fireball spell has no animation of its own
constexpr UINT AREA_ATTACK_VALUE = 0x41EF20;  // fastcall (shooter, hex, own side, params): the AI's value of a shot there
constexpr UINT CHOOSE_SHOOTER_TARGET = 0x41ED00; // calls it
constexpr UINT CHOOSE_SHOOTER_TARGET_SIZE = 0x220;
constexpr UINT LIVING = 0x10;
constexpr UINT FIRE_IMMUNE = 0x4000;
constexpr UINT AREA_SHOOTER = 0x100000;
constexpr INT32 MAX_PERCENT = 10000;
constexpr INT32 MAX_CREATURE_TYPES = 4096;
const char *const TRIGGER = "MV_OnAfterAreaShoot";

enum Kind : INT32
{
    KIND_NONE = -1,
    KIND_FIRE = 0,
    KIND_DEATH = 1,
    KIND_OTHER = 2,
    KINDS = 3
};
enum Part : INT32
{
    PART_CENTRE = 0,
    PART_RING = 1,
    PARTS = 2
};

// ------------------------------------------------------------------------------------------------
// Settings
// ------------------------------------------------------------------------------------------------
struct Percents // -1 = not set
{
    INT32 value[KINDS][PARTS];
    Percents()
    {
        for (INT32 kind = 0; kind < KINDS; ++kind)
            for (INT32 part = 0; part < PARTS; ++part)
                value[kind][part] = -1;
    }
    bool Empty() const
    {
        for (INT32 kind = 0; kind < KINDS; ++kind)
            for (INT32 part = 0; part < PARTS; ++part)
                if (value[kind][part] >= 0)
                    return false;
        return true;
    }
};
Percents stackPercents[STACK_IDS];
std::map<INT32, Percents> typePercents;
bool settingsInUse = false;

void UpdateInUse()
{
    settingsInUse = !typePercents.empty();
    for (const Percents &p : stackPercents)
        settingsInUse = settingsInUse || !p.Empty();
}

// The stack's own setting, else its creature type's, else -1.
INT32 SettingFor(const H3CombatCreature *stack, INT32 kind, INT32 part)
{
    if (!settingsInUse || !stack || kind < 0 || kind >= KINDS)
        return -1;
    const INT32 id = StackId(stack);
    if (id >= 0 && id < STACK_IDS && stackPercents[id].value[kind][part] >= 0)
        return stackPercents[id].value[kind][part];
    const auto found = typePercents.find(Field<INT32>(stack, st::TYPE));
    return found == typePercents.end() ? -1 : found->second.value[kind][part];
}

bool StandsOn(const H3CombatCreature *stack, INT32 hex)
{
    if (Field<INT32>(stack, st::POSITION) == hex)
        return true;
    return (Field<UINT>(stack, st::FLAGS) & flag::DOUBLE_WIDE) && SecondHex(stack) == hex;
}

INT32 PartOf(const H3CombatCreature *stack, INT32 hex)
{
    return StandsOn(stack, hex) ? PART_CENTRE : PART_RING;
}

// Whether the rules without any setting let this kind of shot hurt the stack.
bool HitByRule(const H3CombatCreature *stack, INT32 kind, INT32 part)
{
    const UINT flags = Field<UINT>(stack, st::FLAGS);
    if (part == PART_CENTRE)
        return true;
    if (kind == KIND_FIRE) // the original game has no such rule; a hook there is Combat_MVStackActions'
        return !(flags & FIRE_IMMUNE) || ByteAt(FIRE_RULE) != 0xE9;
    if (kind == KIND_DEATH)
        return (flags & LIVING) != 0;
    return true;
}

// ------------------------------------------------------------------------------------------------
// Creature flags changed for the time the game (or the AI) decides who is hit
// ------------------------------------------------------------------------------------------------
struct FlagChange
{
    H3CombatCreature *stack;
    UINT mask;
    UINT old;
};

void PutBack(FlagChange &change)
{
    UINT &flags = Field<UINT>(change.stack, st::FLAGS);
    flags = (flags & ~change.mask) | change.old;
    change.mask = 0; // once
    change.old = 0;
}

void MakeHit(std::vector<FlagChange> &changes, H3CombatCreature *stack, INT32 kind, bool hit)
{
    const UINT mask = kind == KIND_FIRE ? FIRE_IMMUNE : kind == KIND_DEATH ? LIVING : 0;
    if (!mask)
        return;
    UINT &flags = Field<UINT>(stack, st::FLAGS);
    const UINT wanted = (kind == KIND_DEATH) == hit ? mask : 0;
    if ((flags & mask) == wanted)
        return;
    changes.push_back(FlagChange{stack, mask, flags & mask});
    flags = (flags & ~mask) | wanted;
}

template <typename Call> void ForEachLiveStack(H3CombatManager *combat, Call call)
{
    for (INT32 id = 0; id < STACK_IDS; ++id)
        if (H3CombatCreature *stack = LiveStack(combat, id))
            call(stack, id);
}

// ------------------------------------------------------------------------------------------------
// The shot being fired
// ------------------------------------------------------------------------------------------------
struct Hit
{
    INT32 stack = -1;
    INT32 part = PART_CENTRE;
    INT32 damage = 0; // as the game worked it out (can be more than the stack had left)
    INT32 killed = 0;
    INT32 lost = 0; // hit points really lost
    INT32 countBefore = 0;
    INT64 hitPointsBefore = 0;
};

struct Shot
{
    H3CombatCreature *shooter = nullptr;
    INT32 target = -1; // aimed stack
    INT32 hex = -1;    // aimed hex
    INT32 kind = KIND_NONE;
    std::vector<Hit> hits;
    std::vector<FlagChange> flags;
    std::vector<INT32> spared; // stacks marked as dealt with (0 %)
};
std::vector<Shot> shots; // the last one is going on (a script may make another stack shoot inside a shot)
Shot lastShot;           // for MVB_GetAreaShotHit

struct AiShot
{
    const H3CombatCreature *shooter = nullptr;
    INT32 hex = -1;
    INT32 kind = KIND_NONE;
};
AiShot aiShot; // the shot the AI is weighing

UINT clearCalls[2] = {0, 0};   // fireball (and physical) loop, death cloud loop
UINT clearTargets[2] = {0, 0}; // what they call

INT64 HitPoints(const H3CombatCreature *stack)
{
    const INT32 count = Field<INT32>(stack, st::COUNT);
    return count <= 0 ? 0
                      : INT64(count) * Field<INT32>(stack, st::HIT_POINTS) - Field<INT32>(stack, st::HEALTH_LOST);
}

void PrepareHits(H3CombatManager *combat, Shot &shot)
{
    if (!settingsInUse || !combat)
        return;
    ForEachLiveStack(combat, [combat, &shot](H3CombatCreature *stack, INT32 id) {
        const INT32 part = PartOf(stack, shot.hex);
        const INT32 percent = SettingFor(stack, shot.kind, part);
        if (percent < 0)
            return;
        const INT32 index = id % SIDE_STACKS;
        if (percent == 0 && index < EFFECTED_PER_SIDE)
        {
            Field<UINT8>(combat, EFFECTED + (id / SIDE_STACKS) * EFFECTED_PER_SIDE + index) = 1;
            shot.spared.push_back(id);
        }
        else if (part == PART_RING)
            MakeHit(shot.flags, stack, shot.kind, percent > 0);
    });
}

void EndShot(Shot &shot)
{
    H3CombatManager *combat = H3CombatManager::Get();
    for (FlagChange &change : shot.flags)
        PutBack(change);
    if (combat)
        for (const INT32 id : shot.spared)
            Field<UINT8>(combat, EFFECTED + (id / SIDE_STACKS) * EFFECTED_PER_SIDE + id % SIDE_STACKS) = 0;
    if (shot.kind == KIND_NONE)
        return; // a shot at one target
    INT32 damage = 0, killed = 0;
    for (Hit &hit : shot.hits)
    {
        if (const H3CombatCreature *stack = StackById(combat, hit.stack))
        {
            hit.killed = (std::max)(0, hit.countBefore - (std::max)(0, Field<INT32>(stack, st::COUNT)));
            hit.lost = INT32((std::max)(INT64(0), hit.hitPointsBefore - HitPoints(stack)));
        }
        damage += hit.damage;
        killed += hit.killed;
    }
    const INT32 args[7] = {StackId(shot.shooter), shot.target, shot.hex, shot.kind, INT32(shot.hits.size()), damage,
                           killed};
    lastShot = shot;
    CallErmFunction(TRIGGER, args, 7, nullptr);
}

INT32 __stdcall HookRangeAttack(HiHook *hook, H3CombatCreature *shooter, H3CombatCreature *target)
{
    MVB_FIRST_CALL("HookRangeAttack");
    Shot shot;
    shot.shooter = shooter;
    shot.target = target ? StackId(target) : -1;
    shot.hex = shooter ? Field<INT32>(shooter, st::DESTINATION) : -1; // the loops take the same field
    shots.push_back(shot);
    const INT32 result = THISCALL_2(INT32, hook->GetDefaultFunc(), shooter, target);
    if (shots.empty())
        return result;
    Shot done = shots.back();
    shots.pop_back();
    EndShot(done);
    return result;
}

// ------------------------------------------------------------------------------------------------
// The kind of a shot
// ------------------------------------------------------------------------------------------------
typedef INT32(__stdcall *QueryStackFn)(INT32 stackId, INT32 what);

// Combat_MvStackAbility's export, whatever its file is called.
QueryStackFn AbilityQuery()
{
    static QueryStackFn query = nullptr;
    static bool searched = false;
    if (searched)
        return query;
    searched = true;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snapshot == INVALID_HANDLE_VALUE)
        return nullptr;
    MODULEENTRY32 entry = {};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Module32First(snapshot, &entry); more && !query; more = Module32Next(snapshot, &entry))
        query = reinterpret_cast<QueryStackFn>(GetProcAddress(entry.hModule, "MSA_QueryStack"));
    CloseHandle(snapshot);
    return query;
}

// What this stack's next shot will be, in the order the shot itself is decided: Combat_MvStackAbility's setting,
// Combat_MVStackActions' table (the Typhon editor's "Advanced shooting"), the game's creature types.
INT32 ShotKind(const H3CombatCreature *shooter)
{
    if (const QueryStackFn query = AbilityQuery())
    {
        const INT32 setting = query(StackId(shooter), 2); // -1 not set, 0 one target, 1 fire, 2 death cloud, 3 physical
        if (setting >= 0 && setting <= 3)
            return setting - 1;
    }
    const INT32 type = Field<INT32>(shooter, st::TYPE);
    if ((Field<UINT>(shooter, st::FLAGS) & AREA_SHOOTER) && Era::GetAssocVarIntValue)
    {
        char name[48];
        sprintf_s(name, "js_aimedShotType_%d", type);
        const INT32 setting = Era::GetAssocVarIntValue(name);
        if (setting >= 1 && setting <= 3)
            return setting - 1;
    }
    return type == 45 ? KIND_FIRE : type == 64 || type == 65 || type == 196 ? KIND_DEATH : KIND_NONE;
}

// The kind of an area shot that is in one of the two loops. site 1 = the death cloud's own loop; site 0 = the loop of
// the fireball, which physical area shots share. Those arrive with -1 in place of the animation number, but the number
// itself is read from the Fireball spell, and it is -1 as well when the mod took that animation away. So -1 proves
// nothing: then the settings the shot was decided by are asked, and only a shot set to "physical" is one.
INT32 KindInLoop(const H3CombatCreature *shooter, INT32 site, INT32 effect)
{
    if (site == 1)
        return KIND_DEATH;
    if (effect != -1)
        return KIND_FIRE;
    return shooter && ShotKind(shooter) == KIND_OTHER ? KIND_OTHER : KIND_FIRE;
}

// One line in the log file for every new combination, so a wrong kind can be traced.
void LogKind(const H3CombatCreature *shooter, INT32 site, INT32 effect, INT32 kind)
{
    static std::map<INT32, INT32> seen; // creature type -> kind
    const INT32 type = shooter ? Field<INT32>(shooter, st::TYPE) : -1;
    const auto found = seen.find(type);
    if (found != seen.end() && found->second == kind)
        return;
    seen[type] = kind;
    if (site == 1)
        Log("area shot: creature %d, death cloud loop -> kind %d", type, kind);
    else
        Log("area shot: creature %d, fireball loop, animation number %d, set to %d (0 fire, 1 death, 2 other, -1 none) "
            "-> kind %d",
            type, effect, shooter ? ShotKind(shooter) : -1, kind);
}

// At "call clearEffects" before either loop: ecx = combat, ebp = the shot function's frame.
int __stdcall HookClearEffects(LoHook *hook, HookContext *c)
{
    MVB_FIRST_CALL("HookClearEffects");
    const UINT call = hook->GetAddress();
    const INT32 site = call == clearCalls[0] ? 0 : 1;
    H3CombatManager *combat = reinterpret_cast<H3CombatManager *>(c->ecx);
    THISCALL_1(void, clearTargets[site], combat);
    if (!shots.empty())
    {
        Shot &shot = shots.back();
        const INT32 effect = site == 0 ? *reinterpret_cast<INT32 *>(c->ebp + SHOT_EFFECT) : 0;
        shot.kind = KindInLoop(shot.shooter, site, effect);
        LogKind(shot.shooter, site, effect, shot.kind);
        PrepareHits(combat, shot);
    }
    c->return_address = call + 5;
    return NO_EXEC_DEFAULT;
}

// ------------------------------------------------------------------------------------------------
// Estimates (cursor hint, AI)
// ------------------------------------------------------------------------------------------------
bool HasSetting(const H3CombatCreature *stack)
{
    for (INT32 kind = 0; kind < KINDS; ++kind)
        for (INT32 part = 0; part < PARTS; ++part)
            if (SettingFor(stack, kind, part) >= 0)
                return true;
    return false;
}

INT32 __stdcall HookAreaAttackValue(HiHook *hook, H3CombatCreature *shooter, INT32 hex, INT32 side, void *params)
{
    MVB_FIRST_CALL("HookAreaAttackValue");
    const UINT original = hook->GetDefaultFunc();
    const INT32 kind = settingsInUse && shooter ? ShotKind(shooter) : INT32(KIND_NONE);
    if (kind == KIND_NONE)
        return FASTCALL_4(INT32, original, shooter, hex, side, params);
    const AiShot outer = aiShot;
    aiShot.shooter = shooter;
    aiShot.hex = hex;
    aiShot.kind = kind;
    std::vector<FlagChange> changes;
    ForEachLiveStack(H3CombatManager::Get(), [&changes, hex, kind](H3CombatCreature *stack, INT32) {
        const INT32 percent = SettingFor(stack, kind, PART_RING);
        if (percent >= 0 && PartOf(stack, hex) == PART_RING)
            MakeHit(changes, stack, kind, percent > 0);
    });
    const INT32 value = FASTCALL_4(INT32, original, shooter, hex, side, params);
    for (FlagChange &change : changes)
        PutBack(change);
    aiShot = outer;
    return value;
}

// ------------------------------------------------------------------------------------------------
// ERM functions
// ------------------------------------------------------------------------------------------------
INT32 Clamp(INT32 value, INT32 low, INT32 high)
{
    return value < low ? low : value > high ? high : value;
}

// x2 kind, x3 where (-1 = take the setting away, 0 = like every other unit, 1 the aimed hex, 2 the hexes around it,
// 3 both), x4 percent of the damage (100 = unchanged, 0 = none, 200 = double; below 0 = take the setting away)
bool Change(const char *function, Percents &percents)
{
    const INT32 kind = Era::x[2];
    const INT32 where = Era::x[3];
    if (kind < 0 || kind >= KINDS)
    {
        ShowError(function, "x2 must be 0 (fireball), 1 (death cloud) or 2 (other)");
        return false;
    }
    if (where < -1 || where > 3)
    {
        ShowError(function, "x3 must be -1, 0, 1, 2 or 3");
        return false;
    }
    const INT32 percent = where == -1  ? -1
                          : where == 0 ? 100
                                       : (Era::x[4] < 0 ? -1 : Clamp(Era::x[4], 0, MAX_PERCENT));
    if (where != 2)
        percents.value[kind][PART_CENTRE] = percent;
    if (where != 1)
        percents.value[kind][PART_RING] = percent;
    return true;
}

// !!FU(MVB_SetStackAreaShotDamage):P(stack)/(kind)/(where)/(percent);   for the battle, before the unit's setting
void __stdcall OnSetStack(Era::TEvent *)
{
    const INT32 id = Era::x[1];
    if (id < 0 || id >= STACK_IDS)
    {
        ShowError("MVB_SetStackAreaShotDamage", "x1 must be a stack, 0..41");
        return;
    }
    Change("MVB_SetStackAreaShotDamage", stackPercents[id]);
    UpdateInUse();
}

// !!FU(MVB_SetUnitAreaShotDamage):P(creature type)/(kind)/(where)/(percent);   until the game is left
void __stdcall OnSetUnit(Era::TEvent *)
{
    const INT32 type = Era::x[1];
    if (type < 0 || type >= MAX_CREATURE_TYPES)
    {
        ShowError("MVB_SetUnitAreaShotDamage", "x1 must be a creature type");
        return;
    }
    Percents &percents = typePercents[type];
    Change("MVB_SetUnitAreaShotDamage", percents);
    if (percents.Empty())
        typePercents.erase(type);
    UpdateInUse();
}

// !!FU(MVB_GetStackAreaShotDamage):P(stack)/(kind)/?(percent on the aimed hex)/?(percent around it)/
//                                   ?(the stack's own setting on the aimed hex, -1 none)/?(around it);
//   x3, x4 = what the stack takes now, all rules counted: 0 for a Phoenix around the aimed hex when
//   Combat_MVStackActions spares it. -1 = no such stack.
void __stdcall OnGetStack(Era::TEvent *)
{
    const INT32 id = Era::x[1];
    const INT32 kind = Era::x[2];
    const bool known = id >= 0 && id < STACK_IDS && kind >= 0 && kind < KINDS;
    const H3CombatCreature *stack = known ? LiveStack(Combat(), id) : nullptr;
    for (INT32 part = 0; part < PARTS; ++part)
    {
        INT32 now = -1;
        if (stack)
        {
            now = SettingFor(stack, kind, part);
            if (now < 0)
                now = HitByRule(stack, kind, part) ? 100 : 0;
        }
        Era::x[3 + part] = now;
        Era::x[5 + part] = known ? stackPercents[id].value[kind][part] : -1;
    }
}

// !!FU(MVB_GetUnitAreaShotDamage):P(creature type)/(kind)/?(setting on the aimed hex, -1 none)/?(around it);
void __stdcall OnGetUnit(Era::TEvent *)
{
    const INT32 kind = Era::x[2];
    const auto found = typePercents.find(Era::x[1]);
    const bool known = found != typePercents.end() && kind >= 0 && kind < KINDS;
    for (INT32 part = 0; part < PARTS; ++part)
        Era::x[3 + part] = known ? found->second.value[kind][part] : -1;
}

// !!FU(MVB_GetAreaShotHit):P(number 1..x5 of the trigger)/?(stack)/?(damage)/?(killed)/?(hit points lost)/
//                           ?(1 = on the aimed hex);   the last area shot of the battle; stack -1 = no such hit
void __stdcall OnGetHit(Era::TEvent *)
{
    const INT32 n = Era::x[1] - 1;
    const bool known = n >= 0 && n < INT32(lastShot.hits.size());
    const Hit hit = known ? lastShot.hits[n] : Hit();
    Era::x[2] = hit.stack;
    Era::x[3] = hit.damage;
    Era::x[4] = hit.killed;
    Era::x[5] = hit.lost;
    Era::x[6] = known && hit.part == PART_CENTRE ? 1 : 0;
}

void ResetBattle()
{
    for (Percents &p : stackPercents)
        p = Percents();
    shots.clear();
    lastShot = Shot();
    aiShot = AiShot();
    UpdateInUse();
}

void __stdcall OnBattleStart(Era::TEvent *)
{
    ResetBattle();
}

void __stdcall OnBattleEnd(Era::TEvent *)
{
    ResetBattle();
}

// ------------------------------------------------------------------------------------------------
// Checking the game's code
// ------------------------------------------------------------------------------------------------
// combatManager::clearEffects: where it is known to be, or a function of the game this small that has the offset of
// the list in it.
bool IsClearEffects(UINT target)
{
    if (target == CLEAR_EFFECTS)
        return true;
    if (target < 0x401000 || target >= 0x639000)
        return false;
    for (UINT at = target; at + 4 <= target + CLEAR_EFFECTS_SIZE; ++at)
        if (DwordAt(at) == EFFECTED)
            return true;
    return false;
}

bool FunctionStart(UINT address)
{
    return ByteAt(address) == 0x55 || ByteAt(address) == 0xE9; // push ebp, or another plugin's hook there first
}
} // namespace

// Called by the damage calculation (MvExtras.cpp) before the game works the damage out; returns the multiplier.
double AreaShotDamageBegin(H3CombatCreature *attacker, H3CombatCreature *defender, bool shot, bool estimate)
{
    if (!shot)
        return 1.0;
    INT32 percent = -1;
    if (!estimate)
    {
        if (shots.empty() || shots.back().kind == KIND_NONE || shots.back().shooter != attacker)
            return 1.0;
        Shot &now = shots.back();
        for (FlagChange &change : now.flags) // the loop has decided: scripts see the real flags
            if (change.stack == defender)
                PutBack(change);
        Hit hit;
        hit.stack = StackId(defender);
        hit.part = PartOf(defender, now.hex);
        hit.countBefore = Field<INT32>(defender, st::COUNT);
        hit.hitPointsBefore = HitPoints(defender);
        now.hits.push_back(hit);
        percent = SettingFor(defender, now.kind, hit.part);
    }
    else if (HasSetting(defender))
    {
        // The AI's search says which hex it weighs; the cursor hint is always about the stack under the mouse.
        if (aiShot.kind != KIND_NONE && aiShot.shooter == attacker)
            percent = SettingFor(defender, aiShot.kind, PartOf(defender, aiShot.hex));
        else
            percent = SettingFor(defender, ShotKind(attacker), PART_CENTRE);
    }
    if (percent < 0 || percent == 100)
        return 1.0;
    // The game cuts the damage off after the multiplication: 100 * 0.29 must not become 28.
    return percent / 100.0 * (1.0 + 1e-10);
}

void AreaShotDamageEnd(H3CombatCreature *attacker, H3CombatCreature *defender, bool shot, bool estimate, INT32 damage)
{
    if (!shot || estimate || shots.empty() || shots.back().shooter != attacker || shots.back().hits.empty())
        return;
    Hit &hit = shots.back().hits.back();
    if (hit.stack == StackId(defender))
        hit.damage = damage;
}

void RegisterAreaShot()
{
    Era::RegisterHandler(OnSetStack, "MVB_SetStackAreaShotDamage");
    Era::RegisterHandler(OnGetStack, "MVB_GetStackAreaShotDamage");
    Era::RegisterHandler(OnSetUnit, "MVB_SetUnitAreaShotDamage");
    Era::RegisterHandler(OnGetUnit, "MVB_GetUnitAreaShotDamage");
    Era::RegisterHandler(OnGetHit, "MVB_GetAreaShotHit");
    // Plugin handlers of an event run before the scripts' own, so settings made in !?FU(OnBeforeBattleUniversal)
    // survive this reset.
    Era::RegisterHandler(OnBattleStart, "OnBeforeBattleUniversal");
    Era::RegisterHandler(OnBattleEnd, "OnAfterBattleUniversal");
}

void ResetAreaShotGame()
{
    typePercents.clear();
    ResetBattle();
}

void InstallAreaShotHooks(PatcherInstance *pi)
{
    Log("Area shots (MV_OnAfterAreaShoot, MVB_SetStackAreaShotDamage, MVB_SetUnitAreaShotDamage):");
    if (HookSwitch("area_shot"))
    {
        // The two places of the shot function that call clearEffects, whatever else other mods changed in it.
        std::vector<UINT> calls;
        for (UINT at = RANGE_ATTACK; at + 5 <= RANGE_ATTACK + RANGE_ATTACK_SIZE; ++at)
            if (ByteAt(at) == 0xE8 && IsClearEffects(CallTarget(at)))
                calls.push_back(at);
        Log("  %-24s 0x%06X  %s%s", "shot function", RANGE_ATTACK, CodeBytes(RANGE_ATTACK, 10).c_str(),
            JumpsIn(RANGE_ATTACK, 10).c_str());
        for (const UINT at : calls)
            Log("  %-24s 0x%06X  %s%s", "area hits begin", at, CodeBytes(at, 10).c_str(), JumpsIn(at, 10).c_str());
        Log("  %-24s 0x%06X  %s%s", "fire immunity rule", FIRE_RULE, CodeBytes(FIRE_RULE, 10).c_str(),
            JumpsIn(FIRE_RULE, 10).c_str());
        if (FunctionStart(RANGE_ATTACK) && calls.size() == 2 && calls[0] < DEATH_CLOUD_BRANCH &&
            calls[1] > DEATH_CLOUD_BRANCH)
        {
            for (INT32 i = 0; i < 2; ++i) // set before the hooks can run
            {
                clearCalls[i] = calls[i];
                clearTargets[i] = CallTarget(calls[i]);
            }
            if (pi->WriteHiHook(RANGE_ATTACK, SPLICE_, THISCALL_, HookRangeAttack) &&
                pi->WriteLoHook(clearCalls[0], HookClearEffects) && pi->WriteLoHook(clearCalls[1], HookClearEffects))
            {
                WatchSite("shot function", RANGE_ATTACK);
                WatchSite("fireball hits", clearCalls[0]);
                WatchSite("death cloud hits", clearCalls[1]);
                hookBits |= HOOK_AREA_SHOT;
            }
        }
    }
    Log("  -> area_shot: %s%s", (hookBits & HOOK_AREA_SHOT) ? "on" : "OFF",
        (hookBits & HOOK_LUCK) ? "" : " (percentages: only 0 % works, the damage calculation is not hooked)");

    // The AI's choice of a hex for an area shot.
    if (HookSwitch("ai_area_shot"))
    {
        bool called = false;
        for (UINT at = CHOOSE_SHOOTER_TARGET; at + 5 <= CHOOSE_SHOOTER_TARGET + CHOOSE_SHOOTER_TARGET_SIZE; ++at)
            called = called || (ByteAt(at) == 0xE8 && CallTarget(at) == AREA_ATTACK_VALUE);
        Log("  %-24s 0x%06X  %s%s", "AI area shot value", AREA_ATTACK_VALUE, CodeBytes(AREA_ATTACK_VALUE, 10).c_str(),
            JumpsIn(AREA_ATTACK_VALUE, 10).c_str());
        if (called && FunctionStart(AREA_ATTACK_VALUE) &&
            pi->WriteHiHook(AREA_ATTACK_VALUE, SPLICE_, FASTCALL_, HookAreaAttackValue))
        {
            WatchSite("AI area shot value", AREA_ATTACK_VALUE);
            hookBits |= HOOK_AI_AREA_SHOT;
        }
    }
    Log("  -> ai_area_shot: %s", (hookBits & HOOK_AI_AREA_SHOT) ? "on" : "OFF");
}
} // namespace mvb
