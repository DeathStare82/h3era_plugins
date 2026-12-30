// Hill Forts: which creature levels they upgrade and for what price.
//
// How the game does it (homm3-decomp, GOG Complete 4.0; WoG's own patches lie at the same places):
//   * hillfortwindow.cpp THillFortWindow::recalculate fills seven slots from the army of the current hero: price, texts
//     and button state (0 = no upgrade, 1 = affordable, 2 = too expensive). It runs before the window is shown and
//     after every upgrade; the window is drawn afterwards. upgradeSlot pays the price stored in the slot.
//   * The full price is the difference of the two creatures' costs times their number (recruit.cpp getUpgradeCost).
//     Gold is multiplied by 0, 0.25, 0.5, 0.75, 1, 1, 1 for levels 1 to 7; resources are not reduced. Level 1 is free.
//   * philai.cpp aiVisitHillFort upgrades the army of a computer hero, aiValueOfEvent rates the visit beforehand.
//   * The object's subtype is not used by the game.
//
// Here the game does its work first, then slots with a rule of their own get a new price, state and texts. Hill Forts
// without rules are not touched at all.
#include "MvwCore.h"
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

namespace mvw
{
namespace
{
constexpr INT32 LEVELS = 8; // the eighth exists in WoG only
constexpr INT32 SLOTS = 7;
constexpr INT32 GOLD = 6;
constexpr INT32 RESOURCES = 7;
constexpr INT32 ALL = -1;      // every subtype or every level
constexpr INT32 ORIGINAL = -1; // no rule: as in the game
constexpr INT32 PERCENT_MAX = 10000;
constexpr INT32 PRICE_MAX = 999999999; // the window has room for nine digits
constexpr INT32 SAVE_VERSION = 1;
constexpr INT32 SAVE_MAX_RULES = 100000;
constexpr LPCSTR SAVE_SECTION = "DeathStare.MvWorldErm.HillFort";

// Calls of WoG's (or the game's) functions "can be upgraded" and "upgrade to"; the creature is in ecx.
constexpr UINT CALL_CAN_UPGRADE = 0x4E867A;
constexpr UINT CALL_UPGRADE_TO = 0x4E86B5;
constexpr UINT CALL_AI_VALUE_UPGRADE = 0x529C1B; // "upgrade to" where a computer player rates a Hill Fort

struct Rule
{
    INT32 allowed = ORIGINAL; // 0 or 1
    INT32 percent = ORIGINAL; // of the price in a town, gold and resources
};
struct Key
{
    INT32 subtype; // ALL = every Hill Fort without a rule of its own
    INT32 level;   // 1..LEVELS
    bool operator<(const Key &other) const
    {
        return subtype != other.subtype ? subtype < other.subtype : level < other.level;
    }
};
std::map<Key, Rule> rules; // goes into the saved game

// The Hill Fort a hero is visiting right now. WoG can open the window without one: then subtype 0.
struct Visit
{
    bool active = false;
    INT32 subtype = 0;
} visit;

Rule RuleFor(INT32 subtype, INT32 level)
{
    Rule rule;
    for (const INT32 key : {subtype, ALL})
    {
        const auto found = rules.find({key, level});
        if (found == rules.end())
            continue;
        if (rule.allowed == ORIGINAL)
            rule.allowed = found->second.allowed;
        if (rule.percent == ORIGINAL)
            rule.percent = found->second.percent;
    }
    return rule;
}

bool HasRules(INT32 subtype)
{
    for (const auto &entry : rules)
        if ((entry.first.subtype == subtype || entry.first.subtype == ALL) &&
            (entry.second.allowed != ORIGINAL || entry.second.percent != ORIGINAL))
            return true;
    return false;
}

// Gold in percent without a rule. There is no eighth entry in the game's table; what follows it comes out as 0.
INT32 OriginalPercent(INT32 level)
{
    constexpr INT32 PERCENT[LEVELS] = {0, 25, 50, 75, 100, 100, 100, 0};
    return PERCENT[level - 1];
}

// ------------------------------------------------------------------------------------------------
// Prices
// ------------------------------------------------------------------------------------------------

H3CreatureInformation &Creature(INT32 type)
{
    return (*reinterpret_cast<H3CreatureInformation **>(adr::CREATURES))[type];
}

INT32 *Prices(H3CreatureInformation &creature)
{
    return reinterpret_cast<INT32 *>(&creature.cost); // wood, mercury, ore, sulfur, crystal, gems, gold
}

INT32 CallAt(UINT place, INT32 creature)
{
    return THISCALL_1(INT32, place + 5 + UINT(IntAt(place + 1)), creature);
}

bool CanUpgrade(INT32 creature)
{
    return (CallAt(CALL_CAN_UPGRADE, creature) & 0xFF) != 0;
}

struct Offer
{
    INT32 upgrade = -1;
    INT32 cost[RESOURCES] = {};
};

// percent == ORIGINAL: the game's own price (for computer players; the window already has it).
Offer MakeOffer(INT32 creature, INT32 number, INT32 percent)
{
    Offer offer;
    offer.upgrade = CallAt(CALL_UPGRADE_TO, creature);
    if (offer.upgrade < 0)
        return offer;
    const INT32 *from = Prices(Creature(creature));
    const INT32 *to = Prices(Creature(offer.upgrade));
    const INT32 level = Creature(creature).level + 1;
    for (INT32 i = 0; i < RESOURCES; ++i)
    {
        INT32 part = percent;
        if (part == ORIGINAL)
            part = i == GOLD && level >= 1 && level <= LEVELS ? OriginalPercent(level) : 100;
        const INT64 full = INT64((std::max)(to[i] - from[i], 0)) * number;
        offer.cost[i] = INT32((std::min)(full * part / 100, INT64(PRICE_MAX)));
    }
    return offer;
}

H3Player *CurrentPlayer()
{
    return *reinterpret_cast<H3Player **>(adr::CURRENT_PLAYER);
}

INT32 *Treasury(H3Player *player)
{
    return reinterpret_cast<INT32 *>(&player->playerResources);
}

bool Affordable(const INT32 *cost, const INT32 *funds)
{
    for (INT32 i = 0; i < RESOURCES; ++i)
        if (cost[i] > funds[i])
            return false;
    return true;
}

// ------------------------------------------------------------------------------------------------
// The window
// ------------------------------------------------------------------------------------------------

enum State : INT32
{
    STATE_NONE = 0,
    STATE_AFFORDABLE = 1,
    STATE_TOO_EXPENSIVE = 2,
};

struct Slot // THillFortWindow::TUpgradeSlot
{
    char numberText[10];
    char goldText[10];
    char resourceText[12];
    INT32 cost[RESOURCES];
    INT32 shownResource; // the window shows one resource besides gold, -1 = none
    INT32 type;
    INT32 number;
    INT32 level; // from 0
    INT32 state;
};
struct FortWindow // THillFortWindow
{
    char base[0x4C]; // H3BaseDlg
    Slot slots[SLOTS];
    INT32 total[RESOURCES];
    INT32 allState;

