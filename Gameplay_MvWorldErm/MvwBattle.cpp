// A battle with any creatures, asked for from anywhere: a key, a window of a script, a timer, a trigger.
//
// Starting it at once is what goes wrong there: a key arrives while the game is reading its messages, a window still
// holds the screen and the mouse, a step or a visit is half done. So the wish is written down, and the battle begins
// with the next message the adventure map gets when nothing else is open (advManager::main). That is the same place in
// the game's loop from which a hero walks into a monster. The battle itself is the game's own one for monsters on the
// map (advManager::combatMonsterEvent), with WoG's and ERA's events in it.
//
// Battles of computer heroes show nothing, so they happen at once, or right after the step or visit that is going on.
#include "MvwCore.h"

namespace mvw
{
namespace
{
constexpr LPCSTR FUNCTION = "MVW_Battle";
constexpr LPCSTR ON_OVER = "MVW_OnBattleOver";
constexpr INT32 STACKS = 7;
constexpr INT32 MAX_NUMBER = 1000000;
constexpr INT32 WINDOWS = 16;
constexpr UINT MONSTER_COMBAT_SIZE = 0x3A7;

constexpr INT32 DLG_MESSAGE = 0x200; // a message of a window to itself
constexpr INT32 DLG_END = 10;        // "the window is done"
constexpr INT32 BUTTON_CANCEL = 30721;
constexpr INT32 FORWARD = 2;

struct Request
{
    bool waiting = false;
    INT32 hero = -1;
    INT32 stacks = 0;
    INT32 creature[STACKS] = {};
    INT32 number[STACKS] = {};
    INT32 code = 0;
    INT32 day = 0;
    const void *windows[WINDOWS] = {}; // open when it was asked for: they are closed
};
Request request;
bool fighting = false;
INT32 busy = 0;
UINT combat = 0; // what combatMonsterEvent calls: WoG's function around doCombat, or doCombat

INT32 CreatureCount()
{
    return IntAt(0x4A1657); // WoG's number of creatures (ERA_MvSpellsExtender and others use the same place)
}

bool IsActive(UINT managerPointer)
{
    const H3Manager *manager = *reinterpret_cast<H3Manager **>(managerPointer);
    constexpr UINT STATUS = 0x34;
    return manager && IntAt(reinterpret_cast<UINT>(manager) + STATUS) == H3Manager::ACTIVE;
}

bool Alive(const H3Hero *hero)
{
    return hero && hero->owner >= 0 && hero->owner < 8;
}

// !?FU(MVW_OnBattleOver); x1 hero, x2 1 = he won, 0 = he lost (or ran), 2 = nobody is left, x3 the script's own number,
// x4 creatures left on the other side, x5 1 = the hero is still on the map
void TellOver(const Request &fought, INT32 winner, INT32 left)
{
    const INT32 x[] = {fought.hero, winner == 0 ? 1 : (winner == 1 ? 0 : 2), fought.code, left,
                       Alive(HeroByNumber(fought.hero)) ? 1 : 0};
    CallErmFunction(ON_OVER, x, sizeof(x) / sizeof(x[0]));
}

void Fight()
{
    const Request now = request;
    request = Request();
    H3Hero *hero = HeroByNumber(now.hero);
    H3AdventureManager *manager = *reinterpret_cast<H3AdventureManager **>(adr::ADVENTURE_MANAGER);
    H3MapItem *cell = Alive(hero) ? CellAt(hero->x, hero->y, hero->z) : nullptr;
    if (!cell || !manager)
    {
        Log("battle: hero %d is not on the map any more", now.hero);
        return;
    }
    Log("battle: hero %d at %d/%d/%d against %d of creature %d%s", now.hero, hero->x, hero->y, hero->z, now.number[0],
        now.creature[0], now.stacks > 1 ? " and more" : "");
    const UINT position = H3Position::Pack(hero->x, hero->y, hero->z);
    const bool human = IsHumanPlayer(hero->owner);
    fighting = true;
    INT32 winner;
    INT32 left = now.number[0];
    if (now.stacks == 1) // the game divides them into groups as it does with monsters on the map
        winner = THISCALL_12(INT32, fn::MONSTER_COMBAT, manager, hero, now.creature[0], &left, cell, position, -1, 0, 0,
                             -1, 0, 0);
    else
    {
        H3Army army;
        for (INT32 i = 0; i < STACKS; ++i)
        {
            army.type[i] = i < now.stacks ? now.creature[i] : -1;
            army.count[i] = i < now.stacks ? now.number[i] : 0;
        }
        winner = THISCALL_11(INT32, combat, manager, position, hero, &hero->army, -1, nullptr, nullptr, &army, -1, 1,
                             0);
        left = 0;
        for (INT32 i = 0; i < STACKS; ++i)
            left += army.type[i] >= 0 ? army.count[i] : 0;
    }
    fighting = false;
    if (winner == 0 || winner == -1)
        left = 0;
    if (human && IsActive(adr::ADVENTURE_MANAGER))
        manager->FullUpdate();
    TellOver(now, winner, left);
}

bool IsComputerRequest()
{
    const H3Hero *hero = HeroByNumber(request.hero);
    return request.waiting && Alive(hero) && !IsHumanPlayer(hero->owner);
}

// advManager::main(message)
INT32 __stdcall Map_Main(HiHook *hook, H3AdventureManager *manager, H3Msg *message)
{
    StartObjects();
    if (request.waiting && !fighting && !busy)
    {
        const H3Hero *hero = HeroByNumber(request.hero);
        if (!Alive(hero) || request.day != Today())
        {
            Log("battle of hero %d forgotten: %s", request.hero, Alive(hero) ? "another day has begun" : "he is gone");
            request = Request();
        }
        else if (hero->owner == ActivePlayer() && IsHumanPlayer(hero->owner) && IsActive(adr::ADVENTURE_MANAGER) &&
                 !IntAt(adr::GAME_OVER))
        {
            Fight();
            std::memset(message, 0, sizeof(*message)); // it belongs to the time before the battle
        }
    }
    return THISCALL_2(INT32, hook->GetDefaultFunc(), manager, message);
}

// heroWindow::broadcastMessage(message): in the loop of an open window every message goes through here first. The
// windows that were open when the battle was asked for get the message a "Cancel" button ends with.
INT32 __stdcall Window_Message(HiHook *hook, H3BaseDlg *window, H3Msg *message)
{
    if (request.waiting && message && message->parentDlg == window && INT32(message->command) != DLG_MESSAGE)
        for (const void *&open : request.windows)
            if (open && open == window)
            {
                open = nullptr;
                message->command = static_cast<eMsgCommand>(DLG_MESSAGE);
                message->subtype = static_cast<eMsgSubtype>(DLG_END);
                message->itemId = BUTTON_CANCEL;
                return FORWARD;
            }
    return THISCALL_2(INT32, hook->GetDefaultFunc(), window, message);
}

// The town and the battle screen stay open: the battle waits until the player leaves them.
void RememberWindows()
{
    constexpr UINT FIRST_WINDOW = 0x50, NEXT_WINDOW = 0x08;
    const H3AdventureManager *manager = *reinterpret_cast<H3AdventureManager **>(adr::ADVENTURE_MANAGER);
    if (!manager || IsActive(adr::TOWN_MANAGER) || IsActive(adr::COMBAT_MANAGER))
        return;
    INT32 count = 0;
    UINT window = UINT(IntAt(UINT(IntAt(adr::WINDOW_MANAGER)) + FIRST_WINDOW));
    while (window && count < WINDOWS)
    {
        if (reinterpret_cast<const void *>(window) != static_cast<const void *>(manager->dlg))
            request.windows[count++] = reinterpret_cast<const void *>(window);
        window = UINT(IntAt(window + NEXT_WINDOW));
    }
}

// ------------------------------------------------------------------------------------------------
// ERM
// ------------------------------------------------------------------------------------------------

// !!FU(MVW_Battle):P(hero, -1 = the active one)/(creature)/(number)/(own number for MVW_OnBattleOver)
//   /(creature 2)/(number 2)/ ... /(creature 7)/(number 7);   the last two lines only when there are more kinds
void __stdcall OnBattle(Era::TEvent *)
{
    if (!Game())
        return ShowError(FUNCTION, "no_map", "no map is open yet");
    if (!(hookBits & HOOK_BATTLE))
        return ShowError(FUNCTION, "hook", "this part is not connected to the game, see MvWorldErm.log");
    const INT32 parameters = ParameterCount();
    const H3Hero *hero = Era::x[1] == -1 ? ActiveHero() : HeroByNumber(Era::x[1]);
    if (!Alive(hero))
        return ShowError(FUNCTION, "battle_hero", "this hero is not on the map");
    if (request.waiting || fighting)
    {
        Log("battle: another one is waiting or going on, this wish is left out");
        return;
    }
    Request wish;
    wish.hero = hero->id;
    wish.code = parameters >= 4 ? Era::x[4] : 0;
    wish.day = Today();
    for (INT32 i = 0; i < STACKS; ++i)
    {
        const INT32 at = i ? 3 + 2 * i : 2; // x2/x3, then x5/x6, x7/x8 ...
        if (at + 1 > parameters || (i && (Era::x[at] < 0 || Era::x[at + 1] == 0)))
            continue;
        if (Era::x[at] < 0 || Era::x[at] >= CreatureCount())
            return ShowError(FUNCTION, "creature", "no such creature");
        if (Era::x[at + 1] < 1 || Era::x[at + 1] > MAX_NUMBER)
            return ShowError(FUNCTION, "creature_number", "the number of creatures must be 1 to 1000000");
        wish.creature[wish.stacks] = Era::x[at];
        wish.number[wish.stacks++] = Era::x[at + 1];
    }
    if (!wish.stacks)
        return ShowError(FUNCTION, "creature", "no such creature");
    wish.waiting = true;
    request = wish;
    if (IsComputerRequest())
    {
        if (!busy)
            Fight();
    }
    else
        RememberWindows();
}

// !!FU(MVW_BattleState):P?(0 = nothing, 1 = a battle waits, 2 = it is going on);
void __stdcall OnBattleState(Era::TEvent *)
{
    Era::x[1] = fighting ? 2 : (request.waiting ? 1 : 0);
}

// +0x7F and the two after it: creature table and the table of army ratios; a call of the same function further down.
const Signature MONSTERS = {HOOK_BATTLE,
                            "start_battle",
                            fn::MONSTER_COMBAT,
                            {{0x7F, adr::CREATURES}, {0xFA, 0x677708}, {0x122, 0x6776E0}, {0x1B1, adr::MAIN}},
                            {}};
const Signature MAP = {HOOK_BATTLE,
                       "start_battle",
                       fn::MAP_MAIN,
                       {{0x1D, adr::GAME_OVER}, {0x8C, adr::MAIN}, {0xB2, adr::CURRENT_PLAYER}},
                       {}};

// What the game calls for the battle with monsters: doCombat, or WoG's function around it.
UINT FindCombat()
{
    for (const UINT target : {fn::WOG_COMBAT, fn::COMBAT})
        for (UINT place = fn::MONSTER_COMBAT; place + 5 <= fn::MONSTER_COMBAT + MONSTER_COMBAT_SIZE; ++place)
            if (ByteAt(place) == 0xE8 && place + 5 + UINT(IntAt(place + 1)) == target)
                return target;
    return 0;
}

bool KnownCode(const Signature &signature)
{
    for (const Operand &operand : signature.operands)
        if (operand.value && UINT(IntAt(signature.function + operand.offset)) != operand.value)
        {
            Log("    0x%06X +0x%X holds 0x%X, expected 0x%X", signature.function, operand.offset,
                UINT(IntAt(signature.function + operand.offset)), operand.value);
            return false;
        }
    return true;
}
} // namespace

GameBusy::GameBusy()
{
    ++busy;
}

GameBusy::~GameBusy()
{
    --busy;
}

bool RunWaitingBattle(H3Hero *hero)
{
    if (busy || fighting || !IsComputerRequest())
        return false;
    const bool his = hero && request.hero == hero->id;
    Fight();
    return his;
}

void InstallBattleHooks(PatcherInstance *pi)
{
    Log("Battles from anywhere:");
    if (!HookAllowed("start_battle"))
        return;
    combat = FindCombat();
    Log("    battle with monsters 0x%06X, it calls 0x%06X", fn::MONSTER_COMBAT, combat);
    if (!combat || !KnownCode(MONSTERS))
    {
        Log("  start_battle NOT connected: the game's code is different here");
        return;
    }
    if (InstallHook(pi, MAP, THISCALL_, reinterpret_cast<void *>(Map_Main)) &&
        !pi->WriteHiHook(fn::WINDOW_MESSAGE, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(Window_Message)))
        Log("    windows are not closed by MVW_Battle: the battle begins when they are closed");
}

void ResetBattle()
{
    request = Request();
    fighting = false;
    busy = 0;
}

void RegisterBattle()
{
    Era::RegisterHandler(OnBattle, FUNCTION);
    Era::RegisterHandler(OnBattleState, "MVW_BattleState");
}
} // namespace mvw
