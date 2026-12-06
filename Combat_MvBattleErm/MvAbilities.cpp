// Creature abilities for any stack: spells like Faerie Dragons, resurrection like Archangels, mass spells like
// Enchanters, less spell damage like Golems.
#include "MvCore.h"
#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace mvb
{
namespace
{
constexpr INT32 MAX_CREATURE_TYPES = 4096;
constexpr INT32 FAERIE_DRAGON = 134;
constexpr INT32 SANTA_GREMLIN = 173; // WoG: casts like a Faerie Dragon
constexpr INT32 ARCHANGEL = 13;
constexpr INT32 ENCHANTER = 136;
constexpr INT32 UNLIMITED_CHARGES = 999999;

// ------------------------------------------------------------------------------------------------
// The game's creature spells
// ------------------------------------------------------------------------------------------------
// Which creature casts what is decided by its type in four tables (WoG made them longer for its own creatures):
// "can it cast on this hex" (0x4473E0, at 0x447462), the cast itself (0x447F80, at 0x44823F), the status bar text
// (0x4923C0, at 0x492A50) and the AI (0x421400, at 0x42146A). The plugin sends a stack with an ability to the
// Faerie Dragon's or the Archangel's entry of each table, or to "nothing" when the ability was taken away.
// Faerie Dragons get a random offensive spell each turn (0x447230 from the table at 0x63B850, called at 0x46511E)
// that F casts (0x4755E7) or the cursor offers on enemies (0x47602C); spell power = 5 per dragon (0x44836D).
// Archangels resurrect 100 hit points per angel (0x447050, 0x4470F0, 0x4482D3), once (spell charges, stack+0xDC).
// Enchanters cast a random mass spell (table 0x6608B8) at expert level with power 3 when their side's counter
// (combat+0x132A0, +1 each round) is above 2 (0x4650E3 -> 0x447D00).
constexpr UINT CAN_CAST_DISPATCH = 0x447462;  // "mov eax,[esi+34h]; lea ecx,[eax-0Dh]": esi caster, edi target, ebx hex
constexpr UINT CAN_CAST_FAERIE = 0x44756E;
constexpr UINT CAN_CAST_ARCHANGEL = 0x44748E; // after its own type test
constexpr UINT CAN_CAST_NO = 0x4476F2;
constexpr UINT CAST_DISPATCH = 0x44823F;      // "mov eax,[esi+34h]; mov edx,[esi+0DCh]": esi caster, [ebp+8] hex
constexpr UINT CAST_ARCHANGEL = 0x44826A;
constexpr UINT CAST_DONE = 0x4483DD;
constexpr UINT CAST_HIT_POINTS = 0x4482D3;    // "lea eax,[eax+eax*4]" x2, "shl eax,2": angels * 100
constexpr UINT CAST_HIT_POINTS_NEXT = 0x4482DC;
constexpr UINT HINT_DISPATCH = 0x492A50;      // "mov edi,[ebx+34h]; add edi,-0Dh": ebx caster, eax hex, esi side
constexpr UINT HINT_FAERIE = 0x492B31;
constexpr UINT HINT_ARCHANGEL = 0x492A6E;
constexpr UINT HINT_NONE = 0x492E3B;
constexpr UINT AI_DISPATCH = 0x42146A;        // "mov ecx,[eax+34h]; add ecx,-0Dh": eax caster
constexpr UINT AI_ARCHANGEL = 0x421484;
constexpr UINT AI_FAERIE = 0x4214BA;
constexpr UINT AI_NONE = 0x4214D5;
constexpr UINT AI_RESURRECT_TYPE = 0x4211AD;  // in 0x421180: "mov eax,[edi+34h]; mov [ebp-10h],esi", then 13 or 51
constexpr UINT AI_RESURRECT_TYPE_NEXT = 0x4211B3;
constexpr UINT F_KEY_TYPE = 0x4755E7;         // "cmp ecx,86h": ecx = type of the stack whose turn it is
constexpr UINT CURSOR_TARGET_SIDE = 0x476058; // "cmp ecx,[esi+132C0h]": edi caster, [ebp+8] hex, ecx target side
constexpr UINT CURSOR_CAST = 0x476044;        // returns cursor 0x14 (cast)
constexpr UINT TURN_START_TYPE = 0x4650CD;    // "mov eax,[ebx+34h]; sub eax,3Dh": ebx stack, esi combat
constexpr UINT TURN_START_NEXT = 0x4653E2;

constexpr UINT CAN_CAST = 0x4473E0;           // (stack, hex) -> BOOL8
constexpr UINT RESURRECT_AMOUNT = 0x447050;   // (caster, corpse) -> creatures
constexpr UINT CAN_RESURRECT_AT = 0x4470F0;   // (caster, hex) -> BOOL8: corpse hexes (cursor 0x4761D8)
constexpr UINT CORPSE_AT = 0x5A3FD0;          // (combat, side, hex, 1 = creature) -> stack with dead creatures there
constexpr UINT SPELLS_ALLOWED = 0x41FA10;     // (combat, side, 0) -> BOOL8
constexpr UINT CAST_SPELL = 0x5A0140;         // (combat, spell, hex, casterKind 1 = creature, -1, level, power)
constexpr UINT SPELL_USEFUL = 0x4477A0;       // fastcall (spell, stack) -> BOOL8 (the Enchanters' test)
constexpr UINT CREATURE_NAME = 0x43FE20;      // fastcall (type, count) -> name
constexpr UINT ADD_LOG_TEXT = 0x4729D0;       // (combat dialog, text, 1, 0)
constexpr UINT CREATURE_TABLE = 0x6747B0;     // pointer: 0x74 bytes per type, +0x68 spell charges
constexpr UINT SPELL_TABLE = 0x687FA8;        // pointer: 0x88 bytes per spell, +0 < 0 offensive, +0x10 name
constexpr UINT FAERIE_SPELLS = 0x63B850;      // {spell, weight}..., -1
constexpr UINT ENCHANTER_SPELLS = 0x6608B8;   // {spell, weight}..., -1
constexpr UINT READY_TEXT_ONE = 0x660AD0;     // "The %s readies %s (press F to cast)"
constexpr UINT READY_TEXT_MANY = 0x660AAC;
constexpr UINT SIDE_IS_HUMAN = 0x54A4;        // combat + side: BOOL8
constexpr UINT ROUND = 0x13D6C;               // combat: round 0+
constexpr UINT SPELL_CHARGES = 0xDC;          // stack (info.spellCharges): casts left
constexpr UINT READY_SPELL = 0x4E0;           // stack: the Faerie Dragon's spell
constexpr UINT HYPNOTIZED = 0x288;            // stack: duration of spell 60 (it then fights for the other side)
constexpr UINT TOWN = 0x74;                   // stack (info.town)
constexpr UINT LEVEL = 0x78;                  // stack (info.level, 0..6)
constexpr UINT LIVING = 0x10;                 // creature flag "alive": living (not undead, elemental, golem...)
constexpr UINT NO_BODY = 0x400000 | 0x800000 | 0x10000000; // summoned, cloned, sacrificed
constexpr INT32 ARROW_TOWER = 149;

// Shooters. Blocked by an enemy next to it (0x4691E0, asked by every "can shoot" place, 0x442610 and its copies,
// unless the hero wears the Bow of the Sharpshooter); half damage over 10 hexes (0x4671E0: not Sharpshooters,
// towers, Golden Bow) or across castle walls (0x4670F0: not Mages, Enchanters, Sharpshooters, towers). Area shots by
// type at 0x43F729: Magogs' fireball (0x43F735), Liches' death cloud (0x43FB27, WoG: also Dracolich), else one
// target (0x43FA31); the AI weighs area shots by the same types (0x41ED57) and counts who would be hit (0x41EF93).
constexpr UINT ENEMY_NEXT_TO = 0x4691E0;      // (combat, stack, hex, flag) -> BOOL8
constexpr UINT WALL_PENALTY = 0x4670F0;       // (combat, shooter, fromHex, toHex) -> BOOL8
constexpr UINT RANGE_PENALTY = 0x4671E0;      // (combat, shooter, target) -> BOOL8
constexpr UINT SHOT_KIND = 0x43F729;          // "mov eax,[esi+34h]; cmp eax,2Dh": esi shooter, edi target, ebx 0
constexpr UINT SHOT_FIREBALL = 0x43F735;
constexpr UINT SHOT_PHYSICAL = 0x43F870;      // the fireball's hits without its animation ([ebp-14h] = -1)
constexpr UINT SHOT_SINGLE = 0x43FA31;
constexpr UINT SHOT_DEATH_CLOUD = 0x43FB27;
constexpr UINT AI_AREA_SHOT = 0x41ED57;       // "mov eax,[eax+34h]; cmp eax,2Dh": eax shooter
constexpr UINT AI_AREA_SHOT_NEXT = 0x41ED6D;  // [ebp-0Dh] = 1 for an area shooter
constexpr UINT AI_AREA_HIT = 0x41EF93;        // "mov eax,[edi+84h]": edi shooter, esi stack, [ebp-14h] centre hex
constexpr UINT AI_AREA_HIT_YES = 0x41EFC4;
constexpr UINT AI_AREA_HIT_NO = 0x41EFEF;
constexpr UINT SECOND_HEX = 0x4463C0;         // (stack) -> its other hex
constexpr UINT FIRE_IMMUNE = 0x4000;
// The flight of a shot (0x43EFE0): Enchanters (type 136) draw their ray of light (0x5A00F0 -> 0x467990 with the DEFs
// c20spx0..4 chosen by angle) and the flight ends there; other shooters fly a straight ray (flag 0x800, Titans) or
// their missile DEF (stack+0x168, 0x43F2F6).
constexpr UINT SHOT_FLIGHT_TYPE = 0x43F205;   // "mov ecx,[ebx+34h]; mov [ebp-10h],eax": ebx shooter, [ebp+8] target
constexpr UINT SHOT_FLIGHT_ENCHANTER = 0x43F213;
constexpr UINT SHOT_FLIGHT_OTHERS = 0x43F23D;
constexpr UINT SHOT_FLIGHT_END = 0x43F22A;    // the function's own way out (after the Enchanters' ray)
constexpr UINT MISSILE_DEF = 0x168;           // stack: its loaded missile DEF
constexpr UINT SHOOTS_RAY = 0x800;

// Resurrection and Animate Dead (and Sacrifice, whose target is looked for as Resurrection's, 0x5A3FD0) are refused
// by 0x5A83A0 when their hit points are fewer than one creature of the target has (0x5A881C), and the Archangels
// count whole creatures only (0x447050). The raising itself (0x5A7870) already works with parts: the top creature
// comes back with the hit points that are left over.
constexpr UINT RAISE_CHECK = 0x5A881C;        // "cmp [edi+0C0h],esi; jle 5A88A2": edi target, esi hit points
constexpr UINT RAISE_CHECK_OK = 0x5A88A2;
constexpr UINT RAISE_CHECK_NO = 0x5A8824;     // "not on this one" (fld 0, return)
constexpr UINT RAISE_BY_CREATURE = 0x1C;      // [ebp+1Ch] in 0x5A83A0: 1 = a creature casts (the one whose turn it is)

// Spell damage by creature type (0x44B180, fastcall damage, spell, type): Golems take less (32: 1/2, 33: 1/4,
// 116: 15%, 117: 5%), elementals double from some spells. 0x5A7BF0 calls it for the real damage (WoG's MR
// wrapper at 0x5A7C3B, edi = stack); the AI calls it for estimates without a stack.
constexpr UINT SPELL_DAMAGE_TYPE = 0x44B180;
constexpr UINT SPELL_DAMAGE_TARGET = 0x5A7C33; // "mov ecx,[edi+34h]; mov edx,esi; push ecx; mov ecx,eax"
constexpr UINT SPELL_DAMAGE_AFTER = 0x5A7C40;  // "mov ecx,[ebp-10h]; push edi; push esi; push eax"

enum Kind : INT32
{
    KIND_DEFAULT = 0, // the game decides
    KIND_FAERIE = 1,
    KIND_ARCHANGEL = 2,
    KIND_BLOCKED = -1, // its own ability was taken away
};

struct SpellChoice
{
    INT32 spell;
    INT32 weight;
};

// "Unset" values fall back to the creature type's setting, then to the game's numbers.
struct CasterSetting
{
    INT32 on = -1;      // 1, 0, -1 unset
    INT32 power = 0;    // per creature, 0 unset (5)
    INT32 charges = 0;  // casts per battle, 0 unset (the Faerie Dragon's), -1 unlimited
    INT32 level = 0;    // 1..3, 0 unset (2)
    std::vector<SpellChoice> spells; // empty = unset (the Faerie Dragon's table)
};

struct ResurrectSetting
{
    INT32 on = -1;
    INT32 hitPoints = 0; // per creature, 0 = 100
    INT32 charges = 0;   // 0 = the Archangel's, -1 unlimited
    INT32 target = 0;    // 0 living (as Archangels), 1 undead and non-living, 2 war machines, 3 own town, 4 the list
    INT32 levelMax = 0;  // 1..: creature levels up to this one (as shown, 1..7), 0 = all
    std::vector<INT32> units; // target 4
};

struct EnchanterSetting // always at expert level, so the spells are mass spells as the Enchanters' are
{
    INT32 on = -1;
    INT32 power = 0;    // = duration, 0 unset (3)
    INT32 interval = 0; // rounds, 0 unset (3)
    std::vector<SpellChoice> spells;
};

CasterSetting stackCaster[STACK_IDS];
ResurrectSetting stackResurrect[STACK_IDS];
EnchanterSetting stackEnchanter[STACK_IDS];
INT32 stackSpellReduce[STACK_IDS]; // %, -1 unset
enum Trait : INT32
{
    TRAIT_CLOSE_SHOT,
    TRAIT_NO_RANGE_PENALTY,
    TRAIT_NO_WALL_PENALTY,
    TRAIT_AREA_SHOT, // 0 one target, 1 fire, 2 death cloud, 3 physical
    TRAIT_ENCHANTER_MISSILE,
    TRAIT_COUNT
};
INT32 stackTrait[TRAIT_COUNT][STACK_IDS]; // -1 unset
std::map<INT32, INT32> typeTrait[TRAIT_COUNT];
std::map<INT32, CasterSetting> typeCaster;
std::map<INT32, ResurrectSetting> typeResurrect;
std::map<INT32, EnchanterSetting> typeEnchanter;
std::map<INT32, INT32> typeSpellReduce;

bool chargesReady[STACK_IDS];  // casts set for this battle
INT32 enchantCounter[STACK_IDS]; // rounds counted since the last mass spell
INT32 enchantRound[STACK_IDS];   // last round counted (-1 none)
std::vector<H3CombatCreature *> spellDamageStacks; // 0x5A7BF0 can be nested by WoG's MR triggers
bool partialSpells = true;    // heroes' Resurrection, Animate Dead, Sacrifice
bool partialCreatures = true; // Archangels and stacks given their ability

INT32 Clamp(INT32 value, INT32 low, INT32 high)
{
    return value < low ? low : value > high ? high : value;
}

bool ValidType(INT32 type)
{
    return type >= 0 && type < MAX_CREATURE_TYPES;
}

INT32 TypeOf(const H3CombatCreature *stack)
{
    return Field<INT32>(stack, st::TYPE);
}

INT32 IdOf(const H3CombatCreature *stack)
{
    const INT32 id = StackId(stack);
    return id >= 0 && id < STACK_IDS ? id : -1;
}

template <typename T> const T *TypeSetting(const std::map<INT32, T> &settings, INT32 type)
{
    const auto it = settings.find(type);
    return it == settings.end() ? nullptr : &it->second;
}

// The side a stack fights for (hypnotized stacks for the other one), as the game works it out (0x447400).
INT32 FightingSide(const H3CombatCreature *stack)
{
    const INT32 side = Field<INT32>(stack, st::SIDE);
    return Field<INT32>(stack, HYPNOTIZED) ? 1 - side : side;
}

INT32 TypeCharges(INT32 type)
{
    const UINT8 *table = reinterpret_cast<const UINT8 *>(IntAt(CREATURE_TABLE));
    return table ? *reinterpret_cast<const INT32 *>(table + type * 0x74 + 0x68) : 0;
}

const UINT8 *SpellEntry(INT32 spell)
{
    const UINT8 *table = reinterpret_cast<const UINT8 *>(IntAt(SPELL_TABLE));
    return table && spell >= 0 && spell < 128 ? table + spell * 0x88 : nullptr;
}

UINT32 SpellFlags(INT32 spell)
{
    const UINT8 *entry = SpellEntry(spell);
    return entry ? *reinterpret_cast<const UINT32 *>(entry + 0xC) : 0;
}

// Spells a stack can cast at one target the way Faerie Dragons do: battle spells, not the ones that need empty
// hexes, two targets or that summon (quicksand .. earthquake, resurrection, animate dead, sacrifice, teleport,
// remove obstacle, the elementals).
bool CasterSpellOk(INT32 spell)
{
    if (spell < 0 || spell >= 70 || !(SpellFlags(spell) & 0x1))
        return false;
    return !(spell >= 10 && spell <= 14) && spell != 38 && spell != 39 && spell != 40 && spell != 63 && spell != 64;
}

// The Enchanters' kind: battle spells that become mass spells at expert level (flags 0x1 and 0x40).
bool EnchanterSpellOk(INT32 spell)
{
    return spell >= 0 && spell < 70 && (SpellFlags(spell) & 0x41) == 0x41;
}

std::vector<SpellChoice> GameSpellTable(UINT address)
{
    std::vector<SpellChoice> spells;
    const INT32 *pair = reinterpret_cast<const INT32 *>(address);
    for (INT32 i = 0; i < 64 && pair[0] >= 0; ++i, pair += 2)
        spells.push_back(SpellChoice{pair[0], pair[1]});
    return spells;
}

// ------------------------------------------------------------------------------------------------
// Settings as they apply to one stack
// ------------------------------------------------------------------------------------------------
struct CasterNow
{
    INT32 on;
    INT32 power, charges, level;
    std::vector<SpellChoice> spells;
};

// The stack's setting when it has one (on 1 or 0), else its creature type's: all values come from that one.
template <typename T> const T *SettingFor(const T *stackSettings, const std::map<INT32, T> &typeSettings,
                                          const H3CombatCreature *stack)
{
    const INT32 id = IdOf(stack);
    if (id >= 0 && stackSettings[id].on >= 0)
        return &stackSettings[id];
    return TypeSetting(typeSettings, TypeOf(stack));
}

CasterNow CasterFor(const H3CombatCreature *stack)
{
    CasterNow now{-1, 0, 0, 0, {}};
    if (const CasterSetting *s = SettingFor(stackCaster, typeCaster, stack))
        now = CasterNow{s->on, s->power, s->charges, s->level, s->spells};
    if (now.power <= 0)
        now.power = 5;
    if (now.level <= 0)
        now.level = 2;
    if (now.spells.empty())
        now.spells = GameSpellTable(FAERIE_SPELLS);
    return now;
}

struct ResurrectNow
{
    INT32 on;
    INT32 hitPoints, charges, target, levelMax;
    std::vector<INT32> units;
};

ResurrectNow ResurrectFor(const H3CombatCreature *stack)
{
    ResurrectNow now{-1, 0, 0, 0, 0, {}};
    if (const ResurrectSetting *s = SettingFor(stackResurrect, typeResurrect, stack))
        now = ResurrectNow{s->on, s->hitPoints, s->charges, s->target, s->levelMax, s->units};
    if (now.hitPoints <= 0)
        now.hitPoints = 100;
    return now;
}

struct EnchanterNow
{
    INT32 on;
    INT32 power, interval;
    std::vector<SpellChoice> spells;
};

EnchanterNow EnchanterFor(const H3CombatCreature *stack)
{
    EnchanterNow now{-1, 0, 0, {}};
    if (const EnchanterSetting *s = SettingFor(stackEnchanter, typeEnchanter, stack))
        now = EnchanterNow{s->on, s->power, s->interval, s->spells};
    if (now.power <= 0)
        now.power = 3;
    if (now.interval <= 0)
        now.interval = 3;
    if (now.spells.empty())
        now.spells = GameSpellTable(ENCHANTER_SPELLS);
    return now;
}

template <typename T> INT32 OnSetting(const T *stackSettings, const std::map<INT32, T> &typeSettings,
                                      const H3CombatCreature *stack)
{
    const T *s = SettingFor(stackSettings, typeSettings, stack);
    return s ? s->on : -1;
}

bool NativeFaerie(INT32 type)
{
    return type == FAERIE_DRAGON || type == SANTA_GREMLIN;
}

// Which of the game's creature spells this stack uses now. A stack with both abilities resurrects.
Kind KindOf(const H3CombatCreature *stack)
{
    if (!stack)
        return KIND_DEFAULT;
    const INT32 resurrect = OnSetting(stackResurrect, typeResurrect, stack);
    const INT32 caster = OnSetting(stackCaster, typeCaster, stack);
    if (resurrect == 1)
        return KIND_ARCHANGEL;
    if (caster == 1)
        return KIND_FAERIE;
    const INT32 type = TypeOf(stack);
    if ((type == ARCHANGEL && resurrect == 0) || (NativeFaerie(type) && caster == 0))
        return KIND_BLOCKED;
    return KIND_DEFAULT;
}

INT32 ChargesValue(INT32 setting, INT32 donorType)
{
    if (setting < 0)
        return UNLIMITED_CHARGES;
    return setting > 0 ? setting : TypeCharges(donorType);
}

// Casts for this battle, once: the setting, else the stack's own (Faerie Dragons, Archangels), else the donor's.
void PrepareCharges(H3CombatCreature *stack)
{
    const INT32 id = IdOf(stack);
    if (id < 0 || chargesReady[id])
        return;
    const Kind kind = KindOf(stack);
    if (kind != KIND_FAERIE && kind != KIND_ARCHANGEL)
        return;
    chargesReady[id] = true;
    const INT32 type = TypeOf(stack);
    if (kind == KIND_FAERIE)
    {
        const INT32 setting = CasterFor(stack).charges;
        if (setting || !NativeFaerie(type))
            Field<INT32>(stack, SPELL_CHARGES) = ChargesValue(setting, FAERIE_DRAGON);
    }
    else
    {
        const INT32 setting = ResurrectFor(stack).charges;
        if (setting || type != ARCHANGEL)
            Field<INT32>(stack, SPELL_CHARGES) = ChargesValue(setting, ARCHANGEL);
    }
}

INT32 PickSpell(const std::vector<SpellChoice> &spells, INT32 freeParam)
{
    INT32 total = 0;
    for (const SpellChoice &c : spells)
        total += (std::max)(c.weight, 0);
    if (total <= 0)
        return spells.empty() ? -1 : spells[0].spell;
    INT32 roll = BattleRandom(0, total - 1, freeParam);
    for (const SpellChoice &c : spells)
    {
        roll -= (std::max)(c.weight, 0);
        if (roll < 0)
            return c.spell;
    }
    return spells.back().spell;
}

std::string FormatTwo(const char *format, const char *first, const char *second)
{
    std::string text;
    INT32 n = 0;
    for (const char *p = format; p && *p; ++p)
    {
        if (p[0] == '%' && p[1] == 's')
        {
            const char *value = n++ == 0 ? first : second;
            text += value ? value : "";
            ++p;
        }
        else
            text += *p;
    }
    return text;
}

void AddLog(H3CombatManager *combat, const std::string &text)
{
    if (Field<void *>(combat, cm::DLG))
        THISCALL_4(void, ADD_LOG_TEXT, Field<void *>(combat, cm::DLG), text.c_str(), 1, 0);
}

// 0x447230 for any stack: a new spell from its list, and the game's message to a human player.
void ReadySpell(H3CombatManager *combat, H3CombatCreature *stack)
{
    if (!Field<INT32>(stack, SPELL_CHARGES))
        return;
    const CasterNow caster = CasterFor(stack);
    const INT32 spell = PickSpell(caster.spells, RandomParam(IdOf(stack), RANDOM_CASTER_SPELL));
    if (spell < 0)
        return;
    Field<INT32>(stack, READY_SPELL) = spell;
    const INT32 side = FightingSide(stack);
    if (THISCALL_1(BOOL8, fn::IS_HIDDEN_BATTLE, combat) || !Field<BOOL8>(combat, SIDE_IS_HUMAN + side))
        return;
    const UINT8 *entry = SpellEntry(spell);
    const INT32 count = Field<INT32>(stack, st::COUNT);
    const char *name = FASTCALL_2(const char *, CREATURE_NAME, TypeOf(stack), count);
    const char *spellName = entry ? *reinterpret_cast<const char *const *>(entry + 0x10) : "";
    const char *format = reinterpret_cast<const char *>(count == 1 ? READY_TEXT_ONE : READY_TEXT_MANY);
    AddLog(combat, FormatTwo(format, name, spellName));
}

// 0x447D00 for one stack with its own spells, duration and level.
bool EnchanterCast(H3CombatManager *combat, H3CombatCreature *stack, const EnchanterNow &setting)
{
    const INT32 side = Field<INT32>(combat, cm::ACTIVE_SIDE);
    if (!THISCALL_3(BOOL8, SPELLS_ALLOWED, combat, side, 0))
        return false;
    std::vector<SpellChoice> usable;
    for (const SpellChoice &c : setting.spells)
    {
        const UINT8 *entry = SpellEntry(c.spell);
        if (!entry || c.weight <= 0 || !EnchanterSpellOk(c.spell))
            continue;
        const INT32 targetSide = *reinterpret_cast<const INT32 *>(entry) < 0 ? 1 - side : side;
        bool any = false;
        for (INT32 i = 0; i < SIDE_STACKS && !any; ++i)
        {
            H3CombatCreature *target = LiveStack(combat, targetSide * SIDE_STACKS + i);
            any = target && FASTCALL_2(BOOL8, SPELL_USEFUL, c.spell, target);
        }
        if (any)
            usable.push_back(c);
    }
    if (usable.empty())
        return false;
    const INT32 spell = PickSpell(usable, RandomParam(IdOf(stack), RANDOM_ENCHANTER_SPELL));
    // The Enchanters' own animation is their straight shot (group 15); others use casting (18) or attack (12).
    H3LoadedDef *def = Field<H3LoadedDef *>(stack, st::DEF);
    const INT32 group = DefGroupFrames(def, 15) > 0 ? 15 : DefGroupFrames(def, 18) > 0 ? 18 : 12;
    PlayStackGroup(combat, stack, group, 0, true);
    THISCALL_7(void, CAST_SPELL, combat, spell, -1, 1, -1, 3, setting.power); // as 0x447F70
    return true;
}

// ------------------------------------------------------------------------------------------------
// Hooks
// ------------------------------------------------------------------------------------------------
int __stdcall HookCanCastDispatch(LoHook *, HookContext *c)
{
    MVB_FIRST_CALL("HookCanCastDispatch");
    switch (KindOf(reinterpret_cast<H3CombatCreature *>(c->esi)))
    {
    case KIND_FAERIE:
        c->return_address = CAN_CAST_FAERIE;
        return NO_EXEC_DEFAULT;
    case KIND_ARCHANGEL:
        c->return_address = CAN_CAST_ARCHANGEL;
        return NO_EXEC_DEFAULT;
    case KIND_BLOCKED:
        c->return_address = CAN_CAST_NO;
        return NO_EXEC_DEFAULT;
    default:
        return EXEC_DEFAULT;
    }
}

int __stdcall HookCastDispatch(LoHook *, HookContext *c)
{
    MVB_FIRST_CALL("HookCastDispatch");
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->esi);
    const Kind kind = KindOf(stack);
    if (kind == KIND_DEFAULT)
        return EXEC_DEFAULT;
    --Field<INT32>(stack, SPELL_CHARGES); // as the game does right after this place
    if (kind == KIND_ARCHANGEL)
    {
        c->return_address = CAST_ARCHANGEL;
        return NO_EXEC_DEFAULT;
    }
    if (kind == KIND_FAERIE)
    {
        // 0x44835E with the stack's own power and level (WoG's 0x44836D counts Faerie Dragons only).
        const CasterNow caster = CasterFor(stack);
        const INT32 hex = *reinterpret_cast<INT32 *>(c->ebp + 8);
        const INT32 power = Field<INT32>(stack, st::COUNT) * caster.power;
        if (hex >= 0 && hex < HEXES)
            THISCALL_7(void, CAST_SPELL, H3CombatManager::Get(), Field<INT32>(stack, READY_SPELL), hex, 1, -1,
                       caster.level, power);
    }
    c->return_address = CAST_DONE;
    return NO_EXEC_DEFAULT;
}

int __stdcall HookCastHitPoints(LoHook *, HookContext *c)
{
    MVB_FIRST_CALL("HookCastHitPoints");
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->esi);
    if (KindOf(stack) != KIND_ARCHANGEL)
        return EXEC_DEFAULT;
    c->eax = Field<INT32>(stack, st::COUNT) * ResurrectFor(stack).hitPoints;
    c->return_address = CAST_HIT_POINTS_NEXT;
    return NO_EXEC_DEFAULT;
}

