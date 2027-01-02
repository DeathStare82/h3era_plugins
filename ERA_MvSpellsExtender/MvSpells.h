#pragma once
// MV_SpellsExtender: spells 81 and up as real game spells (Heroes III ERA, Multiverse mod).
//
// What the executable already has (h3era.exe, read from its disassembly):
// - WoG moves the spell table to 0x7BD2C0 and gives it 200 entries (SPELLNUM); the game reads the table only through
//   the pointer at 0x687FA8, so every game function already sees all 200 entries. !!SS accepts 0..199 (0x7751ED).
// - WoG keeps a backup copy of the table at 0x28AB210 and copies it back on every new game / load (0x77577F).
// - A hero has only 70 spell bytes (H3Hero::learnedSpells +0x3EA, availableSpell +0x430), followed by the primary
//   skills. Learning spell 70+ through the game would overwrite other hero data, so this plugin keeps spells 70+
//   in its own table (saved in the savegame) and stops the game from writing past the 70 bytes.
//
// - Version 5: "book_damage": "0" removes the game's damage line at the end of a spell's book description (the
//   Multiverse mod writes its own numbers). Pandora's boxes, events and Seer's huts also know who learned spells 70+.
//
// - Version 4: shrines (Magic Incantation / Gesture / Thought) can get spells 70+, the Scholar object and the
//   Scholar skill at hero meetings teach them too (MapObjects.cpp). The adventure map book also lists battle-only
//   spells 70+ (the game says "only in combat" there), so a script that casts them from the battle book is enough.
//
// - Version 3: computer players cast the mod's Recall (spell 4) by themselves (RecallAi.cpp). ERM !!HE#:M works for
//   spells 70+ too, and "in_book": "2" shows learned spells in the book without casting them from there.
//
// - Version 2: the JSON can also change spells 0..80 (only the keys that are written), and every spell can get its
//   own way of casting (cast_where / cast_target / cast_mode / radius / cast_by_erm, see CastControl.cpp). Spells
//   70+ appear in the game's own spell book.
//
// Every hook checks the original bytes first and is skipped (and logged) when another mod changed them.

#include "framework.h"
#include <string>
#include <vector>

