// MV_SpellsExtender: spells 70+ known by heroes, and the ERM functions for them.
#include "MvSpells.h"
#include <cstring>

namespace mvs
{
namespace
{
constexpr INT32 WORDS = MAX_SPELLS / 32;
UINT32 learned[MAX_HEROES][WORDS]; // spells 70.. learned by hero H3Hero::id

constexpr UINT32 SAVE_MAGIC = 0x3153564D; // "MVS1"
const char *const SAVE_SECTION = "MvSpellsExtender.HeroSpells";

struct SaveData
{
    UINT32 magic;
    INT32 heroes;
    INT32 words;
    UINT32 bits[MAX_HEROES][WORDS];
};

INT32 HeroSlot(const H3Hero *hero)
{
    if (!hero)
        return -1;
    const INT32 id = hero->id;
    return id >= 0 && id < MAX_HEROES ? id : -1;
}

bool ExtLearned(INT32 slot, INT32 spell)
{
    if (slot < 0 || spell < HERO_SPELL_BYTES || spell >= MAX_SPELLS)
        return false;
    return (learned[slot][spell >> 5] >> (spell & 31)) & 1;
}

void SetExtLearned(INT32 slot, INT32 spell, bool on)
{
    if (slot < 0 || spell < HERO_SPELL_BYTES || spell >= MAX_SPELLS || spell >= TableSize())
        return;
    if (on)
        learned[slot][spell >> 5] |= 1u << (spell & 31);
    else
        learned[slot][spell >> 5] &= ~(1u << (spell & 31));
}

bool WearsScroll(const H3Hero *hero, INT32 spell)
{
    for (INT32 i = 0; i < 19; ++i)
        if (hero->bodyArtifacts[i].id == SPELL_SCROLL && hero->bodyArtifacts[i].subtype == spell)
            return true;
    return false;
}

bool HasArtifact(const H3Hero *hero, INT32 artifact)
{
    for (INT32 i = 0; i < 19; ++i)
        if (hero->bodyArtifacts[i].id == artifact)
            return true;
    for (INT32 i = 0; i < 64; ++i)
        if (hero->backpackArtifacts[i].id == artifact)
            return true;
    return false;
}

// H3Hero::LearnSpell (0x4D95A0) is called by 19 places: mage guild, shrines, scholars, Pandora's box, events,
// Eagle Eye, the Scholar skill... Spells 70+ go to this plugin instead of past learnedSpells[70]. (The hero's
// starting spell and map-made hero spells are written directly, but those come from 0..69 lists.)
void __stdcall HookLearnSpell(HiHook *h, H3Hero *hero, INT32 spell)
{
    if (spell >= 0 && spell < HERO_SPELL_BYTES)
    {
        THISCALL_2(void, h->GetDefaultFunc(), hero, spell);
        return;
    }
    SetExtLearned(HeroSlot(hero), spell, true);
}

// ERM !!HE#:M#/$ (WoG's ERM_Hero, compiled into h3era.exe). There [ebp-0x380] = the hero, [ebp-0x300] = the
// command (Mes), [ebp-0x54] = its first number (the spell).
constexpr UINT ERM_APPLY = 0x74195D;      // WoG Apply(variable, size, Mes *, index), cdecl: not 0 = it was a "?" get
constexpr UINT ERM_HE_M_RANGE = 0x74598E; // M#/$: jmp taken when # is not 0..69 (the command is then ignored)
constexpr UINT ERM_HE_M_CHECK = 0x745950; // the check form: flag 1 = availableSpell[#]
constexpr UINT ERM_NEXT_COMMAND = 0x74943B;
constexpr UINT ERM_FLAG_1 = 0x91F2E0;

H3Hero *ErmHero(HookContext *c)
{
    return *reinterpret_cast<H3Hero **>(c->ebp - 0x380);
}
INT32 ErmSpell(HookContext *c)
{
    return *reinterpret_cast<INT32 *>(c->ebp - 0x54);
}

// !!HE#:M(spell 70+)/?$ gets 1 when learned, /1 learns it, /0 forgets it (as 0..69: the learned spell).
_LHF_(HookErmHeroSpell)
{
    H3Hero *hero = ErmHero(c);
    const INT32 spell = ErmSpell(c);
    if (!hero || spell < HERO_SPELL_BYTES || spell >= TableSize())
        return EXEC_DEFAULT;
    BYTE value = ExtLearned(HeroSlot(hero), spell) ? 1 : 0;
    if (!CDECL_4(INT32, ERM_APPLY, &value, 1, reinterpret_cast<void *>(c->ebp - 0x300), 1))
        SetExtLearned(HeroSlot(hero), spell, value != 0);
    c->return_address = ERM_NEXT_COMMAND;
    return NO_EXEC_DEFAULT;
}

// The check form sets flag 1 from availableSpell; for spell 70+: usable (learned, worn scroll, JSON artifact).
_LHF_(HookErmHeroSpellCheck)
{
    H3Hero *hero = ErmHero(c);
    const INT32 spell = ErmSpell(c);
    if (!hero || spell < HERO_SPELL_BYTES || spell >= TableSize())
        return EXEC_DEFAULT;
    *reinterpret_cast<BYTE *>(ERM_FLAG_1) = HeroUsable(hero, spell) ? 1 : 0;
    c->return_address = ERM_NEXT_COMMAND;
    return NO_EXEC_DEFAULT;
}

// 0x4D988D: mov [ebx+eax+0x430], dl - a worn spell scroll (eax = its spell) makes the spell available.
// For spell 70+ that byte is not the hero's spell any more: skip it (HeroUsable looks at worn scrolls itself).
_LHF_(HookScrollSlot)
{
    if (c->eax >= 0 && c->eax < HERO_SPELL_BYTES)
        return EXEC_DEFAULT;
    c->return_address = 0x4D9894;
    return NO_EXEC_DEFAULT;
}

INT32 Bool(bool value)
{
    return value ? 1 : 0;
}

// !!FU(MVS_HasSpell):P(hero)/(spell)/?(learned 0/1)/?(usable 0/1);
// learned = in the hero's spell book for good. usable = learned, or a worn scroll, or an artifact from the JSON.
void __stdcall OnHasSpell(Era::TEvent *)
{
    const H3Hero *hero = HeroById(Era::x[1]);
    const INT32 spell = Era::x[2];
    Era::x[3] = Bool(HeroLearned(hero, spell));
    Era::x[4] = Bool(HeroUsable(hero, spell));
}

// !!FU(MVS_LearnSpell):P(hero)/(spell);  works for every spell 0..199 (the game's own rules for 0..69)
void __stdcall OnLearnSpell(Era::TEvent *)
{
    H3Hero *hero = HeroById(Era::x[1]);
    const INT32 spell = Era::x[2];
    if (!hero || spell < 0 || spell >= TableSize())
        return;
    if (spell < HERO_SPELL_BYTES)
        THISCALL_2(void, fn::LEARN_SPELL, hero, spell);
    else
        SetExtLearned(HeroSlot(hero), spell, true);
}

// !!FU(MVS_ForgetSpell):P(hero)/(spell);
void __stdcall OnForgetSpell(Era::TEvent *)
{
    H3Hero *hero = HeroById(Era::x[1]);
    const INT32 spell = Era::x[2];
    if (!hero || spell < 0 || spell >= TableSize())
        return;
    if (spell < HERO_SPELL_BYTES)
    {
        hero->learnedSpells[spell] = 0;
        THISCALL_1(void, fn::UPDATE_SPELLS, hero); // availableSpell again from learned spells + artifacts
    }
    else
        SetExtLearned(HeroSlot(hero), spell, false);
}

// !!FU(MVS_CountSpells):P(hero)/(first spell)/(last spell)/?(learned)/?(usable);
void __stdcall OnCountSpells(Era::TEvent *)
{
    const H3Hero *hero = HeroById(Era::x[1]);
    INT32 first = Era::x[2];
    INT32 last = Era::x[3];
    INT32 nLearned = 0;
    INT32 nUsable = 0;
    if (hero)
    {
        if (first < 0)
            first = 0;
        if (last >= TableSize())
            last = TableSize() - 1;
        for (INT32 spell = first; spell <= last; ++spell)
        {
            nLearned += Bool(HeroLearned(hero, spell));
            nUsable += Bool(HeroUsable(hero, spell));
        }
    }
    Era::x[4] = nLearned;
    Era::x[5] = nUsable;
}
} // namespace

H3Hero *HeroById(INT32 heroId)
{
    if (heroId < 0 || heroId >= GAME_HEROES)
        return nullptr;
    H3Main *main = H3Main::Get();
    return main ? &main->heroes[heroId] : nullptr;
}

bool HeroLearned(const H3Hero *hero, INT32 spell)
{
    if (!hero || spell < 0)
        return false;
    if (spell < HERO_SPELL_BYTES)
        return hero->learnedSpells[spell] != 0;
    return ExtLearned(HeroSlot(hero), spell);
}

bool HeroUsable(const H3Hero *hero, INT32 spell)
{
    if (!hero || spell < 0 || spell >= TableSize())
        return false;
    if (spell < HERO_SPELL_BYTES)
        return hero->availableSpell[spell] != 0 || hero->learnedSpells[spell] != 0;
    if (ExtLearned(HeroSlot(hero), spell) || WearsScroll(hero, spell))
        return true;
    if (const JsonSpell *json = FindJsonSpell(spell))
        for (INT32 artifact : json->artifacts)
            if (HasArtifact(hero, artifact))
                return true;
    return false;
}

void ResetHeroSpells()
{
    std::memset(learned, 0, sizeof(learned));
}

void SaveHeroSpells()
{
    static SaveData data;
    data.magic = SAVE_MAGIC;
    data.heroes = MAX_HEROES;
    data.words = WORDS;
    std::memcpy(data.bits, learned, sizeof(learned));
    Era::WriteSavegameSection(sizeof(data), &data, SAVE_SECTION);
}

bool LoadHeroSpells()
{
    ResetHeroSpells();
    static SaveData data;
    std::memset(&data, 0, sizeof(data));
    const int read = Era::ReadSavegameSection(sizeof(data), &data, SAVE_SECTION);
    if (read != int(sizeof(data)) || data.magic != SAVE_MAGIC || data.heroes != MAX_HEROES || data.words != WORDS)
    {
        if (read > 0)
            Log("Savegame: section %s has an unknown layout (%d bytes): spells 70+ of heroes start empty",
                SAVE_SECTION, read);
        return read > 0;
    }
    std::memcpy(learned, data.bits, sizeof(learned));
    return true;
}

void InstallHeroHooks(PatcherInstance *pi)
{
    // H3Hero::LearnSpell: push ebp / mov ebp,esp / mov eax,[ebp+8] / mov dl,1 (or a splice of another mod)
    if ((CodeMatches(fn::LEARN_SPELL, "55 8B EC 8B 45 08 B2 01") || ByteAt(fn::LEARN_SPELL) == 0xE9) &&
        pi->WriteHiHook(fn::LEARN_SPELL, SPLICE_, THISCALL_, HookLearnSpell))
        hookBits |= HOOK_LEARN;
    else
        Log("  learn hook skipped: 0x4D95A0 is not the expected code - spells 70+ cannot be learned by the game");

    if (CodeMatches(0x4D988D, "88 94 03 30 04 00 00") && CodeMatches(0x4D9894, "E9") &&
        pi->WriteLoHook(0x4D988D, HookScrollSlot))
        hookBits |= HOOK_SCROLL;
    else
        Log("  scroll hook skipped: 0x4D988D is not the expected code");

    // cmp [ebp-54h],0 / jl / cmp [ebp-54h],45h / jle / jmp (out of range)  and  mov eax,[ebp-380h] / add eax,[ebp-54h]
    if (CodeMatches(0x745982, "83 7D AC 00 7C 06 83 7D AC 45 7E 05 E9 B2 3C 00 00") &&
        CodeMatches(ERM_HE_M_CHECK, "8B 85 80 FC FF FF 03 45 AC") && CodeMatches(ERM_NEXT_COMMAND, "8B 85 04 FD FF FF") &&
        pi->WriteLoHook(ERM_HE_M_RANGE, HookErmHeroSpell) && pi->WriteLoHook(ERM_HE_M_CHECK, HookErmHeroSpellCheck))
        hookBits |= HOOK_ERM_HERO;
    else
        Log("  !!HE:M hook skipped: WoG's HE receiver is not the expected code - use MVS_HasSpell / MVS_LearnSpell");
}

void RegisterHeroFunctions()
{
    Era::RegisterHandler(OnHasSpell, "MVS_HasSpell");
    Era::RegisterHandler(OnLearnSpell, "MVS_LearnSpell");
    Era::RegisterHandler(OnForgetSpell, "MVS_ForgetSpell");
    Era::RegisterHandler(OnCountSpells, "MVS_CountSpells");
}
} // namespace mvs
