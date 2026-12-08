#pragma once
// MV_StackAbility: creature (unit) and stack abilities in battle for ERM (Heroes III ERA, Multiverse mod).
// Every ERM function is a plugin handler with the same name: !!FU(MSA_Xxx):P...; reaches it directly.
// Unit functions (MSA_SetUnit...) set a creature type's ability for the whole game session; stack functions
// (MSA_SetStack...) set one stack's for the battle, and a stack without its own setting follows its unit.
// Every hook checks the original bytes at the first battle and is skipped when another mod changed them
// (MSA_Debug and MvStackAbility.log show which).
//
// Addresses and structure offsets below were read from the disassembly of the SoD 3.2 HEROES3.EXE
// (image base 0x400000), the executable h3era.exe is built from.

#include "framework.h"
#include <string>

namespace msa
{
constexpr INT32 PLUGIN_VERSION = 4;
constexpr INT32 SIDE_STACKS = 21; // stack id = side * 21 + index (the same numbers as !!BM)
constexpr INT32 STACK_IDS = 42;
constexpr INT32 HEXES = 187;

// ------------------------------------------------------------------------------------------------
// Raw field access (several of these fields are protected or unnamed in H3API)
// ------------------------------------------------------------------------------------------------
template <typename T> inline T &Field(const void *base, UINT offset)
{
    return *reinterpret_cast<T *>(reinterpret_cast<UINT>(base) + offset);
}

// H3CombatManager (0x699420)
namespace cm
{
constexpr UINT ACTION = 0x3C;        // battle action (BG:A)
constexpr UINT ACTION_PARAM = 0x40;  // spell (BG:S)
constexpr UINT ACTION_TARGET = 0x44; // target hex (BG:D)
constexpr UINT ACTION_PARAM2 = 0x48; // second parameter (BG:X)
constexpr UINT SQUARES = 0x1C4;      // H3CombatSquare[187], 0x70 bytes each
constexpr UINT DO_NOT_DRAW_SHADE = 0x53B8;
constexpr UINT HERO = 0x53CC;            // H3Hero *[2]
constexpr UINT HERO_ANIM_GROUP = 0x53E4; // INT32[2]: battle hero DEF group being shown
constexpr UINT HERO_ANIM_FRAME = 0x53EC; // INT32[2]
constexpr UINT HERO_DEF = 0x5404;        // H3LoadedDef *[2]
constexpr UINT STACK_COUNT = 0x54BC;     // INT32[2]
constexpr UINT STACKS = 0x54CC;          // H3CombatCreature[2][21], 0x548 bytes each
constexpr UINT LOCAL_TURN = 0x132B4;     // 1 = the acting side is decided on this PC (0 = remote side of a network battle)
constexpr UINT CUR_SIDE = 0x132B8;       // acting stack (BG:N)
constexpr UINT CUR_INDEX = 0x132BC;
constexpr UINT ACTIVE_SIDE = 0x132C0;
constexpr UINT MAGIC_DEF = 0x132E8;   // H3LoadedDef* of the magic animation drawn on stacks
constexpr UINT MAGIC_ID = 0x132EC;    // index into the magic animation table (MagicAni)
constexpr UINT MAGIC_FRAME = 0x132F0; // frame of that animation
constexpr UINT SIEGE = 0x132F4;
constexpr UINT FINISHED = 0x132F8;
constexpr UINT DLG = 0x132FC;
constexpr UINT VISIBLE = 0x13300;      // 0x493FC0 draws nothing while this is 0
constexpr UINT FADE_REMOVE = 0x13438;  // BOOL8[2][20]: stacks that fade out (clones, summons)
constexpr UINT FADE_PENDING = 0x13460; // BOOL8
constexpr UINT TACTICS = 0x13D68;      // BOOL8
constexpr UINT WALL_HP = 0x13F60;      // INT32[18] by fort element
constexpr UINT WALL_ALIVE = 0x13FA8;   // INT32[18]
} // namespace cm

// H3CombatCreature (0x548 bytes)
namespace st
{
constexpr UINT MAGIC_TARGET = 0x20; // BOOL8: the magic animation (cm::MAGIC_DEF) is drawn on this stack
constexpr UINT TYPE = 0x34;
constexpr UINT DESTINATION = 0x1C; // hex a move goes to (0x445748)
constexpr UINT POSITION = 0x38;
constexpr UINT ANIM = 0x3C;  // creature DEF group being shown
constexpr UINT FRAME = 0x40; // frame in that group
constexpr UINT FACING = 0x44; // 1 = looks right (not mirrored), 0 = looks left (mirrored)
constexpr UINT COUNT = 0x4C;
constexpr UINT HEALTH_LOST = 0x58;   // hit points the top creature has lost
constexpr UINT COUNT_AT_START = 0x60; // resurrection never goes above this (0x5A78B0)
constexpr UINT LUCKY = 0x70;          // > 0: this attack is lucky (set by the luck roll, 0x441560 / 0x43F67E)
constexpr UINT MORALE = 0x4E8;        // morale value in battle
constexpr UINT LUCK = 0x4EC;          // luck value in battle
constexpr UINT FLAGS = 0x84; // creature flags (info.flags)
constexpr UINT SIDE = 0xF4;
constexpr UINT INDEX = 0xF8;
constexpr UINT HIT_POINTS = 0xC0; // hit points of one creature (info)
constexpr UINT DEF = 0x164;
constexpr UINT SOUND_MOVE = 0x170, SOUND_ATTACK = 0x174, SOUND_HIT = 0x178, SOUND_SHOT = 0x17C,
               SOUND_DEATH = 0x180, SOUND_DEFEND = 0x184;
constexpr UINT SPELL_DURATION = 0x198; // INT32[81]
constexpr UINT RETALIATIONS = 0x454;
} // namespace st

namespace flag
{
constexpr UINT DOUBLE_WIDE = 0x1;
constexpr UINT FLYER = 0x2;
constexpr UINT SHOOTER = 0x4;
constexpr UINT NO_RETALIATION = 0x10000;
constexpr UINT DEAD = 0x200000;  // set by 0x443E40 when a stack leaves the battlefield
constexpr UINT CLONE = 0x400000; // with 0x10000000: no corpse, faded out by 0x4669E0
constexpr UINT SUMMONED = 0x10000000;
constexpr UINT REAL_CLONE = 0x800000;     // H3API "clone" (Clone spell)
constexpr UINT HAD_MORALE = 0x1000000;    // good morale this round (0x4645CC)
constexpr UINT DONE = 0x4000000;          // has acted / lost its turn this round (bad morale 0x4647E4)
constexpr UINT DEFENDING = 0x8000000;     // defended: no good morale (0x46455B)
constexpr UINT NO_MORALE = 0x20000;       // creature ability: morale does not matter
constexpr UINT UNDEAD = 0x40000;
constexpr UINT SIEGE_WEAPON = 0x40;
} // namespace flag

// ------------------------------------------------------------------------------------------------
// Game functions (thiscall unless noted)
// ------------------------------------------------------------------------------------------------
namespace fn
{
constexpr UINT IS_HIDDEN_BATTLE = 0x46A080;   // (combat) -> BOOL8
constexpr UINT REDRAW = 0x493FC0;             // (combat, show, recalcCreatures, full, delayMs, background, wait)
constexpr UINT SCREEN_REDRAW = 0x603190;      // (windowManager, x, y, w, h)
constexpr UINT DEF_DRAW_TRANSPARENT = 0x47BA90; // (def, group, frame, sx, sy, w, h, buf, x, y, bw, bh, pitch, mirror, transp)
constexpr UINT STACK_REMOVE = 0x443E40;       // (stack, 0): stack leaves the battlefield (corpse or fade)
constexpr UINT STACK_PREPARE_TURN = 0x446550; // (stack): what the game calls before 0x446440
constexpr UINT STACK_TURN = 0x446440;         // (stack, BOOL8 animate): turns the stack around
constexpr UINT STACK_SECOND_HEX = 0x4463C0;   // (stack) -> hex
constexpr UINT IS_AI_CONTROLLED = 0x474520;   // (combat, stack) -> BOOL8
constexpr UINT DAMAGE_WALL = 0x465570;        // (combat, catapultTarget 0..7, damage)
constexpr UINT HERO_WEARS_ART = 0x4D9460;     // (hero, artifact) -> BOOL8
constexpr UINT RANDOM_RANGE = 0x50C7C0;       // fastcall (min, max)
constexpr UINT DELAY_MS = 0x4F8A50;           // fastcall (ms): waits, processing messages
constexpr UINT ERT_STRING = 0x776620;         // cdecl (index) -> char*: ERA string by z index > 1000
} // namespace fn

namespace adr
{
constexpr UINT COMBAT_SPEED = 0x69883C;        // INT32 option 0..2
constexpr UINT COMBAT_SPEED_FACTOR = 0x63CF7C; // FLOAT[3]: 1.0, 0.63, 0.4
constexpr UINT BATTLE_RECT = 0x694F68;         // INT32 left, top, right, bottom of the battlefield on screen
constexpr UINT CRANIM_TABLE = 0x67FF74;        // pointer to cranim entries, 0x54 bytes each
constexpr UINT MAGIC_TYPE_OPERAND = 0x43E503;  // operand of "mov eax,[eax*4+MagicAni.Type]" (WoG moves the table)
constexpr UINT LOCAL_Z = 0xA46D28;             // z-1 .. z-10 of the current ERM function
} // namespace adr

// ------------------------------------------------------------------------------------------------
// Shared helpers (MvCore.cpp)
// ------------------------------------------------------------------------------------------------
H3CombatManager *Combat();                 // in battle, battle window created
bool CanAnimate(H3CombatManager *combat);  // window shown, not a quick (hidden) battle, not finished
H3CombatCreature *StackById(H3CombatManager *combat, INT32 id); // any existing slot (dead included)
H3CombatCreature *LiveStack(H3CombatManager *combat, INT32 id); // on the battlefield and alive
bool IsLive(const H3CombatCreature *stack);
INT32 StackId(const H3CombatCreature *stack);
INT32 SecondHex(const H3CombatCreature *stack);
H3CombatSquare &Square(H3CombatManager *combat, INT32 hex);
H3CombatCreature *StackOnHex(H3CombatManager *combat, INT32 hex);

// ERM string argument: literal ^text^, z1..z1000, z-1..z-10 or a temporary ERA string. nullptr if none.
const char *ErmString(INT32 index);

void Redraw(H3CombatManager *combat, INT32 show, INT32 recalc, INT32 full, INT32 delayMs, INT32 background,
            INT32 wait);
// Where battlefield point (0,0) is on the screen. Squares and BATTLE_RECT are counted from the corner of the combat
// window; without HD mod that corner is the corner of the screen, with HD mod the window is moved (to the middle of
// a bigger screen) and HD adds the offset inside the game's own battle drawing. Drawing straight on the screen buffer
// (0x47B610, 0x47BA90, 0x603190) has to add it, as other plugins do (CombatCreatureHealthBar).
void BattleOrigin(H3CombatManager *combat, INT32 &x, INT32 &y);
void ShowBattlefield(H3CombatManager *combat); // blits the battlefield rectangle of the screen buffer
INT32 ScaledDelay(float baseMs);               // ms * combat speed factor (what the game does)
void PlaySoundName(const char *wavName);

// Calls the ERM function !?FU(name) if a script defines it. args[0..15] = x1..x16, results = x1..x16 after it.
bool CallErmFunction(const char *name, const INT32 *args, INT32 argCount, INT32 *results);
bool ErmFunctionExists(const char *name);
INT32 ErmFunctionId(const char *name); // 0 = ERA knows no ERM function of that name (its script is not loaded)
void ResetTriggerStats();              // MVB_TriggerInfo counts per battle
void __stdcall OnTriggerInfo(Era::TEvent *);

// Battle random numbers. ERA's ERA.RandomRangeWithFreeParam when there is one (network battles stay the same on
// both computers and different rolls of one action differ by the number), else the game's 0x50C7C0.
enum RandomPurpose : INT32
{
    RANDOM_LUCK = 1,
    RANDOM_GOOD_MORALE,
    RANDOM_BAD_MORALE,
    RANDOM_BAD_MORALE_AI,
    RANDOM_BAD_LUCK,
    RANDOM_CASTER_SPELL,
    RANDOM_ENCHANTER_SPELL,
    RANDOM_RESIST = 16, // + resist site
};
INT32 RandomParam(INT32 stackId, INT32 purpose);
INT32 BattleRandom(INT32 minValue, INT32 maxValue, INT32 freeParam);

// Hook bookkeeping for MSA_Debug.
enum HookBit : UINT
{
    HOOK_AI_CONTROL = 1 << 0,       // the AI chooses the stack's actions
    HOOK_FIRST_STRIKE = 1 << 1,     // retaliation before the attacker's strike
    HOOK_SHOT_BLOCK = 1 << 2,       // a blocker in the line of fire gives the wall penalty
    HOOK_TELEPORT = 1 << 3,         // move + both reach checks
    HOOK_CREATURE_SPELLS = 1 << 4,  // creature spell tables (can cast, cast, hint, AI)
    HOOK_CASTER_CONTROLS = 1 << 5,  // F and the cast cursor on enemies for Faerie-Dragon-like stacks
    HOOK_ABILITY_TURN = 1 << 6,     // turn start: Faerie Dragon spell, Enchanter mass spell
    HOOK_RESURRECTOR = 1 << 7,      // Archangel-like resurrection
    HOOK_SPELL_REDUCE = 1 << 8,     // Golem-like spell damage
    HOOK_CLOSE_SHOT = 1 << 9,       // shooting with enemies next to it
    HOOK_NO_RANGE_PENALTY = 1 << 10,
    HOOK_NO_WALL_PENALTY = 1 << 11,
    HOOK_AREA_SHOT = 1 << 12,         // fire / death cloud / physical area shots
    HOOK_ENCHANTER_MISSILE = 1 << 13, // the Enchanters' ray of light as a shot's flight
    HOOK_PARTIAL_RAISE = 1 << 14,     // resurrection below one whole creature
    HOOK_ALL = (1 << 15) - 1,
    HOOK_MAGIC_TYPE = 1u << 31,       // not a hook: the spell animation table can be read (teleport effects)
};
extern UINT hookBits;
bool CodeMatches(UINT address, const char *hexBytes);
bool IsCallTo(UINT address, UINT target);
UINT CallTarget(UINT address); // target of "call rel32" at address, 0 if not a call

// Diagnostics (MvStackAbility.log next to the game's exe) and hook sites shared with other mods
void Log(const char *format, ...);
std::string CodeBytes(UINT address, INT32 count);
std::string ModuleName(UINT address); // file name of the module holding the address
std::string JumpsIn(UINT address, INT32 count); // "; jmp at +n to ... (module)" for each E8/E9 there
// Checks one hook site and writes what is there to the log. sharedJump: another mod's jump at the very address
// is accepted (patcher_x86 runs both); any other change refuses the site.
bool SiteReady(const char *name, UINT address, const char *original, bool sharedJump);
// The same for a place right after the instruction "before" (usually the one that loads the creature type). Another
// mod's jump at the very address is accepted; "before" must be untouched, because a jump written there would reach
// into this place.
bool SiteReadyAfter(const char *name, UINT address, const char *before, const char *original);
void WatchSite(const char *name, UINT address); // after a hook is written: remember its bytes
void CheckWatchedSites(const char *when);       // log every watched site changed since
bool HookSwitch(const char *key); // Lang json "mv_stack_ability.hooks.<key>": 0 = do not hook (default: hook)
// A hook written and watched (CheckWatchedSites); logs when patcher_x86 refuses it.
bool LoHookAt(PatcherInstance *pi, const char *name, UINT address, int(__stdcall *hook)(LoHook *, HookContext *));
template <typename F> HiHook *HiHookAt(PatcherInstance *pi, const char *name, UINT address, int convention, F hook)
{
    HiHook *h = pi->WriteHiHook(address, SPLICE_, convention, hook);
    if (!h)
        Log("  %-24s 0x%06X  patcher_x86 refused the hook", name, address);
    else
        WatchSite(name, address);
    return h;
}
void LogGroup(const char *key, UINT bit); // "  -> key: on/OFF"
// First call of a hook in this game session, written to the log (the last such line before a crash tells
// which new hook ran last).
#define MSA_FIRST_CALL(name)                                                                                           \
    do                                                                                                                 \
    {                                                                                                                  \
        static bool logged_ = false;                                                                                   \
        if (!logged_)                                                                                                  \
        {                                                                                                              \
            logged_ = true;                                                                                            \
            ::msa::Log("first call: %s", name);                                                                       \
        }                                                                                                              \
    } while (0)

// Shared animation helpers (MvAnim.cpp)
bool AnimationRunning(); // an animation of this plugin is being played (they share game fields)
void ShowError(const char *function, const char *what, const char *detail = nullptr);
INT32 DefGroupFrames(const H3LoadedDef *def, INT32 group);
H3LoadedDef *LoadErmDef(const char *function, INT32 nameArg); // reports errors; Dereference() when done
// DEF on stacks as MV_BattleErm's MVB_StackDefPlay does; false when it cannot be shown (hidden battle, another animation...)
bool PlayDefOnStacks(H3CombatManager *combat, H3LoadedDef *def, H3CombatCreature *const *stacks, INT32 count,
                     INT32 position, INT32 delay, const char *sound);
// One DEF group of one stack, then back to standing (delay 0 = 100 ms per frame); false when not shown
bool PlayStackGroup(H3CombatManager *combat, H3CombatCreature *stack, INT32 group, INT32 delay, bool sound);

// Module entry points
void ResetAnimationQueues();
void ResetAnimationGame();
void RegisterRules(); // AI control, first strike, shot blocking (SaRules.cpp)
void InstallRuleHooks(PatcherInstance *pi);
void ResetRuleBattle();
void ResetRuleGame();
void RegisterTeleport(); // SaTeleport.cpp
void InstallTeleportHooks(PatcherInstance *pi);
void ResetTeleportBattle();
void ResetTeleportGame();
void RegisterAbilities(); // creature spells, resurrection, mass spells, spell damage, shots (SaAbilities.cpp)
void InstallAbilityHooks(PatcherInstance *pi);
void ResetAbilityBattle();
void ResetAbilityGame();
// Every hook goes in at the first battle, after every other mod has put its patches in.
void InstallLateHooks(PatcherInstance *pi);
void ResetGameState(); // per game data (unit settings), when the game is left
} // namespace msa