int __stdcall HookHintDispatch(LoHook *, HookContext *c)
{
    MVB_FIRST_CALL("HookHintDispatch");
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->ebx);
    const Kind kind = KindOf(stack);
    if (kind == KIND_DEFAULT)
        return EXEC_DEFAULT;
    c->edi = TypeOf(stack) - 13; // what the skipped instructions leave
    c->return_address = kind == KIND_FAERIE ? HINT_FAERIE : kind == KIND_ARCHANGEL ? HINT_ARCHANGEL : HINT_NONE;
    return NO_EXEC_DEFAULT;
}

int __stdcall HookAiDispatch(LoHook *, HookContext *c)
{
    MVB_FIRST_CALL("HookAiDispatch");
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->eax);
    const Kind kind = KindOf(stack);
    if (kind == KIND_DEFAULT)
        return EXEC_DEFAULT;
    c->ecx = TypeOf(stack) - 13;
    c->return_address = kind == KIND_FAERIE ? AI_FAERIE : kind == KIND_ARCHANGEL ? AI_ARCHANGEL : AI_NONE;
    return NO_EXEC_DEFAULT;
}

int __stdcall HookAiResurrectType(LoHook *, HookContext *c)
{
    MVB_FIRST_CALL("HookAiResurrectType");
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->edi);
    if (KindOf(stack) != KIND_ARCHANGEL)
        return EXEC_DEFAULT;
    *reinterpret_cast<INT32 *>(c->ebp - 0x10) = c->esi;
    c->eax = ARCHANGEL; // the AI's resurrection plan (0x421180) for this stack
    c->return_address = AI_RESURRECT_TYPE_NEXT;
    return NO_EXEC_DEFAULT;
}

