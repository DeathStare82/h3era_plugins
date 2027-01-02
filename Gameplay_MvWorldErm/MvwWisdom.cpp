// Learning spells of every level without the Wisdom skill.
//
// How the game does it (homm3-decomp, GOG Complete 4.0): there is no common "may this hero learn it" function. Every
// place that teaches a spell compares the level of the spell with "Wisdom level + 2" by itself.
//
// Here a hero passes for an expert in Wisdom exactly while such a place does its check, and gets the real level back
// before anything else can see it. Nothing in the code of the game is changed, and the plugins of ERA that sit inside
// these functions (random shrines, banned spells of the Conflux grail) go on working.
//   * A whole function: the town's mage guild, two heroes with Scholar, shrines, the Scholar on the map when he teaches
//     a spell, Eagle Eye after a battle, and four estimates of computer players. No battle and no new hero level can
//     happen inside these, messages at most.
//   * From the question "does the hero have a spell book" on: Pyramid, Pandora's box and events, Seer's huts. Before
//     it there can be a battle or a new level, where the real level of Wisdom has to count. Pandora's box gives its
//     experience last of all, so the real level comes back before that.
//
// Not changed: Eagle Eye in battles between computer players that nobody sees, artifacts on the map that are only
// given to heroes with Wisdom, and plugins that compare the levels by themselves.
#include "MvwCore.h"

namespace mvw
{
namespace
{
constexpr INT32 WISDOM = eSecondary::WISDOM;
constexpr INT8 EXPERT = 3;
constexpr INT32 SPELLBOOK = 0; // the artifact
constexpr INT32 SAVE_VERSION = 1;
constexpr LPCSTR SAVE_SECTION = "DeathStare.MvWorldErm.Wisdom";

constexpr UINT SPELLS = 0x687FA8; // TSpellTraits *akSpellTraits: in every one of these functions

namespace at
{
constexpr UINT TOWN_SPELLS = 0x5BE430;        // town::giveSpells(hero, or 0 = both heroes of the town), thiscall
constexpr UINT EXCHANGE_SPELLS = 0x4A25B0;    // exchangeSpells(hero, hero), fastcall: the Scholar skill
constexpr UINT SHRINE = 0x4A5280;             // advManager::doEventShrine(hero, cell, text, flag, human)
constexpr UINT SCHOLAR = 0x4A4A30;            // advManager::doEventScholar(hero, cell, position, human)
constexpr UINT EAGLE_EYE = 0x469BC0;          // combatManager::learnSpellFromEagleEye(side)
constexpr UINT PYRAMID = 0x4A3EA0;            // advManager::doEventPyramid(hero, cell, position, human)
constexpr UINT BOX_REWARD = 0x49F700;         // advManager::giveBlackBoxReward(text, hero, cell, position, human, box)
constexpr UINT SEER_REWARD = 0x574050;        // TSeerReward::giveReward(hero, human)
constexpr UINT AI_LEARNING = 0x529DB0;        // valueOfLearning(hero, spell), fastcall
constexpr UINT AI_PYRAMID = 0x52A8F0;         // valueOfPyramid(hero, cell), fastcall
constexpr UINT AI_TOWN = 0x52B6C0;            // valueOfTownVisitBonuses(hero, town), fastcall
constexpr UINT AI_MAGE_GUILD = 0x42BEB0;      // type_AI_player::buyMageGuild(hero, town)
constexpr UINT WEARS_ARTIFACT = 0x4D9460;     // hero::isWieldingArtifact(artifact)
constexpr UINT GIVE_EXPERIENCE = 0x4E3620;    // hero::giveExperience(amount, bool, bool)
constexpr UINT PYRAMID_SIZE = 0x28A;
constexpr UINT BOX_REWARD_SIZE = 0x106B;
constexpr UINT SEER_REWARD_SIZE = 0x290;
} // namespace at

bool withoutWisdom = false; // MVW_LearnWithoutWisdom, goes into the saved game
INT32 places = 0;           // connected places where heroes learn spells

// Lives as long as one function of the game runs. Heroes named to it pass for experts in Wisdom until it ends.
class Pretence
{
  public:
    Pretence() : outer(current)
    {
        current = this;
    }
    ~Pretence()
    {
        End();
        current = outer;
    }
    Pretence(const Pretence &) = delete;
    Pretence &operator=(const Pretence &) = delete;

