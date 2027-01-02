// MV_WorldErm: ERM functions for everything outside battles, called as !!FU(MVW_...):P...; (see README_KO.md).
#pragma once
#include "framework.h"
#include "MvwRules.h"

#include <string>

namespace mvw
{
constexpr INT32 PLUGIN_VERSION = 8;
constexpr INT32 HEROES = 156;

// Addresses of the game's exe (SoD 3.2 layout, the one H3API uses). The functions come from homm3-decomp (GOG
// Complete 4.0), where game.obj sits 0x340 and events.obj 0x390 higher, tradpost.obj 0x400 and philai.obj 0x4E0
// lower, and ai_player.obj at the same place; town.obj sits 0x400, rmg.obj 0x4F0 and hillfortwindow.obj 0xC0
// lower; hero.obj sits 0x270 and seerhut.obj 0x3D0 lower, army.obj 0x2E0, findpath.obj 0x2A0 and cmbtmgr.obj 0x420
// higher. cursor.obj sits 0x6E0, advmgr.obj 0xA0 and exec.obj 0x2A0 higher, townmgr.obj 0x400 and window.obj 0x5C0
// lower. The tables in the exe's read-only data are at the same place. The shifts were checked against addresses WoG,
// ERA and H3API use in the same files, and every function is checked again when the plugin starts (Signature,
// InstallHook).
namespace adr
{
constexpr UINT MAIN = 0x699538;           // game *g_game
constexpr UINT TOWN_MANAGER = 0x69954C;   // townManager *g_townManager
constexpr UINT CURRENT_PLAYER = 0x69CCFC; // playerData *g_currentPlayer
constexpr UINT CURRENT_PLAYER_ID = 0x69CCF4; // INT32: the player whose turn it is
constexpr UINT COMBAT_MANAGER = 0x699420;    // combatManager *g_combatManager
constexpr UINT GAME_OVER = 0x697308;      // g_gameOver
constexpr UINT WINDOW_MANAGER = 0x6992D0; // heroWindowManager *g_windowManager
constexpr UINT CREATURES = 0x6747B0;      // TCreatureTypeTraits *akCreatureTypeTraits
constexpr UINT TEXT_BUFFER = 0x697428;    // char g_text[]
constexpr UINT ADVENTURE_MANAGER = 0x6992B8; // advManager *g_advManager
constexpr UINT GENERAL_TEXT = 0x6A5DC4;   // TTextResource *g_generalText
constexpr UINT NATIVE_TERRAIN = 0x6436A8; // townManager::s_townNativeTerrains[1..9]; [0] before it is "no town"
constexpr UINT RANDOM_TERRAIN = 0x6408D8; // g_rmgTownNativeTerrains[0..8]
constexpr UINT ARTIFACT_COUNT = 0x717020; // WoG's number of artifacts (ERA_ArtifactsExtender raises it)
} // namespace adr

namespace fn
{
constexpr UINT PER_DAY = 0x4C7CA0;            // game::perDay(), thiscall: a new day begins
constexpr UINT PER_WEEK = 0x4C8440;           // game::perWeek()
constexpr UINT PER_MONTH = 0x4C8C00;          // game::perMonth(): also fills the merchants' list again
constexpr UINT RANDOM_ARTIFACT = 0x4C9190;    // game::getRandomArtifactId(class mask), thiscall
constexpr UINT ARTIFACT_MERCHANTS = 0x5EA120; // doArtifactMerchants(): the town building was clicked
constexpr UINT MARKETPLACE = 0x5EA3E0;        // doMarketplace(): its window can switch to "buy artifacts"
constexpr UINT AI_BUY_ARTIFACTS = 0x525EC0;   // buyArtifacts(hero, town), fastcall: a computer hero in a town
constexpr UINT DWELLING_VISIT = 0x4A1520;     // advManager::doEventCreatureGenerator(hero, cell, position, human)
constexpr UINT AI_DWELLING_OFFER = 0x42CB70;  // type_AI_creature_purchaser(player, dwelling), thiscall constructor
constexpr UINT MESSAGE_WINDOW = 0x4F6C00;       // normalDialog(text, type, ...), fastcall
constexpr UINT OBJECT_VISIT = 0x4A8160;         // advManager::dispatchEvent(hero, cell, position, human), thiscall
constexpr UINT HILL_FORT_PRICES = 0x4E7F70;     // THillFortWindow::recalculate(draw dimmed buttons), thiscall
constexpr UINT HILL_FORT_UPGRADE = 0x4E85C0;    // THillFortWindow::upgradeSlot(slot, show message), thiscall
constexpr UINT AI_HILL_FORT = 0x528090;         // aiVisitHillFort(hero), fastcall
constexpr UINT AI_OBJECT_VALUE = 0x528520;      // aiValueOfEvent(hero, distance, position), fastcall
constexpr UINT TOWN_NATIVE_TERRAIN = 0x5C1840;  // town::getNativeTerrain()
constexpr UINT RANDOM_MAP_TERRAIN = 0x532FA0;   // TRmgZone::chooseTerrain()
constexpr UINT RANDOM_MAP_PROTOTYPE = 0x546530; // selectObjectPrototype(terrain, type, subtype), thiscall
constexpr UINT MOVE_HERO = 0x47FF00;      // advManager::moveHero(direction, ...): one step of the current hero
constexpr UINT END_MOVE_HERO = 0x47F9B0;  // advManager::endMoveHero(hero, cell, ...): the step is done
constexpr UINT ADJACENT_MONSTER = 0x481220; // advManager::checkAdjacentMon(int *fought)
constexpr UINT BOARD_BOAT = 0x4A0C80;     // advManager::doEventBoat(hero, cell)
constexpr UINT LAND_ANCHOR = 0x49E2E0;    // advManager::doEventAnchor(hero, human)
constexpr UINT DO_EVENT = 0x4AA710;       // advManager::doEvent(cell, position): a visit by a human player
constexpr UINT DO_AI_EVENT = 0x4AC910;    // advManager::doAIEvent(cell, hero, position)
constexpr UINT WOG_VISIT = 0x705979;      // WoG's function around dispatchEvent: !?OB, its own objects, !$OB
constexpr UINT TOWN_OPEN = 0x5C67C0;      // townManager::open(priority)
constexpr UINT TOWN_MAIN = 0x5D3640;      // townManager::main(message): every message of the town screen
constexpr UINT TOWN_REDRAW = 0x5D5810;    // townManager::redrawTownScreen()
constexpr UINT MAP_MAIN = 0x408710;       // advManager::main(message): every message of the adventure map
constexpr UINT WINDOW_MESSAGE = 0x5FF3A0; // heroWindow::broadcastMessage(message)
constexpr UINT MONSTER_COMBAT = 0x4AC1F0; // advManager::combatMonsterEvent(hero, creature, int *number, cell, ...)
constexpr UINT WOG_COMBAT = 0x75ADD9;     // WoG's function around advManager::doCombat (!?BA0 and the like)
constexpr UINT COMBAT = 0x4AD160;         // advManager::doCombat(position, hero, army, ...)
constexpr UINT WELL_VISIT = 0x4A33A0;     // advManager::doEventMagicWell(hero, cell, human)
constexpr UINT SPRING_VISIT = 0x4A3200;   // advManager::doEventMagicSpring(hero, cell, human)
constexpr UINT TOWN_BONUS = 0x5BDCE0;     // town::applySpecialBuildingEffect(hero)
constexpr UINT AI_HERO_VALUES = 0x527C40; // aiSetHeroBonuses(hero in ecx): what mana is worth to him
constexpr UINT AI_TOWN_VALUE = 0x52B6C0;  // valueOfTownVisitBonuses(hero, town), fastcall
} // namespace fn

// Parts of the plugin that are connected to the game (MVW_Debug).
enum HookBit : UINT
{
    HOOK_NEW_DAY = 1 << 0,     // renewal periods
    HOOK_MERCHANTS = 1 << 1,   // the Artifact Merchants window of a town
    HOOK_MARKETPLACE = 1 << 2, // the Marketplace window (its "buy artifacts" page)
    HOOK_AI = 1 << 3,          // computer players buying in towns
    HOOK_DWELLING = 1 << 4,    // the question when a hero visits a dwelling, paid level 1 creatures, allies' dwellings
    HOOK_AI_DWELLING = 1 << 5, // paid level 1 creatures for computer players
    HOOK_NATIVE_TERRAIN = 1 << 6,   // table of native terrains: battle, movement, sieges
    HOOK_RANDOM_TERRAIN = 1 << 7,   // table of native terrains of random maps
    HOOK_RANDOM_DWELLINGS = 1 << 8, // dwellings of a town type on its new terrain on random maps
    HOOK_HILL_FORT = 1 << 9,        // rules of Hill Forts for human players
    HOOK_AI_HILL_FORT = 1 << 10,    // and for computer players
    HOOK_SKILL_VALUES = 1 << 11,    // tables of the secondary skills
    HOOK_WISDOM = 1 << 12,          // learning spells without Wisdom
    HOOK_AI_WISDOM = 1 << 13,       // computer players know about it
    HOOK_HERO_STEP = 1 << 14,       // !?FU(MVW_OnHeroStep)
    HOOK_OBJECT_VISIT = 1 << 15,    // !?FU(MVW_OnObjectVisit), !?FU(MVW_OnObjectVisited)
    HOOK_BOAT = 1 << 16,            // !?FU(MVW_OnBoardBoat), !?FU(MVW_OnLandShore)
    HOOK_TOWN_SCREEN = 1 << 17,     // !?FU(MVW_OnTownScreen)
    HOOK_BATTLE = 1 << 18,          // MVW_Battle
    HOOK_CAMPS = 1 << 19,           // who comes to Refugee Camps every week
    HOOK_MANA = 1 << 20,            // wells, springs, nights in towns, mana vortex
    HOOK_AI_MANA = 1 << 21,         // computer players know about it
    HOOK_ALL = (1 << 22) - 1,
};
extern UINT hookBits;

void Log(const char *format, ...); // MvWorldErm.log next to the game's exe
std::string CodeBytes(UINT address, INT32 count);

// A function of the game is recognized by the addresses its code uses at known places. The places are the relocations
// of the same function in homm3-decomp (config/retail/reloc-evidence.tsv).
struct Operand
{
    UINT offset;
    UINT value;
};

struct Signature
{
    HookBit bit;
    LPCSTR name; // also the switch in Lang json "mv_world_erm.hooks.<name>": 0 = do not connect (default: connect)
    UINT function;
    Operand operands[7];
    UINT calls[2]; // functions it calls near its start
};

// false: switched off in Lang json "mv_world_erm.hooks.<name>".
bool HookAllowed(const char *name);

// Puts a hi-hook on the start of the function if its code is the expected one. Writes the result into the log.
bool InstallHook(PatcherInstance *pi, const Signature &signature, INT32 calltype, void *replacement);

// Error message of ERA for a wrong call. The text comes from Lang json "mv_world_erm.error.<key>" when it is there.
void ShowError(const char *function, const char *key, const char *english);

// true: parameter xN (1..16) of the ERM function called right now was written with ?, so the script asks for the value.
bool IsQuestion(INT32 parameter);

// A parameter that may set something: false = written with ? or left out. value gets the number to set; d means "leave
// it" and d5 "5 more", so they need what is there now.
bool Given(INT32 parameter, INT32 now, INT32 &value);

// How many parameters the call has. The ones left out arrive as 0, like a written 0.
INT32 ParameterCount();

// Calls the ERM function !?FU(name) if a script defines it. args[0..15] = x1..x16.
bool ErmFunctionExists(const char *name);
bool CallErmFunction(const char *name, const INT32 *args, INT32 argCount);
// The same, and args[0..15] get back what the scripts left in x1..x16.
bool AskErmFunction(const char *name, INT32 (&args)[16]);

// The z variable a script names with its number: 1..1000 = z1..z1000, -1..-10 = z-1..z-10. nullptr = none.
char *ErmZ(INT32 index);
// Text from Lang json "mv_world_erm.text.<key>", or the English one.
std::string Text(const char *key, const char *english);
void Replace(std::string &text, const char *what, const std::string &with);

H3Main *Game(); // nullptr when no map is loaded
INT32 Today();  // 1 = the first day of the game
H3Hero *HeroByNumber(INT32 number); // nullptr = no such hero
H3Hero *ActiveHero();               // the selected hero of the player whose turn it is
INT32 ActivePlayer();               // 0..7
bool IsHumanPlayer(INT32 player);
bool FirstDayOfWeek();

// Towns (MvwTowns.cpp)
INT32 TownCount();
H3Town *TownByNumber(INT32 number); // nullptr = no such town
INT32 TownNumber(const H3Town *town); // -1 = not a town of this map
INT32 ScreenTown();                   // the town whose screen is (or was last) open, -1 = none
// orReplaced: also when a higher level stands in its place
bool IsBuilt(const H3Town *town, INT32 building, bool orReplaced = false);
void RegisterTowns();

// Artifact merchants and black markets (MvwMarket.cpp)
void RegisterMarket();
void InstallMarketHooks(PatcherInstance *pi);
void ResetMarket();

// Dwellings of the map (MvwDwelling.cpp)
void RegisterDwelling();
void InstallDwellingHooks(PatcherInstance *pi);
void ResetDwelling();

// Native terrain of the town types (MvwTerrain.cpp)
void RegisterTerrain();
void InstallTerrain(PatcherInstance *pi);
void ResetTerrain();

// Hill Forts (MvwHillFort.cpp)
void RegisterHillFort();
void InstallHillFortHooks(PatcherInstance *pi);
void ResetHillFort();

// Secondary skills: their numbers (MvwSkills.cpp)
void RegisterSkills();
void InstallSkills();
void ResetSkills();

// Learning spells without Wisdom (MvwWisdom.cpp)
void RegisterWisdom();
void InstallWisdomHooks(PatcherInstance *pi);
void ResetWisdom();

// Triggers of the adventure map and the town screen (MvwEvents.cpp)
void InstallEventHooks(PatcherInstance *pi);
void ResetEvents();

// Objects of the map: type, name, contents, Refugee Camps (MvwObjects.cpp)
INT32 TypeOnMap(const H3MapItem *cell);        // the object itself, also while a hero stands on it
UINT32 SetupOnMap(const H3MapItem *cell);      // its contents
void SetSetupOnMap(H3MapItem *cell, UINT32 setup);
H3MapItem *CellAt(INT32 x, INT32 y, INT32 z);  // nullptr = outside the map
void RegisterObjects();
void InstallObjectHooks(PatcherInstance *pi);
void ResetObjects();
void StartObjects(); // the scripts of a new map have run

// Battles from anywhere (MvwBattle.cpp)
struct GameBusy // while the game moves a hero or shows him an object: a computer's battle waits for the end of it
{
    GameBusy();
    ~GameBusy();
};
bool RunWaitingBattle(H3Hero *hero); // a computer hero's battle asked for meanwhile. true = there was one
void RegisterBattle();
void InstallBattleHooks(PatcherInstance *pi);
void ResetBattle();

// Mana from wells, springs, towns (MvwMana.cpp)
void ManaInTown(H3Town *town); // the town screen changed to this town
void RegisterMana();
void InstallManaHooks(PatcherInstance *pi);
void ResetMana();
} // namespace mvw