int __stdcall HookFKeyType(LoHook *, HookContext *c)
{
    MVB_FIRST_CALL("HookFKeyType");
    // The stack is combat + 0x54CC + index * 0x548, index worked out in edx (0x4755DD).
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->ebx + c->edx * 8 + cm::STACKS);
    const Kind kind = KindOf(stack);
    if (kind == KIND_FAERIE)
        c->ecx = FAERIE_DRAGON;
    else if (kind == KIND_BLOCKED || kind == KIND_ARCHANGEL)
        c->ecx = 0;
    return EXEC_DEFAULT;
}

int __stdcall HookCursorTargetSide(LoHook *, HookContext *c)
{
    MVB_FIRST_CALL("HookCursorTargetSide");
    // Faerie Dragons (and WoG's Santa Gremlins) are asked about enemies at 0x47602C; others only about their own
    // side. A stack with the ability gets the same question about an enemy here.
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->edi);
    H3CombatManager *combat = reinterpret_cast<H3CombatManager *>(c->esi);
    if (NativeFaerie(TypeOf(stack)) || KindOf(stack) != KIND_FAERIE ||
        INT32(c->ecx) == Field<INT32>(combat, cm::ACTIVE_SIDE))
        return EXEC_DEFAULT;
    const INT32 hex = *reinterpret_cast<INT32 *>(c->ebp + 8);
    if (!THISCALL_2(BOOL8, CAN_CAST, stack, hex))
        return EXEC_DEFAULT;
    c->return_address = CURSOR_CAST;
    return NO_EXEC_DEFAULT;
}

