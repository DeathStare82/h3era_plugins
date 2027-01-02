// MV_SpellsExtender: map objects and hero meetings that teach spells 70+.
//
// How the game does it (h3era.exe, read from its disassembly):
//   - Shrines of Magic Incantation / Gesture / Thought (objects 88/89/90) keep their spell in 10 bits of the map
//     object (bits 13..22, up to 1023). At the start of a map a random shrine gets its spell from 0x4C9260
//     (thiscall H3Main, level mask -> spell): every spell 0..69 of that level with a school, each once
//     (H3Main::disabledShrines) until all were given out, then again from the start.
//   - Visiting a shrine (0x4A5280), a Scholar with a spell (0x4A4A30), and the computer's value of such a visit
//     (0x529DB0) read H3Hero::learnedSpells[spell] directly ("the hero knows it already"). For spell 70+ that byte
//     is another hero field, so those three reads go to this plugin.
//   - Pandora's boxes and events (0x4A01xx) and Seer's huts (0x5742xx) read the same byte for the spells they give.
//   - Two heroes meeting (0x4A25B0): the Scholar skill ("Training" in the mod) lets each learn the other's spells
//     up to level min(his Wisdom, the higher Scholar) + 2, for spells 0..69 only. This plugin does the same for
//     spells 70+ right after the game's loop, and puts them in the game's list so its window shows them.
// Learning itself always goes through H3Hero::LearnSpell, which HeroSpells.cpp hooks for spells 70+.
#include "MvSpells.h"
#include <vector>

