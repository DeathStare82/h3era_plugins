// Damage of cast spells on stacks: the trigger MVB_OnSpellDamage and the stack setting MVB_SetSpellNullify.
//
// Every damage spell ends in army::Damage (0x443DB0, this = stack, one argument = damage, returns the creatures
// killed). That function does all a hit does to a stack: hit points, deaths, the getting-hit animation (it sets the
// stack's flag 0xE9, which the following spell animation 0x468570 plays as "getting hit" or "defend"), a clone's end
// (a Clone stack, flag 0x800000, loses every creature whatever the damage, even 0) and the end of Blind, Stone and
// Paralyze. The plugin hooks the eleven calls of it that cast spells make; a nullified hit skips the call: the
// spell's own animation still plays on the stack, the stack does not move, loses nothing, and a clone stays.
// Hooked at the first battle (InstallLateHooks), after every other mod has put its patches in.
#include "MvCore.h"

namespace mvb
{
INT32 spellDamageSites = 0;

namespace
{
constexpr UINT APPLY_DAMAGE = 0x443DB0; // army::Damage(damage) -> killed

enum SpellFrom : UINT8
{
    SPELL_ARG8,  // [ebp+8]: the spell argument of CastSpell 0x5A0140 (the call is in CastSpell itself)
    SPELL_ESI,   // esi: 0x5A4C80 keeps the spell there (pushed for 0x5A7BF0 just before)
    SPELL_FIXED, // one spell only
};

struct DamageSite
{
    UINT call; // "call 443DB0h": ecx = the stack, the damage pushed
    const char *name;
    SpellFrom spell;
    INT32 fixedSpell;
    bool cast; // cast in the acting side's action (false: a Land Mine or a Fire Wall the stack walked into)
};

const DamageSite DAMAGE_SITES[] = {
    {0x5A0D02, "magic arrow", SPELL_ARG8, 0, true},       // CastSpell 0x5A0140, spell 15
    {0x5A0DA8, "ice bolt", SPELL_ARG8, 0, true},          // 16
    {0x5A0E6B, "lightning bolt", SPELL_ARG8, 0, true},    // 17, and 57 (Titan's Lightning Bolt)
    {0x5A0EDB, "implosion", SPELL_ARG8, 0, true},         // 18
    {0x5A1065, "death ripple", SPELL_ARG8, 0, true},      // 24, every stack in turn
    {0x5A1262, "destroy undead", SPELL_ARG8, 0, true},    // 25, every undead stack in turn
    {0x5A4DED, "area spells", SPELL_ESI, 0, true},        // 0x5A4C80: 20 Frost Ring, 21 Fireball, 22 Inferno, 23 Meteor
    {0x5A4FA8, "armageddon", SPELL_FIXED, 26, true},      // 0x5A4ED0
    {0x5A6886, "chain lightning", SPELL_FIXED, 19, true}, // 0x5A6670, every stack the bolt jumps to
    {0x59FF34, "land mine", SPELL_FIXED, 11, false},      // 0x59FE50
    {0x5A009F, "fire wall", SPELL_FIXED, 13, false},      // 0x59FFE0
};
constexpr INT32 SITE_COUNT = INT32(sizeof(DAMAGE_SITES) / sizeof(DAMAGE_SITES[0]));

bool nullifyStack[STACK_IDS] = {};

INT32 SiteIndex(UINT call)
{
    for (INT32 i = 0; i < SITE_COUNT; ++i)
        if (DAMAGE_SITES[i].call == call)
            return i;
    return -1;
}

INT32 SpellOf(const DamageSite &site, const HookContext *c)
{
    switch (site.spell)
    {
    case SPELL_ARG8: return Field<INT32>(reinterpret_cast<void *>(c->ebp), 0x8);
    case SPELL_ESI: return c->esi;
    default: return site.fixedSpell;
    }
}

// What army::Damage would kill (0x443DB0): a clone loses all.
INT32 KilledBy(const H3CombatCreature *stack, INT32 damage)
{
    const INT32 count = Field<INT32>(stack, st::COUNT);
    if (Field<UINT>(stack, st::FLAGS) & flag::REAL_CLONE)
        return count;
    const INT32 hitPoints = Field<INT32>(stack, st::HIT_POINTS);
    if (hitPoints <= 0 || damage <= 0)
        return 0;
    const INT64 killed = (INT64(damage) + Field<INT32>(stack, st::HEALTH_LOST)) / hitPoints;
    return INT32((std::min)(killed, INT64(count)));
}

int __stdcall HookSpellDamage(LoHook *hook, HookContext *c)
{
    MVB_FIRST_CALL("HookSpellDamage");
    const UINT call = hook->GetAddress();
    const INT32 index = SiteIndex(call);
    H3CombatCreature *stack = reinterpret_cast<H3CombatCreature *>(c->ecx);
    H3CombatManager *combat = H3CombatManager::Get();
    if (index < 0 || !stack || !combat)
        return EXEC_DEFAULT;
    const DamageSite &site = DAMAGE_SITES[index];
    INT32 &damage = *reinterpret_cast<INT32 *>(c->esp); // the argument of the call
    const INT32 id = StackId(stack);
    INT32 args[7];
    args[0] = SpellOf(site, c);
    args[1] = id;
    args[2] = damage;
    args[3] = id >= 0 && id < STACK_IDS && nullifyStack[id] ? 1 : 0;
    args[4] = site.cast ? Field<INT32>(combat, cm::ACTIVE_SIDE) : -1;
    args[5] = KilledBy(stack, damage);
    args[6] = index + 1;
    bool nullify = args[3] != 0;
    INT32 results[16];
    if (CallErmFunction("MVB_OnSpellDamage", args, 7, results))
    {
        nullify = results[3] != 0;
        if (!nullify && results[2] != args[2])
            damage = (std::max)(results[2], 0);
    }
    if (!nullify)
        return EXEC_DEFAULT;
    c->eax = 0;   // no creature killed
    c->esp += 4;  // the damage argument, which the call would have taken off (ret 4)
    c->return_address = call + 5;
    return NO_EXEC_DEFAULT;
}

// !!FU(MVB_SetSpellNullify):P(stack)/(1 on, 0 off);
//   on: cast spells' damage does nothing to the stack (no hit points, no deaths, no getting-hit animation, a clone
//   stays). For the battle; MVB_OnSpellDamage can still decide each hit (x4).
void __stdcall OnSetSpellNullify(Era::TEvent *)
{
    const INT32 id = Era::x[1];
    if (id >= 0 && id < STACK_IDS)
        nullifyStack[id] = Era::x[2] > 0;
}

// !!FU(MVB_GetSpellNullify):P(stack)/?(1 on, 0 off);
void __stdcall OnGetSpellNullify(Era::TEvent *)
{
    const INT32 id = Era::x[1];
    Era::x[2] = id >= 0 && id < STACK_IDS && nullifyStack[id] ? 1 : 0;
}

void ResetNullify()
{
    for (bool &on : nullifyStack)
        on = false;
}

// Plugin handlers of an event run before the scripts' own, so settings made in !?FU(OnBeforeBattleUniversal)
// survive this reset.
void __stdcall OnBattleStart(Era::TEvent *)
{
    ResetNullify();
}

void __stdcall OnBattleEnd(Era::TEvent *)
{
    ResetNullify();
}
} // namespace

void RegisterSpellDamage()
{
    Era::RegisterHandler(OnSetSpellNullify, "MVB_SetSpellNullify");
    Era::RegisterHandler(OnGetSpellNullify, "MVB_GetSpellNullify");
    Era::RegisterHandler(OnBattleStart, "OnBeforeBattleUniversal");
    Era::RegisterHandler(OnBattleEnd, "OnAfterBattleUniversal");
}

void ResetSpellDamageGame()
{
    ResetNullify();
}

// A site goes in when its call still goes to army::Damage, or when another mod put its own call or jump at the very
// address (patcher_x86 keeps it and runs it unless the hit is nullified).
void InstallSpellDamageHooks(PatcherInstance *pi)
{
    Log("Spell damage (MVB_OnSpellDamage, MVB_SetSpellNullify):");
    if (!HookSwitch("spell_damage"))
    {
        Log("  -> spell_damage: OFF");
        return;
    }
    INT32 hooked = 0;
    for (const DamageSite &site : DAMAGE_SITES)
    {
        const bool original = IsCallTo(site.call, APPLY_DAMAGE);
        const UINT8 op = ByteAt(site.call);
        const bool shared = !original && (op == 0xE8 || op == 0xE9);
        Log("  %-24s 0x%06X  %s  %s%s", site.name, site.call, CodeBytes(site.call, 10).c_str(),
            original ? "original" : shared ? "another mod's call or jump here (shared)" : "CHANGED by another mod: not hooked",
            original ? "" : JumpsIn(site.call, 10).c_str());
        if ((original || shared) && pi->WriteLoHook(site.call, HookSpellDamage))
        {
            WatchSite(site.name, site.call);
            ++hooked;
        }
    }
    spellDamageSites = hooked;
    if (hooked == SITE_COUNT)
        hookBits |= HOOK_SPELL_DAMAGE;
    Log("  -> spell_damage: %s (%d of %d sites)", hooked == SITE_COUNT ? "on" : hooked ? "PARTLY" : "OFF", hooked,
        SITE_COUNT);
}
} // namespace mvb