int __stdcall HookTurnStartType(LoHook *, HookContext *c)
{
    MVB_FIRST_CALL("HookTurnStartType");
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->ebx);
    H3CombatManager *combat = reinterpret_cast<H3CombatManager *>(c->esi);
    const INT32 type = TypeOf(stack);
    const INT32 id = IdOf(stack);
    bool skipGame = false;

    PrepareCharges(stack);
    const Kind kind = KindOf(stack);
    if (kind == KIND_FAERIE)
        ReadySpell(combat, stack);
    if (type == FAERIE_DRAGON && kind != KIND_DEFAULT)
        skipGame = true; // the game would pick from its own table

    const EnchanterNow enchanter = EnchanterFor(stack);
    if (enchanter.on == 1 && id >= 0)
    {
        const INT32 round = Field<INT32>(combat, ROUND);
        if (enchantRound[id] != round)
        {
            enchantRound[id] = round;
            ++enchantCounter[id];
        }
        if (enchantCounter[id] >= enchanter.interval && EnchanterCast(combat, stack, enchanter))
            enchantCounter[id] = 0;
    }
    if (type == ENCHANTER && enchanter.on >= 0)
        skipGame = true; // set by a script: the plugin casts (1) or nobody does (0)

    if (!skipGame)
        return EXEC_DEFAULT;
    c->return_address = TURN_START_NEXT;
    return NO_EXEC_DEFAULT;
}

// Which dead (or partly dead) stacks this resurrector may bring back.
bool MayResurrect(H3CombatManager *combat, H3CombatCreature *caster, H3CombatCreature *target,
                  const ResurrectNow &setting)
{
    if (!target)
        return false;
    const UINT32 flags = Field<UINT32>(target, st::FLAGS);
    const INT32 type = TypeOf(target);
    if ((flags & NO_BODY) || type == ARROW_TOWER)
        return false;
    if (setting.levelMax > 0 && Field<INT32>(target, LEVEL) + 1 > setting.levelMax)
        return false;
    const bool warMachine = (flags & flag::SIEGE_WEAPON) != 0;
    switch (setting.target)
    {
    case 1:
        return !(flags & LIVING) && !warMachine;
    case 2:
        return warMachine;
    case 3:
        return !warMachine && Field<INT32>(target, TOWN) == Field<INT32>(caster, TOWN);
    case 4:
        return std::find(setting.units.begin(), setting.units.end(), type) != setting.units.end();
    default:
        // As the Archangels (0x5A3FD0, which also asks whether Resurrection can work on it).
        return (flags & LIVING) && !warMachine;
    }
}

HiHook *corpseAtHook = nullptr;

// The game's own finder (with WoG's resistance rules), for the Archangels' kind.
H3CombatCreature *GameCorpseAt(H3CombatManager *combat, INT32 side, INT32 hex)
{
    const UINT function = corpseAtHook ? corpseAtHook->GetDefaultFunc() : CORPSE_AT;
    return THISCALL_4(H3CombatCreature *, function, combat, side, hex, 1);
}

// 0x5A3FD0 with the resurrector's choice of creatures: a stack with losses standing there, else the newest
// body lying there whose other half has room (as the game checks, +0x3C: 0 the hex to the right, 1 to the left).
H3CombatCreature *ResurrectTarget(H3CombatManager *combat, H3CombatCreature *caster, INT32 side, INT32 hex)
{
    if (!combat || hex < 0 || hex >= HEXES)
        return nullptr;
    const ResurrectNow setting = ResurrectFor(caster);
    if (setting.target == 0)
    {
        H3CombatCreature *body = GameCorpseAt(combat, side, hex);
        return MayResurrect(combat, caster, body, setting) ? body : nullptr;
    }
    const H3CombatSquare &square = Square(combat, hex);
    if (square.stackSide >= 0)
    {
        H3CombatCreature *stack = StackById(combat, square.stackSide * SIDE_STACKS + square.stackIndex);
        if (stack && square.stackSide == side &&
            Field<INT32>(stack, st::COUNT) < Field<INT32>(stack, st::COUNT_AT_START) &&
            MayResurrect(combat, caster, stack, setting))
            return stack;
        return nullptr;
    }
    if (square.obstacleBits & 0x2)
        return nullptr;
    for (INT32 i = (std::min)(square.deadStacksNumber, 14) - 1; i >= 0; --i)
    {
        if (square.deadStackSide[i] != side)
            continue;
        H3CombatCreature *body = StackById(combat, square.deadStackSide[i] * SIDE_STACKS + square.deadStackIndex[i]);
        if (!MayResurrect(combat, caster, body, setting))
            continue;
        const INT32 part = square.belongsToAttacker[i];
        const INT32 other = part == 0 ? hex + 1 : part == 1 ? hex - 1 : -1;
        if (other >= 0 && other < HEXES)
        {
            const H3CombatSquare &next = Square(combat, other);
            if (next.stackSide >= 0 || (next.obstacleBits & 0x2))
                continue;
        }
        return body;
    }
    return nullptr;
}

H3CombatCreature *ActiveStack(H3CombatManager *combat)
{
    // 0x464F42: the side and index of the stack whose turn it is (0x132C0 is the side it fights for).
    return StackById(combat, Field<INT32>(combat, 0x132B8) * SIDE_STACKS + Field<INT32>(combat, 0x132BC));
}

// Every creature use of 0x5A3FD0 (flag 1: can cast, cast, hint, AI) is about the stack whose turn it is.
H3CombatCreature *__stdcall HookCorpseAt(HiHook *h, H3CombatManager *combat, INT32 side, INT32 hex, INT32 creature)
{
    MVB_FIRST_CALL("HookCorpseAt");
    if (creature == 1 && combat)
    {
        H3CombatCreature *caster = ActiveStack(combat);
        if (caster && KindOf(caster) == KIND_ARCHANGEL)
            return ResurrectTarget(combat, caster, side, hex);
    }
    return THISCALL_4(H3CombatCreature *, h->GetDefaultFunc(), combat, side, hex, creature);
}

// Creatures that heal hit points bring back to a stack. Whole creatures only: the dead, at most heal / hit points of
// one (0x447050). With parts: as 0x5A7870 raises (its hit points left + heal, rounded up to creatures, at most as many
// as at the start), and at least 1 when it only heals the wounded top creature, so that it can still be cast.
INT32 RaisedCount(const H3CombatCreature *corpse, INT64 heal, bool partial)
{
    const INT32 count = (std::max)(Field<INT32>(corpse, st::COUNT), 0);
    const INT32 start = Field<INT32>(corpse, st::COUNT_AT_START);
    const INT32 dead = start - count;
    const INT32 hitPoints = (std::max)(Field<INT32>(corpse, st::HIT_POINTS), 1);
    if (dead <= 0 || heal <= 0)
        return 0;
    if (!partial)
        return INT32((std::min)(INT64(dead), heal / hitPoints));
    const INT64 now = count > 0 ? INT64(count) * hitPoints - Field<INT32>(corpse, st::HEALTH_LOST) : 0;
    const INT64 after = (std::min)((now + heal + hitPoints - 1) / hitPoints, INT64(start));
    return INT32((std::max)(after - count, INT64(1)));
}

INT32 ResurrectCount(H3CombatCreature *caster, H3CombatCreature *corpse)
{
    if (!MayResurrect(H3CombatManager::Get(), caster, corpse, ResurrectFor(caster)))
        return 0;
    const INT64 heal = INT64(Field<INT32>(caster, st::COUNT)) * ResurrectFor(caster).hitPoints;
    return RaisedCount(corpse, heal, partialCreatures);
}

INT32 __stdcall HookResurrectAmount(HiHook *h, H3CombatCreature *caster, H3CombatCreature *corpse)
{
    MVB_FIRST_CALL("HookResurrectAmount");
    const Kind kind = KindOf(caster);
    if (kind == KIND_ARCHANGEL && corpse)
        return ResurrectCount(caster, corpse);
    if (kind == KIND_BLOCKED && TypeOf(caster) == ARCHANGEL)
        return 0;
    const INT32 count = THISCALL_2(INT32, h->GetDefaultFunc(), caster, corpse);
    // The game's Archangels (WoG's Supreme Archangels are asked as type 13 too): 100 hit points per angel (0x4482D3).
    if (count <= 0 && partialCreatures && caster && corpse && TypeOf(caster) == ARCHANGEL)
        return RaisedCount(corpse, INT64(Field<INT32>(caster, st::COUNT)) * 100, true);
    return count;
}

// 0x5A83A0 for Resurrection and Animate Dead (heroes, and creatures with flag 1): may it be cast on this stack?
int __stdcall HookRaiseCheck(LoHook *, HookContext *c)
{
    MVB_FIRST_CALL("HookRaiseCheck");
    const H3CombatCreature *target = reinterpret_cast<const H3CombatCreature *>(c->edi);
    const bool byCreature = *reinterpret_cast<const INT32 *>(c->ebp + RAISE_BY_CREATURE) == 1;
    INT64 heal = INT32(c->esi);
    if (byCreature)
    {
        // The game counts 100 per Archangel, else 50; a stack given the ability counts its own hit points.
        H3CombatManager *combat = H3CombatManager::Get();
        H3CombatCreature *caster = combat ? ActiveStack(combat) : nullptr;
        if (caster && KindOf(caster) == KIND_ARCHANGEL)
            heal = INT64(Field<INT32>(caster, st::COUNT)) * ResurrectFor(caster).hitPoints;
    }
    const bool partial = byCreature ? partialCreatures : partialSpells;
    const bool ok = partial ? heal > 0 : Field<INT32>(target, st::HIT_POINTS) <= heal;
    c->return_address = ok ? RAISE_CHECK_OK : RAISE_CHECK_NO;
    return NO_EXEC_DEFAULT;
}

INT32 __stdcall HookCanResurrectAt(HiHook *h, H3CombatCreature *caster, INT32 hex)
{
    MVB_FIRST_CALL("HookCanResurrectAt");
    const Kind kind = KindOf(caster);
    if (kind == KIND_BLOCKED && TypeOf(caster) == ARCHANGEL)
        return 0;
    if (kind != KIND_ARCHANGEL)
        return THISCALL_2(BOOL8, h->GetDefaultFunc(), caster, hex) ? 1 : 0;
    H3CombatManager *combat = H3CombatManager::Get();
    const INT32 side = FightingSide(caster);
    if (!combat || Field<INT32>(caster, SPELL_CHARGES) <= 0 || !THISCALL_3(BOOL8, SPELLS_ALLOWED, combat, side, 0))
        return 0;
    H3CombatCreature *corpse = ResurrectTarget(combat, caster, side, hex);
    return corpse && ResurrectCount(caster, corpse) > 0 ? 1 : 0;
}

// ------------------------------------------------------------------------------------------------
// Shooters
// ------------------------------------------------------------------------------------------------
INT32 TraitSetting(Trait trait, const H3CombatCreature *stack)
{
    const INT32 id = IdOf(stack);
    if (id >= 0 && stackTrait[trait][id] >= 0)
        return stackTrait[trait][id];
    const auto it = typeTrait[trait].find(TypeOf(stack));
    return it == typeTrait[trait].end() ? -1 : it->second;
}

