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
constexpr UINT CORPSE_AT = 0x5A3FD0;          // (combat, side, hex, 1) -> stack with dead creatures there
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
    INT32 hitPoints = 0; // per creature, 0 unset (100)
    INT32 charges = 0;   // 0 unset (the Archangel's), -1 unlimited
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
std::map<INT32, CasterSetting> typeCaster;
std::map<INT32, ResurrectSetting> typeResurrect;
std::map<INT32, EnchanterSetting> typeEnchanter;
std::map<INT32, INT32> typeSpellReduce;

bool chargesReady[STACK_IDS];  // casts set for this battle
INT32 enchantCounter[STACK_IDS]; // rounds counted since the last mass spell
INT32 enchantRound[STACK_IDS];   // last round counted (-1 none)
std::vector<H3CombatCreature *> spellDamageStacks; // 0x5A7BF0 can be nested by WoG's MR triggers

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

CasterNow CasterFor(const H3CombatCreature *stack)
{
    CasterNow now{-1, 0, 0, 0, {}};
    const INT32 id = IdOf(stack);
    const CasterSetting *own = id >= 0 ? &stackCaster[id] : nullptr;
    const CasterSetting *type = TypeSetting(typeCaster, TypeOf(stack));
    for (const CasterSetting *s : {own, type})
    {
        if (!s)
            continue;
        if (now.on < 0)
            now.on = s->on;
        if (!now.power)
            now.power = s->power;
        if (!now.charges)
            now.charges = s->charges;
        if (!now.level)
            now.level = s->level;
        if (now.spells.empty())
            now.spells = s->spells;
    }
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
    INT32 hitPoints, charges;
};

ResurrectNow ResurrectFor(const H3CombatCreature *stack)
{
    ResurrectNow now{-1, 0, 0};
    const INT32 id = IdOf(stack);
    const ResurrectSetting *own = id >= 0 ? &stackResurrect[id] : nullptr;
    const ResurrectSetting *type = TypeSetting(typeResurrect, TypeOf(stack));
    for (const ResurrectSetting *s : {own, type})
    {
        if (!s)
            continue;
        if (now.on < 0)
            now.on = s->on;
        if (!now.hitPoints)
            now.hitPoints = s->hitPoints;
        if (!now.charges)
            now.charges = s->charges;
    }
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
    const INT32 id = IdOf(stack);
    const EnchanterSetting *own = id >= 0 ? &stackEnchanter[id] : nullptr;
    const EnchanterSetting *type = TypeSetting(typeEnchanter, TypeOf(stack));
    for (const EnchanterSetting *s : {own, type})
    {
        if (!s)
            continue;
        if (now.on < 0)
            now.on = s->on;
        if (!now.power)
            now.power = s->power;
        if (!now.interval)
            now.interval = s->interval;
        if (now.spells.empty())
            now.spells = s->spells;
    }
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
    const INT32 id = IdOf(stack);
    if (id >= 0 && stackSettings[id].on >= 0)
        return stackSettings[id].on;
    const T *type = TypeSetting(typeSettings, TypeOf(stack));
    return type ? type->on : -1;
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
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->esi);
    if (KindOf(stack) != KIND_ARCHANGEL)
        return EXEC_DEFAULT;
    c->eax = Field<INT32>(stack, st::COUNT) * ResurrectFor(stack).hitPoints;
    c->return_address = CAST_HIT_POINTS_NEXT;
    return NO_EXEC_DEFAULT;
}

