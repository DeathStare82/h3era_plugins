// The combat AI's targets: how much the AI values a stack (MVB_SetAIValue) and stacks the AI attacks first
// (MVB_SetAITarget).
//
// The AI's code (homm3-decomp src/ai.cpp, src/ai_tactical.cpp, src/army.cpp: each function used here matches
// GOG Complete 4.0 byte for byte; in h3era.exe ai.obj sits 0x180 higher, ai_tactical.obj 0x3B0 lower and army.obj
// 0x2E0 lower than there, checked against addresses other plugins already hook: 0x41ED00, 0x41EF93, 0x421400,
// 0x422FC2, 0x4365D0, 0x436610, 0x442610, 0x4423B0, 0x443DB0, ...):
//
// What a stack is worth: army::get_unit_combat_value (0x442770)
//   = Fight Value of its creature type (creature table +0x3C, the "Fight Value" column of CRTRAITS; the "AI Value"
//     column is not used in battles) * sqrt(attack factor * defence factor), the factors being 1 + 5% per point of
//     attack (defence) above the lowest on the battlefield. A shooter that cannot shoot now counts half, a double
//     shot double, bless/curse by their damage, war machines and summoned stacks by the rest of their side.
// What a hit is worth: army::get_loss_combat_value (0x442CF0) = hit points lost / hit points of one creature * that
//   value. When the AI's side is worth less than half of the other side (and the difficulty is not the lowest), it
//   plays "kills only": every creature lost counts 1000, whatever its type.
// A shooter (0x41ED00) shoots the enemy stack with the highest
//   (its loss value - the shooter's) / turns that stack needs to attack someone (1..5; incapacitated / 10),
//   incapacitated stacks only when nothing else is left.
// A melee stack (0x421800) attacks, of the enemy stacks it can reach, the one it reaches in the fewest turns, then
//   the one with the highest (75..100% random) * (loss value of the target - loss value of the attacker by the
//   retaliation + what using up the retaliation gives to friends that attack it later + the value of the hex it
//   attacks from: enemy shooters it blocks, enemy attacks it can be hit by there, multi-head and breath hits), then
//   the most wounded, then the nearest hex.
//
// MVB_SetAIValue scales a stack's value in the first two and in the value of the whole stack (0x442B80), so in
// everything the AI weighs that stack by: being attacked, losing creatures to a retaliation, blocking it, and every
// hero or creature spell on it (damage spells price the loss value, the others the whole stack's value). Only the
// sums of the sides stay the game's: combatManager::get_total_combat_value (0x41EC40: retreat, "kills only", how far
// ahead to plan) and has_ranged_advantage (0x420C00: whether melee stacks hold back from the enemy's shooters).
// MVB_SetAITarget makes the AI choose among the priority stacks only, highest priority first: the plugin hides every
// other enemy stack from the AI's choice (the "immobilized" flag 0x200000 the choice skips, put back right after)
// and keeps the answer when it is an attack on such a stack. Otherwise the choice is made again as usual.
#include "MvCore.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace mvb
{
namespace
{
constexpr INT32 MAX_CREATURE_TYPES = 4096;
constexpr INT32 MAX_PERCENT = 10000;
constexpr INT32 MAX_PRIORITY = 100;
constexpr INT32 ARROW_TOWER = 149;

// army (H3CombatCreature) functions, thiscall
constexpr UINT UNIT_VALUE = 0x442770;        // (stack, lowest attack, lowest defence, BOOL8 ranged, excluded) -> double
constexpr UINT UNIT_VALUE_SIZE = 0x410;
constexpr UINT STACK_VALUE = 0x442B80;       // (stack, lowest attack, lowest defence) -> INT32: whole stack
constexpr UINT STACK_VALUE_SIZE = 0x169;
constexpr UINT LOSS_VALUE = 0x442CF0;        // (stack, lowest attack, lowest defence, BOOL8 ranged, hit points,
constexpr UINT LOSS_VALUE_SIZE = 0xA9;       //  BOOL8 kills only) -> INT32
constexpr UINT ATTACK_MODIFIER = 0x442270;   // (stack, enemy, BOOL8 ranged) -> INT32: attack above the base
constexpr UINT DEFENCE_MODIFIER = 0x442380;  // (stack) -> INT32: defence above the base
constexpr UINT CAN_SHOOT = 0x442610;         // (stack, excluded) -> BOOL8
constexpr UINT TOTAL_HIT_POINTS = 0x442DA0;  // (stack, BOOL8 simulated) -> INT32
constexpr UINT GET_SPEED = 0x4489F0;         // (stack) -> INT32
constexpr UINT SECOND_HEX = 0x4463C0;        // (stack) -> INT32
// The code is checked by calls from one source file of the game into another (the compiler could not put those
// functions inside their callers): get_attack_modifier and get_defense_modifier, for example, are copied into
// get_unit_combat_value, so that one is checked by the creature table it reads instead.
// combatManager functions, thiscall
constexpr UINT SIDE_VALUE = 0x41EC40;            // (combat, side, lowest attack, lowest defence, BOOL8 with crippled
constexpr UINT SIDE_VALUE_SIZE = 0xB8;           //  stacks) -> INT32: sum of STACK_VALUE over a side
constexpr UINT RANGED_ADVANTAGE = 0x420C00;      // (combat, params) -> BOOL8: sums of both sides, shooters apart
constexpr UINT RANGED_ADVANTAGE_SIZE = 0x264;
constexpr UINT CHOOSE_SHOOTER_TARGET = 0x41ED00; // (combat, shooter, params, INT32 *value) -> hex, -1 = none
constexpr UINT CHOOSE_SHOOTER_TARGET_SIZE = 0x220;
constexpr UINT AREA_ATTACK_VALUE = 0x41EF20;     // fastcall helper it calls (Magogs, Liches)
constexpr UINT CHOOSE_SHOOTER_ACTION = 0x41F1E0; // calls CHOOSE_SHOOTER_TARGET
constexpr UINT CHOOSE_SHOOTER_ACTION_SIZE = 0xD1;
constexpr UINT CHOOSE_MELEE_TARGET = 0x421800;   // (combat, stack, BOOL8 teleport, INT32 *value, params) -> BOOL8
constexpr UINT CHOOSE_MELEE_TARGET_SIZE = 0x8F9;
constexpr UINT CHOOSE_MELEE_ACTION = 0x422100;   // calls CHOOSE_MELEE_TARGET
constexpr UINT CHOOSE_MELEE_ACTION_SIZE = 0xD5;
// type_AI_combat_parameters (0x28 bytes, built for every AI decision)
constexpr UINT PARAMS_INIT = 0x435B10;           // (params, combat, side): what choose_melee_action builds
constexpr UINT PARAMS_INIT_SIZE = 0x1F7;
constexpr UINT SIMPLE_ATTACK_EFFECT = 0x4358C0;  // (params, attacker, target, BOOL8 ranged, distance) -> INT32
constexpr UINT PARAMS_SIZE = 0x28;
constexpr UINT PARAM_LOWEST_ATTACK = 0x00;
constexpr UINT PARAM_LOWEST_DEFENCE = 0x04;
constexpr UINT PARAM_KILLS_ONLY = 0x08;          // BOOL8
constexpr UINT PARAM_SIMULATED = 0x09;           // BOOL8
constexpr UINT PARAM_OUR_VALUE = 0x0C;           // totals of both sides: with crippled stacks, then without
constexpr UINT PARAM_ENEMY_VALUE = 0x10;
constexpr UINT PARAM_OUR_AWAKE_VALUE = 0x14;
constexpr UINT PARAM_ENEMY_AWAKE_VALUE = 0x18;
constexpr UINT PARAM_ROUNDS = 0x1C;
constexpr UINT PARAM_OUR_GROUP = 0x20;
constexpr UINT PARAM_ENEMY_GROUP = 0x24;

constexpr UINT CREATURE_TABLE = 0x6747B0;   // pointer: 0x74 bytes per type
constexpr UINT CREATURE_COUNT = 0x5C8047;   // operand that holds the number of creature types (ERA patches it)
constexpr UINT FIGHT_VALUE = 0x3C;          // in a creature table entry
constexpr UINT SIDE_IS_HUMAN = 0x54A4;      // combat + side: BOOL8
// H3CombatCreature fields the AI fills (army::consider_attack, 0x448560)
constexpr UINT AI_TARGET = 0x538;           // stack the AI expects this one to attack
constexpr UINT AI_TARGET_VALUE = 0x53C;
// Actions (combat + 0x3C)
constexpr INT32 ACTION_MOVE = 2;
constexpr INT32 ACTION_MELEE = 6;           // + 0x40 hex to stand on, + 0x44 the target's hex
constexpr INT32 ACTION_CREATURE_SPELL = 10; // + 0x44 the target's hex
constexpr float ADJACENT_PIXELS = 50.0f;    // hex centres next to each other are 44..48 pixels apart
// A raised value stops here (unless the game's own value is already higher), clear of the AI's 32-bit sums:
constexpr double MAX_RAISED_UNIT_VALUE = 200000.0; // one creature
constexpr INT64 MAX_RAISED_LOSS = 8000000;         // one attack
constexpr INT64 MAX_RAISED_STACK = 50000000;       // a whole stack

// ------------------------------------------------------------------------------------------------
// Settings
// ------------------------------------------------------------------------------------------------
INT16 stackPercent[STACK_IDS];  // -1 = as its creature type
INT8 stackPriority[STACK_IDS];  // -1 = as its creature type (priority and chase together)
INT8 stackChase[STACK_IDS];
std::vector<INT16> typePercent; // -1 = 100
std::vector<INT8> typePriority;
std::vector<INT8> typeChase;
bool priorityInUse = false;

bool valueCode = false;       // the value functions are where expected
bool bonusCode = false;       // the attack and defence bonus functions too (the lowest bonuses on the battlefield)
bool attackEffectCode = false;
INT32 suppressPercent = 0;    // > 0: the game's own values (sides' totals, the plugin's own readings)
bool inPriorityChoice = false;

struct Stats
{
    INT32 shooterChoices = 0;
    INT32 shooterPriority = 0;
    INT32 meleeChoices = 0;
    INT32 meleePriority = 0;
} stats;

INT32 Clamp(INT32 value, INT32 low, INT32 high)
{
    return value < low ? low : value > high ? high : value;
}

bool ValidType(INT32 type)
{
    return type >= 0 && type < MAX_CREATURE_TYPES;
}

template <typename T> T TypeSetting(const std::vector<T> &values, INT32 type, T fallback)
{
    return type >= 0 && type < INT32(values.size()) ? values[type] : fallback;
}

template <typename T> void SetTypeSetting(std::vector<T> &values, INT32 type, T value, T fallback)
{
    if (!ValidType(type))
        return;
    if (INT32(values.size()) <= type)
        values.resize(type + 1, fallback);
    values[type] = value;
}

INT32 IdOf(const H3CombatCreature *stack)
{
    const INT32 id = StackId(stack);
    return id >= 0 && id < STACK_IDS ? id : -1;
}

INT32 TypeOf(const H3CombatCreature *stack)
{
    return Field<INT32>(stack, st::TYPE);
}

INT32 TypePercent(INT32 type)
{
    const INT32 percent = TypeSetting<INT16>(typePercent, type, -1);
    return percent < 0 ? 100 : percent;
}

INT32 Percent(const H3CombatCreature *stack)
{
    const INT32 id = IdOf(stack);
    if (id >= 0 && stackPercent[id] >= 0)
        return stackPercent[id];
    return TypePercent(TypeOf(stack));
}

INT32 Priority(const H3CombatCreature *stack)
{
    const INT32 id = IdOf(stack);
    if (id >= 0 && stackPriority[id] >= 0)
        return stackPriority[id];
    return TypeSetting<INT8>(typePriority, TypeOf(stack), 0);
}

bool Chase(const H3CombatCreature *stack)
{
    const INT32 id = IdOf(stack);
    if (id >= 0 && stackPriority[id] >= 0)
        return stackChase[id] > 0;
    return TypeSetting<INT8>(typeChase, TypeOf(stack), 0) > 0;
}

void UpdatePriorityInUse()
{
    priorityInUse = false;
    for (INT32 i = 0; i < STACK_IDS; ++i)
        priorityInUse = priorityInUse || stackPriority[i] > 0;
    for (const INT8 value : typePriority)
        priorityInUse = priorityInUse || value > 0;
}

INT32 FightValue(INT32 type)
{
    const UINT8 *table = reinterpret_cast<const UINT8 *>(DwordAt(CREATURE_TABLE));
    const UINT count = DwordAt(CREATURE_COUNT);
    if (!table || type < 0 || type >= MAX_CREATURE_TYPES || (count > 0 && count <= MAX_CREATURE_TYPES && UINT(type) >= count))
        return -1;
    return *reinterpret_cast<const INT32 *>(table + type * 0x74 + FIGHT_VALUE);
}

// ------------------------------------------------------------------------------------------------
// The value of a stack
// ------------------------------------------------------------------------------------------------
// A value times percent / 100, stopped at limit (or at the game's own value when that is already higher).
INT32 Scale(INT32 value, INT32 percent, INT64 limit)
{
    INT64 scaled = INT64(value) * percent / 100;
    if (percent > 100)
    {
        const INT64 natural = value < 0 ? -INT64(value) : INT64(value);
        const INT64 cap = (std::max)(natural, limit);
        scaled = (std::max)(-cap, (std::min)(scaled, cap));
    }
    return INT32(scaled);
}

double __stdcall HookUnitValue(HiHook *hook, H3CombatCreature *stack, INT32 lowestAttack, INT32 lowestDefence,
                               INT32 ranged, H3CombatCreature *excluded)
{
    MVB_FIRST_CALL("HookUnitValue");
    const double value =
        THISCALL_5(double, hook->GetDefaultFunc(), stack, lowestAttack, lowestDefence, ranged, excluded);
    if (suppressPercent > 0 || !stack)
        return value;
    const INT32 percent = Percent(stack);
    if (percent == 100)
        return value;
    double scaled = value * double(percent) / 100.0;
    if (percent > 100)
        scaled = (std::min)(scaled, (std::max)(value, MAX_RAISED_UNIT_VALUE));
    return scaled;
}

// Linear in the value of one creature, so the game's own result (kills only included, where 1000 replaces that
// value) is scaled here rather than inside.
INT32 __stdcall HookLossValue(HiHook *hook, H3CombatCreature *stack, INT32 lowestAttack, INT32 lowestDefence,
                              INT32 ranged, INT32 hitPoints, INT32 killsOnly)
{
    MVB_FIRST_CALL("HookLossValue");
    if (suppressPercent > 0 || !stack || Percent(stack) == 100)
        return THISCALL_6(INT32, hook->GetDefaultFunc(), stack, lowestAttack, lowestDefence, ranged, hitPoints,
                          killsOnly);
    const INT32 percent = Percent(stack);
    ++suppressPercent;
    const INT32 value =
        THISCALL_6(INT32, hook->GetDefaultFunc(), stack, lowestAttack, lowestDefence, ranged, hitPoints, killsOnly);
    --suppressPercent;
    return Scale(value, percent, MAX_RAISED_LOSS);
}

// The value of a whole stack: what most spell choices weigh (bless, slow, blind, berserk, sacrifice...).
INT32 __stdcall HookStackValue(HiHook *hook, H3CombatCreature *stack, INT32 lowestAttack, INT32 lowestDefence)
{
    MVB_FIRST_CALL("HookStackValue");
    ++suppressPercent;
    const INT32 value = THISCALL_3(INT32, hook->GetDefaultFunc(), stack, lowestAttack, lowestDefence);
    --suppressPercent;
    if (suppressPercent > 0 || !stack)
        return value;
    const INT32 percent = Percent(stack);
    return percent == 100 ? value : Scale(value, percent, MAX_RAISED_STACK);
}

// The sums of the sides stay the game's.
INT32 __stdcall HookSideValue(HiHook *hook, H3CombatManager *combat, INT32 side, INT32 lowestAttack,
                              INT32 lowestDefence, INT32 withCrippled)
{
    MVB_FIRST_CALL("HookSideValue");
    ++suppressPercent;
    const INT32 value = THISCALL_5(INT32, hook->GetDefaultFunc(), combat, side, lowestAttack, lowestDefence,
                                   withCrippled);
    --suppressPercent;
    return value;
}

BOOL8 __stdcall HookRangedAdvantage(HiHook *hook, H3CombatManager *combat, UINT8 *params)
{
    MVB_FIRST_CALL("HookRangedAdvantage");
    ++suppressPercent;
    const BOOL8 value = THISCALL_2(BOOL8, hook->GetDefaultFunc(), combat, params);
    --suppressPercent;
    return value;
}

// ------------------------------------------------------------------------------------------------
// Priority targets
// ------------------------------------------------------------------------------------------------
INT32 GroupCount(H3CombatManager *combat, INT32 group)
{
    return Clamp(Field<INT32>(combat, cm::STACK_COUNT + group * 4), 0, SIDE_STACKS);
}

H3CombatCreature *GroupStack(H3CombatManager *combat, INT32 group, INT32 index)
{
    return StackById(combat, group * SIDE_STACKS + index);
}

// A stack the AI's choices look at (they skip the immobilized flag and arrow towers).
bool Choosable(const H3CombatCreature *stack)
{
    const INT32 position = Field<INT32>(stack, st::POSITION);
    return Field<INT32>(stack, st::COUNT) > 0 && !(Field<UINT>(stack, st::FLAGS) & flag::DEAD) &&
           TypeOf(stack) != ARROW_TOWER && position >= 0 && position < HEXES;
}

// The priorities of the enemy stacks, highest first; false when there are none.
bool PriorityLevels(H3CombatManager *combat, INT32 group, std::vector<INT32> &levels)
{
    levels.clear();
    if (!priorityInUse || group < 0 || group > 1)
        return false;
    for (INT32 i = 0; i < GroupCount(combat, group); ++i)
    {
        const H3CombatCreature *stack = GroupStack(combat, group, i);
        if (!Choosable(stack))
            continue;
        const INT32 level = Priority(stack);
        if (level > 0 && std::find(levels.begin(), levels.end(), level) == levels.end())
            levels.push_back(level);
    }
    std::sort(levels.begin(), levels.end(), [](INT32 a, INT32 b) { return a > b; });
    return !levels.empty();
}

// Hides every enemy stack without this priority from the AI's choice while it lives.
class HiddenStacks
{
  public:
    HiddenStacks(H3CombatManager *combat, INT32 group, INT32 level)
    {
        for (INT32 i = 0; i < GroupCount(combat, group); ++i)
        {
            H3CombatCreature *stack = GroupStack(combat, group, i);
            if (!Choosable(stack) || Priority(stack) == level)
                continue;
            Field<UINT>(stack, st::FLAGS) |= flag::DEAD;
            hidden_.push_back(stack);
        }
        inPriorityChoice = true;
    }
    ~HiddenStacks()
    {
        for (H3CombatCreature *stack : hidden_)
            Field<UINT>(stack, st::FLAGS) &= ~flag::DEAD;
        inPriorityChoice = false;
    }

  private:
    std::vector<H3CombatCreature *> hidden_;
};

float HexDistance(H3CombatManager *combat, INT32 a, INT32 b)
{
    const float dx = float(Square(combat, a).x - Square(combat, b).x);
    const float dy = float(Square(combat, a).y - Square(combat, b).y);
    return std::sqrt(dx * dx + dy * dy);
}

// Pixels from a hex to the nearest hex of a stack of this priority (chasers only if asked); -1 = none.
float DistanceToLevel(H3CombatManager *combat, INT32 group, INT32 level, INT32 hex, bool chasersOnly)
{
    float best = -1.0f;
    if (hex < 0 || hex >= HEXES)
        return best;
    for (INT32 i = 0; i < GroupCount(combat, group); ++i)
    {
        const H3CombatCreature *stack = GroupStack(combat, group, i);
        if (!Choosable(stack) || Priority(stack) != level || (chasersOnly && !Chase(stack)))
            continue;
        const INT32 hexes[2] = {Field<INT32>(stack, st::POSITION), SecondHex(stack)};
        for (const INT32 own : hexes)
        {
            if (own < 0 || own >= HEXES)
                continue;
            const float distance = HexDistance(combat, hex, own);
            if (best < 0.0f || distance < best)
                best = distance;
        }
    }
    return best;
}

bool StackOfLevelOn(H3CombatManager *combat, INT32 group, INT32 level, INT32 hex)
{
    const H3CombatCreature *stack = StackOnHex(combat, hex);
    return stack && Field<INT32>(stack, st::SIDE) == group && Choosable(stack) && Priority(stack) == level;
}

// combatManager::choose_shooter_target: the hex to shoot at (an area shot may aim next to the stack).
INT32 __stdcall HookChooseShooterTarget(HiHook *hook, H3CombatManager *combat, H3CombatCreature *shooter,
                                        UINT8 *params, INT32 *bestValue)
{
    MVB_FIRST_CALL("HookChooseShooterTarget");
    const UINT original = hook->GetDefaultFunc();
    std::vector<INT32> levels;
    if (inPriorityChoice || !combat || !shooter || !params || !bestValue ||
        !PriorityLevels(combat, Field<INT32>(params, PARAM_ENEMY_GROUP), levels))
        return THISCALL_4(INT32, original, combat, shooter, params, bestValue);
    const INT32 group = Field<INT32>(params, PARAM_ENEMY_GROUP);
    const INT32 savedValue = *bestValue;
    ++stats.shooterChoices;
    for (const INT32 level : levels)
    {
        INT32 hex;
        {
            HiddenStacks hidden(combat, group, level);
            hex = THISCALL_4(INT32, original, combat, shooter, params, bestValue);
        }
        if (hex >= 0 && hex < HEXES)
        {
            const float distance = DistanceToLevel(combat, group, level, hex, false);
            if (distance >= 0.0f && distance < ADJACENT_PIXELS)
            {
                ++stats.shooterPriority;
                return hex;
            }
        }
        *bestValue = savedValue;
    }
    return THISCALL_4(INT32, original, combat, shooter, params, bestValue);
}

// combatManager::choose_melee_target: fills the action (combat + 0x3C..0x48) and returns whether it chose one.
BOOL8 __stdcall HookChooseMeleeTarget(HiHook *hook, H3CombatManager *combat, H3CombatCreature *attacker,
                                      INT32 teleport, INT32 *actionValue, UINT8 *params)
{
    MVB_FIRST_CALL("HookChooseMeleeTarget");
    const UINT original = hook->GetDefaultFunc();
    std::vector<INT32> levels;
    if (inPriorityChoice || !combat || !attacker || !actionValue || !params ||
        !PriorityLevels(combat, Field<INT32>(params, PARAM_ENEMY_GROUP), levels))
        return THISCALL_5(BOOL8, original, combat, attacker, teleport, actionValue, params);
    const INT32 group = Field<INT32>(params, PARAM_ENEMY_GROUP);
    INT32 savedAction[4];
    std::memcpy(savedAction, reinterpret_cast<const UINT8 *>(combat) + cm::ACTION, sizeof(savedAction));
    const INT32 savedValue = *actionValue;
    ++stats.meleeChoices;
    for (const INT32 level : levels)
    {
        BOOL8 chosen;
        {
            HiddenStacks hidden(combat, group, level);
            chosen = THISCALL_5(BOOL8, original, combat, attacker, teleport, actionValue, params);
        }
        const INT32 action = Field<INT32>(combat, cm::ACTION);
        const INT32 hex = Field<INT32>(combat, cm::ACTION_TARGET);
        if (chosen)
        {
            // An attack (or a creature spell) on such a stack.
            if ((action == ACTION_MELEE || action == ACTION_CREATURE_SPELL) && StackOfLevelOn(combat, group, level, hex))
            {
                ++stats.meleePriority;
                return chosen;
            }
            // Chasers: a move that comes nearer to one of them.
            const INT32 position = Field<INT32>(attacker, st::POSITION);
            const float there = DistanceToLevel(combat, group, level, hex, true);
            const float here = DistanceToLevel(combat, group, level, position, true);
            if (action == ACTION_MOVE && hex != position && there >= 0.0f && here >= 0.0f && there + 1.0f < here)
            {
                ++stats.meleePriority;
                return chosen;
            }
        }
        std::memcpy(reinterpret_cast<UINT8 *>(combat) + cm::ACTION, savedAction, sizeof(savedAction));
        *actionValue = savedValue;
    }
    return THISCALL_5(BOOL8, original, combat, attacker, teleport, actionValue, params);
}

// ------------------------------------------------------------------------------------------------
// The AI's numbers, as the AI would work them out now
// ------------------------------------------------------------------------------------------------
bool CanShoot(H3CombatCreature *stack)
{
    return THISCALL_2(BOOL8, CAN_SHOOT, stack, nullptr) != 0;
}

// The lowest attack and defence bonuses on the battlefield (type_AI_combat_parameters, 0x435B10).
void LowestBonuses(H3CombatManager *combat, INT32 &attack, INT32 &defence)
{
    bool first = true;
    attack = 0;
    defence = 0;
    for (INT32 group = 0; group < 2; ++group)
        for (INT32 i = 0; i < GroupCount(combat, group); ++i)
        {
            H3CombatCreature *stack = GroupStack(combat, group, i);
            if (Field<INT32>(stack, st::COUNT) <= 0 || TypeOf(stack) == ARROW_TOWER)
                continue;
            const INT32 ranged = CanShoot(stack) ? 1 : 0;
            const INT32 a = THISCALL_3(INT32, ATTACK_MODIFIER, stack, nullptr, ranged);
            const INT32 d = THISCALL_1(INT32, DEFENCE_MODIFIER, stack);
            if (first || a < attack)
                attack = a;
            if (first || d < defence)
                defence = d;
            first = false;
        }
}

// The value of one creature; with the stack's percent unless natural.
double UnitValue(H3CombatCreature *stack, INT32 lowestAttack, INT32 lowestDefence, bool natural)
{
    if (natural)
        ++suppressPercent;
    const double value =
        THISCALL_5(double, UNIT_VALUE, stack, lowestAttack, lowestDefence, CanShoot(stack) ? 1 : 0, nullptr);
    if (natural)
        --suppressPercent;
    return value;
}

// army::get_total_combat_value (0x442B80); with the stack's percent as HookStackValue gives it unless natural.
INT64 StackValue(H3CombatCreature *stack, INT32 lowestAttack, INT32 lowestDefence, bool natural)
{
    const INT32 count = Field<INT32>(stack, st::COUNT);
    const INT32 hitPoints = Field<INT32>(stack, st::HIT_POINTS);
    if (count <= 0 || hitPoints <= 0)
        return 0;
    const double value = UnitValue(stack, lowestAttack, lowestDefence, true);
    INT64 total;
    if (Field<UINT>(stack, st::FLAGS) & flag::REAL_CLONE)
        total = INT64(count * value / 5.0);
    else
        total = INT64((double(hitPoints) * count - Field<INT32>(stack, st::HEALTH_LOST)) * value / hitPoints);
    if (natural || Percent(stack) == 100)
        return total;
    total = (std::max)(INT64(-0x7FFFFFFF), (std::min)(total, INT64(0x7FFFFFFF)));
    return Scale(INT32(total), Percent(stack), MAX_RAISED_STACK);
}

// combatManager::get_total_combat_value (0x41EC40): stacks that are not immobilized, arrow towers left out.
INT64 SideValue(H3CombatManager *combat, INT32 side, INT32 lowestAttack, INT32 lowestDefence)
{
    INT64 total = 0;
    for (INT32 i = 0; i < GroupCount(combat, side); ++i)
    {
        H3CombatCreature *stack = GroupStack(combat, side, i);
        if (!(Field<UINT>(stack, st::FLAGS) & flag::DEAD) && TypeOf(stack) != ARROW_TOWER)
            total += StackValue(stack, lowestAttack, lowestDefence, true);
    }
    return total;
}

bool KillsOnly(H3CombatManager *combat, INT32 side, INT64 own, INT64 other)
{
    const bool human = Field<UINT8>(combat, SIDE_IS_HUMAN + side) != 0;
    return own * 2 < other && (H3Main::Get()->playersInfo.difficulty > 0 || human);
}

INT32 ToInt(INT64 value)
{
    return value > 0x7FFFFFFF ? 0x7FFFFFFF : value < -0x7FFFFFFF ? -0x7FFFFFFF : INT32(value);
}

// ------------------------------------------------------------------------------------------------
// ERM functions
// ------------------------------------------------------------------------------------------------

// !!FU(MVB_SetAIValue):P(stack)/(percent);   0..10000, 100 = the game's value, -1 = as its creature type
void __stdcall OnSetAiValue(Era::TEvent *)
{
    const INT32 id = Era::x[1];
    if (id >= 0 && id < STACK_IDS)
        stackPercent[id] = INT16(Era::x[2] < 0 ? -1 : Clamp(Era::x[2], 0, MAX_PERCENT));
}

// !!FU(MVB_GetAIValue):P(stack)/?(percent)/?(fight value of its type)/?(value of one creature)/?(value of the stack)/
//                        ?(stack the AI expects it to attack, -1)/?(the AI's value of that attack)/?(stack setting);
//   the values are the AI's now (with the percent), -1 when they cannot be worked out (no battle, dead stack, the
//   game's code not the expected one). The expected attack is what the AI worked out at its last decision.
void __stdcall OnGetAiValue(Era::TEvent *)
{
    const INT32 id = Era::x[1];
    H3CombatManager *combat = Combat();
    H3CombatCreature *stack = combat ? StackById(combat, id) : nullptr;
    for (INT32 i = 2; i <= 8; ++i)
        Era::x[i] = -1;
    if (id < 0 || id >= STACK_IDS)
        return;
    Era::x[8] = stackPercent[id];
    if (!stack)
        return;
    Era::x[2] = Percent(stack);
    Era::x[3] = FightValue(TypeOf(stack));
    if (valueCode && bonusCode && IsLive(stack))
    {
        INT32 attack = 0, defence = 0;
        LowestBonuses(combat, attack, defence);
        Era::x[4] = INT32(std::floor(UnitValue(stack, attack, defence, false) + 0.5));
        Era::x[5] = ToInt(StackValue(stack, attack, defence, false));
    }
    const UINT target = Field<UINT>(stack, AI_TARGET);
    const UINT first = reinterpret_cast<UINT>(StackById(combat, 0));
    const UINT size = UINT(reinterpret_cast<UINT>(StackById(combat, 1)) - first);
    if (target >= first && size && (target - first) % size == 0 && (target - first) / size < UINT(STACK_IDS))
    {
        Era::x[6] = INT32((target - first) / size);
        Era::x[7] = Field<INT32>(stack, AI_TARGET_VALUE);
    }
}

// !!FU(MVB_SetAIValueType):P(creature type)/(percent);   0..10000, -1 = the game's (100)
void __stdcall OnSetAiValueType(Era::TEvent *)
{
    SetTypeSetting<INT16>(typePercent, Era::x[1], INT16(Era::x[2] < 0 ? -1 : Clamp(Era::x[2], 0, MAX_PERCENT)), -1);
}

// !!FU(MVB_GetAIValueType):P(creature type)/?(percent)/?(fight value);
void __stdcall OnGetAiValueType(Era::TEvent *)
{
    Era::x[2] = TypePercent(Era::x[1]);
    Era::x[3] = FightValue(Era::x[1]);
}

// !!FU(MVB_SetAITarget):P(stack)/(priority)/(chase);
//   priority 0 = as usual, 1..100 = the enemy AI attacks it first when it can (higher first), -1 = as its type;
//   chase 1 = enemy melee stacks that cannot reach it this turn walk towards it rather than attack another stack.
void __stdcall OnSetAiTarget(Era::TEvent *)
{
    const INT32 id = Era::x[1];
    if (id < 0 || id >= STACK_IDS)
        return;
    stackPriority[id] = INT8(Era::x[2] < 0 ? -1 : Clamp(Era::x[2], 0, MAX_PRIORITY));
    stackChase[id] = INT8(Era::x[3] > 0 ? 1 : 0);
    UpdatePriorityInUse();
}

// !!FU(MVB_GetAITarget):P(stack)/?(priority)/?(chase)/?(stack setting, -1 = as its type);
void __stdcall OnGetAiTarget(Era::TEvent *)
{
    const INT32 id = Era::x[1];
    H3CombatCreature *stack = StackById(H3CombatManager::Get(), id);
    Era::x[2] = 0;
    Era::x[3] = 0;
    Era::x[4] = id >= 0 && id < STACK_IDS ? stackPriority[id] : -1;
    if (stack)
    {
        Era::x[2] = Priority(stack);
        Era::x[3] = Chase(stack) ? 1 : 0;
    }
    else if (id >= 0 && id < STACK_IDS && stackPriority[id] >= 0)
    {
        Era::x[2] = stackPriority[id];
        Era::x[3] = stackChase[id];
    }
}

// !!FU(MVB_SetAITargetType):P(creature type)/(priority 0..100)/(chase 0/1);
void __stdcall OnSetAiTargetType(Era::TEvent *)
{
    SetTypeSetting<INT8>(typePriority, Era::x[1], INT8(Clamp(Era::x[2], 0, MAX_PRIORITY)), 0);
    SetTypeSetting<INT8>(typeChase, Era::x[1], INT8(Era::x[3] > 0 ? 1 : 0), 0);
    UpdatePriorityInUse();
}

// !!FU(MVB_GetAITargetType):P(creature type)/?(priority)/?(chase);
void __stdcall OnGetAiTargetType(Era::TEvent *)
{
    Era::x[2] = TypeSetting<INT8>(typePriority, Era::x[1], 0);
    Era::x[3] = TypeSetting<INT8>(typeChase, Era::x[1], 0);
}

// !!FU(MVB_GetAISide):P(side)/?(value of the side)/?(value of the other side)/?(kills only 1/0)/?(lowest attack)/
//                       ?(lowest defence);   the game's totals (without MVB_SetAIValue), -1 when not in battle.
//   kills only = 1: when this side's AI chooses, every creature it kills counts the same (1000), whatever its type.
void __stdcall OnGetAiSide(Era::TEvent *)
{
    const INT32 side = Era::x[1];
    H3CombatManager *combat = Combat();
    for (INT32 i = 2; i <= 6; ++i)
        Era::x[i] = -1;
    if (!combat || !valueCode || !bonusCode || side < 0 || side > 1)
        return;
    INT32 attack = 0, defence = 0;
    LowestBonuses(combat, attack, defence);
    const INT64 own = SideValue(combat, side, attack, defence);
    const INT64 other = SideValue(combat, 1 - side, attack, defence);
    Era::x[2] = ToInt(own);
    Era::x[3] = ToInt(other);
    Era::x[4] = KillsOnly(combat, side, own, other) ? 1 : 0;
    Era::x[5] = attack;
    Era::x[6] = defence;
}

// !!FU(MVB_AIAttackValue):P(attacker)/(target)/(0 melee, 1 shot)/?(value);
//   what the AI counts for this attack before its other weights (turns, random, hexes, retaliations used up):
//   the value of the target's lost creatures minus the attacker's (retaliation), with MVB_SetAIValue.
//   -1 = cannot be worked out (also when the game's code is not the expected one).
void __stdcall OnAiAttackValue(Era::TEvent *)
{
    Era::x[4] = -1;
    H3CombatManager *combat = Combat();
    if (!combat || !valueCode || !attackEffectCode)
        return;
    H3CombatCreature *attacker = LiveStack(combat, Era::x[1]);
    H3CombatCreature *target = LiveStack(combat, Era::x[2]);
    if (!attacker || !target || attacker == target)
        return;
    const INT32 side = Field<INT32>(attacker, st::SIDE);
    INT32 attack = 0, defence = 0;
    LowestBonuses(combat, attack, defence);
    const INT64 own = SideValue(combat, side, attack, defence);
    const INT64 other = SideValue(combat, 1 - side, attack, defence);
    alignas(8) UINT8 params[PARAMS_SIZE] = {};
    Field<INT32>(params, PARAM_LOWEST_ATTACK) = attack;
    Field<INT32>(params, PARAM_LOWEST_DEFENCE) = defence;
    Field<UINT8>(params, PARAM_KILLS_ONLY) = KillsOnly(combat, side, own, other) ? 1 : 0;
    Field<UINT8>(params, PARAM_SIMULATED) = 0;
    Field<INT32>(params, PARAM_OUR_VALUE) = ToInt(own);
    Field<INT32>(params, PARAM_ENEMY_VALUE) = ToInt(other);
    Field<INT32>(params, PARAM_OUR_AWAKE_VALUE) = ToInt(own);
    Field<INT32>(params, PARAM_ENEMY_AWAKE_VALUE) = ToInt(other);
    Field<INT32>(params, PARAM_ROUNDS) = 1;
    Field<INT32>(params, PARAM_OUR_GROUP) = side;
    Field<INT32>(params, PARAM_ENEMY_GROUP) = 1 - side;
    Era::x[4] = THISCALL_5(INT32, SIMPLE_ATTACK_EFFECT, params, attacker, target, Era::x[3] ? 1 : 0, 0);
}

// !!FU(MVB_AIStats):P?(shooter choices with priority targets)/?(of them on a priority target)/?(melee choices)/
//                     ?(of them on a priority target);   this battle (the AI's simulations included)
void __stdcall OnAiStats(Era::TEvent *)
{
    Era::x[1] = stats.shooterChoices;
    Era::x[2] = stats.shooterPriority;
    Era::x[3] = stats.meleeChoices;
    Era::x[4] = stats.meleePriority;
}

void ResetStacks()
{
    std::memset(stackPercent, 0xFF, sizeof(stackPercent));
    std::memset(stackPriority, -1, sizeof(stackPriority));
    std::memset(stackChase, 0, sizeof(stackChase));
    stats = Stats();
    UpdatePriorityInUse();
}

void __stdcall OnBattleStart(Era::TEvent *)
{
    ResetStacks();
}

void __stdcall OnBattleEnd(Era::TEvent *)
{
    ResetStacks();
}

// ------------------------------------------------------------------------------------------------
// Checking the game's code
// ------------------------------------------------------------------------------------------------
// A "call rel32" to target somewhere in [from, from + size): the function is where it is expected and is the one
// that calls it (whatever another mod put over its first bytes).
bool CallsIn(UINT from, UINT size, UINT target)
{
    for (UINT address = from; address + 5 <= from + size; ++address)
        if (ByteAt(address) == 0xE8 && address + 5 + UINT(IntAt(address + 1)) == target)
            return true;
    return false;
}

bool HasBytes(UINT from, UINT size, const UINT8 *bytes, UINT count)
{
    const UINT8 *code = reinterpret_cast<const UINT8 *>(from);
    for (UINT i = 0; i + count <= size; ++i)
        if (std::memcmp(code + i, bytes, count) == 0)
            return true;
    return false;
}
} // namespace

void RegisterAi()
{
    ResetStacks();
    Era::RegisterHandler(OnSetAiValue, "MVB_SetAIValue");
    Era::RegisterHandler(OnGetAiValue, "MVB_GetAIValue");
    Era::RegisterHandler(OnSetAiValueType, "MVB_SetAIValueType");
    Era::RegisterHandler(OnGetAiValueType, "MVB_GetAIValueType");
    Era::RegisterHandler(OnSetAiTarget, "MVB_SetAITarget");
    Era::RegisterHandler(OnGetAiTarget, "MVB_GetAITarget");
    Era::RegisterHandler(OnSetAiTargetType, "MVB_SetAITargetType");
    Era::RegisterHandler(OnGetAiTargetType, "MVB_GetAITargetType");
    Era::RegisterHandler(OnGetAiSide, "MVB_GetAISide");
    Era::RegisterHandler(OnAiAttackValue, "MVB_AIAttackValue");
    Era::RegisterHandler(OnAiStats, "MVB_AIStats");
    // Plugin handlers of an event run before the scripts' own, so settings made in
    // !?FU(OnBeforeBattleUniversal) survive this reset.
    Era::RegisterHandler(OnBattleStart, "OnBeforeBattleUniversal");
    Era::RegisterHandler(OnBattleEnd, "OnAfterBattleUniversal");
}

void InstallAiHooks(PatcherInstance *pi)
{
    // choose_melee_action (ai.cpp) builds the parameters (ai_tactical.cpp), which ask both bonus functions (army.cpp)
    // and the sums of the sides (ai.cpp), which ask the value of each stack (army.cpp).
    const bool meleeAction = CallsIn(CHOOSE_MELEE_ACTION, CHOOSE_MELEE_ACTION_SIZE, CHOOSE_MELEE_TARGET);
    const bool paramsCode = meleeAction && CallsIn(CHOOSE_MELEE_ACTION, CHOOSE_MELEE_ACTION_SIZE, PARAMS_INIT);
    bonusCode = paramsCode && CallsIn(PARAMS_INIT, PARAMS_INIT_SIZE, ATTACK_MODIFIER) &&
                CallsIn(PARAMS_INIT, PARAMS_INIT_SIZE, DEFENCE_MODIFIER);
    const bool sideValueCode = paramsCode && CallsIn(PARAMS_INIT, PARAMS_INIT_SIZE, SIDE_VALUE) &&
                               CallsIn(SIDE_VALUE, SIDE_VALUE_SIZE, STACK_VALUE);
    // The melee choice asks the parameters for each attack's value, rolls 75..100 % and asks the attacker's speed.
    const bool meleeTarget = CallsIn(CHOOSE_MELEE_TARGET, CHOOSE_MELEE_TARGET_SIZE, fn::RANDOM_RANGE) ||
                             CallsIn(CHOOSE_MELEE_TARGET, CHOOSE_MELEE_TARGET_SIZE, GET_SPEED);

    // army::get_unit_combat_value reads the creature table (mov reg, [6747B0h]); the loss value and the stack value
    // (army.cpp too, but too big to be copied into them) call it. Only with the sums of the sides kept the game's
    // (first), so a raised stack never changes the AI's retreat or "kills only".
    const UINT8 creatureTable[] = {0xB0, 0x47, 0x67, 0x00};
    valueCode = sideValueCode && HasBytes(UNIT_VALUE, UNIT_VALUE_SIZE, creatureTable, sizeof(creatureTable)) &&
                CallsIn(LOSS_VALUE, LOSS_VALUE_SIZE, UNIT_VALUE) && CallsIn(STACK_VALUE, STACK_VALUE_SIZE, UNIT_VALUE);
    // Function starts: what is there goes to the log (another mod's patcher_x86 hook there is shared).
    const auto site = [](const char *name, UINT address) {
        Log("  %-24s 0x%06X  %s%s", name, address, CodeBytes(address, 10).c_str(), JumpsIn(address, 10).c_str());
    };
    const auto hi = [pi](const char *name, UINT address, auto hook) {
        if (!pi->WriteHiHook(address, SPLICE_, THISCALL_, hook))
        {
            Log("  %-24s 0x%06X  patcher_x86 refused the hook", name, address);
            return false;
        }
        WatchSite(name, address);
        return true;
    };
    Log("Battle AI:");
    site("side value", SIDE_VALUE);
    site("ranged advantage", RANGED_ADVANTAGE);
    site("unit value", UNIT_VALUE);
    site("loss value", LOSS_VALUE);
    site("stack value", STACK_VALUE);
    site("choose shooter target", CHOOSE_SHOOTER_TARGET);
    site("choose melee target", CHOOSE_MELEE_TARGET);
    Log("  code checks: melee action %d, parameters %d, bonuses %d, side value %d, melee target %d, values %d",
        meleeAction, paramsCode, bonusCode, sideValueCode, meleeTarget, valueCode);

    if (valueCode && HookSwitch("ai_value") && hi("side value", SIDE_VALUE, HookSideValue))
    {
        if (meleeTarget && CallsIn(CHOOSE_MELEE_TARGET, CHOOSE_MELEE_TARGET_SIZE, RANGED_ADVANTAGE) &&
            CallsIn(RANGED_ADVANTAGE, RANGED_ADVANTAGE_SIZE, STACK_VALUE))
            hi("ranged advantage", RANGED_ADVANTAGE, HookRangedAdvantage);
        if (hi("unit value", UNIT_VALUE, HookUnitValue) && hi("loss value", LOSS_VALUE, HookLossValue) &&
            hi("stack value", STACK_VALUE, HookStackValue))
            hookBits |= HOOK_AI_VALUE;
    }
    else
        valueCode = false;
    Log("  -> ai_value: %s", (hookBits & HOOK_AI_VALUE) ? "on" : "OFF");
    attackEffectCode = bonusCode && meleeTarget &&
                       CallsIn(CHOOSE_MELEE_TARGET, CHOOSE_MELEE_TARGET_SIZE, SIMPLE_ATTACK_EFFECT);

    // choose_shooter_action calls it (twice); it asks the stacks' hit points (army.cpp) or the area helper.
    if (CallsIn(CHOOSE_SHOOTER_ACTION, CHOOSE_SHOOTER_ACTION_SIZE, CHOOSE_SHOOTER_TARGET) &&
        (CallsIn(CHOOSE_SHOOTER_TARGET, CHOOSE_SHOOTER_TARGET_SIZE, TOTAL_HIT_POINTS) ||
         CallsIn(CHOOSE_SHOOTER_TARGET, CHOOSE_SHOOTER_TARGET_SIZE, SECOND_HEX) ||
         CallsIn(CHOOSE_SHOOTER_TARGET, CHOOSE_SHOOTER_TARGET_SIZE, AREA_ATTACK_VALUE)) &&
        HookSwitch("ai_shooter_target") && hi("choose shooter target", CHOOSE_SHOOTER_TARGET, HookChooseShooterTarget))
        hookBits |= HOOK_AI_SHOOTER_TARGET;
    Log("  -> ai_shooter_target: %s", (hookBits & HOOK_AI_SHOOTER_TARGET) ? "on" : "OFF");

    if (meleeAction && meleeTarget && HookSwitch("ai_melee_target") &&
        hi("choose melee target", CHOOSE_MELEE_TARGET, HookChooseMeleeTarget))
        hookBits |= HOOK_AI_MELEE_TARGET;
    Log("  -> ai_melee_target: %s", (hookBits & HOOK_AI_MELEE_TARGET) ? "on" : "OFF");
}

void ResetAiBattle()
{
    ResetStacks();
}

void ResetAiGame()
{
    ResetStacks();
    typePercent.clear();
    typePriority.clear();
    typeChase.clear();
    UpdatePriorityInUse();
}
} // namespace mvb
