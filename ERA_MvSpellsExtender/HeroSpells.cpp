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
}

void RegisterHeroFunctions()
{
    Era::RegisterHandler(OnHasSpell, "MVS_HasSpell");
    Era::RegisterHandler(OnLearnSpell, "MVS_LearnSpell");
    Era::RegisterHandler(OnForgetSpell, "MVS_ForgetSpell");
    Era::RegisterHandler(OnCountSpells, "MVS_CountSpells");
}
} // namespace mvs
