// Triggers of the adventure map and the town screen.
//
// The game calls them where the thing has really happened (homm3-decomp, GOG Complete 4.0):
//   * advManager::moveHero makes one step of the current hero. Its end is advManager::endMoveHero: the hero stands on
//     the new tile and has paid for the step, no neighbouring monster has attacked yet. !?HM is before the step.
//   * advManager::doEvent (human) and doAIEvent (computer) show an object to a hero. WoG has put its own function
//     (!?OB, WoG's own objects, !$OB) into both, so the two calls are where really every object goes through.
//   * advManager::doEventBoat puts the hero into the boat, doEventAnchor puts him on the shore. Both take his movement.
//   * townManager::main gets every message of the town screen. Its first message comes when the screen stands there.
#include "MvwCore.h"
#include <algorithm>

namespace mvw
{
namespace
{
constexpr LPCSTR ON_STEP = "MVW_OnHeroStep";
constexpr LPCSTR ON_VISIT = "MVW_OnObjectVisit";
constexpr LPCSTR ON_VISITED = "MVW_OnObjectVisited";
constexpr LPCSTR ON_BOARD = "MVW_OnBoardBoat";
constexpr LPCSTR ON_LAND = "MVW_OnLandShore";
constexpr LPCSTR ON_TOWN = "MVW_OnTownScreen";

constexpr INT32 BUILDING_TAVERN = 5;
constexpr INT32 MAX_MOVEMENT = 1000000;

INT32 Movement(INT32 value)
{
    return value < 0 ? 0 : (value > MAX_MOVEMENT ? MAX_MOVEMENT : value);
}

bool OnMap(const H3Hero *hero)
{
    return hero && hero->owner >= 0 && hero->owner < 8;
}

INT32 IsComputer(const H3Hero *hero)
{
    return OnMap(hero) && !IsHumanPlayer(hero->owner) ? 1 : 0;
}

// ------------------------------------------------------------------------------------------------
// Steps
// ------------------------------------------------------------------------------------------------

struct Step
{
    H3Hero *hero = nullptr; // nullptr: no step is being made
    bool told = false;
    INT32 before = 0; // movement before the step
    INT32 x = 0, y = 0, z = 0;
    INT32 direction = 0;
};
Step step;

struct LastStep // of the hero who goes aboard or ashore right after it
{
    INT32 hero = -1;
    INT32 before = 0;
    INT32 day = 0;
} lastStep;

bool Moved(const Step &made)
{
    return made.hero->x != made.x || made.hero->y != made.y || made.hero->z != made.z;
}

// !?FU(MVW_OnHeroStep); x1 hero, x2/x3/x4 where he stands, x5/x6/x7 where he came from, x8 movement now (may be set),
// x9 movement before the step, x10 player, x11 computer 1/0, x12/x13 type and subtype of the object here (0/0 = none),
// x14 in a boat 1/0, x15 direction 0..7
void TellStep()
{
    step.told = true;
    H3Hero *const hero = step.hero;
    if (!OnMap(hero) || !ErmFunctionExists(ON_STEP))
        return;
    const H3MapItem *cell = CellAt(hero->x, hero->y, hero->z);
    const bool entrance = cell && cell->IsEntrance();
    INT32 x[16] = {hero->id,
                   hero->x,
                   hero->y,
                   hero->z,
                   step.x,
                   step.y,
                   step.z,
                   hero->movement,
                   step.before,
                   hero->owner,
                   IsComputer(hero),
                   entrance ? TypeOnMap(cell) : 0,
                   entrance ? cell->objectSubtype : 0,
                   hero->inBoat ? 1 : 0,
                   step.direction};
    const INT32 now = hero->movement;
    if (AskErmFunction(ON_STEP, x) && x[7] != now)
        hero->movement = Movement(x[7]);
}

H3MapItem *__stdcall Map_MoveHero(HiHook *hook, H3AdventureManager *manager, INT32 direction, INT32 standEnd,
                                  H3Position *trigger, INT32 *noMove, INT32 computerMove, INT32 *fought,
                                  INT32 isRemote)
{
    const Step outer = step;
    step = Step();
    H3Hero *const hero = (isRemote & 0xFF) ? nullptr : ActiveHero();
    if (hero)
    {
        step.hero = hero;
        step.before = hero->movement;
        step.x = hero->x;
        step.y = hero->y;
        step.z = hero->z;
        step.direction = direction;
        lastStep.hero = hero->id;
        lastStep.before = hero->movement;
        lastStep.day = Today();
    }
    H3MapItem *cell;
    {
        GameBusy busy;
        cell = THISCALL_8(H3MapItem *, hook->GetDefaultFunc(), manager, direction, standEnd, trigger, noMove,
                          computerMove, fought, isRemote);
    }
    if (hero)
    {
        if (!step.told && OnMap(hero) && Moved(step)) // the end of the step was not where it is expected
            TellStep();
        if (RunWaitingBattle(hero) && fought)
            *fought = 1;
    }
    step = outer;
    return cell;
}

H3MapItem *__stdcall Map_EndMoveHero(HiHook *hook, H3AdventureManager *manager, H3Hero *hero, H3MapItem *cell,
                                     INT32 isRemote, INT32 oldX, INT32 oldY, INT32 standEnd, INT32 *fought)
{
    if (!(isRemote & 0xFF) && hero && hero == step.hero && !step.told && (oldX != hero->x || oldY != hero->y))
        TellStep();
    return THISCALL_8(H3MapItem *, hook->GetDefaultFunc(), manager, hero, cell, isRemote, oldX, oldY, standEnd, fought);
}

// ------------------------------------------------------------------------------------------------
// Boats
// ------------------------------------------------------------------------------------------------

struct Landing
{
    H3Hero *hero = nullptr;
    INT32 before = 0;
};
Landing landing;

INT32 BeforeStep(const H3Hero *hero)
{
    return lastStep.hero == hero->id && lastStep.day == Today() ? lastStep.before : hero->movement;
}

// !?FU(MVW_OnBoardBoat); !?FU(MVW_OnLandShore); x1 hero, x2 movement before the step that brought him there,
// x3 movement now (may be set), x4 his movement for a whole day now, x5 player, x6 computer 1/0, x7/x8/x9 place,
// x10 movement after that step and before the boat took it away
void TellBoat(LPCSTR name, H3Hero *hero, INT32 afterStep)
{
    if (!OnMap(hero) || !ErmFunctionExists(name))
        return;
    INT32 x[16] = {hero->id,         BeforeStep(hero), hero->movement, hero->maxMovement, hero->owner,
                   IsComputer(hero), hero->x,          hero->y,        hero->z,           afterStep};
    const INT32 now = hero->movement;
    if (AskErmFunction(name, x) && x[2] != now)
        hero->movement = Movement(x[2]);
}

void __stdcall Boat_Board(HiHook *hook, H3AdventureManager *manager, H3Hero *hero, H3MapItem *cell)
{
    const INT32 afterStep = hero->movement;
    THISCALL_3(VOID, hook->GetDefaultFunc(), manager, hero, cell);
    TellBoat(ON_BOARD, hero, afterStep);
}

void __stdcall Boat_Land(HiHook *hook, H3AdventureManager *manager, H3Hero *hero, INT32 human)
{
    const Landing outer = landing;
    landing = Landing();
    if (hero->inBoat)
    {
        landing.hero = hero;
        landing.before = hero->movement;
    }
    THISCALL_3(VOID, hook->GetDefaultFunc(), manager, hero, human);
    if (landing.hero && !hero->inBoat)
        TellBoat(ON_LAND, hero, landing.before);
    landing = outer;
}

// The last thing of a landing is the question whether a neighbouring monster attacks: he is ashore, still no battle.
void __stdcall Map_AdjacentMonster(HiHook *hook, H3AdventureManager *manager, INT32 *fought)
{
    if (landing.hero && !landing.hero->inBoat)
    {
        H3Hero *const hero = landing.hero;
        landing.hero = nullptr;
        TellBoat(ON_LAND, hero, landing.before);
    }
    THISCALL_2(VOID, hook->GetDefaultFunc(), manager, fought);
}

// ------------------------------------------------------------------------------------------------
// Objects
// ------------------------------------------------------------------------------------------------

bool visiting = false; // inside the calls in doEvent and doAIEvent

// x1 hero, x2/x3/x4 place, x5 type, x6 subtype, x7 contents (the game's own number), x8 player, x9 computer 1/0,
// x10 movement (may be set), x11 1 = the object does nothing this time (may be set before the visit), x12 type under
// the other hero when the object is a hero (34), else the same as x5
INT32 __stdcall Object_Visit(HiHook *hook, H3AdventureManager *manager, H3Hero *hero, H3MapItem *cell, UINT32 position,
                             INT32 human)
{
    if (visiting || !hero || !cell)
        return THISCALL_5(INT32, hook->GetDefaultFunc(), manager, hero, cell, position, human);
    visiting = true;
    const INT32 type = cell->objectType;
    const INT32 x0[16] = {hero->id,
                          INT32(H3Position::UnpackX(position)),
                          INT32(H3Position::UnpackY(position)),
                          H3Position::UnpackZ(position),
                          type,
                          cell->objectSubtype,
                          INT32(cell->setup),
                          hero->owner,
                          IsComputer(hero),
                          hero->movement,
                          0,
                          TypeOnMap(cell)};
    bool nothing = false;
    INT32 result = 0;
    {
        GameBusy busy;
        if (ErmFunctionExists(ON_VISIT))
        {
            INT32 x[16];
            std::copy(x0, x0 + 16, x);
            if (AskErmFunction(ON_VISIT, x))
            {
                if (x[9] != x0[9])
                    hero->movement = Movement(x[9]);
                // Without these visits the hero would stand on the water, or sail on the land.
                nothing = x[10] == 1 && type != eObject::BOAT && type != eObject::ANCHOR_POINT;
            }
        }
        if (!nothing && OnMap(hero))
            result = THISCALL_5(INT32, hook->GetDefaultFunc(), manager, hero, cell, position, human);
        if (ErmFunctionExists(ON_VISITED))
        {
            INT32 x[16];
            std::copy(x0, x0 + 16, x);
            x[7] = hero->owner; // -1: he is gone
            x[9] = hero->movement;
            x[10] = nothing ? 1 : 0;
            if (AskErmFunction(ON_VISITED, x) && OnMap(hero) && x[9] != hero->movement)
                hero->movement = Movement(x[9]);
        }
    }
    visiting = false;
    RunWaitingBattle(hero);
    return result;
}

// ------------------------------------------------------------------------------------------------
// The town screen
// ------------------------------------------------------------------------------------------------

bool townOpened = false;
H3Town *shownTown = nullptr;

INT32 HallLevel(const H3Town *town)
{
    for (INT32 level = 4; level > 1; --level)
        if (IsBuilt(town, 9 + level)) // 10 village hall, 11 town hall, 12 city hall, 13 capitol
            return level;
    return 1;
}

INT32 FortLevel(const H3Town *town)
{
    for (INT32 level = 3; level > 0; --level)
        if (IsBuilt(town, 6 + level)) // 7 fort, 8 citadel, 9 castle
            return level;
    return 0;
}

// !?FU(MVW_OnTownScreen); x1 town, x2 town type, x3 player, x4 visiting hero (-1 none), x5 hero in the garrison (-1),
// x6 1 = came from the map, 2 = from another town, x7/x8/x9 place, x10 mage guild 0..5, x11 hall 1..4, x12 fort 0..3,
// x13 tavern 1/0, x14 something was built today 1/0, x15 1 = draw the screen again (may be set)
void TellTown(H3TownManager *manager, INT32 from)
{
    const H3Town *town = manager->town;
    if (!town || !ErmFunctionExists(ON_TOWN))
        return;
    INT32 guild = 5; // only the highest level is on the list of buildings
    while (guild > 0 && !IsBuilt(town, guild - 1))
        --guild;
    INT32 x[16] = {TownNumber(town),
                   town->type,
                   town->owner,
                   town->visitingHero,
                   town->garrisonHero,
                   from,
                   town->x,
                   town->y,
                   town->z,
                   guild,
                   HallLevel(town),
                   FortLevel(town),
                   IsBuilt(town, BUILDING_TAVERN) ? 1 : 0,
                   town->builtThisTurn ? 1 : 0,
                   0};
    if (AskErmFunction(ON_TOWN, x) && x[14] == 1)
        THISCALL_1(VOID, fn::TOWN_REDRAW, manager);
}

INT32 __stdcall Town_Open(HiHook *hook, H3TownManager *manager, INT32 priority)
{
    const INT32 result = THISCALL_2(INT32, hook->GetDefaultFunc(), manager, priority);
    townOpened = result == 0;
    return result;
}

INT32 __stdcall Town_Main(HiHook *hook, H3TownManager *manager, H3Msg *message)
{
    if (townOpened)
    {
        townOpened = false;
        shownTown = manager->town;
        TellTown(manager, 1);
    }
    else if (manager->town != shownTown && manager->town)
    {
        shownTown = manager->town;
        ManaInTown(shownTown); // the game itself forgets the town's buildings for heroes here
        TellTown(manager, 2);
    }
    return THISCALL_2(INT32, hook->GetDefaultFunc(), manager, message);
}

// ------------------------------------------------------------------------------------------------
// Connecting
// ------------------------------------------------------------------------------------------------

const Signature MOVE = {HOOK_HERO_STEP,
                        "hero_step",
                        fn::MOVE_HERO,
                        {{0x0D, adr::CURRENT_PLAYER}, {0x3C, adr::CURRENT_PLAYER}, {0x51, adr::MAIN}},
                        {}};
const Signature END_MOVE = {HOOK_HERO_STEP,
                            "hero_step",
                            fn::END_MOVE_HERO,
                            {{0x174, adr::CURRENT_PLAYER_ID}, {0x183, adr::CURRENT_PLAYER}},
                            {}};
const Signature BOARD = {HOOK_BOAT, "boat", fn::BOARD_BOAT, {{0x08, adr::MAIN}, {0xB3, adr::MAIN}}, {}};
const Signature LAND = {
    HOOK_BOAT, "boat", fn::LAND_ANCHOR, {{0xF4, adr::WINDOW_MANAGER}, {0x11C, adr::WINDOW_MANAGER}}, {}};
const Signature ADJACENT = {HOOK_BOAT,
                            "boat",
                            fn::ADJACENT_MONSTER,
                            {{0x07, adr::CURRENT_PLAYER}, {0x1A, adr::MAIN}, {0xAA, adr::CURRENT_PLAYER}},
                            {}};
const Signature OPEN = {
    HOOK_TOWN_SCREEN, "town_screen", fn::TOWN_OPEN, {{0x30, adr::MAIN}, {0x166, adr::MAIN}, {0x221, adr::MAIN}}, {}};
const Signature TOWN = {
    HOOK_TOWN_SCREEN, "town_screen", fn::TOWN_MAIN, {{0x23, adr::MAIN}, {0x88, adr::WINDOW_MANAGER}}, {}};
// push ebp; mov ebp,esp; push -1; push (handler)
const Signature VISIT = {
    HOOK_OBJECT_VISIT, "object_visit", fn::OBJECT_VISIT, {{0, 0x6AEC8B55}, {2, 0x68FF6AEC}}, {}};

constexpr UINT DO_EVENT_SIZE = 0x110;
constexpr UINT DO_AI_EVENT_SIZE = 0xC3;

// The call of an object's visit inside one of the two functions: the game's own or the one WoG has put there.
bool HookVisitCall(PatcherInstance *pi, UINT function, UINT size)
{
    for (const UINT target : {fn::WOG_VISIT, fn::OBJECT_VISIT})
        for (UINT place = function; place + 5 <= function + size; ++place)
            if (ByteAt(place) == 0xE8 && place + 5 + UINT(IntAt(place + 1)) == target &&
                pi->WriteHiHook(place, CALL_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(Object_Visit)))
            {
                Log("    visit called at 0x%06X: 0x%06X", place, target);
                return true;
            }
    Log("    no call of an object visit found in 0x%06X: %s", function, CodeBytes(function, 48).c_str());
    return false;
}

void InstallVisits(PatcherInstance *pi)
{
    if (!HookAllowed("object_visit"))
        return;
    Log("  object_visit:");
    const bool human = HookVisitCall(pi, fn::DO_EVENT, DO_EVENT_SIZE);
    const bool computer = HookVisitCall(pi, fn::DO_AI_EVENT, DO_AI_EVENT_SIZE);
    if (human && computer)
        hookBits |= HOOK_OBJECT_VISIT;
    else // everything but WoG's own objects and what !!OB:D switches off
        InstallHook(pi, VISIT, THISCALL_, reinterpret_cast<void *>(Object_Visit));
}
} // namespace

void InstallEventHooks(PatcherInstance *pi)
{
    Log("Triggers of the map and the town screen:");
    if (InstallHook(pi, MOVE, THISCALL_, reinterpret_cast<void *>(Map_MoveHero)))
        InstallHook(pi, END_MOVE, THISCALL_, reinterpret_cast<void *>(Map_EndMoveHero));
    const bool board = InstallHook(pi, BOARD, THISCALL_, reinterpret_cast<void *>(Boat_Board));
    const bool land = InstallHook(pi, LAND, THISCALL_, reinterpret_cast<void *>(Boat_Land));
    if (land)
        InstallHook(pi, ADJACENT, THISCALL_, reinterpret_cast<void *>(Map_AdjacentMonster));
    if (!board || !land)
        hookBits &= ~UINT(HOOK_BOAT);
    if (!InstallHook(pi, OPEN, THISCALL_, reinterpret_cast<void *>(Town_Open)) ||
        !InstallHook(pi, TOWN, THISCALL_, reinterpret_cast<void *>(Town_Main)))
        hookBits &= ~UINT(HOOK_TOWN_SCREEN);
    InstallVisits(pi);
}

void ResetEvents()
{
    step = Step();
    lastStep = LastStep();
    landing = Landing();
    visiting = false;
    townOpened = false;
    shownTown = nullptr;
}
} // namespace mvw