namespace mvs
{
constexpr INT32 PLUGIN_VERSION = 6;

constexpr INT32 HERO_SPELL_BYTES = 70; // H3Hero::learnedSpells[70] / availableSpell[70]
constexpr INT32 FIRST_JSON_SPELL = 81; // the JSON may define whole new spells from 81 to (table size - 1)
constexpr INT32 BATTLE_HEXES = 187;
constexpr INT32 MAX_RADIUS = 16; // reaches every hex of the 17 x 11 field
constexpr INT32 MAX_SPELLS = 256;      // bits kept per hero (the WoG table has 200 entries)
constexpr INT32 MAX_HEROES = 256;      // indexed by H3Hero::id
constexpr INT32 GAME_HEROES = 156;     // H3Main::heroes[156]
constexpr INT32 NATIVE_TOWN_TYPES = 9; // H3Spell::chanceToGet[9]
constexpr INT32 MAX_TOWN_TYPES = 32;   // guild_chance may list more town types (read from the JSON only)
constexpr INT32 SPELL_SCROLL = 1;      // artifact id of the spell scroll (subtype = spell)

// Addresses in h3era.exe (image base 0x400000)
namespace adr
{
constexpr UINT WOG_SPELLS = 0x7BD2C0;        // _Spell_ Spells[200]
constexpr UINT WOG_SPELLS_BACKUP = 0x28AB210; // _Spell_ SpellsBackUp[200]
constexpr UINT SS_SPELL_LIMIT = 0x7751F0;     // operand of "cmp [ebp-4], 200" in the SS receiver
constexpr UINT SLOT_TABLE = 0x6782A4;         // INT8[5]: guild slots per level minus one (5,4,3,2,1)
} // namespace adr

namespace fn
{
constexpr UINT RANDOM_RANGE = 0x50C7C0;  // __fastcall (min, max)
constexpr UINT LEARN_SPELL = 0x4D95A0;   // __thiscall H3Hero::LearnSpell(spell)
constexpr UINT UPDATE_SPELLS = 0x4D9840; // __thiscall H3Hero: availableSpell = learnedSpells + artifacts
} // namespace fn

enum HookBits : UINT
{
    HOOK_SPTRAITS = 1, // JSON written again whenever WoG reloads the spell table
    HOOK_LEARN = 2,    // learning spell 70+ goes to this plugin
    HOOK_SCROLL = 4,   // a worn scroll of spell 70+ no longer writes past availableSpell
    HOOK_GUILD = 8,    // mage guilds also pick JSON spells
    HOOK_BOOK = 16,    // the game's spell book also lists spells 70+
    HOOK_SELECT = 32,  // battle: picking a spell in the book follows the JSON way of casting
    HOOK_AIM = 64,     // battle: aiming (valid hexes, shadow, outlines)
    HOOK_CAN_CAST = 128, // battle: the game's "can this spell be cast here" check (also used by the AI)
    HOOK_CAST = 256,   // battle: the spell's effect (area / all targets / ERM)
    HOOK_MAP = 512,    // adventure map: spells 70+ (and cast_by_erm) go to ERM
    HOOK_RECALL_VISIT = 1024, // computer players: Recall is also decided after an object visit
    HOOK_ERM_HERO = 2048,     // ERM !!HE#:M also reads and sets spells 70+
    HOOK_SHRINE = 4096,       // shrines can get spells 70+ (and know who learned them)
    HOOK_SCHOLAR = 8192,      // the Scholar object and the Scholar skill at hero meetings also teach spells 70+
    HOOK_BOOK_TEXT = 16384,   // "book_damage": the game's damage line in the book description can be removed
    HOOK_REWARDS = 32768,     // Pandora's boxes, events and Seer's huts know who learned spells 70+
    HOOK_ALL = 65535,
};

// cast_* keys. 0 (or -1, or no key) always means "as the game does it".
enum CastWhere : INT32
{
    WHERE_NATIVE = 0,
    WHERE_BATTLE = 1, // the same bits as H3Spell::flags (1 battle, 2 adventure map)
    WHERE_MAP = 2,
    WHERE_BOTH = 3,
};
enum CastTarget : INT32
{
    TARGET_NATIVE = 0,
    TARGET_ENEMY = 1,
    TARGET_OWN = 2,
    TARGET_ALL = 3,
};
enum CastMode : INT32
{
    MODE_NATIVE = 0,
    MODE_INSTANT = 1,  // cast at once when it is clicked in the book (like mass spells, Armageddon)
    MODE_TARGETED = 2, // aim at a stack (or a hex for "location" spells) with the mouse
};

// One entry of Lang/mv_spells.json ("mv_spells.<id>.<key>").
// A spell 81+ with a "name" is a whole new spell: missing keys get default values. Any other entry (spells 0..80,
// or 81+ without a name) only changes the keys that are written.
struct JsonSpell
{
    INT32 id = -1;
    bool full = false;

    std::string name;
    std::string shortName;
    std::string description[4];
    std::string sound;
    INT32 level = 1;
    INT32 school = 0;
    INT32 type = 0; // H3Spell::type: -1 enemy, 0 any, 1 own (old key "target", or from cast_target)
    UINT32 flags = 0;
    UINT32 flagsSet = 0; // flag bits written in the JSON
    INT32 animation = -1;
    INT32 mana[4] = {};
    INT32 power = 0;
    INT32 effect[4] = {};
    INT32 aiValue[4] = {};
    std::vector<INT32> guildChance; // by town type; [0..8] also go into the table (!!SS:H changes those)
    std::vector<INT32> artifacts;   // having one of these artifacts (worn or in the backpack) makes the spell usable

    // Which keys were written (an entry that is not "full" only changes these).
    bool hasName = false, hasShortName = false, hasSound = false, hasLevel = false, hasSchool = false;
    bool hasType = false, hasAnimation = false, hasMana = false, hasPower = false, hasEffect = false;
    bool hasAiValue = false, hasGuild = false;
    bool hasDescription[4] = {};

    // How the spell is cast
    INT32 castWhere = WHERE_NATIVE;
    INT32 castTarget = TARGET_NATIVE;
    INT32 castMode = MODE_NATIVE;
    INT32 radius[4] = {-1, -1, -1, -1}; // by mastery (none, basic, advanced, expert); -1 = as the game does it
    bool castByErm = false;             // the effect is made by !?FU(MVS_OnBattleCast) / !?FU(MVS_OnAdventureCast)
    INT32 inBook = -1;                  // spells 70+ in the game's spell book: 1 yes, 0 no, 2 only to look at (not
                                        // in the battle book, not cast from the book: a script casts it another
                                        // way), -1 default (70..80 yes, 81+ no)
    INT32 shrine = -1;                  // spells 70+ at shrines: 1 yes, 0 no, -1 default (yes when guild_chance
                                        // has a value above 0)
    INT32 bookDamage = -1;              // the game's "damage" line at the end of the book description (damage
                                        // spells): 0 removed, 1 or -1 as the game does it