// What the game gives a creature type by itself.
INT32 NativeTrait(Trait trait, INT32 type)
{
    switch (trait)
    {
    case TRAIT_NO_RANGE_PENALTY:
        return type == 137 || type == ARROW_TOWER ? 1 : 0;
    case TRAIT_NO_WALL_PENALTY:
        return type == 34 || type == 35 || type == ENCHANTER || type == 137 || type == ARROW_TOWER ? 1 : 0;
    case TRAIT_AREA_SHOT:
        return type == 45 ? 1 : type == 64 || type == 65 || type == 196 ? 2 : 0;
    case TRAIT_ENCHANTER_MISSILE:
        return type == ENCHANTER ? 1 : 0;
    default:
        return 0;
    }
}

INT32 TraitNow(Trait trait, const H3CombatCreature *stack)
{
    const INT32 setting = TraitSetting(trait, stack);
    return setting >= 0 ? setting : NativeTrait(trait, TypeOf(stack));
}

// The game's own answer for a creature type that has the exemption by itself, without it.
template <typename Call> BOOL8 WithoutOwnType(H3CombatCreature *stack, Call call)
{
    INT32 &type = Field<INT32>(stack, st::TYPE);
    const INT32 saved = type;
    type = 0; // 0x4670F0 and 0x4671E0 only compare the type with their list
    const BOOL8 result = call();
    type = saved;
    return result;
}

INT32 __stdcall HookEnemyNextTo(HiHook *h, H3CombatManager *combat, H3CombatCreature *stack, INT32 hex, INT32 flag)
{
    MVB_FIRST_CALL("HookEnemyNextTo");
    if (stack && TraitSetting(TRAIT_CLOSE_SHOT, stack) == 1)
        return 0; // shoots as with the Bow of the Sharpshooter
    return THISCALL_4(BOOL8, h->GetDefaultFunc(), combat, stack, hex, flag) ? 1 : 0;
}

INT32 __stdcall HookRangePenalty(HiHook *h, H3CombatManager *combat, H3CombatCreature *shooter,
                                 H3CombatCreature *target)
{
    MVB_FIRST_CALL("HookRangePenalty");
    const INT32 setting = shooter ? TraitSetting(TRAIT_NO_RANGE_PENALTY, shooter) : -1;
    if (setting == 1)
        return 0;
    const auto original = [&] { return THISCALL_3(BOOL8, h->GetDefaultFunc(), combat, shooter, target); };
    if (setting == 0 && NativeTrait(TRAIT_NO_RANGE_PENALTY, TypeOf(shooter)))
        return WithoutOwnType(shooter, original) ? 1 : 0;
    return original() ? 1 : 0;
}

INT32 __stdcall HookWallPenalty(HiHook *h, H3CombatManager *combat, H3CombatCreature *shooter, INT32 from,
                                INT32 to)
{
    MVB_FIRST_CALL("HookWallPenalty");
    const INT32 setting = shooter ? TraitSetting(TRAIT_NO_WALL_PENALTY, shooter) : -1;
    if (setting == 1)
        return 0;
    const auto original = [&] { return THISCALL_4(BOOL8, h->GetDefaultFunc(), combat, shooter, from, to); };
    if (setting == 0 && NativeTrait(TRAIT_NO_WALL_PENALTY, TypeOf(shooter)))
        return WithoutOwnType(shooter, original) ? 1 : 0;
    return original() ? 1 : 0;
}

// The three kinds as Combat_SwitchingCreatureAction has them (it uses the same places of the game).
int __stdcall HookShotKind(LoHook *, HookContext *c)
{
    MVB_FIRST_CALL("HookShotKind");
    H3CombatCreature *shooter = reinterpret_cast<H3CombatCreature *>(c->esi);
    const INT32 setting = shooter ? TraitSetting(TRAIT_AREA_SHOT, shooter) : -1;
    if (setting < 0)
        return EXEC_DEFAULT;
    c->eax = TypeOf(shooter); // what the skipped instruction loads
    switch (setting)
    {
    case 1:
        c->return_address = SHOT_FIREBALL;
        break;
    case 2:
        c->return_address = SHOT_DEATH_CLOUD;
        break;
    case 3:
        *reinterpret_cast<INT32 *>(c->ebp - 0x14) = -1; // no spell animation for the hit stacks
        c->ebx = 0;
        c->return_address = SHOT_PHYSICAL;
        break;
    default:
        c->return_address = SHOT_SINGLE;
        break;
    }
    return NO_EXEC_DEFAULT;
}

int __stdcall HookAiAreaShot(LoHook *, HookContext *c)
{
    MVB_FIRST_CALL("HookAiAreaShot");
    H3CombatCreature *shooter = reinterpret_cast<H3CombatCreature *>(c->eax);
    const INT32 setting = shooter ? TraitSetting(TRAIT_AREA_SHOT, shooter) : -1;
    if (setting < 0)
        return EXEC_DEFAULT;
    *reinterpret_cast<UINT8 *>(c->ebp - 0xD) = setting > 0 ? 1 : 0;
    c->eax = TypeOf(shooter);
    c->return_address = AI_AREA_SHOT_NEXT;
    return NO_EXEC_DEFAULT;
}

int __stdcall HookAiAreaHit(LoHook *, HookContext *c)
{
    MVB_FIRST_CALL("HookAiAreaHit");
    H3CombatCreature *shooter = reinterpret_cast<H3CombatCreature *>(c->edi);
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->esi);
    const INT32 setting = shooter ? TraitSetting(TRAIT_AREA_SHOT, shooter) : -1;
    if (setting <= 0 || !stack)
        return EXEC_DEFAULT;
    const INT32 centre = *reinterpret_cast<INT32 *>(c->ebp - 0x14);
    const UINT32 flags = Field<UINT32>(stack, st::FLAGS);
    const bool atCentre = Field<INT32>(stack, st::POSITION) == centre ||
                          ((flags & flag::DOUBLE_WIDE) && THISCALL_1(INT32, SECOND_HEX, stack) == centre);
    const bool hit = atCentre || (setting == 1 && !(flags & FIRE_IMMUNE)) || (setting == 2 && (flags & LIVING)) ||
                     setting == 3;
    c->return_address = hit ? AI_AREA_HIT_YES : AI_AREA_HIT_NO;
    return NO_EXEC_DEFAULT;
}

int __stdcall HookShotFlight(LoHook *, HookContext *c)
{
    MVB_FIRST_CALL("HookShotFlight");
    H3CombatCreature *shooter = reinterpret_cast<H3CombatCreature *>(c->ebx);
    const INT32 setting = shooter ? TraitSetting(TRAIT_ENCHANTER_MISSILE, shooter) : -1;
    if (setting < 0 || setting == NativeTrait(TRAIT_ENCHANTER_MISSILE, TypeOf(shooter)))
        return EXEC_DEFAULT;
    *reinterpret_cast<INT32 *>(c->ebp - 0x10) = c->eax; // what the skipped instructions do
    c->ecx = TypeOf(shooter);
    if (setting == 1)
        c->return_address = SHOT_FLIGHT_ENCHANTER;
    else if ((Field<UINT32>(shooter, st::FLAGS) & SHOOTS_RAY) || Field<void *>(shooter, MISSILE_DEF))
        c->return_address = SHOT_FLIGHT_OTHERS;
    else
        c->return_address = SHOT_FLIGHT_END; // an Enchanter has no missile DEF of its own: no flight shown
    return NO_EXEC_DEFAULT;
}

// ------------------------------------------------------------------------------------------------
// Golems
// ------------------------------------------------------------------------------------------------
bool IsGolem(INT32 type)
{
    return type == 32 || type == 33 || type == 116 || type == 117;
}

INT32 GameReduction(INT32 type)
{
    switch (type)
    {
    case 32:
        return 50;
    case 33:
        return 75;
    case 116:
        return 85;
    case 117:
        return 95;
    default:
        return 0;
    }
}

INT32 ReductionSetting(const H3CombatCreature *stack, INT32 type)
{
    const INT32 id = stack ? IdOf(stack) : -1;
    if (id >= 0 && stackSpellReduce[id] >= 0)
        return stackSpellReduce[id];
    const auto it = typeSpellReduce.find(type);
    return it == typeSpellReduce.end() ? -1 : it->second;
}

int __stdcall HookSpellDamageTarget(LoHook *, HookContext *c)
{
    MVB_FIRST_CALL("HookSpellDamageTarget");
    spellDamageStacks.push_back(reinterpret_cast<H3CombatCreature *>(c->edi));
    return EXEC_DEFAULT;
}

int __stdcall HookSpellDamageAfter(LoHook *, HookContext *)
{
    MVB_FIRST_CALL("HookSpellDamageAfter");
    if (!spellDamageStacks.empty())
        spellDamageStacks.pop_back();
    return EXEC_DEFAULT;
}

INT32 __stdcall HookSpellDamageType(HiHook *h, INT32 damage, INT32 spell, INT32 type)
{
    MVB_FIRST_CALL("HookSpellDamageType");
    const H3CombatCreature *last = spellDamageStacks.empty() ? nullptr : spellDamageStacks.back();
    const H3CombatCreature *stack = last && TypeOf(last) == type ? last : nullptr;
    const INT32 percent = ReductionSetting(stack, type);
    if (percent < 0)
        return FASTCALL_3(INT32, h->GetDefaultFunc(), damage, spell, type);
    // A Golem's own reduction is replaced; other creatures keep theirs (elementals' double damage) under it.
    const INT32 base = IsGolem(type) ? damage : FASTCALL_3(INT32, h->GetDefaultFunc(), damage, spell, type);
    return INT32(INT64(base) * (100 - percent) / 100);
}

// ------------------------------------------------------------------------------------------------
// ERM functions
// ------------------------------------------------------------------------------------------------
H3CombatCreature *ArgStack()
{
    return StackById(Combat(), Era::x[1]);
}

INT32 ArgId()
{
    return Era::x[1] >= 0 && Era::x[1] < STACK_IDS ? Era::x[1] : -1;
}

std::vector<SpellChoice> ArgSpells(bool (*allowed)(INT32))
{
    // P(target)/(count)/(spell 1)/(chance 1)/(spell 2)/(chance 2)...
    std::vector<SpellChoice> spells;
    const INT32 count = Clamp(Era::x[2], 0, 7);
    for (INT32 i = 0; i < count; ++i)
    {
        const INT32 spell = Era::x[3 + i * 2];
        const INT32 weight = Era::x[4 + i * 2];
        if (allowed(spell))
            spells.push_back(SpellChoice{spell, weight > 0 ? weight : 1});
    }
    return spells;
}

INT32 ChargesArg(INT32 value)
{
    return value < 0 ? -1 : value;
}