namespace mvs
{
namespace
{
constexpr UINT SHRINE_PICK = 0x4C9260;        // thiscall(H3Main, level mask) -> spell, ret 4
constexpr UINT SHRINE_KNOWN = 0x4A5364;       // shrine visit: mov al,[esi+edi+3EAh] (esi spell, edi hero)
constexpr UINT SCHOLAR_KNOWN = 0x4A4A59;      // Scholar visit: mov al,[edi+ebx+3EAh] (edi spell, ebx hero)
constexpr UINT AI_LEARN_KNOWN = 0x529DD3;     // computer's value of a spell to learn: mov al,[esi+edi+3EAh]
constexpr UINT REWARD_KNOWN = 0x4A021A;       // Pandora's box / event spells: mov al,[ecx+edi+3EAh] (ecx spell)
constexpr UINT SEER_KNOWN = 0x574237;         // Seer's hut reward spell: mov al,[esi+edi+3EAh] (esi spell)
constexpr UINT EXCHANGE_LOOP_END = 0x4A274D;  // hero meeting, Scholar part: after the loop over spells 0..69
constexpr UINT HAS_ARTIFACT = 0x4D9460;       // thiscall(hero, artifact) -> BOOL8 (0 = the spell book)
constexpr UINT VECTOR_INT_INSERT = 0x51B3A0;  // vector<int>::insert(pos, const int &), thiscall, ret 8
constexpr UINT HUMAN_VIEW = 0x4BAA40;         // thiscall(player) -> BOOL8: a human watches (the window is shown)
constexpr UINT ACTIVE_PLAYER = 0x69CCFC;      // H3Player * of the player whose turn it is
constexpr INT32 SKILL_WISDOM = 7, SKILL_SCHOLAR = 18;

BYTE shrineUsed[MAX_SPELLS]; // spells 70+ already given to a shrine on this map

INT32 Random(INT32 low, INT32 high)
{
    return FASTCALL_2(INT32, fn::RANDOM_RANGE, low, high);
}

bool LevelInMask(INT32 level, UINT32 mask)
{
    return level >= 1 && level <= 5 && ((mask >> (level - 1)) & 1);
}

// Can spell 70+ be a shrine's spell? JSON "shrine": "1" yes, "0" no; no key: yes when a mage guild can have it
// (guild_chance above 0 for some town). It also needs a school (as the game's spells) and its pictures.
bool ShrineSpell(INT32 spell)
{
    if (spell < HERO_SPELL_BYTES || spell >= TableSize() || spell >= MAX_SPELLS)
        return false;
    if (spell >= FIRST_JSON_SPELL && !TableReady())
        return false;
    const JsonSpell *json = FindJsonSpell(spell);
    if (!json || json->shrine == 0 || !HasGraphics(spell))
        return false;
    const H3Spell &s = H3Spell::Get()[spell];
    if (INT32(s.school) == 0)
        return false;
    if (json->shrine == 1)
        return true;
    for (INT32 t = 0; t < NATIVE_TOWN_TYPES; ++t)
        if (s.chanceToGet[t] > 0)
            return true;
    for (INT32 chance : json->guildChance)
        if (chance > 0)
            return true;
    return false;
}

// The game's own count of spells 0..69 it could still give (0x4C9279).
INT32 NativeLeft(const H3Main *main, UINT32 mask, bool ignoreUsed)
{
    const H3Spell *table = H3Spell::Get();
    INT32 count = 0;
    for (INT32 s = 0; s < HERO_SPELL_BYTES; ++s)
    {
        if (!LevelInMask(table[s].level, mask) || INT32(table[s].school) == 0)
            continue;
        if (ignoreUsed ? main->disabledSpells[s] != 0 : main->disabledShrines[s] != 0)
            continue;
        ++count;
    }
    return count;
}

std::vector<INT32> ExtraLeft(UINT32 mask)
{
    std::vector<INT32> list;
    const H3Spell *table = H3Spell::Get();
    for (INT32 s = HERO_SPELL_BYTES; s < TableSize() && s < MAX_SPELLS; ++s)
        if (!shrineUsed[s] && LevelInMask(table[s].level, mask) && ShrineSpell(s))
            list.push_back(s);
    return list;
}

// A random shrine spell: the game's spells and spells 70+ all have the same chance, each once until all of that
// level were given out (as the game does with its own).
INT32 __stdcall HookShrinePick(HiHook *hook, H3Main *main, UINT32 mask)
{
    if (!main)
        return THISCALL_2(INT32, hook->GetDefaultFunc(), main, mask);
    std::vector<INT32> extra = ExtraLeft(mask);
    INT32 native = NativeLeft(main, mask, false);
    if (native == 0 && extra.empty())
    {
        // All given out: both lists start again (the game's list is started again by the game itself).
        const H3Spell *table = H3Spell::Get();
        for (INT32 s = HERO_SPELL_BYTES; s < TableSize() && s < MAX_SPELLS; ++s)
            if (LevelInMask(table[s].level, mask))
                shrineUsed[s] = 0;
        extra = ExtraLeft(mask);
        if (extra.empty())
            return THISCALL_2(INT32, hook->GetDefaultFunc(), main, mask);
        native = NativeLeft(main, mask, true);
    }
    const INT32 roll = Random(0, native + INT32(extra.size()) - 1);
    if (roll < native)
        return THISCALL_2(INT32, hook->GetDefaultFunc(), main, mask);
    const INT32 spell = extra[roll - native];
    shrineUsed[spell] = 1;
    return spell;
}

// "The hero knows this spell already": learnedSpells[spell] for 0..69, the plugin's table for 70+.
bool KnowsForObject(const H3Hero *hero, INT32 spell)
{
    if (spell < 0 || spell >= TableSize())
        return true; // not a spell: nothing to learn
    return HeroLearned(hero, spell);
}

void SetAl(HookContext *c, bool value)
{
    c->eax = (c->eax & ~0xFF) | (value ? 1 : 0);
}

_LHF_(HookShrineKnown)
{
    const INT32 spell = c->esi;
    if (spell >= 0 && spell < HERO_SPELL_BYTES)
        return EXEC_DEFAULT;
    SetAl(c, KnowsForObject(reinterpret_cast<H3Hero *>(c->edi), spell));
    c->return_address = SHRINE_KNOWN + 7;
    return NO_EXEC_DEFAULT;
}

_LHF_(HookScholarKnown)
{
    const INT32 spell = c->edi;
    if (spell >= 0 && spell < HERO_SPELL_BYTES)
        return EXEC_DEFAULT;
    SetAl(c, KnowsForObject(reinterpret_cast<H3Hero *>(c->ebx), spell));
    c->return_address = SCHOLAR_KNOWN + 7;
    return NO_EXEC_DEFAULT;
}

_LHF_(HookAiLearnKnown)
{
    const INT32 spell = c->edi;
    if (spell >= 0 && spell < HERO_SPELL_BYTES)
        return EXEC_DEFAULT;
    SetAl(c, KnowsForObject(reinterpret_cast<H3Hero *>(c->esi), spell));
    c->return_address = AI_LEARN_KNOWN + 7;
    return NO_EXEC_DEFAULT;
}

_LHF_(HookRewardKnown)
{
    const INT32 spell = c->ecx;
    if (spell >= 0 && spell < HERO_SPELL_BYTES)
        return EXEC_DEFAULT;
    SetAl(c, KnowsForObject(reinterpret_cast<H3Hero *>(c->edi), spell));
    c->return_address = REWARD_KNOWN + 7;
    return NO_EXEC_DEFAULT;
}

_LHF_(HookSeerKnown)
{
    const INT32 spell = c->esi;
    if (spell >= 0 && spell < HERO_SPELL_BYTES)
        return EXEC_DEFAULT;
    SetAl(c, KnowsForObject(reinterpret_cast<H3Hero *>(c->edi), spell));
    c->return_address = SEER_KNOWN + 7;
    return NO_EXEC_DEFAULT;
}

bool HasSpellBook(H3Hero *hero)
{
    return THISCALL_2(BOOL8, HAS_ARTIFACT, hero, 0) != 0;
}

INT32 LearnLimit(const H3Hero *learner, INT32 scholar)
{
    const INT32 byWisdom = learner->secSkill[SKILL_WISDOM] + 2;
    return byWisdom < scholar + 2 ? byWisdom : scholar + 2;
}

// Hero meeting, after the game's Scholar loop over spells 0..69. edi / ebx = the two heroes (edi has the higher
// Scholar). [ebp-5Ch] = spells edi learned, [ebp-4Ch] = spells ebx learned (vector<int>, shown in the window).
_LHF_(HookScholarExchange)
{
    H3Hero *a = reinterpret_cast<H3Hero *>(c->edi);
    H3Hero *b = reinterpret_cast<H3Hero *>(c->ebx);
    if (!a || !b || a == b)
        return EXEC_DEFAULT;
    INT32 scholar = a->secSkill[SKILL_SCHOLAR];
    if (b->secSkill[SKILL_SCHOLAR] > scholar)
        scholar = b->secSkill[SKILL_SCHOLAR];
    if (scholar <= 0 || !HasSpellBook(a) || !HasSpellBook(b))
        return EXEC_DEFAULT;
    const INT32 limitA = LearnLimit(a, scholar);
    const INT32 limitB = LearnLimit(b, scholar);
    void *player = *reinterpret_cast<void **>(ACTIVE_PLAYER);
    const bool shown = player && THISCALL_1(BOOL8, HUMAN_VIEW, player) != 0;
    void *learnedByA = reinterpret_cast<void *>(c->ebp - 0x5C);
    void *learnedByB = reinterpret_cast<void *>(c->ebp - 0x4C);
    const H3Spell *table = H3Spell::Get();
    for (INT32 spell = HERO_SPELL_BYTES; spell < TableSize() && spell < MAX_SPELLS; ++spell)
    {
        if (!HasGraphics(spell))
            continue; // the window shows its picture
        const bool aKnows = HeroLearned(a, spell);
        const bool bKnows = HeroLearned(b, spell);
        if (aKnows == bKnows)
            continue;
        H3Hero *learner = aKnows ? b : a;
        if (table[spell].level > (aKnows ? limitB : limitA))
            continue;
        THISCALL_2(void, fn::LEARN_SPELL, learner, spell);
        if (!shown)
            continue;
        void *list = aKnows ? learnedByB : learnedByA;
        INT32 *end = *reinterpret_cast<INT32 **>(reinterpret_cast<BYTE *>(list) + 8);
        INT32 value = spell;
        THISCALL_3(void, VECTOR_INT_INSERT, list, end, &value);
    }
    return EXEC_DEFAULT; // the game goes on: mov ecx,[ebp-58h] (read after this, so the new list is seen)
}
} // namespace

void ResetShrineSpells()
{
    for (BYTE &used : shrineUsed)
        used = 0;
}

void InstallMapObjectHooks(PatcherInstance *pi)
{
    // push ebp / mov ebp,esp / sub esp,0Ch / mov edx,[687FA8h] (or a splice of another mod)
    const bool pickOk = CodeMatches(SHRINE_PICK, "55 8B EC 83 EC 0C 8B 15 A8 7F 68 00") || ByteAt(SHRINE_PICK) == 0xE9;
    if (pickOk && CodeMatches(SHRINE_KNOWN, "8A 84 3E EA 03 00 00") && CodeMatches(AI_LEARN_KNOWN, "8A 84 3E EA 03 00 00") &&
        pi->WriteHiHook(SHRINE_PICK, SPLICE_, THISCALL_, HookShrinePick) && pi->WriteLoHook(SHRINE_KNOWN, HookShrineKnown) &&
        pi->WriteLoHook(AI_LEARN_KNOWN, HookAiLearnKnown))
        hookBits |= HOOK_SHRINE;
    else
        Log("  shrine hooks skipped: 0x4C9260 / 0x4A5364 / 0x529DD3 are not the expected code - shrines keep 0..69");

    // Scholar object: mov al,[edi+ebx+3EAh].  Hero meeting: mov ecx,[ebp-58h] / test ecx,ecx / jnz
    if (CodeMatches(SCHOLAR_KNOWN, "8A 84 1F EA 03 00 00") && CodeMatches(EXCHANGE_LOOP_END, "8B 4D A8 85 C9 75 07") &&
        CodeMatches(VECTOR_INT_INSERT, "55 8B EC 83 EC 0C") && pi->WriteLoHook(SCHOLAR_KNOWN, HookScholarKnown) &&
        pi->WriteLoHook(EXCHANGE_LOOP_END, HookScholarExchange))
        hookBits |= HOOK_SCHOLAR;
    else
        Log("  Scholar hooks skipped: 0x4A4A59 / 0x4A274D are not the expected code - meetings exchange 0..69 only");

    // Pandora's boxes / events (0x4A01xx) and Seer's huts (0x5742xx): "the hero knows it already" for spells 70+
    if (CodeMatches(REWARD_KNOWN, "8A 84 39 EA 03 00 00") && CodeMatches(SEER_KNOWN, "8A 84 3E EA 03 00 00") &&
        pi->WriteLoHook(REWARD_KNOWN, HookRewardKnown) && pi->WriteLoHook(SEER_KNOWN, HookSeerKnown))
        hookBits |= HOOK_REWARDS;
    else
        Log("  Pandora / event / Seer's hut hooks skipped: 0x4A021A / 0x574237 are not the expected code");
}
} // namespace mvs
