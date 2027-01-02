// MV_SpellsExtender: how spells are cast - JSON keys cast_where, cast_target, cast_mode, radius, cast_by_erm.
//
// How the game casts a hero spell in battle (h3era.exe, read from its disassembly):
//   1. The spell book (dialog 0x59C0F0) lists spells 0..69 from H3Hero::availableSpell (list builder 0x59CCA0).
//   2. combatManager::initiateSpell (0x59EF60, thiscall(spell, creatureCast), ret 8) switches on spell - 10:
//      instant spells set the action at once (action 1 = hero cast, 10 = creature cast; +0x40 spell); aimed spells
//      check that some hex is valid, then run a modal aiming loop (message proc 0x5A3380, mouse over a hex 0x59FA10,
//      click = the last valid hex into +0x44). Spells 0..9 and 70+ fall into "default": nothing happens.
//   3. The battle action (0x478966) calls castSpell 0x5A0140(spell, hex, casterKind, hex2, mastery, power):
//      mana, "hero has cast", hero casting animation, sound, a single target stack with its resistance roll, then
//      a switch on spell - 10 (0x5A0646) with one arm per spell, all ending at 0x5A2368.
// The plugin hooks those places. A spell the JSON does not change is never touched: every hook passes it on.
#include "MvSpells.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mvs
{
namespace
{
// ----------------------------------------------------------------------------------------------------------------
// Game code (h3era.exe)
// ----------------------------------------------------------------------------------------------------------------
constexpr UINT BOOK_LIST_END = 0x59CDC5;    // list builder 0x59CCA0, right after its loop over spells 0..69
constexpr UINT BOOK_DAMAGE_LINE = 0x59BFBE; // book description 0x59BDA0: mov eax,[esi+0Ch] / test ah,2 (damage spell)
constexpr UINT BOOK_DAMAGE_SKIP = 0x59C084; // ... past the game's damage line (from the table's power/effect)
constexpr UINT BOOK_DESCRIPTION = 0x59BDA0; // thiscall(book, H3String *out, spell, hero, BOOL8 compact) -> out, ret 10h
constexpr UINT STRING_ASSIGN = 0x404180;    // thiscall(H3String *, const char *, length): the game's string assign
constexpr UINT VECTOR_INSERT = 0x54D4E0;    // vector<12-byte entry>::insert(pos, count, const entry &), thiscall
constexpr UINT SELECT_SWITCH = 0x59EFD4;    // initiateSpell: lea eax,[ebx-0Ah] / cmp eax,3Bh (switch on spell)
constexpr UINT SELECT_AIM_ANY = 0x59F2AB;   // its Fireball arm: action, then the aiming loop (any valid hex)
constexpr UINT SELECT_NO_TARGET = 0x59F0EB; // its "no valid target" message
constexpr UINT SELECT_END = 0x59F96C;       // its common end
constexpr UINT AIM_HOVER = 0x59FA10;        // __fastcall(hex) -> hex, or -1 when the spell cannot go there
constexpr UINT CAN_CAST_AT = 0x5A3CD0;      // thiscall(combat, spell, mastery, hex, side, 1, creatureCast) -> BOOL8
constexpr UINT CAST_BEFORE_TARGET = 0x5A036A; // castSpell: mov eax,[ebp+0Ch] / test / jl (hex check for the target)
constexpr UINT CAST_FIND_TARGET = 0x5A0386;   // castSpell: target = stack for the spell at hex
constexpr UINT CAST_NO_TARGET = 0x5A03A6;     // castSpell: target = none (xor edi, edi)
constexpr UINT CAST_SWITCH = 0x5A0646;        // castSpell: mov edx,[ebp+8] / lea eax,[edx-0Ah] (switch on spell)
constexpr UINT CAST_END = 0x5A2368;           // castSpell: common end of all spell arms
constexpr UINT MAP_CAST_SWITCH = 0x41C660;    // adventure map cast 0x41C610: mov eax,[ebp+8] / cmp eax,9
constexpr UINT MAP_CAST_END = 0x41C9E1;       // its end (pop edi / pop esi / pop ebx / ... / ret 4)

constexpr UINT RESIST = 0x5A83A0;      // thiscall(combat, spell, side, stack, noSideCheck, 1, casterKind) -> double
constexpr UINT APPLY_SPELL = 0x444610; // thiscall(stack, spell, duration, mastery, hero)
constexpr UINT CAST_LOG = 0x5A8C60;    // thiscall(combat, casterKind, spell, stack or null): battle log line
constexpr UINT SHOW_MASS_SPELL = 0x5A6AD0; // thiscall(combat, BOOL8 mask[2][20], animation, BOOL8 wince)
constexpr UINT MODIFY_DAMAGE = 0x5A7BF0;   // thiscall(combat, damage, spell, hero, targetHero, stack, single)
constexpr UINT STACK_DAMAGE = 0x443DB0;    // thiscall(stack, damage) -> killed
constexpr UINT DAMAGE_LOG = 0x469670;      // thiscall(combat, spell name, 1, damage, stack, killed)
constexpr UINT LOG_TEXT = 0x4729D0;        // thiscall(combat dialog, text, 1, 0)
constexpr UINT REDRAW = 0x493FC0;          // thiscall(combat, 6 values)
constexpr UINT REMOVE_DEAD = 0x469020;     // thiscall(combat): stacks that died
constexpr UINT IS_QUICK = 0x46A080;        // thiscall(combat) -> BOOL8
constexpr UINT OWNER_HERO = 0x4423B0;      // thiscall(stack) -> hero
constexpr UINT SET_CURSOR = 0x50CEA0;      // thiscall(mouse, frame, type)
constexpr UINT SPELL_HINT = 0x5A89A0;      // thiscall(combat, spell, hex, 1): status bar while aiming
constexpr UINT BAD_HEX_HINT = 0x5A2F70;    // thiscall(combat, spell, text, hex)
constexpr UINT CLEAR_HIGHLIGHT = 0x477740; // thiscall(combat, 1)
constexpr UINT SHADE_HEXES = 0x493A20;     // thiscall(combat, anchor, H3Vector<INT32> *, BOOL8 force)
constexpr UINT SET_CONTOUR = 0x43ED00;     // thiscall(stack, BOOL8 on) -> BOOL8 changed (blinking blue outline)
constexpr UINT SPELL_MASTERY = 0x4E52F0;   // thiscall(hero, spell, land) -> 0..3
constexpr UINT SPELL_COST = 0x4E54B0;      // thiscall(hero, spell, army, land) -> mana
constexpr UINT HERO_LAND = 0x4E5210;       // thiscall(hero) -> land under the hero
constexpr UINT BOOK_SCHOOL = 0x4E5430;     // thiscall(hero, school bits) -> school shown in the "all" tab
constexpr UINT REMOVE_MANA = 0x4D9540;     // thiscall(hero, mana)
constexpr UINT MOUSE = 0x6992B0;           // H3MouseManager *
constexpr UINT TEXTS = 0x6A5DC4;           // [[0x6A5DC4] + 0x20] = general texts (char *[])

// H3CombatManager
constexpr UINT CM_ACTION = 0x3C;
constexpr UINT CM_ACTION_SPELL = 0x40;
constexpr UINT CM_ACTION_HEX = 0x44;
constexpr UINT CM_LAND = 0x53C0; // specialTerrain, the "land" the game gives the mastery function
// H3Spell (0x88 bytes)
constexpr UINT SP_TYPE = 0x00, SP_ANIMATION = 0x08, SP_FLAGS = 0x0C, SP_NAME = 0x10, SP_SCHOOL = 0x1C;
constexpr UINT SP_POWER = 0x30, SP_EFFECT = 0x34, SP_DESCRIPTION = 0x78; // description: char *[4] by mastery
constexpr UINT FLAG_SINGLE = 0x10, FLAG_SHOOTER = 0x20, FLAG_MASS_AT_EXPERT = 0x40, FLAG_LOCATION = 0x80;

constexpr INT32 COLUMNS = 17;
constexpr INT32 NATIVE_SHADE_SLOTS = 19; // the game's shading function keeps at most 19 hexes (Inferno)
// Combat_BattleShadows (same repo, v12) splices 0x493A20: a call with more than 19 hexes is drawn with its own
// 187-hex save buffer (its "PortDraw"), and the game's later calls (end of aiming, battle action) take them off again.
constexpr INT32 BATTLE_SHADOWS_PORT_DRAW = 12; // first version known to draw more than 19 hexes

// Spells whose arm in castSpell is "put the effect on the stack" (army::applySpell 0x444610), and the damage
// spells whose damage is effect[mastery] + power * spell power. Only these can get an area or "all targets" from
// the JSON; other spells keep the game's way (their arms do special things), unless cast_by_erm is "1".
const INT32 STATUS_SPELLS[] = {27, 28, 29, 30, 31, 32, 33, 34, 36, 41, 42, 44, 45, 46, 48,
                               49, 50, 51, 52, 53, 54, 55, 56, 58, 60, 61, 62, 70, 73, 74};
const INT32 DAMAGE_SPELLS[] = {15, 16, 17, 18, 20, 21, 22, 23, 24, 25, 26, 57};
const INT32 SINGLE_DAMAGE_SPELLS[] = {15, 16, 17, 18, 57}; // their arms hit the one target stack

template <size_t N> bool InList(const INT32 (&list)[N], INT32 value)
{
    return std::find(list, list + N, value) != list + N;
}

BYTE *SpellRaw(INT32 spell)
{
    return reinterpret_cast<BYTE *>(H3Spell::Get()) + 0x88 * spell;
}
template <typename T> T &At(void *base, UINT offset)
{
    return *reinterpret_cast<T *>(reinterpret_cast<BYTE *>(base) + offset);
}

const char *GeneralText(UINT offset)
{
    const UINT holder = *reinterpret_cast<const UINT *>(TEXTS);
    if (!holder)
        return "";
    const UINT texts = *reinterpret_cast<const UINT *>(holder + 0x20);
    const char *text = texts ? *reinterpret_cast<const char *const *>(texts + offset) : nullptr;
    return text ? text : "";
}

INT32 Random(INT32 low, INT32 high)
{
    return FASTCALL_2(INT32, fn::RANDOM_RANGE, low, high);
}

bool IsQuick(H3CombatManager *combat)
{
    return THISCALL_1(BOOL8, IS_QUICK, combat) != 0;
}

INT32 HeroMastery(H3CombatManager *combat, H3Hero *hero, INT32 spell)
{
    return hero ? THISCALL_3(INT32, SPELL_MASTERY, hero, spell, At<INT32>(combat, CM_LAND)) : 0;
}

// The same rule as the game's "does this spell need a target" (0x59E360) plus "location" spells.
bool NeedsAim(INT32 spell, INT32 mastery)
{
    const UINT32 flags = At<UINT32>(SpellRaw(spell), SP_FLAGS);
    if (flags & (FLAG_SINGLE | FLAG_LOCATION))
        return true;
    if ((flags & FLAG_MASS_AT_EXPERT) && mastery <= 2)
        return true;
    return (flags & FLAG_SHOOTER) && mastery <= 1;
}

INT32 DefaultRadius(INT32 spell)
{
    switch (spell)
    {
    case 20: // Frost Ring (the game leaves the middle hex out)
    case 21: // Fireball
    case 23: // Meteor Shower
        return 1;
    case 22: // Inferno
        return 2;
    default:
        return 0;
    }
}

// ----------------------------------------------------------------------------------------------------------------
// Hexes and targets
// ----------------------------------------------------------------------------------------------------------------
INT32 HexDistance(H3CombatManager *combat, INT32 from, INT32 to)
{
    // Which rows are shifted right is read from the drawn hex positions (as Combat_BattleShadows does).
    const bool evenRowsShiftedRight = combat->squares[1].left > combat->squares[COLUMNS + 1].left;
    const auto axialQ = [evenRowsShiftedRight](INT32 hex) {
        const INT32 column = hex % COLUMNS;
        const INT32 row = hex / COLUMNS;
        const INT32 odd = row & 1;
        return evenRowsShiftedRight ? column - (row + odd) / 2 : column - (row - odd) / 2;
    };
    const INT32 dq = axialQ(to) - axialQ(from);
    const INT32 dr = to / COLUMNS - from / COLUMNS;
    return (std::abs(dq) + std::abs(dr) + std::abs(dq + dr)) / 2;
}

bool FieldHex(INT32 hex)
{
    // Columns 0 and 16 are the heroes' edges (war machines stand there, nothing is aimed at them).
    if (hex < 0 || hex >= BATTLE_HEXES)
        return false;
    const INT32 column = hex % COLUMNS;
    return column > 0 && column < COLUMNS - 1;
}

H3CombatCreature *LiveStackAt(H3CombatManager *combat, INT32 hex)
{
    if (hex < 0 || hex >= BATTLE_HEXES)
        return nullptr;
    H3CombatCreature *stack = combat->squares[hex].GetCreature();
    return stack && stack->numberAlive > 0 ? stack : nullptr;
}

// 0..100: the game's chance that the spell takes on the stack (0 = immune). The game's own side rule (enemy
// spells only on enemies, ...) is left out here: cast_target decides the side.
INT32 TakeChance(H3CombatManager *combat, INT32 spell, INT32 casterSide, H3CombatCreature *stack, INT32 casterKind)
{
    const double factor = THISCALL_7(double, RESIST, combat, spell, casterSide, stack, 1, 1, casterKind);
    const INT32 chance = INT32(factor * 100.0);
    return chance < 0 ? 0 : chance > 100 ? 100 : chance;
}

bool SideFits(INT32 target, INT32 casterSide, const H3CombatCreature *stack)
{
    switch (target)
    {
    case TARGET_ENEMY:
        return stack->side != casterSide;
    case TARGET_OWN:
        return stack->side == casterSide;
    default:
        return true;
    }
}

bool IsTarget(H3CombatManager *combat, const CastPlan &plan, INT32 spell, INT32 casterSide, H3CombatCreature *stack,
              INT32 casterKind, INT32 *chanceOut = nullptr)
{
    if (!stack || stack->numberAlive <= 0 || !SideFits(plan.target, casterSide, stack))
        return false;
    const INT32 chance = TakeChance(combat, spell, casterSide, stack, casterKind);
    if (chanceOut)
        *chanceOut = chance;
    return chance > 0;
}

// The hexes in the radius around the centre (all columns: stacks on the edges are found too).
std::vector<INT32> AreaHexes(H3CombatManager *combat, INT32 center, INT32 radius)
{
    std::vector<INT32> area;
    if (center < 0 || center >= BATTLE_HEXES)
        return area;
    for (INT32 hex = 0; hex < BATTLE_HEXES; ++hex)
        if (HexDistance(combat, center, hex) <= radius)
            area.push_back(hex);
    return area;
}

std::vector<INT32> StackHexes(H3CombatManager *combat, const H3CombatCreature *stack)
{
    std::vector<INT32> hexes;
    for (INT32 hex = 0; hex < BATTLE_HEXES; ++hex)
        if (combat->squares[hex].GetCreature() == stack)
            hexes.push_back(hex);
    return hexes;
}

// Can the plan be aimed at this hex?
bool ValidAt(H3CombatManager *combat, const CastPlan &plan, INT32 spell, INT32 hex, INT32 casterSide,
             INT32 casterKind)
{
    if (hex < 0 || hex >= BATTLE_HEXES)
        return false;
    if (plan.location)
        return FieldHex(hex); // a hex spell (like the game's Land Mine / Fireball): any hex of the field
    return IsTarget(combat, plan, spell, casterSide, LiveStackAt(combat, hex), casterKind);
}

struct Target
{
    H3CombatCreature *stack;
    INT32 number; // 0..41 (as !!BM)
    INT32 chance; // 0..100
};

// Every stack the cast reaches: all valid stacks (instant), or those with a hex in the radius (aimed).
std::vector<Target> CollectTargets(H3CombatManager *combat, const CastPlan &plan, INT32 spell, INT32 center,
                                   INT32 casterSide, INT32 casterKind)
{
    std::vector<Target> targets;
    std::vector<INT32> area;
    H3CombatCreature *only = nullptr;
    if (plan.mode == MODE_TARGETED)
    {
        if (plan.radius == 0 && !plan.location)
        {
            only = LiveStackAt(combat, center);
            if (!only)
                return targets;
        }
        else
            area = AreaHexes(combat, center, plan.radius);
    }
    for (INT32 side = 0; side < 2; ++side)
        for (INT32 i = 0; i < combat->heroMonCount[side] && i < 21; ++i)
        {
            H3CombatCreature *stack = &combat->stacks[side][i];
            if (only && stack != only)
                continue;
            if (plan.mode == MODE_TARGETED && !only)
            {
                bool inside = false;
                for (INT32 hex : area)
                    if (combat->squares[hex].GetCreature() == stack)
                    {
                        inside = true;
                        break;
                    }
                if (!inside)
                    continue;
            }
            INT32 chance = 0;
            if (IsTarget(combat, plan, spell, casterSide, stack, casterKind, &chance))
                targets.push_back({stack, side * 21 + i, chance});
        }
    return targets;
}

// ----------------------------------------------------------------------------------------------------------------
// Aiming: shadow and outlines
// ----------------------------------------------------------------------------------------------------------------
std::vector<H3CombatCreature *> litStacks; // outlines switched on by this plugin

bool UpdateContours(const std::vector<H3CombatCreature *> &wanted)
{
    bool changed = false;
    for (H3CombatCreature *stack : litStacks)
        if (std::find(wanted.begin(), wanted.end(), stack) == wanted.end() &&
            THISCALL_2(BOOL8, SET_CONTOUR, stack, BOOL8(0)))
            changed = true;
    for (H3CombatCreature *stack : wanted)
        if (THISCALL_2(BOOL8, SET_CONTOUR, stack, BOOL8(1)))
            changed = true;
    litStacks = wanted;
    return changed;
}

// The version of Combat_BattleShadows, asked through its own ERM function (whatever its file is called); 0 = none.
INT32 BattleShadowsVersion()
{
    if (!Era::FireEvent)
        return 0;
    INT32 saved[10];
    for (INT32 i = 1; i < 10; ++i)
        saved[i] = Era::x[i];
    Era::x[1] = 0;
    Era::FireEvent("BattleShadow_Debug", nullptr, 0); // x1 = its version
    const INT32 version = Era::x[1];
    for (INT32 i = 1; i < 10; ++i)
        Era::x[i] = saved[i];
    return version;
}

// How many hexes one shadow may have: all of them when Combat_BattleShadows takes the game's shading function,
// else the game's 19 (more would write past the game's save buffer).
INT32 ShadeLimit()
{
    static INT32 version = -1;
    if (version < 0)
    {
        version = BattleShadowsVersion();
        if (version >= BATTLE_SHADOWS_PORT_DRAW)
            Log("Aiming shadows: Combat_BattleShadows v%d found, any radius is drawn in full", version);
        else if (version > 0)
            Log("Aiming shadows: Combat_BattleShadows v%d is too old for more than 19 hexes (radius 2)", version);
        else
            Log("Aiming shadows: no Combat_BattleShadows, at most 19 hexes (radius 2) are drawn");
    }
    return version >= BATTLE_SHADOWS_PORT_DRAW && ByteAt(SHADE_HEXES) == 0xE9 ? BATTLE_HEXES : NATIVE_SHADE_SLOTS;
}

void Shade(H3CombatManager *combat, INT32 anchor, const std::vector<INT32> &hexes)
{
    H3Vector<INT32> vector;
    for (INT32 hex : hexes)
        vector.Add(hex);
    THISCALL_4(void, SHADE_HEXES, combat, anchor, &vector, BOOL8(1));
}

void ShowAim(H3CombatManager *combat, const CastPlan &plan, INT32 spell, INT32 hex, INT32 casterSide,
             INT32 casterKind)
{
    std::vector<INT32> shade;     // stacks' hexes first, then the rest of the area (the game keeps only 19)
    std::vector<INT32> shadeRest;
    std::vector<H3CombatCreature *> outline;
    if (plan.radius == 0 && !plan.location)
    {
        H3CombatCreature *stack = LiveStackAt(combat, hex);
        if (stack)
        {
            for (INT32 stackHex : StackHexes(combat, stack))
                if (FieldHex(stackHex))
                    shade.push_back(stackHex);
            outline.push_back(stack);
        }
    }
    else
    {
        for (INT32 areaHex : AreaHexes(combat, hex, plan.radius))
        {
            H3CombatCreature *stack = LiveStackAt(combat, areaHex);
            const bool target = stack && IsTarget(combat, plan, spell, casterSide, stack, casterKind);
            if (stack && !target)
                continue; // the spell does nothing to it: no shadow there, no outline
            if (target && std::find(outline.begin(), outline.end(), stack) == outline.end())
                outline.push_back(stack);
            if (FieldHex(areaHex))
                (stack ? shade : shadeRest).push_back(areaHex);
        }
        // nearest first, so a cut (more than 19 hexes without Combat_BattleShadows) keeps the middle of the area
        std::stable_sort(shadeRest.begin(), shadeRest.end(), [combat, hex](INT32 a, INT32 b) {
            return HexDistance(combat, hex, a) < HexDistance(combat, hex, b);
        });
        shade.insert(shade.end(), shadeRest.begin(), shadeRest.end());
    }
    const INT32 limit = ShadeLimit();
    if (INT32(shade.size()) > limit)
        shade.resize(limit);
    Shade(combat, hex, shade);
    if (UpdateContours(outline))
        THISCALL_7(void, REDRAW, combat, 1, 1, 0, 0, 1, 0);
}

void HideAim(H3CombatManager *combat, INT32 hex)
{
    Shade(combat, hex, std::vector<INT32>());
    if (UpdateContours(std::vector<H3CombatCreature *>()))
        THISCALL_7(void, REDRAW, combat, 1, 1, 0, 0, 1, 0);
}

// ----------------------------------------------------------------------------------------------------------------
// The effect
// ----------------------------------------------------------------------------------------------------------------
// The rolls and hits of this plugin go through the same ERM triggers as the game's own spells when the scripts (or
// Combat_MvBattleErm, same repo) have them: !?FU(MVB_OnSpellResist), !?FU(MVB_OnSpellDamage) and the stacks set
// with MVB_SetSpellNullify. x7 (the "site") is 100 for this plugin (Combat_MvBattleErm numbers its own from 1).
constexpr INT32 MVB_SITE = 100;
constexpr UINT ST_COUNT = 0x4C, ST_HEALTH_LOST = 0x58, ST_FLAGS = 0x84, ST_HIT_POINTS = 0xC0;
constexpr UINT FLAG_CLONE = 0x800000;

// true = the spell takes (the stack did not resist)
bool RollTakes(INT32 spell, INT32 number, INT32 chance, INT32 casterKind, INT32 casterSide)
{
    const INT32 roll = Random(1, 100);
    bool resisted = roll > chance;
    const INT32 args[8] = {spell, number, resisted ? 1 : 0, 100 - chance, roll, casterKind, MVB_SITE, casterSide};
    INT32 results[16];
    if (CallErmFunction("MVB_OnSpellResist", args, 8, results))
        resisted = results[2] != 0;
    return !resisted;
}

// MVB_GetSpellNullify is a plugin function of Combat_MvBattleErm: asked through its event, x1 in, x2 out.
bool SpellNullified(INT32 number)
{
    if (!Era::FireEvent)
        return false;
    const INT32 saved1 = Era::x[1];
    const INT32 saved2 = Era::x[2];
    Era::x[1] = number;
    Era::x[2] = 0;
    Era::FireEvent("MVB_GetSpellNullify", nullptr, 0);
    const bool on = Era::x[2] != 0;
    Era::x[1] = saved1;
    Era::x[2] = saved2;
    return on;
}

// What army::Damage would kill (a Clone stack loses all).
INT32 KilledBy(H3CombatCreature *stack, INT32 damage)
{
    const INT32 count = At<INT32>(stack, ST_COUNT);
    if (At<UINT32>(stack, ST_FLAGS) & FLAG_CLONE)
        return count;
    const INT32 hitPoints = At<INT32>(stack, ST_HIT_POINTS);
    if (hitPoints <= 0 || damage <= 0)
        return 0;
    const INT64 killed = (INT64(damage) + At<INT32>(stack, ST_HEALTH_LOST)) / hitPoints;
    return INT32(killed < count ? killed : count);
}

struct LastCast
{
    INT32 spell = -1;
    std::vector<Target> targets;
} lastCast;

void ApplyStatus(H3CombatManager *combat, INT32 spell, INT32 mastery, INT32 power, INT32 casterKind, INT32 casterSide,
                 H3Hero *hero, const std::vector<Target> &targets)
{
    std::memset(combat->massSpellTarget, 0, sizeof(combat->massSpellTarget));
    H3CombatCreature *last = nullptr;
    INT32 count = 0;
    for (const Target &t : targets)
    {
        if (!RollTakes(spell, t.number, t.chance, casterKind, casterSide))
            continue; // resisted
        THISCALL_5(void, APPLY_SPELL, t.stack, spell, power, mastery, hero);
        if (t.stack->sideIndex >= 0 && t.stack->sideIndex < 20)
            combat->massSpellTarget[t.stack->side][t.stack->sideIndex] = 1;
        last = t.stack;
        ++count;
    }
    if (!count)
        return;
    THISCALL_4(void, CAST_LOG, combat, casterKind, spell, count == 1 ? last : nullptr);
    const INT32 animation = At<INT32>(SpellRaw(spell), SP_ANIMATION);
    if (animation >= 0)
        THISCALL_4(void, SHOW_MASS_SPELL, combat, combat->massSpellTarget, animation, BOOL8(0));
}

void ApplyDamage(H3CombatManager *combat, INT32 spell, INT32 mastery, INT32 power, INT32 casterKind, INT32 casterSide,
                 H3Hero *hero, const std::vector<Target> &targets)
{
    BYTE *raw = SpellRaw(spell);
    const INT32 base = reinterpret_cast<INT32 *>(raw + SP_EFFECT)[mastery & 3] + At<INT32>(raw, SP_POWER) * power;
    std::memset(combat->massSpellTarget, 0, sizeof(combat->massSpellTarget));
    H3CombatCreature *last = nullptr;
    INT32 count = 0, lastDamage = 0, lastKilled = 0;
    const BOOL8 single = targets.size() == 1;
    for (const Target &t : targets)
    {
        if (!RollTakes(spell, t.number, t.chance, casterKind, casterSide))
            continue;
        H3Hero *targetHero = THISCALL_1(H3Hero *, OWNER_HERO, t.stack);
        INT32 damage = THISCALL_7(INT32, MODIFY_DAMAGE, combat, base, spell, hero, targetHero, t.stack, single);
        bool nullify = SpellNullified(t.number);
        const INT32 args[7] = {spell, t.number, damage, nullify ? 1 : 0, casterSide, KilledBy(t.stack, damage),
                               MVB_SITE};
        INT32 results[16];
        if (CallErmFunction("MVB_OnSpellDamage", args, 7, results))
        {
            nullify = results[3] != 0;
            if (!nullify && results[2] != damage)
                damage = results[2] > 0 ? results[2] : 0;
        }
        // A nullified hit: the spell's animation still plays on the stack; it loses nothing and does not flinch.
        lastDamage = nullify ? 0 : damage;
        lastKilled = nullify ? 0 : THISCALL_2(INT32, STACK_DAMAGE, t.stack, damage);
        if (t.stack->sideIndex >= 0 && t.stack->sideIndex < 20)
            combat->massSpellTarget[t.stack->side][t.stack->sideIndex] = 1;
        last = t.stack;
        ++count;
    }
    if (!count)
        return;
    if (count == 1)
        THISCALL_6(void, DAMAGE_LOG, combat, At<const char *>(raw, SP_NAME), 1, lastDamage, last, lastKilled);
    else if (!IsQuick(combat) && combat->dlg)
    {
        // as Death Ripple: "The spell does %d damage."
        const INT32 shown = THISCALL_7(INT32, MODIFY_DAMAGE, combat, base, spell, hero, static_cast<H3Hero *>(nullptr),
                                       static_cast<H3CombatCreature *>(nullptr), BOOL8(0));
        char text[512];
        std::snprintf(text, sizeof(text), GeneralText(0x2F0), shown);
        THISCALL_4(void, LOG_TEXT, combat->dlg, text, 1, 0);
    }
    const INT32 animation = At<INT32>(raw, SP_ANIMATION);
    if (animation >= 0)
        THISCALL_4(void, SHOW_MASS_SPELL, combat, combat->massSpellTarget, animation, BOOL8(1));
    THISCALL_7(void, REDRAW, combat, 1, 0, 0, 0, 1, 0);
    THISCALL_1(void, REMOVE_DEAD, combat);
}

void ApplyErm(H3CombatManager *combat, INT32 spell, INT32 mastery, INT32 power, INT32 hex, INT32 casterKind,
              INT32 casterSide, H3Hero *hero)
{
    const INT32 args[8] = {spell,
                           casterSide,
                           casterKind,
                           mastery,
                           power,
                           hex,
                           INT32(lastCast.targets.size()),
                           hero ? INT32(hero->id) : -1};
    if (!CallErmFunction("MVS_OnBattleCast", args, 8, nullptr))
    {
        static bool logged = false;
        if (!logged)
        {
            logged = true;
            Log("Spell %d was cast, but no script has !?FU(MVS_OnBattleCast): nothing happened", spell);
        }
        return;
    }
    THISCALL_7(void, REDRAW, combat, 1, 0, 0, 0, 1, 0);
    THISCALL_1(void, REMOVE_DEAD, combat);
}

bool ErmFunctionExists(const char *name)
{
    return Era::GetAssocVarIntValue && Era::GetAssocVarIntValue(name) > 0;
}

// ----------------------------------------------------------------------------------------------------------------
// Hooks
// ----------------------------------------------------------------------------------------------------------------
struct PendingCast
{
    UINT frame = 0; // castSpell's ebp: the plan belongs to that call only
    CastPlan plan;
} pending;

// Book description (0x59BDA0, [ebp+0Ch] = spell): the game adds "X damage" for damage spells from the table's
// power/effect. "book_damage": "0" leaves it out (the Multiverse mod writes its own numbers for spells 81+).
_LHF_(HookBookDamageLine)
{
    const INT32 spell = *reinterpret_cast<const INT32 *>(c->ebp + 0xC);
    const JsonSpell *json = FindJsonSpell(spell);
    if (!json || json->bookDamage != 0)
        return EXEC_DEFAULT;
    c->return_address = BOOK_DAMAGE_SKIP;
    return NO_EXEC_DEFAULT;
}

// Safety net behind HookBookDamageLine (v6). The whole description function: when it is done, the text of a
// "book_damage": "0" spell is cut back to the spell's own description (the text !!SS:D set). So no line stays
// after it, whoever added it: the game itself (when the hook above could not go in, e.g. another patch changed
// those bytes) or another plugin that writes its own damage line and jumps past the game's one.
// The popup for a spell the mouse is only over (compact = 1) is left alone.
H3String *__stdcall HookBookDescription(HiHook *hook, void *book, H3String *out, INT32 spell, H3Hero *hero,
                                        INT32 compact)
{
    H3String *result = THISCALL_5(H3String *, hook->GetDefaultFunc(), book, out, spell, hero, compact);
    if (!out || !hero || (compact & 0xFF) || spell < 0 || spell >= TableSize())
        return result;
    const JsonSpell *json = FindJsonSpell(spell);
    if (!json || json->bookDamage != 0)
        return result;
    const char *text = out->String();
    const UINT length = out->Length();
    if (!text || !length)
        return result;
    BYTE *raw = SpellRaw(spell);
    UINT keep = 0; // the longest of the four descriptions (by mastery) the text starts with
    for (UINT m = 0; m < 4; ++m)
    {
        const char *description = At<const char *>(raw, SP_DESCRIPTION + m * 4);
        if (!description)
            continue;
        const UINT n = UINT(std::strlen(description));
        if (n > keep && n <= length && std::strncmp(text, description, n) == 0)
            keep = n;
    }
    if (!keep || keep >= length)
        return result;
    static bool logged[MAX_SPELLS] = {};
    if (!logged[spell])
    {
        logged[spell] = true;
        Log("book text of spell %d: %u characters after its description removed (\"book_damage\": \"0\")", spell,
            length - keep);
    }
    const std::string copy(text, keep); // a copy: the game's assign must not read from the buffer it replaces
    THISCALL_3(H3String *, STRING_ASSIGN, out, copy.c_str(), UINT(copy.size()));
    return result;
}

// Spell book: spells 70+ that the hero can use, after the game's 0..69.
_LHF_(HookBookList)
{
    BYTE *book = reinterpret_cast<BYTE *>(c->esi);
    H3Hero *hero = At<H3Hero *>(book, 0x64);
    if (!hero)
        return EXEC_DEFAULT;
    const INT32 use = At<INT32>(book, 0x68);       // 0 cast in battle, 1 cast on the map, 2 only look (hero screen)
    const INT32 schoolTab = At<INT32>(book, 0x70); // 1/2/4/8 one school, 0xF all
    const UINT32 bookFlags = At<UINT32>(book, 0x74); // page: 1 battle spells, 2 adventure spells
    const INT32 land = At<INT32>(book, 0x6C);
    // A spell whose effect a script makes is only offered when that script is there (else the mana would be spent
    // for nothing), unless the JSON says "in_book": "1" itself: then the modder's script takes the spell another way
    // (the Multiverse mod: its BG0 trigger takes the "cast at once" action of spells 81+ and casts them itself).
    const bool battleScript = ErmFunctionExists("MVS_OnBattleCast");
    const bool mapScript = ErmFunctionExists("MVS_OnAdventureCast");
    void *list = reinterpret_cast<void *>(c->ebp - 0x44);
    for (INT32 spell = HERO_SPELL_BYTES; spell < TableSize(); ++spell)
    {
        BYTE *raw = SpellRaw(spell);
        const INT32 school = At<INT32>(raw, SP_SCHOOL);
        if (!(school & schoolTab) || !(At<UINT32>(raw, SP_FLAGS) & bookFlags))
            continue;
        if (!HeroUsable(hero, spell) || !HasGraphics(spell))
            continue;
        const JsonSpell *json = FindJsonSpell(spell);
        const INT32 inBook = json ? json->inBook : -1;
        if (inBook == 0 || (inBook < 0 && spell >= FIRST_JSON_SPELL))
            continue;
        if (inBook == 2)
        {
            // Only to look at: not in the battle book, and on the adventure map only on the page where the game
            // does not cast it (a battle spell there gets the game's "only in combat").
            if (use == 0 || (use == 1 && (At<UINT32>(raw, SP_FLAGS) & 2)))
                continue;
        }
        else if (use == 1 && !mapScript && (At<UINT32>(raw, SP_FLAGS) & 2))
            continue; // an adventure map spell with no script to cast it (battle-only ones get "only in combat")
        else if (use == 0 && !battleScript && inBook != 1)
        {
            const INT32 mastery = THISCALL_3(INT32, SPELL_MASTERY, hero, spell, land);
            if (PlanCast(spell, mastery, false).apply == APPLY_ERM)
                continue;
        }
        struct Entry
        {
            INT32 spell;
            INT32 school;
            INT32 mastery;
        } entry;
        entry.spell = spell;
        entry.school = schoolTab == 0xF ? THISCALL_2(INT32, BOOK_SCHOOL, hero, school) : schoolTab;
        entry.mastery = THISCALL_3(INT32, SPELL_MASTERY, hero, spell, land);
        INT32 *end = *reinterpret_cast<INT32 **>(c->ebp - 0x3C);
        THISCALL_4(void, VECTOR_INSERT, list, end, 1, &entry);
    }
    return EXEC_DEFAULT; // the game goes on with the new end of the list
}

// initiateSpell, after the mastery is known: [ebp+8] = mastery, [ebp+0Ch] = creature cast, ebx = spell.
_LHF_(HookSelectSpell)
{
    H3CombatManager *combat = reinterpret_cast<H3CombatManager *>(c->esi);
    const INT32 spell = c->ebx;
    const INT32 mastery = *reinterpret_cast<INT32 *>(c->ebp + 8);
    const INT32 creature = *reinterpret_cast<INT32 *>(c->ebp + 0xC);
    if (!combat || spell < 0 || spell >= TableSize())
        return EXEC_DEFAULT;
    const CastPlan plan = PlanCast(spell, mastery, creature == 1);
    if (!plan.plugin)
        return EXEC_DEFAULT;
    if (plan.mode == MODE_INSTANT)
    {
        At<INT32>(combat, CM_ACTION) = creature == 1 ? 10 : 1;
        At<INT32>(combat, CM_ACTION_SPELL) = spell;
        At<INT32>(combat, CM_ACTION_HEX) = -1;
        c->return_address = SELECT_END;
        return NO_EXEC_DEFAULT;
    }
    const INT32 side = combat->currentActiveSide;
    bool any = false;
    for (INT32 hex = 0; hex < BATTLE_HEXES && !any; ++hex)
        any = ValidAt(combat, plan, spell, hex, side, creature == 1 ? 1 : 0);
    litStacks.clear();
    c->return_address = any ? SELECT_AIM_ANY : SELECT_NO_TARGET;
    return NO_EXEC_DEFAULT;
}

// Mouse over a hex while aiming. Returns the hex when the spell can go there, else -1.
// __fastcall with one argument: the hook gets ecx (the hex) and edx (unused).
INT32 __stdcall HookAimHover(HiHook *hook, INT32 hex, INT32 edx)
{
    H3CombatManager *combat = H3CombatManager::Get();
    if (!combat)
        return FASTCALL_2(INT32, hook->GetDefaultFunc(), hex, edx);
    const INT32 spell = At<INT32>(combat, CM_ACTION_SPELL);
    const bool creature = At<INT32>(combat, CM_ACTION) == 10;
    if (spell < 0 || spell >= TableSize())
        return FASTCALL_2(INT32, hook->GetDefaultFunc(), hex, edx);
    const INT32 side = combat->currentActiveSide;
    const INT32 mastery = HeroMastery(combat, combat->hero[side], spell);
    const CastPlan plan = PlanCast(spell, mastery, creature);
    if (!plan.plugin || plan.mode != MODE_TARGETED)
        return FASTCALL_2(INT32, hook->GetDefaultFunc(), hex, edx);

    void *mouse = *reinterpret_cast<void **>(MOUSE);
    const INT32 casterKind = creature ? 1 : 0;
    if (ValidAt(combat, plan, spell, hex, side, casterKind))
    {
        if (mouse)
            THISCALL_3(void, SET_CURSOR, mouse, spell + 1, 3); // the spell cursor (the game shows frame 0 for type 3)
        THISCALL_4(void, SPELL_HINT, combat, spell, hex, 1);
        ShowAim(combat, plan, spell, hex, side, casterKind);
        return hex;
    }
    if (mouse)
        THISCALL_3(void, SET_CURSOR, mouse, 0, 2); // "not here"
    THISCALL_4(void, BAD_HEX_HINT, combat, spell, GeneralText(0x60), hex);
    THISCALL_2(void, CLEAR_HIGHLIGHT, combat, 1);
    HideAim(combat, hex);
    return -1;
}

// The game's "can this spell be cast at this hex" (aiming, "is there any target", the AI).
INT32 __stdcall HookCanCastAt(HiHook *hook, H3CombatManager *combat, INT32 spell, INT32 mastery, INT32 hex,
                              INT32 side, INT32 a5, INT32 creatureCast)
{
    if (combat && spell >= 0 && spell < TableSize())
    {
        const CastPlan plan = PlanCast(spell, mastery, creatureCast != 0);
        if (plan.plugin)
            return ValidAt(combat, plan, spell, hex, side, creatureCast ? 1 : 0) ? 1 : 0;
    }
    return THISCALL_7(BOOL8, hook->GetDefaultFunc(), combat, spell, mastery, hex, side, a5, creatureCast);
}

// castSpell, before the game looks for the one target stack. ebx = combat; [ebp+8] spell, [ebp+0Ch] hex,
// [ebp+10h] caster kind, [ebp-44h] mastery.
_LHF_(HookCastBeforeTarget)
{
    pending.frame = 0;
    const INT32 spell = *reinterpret_cast<INT32 *>(c->ebp + 8);
    const INT32 hex = *reinterpret_cast<INT32 *>(c->ebp + 0xC);
    const INT32 casterKind = *reinterpret_cast<INT32 *>(c->ebp + 0x10);
    const INT32 mastery = *reinterpret_cast<INT32 *>(c->ebp - 0x44);
    if (spell < 0 || spell >= TableSize())
        return EXEC_DEFAULT;
    const CastPlan plan = PlanCast(spell, mastery, casterKind == 1);
    if (!plan.plugin || plan.apply == APPLY_NATIVE)
        return EXEC_DEFAULT;
    if (plan.apply == APPLY_NATIVE_SINGLE)
    {
        // The game's own arm for one stack, also when the game would have cast it on everybody (mass at expert).
        if (hex < 0 || hex >= BATTLE_HEXES)
            return EXEC_DEFAULT;
        c->return_address = CAST_FIND_TARGET;
        return NO_EXEC_DEFAULT;
    }
    pending.frame = UINT(c->ebp);
    pending.plan = plan;
    c->return_address = CAST_NO_TARGET; // no single target: no resistance roll by the game, no Magic Mirror
    return NO_EXEC_DEFAULT;
}

// castSpell, after mana, the hero's casting animation and the sound: the spell's own arm.
_LHF_(HookCastSwitch)
{
    if (!pending.frame || pending.frame != UINT(c->ebp))
        return EXEC_DEFAULT;
    const CastPlan plan = pending.plan;
    pending.frame = 0;
    H3CombatManager *combat = reinterpret_cast<H3CombatManager *>(c->ebx);
    const INT32 spell = *reinterpret_cast<INT32 *>(c->ebp + 8);
    const INT32 hex = *reinterpret_cast<INT32 *>(c->ebp + 0xC);
    const INT32 casterKind = *reinterpret_cast<INT32 *>(c->ebp + 0x10);
    const INT32 power = *reinterpret_cast<INT32 *>(c->ebp + 0x1C); // spell power (duration) as the game made it
    const INT32 mastery = *reinterpret_cast<INT32 *>(c->ebp - 0x44);
    H3Hero *hero = *reinterpret_cast<H3Hero **>(c->ebp - 0x14);
    const INT32 side = combat->currentActiveSide;

    lastCast.spell = spell;
    lastCast.targets = CollectTargets(combat, plan, spell, plan.mode == MODE_TARGETED ? hex : -1, side, casterKind);
    switch (plan.apply)
    {
    case APPLY_STATUS:
        ApplyStatus(combat, spell, mastery, power, casterKind, side, hero, lastCast.targets);
        break;
    case APPLY_DAMAGE:
        ApplyDamage(combat, spell, mastery, power, casterKind, side, hero, lastCast.targets);
        break;
    default:
        ApplyErm(combat, spell, mastery, power, plan.mode == MODE_TARGETED ? hex : -1, casterKind, side, hero);
        break;
    }
    c->return_address = CAST_END;
    return NO_EXEC_DEFAULT;
}

// Adventure map: spells 70+ (and cast_by_erm ones) go to !?FU(MVS_OnAdventureCast). esi = hero, edi = mastery.
_LHF_(HookMapCast)
{
    const INT32 spell = *reinterpret_cast<INT32 *>(c->ebp + 8);
    H3Hero *hero = reinterpret_cast<H3Hero *>(c->esi);
    if (!hero || spell < 0 || spell >= TableSize())
        return EXEC_DEFAULT;
    const JsonSpell *json = FindJsonSpell(spell);
    if (spell < HERO_SPELL_BYTES && !(json && json->castByErm))
        return EXEC_DEFAULT;
    const INT32 land = THISCALL_1(INT32, HERO_LAND, hero);
    const INT32 cost = THISCALL_4(INT32, SPELL_COST, hero, spell, static_cast<void *>(nullptr), land);
    const INT32 args[5] = {spell, INT32(hero->id), c->edi, cost, 1};
    INT32 results[16] = {};
    if (CallErmFunction("MVS_OnAdventureCast", args, 5, results))
    {
        if (results[4] == 1)
            THISCALL_2(void, REMOVE_MANA, hero, cost);
    }
    else
    {
        // No script function: the mana goes as with x5 = 1 (a script may do the effect elsewhere, e.g. in !?MG1,
        // as the mod's Recall does for spell 4 with "cast_by_erm").
        THISCALL_2(void, REMOVE_MANA, hero, cost);
        static bool told = false;
        if (!told)
        {
            told = true;
            Log("Spell %d was cast on the adventure map and no script has !?FU(MVS_OnAdventureCast): only the mana "
                "was spent (the game's own effect is off by \"cast_by_erm\")",
                spell);
        }
    }
    c->return_address = MAP_CAST_END;
    return NO_EXEC_DEFAULT;
}

// ----------------------------------------------------------------------------------------------------------------
// ERM functions
// ----------------------------------------------------------------------------------------------------------------
// !!FU(MVS_GetCastTarget):P(n)/?(stack 0..41)/?(hex)/?(chance 0..100);   n = 0 .. (x7 of MVS_OnBattleCast) - 1
void __stdcall OnGetCastTarget(Era::TEvent *)
{
    const INT32 n = Era::x[1];
    Era::x[2] = Era::x[3] = -1;
    Era::x[4] = 0;
    if (n < 0 || n >= INT32(lastCast.targets.size()))
        return;
    const Target &t = lastCast.targets[n];
    Era::x[2] = t.number;
    Era::x[3] = t.stack ? t.stack->position : -1;
    Era::x[4] = t.chance;
}

// !!FU(MVS_CastInfo):P(spell)/(mastery 0..3)/?(by plugin 0/1)/?(mode 1 instant, 2 aimed)/?(radius)/
//                    ?(target 1 enemy, 2 own, 3 all)/?(how: 0 game, 1 game one stack, 2 status, 3 damage, 4 ERM);
void __stdcall OnCastInfo(Era::TEvent *)
{
    const INT32 spell = Era::x[1];
    INT32 mastery = Era::x[2];
    mastery = mastery < 0 ? 0 : mastery > 3 ? 3 : mastery;
    CastPlan plan;
    if (spell >= 0 && spell < TableSize())
        plan = PlanCast(spell, mastery, false);
    Era::x[3] = plan.plugin ? 1 : 0;
    Era::x[4] = plan.mode;
    Era::x[5] = plan.radius;
    Era::x[6] = plan.target;
    Era::x[7] = plan.apply;
}

// !!FU(MVS_CanTarget):P(spell)/(mastery)/(caster side 0/1)/(stack 0..41)/?(1 = the spell would reach it)/?(chance);
// During a battle only. Uses the same rules as aiming (side, immunity).
void __stdcall OnCanTarget(Era::TEvent *)
{
    Era::x[5] = 0;
    Era::x[6] = 0;
    H3CombatManager *combat = H3CombatManager::Get();
    const INT32 spell = Era::x[1];
    const INT32 number = Era::x[4];
    if (!combat || !combat->dlg || spell < 0 || spell >= TableSize() || number < 0 || number > 41)
        return;
    INT32 mastery = Era::x[2];
    mastery = mastery < 0 ? 0 : mastery > 3 ? 3 : mastery;
    CastPlan plan = PlanCast(spell, mastery, false);
    if (!plan.plugin)
    {
        // the game's own side rule: from the spell's type
        const INT32 type = At<INT32>(SpellRaw(spell), SP_TYPE);
        plan.target = type < 0 ? TARGET_ENEMY : type > 0 ? TARGET_OWN : TARGET_ALL;
    }
    H3CombatCreature *stack = &combat->stacks[number / 21][number % 21];
    INT32 chance = 0;
    Era::x[5] = IsTarget(combat, plan, spell, Era::x[3] ? 1 : 0, stack, 0, &chance) ? 1 : 0;
    Era::x[6] = chance;
}

bool CastHooksReady()
{
    const UINT needed = HOOK_SELECT | HOOK_AIM | HOOK_CAST;
    return (hookBits & needed) == needed;
}
} // namespace

// ----------------------------------------------------------------------------------------------------------------
CastPlan PlanCast(INT32 spell, INT32 mastery, bool creatureCaster)
{
    CastPlan plan;
    if (spell < 0 || spell >= TableSize() || !CastHooksReady())
        return plan;
    mastery = mastery < 0 ? 0 : mastery > 3 ? 3 : mastery;
    const JsonSpell *json = FindJsonSpell(spell);
    const bool changed = json && json->ChangesCasting();
    // Spells 0..69 are the game's own unless the JSON changes how they are cast. Creatures' own spell abilities
    // (creature casters, spells 0..80) always stay the game's.
    if (spell < HERO_SPELL_BYTES && !changed)
        return plan;
    if (creatureCaster && spell < FIRST_JSON_SPELL)
        return plan;

    BYTE *raw = SpellRaw(spell);
    const UINT32 flags = At<UINT32>(raw, SP_FLAGS);
    plan.plugin = true;
    plan.location = (flags & FLAG_LOCATION) != 0;
    plan.mode = json && json->castMode != MODE_NATIVE ? json->castMode
                : NeedsAim(spell, mastery)            ? MODE_TARGETED
                                                      : MODE_INSTANT;
    plan.radius = json && json->radius[mastery] >= 0 ? json->radius[mastery] : DefaultRadius(spell);
    if (json && json->castTarget != TARGET_NATIVE)
        plan.target = json->castTarget;
    else
    {
        const INT32 type = At<INT32>(raw, SP_TYPE);
        plan.target = type < 0 ? TARGET_ENEMY : type > 0 ? TARGET_OWN : TARGET_ALL;
    }

    // cast_target also writes H3Spell::type, so the game's own one-stack arm (and its resistance roll) follows it.
    const bool oneStack = plan.mode == MODE_TARGETED && plan.radius == 0 && !plan.location;
    if ((json && json->castByErm) || spell >= FIRST_JSON_SPELL)
        plan.apply = APPLY_ERM;
    else if (!changed)
    {
        // Spells 70..80 without cast keys: the plugin only lists and aims them; the game's own arm does the rest
        // (as for !!BG:A1 S70 from a script). Cast at once, the arm would have no stack: the plugin's effect then.
        plan.apply = plan.mode == MODE_TARGETED   ? APPLY_NATIVE
                     : InList(STATUS_SPELLS, spell) ? APPLY_STATUS
                                                    : APPLY_ERM;
    }
    else if (InList(STATUS_SPELLS, spell))
        plan.apply = oneStack ? APPLY_NATIVE_SINGLE : APPLY_STATUS;
    else if (InList(DAMAGE_SPELLS, spell))
        plan.apply = oneStack && InList(SINGLE_DAMAGE_SPELLS, spell) ? APPLY_NATIVE_SINGLE : APPLY_DAMAGE;
    else if (spell >= HERO_SPELL_BYTES)
        plan.apply = APPLY_ERM; // creature spells 71..80 as hero spells: the script makes the effect
    else
    {
        // The game's arm does something special (summons, obstacles, Dispel, Teleport, ...): keep the game's way.
        static bool logged[HERO_SPELL_BYTES] = {};
        if (!logged[spell])
        {
            logged[spell] = true;
            Log("Spell %d: cast_mode / cast_target / radius only work for effect and damage spells "
                "(or with \"cast_by_erm\": \"1\"); it stays the game's",
                spell);
        }
        return CastPlan();
    }
    return plan;
}

void InstallCastHooks(PatcherInstance *pi)
{
    // battle: the four places must all be there, or none is used
    const bool select = CodeMatches(SELECT_SWITCH, "8D 43 F6 83 F8 3B") &&
                        CodeMatches(SELECT_AIM_ANY, "8B 45 0C 8B 3D 14 88 69 00") &&
                        CodeMatches(SELECT_NO_TARGET, "8B 0D C4 5D 6A 00") &&
                        CodeMatches(SELECT_END, "8B 0D B0 92 69 00");
    const bool aim = CodeMatches(AIM_HOVER, "55 8B EC 83 EC 0C") || ByteAt(AIM_HOVER) == 0xE9;
    const bool cast = CodeMatches(CAST_BEFORE_TARGET, "8B 45 0C 85 C0 7C 35") &&
                      CodeMatches(CAST_FIND_TARGET, "8B 4D 10 8B 55 0C") && CodeMatches(CAST_NO_TARGET, "33 FF") &&
                      CodeMatches(CAST_SWITCH, "8B 55 08 8D 42 F6") && CodeMatches(CAST_END, "8D BB D4 54 00 00");
    if (select && aim && cast)
    {
        if (pi->WriteLoHook(SELECT_SWITCH, HookSelectSpell))
            hookBits |= HOOK_SELECT;
        if (pi->WriteHiHook(AIM_HOVER, SPLICE_, FASTCALL_, HookAimHover))
            hookBits |= HOOK_AIM;
        if (pi->WriteLoHook(CAST_BEFORE_TARGET, HookCastBeforeTarget) && pi->WriteLoHook(CAST_SWITCH, HookCastSwitch))
            hookBits |= HOOK_CAST;
    }
    else
        Log("  battle cast hooks skipped (spell book choice %d, aiming %d, castSpell %d match): spells cast as the "
            "game does it, spells 70+ are not listed in the battle book",
            select ? 1 : 0, aim ? 1 : 0, cast ? 1 : 0);

    if (CastHooksReady() &&
        (CodeMatches(CAN_CAST_AT, "55 8B EC 51 8B 55 10") || ByteAt(CAN_CAST_AT) == 0xE9) &&
        pi->WriteHiHook(CAN_CAST_AT, SPLICE_, THISCALL_, HookCanCastAt))
        hookBits |= HOOK_CAN_CAST;

    // spell book: spells 70+ (only when they can also be cast)
    if (CastHooksReady() && CodeMatches(BOOK_LIST_END, "8B 4D C4 8B 7D C0") &&
        CodeMatches(VECTOR_INSERT, "55 8B EC 83 EC 0C") && pi->WriteLoHook(BOOK_LIST_END, HookBookList))
        hookBits |= HOOK_BOOK;
    else
        Log("  spell book hook skipped: spells 70+ are not listed in the game's spell book");

    if (CodeMatches(MAP_CAST_SWITCH, "8B 45 08 83 F8 09") && CodeMatches(MAP_CAST_END, "5F 5E 5B 8B E5 5D C2 04 00") &&
        pi->WriteLoHook(MAP_CAST_SWITCH, HookMapCast))
        hookBits |= HOOK_MAP;
    else
        Log("  adventure map cast hook skipped");
}

void InstallBookTextHook(PatcherInstance *pi)
{
    // Another plugin (Interface_SpellsDescription) hooks 0x59BFB3 just before: it writes its own line and jumps past
    // the game's one, or goes on to here. Both work together.
    const bool line =
        CodeMatches(BOOK_DAMAGE_LINE, "8B 46 0C F6 C4 02") && pi->WriteLoHook(BOOK_DAMAGE_LINE, HookBookDamageLine);
    if (!line)
        Log("  book damage line hook skipped (those bytes are changed): the text is cut afterwards instead");
    // v6: the safety net. The function start is the game's own one, or already a jump of another hook (patcher_x86
    // puts its own hook after that one).
    const bool whole = (CodeMatches(BOOK_DESCRIPTION, "55 8B EC 6A FF") || CodeMatches(BOOK_DESCRIPTION, "E9")) &&
                       CodeMatches(STRING_ASSIGN, "55 8B EC 53 56") &&
                       pi->WriteHiHook(BOOK_DESCRIPTION, SPLICE_, THISCALL_, HookBookDescription);
    if (!whole)
        Log("  book description hook skipped");
    if (line || whole)
        hookBits |= HOOK_BOOK_TEXT;
    else
        Log("  \"book_damage\" has no effect: neither book text hook could go in");
}

void RegisterCastFunctions()
{
    Era::RegisterHandler(OnGetCastTarget, "MVS_GetCastTarget");
    Era::RegisterHandler(OnCastInfo, "MVS_CastInfo");
    Era::RegisterHandler(OnCanTarget, "MVS_CanTarget");
}
} // namespace mvs