int __stdcall HookHintDispatch(LoHook *, HookContext *c)
{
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

INT32 ResurrectCount(H3CombatCreature *caster, H3CombatCreature *corpse)
{
    // 0x447050 for Archangels: the dead of that stack, at most hit points / its creature's hit points.
    const INT32 dead = Field<INT32>(corpse, st::COUNT_AT_START) - Field<INT32>(corpse, st::COUNT);
    const INT32 hitPoints = (std::max)(Field<INT32>(corpse, st::HIT_POINTS), 1);
    const INT64 total = INT64(Field<INT32>(caster, st::COUNT)) * ResurrectFor(caster).hitPoints;
    return INT32((std::min)(INT64(dead), total / hitPoints));
}

INT32 __stdcall HookResurrectAmount(HiHook *h, H3CombatCreature *caster, H3CombatCreature *corpse)
{
    const Kind kind = KindOf(caster);
    if (kind == KIND_ARCHANGEL && corpse)
        return ResurrectCount(caster, corpse);
    if (kind == KIND_BLOCKED && TypeOf(caster) == ARCHANGEL)
        return 0;
    return THISCALL_2(INT32, h->GetDefaultFunc(), caster, corpse);
}

INT32 __stdcall HookCanResurrectAt(HiHook *h, H3CombatCreature *caster, INT32 hex)
{
    const Kind kind = KindOf(caster);
    if (kind == KIND_BLOCKED && TypeOf(caster) == ARCHANGEL)
        return 0;
    if (kind != KIND_ARCHANGEL)
        return THISCALL_2(BOOL8, h->GetDefaultFunc(), caster, hex) ? 1 : 0;
    H3CombatManager *combat = H3CombatManager::Get();
    const INT32 side = FightingSide(caster);
    if (!combat || Field<INT32>(caster, SPELL_CHARGES) <= 0 || !THISCALL_3(BOOL8, SPELLS_ALLOWED, combat, side, 0))
        return 0;
    H3CombatCreature *corpse = THISCALL_4(H3CombatCreature *, CORPSE_AT, combat, side, hex, 1);
    return corpse && ResurrectCount(caster, corpse) > 0 ? 1 : 0;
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
    spellDamageStacks.push_back(reinterpret_cast<H3CombatCreature *>(c->edi));
    return EXEC_DEFAULT;
}

int __stdcall HookSpellDamageAfter(LoHook *, HookContext *)
{
    if (!spellDamageStacks.empty())
        spellDamageStacks.pop_back();
    return EXEC_DEFAULT;
}

INT32 __stdcall HookSpellDamageType(HiHook *h, INT32 damage, INT32 spell, INT32 type)
{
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

// !!FU(MVB_SetResurrector):P(stack)/(1, 0, -1)/(hit points per creature, 0 = 100)/(casts, 0 = the Archangel's,
//                          -1 = unlimited);
void __stdcall OnSetResurrector(Era::TEvent *)
{
    const INT32 id = ArgId();
    if (id < 0)
        return;
    ResurrectSetting &s = stackResurrect[id];
    s.on = Clamp(Era::x[2], -1, 1);
    s.hitPoints = (std::max)(Era::x[3], 0);
    s.charges = ChargesArg(Era::x[4]);
    ApplyCharges(id, s.charges, ARCHANGEL);
}

// !!FU(MVB_GetResurrector):P(stack)/?(1 resurrects)/?(hit points per creature)/?(casts left);
void __stdcall OnGetResurrector(Era::TEvent *)
{
    H3CombatCreature *stack = ArgStack();
    if (!stack)
    {
        Era::x[2] = Era::x[3] = Era::x[4] = 0;
        return;
    }
    const Kind kind = KindOf(stack);
    Era::x[2] = kind == KIND_ARCHANGEL || (kind == KIND_DEFAULT && TypeOf(stack) == ARCHANGEL) ? 1 : 0;
    Era::x[3] = ResurrectFor(stack).hitPoints;
    Era::x[4] = Field<INT32>(stack, SPELL_CHARGES);
}

// !!FU(MVB_SetResurrectorType):P(creature)/(1, 0, -1)/(hit points)/(casts);
void __stdcall OnSetResurrectorType(Era::TEvent *)
{
    const INT32 type = Era::x[1];
    if (!ValidType(type))
        return;
    ResurrectSetting &s = typeResurrect[type];
    s.on = Clamp(Era::x[2], -1, 1);
    s.hitPoints = (std::max)(Era::x[3], 0);
    s.charges = ChargesArg(Era::x[4]);
}

// !!FU(MVB_GetResurrectorType):P(creature)/?(setting)/?(hit points)/?(casts setting);
void __stdcall OnGetResurrectorType(Era::TEvent *)
{
    const ResurrectSetting *s = TypeSetting(typeResurrect, Era::x[1]);
    Era::x[2] = s ? s->on : -1;
    Era::x[3] = s && s->hitPoints ? s->hitPoints : 100;
    Era::x[4] = s ? s->charges : 0;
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

void InstallAbilityHooks(PatcherInstance *pi)
{
    const auto spliceable = [](UINT address, const char *original) {
        return CodeMatches(address, original) || ByteAt(address) == 0xE9;
    };

    // Creature spells: all four tables, or none (half of them would let a stack cast what it cannot show).
    if (CodeMatches(CAN_CAST_DISPATCH, "8B 46 34 8D 48 F3") && CodeMatches(CAST_DISPATCH, "8B 46 34 8B 96 DC 00 00 00") &&
        CodeMatches(HINT_DISPATCH, "8B 7B 34 83 C7 F3") && CodeMatches(AI_DISPATCH, "8B 48 34 83 C1 F3"))
    {
        if (pi->WriteLoHook(CAN_CAST_DISPATCH, HookCanCastDispatch) && pi->WriteLoHook(CAST_DISPATCH, HookCastDispatch) &&
            pi->WriteLoHook(HINT_DISPATCH, HookHintDispatch) && pi->WriteLoHook(AI_DISPATCH, HookAiDispatch))
            hookBits |= HOOK_CREATURE_SPELLS;
    }
    // Faerie Dragon: F and the cast cursor on enemies.
    if (CodeMatches(F_KEY_TYPE, "81 F9 86 00 00 00") && CodeMatches(CURSOR_TARGET_SIDE, "3B 8E C0 32 01 00"))
    {
        if (pi->WriteLoHook(F_KEY_TYPE, HookFKeyType) && pi->WriteLoHook(CURSOR_TARGET_SIDE, HookCursorTargetSide))
            hookBits |= HOOK_CASTER_CONTROLS;
    }
    // Turn start: the Faerie Dragon's new spell, the Enchanters' mass spell, casts for the battle.
    if (CodeMatches(TURN_START_TYPE, "8B 43 34 83 E8 3D") && pi->WriteLoHook(TURN_START_TYPE, HookTurnStartType))
        hookBits |= HOOK_ABILITY_TURN;
    // Archangel: hit points per creature and the AI's resurrection plan.
    if (spliceable(RESURRECT_AMOUNT, "55 8B EC 83 EC 08") && spliceable(CAN_RESURRECT_AT, "55 8B EC 83 EC 08") &&
        CodeMatches(CAST_HIT_POINTS, "8D 04 80 8D 04 80 C1 E0 02") && CodeMatches(AI_RESURRECT_TYPE, "8B 47 34 89 75 F0"))
    {
        if (pi->WriteHiHook(RESURRECT_AMOUNT, SPLICE_, THISCALL_, HookResurrectAmount) &&
            pi->WriteHiHook(CAN_RESURRECT_AT, SPLICE_, THISCALL_, HookCanResurrectAt) &&
            pi->WriteLoHook(CAST_HIT_POINTS, HookCastHitPoints) && pi->WriteLoHook(AI_RESURRECT_TYPE, HookAiResurrectType))
            hookBits |= HOOK_RESURRECTOR;
    }
    // Golems.
    if (spliceable(SPELL_DAMAGE_TYPE, "55 8B EC 8B 45 08") && CodeMatches(SPELL_DAMAGE_TARGET, "8B 4F 34 8B D6 51 8B C8") &&
        CodeMatches(SPELL_DAMAGE_AFTER, "8B 4D F0 57 56 50"))
    {
        if (pi->WriteLoHook(SPELL_DAMAGE_TARGET, HookSpellDamageTarget) &&
            pi->WriteLoHook(SPELL_DAMAGE_AFTER, HookSpellDamageAfter) &&
            pi->WriteHiHook(SPELL_DAMAGE_TYPE, SPLICE_, FASTCALL_, HookSpellDamageType))
            hookBits |= HOOK_SPELL_REDUCE;
    }
}
} // namespace mvb