    bool HasRadius() const
    {
        return radius[0] >= 0 || radius[1] >= 0 || radius[2] >= 0 || radius[3] >= 0;
    }
    bool ChangesCasting() const
    {
        return castTarget > 0 || castMode > 0 || castByErm || HasRadius();
    }

    // The same texts as long-lived C strings for the spell table (they stay valid after the JSON is read again).
    const char *cName = "";
    const char *cShortName = "";
    const char *cDescription[4] = {"", "", "", ""};
    const char *cSound = "";
};

// How one cast goes (CastControl.cpp)
enum CastApply : INT32
{
    APPLY_NATIVE = 0,        // the game's own code from start to end
    APPLY_NATIVE_SINGLE = 1, // the plugin aims, the game's own effect hits the one stack
    APPLY_STATUS = 2,        // the plugin puts the spell's effect (Bless, Slow, Stone, ...) on every target
    APPLY_DAMAGE = 3,        // the plugin deals the spell's damage to every target
    APPLY_ERM = 4,           // !?FU(MVS_OnBattleCast) makes the effect
};
struct CastPlan
{
    bool plugin = false; // false: everything as the game does it
    INT32 mode = MODE_NATIVE;
    INT32 radius = 0;
    INT32 target = TARGET_ALL;
    bool location = false; // may aim at any hex of the field (the "location" flag)
    INT32 apply = APPLY_NATIVE;
};

// Core.cpp
extern UINT hookBits;
void Log(const char *format, ...);
bool CodeMatches(UINT address, const char *hexBytes);
UINT8 ByteAt(UINT address);
// Calls the ERM function !?FU(name) with x1..x(count) = args. results (16 values) = x1..x16 after it ran.
// false when no script has that function.
bool CallErmFunction(const char *name, const INT32 *args, INT32 count, INT32 *results);

// SpellData.cpp
INT32 TableSize();                           // entries in the WoG spell table (200), 81 when it is not there
bool TableReady();                           // JSON spells can be written (the WoG table is where it should be)
void LoadJson();                             // reads Lang/mv_spells.json
void ApplyJson(bool live, bool backup);      // writes the JSON entries into the table / the WoG backup
const JsonSpell *FindJsonSpell(INT32 spell); // nullptr when the spell is not in the JSON
const std::vector<INT32> &JsonIds();         // ids in the JSON, ascending
bool HasGraphics(INT32 spell);               // Spells.def and SpellScr.def have a frame for it
INT32 JsonSpellCount();
INT32 HighestJsonId();
void InstallSpellDataHooks(PatcherInstance *pi);

// CastControl.cpp
CastPlan PlanCast(INT32 spell, INT32 mastery, bool creatureCaster);
void InstallCastHooks(PatcherInstance *pi);
void RegisterCastFunctions();
void InstallBookTextHook(PatcherInstance *pi); // "book_damage" (CastControl.cpp)

// HeroSpells.cpp
H3Hero *HeroById(INT32 heroId);
bool HeroLearned(const H3Hero *hero, INT32 spell);
bool HeroUsable(const H3Hero *hero, INT32 spell);
void ResetHeroSpells();
void SaveHeroSpells();
bool LoadHeroSpells(); // true when the savegame had this plugin's section
void InstallHeroHooks(PatcherInstance *pi);
void RegisterHeroFunctions();

// MageGuild.cpp
void InstallGuildHooks(PatcherInstance *pi);

// MapObjects.cpp: shrines, the Scholar object and the Scholar skill at hero meetings with spells 70+
void ResetShrineSpells();
void InstallMapObjectHooks(PatcherInstance *pi);

// RecallAi.cpp: computer players cast Recall (spell 4 of the Multiverse mod), "mv_spells_recall_ai" in the JSON
void LoadRecallSettings();
void InstallRecallHooks(PatcherInstance *pi);
void RegisterRecallFunctions();
} // namespace mvs