// After a stack setting: casts now (a number given) or once for the battle (0).
void ApplyCharges(INT32 id, INT32 charges, INT32 donorType)
{
    H3CombatCreature *stack = LiveStack(Combat(), id);
    if (!stack)
        return;
    if (charges != 0)
    {
        Field<INT32>(stack, SPELL_CHARGES) = ChargesValue(charges, donorType);
        chargesReady[id] = true;
    }
    else
        PrepareCharges(stack);
}

// !!FU(MVB_SetCaster):P(stack)/(1 on, 0 off, -1 as the creature type)/(power per creature, 0 = 5)/
//                     (casts, 0 = the Faerie Dragon's, -1 = unlimited)/(level 1..3, 0 = 2);
void __stdcall OnSetCaster(Era::TEvent *)
{
    const INT32 id = ArgId();
    if (id < 0)
        return;
    CasterSetting &s = stackCaster[id];
    s.on = Clamp(Era::x[2], -1, 1);
    s.power = (std::max)(Era::x[3], 0);
    s.charges = ChargesArg(Era::x[4]);
    s.level = Clamp(Era::x[5], 0, 3);
    ApplyCharges(id, s.charges, FAERIE_DRAGON);
}

// !!FU(MVB_GetCaster):P(stack)/?(1 casts like a Faerie Dragon)/?(power per creature)/?(casts left)/?(level)/?(spell);
void __stdcall OnGetCaster(Era::TEvent *)
{
    H3CombatCreature *stack = ArgStack();
    if (!stack)
    {
        Era::x[2] = Era::x[3] = Era::x[4] = Era::x[5] = 0;
        Era::x[6] = -1;
        return;
    }
    const CasterNow now = CasterFor(stack);
    const Kind kind = KindOf(stack);
    Era::x[2] = kind == KIND_FAERIE || (kind == KIND_DEFAULT && NativeFaerie(TypeOf(stack))) ? 1 : 0;
    Era::x[3] = now.power;
    Era::x[4] = Field<INT32>(stack, SPELL_CHARGES);
    Era::x[5] = now.level;
    Era::x[6] = Field<INT32>(stack, READY_SPELL);
}

// !!FU(MVB_SetCasterType):P(creature)/(1, 0, -1 = as the game)/(power)/(casts)/(level);
void __stdcall OnSetCasterType(Era::TEvent *)
{
    const INT32 type = Era::x[1];
    if (!ValidType(type))
        return;
    CasterSetting &s = typeCaster[type];
    s.on = Clamp(Era::x[2], -1, 1);
    s.power = (std::max)(Era::x[3], 0);
    s.charges = ChargesArg(Era::x[4]);
    s.level = Clamp(Era::x[5], 0, 3);
}

// !!FU(MVB_GetCasterType):P(creature)/?(setting 1, 0, -1)/?(power)/?(casts setting)/?(level);
void __stdcall OnGetCasterType(Era::TEvent *)
{
    const CasterSetting *s = TypeSetting(typeCaster, Era::x[1]);
    Era::x[2] = s ? s->on : -1;
    Era::x[3] = s && s->power ? s->power : 5;
    Era::x[4] = s ? s->charges : 0;
    Era::x[5] = s && s->level ? s->level : 2;
}

// !!FU(MVB_SetCasterSpells):P(stack)/(count 0..7)/(spell)/(chance)/...;   count 0 = as the creature type
void __stdcall OnSetCasterSpells(Era::TEvent *)
{
    const INT32 id = ArgId();
    if (id >= 0)
        stackCaster[id].spells = ArgSpells(CasterSpellOk);
}

// !!FU(MVB_SetCasterSpellsType):P(creature)/(count 0..7)/(spell)/(chance)/...;   count 0 = the game's table
void __stdcall OnSetCasterSpellsType(Era::TEvent *)
{
    if (ValidType(Era::x[1]))
        typeCaster[Era::x[1]].spells = ArgSpells(CasterSpellOk);
}

// !!FU(MVB_SetCasterReady):P(stack)/(spell);   the spell F casts now (until its next turn picks again)
void __stdcall OnSetCasterReady(Era::TEvent *)
{
    H3CombatCreature *stack = ArgStack();
    if (stack && CasterSpellOk(Era::x[2]))
        Field<INT32>(stack, READY_SPELL) = Era::x[2];
}

void ReadResurrectArgs(ResurrectSetting &s)
{
    s.on = Clamp(Era::x[2], -1, 1);
    s.hitPoints = (std::max)(Era::x[3], 0);
    s.charges = ChargesArg(Era::x[4]);
    s.target = Clamp(Era::x[5], 0, 4);
    s.levelMax = (std::max)(Era::x[6], 0);
}

std::vector<INT32> ArgUnits()
{
    // P(target)/(count 0..14)/(creature)/(creature)...
    std::vector<INT32> units;
    const INT32 count = Clamp(Era::x[2], 0, 14);
    for (INT32 i = 0; i < count; ++i)
        if (ValidType(Era::x[3 + i]))
            units.push_back(Era::x[3 + i]);
    return units;
}

// !!FU(MVB_SetResurrector):P(stack)/(1, 0, -1)/(hit points per creature, 0 = 100)/(casts, 0 = the Archangel's,
//                          -1 = unlimited)/(whom: 0 living, 1 undead and non-living, 2 war machines, 3 own town,
//                          4 the list of MVB_SetResurrectorUnits)/(up to this level, 0 = all);
void __stdcall OnSetResurrector(Era::TEvent *)
{
    const INT32 id = ArgId();
    if (id < 0)
        return;
    ResurrectSetting &s = stackResurrect[id];
    ReadResurrectArgs(s);
    ApplyCharges(id, s.charges, ARCHANGEL);
}

// !!FU(MVB_SetResurrectorUnits):P(stack)/(count 0..14)/(creature)/...;   for whom = 4
void __stdcall OnSetResurrectorUnits(Era::TEvent *)
{
    const INT32 id = ArgId();
    if (id >= 0)
        stackResurrect[id].units = ArgUnits();
}

// !!FU(MVB_SetResurrectorUnitsType):P(creature)/(count 0..14)/(creature)/...;
void __stdcall OnSetResurrectorUnitsType(Era::TEvent *)
{
    if (ValidType(Era::x[1]))
        typeResurrect[Era::x[1]].units = ArgUnits();
}

// !!FU(MVB_GetResurrector):P(stack)/?(1 resurrects)/?(hit points per creature)/?(casts left)/?(whom)/?(level);
void __stdcall OnGetResurrector(Era::TEvent *)
{
    H3CombatCreature *stack = ArgStack();
    if (!stack)
    {
        Era::x[2] = Era::x[3] = Era::x[4] = Era::x[5] = Era::x[6] = 0;
        return;
    }
    const Kind kind = KindOf(stack);
    const ResurrectNow now = ResurrectFor(stack);
    Era::x[2] = kind == KIND_ARCHANGEL || (kind == KIND_DEFAULT && TypeOf(stack) == ARCHANGEL) ? 1 : 0;
    Era::x[3] = now.hitPoints;
    Era::x[4] = Field<INT32>(stack, SPELL_CHARGES);
    Era::x[5] = now.target;
    Era::x[6] = now.levelMax;
}

// !!FU(MVB_SetResurrectorType):P(creature)/(1, 0, -1)/(hit points)/(casts)/(whom)/(level);
void __stdcall OnSetResurrectorType(Era::TEvent *)
{
    if (ValidType(Era::x[1]))
        ReadResurrectArgs(typeResurrect[Era::x[1]]);
}

// !!FU(MVB_GetResurrectorType):P(creature)/?(setting)/?(hit points)/?(casts setting)/?(whom)/?(level);
void __stdcall OnGetResurrectorType(Era::TEvent *)
{
    const ResurrectSetting *s = TypeSetting(typeResurrect, Era::x[1]);
    Era::x[2] = s ? s->on : -1;
    Era::x[3] = s && s->hitPoints ? s->hitPoints : 100;
    Era::x[4] = s ? s->charges : 0;
    Era::x[5] = s ? s->target : 0;
    Era::x[6] = s ? s->levelMax : 0;
}

// ---- shooter traits: Set (stack), Get (stack), SetType, GetType
void SetTrait(Trait trait, INT32 high)
{
    const INT32 id = ArgId();
    if (id >= 0)
        stackTrait[trait][id] = Clamp(Era::x[2], -1, high);
}

void GetTrait(Trait trait)
{
    H3CombatCreature *stack = ArgStack();
    const INT32 id = ArgId();
    Era::x[2] = stack ? TraitNow(trait, stack) : 0;
    Era::x[3] = id >= 0 ? stackTrait[trait][id] : -1;
}

void SetTraitType(Trait trait, INT32 high)
{
    const INT32 type = Era::x[1];
    if (!ValidType(type))
        return;
    if (Era::x[2] < 0)
        typeTrait[trait].erase(type);
    else
        typeTrait[trait][type] = Clamp(Era::x[2], 0, high);
}

void GetTraitType(Trait trait)
{
    const INT32 type = Era::x[1];
    const auto it = typeTrait[trait].find(type);
    Era::x[3] = it == typeTrait[trait].end() ? -1 : it->second;
    Era::x[2] = Era::x[3] >= 0 ? Era::x[3] : ValidType(type) ? NativeTrait(trait, type) : 0;
}