    H3BaseDlg *Dlg()
    {
        return reinterpret_cast<H3BaseDlg *>(this);
    }
};
static_assert(sizeof(Slot) == 0x50 && offsetof(Slot, cost) == 0x20 && offsetof(Slot, state) == 0x4C, "Slot");
static_assert(offsetof(FortWindow, total) == 0x27C && offsetof(FortWindow, allState) == 0x298, "FortWindow");

enum Item : INT32
{
    ITEM_UPGRADE_ALL = 204,
    ITEM_GOLD_TEXT = 226, // the first of seven each
    ITEM_RESOURCE_ICON = 233,
    ITEM_RESOURCE_TEXT = 240,
    ITEM_TOTAL_ICON = 247,
    ITEM_TOTAL_TEXT = 254,
    ITEM_UPGRADE = 261,
};
enum Command : INT32
{
    COMMAND_TEXT = 3,
    COMMAND_FRAME = 4,
    COMMAND_ADD_STATE = 5,
    COMMAND_REMOVE_STATE = 6,
    COMMAND_DEF = 9,
};
constexpr INT32 ACTIVE_AND_VISIBLE = 2 | 4;
const LPCSTR BUTTONS[3] = {"aphlf1y.def", "aphlf1g.def", "aphlf1r.def"}; // by State
const LPCSTR BUTTONS_ALL[3] = {"aphlf4y.def", "aphlf4g.def", "aphlf4r.def"};
constexpr UINT TEXT_FREE = 346; // lines of genrltxt.txt, from 1
constexpr UINT TEXT_NOT_AVAILABLE = 347;

void Send(FortWindow *window, Command command, INT32 item, INT32 value)
{
    window->Dlg()->SendCommandToAllItems(command, item, value);
}

void SendText(FortWindow *window, INT32 item, LPCSTR text)
{
    Send(window, COMMAND_TEXT, item, INT32(text));
}

void Show(FortWindow *window, INT32 item, bool visible)
{
    Send(window, visible ? COMMAND_ADD_STATE : COMMAND_REMOVE_STATE, item, ACTIVE_AND_VISIBLE);
}

template <size_t SIZE> void Copy(char (&target)[SIZE], LPCSTR text)
{
    std::strncpy(target, text ? text : "", SIZE - 1);
    target[SIZE - 1] = 0;
}

H3Hero *CurrentHero()
{
    H3Player *player = CurrentPlayer();
    H3Main *game = Game();
    return game && player && player->currentHero >= 0 ? game->GetHero(player->currentHero) : nullptr;
}

bool Occupied(const Slot &slot)
{
    return slot.type >= 0 && slot.number > 0;
}

// The slots have to hold the army of the hero, otherwise the window is not the expected one.
bool Expected(const FortWindow &window, const H3Hero *hero)
{
    if (!hero)
        return false;
    for (INT32 i = 0; i < SLOTS; ++i)
        if (window.slots[i].type != hero->army.type[i] || window.slots[i].number != hero->army.count[i])
            return false;
    return true;
}

void Reprice(FortWindow *window, INT32 index, const Rule &rule, const INT32 *funds)
{
    Slot &slot = window->slots[index];
    std::memset(slot.cost, 0, sizeof(slot.cost));
    if (rule.allowed == 0)
    {
        slot.state = STATE_NONE;
        Copy(slot.goldText, P_GeneralText->GetText(TEXT_NOT_AVAILABLE));
    }
    else
    {
        const Offer offer = MakeOffer(slot.type, slot.number, rule.percent);
        std::memcpy(slot.cost, offer.cost, sizeof(slot.cost));
        slot.state = Affordable(slot.cost, funds) ? STATE_AFFORDABLE : STATE_TOO_EXPENSIVE;
        const bool free = std::all_of(slot.cost, slot.cost + RESOURCES, [](INT32 cost) { return cost == 0; });
        if (free)
            Copy(slot.goldText, P_GeneralText->GetText(TEXT_FREE));
        else
            sprintf(slot.goldText, "%d", slot.cost[GOLD]);
    }
    slot.shownResource = -1;
    for (INT32 i = 0; i < GOLD; ++i)
        if (slot.cost[i])
            slot.shownResource = i;
    slot.resourceText[0] = 0;
    if (slot.shownResource >= 0)
    {
        sprintf(slot.resourceText, "%d", slot.cost[slot.shownResource]);
        Send(window, COMMAND_FRAME, ITEM_RESOURCE_ICON + index, slot.shownResource);
    }
    Show(window, ITEM_RESOURCE_ICON + index, slot.shownResource >= 0);
    SendText(window, ITEM_RESOURCE_TEXT + index, slot.resourceText);
    SendText(window, ITEM_GOLD_TEXT + index, slot.goldText);
    Send(window, COMMAND_DEF, ITEM_UPGRADE + index, INT32(BUTTONS[slot.state]));
}

void ShowTotal(FortWindow *window, const INT32 *funds)
{
    INT64 total[RESOURCES] = {};
    bool any = false;
    for (const Slot &slot : window->slots)
    {
        if (!Occupied(slot) || slot.state == STATE_NONE)
            continue;
        any = true;
        for (INT32 i = 0; i < RESOURCES; ++i)
            total[i] += slot.cost[i];
    }
    for (INT32 i = 0; i < RESOURCES; ++i)
    {
        char text[16] = "";
        window->total[i] = INT32((std::min)(total[i], INT64(INT32_MAX)));
        if (window->total[i] > 0)
            sprintf(text, "%d", window->total[i]);
        SendText(window, ITEM_TOTAL_TEXT + i, text);
        Show(window, ITEM_TOTAL_ICON + i, window->total[i] > 0);
    }
    window->allState = !any ? STATE_NONE : Affordable(window->total, funds) ? STATE_AFFORDABLE : STATE_TOO_EXPENSIVE;
    Send(window, COMMAND_DEF, ITEM_UPGRADE_ALL, INT32(BUTTONS_ALL[window->allState]));
}

// ------------------------------------------------------------------------------------------------
// Hooks
// ------------------------------------------------------------------------------------------------

// advManager::dispatchEvent(hero, cell, position, human): every visit of an object
void __stdcall Object_Visit(HiHook *hook, H3AdventureManager *manager, H3Hero *hero, H3MapItem *cell, UINT32 position,
                            INT32 human)
{
    const Visit outer = visit;
    visit = Visit();
    if (cell && cell->objectType == eObject::HILL_FORT)
    {
        visit.active = true;
        visit.subtype = cell->objectSubtype;
    }
    THISCALL_5(VOID, hook->GetDefaultFunc(), manager, hero, cell, position, human);
    visit = outer;
}

void __stdcall Window_Recalculate(HiHook *hook, FortWindow *window, INT32 drawDimmed)
{
    THISCALL_2(VOID, hook->GetDefaultFunc(), window, drawDimmed);
    if (!HasRules(visit.subtype))
        return;
    if (!Expected(*window, CurrentHero()))
    {
        Log("Hill Fort: the window does not hold the army of the hero, its prices stay as they are");
        return;
    }
    const INT32 *funds = Treasury(CurrentPlayer());
    for (INT32 i = 0; i < SLOTS; ++i)
    {
        const Slot &slot = window->slots[i];
        if (!Occupied(slot) || slot.state == STATE_NONE)
            continue;
        const Rule rule = RuleFor(visit.subtype, slot.level + 1);
        if (rule.allowed == 0 || rule.percent != ORIGINAL)
            Reprice(window, i, rule, funds);
    }
    ShowTotal(window, funds);
}

// The game would say that the creatures are upgraded already.
void __stdcall Window_UpgradeSlot(HiHook *hook, FortWindow *window, INT32 index, INT32 showMessage)
{
    if ((showMessage & 0xFF) && index >= 0 && index < SLOTS && HasRules(visit.subtype))
    {
        const Slot &slot = window->slots[index];
        if (Occupied(slot) && slot.state == STATE_NONE && RuleFor(visit.subtype, slot.level + 1).allowed == 0 &&
            CanUpgrade(slot.type))
        {
            bool found = false;
            LPCSTR text = EraJS::read("mv_world_erm.text.hill_fort_level", found);
            if (!found || !text)
                text = "This Hill Fort cannot upgrade creatures of this level.";
            FASTCALL_12(VOID, 0x4F6C00, text, 1, -1, -1, -1, 0, -1, 0, -1, 0, -1, 0);
            return;
        }
    }
    THISCALL_3(VOID, hook->GetDefaultFunc(), window, index, showMessage);
}

// What a computer player would do with one slot of its army. false = nothing.
bool AI_Offer(const H3Hero *hero, INT32 index, INT32 subtype, const INT32 *funds, Offer &offer)
{
    const INT32 type = hero->army.type[index];
    if (type < 0 || hero->army.count[index] <= 0)
        return false;
    const Rule rule = RuleFor(subtype, Creature(type).level + 1);
    if (rule.allowed == 0 || !CanUpgrade(type))
        return false;
    offer = MakeOffer(type, hero->army.count[index], rule.percent);
    return offer.upgrade >= 0 && Affordable(offer.cost, funds);
}

// aiVisitHillFort(hero). Its only parameter is in ecx, so it is hooked as a thiscall: FASTCALL_ always passes edx too.
void __stdcall AI_Visit(HiHook *hook, H3Hero *hero)
{
    if (!HasRules(visit.subtype))
    {
        THISCALL_1(VOID, hook->GetDefaultFunc(), hero);
        return;
    }
    INT32 *funds = Treasury(CurrentPlayer());
    for (INT32 i = 0; i < SLOTS; ++i)
    {
        Offer offer;
        if (!AI_Offer(hero, i, visit.subtype, funds, offer))
            continue;
        for (INT32 r = 0; r < RESOURCES; ++r)
            funds[r] -= offer.cost[r];
        hero->army.type[i] = offer.upgrade;
    }
}

// valueOfHillFort(hero, distance) with the rules of this Hill Fort
INT32 AI_Value(const H3Hero *hero, INT32 subtype, INT32 distance)
{
    INT32 funds[RESOURCES];
    std::memcpy(funds, Treasury(CurrentPlayer()), sizeof(funds));
    INT64 value = 0;
    for (INT32 i = 0; i < SLOTS; ++i)
    {
        Offer offer;
        if (!AI_Offer(hero, i, subtype, funds, offer))
            continue;
        const INT32 type = hero->army.type[i];
        value += INT64(hero->army.count[i]) * (Creature(offer.upgrade).aiValue - Creature(type).aiValue);
        for (INT32 r = 0; r < RESOURCES; ++r)
            funds[r] -= offer.cost[r];
    }
    if (distance > 500 && 3 * value < const_cast<H3Hero *>(hero)->army.GetArmyValue())
        return 0;
    return INT32((std::min)(value, INT64(INT32_MAX)));
}

bool rating = false; // the game rates a Hill Fort with rules: its own sum has to be 0

// aiValueOfEvent(hero, distance, position). WoG's !?AI trigger runs inside; a value from a script comes before ours.
INT32 __stdcall AI_Rate(HiHook *hook, H3Hero *hero, INT32 *distance, UINT32 position)
{
    INT32 subtype = 0;
    bool own = false;
    if (!rules.empty() && Game())
    {
        const H3MapItem *cell = Game()->GetMapItem(position);
        if (cell && cell->objectType == eObject::HILL_FORT && cell->IsEntrance())
        {
            subtype = cell->objectSubtype;
            own = HasRules(subtype);
        }
    }
    const bool outer = rating;
    rating = own;
    const INT32 value = FASTCALL_3(INT32, hook->GetDefaultFunc(), hero, distance, position);
    rating = outer;
    return own && value == 0 ? AI_Value(hero, subtype, *distance) : value;
}

INT32 __stdcall AI_RateUpgrade(HiHook *hook, INT32 creature)
{
    return rating ? -1 : THISCALL_1(INT32, hook->GetDefaultFunc(), creature);
}

// {0, ...}, {2, ...}: push ebp; mov ebp,esp; push -1; push (handler)
const Signature VISIT = {
    HOOK_HILL_FORT, "hill_fort", fn::OBJECT_VISIT, {{0, 0x6AEC8B55}, {2, 0x68FF6AEC}}, {}};
const Signature RECALCULATE = {HOOK_HILL_FORT,
                               "hill_fort",
                               fn::HILL_FORT_PRICES,
                               {{0x07, adr::CURRENT_PLAYER}, {0x37, adr::MAIN}, {0xAD, adr::CREATURES}},
                               {}};
const Signature UPGRADE_SLOT = {HOOK_HILL_FORT,
                                "hill_fort",
                                fn::HILL_FORT_UPGRADE,
                                {{0x38, adr::GENERAL_TEXT}, {0xFC, adr::CURRENT_PLAYER}, {0x134, adr::CURRENT_PLAYER}},
                                {}};
const Signature COMPUTER_VISIT = {HOOK_AI_HILL_FORT,
                                  "ai_hill_fort",
                                  fn::AI_HILL_FORT,
                                  {{0x25, adr::MAIN}, {0x7F, adr::CREATURES}, {0xA7, adr::CURRENT_PLAYER}},
                                  {}};
const Signature COMPUTER_RATE = {
    HOOK_AI_HILL_FORT, "ai_hill_fort", fn::AI_OBJECT_VALUE, {{0x14, adr::ADVENTURE_MANAGER}}, {}};

bool IsCall(UINT place)
{
    if (ByteAt(place) == 0xE8)
        return true;
    Log("  hill_fort: 0x%06X holds %s instead of a call", place, CodeBytes(place, 5).c_str());
    return false;
}

// ------------------------------------------------------------------------------------------------
// ERM
// ------------------------------------------------------------------------------------------------

// !!FU(MVW_HillFort):P(subtype, -1 = all)/(level 1..8, -1 = all)/(1 = upgrades, 0 = does not)/(price in percent);
// ? instead of the third or fourth value asks, -1 = as in the game. Values left out stay as they are.
void __stdcall OnHillFort(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_HillFort";
    const INT32 subtype = Era::x[1];
    const INT32 level = Era::x[2];
    const INT32 allowed = Era::x[3];
    const INT32 percent = Era::x[4];
    const INT32 given = ParameterCount();
    const bool askAllowed = given >= 3 && IsQuestion(3);
    const bool askPercent = given >= 4 && IsQuestion(4);
    const bool setAllowed = given >= 3 && !askAllowed;
    const bool setPercent = given >= 4 && !askPercent;

    if (given < 3)
        return ShowError(NAME, "hill_fort_values", "say what to set or ask: P(subtype)/(level)/(0 or 1)/(percent)");
    if (subtype < ALL)
        return ShowError(NAME, "subtype", "the subtype must be 0 or more, or -1 for all Hill Forts");
    if (level != ALL && (level < 1 || level > LEVELS))
        return ShowError(NAME, "creature_level", "the level must be 1 to 8, or -1 for all levels");
    if ((askAllowed || askPercent) && level == ALL)
        return ShowError(NAME, "one_level", "ask for one level at a time");
    if (setAllowed && (allowed < ORIGINAL || allowed > 1))
        return ShowError(NAME, "zero_one", "the value must be 1 or 0");
    if (setPercent && (percent < ORIGINAL || percent > PERCENT_MAX))
        return ShowError(NAME, "percent", "the price must be 0 to 10000 percent, or -1 for the game's own price");
    if ((setAllowed || setPercent) && !(hookBits & HOOK_HILL_FORT))
        return ShowError(NAME, "hook", "this part is not connected to the game, see MvWorldErm.log");

    for (INT32 one = level == ALL ? 1 : level; one <= (level == ALL ? LEVELS : level); ++one)
    {
        if (subtype == ALL) // the last call counts, also for Hill Forts that had a rule of their own
            for (auto &entry : rules)
                if (entry.first.level == one)
                {
                    if (setAllowed)
                        entry.second.allowed = ORIGINAL;
                    if (setPercent)
                        entry.second.percent = ORIGINAL;
                }
        if (!setAllowed && !setPercent)
            continue;
        Rule &rule = rules[{subtype, one}];
        if (setAllowed)
            rule.allowed = allowed;
        if (setPercent)
            rule.percent = percent;
    }
    if (level == ALL)
        return;
    const Rule rule = RuleFor(subtype, level);
    if (askAllowed)
        Era::x[3] = rule.allowed == ORIGINAL ? 1 : rule.allowed;
    if (askPercent)
        Era::x[4] = rule.percent == ORIGINAL ? OriginalPercent(level) : rule.percent;
}

void __stdcall OnSavegameWrite(Era::TEvent *)
{
    std::vector<INT32> data = {SAVE_VERSION, INT32(rules.size())};
    for (const auto &entry : rules)
        data.insert(data.end(), {entry.first.subtype, entry.first.level, entry.second.allowed, entry.second.percent});
    Era::WriteSavegameSection(INT32(data.size() * sizeof(INT32)), data.data(), SAVE_SECTION);
}

void __stdcall OnSavegameRead(Era::TEvent *)
{
    ResetHillFort();
    INT32 head[2] = {};
    if (Era::ReadSavegameSection(sizeof(head), head, SAVE_SECTION) != sizeof(head) || head[0] != SAVE_VERSION ||
        head[1] < 0 || head[1] > SAVE_MAX_RULES)
        return;
    std::map<Key, Rule> loaded;
    for (INT32 left = head[1]; left > 0; --left)
    {
        INT32 entry[4] = {};
        if (Era::ReadSavegameSection(sizeof(entry), entry, SAVE_SECTION) != sizeof(entry))
            return;
        Rule rule;
        rule.allowed = entry[2];
        rule.percent = entry[3];
        loaded[{entry[0], entry[1]}] = rule;
    }
    rules.swap(loaded);
}
} // namespace

void ResetHillFort()
{
    rules.clear();
    visit = Visit();
    rating = false;
}

void InstallHillFortHooks(PatcherInstance *pi)
{
    Log("Hill Forts:");
    if (!HookAllowed("hill_fort") || !IsCall(CALL_CAN_UPGRADE) || !IsCall(CALL_UPGRADE_TO))
        return;
    if (!InstallHook(pi, VISIT, THISCALL_, reinterpret_cast<void *>(Object_Visit)) ||
        !InstallHook(pi, RECALCULATE, THISCALL_, reinterpret_cast<void *>(Window_Recalculate)) ||
        !InstallHook(pi, UPGRADE_SLOT, THISCALL_, reinterpret_cast<void *>(Window_UpgradeSlot)))
    {
        hookBits &= ~HOOK_HILL_FORT; // only together
        return;
    }
    if (!HookAllowed("ai_hill_fort"))
        return;
    // The visit is the rule itself, the rating only keeps computer heroes from going there in vain.
    if (InstallHook(pi, COMPUTER_VISIT, THISCALL_, reinterpret_cast<void *>(AI_Visit)) &&
        !(IsCall(CALL_AI_VALUE_UPGRADE) &&
          pi->WriteHiHook(CALL_AI_VALUE_UPGRADE, CALL_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(AI_RateUpgrade)) &&
          InstallHook(pi, COMPUTER_RATE, FASTCALL_, reinterpret_cast<void *>(AI_Rate))))
        hookBits &= ~HOOK_AI_HILL_FORT;
}

void RegisterHillFort()
{
    Era::RegisterHandler(OnHillFort, "MVW_HillFort");
    Era::RegisterHandler(OnSavegameWrite, "OnSavegameWrite");
    Era::RegisterHandler(OnSavegameRead, "OnSavegameRead");
}
} // namespace mvw