    void Begin(H3Hero *hero)
    {
        if (!withoutWisdom || !hero || count == 2 || hero->secSkill[WISDOM] >= EXPERT)
            return;
        heroes[count] = hero;
        levels[count++] = hero->secSkill[WISDOM];
        hero->secSkill[WISDOM] = EXPERT;
    }
    void End()
    {
        while (count)
        {
            --count;
            INT8 &level = heroes[count]->secSkill[WISDOM];
            if (level == EXPERT)
                level = levels[count];
        }
    }

    static Pretence *current;

  private:
    Pretence *outer;
    H3Hero *heroes[2] = {};
    INT8 levels[2] = {};
    INT32 count = 0;
};
Pretence *Pretence::current = nullptr;

// ------------------------------------------------------------------------------------------------
// Whole functions
// ------------------------------------------------------------------------------------------------

void __stdcall Town_GiveSpells(HiHook *hook, H3Town *town, H3Hero *hero)
{
    Pretence pretence;
    if (hero)
        pretence.Begin(hero);
    else if (withoutWisdom)
    {
        pretence.Begin(HeroByNumber(town->visitingHero));
        pretence.Begin(HeroByNumber(town->garrisonHero));
    }
    THISCALL_2(VOID, hook->GetDefaultFunc(), town, hero);
}

void __stdcall Heroes_ExchangeSpells(HiHook *hook, H3Hero *first, H3Hero *second)
{
    Pretence pretence;
    pretence.Begin(first);
    pretence.Begin(second);
    FASTCALL_2(VOID, hook->GetDefaultFunc(), first, second);
}

void __stdcall Shrine_Visit(HiHook *hook, H3AdventureManager *manager, H3Hero *hero, H3MapItem *cell, LPCSTR text,
                            INT32 flag, INT32 human)
{
    Pretence pretence;
    pretence.Begin(hero);
    THISCALL_6(VOID, hook->GetDefaultFunc(), manager, hero, cell, text, flag, human);
}

// He may teach a skill instead, even Wisdom itself.
void __stdcall Scholar_Visit(HiHook *hook, H3AdventureManager *manager, H3Hero *hero, H3MapItem *cell, UINT32 position,
                             INT32 human)
{
    Pretence pretence;
    if (cell && cell->scholar.type == H3MapitemScholar::SPELL)
        pretence.Begin(hero);
    THISCALL_5(VOID, hook->GetDefaultFunc(), manager, hero, cell, position, human);
}

void __stdcall Battle_EagleEye(HiHook *hook, H3CombatManager *combat, INT32 side)
{
    Pretence pretence;
    if (side == 0 || side == 1)
        pretence.Begin(combat->hero[side]);
    THISCALL_2(VOID, hook->GetDefaultFunc(), combat, side);
}

INT32 __stdcall AI_ValueOfLearning(HiHook *hook, H3Hero *hero, INT32 spell)
{
    Pretence pretence;
    pretence.Begin(hero);
    return FASTCALL_2(INT32, hook->GetDefaultFunc(), hero, spell);
}

INT32 __stdcall AI_ValueOfPyramid(HiHook *hook, H3Hero *hero, H3MapItem *cell)
{
    Pretence pretence;
    pretence.Begin(hero);
    return FASTCALL_2(INT32, hook->GetDefaultFunc(), hero, cell);
}

INT32 __stdcall AI_ValueOfTown(HiHook *hook, H3Hero *hero, H3Town *town)
{
    Pretence pretence;
    pretence.Begin(hero);
    return FASTCALL_2(INT32, hook->GetDefaultFunc(), hero, town);
}

void __stdcall AI_BuyMageGuild(HiHook *hook, void *player, H3Hero *hero, H3Town *town)
{
    Pretence pretence;
    pretence.Begin(hero);
    THISCALL_3(VOID, hook->GetDefaultFunc(), player, hero, town);
}

// ------------------------------------------------------------------------------------------------
// Functions with a battle or a new hero level in them
// ------------------------------------------------------------------------------------------------

void __stdcall Pyramid_Visit(HiHook *hook, H3AdventureManager *manager, H3Hero *hero, H3MapItem *cell, UINT32 position,
                             INT32 human)
{
    Pretence pretence;
    THISCALL_5(VOID, hook->GetDefaultFunc(), manager, hero, cell, position, human);
}

INT32 __stdcall Box_GiveReward(HiHook *hook, H3AdventureManager *manager, LPCSTR text, H3Hero *hero, H3MapItem *cell,
                               UINT32 position, INT32 human, void *box)
{
    Pretence pretence;
    return THISCALL_7(INT32, hook->GetDefaultFunc(), manager, text, hero, cell, position, human, box);
}

void __stdcall Seer_GiveReward(HiHook *hook, void *reward, H3Hero *hero, INT32 human)
{
    Pretence pretence;
    THISCALL_3(VOID, hook->GetDefaultFunc(), reward, hero, human);
}

// The calls of these two functions inside the three above.
INT32 __stdcall Inside_WearsArtifact(HiHook *hook, H3Hero *hero, INT32 artifact)
{
    const INT32 wears = THISCALL_2(INT32, hook->GetDefaultFunc(), hero, artifact);
    if ((wears & 0xFF) && artifact == SPELLBOOK && Pretence::current)
        Pretence::current->Begin(hero);
    return wears;
}

void __stdcall Inside_GiveExperience(HiHook *hook, H3Hero *hero, INT32 amount, INT32 first, INT32 second)
{
    if (Pretence::current)
        Pretence::current->End();
    THISCALL_4(VOID, hook->GetDefaultFunc(), hero, amount, first, second);
}

INT32 HookCalls(PatcherInstance *pi, UINT function, UINT size, UINT target, void *replacement)
{
    INT32 found = 0;
    for (UINT place = function; place + 5 <= function + size; ++place)
        if (ByteAt(place) == 0xE8 && place + 5 + UINT(IntAt(place + 1)) == target &&
            pi->WriteHiHook(place, CALL_, EXTENDED_, THISCALL_, replacement))
            ++found;
    return found;
}

// ------------------------------------------------------------------------------------------------
// Connecting
// ------------------------------------------------------------------------------------------------

struct Place
{
    LPCSTR what; // for the log
    Signature signature;
    INT32 calltype;
    void *replacement;
    UINT size; // not 0: the check begins with the question for the spell book, which is looked for in so many bytes
};

#define MVW_HUMAN HOOK_WISDOM, "learn_without_wisdom"
#define MVW_COMPUTER HOOK_AI_WISDOM, "ai_learn_without_wisdom"
const Place PLACES[] = {
    {"mage guild", {MVW_HUMAN, at::TOWN_SPELLS, {{0x74, adr::MAIN}, {0x113, SPELLS}}, {}}, THISCALL_,
     reinterpret_cast<void *>(Town_GiveSpells), 0},
    {"two heroes, Scholar skill", {MVW_HUMAN, at::EXCHANGE_SPELLS, {{0x109, SPELLS}, {0x152, SPELLS}}, {}}, FASTCALL_,
     reinterpret_cast<void *>(Heroes_ExchangeSpells), 0},
    {"shrines", {MVW_HUMAN, at::SHRINE, {{0x49, SPELLS}, {0x99, adr::MAIN}, {0x1E1, SPELLS}}, {}}, THISCALL_,
     reinterpret_cast<void *>(Shrine_Visit), 0},
    {"Scholar on the map", {MVW_HUMAN, at::SCHOLAR, {{0x40, SPELLS}}, {}}, THISCALL_,
     reinterpret_cast<void *>(Scholar_Visit), 0},
    {"Eagle Eye", {MVW_HUMAN, at::EAGLE_EYE, {{0x4A, SPELLS}}, {}}, THISCALL_,
     reinterpret_cast<void *>(Battle_EagleEye), 0},
    {"Pyramid",
     {MVW_HUMAN, at::PYRAMID, {{0x5C, adr::WINDOW_MANAGER}, {0x132, SPELLS}, {0x1F3, SPELLS}}, {}}, THISCALL_,
     reinterpret_cast<void *>(Pyramid_Visit), at::PYRAMID_SIZE},
    {"Pandora's box and events", {MVW_HUMAN, at::BOX_REWARD, {{0xAF5, SPELLS}}, {}}, THISCALL_,
     reinterpret_cast<void *>(Box_GiveReward), at::BOX_REWARD_SIZE},
    {"Seer's huts", {MVW_HUMAN, at::SEER_REWARD, {{0x1A, 0x5742B8}, {0x1CC, SPELLS}}, {}}, THISCALL_,
     reinterpret_cast<void *>(Seer_GiveReward), at::SEER_REWARD_SIZE},
    {"computer: one spell", {MVW_COMPUTER, at::AI_LEARNING, {{0x06, SPELLS}}, {}}, FASTCALL_,
     reinterpret_cast<void *>(AI_ValueOfLearning), 0},
    {"computer: Pyramid", {MVW_COMPUTER, at::AI_PYRAMID, {{0x7C, SPELLS}}, {}}, FASTCALL_,
     reinterpret_cast<void *>(AI_ValueOfPyramid), 0},
    {"computer: town", {MVW_COMPUTER, at::AI_TOWN, {{0x83, adr::CURRENT_PLAYER}}, {}}, FASTCALL_,
     reinterpret_cast<void *>(AI_ValueOfTown), 0},
    {"computer: building a guild",
     {MVW_COMPUTER, at::AI_MAGE_GUILD, {{0xB5, adr::MAIN}, {0xE8, adr::MAIN}, {0x15E, adr::MAIN}}, {}}, THISCALL_,
     reinterpret_cast<void *>(AI_BuyMageGuild), 0},
};
#undef MVW_HUMAN
#undef MVW_COMPUTER

bool Connect(PatcherInstance *pi, const Place &place)
{
    Log("  %s:", place.what);
    if (!InstallHook(pi, place.signature, place.calltype, place.replacement))
        return false;
    if (!place.size)
        return true;
    const UINT function = place.signature.function;
    const INT32 questions = HookCalls(pi, function, place.size, at::WEARS_ARTIFACT,
                                      reinterpret_cast<void *>(Inside_WearsArtifact));
    const INT32 rewards = HookCalls(pi, function, place.size, at::GIVE_EXPERIENCE,
                                    reinterpret_cast<void *>(Inside_GiveExperience));
    Log("    asks for the spell book in %d place(s), gives experience in %d", questions, rewards);
    return questions > 0;
}

// ------------------------------------------------------------------------------------------------
// ERM
// ------------------------------------------------------------------------------------------------

// !!FU(MVW_LearnWithoutWisdom):P(1 = every spell, 0 = as in the game, ? = ask);
void __stdcall OnLearnWithoutWisdom(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_LearnWithoutWisdom";
    const INT32 value = Era::x[1];
    if (IsQuestion(1))
        Era::x[1] = withoutWisdom ? 1 : 0;
    else if (value != 0 && value != 1)
        ShowError(NAME, "zero_one", "the value must be 1 or 0");
    else if (value && !places)
        ShowError(NAME, "hook", "this part is not connected to the game, see MvWorldErm.log");
    else
        withoutWisdom = value != 0;
}

void __stdcall OnSavegameWrite(Era::TEvent *)
{
    INT32 data[2] = {SAVE_VERSION, withoutWisdom ? 1 : 0};
    Era::WriteSavegameSection(sizeof(data), data, SAVE_SECTION);
}

void __stdcall OnSavegameRead(Era::TEvent *)
{
    INT32 data[2] = {};
    withoutWisdom = Era::ReadSavegameSection(sizeof(data), data, SAVE_SECTION) == sizeof(data) &&
                    data[0] == SAVE_VERSION && data[1] == 1 && places;
}
} // namespace

void ResetWisdom()
{
    withoutWisdom = false;
}

void InstallWisdomHooks(PatcherInstance *pi)
{
    Log("Learning spells without Wisdom:");
    UINT missing = (HookAllowed("learn_without_wisdom") ? 0 : HOOK_WISDOM) |
                   (HookAllowed("ai_learn_without_wisdom") ? 0 : HOOK_AI_WISDOM);
    const UINT off = missing;
    for (const Place &place : PLACES)
    {
        if (place.signature.bit & off)
            continue;
        if (!Connect(pi, place))
            missing |= place.signature.bit;
        else if (place.signature.bit == HOOK_WISDOM)
            ++places;
    }
    hookBits &= ~missing; // the bits say that all places are connected
}

void RegisterWisdom()
{
    Era::RegisterHandler(OnLearnWithoutWisdom, "MVW_LearnWithoutWisdom");
    Era::RegisterHandler(OnSavegameWrite, "OnSavegameWrite");
    Era::RegisterHandler(OnSavegameRead, "OnSavegameRead");
}
} // namespace mvw