// !!FU(MVB_SetCloseShot):P(stack)/(1 shoots with enemies next to it, 0 no, -1 as the creature type);
// !!FU(MVB_GetCloseShot):P(stack)/?(1 has it)/?(stack setting, -1 none);
// !!FU(MVB_SetCloseShotType):P(creature)/(1, 0, -1 = as the game);  !!FU(MVB_GetCloseShotType):P(creature)/?/?;
void __stdcall OnSetCloseShot(Era::TEvent *) { SetTrait(TRAIT_CLOSE_SHOT, 1); }
void __stdcall OnGetCloseShot(Era::TEvent *) { GetTrait(TRAIT_CLOSE_SHOT); }
void __stdcall OnSetCloseShotType(Era::TEvent *) { SetTraitType(TRAIT_CLOSE_SHOT, 1); }
void __stdcall OnGetCloseShotType(Era::TEvent *) { GetTraitType(TRAIT_CLOSE_SHOT); }
// !!FU(MVB_SetNoRangePenalty) ... the same with "no half damage over 10 hexes"
void __stdcall OnSetNoRangePenalty(Era::TEvent *) { SetTrait(TRAIT_NO_RANGE_PENALTY, 1); }
void __stdcall OnGetNoRangePenalty(Era::TEvent *) { GetTrait(TRAIT_NO_RANGE_PENALTY); }
void __stdcall OnSetNoRangePenaltyType(Era::TEvent *) { SetTraitType(TRAIT_NO_RANGE_PENALTY, 1); }
void __stdcall OnGetNoRangePenaltyType(Era::TEvent *) { GetTraitType(TRAIT_NO_RANGE_PENALTY); }
// !!FU(MVB_SetNoWallPenalty) ... "no half damage across castle walls"
void __stdcall OnSetNoWallPenalty(Era::TEvent *) { SetTrait(TRAIT_NO_WALL_PENALTY, 1); }
void __stdcall OnGetNoWallPenalty(Era::TEvent *) { GetTrait(TRAIT_NO_WALL_PENALTY); }
void __stdcall OnSetNoWallPenaltyType(Era::TEvent *) { SetTraitType(TRAIT_NO_WALL_PENALTY, 1); }
void __stdcall OnGetNoWallPenaltyType(Era::TEvent *) { GetTraitType(TRAIT_NO_WALL_PENALTY); }
// !!FU(MVB_SetAreaShot):P(stack)/(0 one target, 1 fire, 2 death cloud, 3 physical, -1 as the creature type);
void __stdcall OnSetAreaShot(Era::TEvent *) { SetTrait(TRAIT_AREA_SHOT, 3); }
void __stdcall OnGetAreaShot(Era::TEvent *) { GetTrait(TRAIT_AREA_SHOT); }
void __stdcall OnSetAreaShotType(Era::TEvent *) { SetTraitType(TRAIT_AREA_SHOT, 3); }
void __stdcall OnGetAreaShotType(Era::TEvent *) { GetTraitType(TRAIT_AREA_SHOT); }
// !!FU(MVB_SetEnchanterMissile):P(stack)/(1 the Enchanters' ray of light, 0 its own missile, -1 as the creature type);
void __stdcall OnSetEnchanterMissile(Era::TEvent *) { SetTrait(TRAIT_ENCHANTER_MISSILE, 1); }
void __stdcall OnGetEnchanterMissile(Era::TEvent *) { GetTrait(TRAIT_ENCHANTER_MISSILE); }
void __stdcall OnSetEnchanterMissileType(Era::TEvent *) { SetTraitType(TRAIT_ENCHANTER_MISSILE, 1); }
void __stdcall OnGetEnchanterMissileType(Era::TEvent *) { GetTraitType(TRAIT_ENCHANTER_MISSILE); }

// !!FU(MVB_SetPartialResurrect):P(spells 1 on, 0 off, -1 unchanged)/(creatures 1, 0, -1);
// !!FU(MVB_GetPartialResurrect):P?(spells)/?(creatures);
void __stdcall OnSetPartialResurrect(Era::TEvent *)
{
    if (Era::x[1] >= 0)
        partialSpells = Era::x[1] != 0;
    if (Era::x[2] >= 0)
        partialCreatures = Era::x[2] != 0;
}

void __stdcall OnGetPartialResurrect(Era::TEvent *)
{
    Era::x[1] = partialSpells ? 1 : 0;
    Era::x[2] = partialCreatures ? 1 : 0;
}

// !!FU(MVB_SetEnchanter):P(stack)/(1, 0, -1)/(power = duration, 0 = 3)/(every n rounds, 0 = 3);
void __stdcall OnSetEnchanter(Era::TEvent *)
{
    const INT32 id = ArgId();
    if (id < 0)
        return;
    EnchanterSetting &s = stackEnchanter[id];
    s.on = Clamp(Era::x[2], -1, 1);
    s.power = (std::max)(Era::x[3], 0);
    s.interval = (std::max)(Era::x[4], 0);
}

// !!FU(MVB_GetEnchanter):P(stack)/?(1 on)/?(power)/?(interval)/?(rounds counted towards the next cast);
void __stdcall OnGetEnchanter(Era::TEvent *)
{
    H3CombatCreature *stack = ArgStack();
    const INT32 id = ArgId();
    if (!stack || id < 0)
    {
        Era::x[2] = Era::x[3] = Era::x[4] = Era::x[5] = 0;
        return;
    }
    const EnchanterNow now = EnchanterFor(stack);
    Era::x[2] = now.on == 1 || (now.on < 0 && TypeOf(stack) == ENCHANTER) ? 1 : 0;
    Era::x[3] = now.power;
    Era::x[4] = now.interval;
    Era::x[5] = enchantCounter[id];
}

// !!FU(MVB_SetEnchanterType):P(creature)/(1, 0, -1)/(power)/(interval);
void __stdcall OnSetEnchanterType(Era::TEvent *)
{
    const INT32 type = Era::x[1];
    if (!ValidType(type))
        return;
    EnchanterSetting &s = typeEnchanter[type];
    s.on = Clamp(Era::x[2], -1, 1);
    s.power = (std::max)(Era::x[3], 0);
    s.interval = (std::max)(Era::x[4], 0);
}

// !!FU(MVB_GetEnchanterType):P(creature)/?(setting)/?(power)/?(interval);
void __stdcall OnGetEnchanterType(Era::TEvent *)
{
    const EnchanterSetting *s = TypeSetting(typeEnchanter, Era::x[1]);
    Era::x[2] = s ? s->on : -1;
    Era::x[3] = s && s->power ? s->power : 3;
    Era::x[4] = s && s->interval ? s->interval : 3;
}

// !!FU(MVB_SetEnchanterSpells):P(stack)/(count 0..7)/(spell)/(chance)/...;
void __stdcall OnSetEnchanterSpells(Era::TEvent *)
{
    const INT32 id = ArgId();
    if (id >= 0)
        stackEnchanter[id].spells = ArgSpells(EnchanterSpellOk);
}

// !!FU(MVB_SetEnchanterSpellsType):P(creature)/(count 0..7)/(spell)/(chance)/...;
void __stdcall OnSetEnchanterSpellsType(Era::TEvent *)
{
    if (ValidType(Era::x[1]))
        typeEnchanter[Era::x[1]].spells = ArgSpells(EnchanterSpellOk);
}

// !!FU(MVB_SetSpellReduce):P(stack)/(% less damage from spells 0..100, -1 = as the creature type);
void __stdcall OnSetSpellReduce(Era::TEvent *)
{
    const INT32 id = ArgId();
    if (id >= 0)
        stackSpellReduce[id] = Clamp(Era::x[2], -1, 100);
}

// !!FU(MVB_GetSpellReduce):P(stack)/?(% in effect)/?(stack setting, -1 none);
void __stdcall OnGetSpellReduce(Era::TEvent *)
{
    H3CombatCreature *stack = ArgStack();
    const INT32 id = ArgId();
    if (!stack || id < 0)
    {
        Era::x[2] = 0;
        Era::x[3] = -1;
        return;
    }
    const INT32 setting = ReductionSetting(stack, TypeOf(stack));
    Era::x[2] = setting >= 0 ? setting : GameReduction(TypeOf(stack));
    Era::x[3] = stackSpellReduce[id];
}

// !!FU(MVB_SetSpellReduceType):P(creature)/(% 0..100, -1 = as the game);
void __stdcall OnSetSpellReduceType(Era::TEvent *)
{
    const INT32 type = Era::x[1];
    if (!ValidType(type))
        return;
    if (Era::x[2] < 0)
        typeSpellReduce.erase(type);
    else
        typeSpellReduce[type] = Clamp(Era::x[2], 0, 100);
}

// !!FU(MVB_GetSpellReduceType):P(creature)/?(% in effect)/?(setting, -1 = as the game);
void __stdcall OnGetSpellReduceType(Era::TEvent *)
{
    const INT32 setting = ReductionSetting(nullptr, Era::x[1]);
    Era::x[2] = setting >= 0 ? setting : GameReduction(Era::x[1]);
    Era::x[3] = setting;
}

void ResetStacks()
{
    for (INT32 i = 0; i < STACK_IDS; ++i)
    {
        stackCaster[i] = CasterSetting();
        stackResurrect[i] = ResurrectSetting();
        stackEnchanter[i] = EnchanterSetting();
        stackSpellReduce[i] = -1;
        for (INT32 t = 0; t < TRAIT_COUNT; ++t)
            stackTrait[t][i] = -1;
        chargesReady[i] = false;
        enchantCounter[i] = 0;
        enchantRound[i] = -1;
    }
    spellDamageStacks.clear();
}

void __stdcall OnBattleStart(Era::TEvent *)
{
    ResetStacks();
}
} // namespace

void ResetAbilityBattle()
{
    ResetStacks();
}

void ResetAbilityGame()
{
    ResetStacks();
    typeCaster.clear();
    typeResurrect.clear();
    typeEnchanter.clear();
    typeSpellReduce.clear();
    for (auto &types : typeTrait)
        types.clear();
    partialSpells = true;
    partialCreatures = true;
}

void RegisterAbilities()
{
    ResetStacks();
    Era::RegisterHandler(OnSetCaster, "MVB_SetCaster");
    Era::RegisterHandler(OnGetCaster, "MVB_GetCaster");
    Era::RegisterHandler(OnSetCasterType, "MVB_SetCasterType");
    Era::RegisterHandler(OnGetCasterType, "MVB_GetCasterType");
    Era::RegisterHandler(OnSetCasterSpells, "MVB_SetCasterSpells");
    Era::RegisterHandler(OnSetCasterSpellsType, "MVB_SetCasterSpellsType");
    Era::RegisterHandler(OnSetCasterReady, "MVB_SetCasterReady");
    Era::RegisterHandler(OnSetResurrector, "MVB_SetResurrector");
    Era::RegisterHandler(OnGetResurrector, "MVB_GetResurrector");
    Era::RegisterHandler(OnSetResurrectorType, "MVB_SetResurrectorType");
    Era::RegisterHandler(OnGetResurrectorType, "MVB_GetResurrectorType");
    Era::RegisterHandler(OnSetResurrectorUnits, "MVB_SetResurrectorUnits");
    Era::RegisterHandler(OnSetResurrectorUnitsType, "MVB_SetResurrectorUnitsType");
    Era::RegisterHandler(OnSetCloseShot, "MVB_SetCloseShot");
    Era::RegisterHandler(OnGetCloseShot, "MVB_GetCloseShot");
    Era::RegisterHandler(OnSetCloseShotType, "MVB_SetCloseShotType");
    Era::RegisterHandler(OnGetCloseShotType, "MVB_GetCloseShotType");
    Era::RegisterHandler(OnSetNoRangePenalty, "MVB_SetNoRangePenalty");
    Era::RegisterHandler(OnGetNoRangePenalty, "MVB_GetNoRangePenalty");
    Era::RegisterHandler(OnSetNoRangePenaltyType, "MVB_SetNoRangePenaltyType");
    Era::RegisterHandler(OnGetNoRangePenaltyType, "MVB_GetNoRangePenaltyType");
    Era::RegisterHandler(OnSetNoWallPenalty, "MVB_SetNoWallPenalty");
    Era::RegisterHandler(OnGetNoWallPenalty, "MVB_GetNoWallPenalty");
    Era::RegisterHandler(OnSetNoWallPenaltyType, "MVB_SetNoWallPenaltyType");
    Era::RegisterHandler(OnGetNoWallPenaltyType, "MVB_GetNoWallPenaltyType");
    Era::RegisterHandler(OnSetAreaShot, "MVB_SetAreaShot");
    Era::RegisterHandler(OnGetAreaShot, "MVB_GetAreaShot");
    Era::RegisterHandler(OnSetAreaShotType, "MVB_SetAreaShotType");
    Era::RegisterHandler(OnGetAreaShotType, "MVB_GetAreaShotType");
    Era::RegisterHandler(OnSetEnchanterMissile, "MVB_SetEnchanterMissile");
    Era::RegisterHandler(OnGetEnchanterMissile, "MVB_GetEnchanterMissile");
    Era::RegisterHandler(OnSetEnchanterMissileType, "MVB_SetEnchanterMissileType");
    Era::RegisterHandler(OnGetEnchanterMissileType, "MVB_GetEnchanterMissileType");
    Era::RegisterHandler(OnSetPartialResurrect, "MVB_SetPartialResurrect");
    Era::RegisterHandler(OnGetPartialResurrect, "MVB_GetPartialResurrect");
    Era::RegisterHandler(OnSetEnchanter, "MVB_SetEnchanter");
    Era::RegisterHandler(OnGetEnchanter, "MVB_GetEnchanter");
    Era::RegisterHandler(OnSetEnchanterType, "MVB_SetEnchanterType");
    Era::RegisterHandler(OnGetEnchanterType, "MVB_GetEnchanterType");
    Era::RegisterHandler(OnSetEnchanterSpells, "MVB_SetEnchanterSpells");
    Era::RegisterHandler(OnSetEnchanterSpellsType, "MVB_SetEnchanterSpellsType");
    Era::RegisterHandler(OnSetSpellReduce, "MVB_SetSpellReduce");
    Era::RegisterHandler(OnGetSpellReduce, "MVB_GetSpellReduce");
    Era::RegisterHandler(OnSetSpellReduceType, "MVB_SetSpellReduceType");
    Era::RegisterHandler(OnGetSpellReduceType, "MVB_GetSpellReduceType");
    // ERA runs plugin handlers before the scripts' own !?FU(OnBeforeBattleUniversal), so stack settings made
    // there by scripts stay.
    Era::RegisterHandler(OnBattleStart, "OnBeforeBattleUniversal");
}

namespace
{
// One LoHook / HiHook written and watched (see CheckWatchedSites); false when patcher_x86 refused it.
bool Lo(PatcherInstance *pi, const char *name, UINT address, int(__stdcall *hook)(LoHook *, HookContext *))
{
    if (!pi->WriteLoHook(address, hook))
    {
        Log("  %-24s 0x%06X  patcher_x86 refused the hook", name, address);
        return false;
    }
    WatchSite(name, address);
    return true;
}

template <typename F> HiHook *Hi(PatcherInstance *pi, const char *name, UINT address, int convention, F hook)
{
    HiHook *h = pi->WriteHiHook(address, SPLICE_, convention, hook);
    if (!h)
        Log("  %-24s 0x%06X  patcher_x86 refused the hook", name, address);
    else
        WatchSite(name, address);
    return h;
}

void Group(const char *name, UINT bit)
{
    Log("  -> %s: %s", name, (hookBits & bit) ? "on" : "OFF");
}
} // namespace

// Every site is checked against the game's original bytes and written to MvBattleErm.log. The four creature
// spell tables go together (half of them would let a stack cast what it cannot show); so do the Archangel's
// five places and the Golems' three. "Shared" sites: another mod's patcher_x86 hook at the very address (both
// run). Any other change there: that group is not hooked.
void InstallAbilityHooks(PatcherInstance *pi)
{
    Log("Creature abilities:");
    // Creature spells: can cast, cast, status bar text, AI.
    if (HookSwitch("creature_spells") &&
        SiteReady("can cast table", CAN_CAST_DISPATCH, "8B 46 34 8D 48 F3", true) &
            SiteReady("cast table", CAST_DISPATCH, "8B 46 34 8B 96 DC 00 00 00", true) &
            SiteReady("hint table", HINT_DISPATCH, "8B 7B 34 83 C7 F3", true) &
            SiteReady("AI spell table", AI_DISPATCH, "8B 48 34 83 C1 F3", true))
    {
        if (Lo(pi, "can cast table", CAN_CAST_DISPATCH, HookCanCastDispatch) &&
            Lo(pi, "cast table", CAST_DISPATCH, HookCastDispatch) &&
            Lo(pi, "hint table", HINT_DISPATCH, HookHintDispatch) &&
            Lo(pi, "AI spell table", AI_DISPATCH, HookAiDispatch))
            hookBits |= HOOK_CREATURE_SPELLS;
    }
    Group("creature_spells", HOOK_CREATURE_SPELLS);

    // Faerie Dragon: F and the cast cursor on enemies.
    if (HookSwitch("caster_controls") && SiteReady("F key", F_KEY_TYPE, "81 F9 86 00 00 00", true) &
                                             SiteReady("cast cursor", CURSOR_TARGET_SIDE, "3B 8E C0 32 01 00", true))
    {
        if (Lo(pi, "F key", F_KEY_TYPE, HookFKeyType) && Lo(pi, "cast cursor", CURSOR_TARGET_SIDE, HookCursorTargetSide))
            hookBits |= HOOK_CASTER_CONTROLS;
    }
    Group("caster_controls", HOOK_CASTER_CONTROLS);

    // Turn start: the Faerie Dragon's new spell, the Enchanters' mass spell, casts for the battle.
    if (HookSwitch("ability_turn") && SiteReady("turn start", TURN_START_TYPE, "8B 43 34 83 E8 3D", true) &&
        Lo(pi, "turn start", TURN_START_TYPE, HookTurnStartType))
        hookBits |= HOOK_ABILITY_TURN;
    Group("ability_turn", HOOK_ABILITY_TURN);

    // Archangel: hit points per creature, whom (the body finder), and the AI's resurrection plan.
    if (HookSwitch("resurrector") &&
        SiteReady("resurrection size", RESURRECT_AMOUNT, "55 8B EC 83 EC 08", true) &
            SiteReady("can resurrect at", CAN_RESURRECT_AT, "55 8B EC 83 EC 08", true) &
            SiteReady("body finder", CORPSE_AT, "55 8B EC 51 8B 45 0C", true) &
            SiteReady("resurrection hp", CAST_HIT_POINTS, "8D 04 80 8D 04 80 C1 E0 02", true) &
            SiteReady("AI resurrection", AI_RESURRECT_TYPE, "8B 47 34 89 75 F0", true))
    {
        if (Hi(pi, "resurrection size", RESURRECT_AMOUNT, THISCALL_, HookResurrectAmount) &&
            Hi(pi, "can resurrect at", CAN_RESURRECT_AT, THISCALL_, HookCanResurrectAt) &&
            (corpseAtHook = Hi(pi, "body finder", CORPSE_AT, THISCALL_, HookCorpseAt)) != nullptr &&
            Lo(pi, "resurrection hp", CAST_HIT_POINTS, HookCastHitPoints) &&
            Lo(pi, "AI resurrection", AI_RESURRECT_TYPE, HookAiResurrectType))
            hookBits |= HOOK_RESURRECTOR;
    }
    Group("resurrector", HOOK_RESURRECTOR);

    // Shooters.
    if (HookSwitch("close_shot") && SiteReady("enemy next to", ENEMY_NEXT_TO, "55 8B EC 51 8B 45 0C", true) &&
        Hi(pi, "enemy next to", ENEMY_NEXT_TO, THISCALL_, HookEnemyNextTo))
        hookBits |= HOOK_CLOSE_SHOT;
    Group("close_shot", HOOK_CLOSE_SHOT);
    if (HookSwitch("no_range_penalty") && SiteReady("range penalty", RANGE_PENALTY, "55 8B EC 51 53 56", true) &&
        Hi(pi, "range penalty", RANGE_PENALTY, THISCALL_, HookRangePenalty))
        hookBits |= HOOK_NO_RANGE_PENALTY;
    Group("no_range_penalty", HOOK_NO_RANGE_PENALTY);
    if (HookSwitch("no_wall_penalty") && SiteReady("wall penalty", WALL_PENALTY, "55 8B EC 8B 45 08", true) &&
        Hi(pi, "wall penalty", WALL_PENALTY, THISCALL_, HookWallPenalty))
        hookBits |= HOOK_NO_WALL_PENALTY;
    Group("no_wall_penalty", HOOK_NO_WALL_PENALTY);
    if (HookSwitch("area_shot") && SiteReady("shot kind", SHOT_KIND, "8B 46 34 83 F8 2D", true) &
                                       SiteReady("AI area shooter", AI_AREA_SHOT, "8B 40 34 83 F8 2D", true) &
                                       SiteReady("AI area hit", AI_AREA_HIT, "8B 87 84 00 00 00", true))
    {
        if (Lo(pi, "shot kind", SHOT_KIND, HookShotKind) && Lo(pi, "AI area shooter", AI_AREA_SHOT, HookAiAreaShot) &&
            Lo(pi, "AI area hit", AI_AREA_HIT, HookAiAreaHit))
            hookBits |= HOOK_AREA_SHOT;
    }
    Group("area_shot", HOOK_AREA_SHOT);
    if (HookSwitch("enchanter_missile") && SiteReady("shot flight", SHOT_FLIGHT_TYPE, "8B 4B 34 89 45 F0", true) &&
        Lo(pi, "shot flight", SHOT_FLIGHT_TYPE, HookShotFlight))
        hookBits |= HOOK_ENCHANTER_MISSILE;
    Group("enchanter_missile", HOOK_ENCHANTER_MISSILE);

    // Resurrection with fewer hit points than one creature has.
    if (HookSwitch("partial_raise") && SiteReady("raise check", RAISE_CHECK, "39 B7 C0 00 00 00 7E 7E", true) &&
        Lo(pi, "raise check", RAISE_CHECK, HookRaiseCheck))
        hookBits |= HOOK_PARTIAL_RAISE;
    Group("partial_raise", HOOK_PARTIAL_RAISE);

    // Golems.
    if (HookSwitch("spell_reduce") &&
        SiteReady("spell damage by type", SPELL_DAMAGE_TYPE, "55 8B EC 8B 45 08", true) &
            SiteReady("spell damage target", SPELL_DAMAGE_TARGET, "8B 4F 34 8B D6 51 8B C8", true) &
            SiteReady("spell damage after", SPELL_DAMAGE_AFTER, "8B 4D F0 57 56 50", true))
    {
        if (Lo(pi, "spell damage target", SPELL_DAMAGE_TARGET, HookSpellDamageTarget) &&
            Lo(pi, "spell damage after", SPELL_DAMAGE_AFTER, HookSpellDamageAfter) &&
            Hi(pi, "spell damage by type", SPELL_DAMAGE_TYPE, FASTCALL_, HookSpellDamageType))
            hookBits |= HOOK_SPELL_REDUCE;
    }
    Group("spell_reduce", HOOK_SPELL_REDUCE);
}
} // namespace mvb
