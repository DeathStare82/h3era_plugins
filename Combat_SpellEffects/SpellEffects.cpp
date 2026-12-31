#include "SpellEffects.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

// Heroes II style battle animations (spells and other battle effects).
//
//   Cold Ray (Ice Bolt by default)  The game flies an ice bolt from the caster to the target
//                                   (combatManager::shootAnimatedMissile). The plugin shows a row of rings from
//                                   the DEF named in the settings instead: one ring after another along the same
//                                   line, from the caster to the target. With size_by_distance (the default) the
//                                   size of a ring depends on its place on the line: the ring at the caster shows
//                                   the first DEF frame (smallest), the ring at the target the last one (biggest).
//                                   The rings are drawn the way the game draws its own battle pictures (whole
//                                   screen buffer, battlefield coordinates), so HD mod moves them with the combat
//                                   window exactly as it moves the game's pictures (see DrawRing).
//   Disrupting Ray                  The game flies one sprite to the target (shootAnimatedMissile as well) and plays
//                                   a burst on it. Heroes II, after its own code (Project Ironfist's decompile,
//                                   combatManager::DoBlast and RippleCreature): trunc(distance / 24) pictures, the
//                                   first one step away from the hand, the last on the target, small to big, mirrored
//                                   when the ray goes left, all of them left standing until the row is complete; then
//                                   rows of the target's picture swing sideways, a wave running from its head
//                                   downwards for 28 pictures, its creature count hidden, and a pause of 500 ms. Here
//                                   the pictures come from a DEF, or the plugin draws them itself as shadows in the
//                                   shape of boomerangs (see SHAPES), the steps growing with the pictures; the wave
//                                   is done while the game draws the stack (see DrawStackHook).
//   Lightning Bolt                  The game drops a lightning sprite on the target from above
//                                   (combatManager::spellEffect(1, target, 10, false)). The plugin draws a bolt
//                                   from the caster's hand to the target with the game's own bolt routine
//                                   (combatManager::doBolt, the one Chain Lightning uses between its targets).
//   Death Ripple                    Before the game shows its DEF on every stack (combatManager::showMassSpell),
//                                   the plugin bends the battlefield picture with a travelling wave.
//   Clone                           army::drawToBuffer tints a clone's palette with
//                                   TPalette16::AdjustHSV(0.67, 1.0, 2.0, 2.0): every colour becomes a light blue.
//                                   The plugin changes those four values, so by default the clone keeps its own
//                                   colours and only gets lighter (as in Heroes II).
//   Good luck                       army::checkLuck (inlined into the melee strike and the shot) plays
//                                   spellEffect(18 = Fortune, attacker, 100, false): a small rainbow over the stack.
//                                   The plugin draws the Heroes II rainbow instead: it comes down from the top of the
//                                   battlefield, off to the stack's own army side, and lands on the lucky stack
//                                   (see PlayRainbow). The Fortune spell plays the same animation 18 (spelldefs:
//                                   SPELL_FORTUNE's effect is eSpellEffectFortune), so the plugin only takes it while
//                                   a strike or a shot of that very stack runs (doAttack 0x441330 / rangeAttack
//                                   0x43F620). The spell, ERM's !!BM:V18 and anything else keep the small rainbow.
//
// How the game casts (homm3-decomp src/spells.cpp, combatManager::castSpell):
//   castX, castY = the hand of the battle hero (table of the battle hero DEFs, see HeroHandPoint) or, for a
//                  creature caster, the middle of the acting stack;
//   the hero plays its casting frames, then the spell's own arm of the switch:
//     SPELL_ICE_BOLT:       shootAnimatedMissile(castX, castY, target->midX(), target->midY(), 5, angles, sprites)
//     SPELL_DISRUPTING_RAY: shootAnimatedMissile(castX, castY, target->midX(), target->midY(), 1, angles, sprites),
//                           less defence, spellEffect(the spell's own effect, target, 100, false)
//     SPELL_LIGHTNING_BOLT: spellEffect(1, target, 10, false)            (also SPELL_TITANS_LIGHTNING_BOLT)
//     SPELL_DEATH_RIPPLE:   damage to every stack, then showMassSpell(effected, effect, true)
//   chainLightning (SPELL_CHAIN_LIGHTNING) strikes its first target with spellEffect(37, target, 0, false).
//
// The plugin hooks castSpell to know which spell is being cast and by whom, and the three drawing functions above.
// Each of them only changes what it does while castSpell runs for one of the spells named in the settings, so
// every other use of these functions (other spells, ERM, other plugins) stays as it was.
//
// Addresses (h3era.exe, the SoD 3.2 layout H3API uses). spells.obj of homm3-decomp (GOG Complete 4.0) sits 0x310
// lower than in ERA, cmbtmgr.obj 0x420 higher, drawing.obj 0x480 higher:
//   castSpell             0x59FE30 + 0x310 = 0x5A0140 (Combat_UnrestrictedQuicksandLandMine hooks it too)
//   showMassSpell         0x5A67C0 + 0x310 = 0x5A6AD0 (Combat_MvBattleErm)
//   doBolt                0x5A5C20 + 0x310 = 0x5A5F30 (Combat_SmoothMissiles)
//   shootAnimatedMissile  0x467DB0 - 0x420 = 0x467990 (Combat_SmoothMissiles)
//   spellEffect(army)     0x496840 - 0x480 = 0x4963C0 (H3API H3CombatManager::PlayMagicAnimation)
//   army::drawToBuffer    0x43E140 - 0x2E0 = 0x43DE60 (Interface_SpellsDescription "DrawStack")
//   TPalette16::AdjustHSV 0x522B50 + 0x4F0 = 0x523040 (palette.obj: H3API's 0x522B40, 0x522BC0, 0x522DD0, 0x522E30,
//                                                      0x522E40 are 0x4F0 above the decomp's TPalette16 functions)
//   army::doAttack        0x441610 - 0x2E0 = 0x441330 (one melee strike, also retaliations; Combat_MvBattleErm)
//   army::rangeAttack     0x43F900 - 0x2E0 = 0x43F620 (one shot; Combat_MvBattleErm, Combat_MVStackActions)
// Before hooking, the plugin checks that castSpell really calls the three functions (call rel32 to each address).

namespace spell_effects
{
namespace
{
constexpr LPCSTR LOG_SOURCE = "SpellEffects";

// ------------------------------------------------------------------------------------------------
// Game code and data
// ------------------------------------------------------------------------------------------------
constexpr UINT CAST_SPELL = 0x5A0140;             // castSpell(spell, hex, casterKind, hex2, mastery, power)
constexpr UINT CAST_SPELL_SIZE = 0x2A4F;
constexpr UINT SHOOT_ANIMATED_MISSILE = 0x467990; // shootAnimatedMissile(sx, sy, dx, dy, nsprites, angles, names)
constexpr UINT SPELL_EFFECT_ON_STACK = 0x4963C0;  // spellEffect(effect, army *target, delay, bool doWince)
constexpr UINT SHOW_MASS_SPELL = 0x5A6AD0;        // showMassSpell(bool (&effected)[2][20], effect, bool wince)
constexpr UINT DO_BOLT = 0x5A5F30;                // doBolt(17 arguments), see PlayLightning
// doBolt's colour numbers (homm3-decomp include/cmbtmgr.h, drawBolt): 300 and 303 the spectrum, 302 green and
// 304 white from tables, 305 Chain Lightning's white to pale blue (written in the code); any other number is one
// 16-bit pixel colour for the whole bolt.
constexpr INT32 BOLT_SPECTRUM = 0x12C;
constexpr INT32 BOLT_GREEN = 0x12E;
constexpr INT32 BOLT_SPECTRUM_BACK = 0x12F;
constexpr INT32 BOLT_WHITE = 0x130;
constexpr INT32 BOLT_CHAIN = 0x131;
constexpr INT32 BOLT_TABLE_SPAN = 10; // the green and white tables have 5 steps from the edge to the middle
constexpr UINT DO_BOLT_SPEED_READ = 0x5A601C;     // fmul dword ptr [reg*4 + combat speed factors]
constexpr UINT REDRAW = 0x493FC0;                 // drawFrame(update, limitCreature, limitDraw, delay, bg, wait)
constexpr UINT IS_QUICK_COMBAT = 0x46A080;        // isQuickCombat() -> BOOL8
constexpr UINT UPDATE_SCREEN = 0x603190;          // heroWindowManager::updateScreen(x, y, w, h), screen pixels
constexpr UINT DELAY_MS = 0x4F8A50;               // GameTime::delay(ms), fastcall: waits, handles messages
constexpr UINT DRAW_SPELL_EFFECT = 0x47BA90;      // CSprite::DrawSpellEffect(seq, frame, sx, sy, sw, sh, dst,
                                                  //   dx, dy, dw, dh, pitch, hflip, alpha), thiscall
constexpr UINT BATTLE_RECT = 0x694F68;            // combatManager::s_combatAreaLimits {0, 0, 799, 555}
constexpr UINT COMBAT_SPEED = 0x69883C;           // g_config.m_combatSpeed
constexpr UINT COMBAT_SPEED_FACTORS = 0x63CF7C;   // float[3] {1.0, 0.63, 0.4}
constexpr UINT CAST_FRAME_READ = 0x5A051B;        // castSpell: mov eax, [edx + g_combatHeroSprites[0].castFrame]
constexpr UINT HERO_INFO_TABLE = 0x67DCE8;        // pointer to the hero table (0x5C bytes each, +0 female)
constexpr UINT HERO_CLASS_TABLE = 0x67DCEC;       // pointer to the class table (0x40 bytes each, +0 town)
constexpr UINT DRAW_STACK = 0x43DE60;             // army::drawToBuffer(x, y, numBoxOnly)
constexpr UINT DRAW_STACK_SIZE = 0x8C0;
constexpr UINT PALETTE_ADJUST_HSV = 0x523040;     // TPalette16::AdjustHSV(hue, hueAdjust, saturation, value), thiscall
constexpr UINT MELEE_STRIKE = 0x441330;           // army::doAttack(target, direction) -> bool, thiscall: one strike
constexpr UINT MELEE_STRIKE_SIZE = 0x6A0;
constexpr UINT RANGE_ATTACK = 0x43F620;           // army::rangeAttack(target), thiscall: one shot
constexpr UINT RANGE_ATTACK_SIZE = 0x7F9;

// combatManager fields
constexpr UINT CM_HERO = 0x53CC;          // hero *[2]
constexpr UINT CM_HERO_DEF = 0x5404;      // battle hero DEF [2]
constexpr UINT CM_STACKS = 0x54CC;        // army[2][21], 0x548 bytes each
constexpr UINT CM_ACTING_SIDE = 0x132B8;  // getCurrentArmy(): m_armies[m_actingSide][m_actingSlot]
constexpr UINT CM_ACTING_SLOT = 0x132BC;
constexpr UINT CM_CURRENT_SIDE = 0x132C0; // the side that casts (castSpell's m_currentSide)
constexpr UINT CM_FINISHED = 0x132F8;
constexpr UINT CM_DLG = 0x132FC;
constexpr UINT CM_VISIBLE = 0x13300;      // drawFrame draws nothing while this is 0
constexpr UINT ARMY_BYTES = 0x548;
constexpr UINT ST_MOVING = 0x30;     // army: BOOL8, true while it flies or walks: drawToBuffer leaves the count out
constexpr UINT ST_COUNT = 0x4C;      // army: creatures alive
constexpr UINT ST_SIDE = 0xF4;       // army: side, 0 = attacker, 1 = defender
constexpr INT32 SIDE_STACKS = 21;
constexpr UINT HERO_ID = 0x1A;
constexpr UINT HERO_CLASS = 0x30;

// castSpell's casterKind
constexpr INT32 CASTER_HERO = 0;
constexpr INT32 CASTER_ARTIFACT = 2; // cast by the hero's artifact: the hero's hand as well

// Spell animation numbers (H3API eMagicAnimation)
constexpr INT32 MAGIC_LIGHTNING_BOLT = 1;
constexpr INT32 MAGIC_CHAIN_LIGHTNING_BOLT = 37;
constexpr INT32 SPELL_CHAIN_LIGHTNING = 19;
constexpr INT32 MAGIC_FORTUNE = 18; // the good luck animation (army::checkLuck) and also the Fortune spell's

// Hand of a battle hero when the table cannot be read (the original table holds 91..102 and 52..68).
constexpr INT32 DEFAULT_CAST_X = 96;
constexpr INT32 DEFAULT_CAST_Y = 60;

constexpr double PI = 3.14159265358979323846;

// ------------------------------------------------------------------------------------------------
// Settings (Lang/spell_effects.json)
// ------------------------------------------------------------------------------------------------
struct SpellList
{
    std::vector<INT32> ids;

    // "16", "17, 57", "24 25": every number in the text.
    void Set(const char *text)
    {
        ids.clear();
        const char *p = text;
        while (p && *p)
        {
            if ((*p >= '0' && *p <= '9') || (*p == '-' && p[1] >= '0' && p[1] <= '9'))
            {
                char *end = nullptr;
                const long value = std::strtol(p, &end, 10);
                if (value >= 0 && value < 1000)
                    ids.push_back(INT32(value));
                p = end;
            }
            else
                ++p;
        }
    }

    bool Has(INT32 id) const
    {
        for (const INT32 known : ids)
            if (known == id)
                return true;
        return false;
    }
};

struct ColdRaySettings
{
    BOOL enabled = TRUE;
    SpellList spells;
    char def[64] = "ColdRing.def";
    INT32 spacing = 26;    // pixels between two rings
    INT32 skipStart = 0;   // pixels from the hand without rings
    INT32 spawnEvery = 1;  // pictures between two rings appearing
    INT32 ringsPerStep = 1; // rings that appear together (long rays get there sooner)
    INT32 frameMs = 40;    // one picture (times the combat speed factor)
    INT32 ringLife = 0;    // pictures a ring stays; 0 = until the end
    INT32 endHold = 3;     // pictures the whole row stays after the last ring has finished growing
    BOOL transparent = FALSE;
    BOOL mirrorLeft = TRUE; // mirror the DEF when the ray goes to the left
    BOOL sizeByDistance = TRUE;   // ring size by place on the ray: first frame at the caster, last at the target
    BOOL growIn = FALSE;          // with sizeByDistance: a new ring grows from the first frame up to its own size
    BOOL addWindowOffset = FALSE; // old way: the plugin adds the combat window position itself (see DrawRing)
    INT32 shiftX = 0;             // pixels, moves the whole row to the right (left when negative)
    INT32 shiftY = 0;             // pixels, moves the whole row down (up when negative)
    bool startsAtHand = true; // not in the json: a ring at the hand too (Disrupting Ray: the first one is a step away)
};

constexpr INT32 LAST_SHAPE = 4; // of SHAPES

// Disrupting Ray: the ring row of Cold Ray with other values, then the target ripples.
struct DisruptingSettings
{
    ColdRaySettings ray; // def empty: the plugin draws the rings itself
    // Its own pictures: a ring or a boomerang (SHAPES), as a shadow that darkens what is behind it or in a colour.
    INT32 shape = 2;
    BOOL shadow = TRUE;
    INT32 darkness = 60;   // shadow: % of the light taken away in the middle of the line
    INT32 red = 170, green = 70, blue = 255; // colour
    INT32 alpha = 85;      // colour: % opacity
    INT32 sizeStart = 20;  // pixels across, the ring next to the hand
    INT32 sizeEnd = 66;    // the ring at the target
    INT32 flatness = 36;   // % of that size along the ray (a ring: 100 = round; a boomerang: how far it is bent)
    INT32 thickness = 22;  // pixels at the target; a smaller ring has a thinner line
    INT32 gap = 18;        // a step is the thickness plus this % of it (18: slits between them, the arms' ends
                           // overlap); 0: steps of `ray.spacing` all along
    BOOL turn = TRUE;      // towards the target; FALSE: upright, only mirrored, as Heroes II does with its picture
    BOOL wobble = TRUE;
    INT32 wobbleMs = 40;        // per picture
    INT32 wobbleStrength = 100; // % of the Heroes II width
    INT32 wobbleHoldMs = 500;   // pause at the end
    BOOL hideCount = TRUE;
    BOOL playOriginal = FALSE; // also the game's burst on the target afterwards

    DisruptingSettings()
    {
        ray.def[0] = 0;
        ray.spacing = 24;
        ray.frameMs = 20;
        ray.endHold = 0;
        ray.mirrorLeft = TRUE;
        ray.startsAtHand = false;
    }
};

// A bolt colour from the json: "255, 255, 0" (red, green, blue) or one of doBolt's colour numbers.
struct BoltColour
{
    BOOL rgb = TRUE;
    INT32 code = BOLT_CHAIN; // when not rgb
    INT32 red = 255, green = 255, blue = 0;
    UINT8 steps[5][3] = {};  // rgb with gradient: edge (0) to middle (4), in place of drawBolt's white table
};

struct LightningSettings
{
    BOOL enabled = TRUE;
    SpellList spells;
    BOOL chainLightning = FALSE; // also start Chain Lightning from the hand
    BoltColour color;            // the plugin's bolts (Lightning Bolt from the hand, SE_PlayRay)
    BoltColour chainColor;       // the game's bolts from stack to stack in Chain Lightning
    BOOL gradient = TRUE;        // rgb colours: dark edge, light middle (else one colour)
    INT32 startThickness = 9;
    INT32 endThickness = 3;
    INT32 forks = 0;             // doBolt splitFrequency: 0 = one bolt, else forks every about this many pixels
    INT32 forkLength = 80;
    INT32 distortMin = 10;
    INT32 distortMax = 80;
    INT32 drawDelay = 0;         // ms per bolt segment while it is drawn (times the combat speed factor)
    INT32 holdMs = 150;          // the finished bolt stays this long
    INT32 flashes = 1;           // how many bolts one after another
    INT32 gapMs = 40;            // pause between two flashes
    BOOL playOriginal = FALSE;   // also drop the game's lightning sprite afterwards
};

struct RippleSettings
{
    BOOL enabled = TRUE;
    SpellList spells;
    INT32 frames = 24;
    INT32 frameMs = 40;
    INT32 amplitude = 10;  // pixels, sideways
    INT32 vertical = 0;    // pixels, up and down
    INT32 wavelength = 48; // pixels between two crests
    INT32 waves = 2;       // how far the wave travels during the effect, in wavelengths
};

// Good luck rainbow, drawn the way Heroes II draws it (see PlayRainbow).
struct RainbowSettings
{
    BOOL enabled = TRUE;
    INT32 thickness = 15;     // pixels across the band (Heroes II: 15)
    INT32 alpha = 90;         // % opacity
    INT32 startSide = 0;      // 0: attacker's from the left, defender's from the right (Heroes II); 1: right; -1: left
    INT32 spread = 100;       // % of the Heroes II sideways distance between the start and the stack
    INT32 topThreshold = 140; // landing point higher than this (smaller y): the rainbow comes in from the side edge
    INT32 endOffsetX = 0;     // landing point, from the middle of the stack
    INT32 endOffsetY = -25;
    INT32 growFrames = 30;    // pictures it takes to reach the stack (Heroes II: 30 steps)
    INT32 holdFrames = 12;    // pictures it stays whole
    INT32 fadeFrames = 4;     // pictures it takes to fade out
    INT32 frameMs = 35;       // one picture (times the combat speed factor)
    BOOL playOriginal = FALSE; // also the game's small rainbow afterwards
};

// Clone colours: TPalette16::AdjustHSV(hue, hueAdjust, saturation, value) for every colour of the clone's palette.
//   hue        < 0: keep each colour's own hue; 0..359: turn the colours toward this hue (degrees)
//   hueStrength 0..100: how far toward that hue (the game's clone: 240 degrees, 100)
//   saturation 100 = unchanged, < 100 paler, > 100 more vivid (the game: 200)
//   brightness 100 = unchanged, > 100 lighter toward white, < 100 darker (the game: 200)
struct CloneSettings
{
    BOOL enabled = TRUE;
    INT32 hue = -1;
    INT32 hueStrength = 100;
    INT32 saturation = 80;
    INT32 brightness = 170;
};

struct Settings
{
    BOOL enabled = TRUE;
    INT32 handOffsetX = 0; // towards the enemy
    INT32 handOffsetY = 0; // down
    ColdRaySettings coldRay;
    DisruptingSettings disrupting;
    LightningSettings lightning;
    RippleSettings ripple;
    CloneSettings clone;
    RainbowSettings rainbow;

    void Load();
};

Settings settings;
UINT loggedOnce = 0;
INT32 loggedPlays = 0;

void Log(LPCSTR operation, LPCSTR text)
{
    if (Era::WriteLog)
        Era::WriteLog(LOG_SOURCE, operation, text);
}

void LogOnce(UINT bit, LPCSTR operation, LPCSTR text)
{
    if (loggedOnce & bit)
        return;
    loggedOnce |= bit;
    Log(operation, text);
}

// The first few effects shown, so the log tells where they were drawn.
void LogPlay(LPCSTR text)
{
    if (loggedPlays >= 6)
        return;
    ++loggedPlays;
    Log("Play", text);
}

INT32 Limit(INT32 value, INT32 low, INT32 high)
{
    return value < low ? low : value > high ? high : value;
}

INT32 Round(double value)
{
    return INT32(std::floor(value + 0.5));
}

void ReadBool(const char *key, BOOL &target)
{
    bool found = false;
    const INT32 value = EraJS::readInt(key, found);
    if (found)
        target = value != 0;
}

void ReadInt(const char *key, INT32 &target, INT32 low, INT32 high)
{
    bool found = false;
    const INT32 value = EraJS::readInt(key, found);
    if (found)
        target = Limit(value, low, high);
}

void ReadSpells(const char *key, SpellList &target, const char *fallback)
{
    target.Set(fallback);
    bool found = false;
    const char *text = EraJS::read(key, found);
    if (found && text)
        target.Set(text);
}

void ReadText(const char *key, char *target, size_t size)
{
    bool found = false;
    const char *text = EraJS::read(key, found);
    if (found && text && *text)
        std::snprintf(target, size, "%s", text);
}

// The light middle and the darker edge of a bolt of one colour, as drawBolt's white table has them.
void MakeBoltSteps(BoltColour &c)
{
    for (INT32 i = 0; i < 5; ++i)
    {
        const double t = i / 4.0;
        const auto step = [t](INT32 value) {
            const double edge = value * 0.8;
            const double middle = value + (255 - value) * 0.6;
            return static_cast<UINT8>(Limit(INT32(edge + (middle - edge) * t + 0.5), 0, 255));
        };
        c.steps[i][0] = step(c.red);
        c.steps[i][1] = step(c.green);
        c.steps[i][2] = step(c.blue);
    }
}

// "255, 255, 0": red, green, blue; "305": one of doBolt's own colour numbers.
void ReadBoltColour(const char *key, BoltColour &c)
{
    SpellList numbers;
    ReadSpells(key, numbers, "");
    if (numbers.ids.size() == 3)
    {
        c.rgb = TRUE;
        c.red = Limit(numbers.ids[0], 0, 255);
        c.green = Limit(numbers.ids[1], 0, 255);
        c.blue = Limit(numbers.ids[2], 0, 255);
    }
    else if (numbers.ids.size() == 1)
    {
        c.rgb = FALSE;
        c.code = Limit(numbers.ids[0], 0, 0xFFFF);
    }
    MakeBoltSteps(c);
}

// "170, 70, 255": red, green, blue.
void ReadColour(const char *key, INT32 &red, INT32 &green, INT32 &blue)
{
    SpellList numbers; // the same "numbers in a text" reader
    ReadSpells(key, numbers, "");
    if (numbers.ids.size() != 3)
        return;
    red = Limit(numbers.ids[0], 0, 255);
    green = Limit(numbers.ids[1], 0, 255);
    blue = Limit(numbers.ids[2], 0, 255);
}

// The settings of a row of rings (cold_ray, disrupting_ray).
void LoadRingRow(const char *section, ColdRaySettings &c, const char *spells)
{
    char key[96];
    const auto name = [&key, section](const char *last) {
        std::snprintf(key, sizeof(key), "%s.%s", section, last);
        return static_cast<const char *>(key);
    };
    ReadBool(name("enabled"), c.enabled);
    ReadSpells(name("spells"), c.spells, spells);
    ReadText(name("def"), c.def, sizeof(c.def));
    ReadInt(name("ring_spacing"), c.spacing, 4, 400);
    ReadInt(name("skip_start"), c.skipStart, 0, 400);
    ReadInt(name("spawn_every"), c.spawnEvery, 1, 20);
    ReadInt(name("rings_per_step"), c.ringsPerStep, 1, 20);
    ReadInt(name("frame_ms"), c.frameMs, 0, 1000);
    ReadInt(name("ring_life"), c.ringLife, 0, 200);
    ReadInt(name("end_hold"), c.endHold, 0, 100);
    ReadBool(name("transparent"), c.transparent);
    ReadBool(name("mirror_left"), c.mirrorLeft);
    ReadBool(name("size_by_distance"), c.sizeByDistance);
    ReadBool(name("grow_in"), c.growIn);
    ReadBool(name("add_window_offset"), c.addWindowOffset);
    ReadInt(name("shift_x"), c.shiftX, -1000, 1000);
    ReadInt(name("shift_y"), c.shiftY, -1000, 1000);
}

void Settings::Load()
{
    ReadBool("spell_effects.enabled", enabled);
    ReadInt("spell_effects.hand_offset_x", handOffsetX, -200, 200);
    ReadInt("spell_effects.hand_offset_y", handOffsetY, -200, 200);

    LoadRingRow("spell_effects.cold_ray", coldRay, "16");

    DisruptingSettings &d = disrupting;
    LoadRingRow("spell_effects.disrupting_ray", d.ray, "47");
    ReadInt("spell_effects.disrupting_ray.ring_shape", d.shape, 0, LAST_SHAPE);
    ReadBool("spell_effects.disrupting_ray.ring_shadow", d.shadow);
    ReadInt("spell_effects.disrupting_ray.ring_darkness", d.darkness, 5, 100);
    ReadColour("spell_effects.disrupting_ray.ring_color", d.red, d.green, d.blue);
    ReadInt("spell_effects.disrupting_ray.ring_alpha", d.alpha, 5, 100);
    ReadInt("spell_effects.disrupting_ray.ring_size_start", d.sizeStart, 2, 300);
    ReadInt("spell_effects.disrupting_ray.ring_size_end", d.sizeEnd, 2, 300);
    ReadInt("spell_effects.disrupting_ray.ring_flatness", d.flatness, 5, 100);
    ReadInt("spell_effects.disrupting_ray.ring_thickness", d.thickness, 1, 60);
    ReadInt("spell_effects.disrupting_ray.ring_gap", d.gap, 0, 1000);
    ReadBool("spell_effects.disrupting_ray.ring_turn", d.turn);
    ReadBool("spell_effects.disrupting_ray.wobble", d.wobble);
    ReadInt("spell_effects.disrupting_ray.wobble_ms", d.wobbleMs, 0, 1000);
    ReadInt("spell_effects.disrupting_ray.wobble_strength", d.wobbleStrength, 0, 1000);
    ReadInt("spell_effects.disrupting_ray.wobble_hold_ms", d.wobbleHoldMs, 0, 5000);
    ReadBool("spell_effects.disrupting_ray.hide_count", d.hideCount);
    ReadBool("spell_effects.disrupting_ray.play_original", d.playOriginal);

    LightningSettings &l = lightning;
    ReadBool("spell_effects.lightning.enabled", l.enabled);
    ReadSpells("spell_effects.lightning.spells", l.spells, "17");
    ReadBool("spell_effects.lightning.chain_lightning", l.chainLightning);
    ReadBoltColour("spell_effects.lightning.color", l.color);
    ReadBoltColour("spell_effects.lightning.chain_color", l.chainColor);
    ReadBool("spell_effects.lightning.color_gradient", l.gradient);
    ReadInt("spell_effects.lightning.start_thickness", l.startThickness, 1, 30);
    ReadInt("spell_effects.lightning.end_thickness", l.endThickness, 1, 30);
    ReadInt("spell_effects.lightning.forks", l.forks, 0, 400);
    ReadInt("spell_effects.lightning.fork_length", l.forkLength, 2, 400);
    ReadInt("spell_effects.lightning.distort_min", l.distortMin, 0, 90);
    ReadInt("spell_effects.lightning.distort_max", l.distortMax, 0, 90);
    ReadInt("spell_effects.lightning.draw_delay", l.drawDelay, 0, 100);
    ReadInt("spell_effects.lightning.hold_ms", l.holdMs, 0, 3000);
    ReadInt("spell_effects.lightning.flashes", l.flashes, 1, 10);
    ReadInt("spell_effects.lightning.gap_ms", l.gapMs, 0, 1000);
    ReadBool("spell_effects.lightning.play_original", l.playOriginal);
    // The white and green colour tables of drawBolt cover spans of up to 10 pixels; the spectrum ones 15. An rgb
    // colour with gradient is drawn through the white table.
    const INT32 code = l.color.code;
    const bool tabled = (l.color.rgb && l.gradient) ||
                        (!l.color.rgb && (code == BOLT_SPECTRUM || code == BOLT_GREEN ||
                                          code == BOLT_SPECTRUM_BACK || code == BOLT_WHITE));
    if (tabled)
    {
        l.startThickness = (std::min)(l.startThickness, BOLT_TABLE_SPAN);
        l.endThickness = (std::min)(l.endThickness, BOLT_TABLE_SPAN);
    }

    RippleSettings &r = ripple;
    ReadBool("spell_effects.death_ripple.enabled", r.enabled);
    ReadSpells("spell_effects.death_ripple.spells", r.spells, "24");
    ReadInt("spell_effects.death_ripple.frames", r.frames, 1, 200);
    ReadInt("spell_effects.death_ripple.frame_ms", r.frameMs, 0, 1000);
    ReadInt("spell_effects.death_ripple.amplitude", r.amplitude, 0, 100);
    ReadInt("spell_effects.death_ripple.vertical_amplitude", r.vertical, 0, 100);
    ReadInt("spell_effects.death_ripple.wavelength", r.wavelength, 4, 1000);
    ReadInt("spell_effects.death_ripple.waves", r.waves, 0, 20);

    CloneSettings &k = clone;
    ReadBool("spell_effects.clone.enabled", k.enabled);
    ReadInt("spell_effects.clone.hue", k.hue, -1, 359);
    ReadInt("spell_effects.clone.hue_strength", k.hueStrength, 0, 100);
    ReadInt("spell_effects.clone.saturation", k.saturation, 0, 1000);
    ReadInt("spell_effects.clone.brightness", k.brightness, 0, 1000);

    RainbowSettings &w = rainbow;
    ReadBool("spell_effects.luck_rainbow.enabled", w.enabled);
    ReadInt("spell_effects.luck_rainbow.thickness", w.thickness, 3, 60);
    ReadInt("spell_effects.luck_rainbow.alpha", w.alpha, 5, 100);
    ReadInt("spell_effects.luck_rainbow.start_side", w.startSide, -1, 1);
    ReadInt("spell_effects.luck_rainbow.spread", w.spread, 0, 300);
    ReadInt("spell_effects.luck_rainbow.top_threshold", w.topThreshold, 0, 556);
    ReadInt("spell_effects.luck_rainbow.end_offset_x", w.endOffsetX, -300, 300);
    ReadInt("spell_effects.luck_rainbow.end_offset_y", w.endOffsetY, -300, 300);
    ReadInt("spell_effects.luck_rainbow.grow_frames", w.growFrames, 1, 200);
    ReadInt("spell_effects.luck_rainbow.hold_frames", w.holdFrames, 0, 200);
    ReadInt("spell_effects.luck_rainbow.fade_frames", w.fadeFrames, 0, 100);
    ReadInt("spell_effects.luck_rainbow.frame_ms", w.frameMs, 0, 1000);
    ReadBool("spell_effects.luck_rainbow.play_original", w.playOriginal);
}

// ------------------------------------------------------------------------------------------------
// Game state
// ------------------------------------------------------------------------------------------------
template <typename T> T &Field(const void *base, UINT offset)
{
    return *reinterpret_cast<T *>(reinterpret_cast<UINT_PTR>(base) + offset);
}

bool CodeMatches(UINT address, const UINT8 *bytes, size_t count)
{
    const UINT8 *code = reinterpret_cast<const UINT8 *>(address);
    for (size_t i = 0; i < count; ++i)
        if (code[i] != bytes[i])
            return false;
    return true;
}

// Calls (call rel32) from [start, start + size) to target.
INT32 CountCalls(UINT start, UINT size, UINT target)
{
    INT32 count = 0;
    for (UINT address = start; address + 5 <= start + size; ++address)
        if (ByteAt(address) == 0xE8 && address + 5 + UINT(IntAt(address + 1)) == target)
            ++count;
    return count;
}

// fld / fmul dword ptr [reg*4 + disp32]: the combat speed table read ERA_SystemOptionsExtension redirects.
bool SpeedTableReadMatches(UINT address)
{
    const UINT8 *code = reinterpret_cast<const UINT8 *>(address);
    const bool opcode = (code[0] == 0xD9 && code[1] == 0x04) || (code[0] == 0xD8 && code[1] == 0x0C);
    return opcode && (code[2] & 0xC7) == 0x85;
}

// ms times the combat speed factor, from the table the game itself uses for its bolts.
INT32 ScaledDelay(INT32 ms)
{
    if (ms <= 0)
        return 0;
    INT32 speed = IntAt(COMBAT_SPEED);
    const float *table = nullptr;
    if (SpeedTableReadMatches(DO_BOLT_SPEED_READ))
        table = *reinterpret_cast<float *const *>(DO_BOLT_SPEED_READ + 3);
    if (!table || speed < 0 || speed > 63)
    {
        table = reinterpret_cast<const float *>(COMBAT_SPEED_FACTORS);
        speed = Limit(speed, 0, 2);
    }
    float factor = table[speed];
    if (!(factor > 0.0f && factor <= 10.0f))
        factor = 1.0f;
    return (std::max)(1, Round(double(ms) * factor));
}

void Wait(INT32 ms)
{
    if (ms > 0)
        FASTCALL_1(void, DELAY_MS, ms);
}

bool IsQuickCombat(H3CombatManager *combat)
{
    return THISCALL_1(BOOL8, IS_QUICK_COMBAT, combat) != 0;
}

// Window shown, not a quick (hidden) battle, not finished.
bool CanAnimate(H3CombatManager *combat)
{
    return combat && !Field<INT32>(combat, CM_FINISHED) && Field<INT32>(combat, CM_VISIBLE) && !IsQuickCombat(combat);
}

// Arguments as the game passes them: (1,0,0,delay,1,1) for each animation picture, (0,0,0,delay,1,1) when the
// caller draws on the screen buffer itself before showing it, (1,0,0,0,1,0) for one clean picture.
void Redraw(H3CombatManager *combat, INT32 show, INT32 delayMs, INT32 wait)
{
    THISCALL_7(void, REDRAW, combat, show, 0, 0, delayMs, 1, wait);
}

// The battlefield part of the screen buffer. Battlefield coordinates (squares, castX, midX) count from the corner
// of the combat window; with HD mod the window sits inside a bigger screen and HD adds the offset inside the game's
// own drawing, so drawing straight on the screen buffer has to add it (as Combat_MvBattleErm does).
struct Area
{
    PUINT8 base = nullptr; // screen buffer at (left, top)
    INT32 left = 0, top = 0, width = 0, height = 0; // on the screen
    INT32 pitch = 0, pixelSize = 0;
    INT32 shiftX = 0, shiftY = 0; // battlefield point (0,0) relative to (left, top)
};

bool BattlefieldArea(H3CombatManager *combat, Area &area)
{
    H3WindowManager *windows = H3WindowManager::Get();
    H3LoadedPcx16 *screen = windows ? windows->screenPcx16 : nullptr;
    if (!screen || !screen->buffer || screen->width <= 0 || screen->height <= 0)
        return false;
    const INT32 pixelSize = screen->scanlineSize / screen->width;
    if (pixelSize != 2 && pixelSize != 4)
        return false;
    INT32 originX = 0, originY = 0;
    const H3BaseDlg *dlg = Field<const H3BaseDlg *>(combat, CM_DLG);
    if (dlg)
    {
        originX = dlg->GetX();
        originY = dlg->GetY();
    }
    const INT32 *rect = reinterpret_cast<const INT32 *>(BATTLE_RECT);
    const INT32 left = (std::max)(originX + rect[0], 0);
    const INT32 top = (std::max)(originY + rect[1], 0);
    const INT32 right = (std::min)(originX + rect[2] + 1, screen->width);
    const INT32 bottom = (std::min)(originY + rect[3] + 1, screen->height);
    if (right <= left || bottom <= top)
        return false;
    area.base = screen->buffer + top * screen->scanlineSize + left * pixelSize;
    area.left = left;
    area.top = top;
    area.width = right - left;
    area.height = bottom - top;
    area.pitch = screen->scanlineSize;
    area.pixelSize = pixelSize;
    area.shiftX = originX - left;
    area.shiftY = originY - top;
    return true;
}

void ShowArea(const Area &area)
{
    THISCALL_5(void, UPDATE_SCREEN, H3WindowManager::Get(), area.left, area.top, area.width, area.height);
}

// The same checks as the game: the group exists in activeGroups and has frames.
INT32 GroupFrames(const H3LoadedDef *def, INT32 group)
{
    if (!def || !def->groups || group < 0 || group >= def->groupsCount)
        return 0;
    if (def->activeGroups && !def->activeGroups[group])
        return 0;
    const H3LoadedDef::DefGroup *frames = def->groups[group];
    return frames ? frames->count : 0;
}

// A DEF picture at battlefield (x, y) (top left corner of the DEF), clipped to the battlefield, with the blitter the
// game uses for spell animations.
void DrawDef(const Area &area, H3LoadedDef *def, INT32 frame, INT32 x, INT32 y, bool mirror, bool transparent)
{
    THISCALL_15(void, DRAW_SPELL_EFFECT, def, 0, frame, 0, 0, def->widthDEF, def->heightDEF, area.base,
                x + area.shiftX, y + area.shiftY, area.width, area.height, area.pitch, mirror ? 1 : 0,
                transparent ? 1 : 0);
}

// The whole screen buffer, as the game itself hands it to its DEF drawing during a battle.
struct ScreenBuffer
{
    PUINT8 buffer = nullptr;
    INT32 width = 0, height = 0, pitch = 0;
};

bool GameScreen(ScreenBuffer &out)
{
    H3WindowManager *windows = H3WindowManager::Get();
    H3LoadedPcx16 *screen = windows ? windows->screenPcx16 : nullptr;
    if (!screen || !screen->buffer || screen->width <= 0 || screen->height <= 0)
        return false;
    out.buffer = screen->buffer;
    out.width = screen->width;
    out.height = screen->height;
    out.pitch = screen->scanlineSize;
    return true;
}

// A DEF picture at battlefield (x, y), drawn exactly the way the game draws its own battle pictures: the whole
// screen buffer and battlefield coordinates, without the combat window position. With HD mod (combat window in the
// middle of a bigger screen) HD moves these pictures with the window by itself. Adding the window position here
// as well (DrawDef, add_window_offset = 1) moved the rings a second time: the row started far right of and below
// the hero's hand and ran past the target.
void DrawRing(const ScreenBuffer &screen, H3LoadedDef *def, INT32 frame, INT32 x, INT32 y, bool mirror, bool transparent)
{
    THISCALL_15(void, DRAW_SPELL_EFFECT, def, 0, frame, 0, 0, def->widthDEF, def->heightDEF, screen.buffer, x, y,
                screen.width, screen.height, screen.pitch, mirror ? 1 : 0, transparent ? 1 : 0);
}

// Shows the battlefield-sized corner (0, 0) of the screen as well, for a layout where the screen update is moved by
// the combat window position too. Without such a layout the corner holds nothing new and showing it changes nothing.
void ShowCorner(const Area &area, const ScreenBuffer &screen)
{
    if (area.left == 0 && area.top == 0)
        return;
    const INT32 *rect = reinterpret_cast<const INT32 *>(BATTLE_RECT);
    const INT32 width = (std::min)(rect[2] - rect[0] + 1, screen.width);
    const INT32 height = (std::min)(rect[3] - rect[1] + 1, screen.height);
    if (width > 0 && height > 0)
        THISCALL_5(void, UPDATE_SCREEN, H3WindowManager::Get(), 0, 0, width, height);
}

// ------------------------------------------------------------------------------------------------
// Pixels the plugin writes itself (death ripple, luck rainbow)
// ------------------------------------------------------------------------------------------------
// The game draws the battlefield into the screen buffer at battlefield coordinates; with HD mod the combat window is
// shown inside a bigger screen. Where battlefield pixel (0, 0) ends up in the buffer has been seen both ways: at the
// corner of the buffer (the cold ray rings sit right drawn there, see DrawRing) and at the combat window position
// (Combat_MvBattleErm and Interface_SpellsDescription add it). The plugin does not guess: right after the game has
// drawn the battlefield into the buffer (drawFrame without showing it), the clean background picture drawFrame copies
// first (combatManager::m_saveScreenPostGrid, H3API drawBuffer) shows through almost everywhere. Of the two possible
// places, the one where more sample pixels equal the background is the battlefield.
struct BattleCanvas
{
    PUINT8 base = nullptr; // battlefield pixel (0, 0) in the screen buffer
    INT32 pitch = 0;
    INT32 pixelSize = 0;
    INT32 left = 0, top = 0, right = 0, bottom = 0; // the battlefield clipped to the buffer, battlefield coordinates
    INT32 offsetX = 0, offsetY = 0;                  // battlefield (0, 0) in the buffer
    INT32 matchesCorner = 0, matchesWindow = 0, samples = 0;
};

UINT ReadPixel(const UINT8 *p, INT32 size)
{
    return size == 2 ? *reinterpret_cast<const UINT16 *>(p) : *reinterpret_cast<const UINT32 *>(p);
}

void WritePixel(UINT8 *p, INT32 size, UINT value)
{
    if (size == 2)
        *reinterpret_cast<UINT16 *>(p) = UINT16(value);
    else
        *reinterpret_cast<UINT32 *>(p) = value;
}

// alpha 0..256 of `front` over `back`. 16 bit pixels are RGB565, 32 bit ones XRGB8888 (top byte kept from `back`).
UINT Blend(UINT back, UINT front, INT32 alpha, INT32 size)
{
    const INT32 rest = 256 - alpha;
    if (size == 2)
    {
        const UINT r = (((front >> 11) & 31) * alpha + ((back >> 11) & 31) * rest) >> 8;
        const UINT g = (((front >> 5) & 63) * alpha + ((back >> 5) & 63) * rest) >> 8;
        const UINT b = ((front & 31) * alpha + (back & 31) * rest) >> 8;
        return (r << 11) | (g << 5) | b;
    }
    const UINT r = (((front >> 16) & 255) * alpha + ((back >> 16) & 255) * rest) >> 8;
    const UINT g = (((front >> 8) & 255) * alpha + ((back >> 8) & 255) * rest) >> 8;
    const UINT b = ((front & 255) * alpha + (back & 255) * rest) >> 8;
    return (back & 0xFF000000u) | (r << 16) | (g << 8) | b;
}

UINT MakeColour(INT32 r, INT32 g, INT32 b, INT32 size)
{
    if (size == 2)
        return (UINT(r >> 3) << 11) | (UINT(g >> 2) << 5) | UINT(b >> 3);
    return (UINT(r) << 16) | (UINT(g) << 8) | UINT(b);
}

INT32 BackgroundMatches(const H3LoadedPcx16 *screen, const H3LoadedPcx16 *back, INT32 offsetX, INT32 offsetY,
                        INT32 pixelSize, INT32 &samples)
{
    const INT32 *rect = reinterpret_cast<const INT32 *>(BATTLE_RECT);
    INT32 matches = 0;
    samples = 0;
    for (INT32 y = rect[1] + 90; y <= rect[3] - 8; y += 23)
        for (INT32 x = rect[0] + 16; x <= rect[2] - 16; x += 37)
        {
            const INT32 sx = offsetX + x;
            const INT32 sy = offsetY + y;
            if (sx < 0 || sy < 0 || sx >= screen->width || sy >= screen->height || x >= back->width ||
                y >= back->height)
                continue;
            ++samples;
            const UINT8 *a = screen->buffer + sy * screen->scanlineSize + sx * pixelSize;
            const UINT8 *b = back->buffer + y * back->scanlineSize + x * pixelSize;
            if (ReadPixel(a, pixelSize) == ReadPixel(b, pixelSize))
                ++matches;
        }
    return matches;
}

// Call right after the game has drawn the battlefield into the buffer (Redraw with show = 0).
bool FindBattleCanvas(H3CombatManager *combat, BattleCanvas &canvas)
{
    H3WindowManager *windows = H3WindowManager::Get();
    const H3LoadedPcx16 *screen = windows ? windows->screenPcx16 : nullptr;
    if (!screen || !screen->buffer || screen->width <= 0 || screen->height <= 0)
        return false;
    const INT32 pixelSize = screen->scanlineSize / screen->width;
    if (pixelSize != 2 && pixelSize != 4)
        return false;
    INT32 originX = 0, originY = 0;
    const H3BaseDlg *dlg = Field<const H3BaseDlg *>(combat, CM_DLG);
    if (dlg)
    {
        originX = dlg->GetX();
        originY = dlg->GetY();
    }
    canvas.offsetX = 0;
    canvas.offsetY = 0;
    const H3LoadedPcx16 *back = combat->drawBuffer;
    if ((originX || originY) && back && back->buffer && back->width > 0 &&
        back->scanlineSize / back->width == pixelSize)
    {
        INT32 samplesWindow = 0;
        canvas.matchesCorner = BackgroundMatches(screen, back, 0, 0, pixelSize, canvas.samples);
        canvas.matchesWindow = BackgroundMatches(screen, back, originX, originY, pixelSize, samplesWindow);
        if (canvas.matchesWindow > canvas.matchesCorner)
        {
            canvas.offsetX = originX;
            canvas.offsetY = originY;
            canvas.samples = samplesWindow;
        }
    }
    const INT32 *rect = reinterpret_cast<const INT32 *>(BATTLE_RECT);
    canvas.pixelSize = pixelSize;
    canvas.pitch = screen->scanlineSize;
    canvas.base = screen->buffer + canvas.offsetY * screen->scanlineSize + canvas.offsetX * pixelSize;
    canvas.left = (std::max)(rect[0], -canvas.offsetX);
    canvas.top = (std::max)(rect[1], -canvas.offsetY);
    canvas.right = (std::min)(rect[2] + 1, screen->width - canvas.offsetX);
    canvas.bottom = (std::min)(rect[3] + 1, screen->height - canvas.offsetY);
    return canvas.right > canvas.left && canvas.bottom > canvas.top;
}

// Puts the battlefield on the screen: the rectangle at the combat window position and, with HD mod, the one at the
// corner as well (the same pair the cold ray shows, see ShowCorner): one of them is the battlefield, the other holds
// nothing new.
void ShowBattlefield(H3CombatManager *combat)
{
    H3WindowManager *windows = H3WindowManager::Get();
    const H3LoadedPcx16 *screen = windows ? windows->screenPcx16 : nullptr;
    if (!screen)
        return;
    INT32 originX = 0, originY = 0;
    const H3BaseDlg *dlg = Field<const H3BaseDlg *>(combat, CM_DLG);
    if (dlg)
    {
        originX = dlg->GetX();
        originY = dlg->GetY();
    }
    const INT32 *rect = reinterpret_cast<const INT32 *>(BATTLE_RECT);
    for (INT32 pass = 0; pass < 2; ++pass)
    {
        const INT32 x = pass ? 0 : originX;
        const INT32 y = pass ? 0 : originY;
        if (pass && !originX && !originY)
            break;
        const INT32 left = (std::max)(x + rect[0], 0);
        const INT32 top = (std::max)(y + rect[1], 0);
        const INT32 right = (std::min)(x + rect[2] + 1, screen->width);
        const INT32 bottom = (std::min)(y + rect[3] + 1, screen->height);
        if (right > left && bottom > top)
            THISCALL_5(void, UPDATE_SCREEN, windows, left, top, right - left, bottom - top);
    }
}

// ------------------------------------------------------------------------------------------------
// Where the spell leaves the caster
// ------------------------------------------------------------------------------------------------
struct CastContext
{
    bool active = false;
    INT32 spell = -1;
    INT32 casterKind = CASTER_HERO;
    INT32 side = 0;
    const H3CombatCreature *rippled = nullptr; // the stack Disrupting Ray has just made ripple
};

CastContext cast;
bool busy = false; // one of the plugin's animations is playing
// The stack whose melee strike or shot is running: its luck roll comes first in it (the game's own block or
// Combat_MvBattleErm's, which plays the same animation 18 on the same stack).
const H3CombatCreature *striking = nullptr;
bool rainbowOn = false; // set by Install: the luck rainbow and the two attack hooks

struct BusyGuard
{
    BusyGuard()
    {
        busy = true;
    }
    ~BusyGuard()
    {
        busy = false;
    }
};

bool IsHeroCaster(INT32 casterKind)
{
    return casterKind == CASTER_HERO || casterKind == CASTER_ARTIFACT;
}

// g_combatHeroSprites[town][female] = {DEF name, castX, castY, castFrame}, 16 bytes per row, read by castSpell
// through "mov eax, [edx + &table[0].castFrame]" at 0x5A051B (the same check Combat_MvBattleErm makes).
bool ReadHeroCastPoint(const UINT8 *hero, INT32 &castX, INT32 &castY)
{
    static const UINT8 MOV_EAX_EDX_DISP32[] = {0x8B, 0x82};
    if (!CodeMatches(CAST_FRAME_READ, MOV_EAX_EDX_DISP32, sizeof(MOV_EAX_EDX_DISP32)))
        return false;
    const UINT castFrameColumn = DwordAt(CAST_FRAME_READ + 2);
    const UINT8 *heroInfo = reinterpret_cast<const UINT8 *>(DwordAt(HERO_INFO_TABLE));
    const UINT8 *classes = reinterpret_cast<const UINT8 *>(DwordAt(HERO_CLASS_TABLE));
    if (castFrameColumn < 0x400000 || !heroInfo || !classes)
        return false;
    const INT32 heroId = *reinterpret_cast<const INT32 *>(hero + HERO_ID);
    const INT32 heroClass = *reinterpret_cast<const INT32 *>(hero + HERO_CLASS);
    if (heroId < 0 || heroId >= 1024 || heroClass < 0 || heroClass >= 64)
        return false;
    const INT32 female = *reinterpret_cast<const INT32 *>(heroInfo + heroId * 0x5C);
    const INT32 town = *reinterpret_cast<const INT32 *>(classes + heroClass * 0x40);
    const INT32 index = (female ? 1 : 0) + town * 2;
    if (index < 0 || index >= 18)
        return false;
    const INT32 x = IntAt(castFrameColumn - 8 + index * 0x10);
    const INT32 y = IntAt(castFrameColumn - 4 + index * 0x10);
    if (x < 0 || x > 400 || y < 0 || y > 400)
        return false;
    castX = x;
    castY = y;
    return true;
}

// castSpell's castX, castY for a hero:
//   left hero:  (castX - 43, castY - 19)
//   right hero: (heroDef[1]->width - castX + 693, castY - 19)
bool HeroHandPoint(H3CombatManager *combat, INT32 side, INT32 &x, INT32 &y)
{
    if (side < 0 || side > 1)
        return false;
    const UINT8 *hero = Field<const UINT8 *>(combat, CM_HERO + side * 4);
    const H3LoadedDef *def = Field<const H3LoadedDef *>(combat, CM_HERO_DEF + side * 4);
    if (!hero || !def)
        return false;
    INT32 castX = DEFAULT_CAST_X;
    INT32 castY = DEFAULT_CAST_Y;
    if (!ReadHeroCastPoint(hero, castX, castY))
        LogOnce(1, "Hand", "battle hero table not readable: the hand is taken as (96, 60) of the hero picture");
    if (side == 0)
        x = castX - 43;
    else
        x = def->widthDEF - castX + 693;
    y = castY - 19;
    return true;
}

void ApplyHandOffset(INT32 side, INT32 &x, INT32 &y)
{
    x += side == 0 ? settings.handOffsetX : -settings.handOffsetX;
    y += settings.handOffsetY;
}

// Where castSpell starts the spell: the hero's hand, or the middle of the acting stack for a creature.
bool CasterPoint(H3CombatManager *combat, INT32 &x, INT32 &y)
{
    if (IsHeroCaster(cast.casterKind))
    {
        if (!HeroHandPoint(combat, cast.side, x, y))
            return false;
        ApplyHandOffset(cast.side, x, y);
        return true;
    }
    const INT32 side = Field<INT32>(combat, CM_ACTING_SIDE);
    const INT32 slot = Field<INT32>(combat, CM_ACTING_SLOT);
    if (side < 0 || side > 1 || slot < 0 || slot >= SIDE_STACKS)
        return false;
    const H3CombatCreature *stack = reinterpret_cast<const H3CombatCreature *>(
        reinterpret_cast<UINT_PTR>(combat) + CM_STACKS + (side * SIDE_STACKS + slot) * ARMY_BYTES);
    x = stack->GetX();
    y = stack->GetY();
    return true;
}

// ------------------------------------------------------------------------------------------------
// Cold Ray, Disrupting Ray: a row of rings
// ------------------------------------------------------------------------------------------------
struct Point
{
    INT32 x, y;
};

// Ring centres from the hand to the target, about `spacing` apart. The last one is on the target; the first one is at
// the hand, or (startsAtHand false, as Heroes II does it) one step away from it.
std::vector<Point> RingCentres(const ColdRaySettings &s, INT32 fromX, INT32 fromY, INT32 toX, INT32 toY)
{
    const double dx = double(toX - fromX);
    const double dy = double(toY - fromY);
    const double distance = std::sqrt(dx * dx + dy * dy);
    const double skip = (std::min)(double(s.skipStart), distance);
    std::vector<Point> rings;
    if (distance - skip < 1.0)
        rings.push_back(Point{toX, toY});
    else
    {
        const double exact = (distance - skip) / double(s.spacing);
        const INT32 steps = Limit(s.startsAtHand ? Round(exact) : INT32(exact), 1, 200);
        for (INT32 i = s.startsAtHand ? 0 : 1; i <= steps; ++i)
        {
            const double part = (skip + (distance - skip) * double(i) / double(steps)) / distance;
            rings.push_back(Point{fromX + Round(dx * part), fromY + Round(dy * part)});
        }
    }
    return rings;
}

// The rings of a DEF. `what` names the effect in the log, `logBits` is the first of its LogOnce bits.
bool PlayRingRow(H3CombatManager *combat, const ColdRaySettings &s, LPCSTR what, UINT logBits, INT32 fromX,
                 INT32 fromY, INT32 toX, INT32 toY)
{
    char text[384];
    H3LoadedDef *def = H3LoadedDef::Load(s.def);
    if (!def)
    {
        std::snprintf(text, sizeof(text), "%s: DEF \"%s\" not found, not used", what, s.def);
        LogOnce(logBits, "RingRow", text);
        return false;
    }
    const INT32 frames = GroupFrames(def, 0);
    Area area;
    if (frames <= 0 || !BattlefieldArea(combat, area))
    {
        std::snprintf(text, sizeof(text), "%s: DEF \"%s\" has no frames in group 0 or the screen is not known", what,
                      s.def);
        LogOnce(logBits << 1, "RingRow", text);
        def->Dereference();
        return false;
    }
    ScreenBuffer screen;
    const bool haveScreen = GameScreen(screen);
    const bool windowOffset = s.addWindowOffset != FALSE;
    if (!windowOffset && !haveScreen)
    {
        std::snprintf(text, sizeof(text), "%s: the screen buffer is not known", what);
        LogOnce(logBits << 2, "RingRow", text);
        def->Dereference();
        return false;
    }

    // Moves the whole row (shift_x / shift_y), for fine tuning.
    fromX += s.shiftX;
    toX += s.shiftX;
    fromY += s.shiftY;
    toY += s.shiftY;
    const std::vector<Point> rings = RingCentres(s, fromX, fromY, toX, toY);

    const INT32 count = INT32(rings.size());
    const bool byDistance = s.sizeByDistance != FALSE;
    const bool growIn = s.growIn != FALSE;

    // The DEF frame (size) of each ring with size_by_distance: ring 0 (at the hand) the first frame, the last ring
    // (at the target) the last frame, the rings between them in proportion to their place on the line.
    std::vector<INT32> sizeFrame(size_t(count), frames - 1);
    if (count > 1)
        for (INT32 i = 0; i < count; ++i)
            sizeFrame[size_t(i)] =
                s.startsAtHand ? Limit(Round(double(frames - 1) * double(i) / double(count - 1)), 0, frames - 1)
                               : Limit((frames * i - 1) / count, 0, frames - 1); // DoBlast: (10 * i - 1) / rings

    // Ring i appears at picture (i / ringsPerStep) * spawnEvery.
    //   size_by_distance, grow_in = 0: it shows its own size at once.
    //   size_by_distance, grow_in = 1: it grows from the first frame up to its own size, one frame per picture.
    //   size_by_distance = 0 (old way): it plays all frames of the DEF where it appears.
    const INT32 lastAppears = ((count - 1) / s.ringsPerStep) * s.spawnEvery;
    INT32 total = 0;
    if (byDistance)
        total = lastAppears + (growIn ? frames : 1) + s.endHold;
    else
        total = lastAppears + frames + s.endHold;
    const bool mirror = s.mirrorLeft && toX < fromX;
    const INT32 halfW = def->widthDEF / 2;
    const INT32 halfH = def->heightDEF / 2;

    std::snprintf(text, sizeof(text),
                  "%s: spell %d, %d rings of \"%s\" (%d frames, %dx%d) from %d,%d to %d,%d; combat window at "
                  "%d,%d, screen %dx%d; %s; %s",
                  what, cast.spell, count, s.def, frames, INT32(def->widthDEF), INT32(def->heightDEF), fromX, fromY, toX,
                  toY, area.left + area.shiftX, area.top + area.shiftY, haveScreen ? screen.width : 0,
                  haveScreen ? screen.height : 0,
                  windowOffset ? "window position added by the plugin" : "drawn like the game",
                  byDistance ? (growIn ? "size by distance, growing in" : "size by distance") : "every ring grows");
    LogPlay(text);

    for (INT32 t = 0; t < total; ++t)
    {
        // The game's steps for a spell animation (0x496590): battlefield into the screen buffer with the frame
        // timing, the pictures on top, then the battlefield onto the screen.
        Redraw(combat, 0, s.frameMs, 1);
        BattlefieldArea(combat, area);
        if (!windowOffset)
            GameScreen(screen);
        for (INT32 i = 0; i < count; ++i)
        {
            const INT32 age = t - (i / s.ringsPerStep) * s.spawnEvery;
            if (age < 0)
                break; // the rings further on have not appeared yet
            if (s.ringLife > 0 && age >= s.ringLife)
                continue;
            INT32 frame = 0;
            if (byDistance)
                frame = growIn ? (std::min)(age, sizeFrame[size_t(i)]) : sizeFrame[size_t(i)];
            else
                frame = (std::min)(age, frames - 1);
            const INT32 x = rings[size_t(i)].x - halfW;
            const INT32 y = rings[size_t(i)].y - halfH;
            if (windowOffset)
                DrawDef(area, def, frame, x, y, mirror, s.transparent != FALSE);
            else
                DrawRing(screen, def, frame, x, y, mirror, s.transparent != FALSE);
        }
        ShowArea(area);
        if (!windowOffset)
            ShowCorner(area, screen);
    }
    Redraw(combat, 1, 0, 0);
    def->Dereference();
    return true;
}

// ------------------------------------------------------------------------------------------------
// Disrupting Ray: rings without a DEF
// ------------------------------------------------------------------------------------------------
struct RingPixel
{
    INT16 x, y;   // battlefield coordinates
    UINT16 alpha; // 0 .. 256
    UINT8 light;  // 0 .. 255: how far from the ring's colour towards white
};

// The pictures of ring_shape. A boomerang is a thick line across the ray with round ends, its elbow ahead and its arms
// swept back.
struct RingShape
{
    double elbow; // how round the elbow is: 0.2 two straight arms, 1 and more one smooth bow
    double tip;   // thickness of the arms' ends, part of that at the elbow
    double back;  // strength of the shadow at the rear edge, part of that at the front edge (1: the same all over)
};

constexpr RingShape SHAPES[] = {
    {0.0, 0.0, 1.0},   // 0 a ring (drawn by AddRing)
    {0.7, 0.85, 1.0},  // 1 boomerang
    {2.0, 0.6, 1.0},   // 2 bow, like a banana
    {0.7, 0.85, 0.35}, // 3 boomerang, dark in front and fading to the rear
    {2.0, 0.6, 0.35},  // 4 bow, dark in front and fading to the rear
};
static_assert(sizeof(SHAPES) / sizeof(SHAPES[0]) == LAST_SHAPE + 1, "ring_shape");

void AddPixel(std::vector<RingPixel> &out, const DisruptingSettings &s, const Point &centre, INT32 x, INT32 y,
              double cover, double light)
{
    RingPixel pixel;
    pixel.x = INT16(centre.x + x);
    pixel.y = INT16(centre.y + y);
    pixel.alpha = UINT16(Limit(Round(cover * double(s.shadow ? s.darkness : s.alpha) * 2.56), 0, 256));
    pixel.light = s.shadow ? UINT8(0) : UINT8(Limit(Round(light * 110.0), 0, 255));
    if (pixel.alpha)
        out.push_back(pixel);
}

// (dirX, dirY) is the way the ray goes, `size` the length across it, `line` the thickness.
void AddBoomerang(std::vector<RingPixel> &out, const DisruptingSettings &s, const Point &centre, double size,
                  double line, double dirX, double dirY)
{
    const RingShape &shape = SHAPES[s.shape];
    const double half = (std::max)(0.8, line / 2.0);
    const double arm = (std::max)(1.0, size / 2.0 - half * shape.tip); // the round ends belong to the length
    const double depth = size * double(s.flatness) / 100.0;            // from the elbow back to the arms' ends
    const double e = shape.elbow;
    const double bowEnd = std::sqrt(1.0 + e * e) - e;
    // The middle of the line as a chain of points from one end to the other, each with its half thickness there.
    constexpr INT32 PARTS = 16;
    double ahead[PARTS + 1], across[PARTS + 1], thick[PARTS + 1];
    for (INT32 i = 0; i <= PARTS; ++i)
    {
        const double t = double(2 * i - PARTS) / double(PARTS); // -1 .. 1
        across[i] = t * arm;
        ahead[i] = depth * (0.4 - (std::sqrt(t * t + e * e) - e) / bowEnd); // the picture's middle is on the point
        thick[i] = half * (1.0 - (1.0 - shape.tip) * t * t);
    }
    const INT32 reach = INT32(arm + depth + half + 2.0);
    for (INT32 y = -reach; y <= reach; ++y)
        for (INT32 x = -reach; x <= reach; ++x)
        {
            const double u = double(x) * dirX + double(y) * dirY;
            const double v = double(y) * dirX - double(x) * dirY;
            double outside = 1e9, side = 0.0; // pixels beyond the edge (< 0: inside); -1 rear edge .. 1 front edge
            for (INT32 i = 0; i < PARTS; ++i)
            {
                const double du = ahead[i + 1] - ahead[i], dv = across[i + 1] - across[i];
                const double k = (std::max)(
                    0.0, (std::min)(1.0, ((u - ahead[i]) * du + (v - across[i]) * dv) / (du * du + dv * dv)));
                const double pu = u - ahead[i] - k * du, pv = v - across[i] - k * dv;
                const double distance = std::sqrt(pu * pu + pv * pv);
                const double here = thick[i] + k * (thick[i + 1] - thick[i]);
                if (distance - here < outside)
                {
                    outside = distance - here;
                    side = (pu * dv - pv * du) / std::sqrt(du * du + dv * dv) / here;
                }
            }
            const double cover = (std::min)(1.0, 0.5 - outside);
            if (cover <= 0.0)
                continue;
            side = (std::max)(-1.0, (std::min)(1.0, side));
            const double strength = shape.back + (1.0 - shape.back) * (side + 1.0) / 2.0;
            AddPixel(out, s, centre, x, y, cover * strength, (std::min)(1.0, -outside / half));
        }
}

// One ring seen at an angle: an ellipse, narrow along (dirX, dirY).
void AddRing(std::vector<RingPixel> &out, const DisruptingSettings &s, const Point &centre, double size, double line,
             double dirX, double dirY)
{
    const double across = (std::max)(1.0, size / 2.0);
    const double along = (std::max)(1.0, across * double(s.flatness) / 100.0);
    const double half = line / 2.0;
    const INT32 reach = INT32(across + half + 2.0);
    for (INT32 y = -reach; y <= reach; ++y)
        for (INT32 x = -reach; x <= reach; ++x)
        {
            const double u = (double(x) * dirX + double(y) * dirY) / along;
            const double v = (double(y) * dirX - double(x) * dirY) / across;
            const double d = std::sqrt(u * u + v * v);
            if (d < 1e-6)
                continue;
            // Distance to the ellipse: |d - 1| over the steepness of d there.
            const double slope = std::sqrt(u * u / (along * along) + v * v / (across * across)) / d;
            const double distance = std::fabs(d - 1.0) / slope;
            // A colour: full up to the edge. A shadow: darkest in the middle, fading to both sides.
            const double cover =
                s.shadow ? 1.5 * (1.0 - distance / (half + 1.0)) : (std::min)(1.0, half + 0.5 - distance);
            if (cover > 0.0)
                AddPixel(out, s, centre, x, y, (std::min)(cover, 1.0), 1.0 - distance / (half + 0.5));
        }
}

// The ring row of PlayRingRow, drawn by the plugin: the same places and times, the size of a ring by its place.
bool PlayDrawnRings(H3CombatManager *combat, INT32 fromX, INT32 fromY, INT32 toX, INT32 toY)
{
    const DisruptingSettings &s = settings.disrupting;
    const ColdRaySettings &r = s.ray;
    fromX += r.shiftX;
    toX += r.shiftX;
    fromY += r.shiftY;
    toY += r.shiftY;
    const double dx = double(toX - fromX);
    const double dy = double(toY - fromY);
    const double distance = std::sqrt(dx * dx + dy * dy);
    // The size and the thickness grow on the way from the hand (part 0) to the target (1); the line of a small picture
    // gets thinner, but never thinner than 2 pixels.
    const auto sizeAt = [&](double part) { return s.sizeStart + (s.sizeEnd - s.sizeStart) * part; };
    const auto lineAt = [&](double part) {
        return (std::max)((std::min)(2.0, double(s.thickness)),
                          double(s.thickness) * sizeAt(part) / double((std::max)(s.sizeStart, s.sizeEnd)));
    };
    std::vector<Point> centres;
    if (s.gap > 0)
    {
        // Steps that grow with the pictures, counted from the target.
        double step = 0.0;
        for (double at = distance; centres.empty() || (at >= step && at >= r.skipStart && centres.size() < 200); at -= step)
        {
            const double part = distance > 0.0 ? at / distance : 1.0;
            centres.push_back({Round(fromX + dx * part), Round(fromY + dy * part)});
            step = (std::max)(3.0, lineAt(part) * (1.0 + double(s.gap) / 100.0));
        }
        std::reverse(centres.begin(), centres.end());
    }
    else
        centres = RingCentres(r, fromX, fromY, toX, toY);
    const INT32 count = INT32(centres.size());
    const bool turn = s.turn && distance > 0.0;
    const double dirX = turn ? dx / distance : dx < 0.0 ? -1.0 : 1.0; // not turned: mirrored, as in Heroes II
    const double dirY = turn ? dy / distance : 0.0;

    std::vector<RingPixel> pixels;
    std::vector<size_t> ends; // pixels of ring i: ends[i - 1] .. ends[i]
    for (INT32 i = 0; i < count; ++i)
    {
        const Point &centre = centres[size_t(i)];
        const double x = double(centre.x - fromX), y = double(centre.y - fromY);
        const double part = distance > 0.0 ? (std::min)(1.0, std::sqrt(x * x + y * y) / distance) : 1.0;
        (s.shape ? AddBoomerang : AddRing)(pixels, s, centre, sizeAt(part), lineAt(part), dirX, dirY);
        ends.push_back(pixels.size());
    }

    Redraw(combat, 0, r.frameMs, 1);
    BattleCanvas canvas;
    if (!FindBattleCanvas(combat, canvas))
    {
        LogOnce(0x800, "Disrupting", "disrupting ray: the screen layout is not known, the game's own ray is shown");
        return false;
    }
    UINT colour[256];
    for (INT32 i = 0; i < 256; ++i) // blending with black takes light away: a shadow
        colour[i] = s.shadow ? 0u : MakeColour(s.red + (255 - s.red) * i / 255, s.green + (255 - s.green) * i / 255,
                               s.blue + (255 - s.blue) * i / 255, canvas.pixelSize);

    char text[256];
    std::snprintf(text, sizeof(text),
                  "disrupting ray: spell %d, %d %s pictures (shape %d) drawn by the plugin from %d,%d to %d,%d; battlefield at %d,%d of "
                  "the buffer (background matches: corner %d, window %d of %d)",
                  cast.spell, count, s.shadow ? "shadow" : "coloured", s.shape, fromX, fromY, toX, toY,
                  canvas.offsetX, canvas.offsetY, canvas.matchesCorner, canvas.matchesWindow, canvas.samples);
    LogPlay(text);

    // Where pictures overlap only the strongest counts: standing close together they stay a shadow, not a black bar.
    const INT32 width = canvas.right - canvas.left;
    std::vector<RingPixel> strongest(size_t(width) * size_t(canvas.bottom - canvas.top));
    const INT32 total = ((count - 1) / r.ringsPerStep) * r.spawnEvery + 1 + r.endHold;
    for (INT32 t = 0; t < total; ++t)
    {
        if (t > 0)
            Redraw(combat, 0, r.frameMs, 1);
        std::memset(&strongest[0], 0, strongest.size() * sizeof(strongest[0]));
        for (INT32 i = 0; i < count; ++i)
        {
            const INT32 age = t - (i / r.ringsPerStep) * r.spawnEvery;
            if (age < 0)
                break;
            if (r.ringLife > 0 && age >= r.ringLife)
                continue;
            for (size_t k = i ? ends[size_t(i) - 1] : 0; k < ends[size_t(i)]; ++k)
            {
                const RingPixel &p = pixels[k];
                if (p.x < canvas.left || p.x >= canvas.right || p.y < canvas.top || p.y >= canvas.bottom)
                    continue;
                RingPixel &there = strongest[size_t(p.y - canvas.top) * size_t(width) + size_t(p.x - canvas.left)];
                if (p.alpha > there.alpha)
                    there = p;
            }
        }
        for (const RingPixel &p : strongest)
            if (p.alpha)
            {
                UINT8 *at = canvas.base + p.y * canvas.pitch + p.x * canvas.pixelSize;
                WritePixel(at, canvas.pixelSize,
                           Blend(ReadPixel(at, canvas.pixelSize), colour[p.light], p.alpha, canvas.pixelSize));
            }
        ShowBattlefield(combat);
    }
    Redraw(combat, 1, 0, 0);
    return true;
}

// ------------------------------------------------------------------------------------------------
// Disrupting Ray: the target ripples
// ------------------------------------------------------------------------------------------------
// Heroes II (combatManager::RippleCreature with its last argument 0). For i = 10, 12 .. 68:
//   swing = |20 - i % 40| - 10                      0, down to -10, up to 10, down to -10, back to about 0
//   size  = (0.05 * (7 - (i - 10) / 10) + 0.3) * swing      6, 5 and 4 pixels at the three turning points
//   row r from the top of the creature: n = 2 i - 5 - r; moved by trunc(size * wave(n)) pixels when n >= 0,
//   wave(n) = 2 * (sin((n % 62) / 20) - 0.5)        a row of arches, 62 pixels each
// So the wave starts at the head and runs 4 pixels down per picture. The pictures in the middle in which nothing moves
// (i = 30, 50) are left out, as there. 20 ms each in the code, but drawing surely added to that on the computers of
// the time (fheroes2 takes 1.5 s for the whole). Hence 40 ms.
// The battlefield is drawn anew for every picture. While the game draws the target (army::drawToBuffer), the plugin
// keeps the pixels that were there before, lets the game draw, takes every pixel that changed as the creature (its
// shadow and outline too) and puts it back moved. So stacks, obstacles and walls in front of the target stay in front.
struct Wobble
{
    const H3CombatCreature *target = nullptr; // nullptr = nothing ripples
    BattleCanvas canvas;
    INT32 step = 0;  // the i above
    INT32 moved = 0; // pixels of the creature in the last picture
};
Wobble wobble;

// How far row `row` of the creature (0 = its top) is moved in picture `step`.
INT32 WobbleShift(INT32 step, INT32 row, INT32 strength)
{
    const INT32 n = 2 * step - 5 - row;
    if (n < 0 || n >= 480)
        return 0;
    const INT32 swing = std::abs(20 - step % 40) - 10;
    // float, as there: the rows that end exactly on a whole pixel stay the same ones.
    const float size = float((double(7 - (step - 10) / 10) * double(0.05f) + double(0.3f)) * double(swing));
    const float wave = float((std::sin(double(n % 62) / 20.0) - 0.5) * 2.0);
    return INT32(double(wave) * double(size) * double(strength) / 100.0);
}

constexpr INT32 WOBBLE_LEFT = 300, WOBBLE_RIGHT = 300, WOBBLE_UP = 320, WOBBLE_DOWN = 160; // around drawToBuffer's x, y

// army::drawToBuffer(x, y, numBoxOnly)
void __stdcall DrawStackHook(HiHook *hook, H3CombatCreature *stack, INT32 x, INT32 y, INT32 numBoxOnly)
{
    if (!stack || stack != wobble.target)
    {
        THISCALL_4(void, hook->GetDefaultFunc(), stack, x, y, numBoxOnly);
        return;
    }
    const bool hideCount = settings.disrupting.hideCount != FALSE;
    if (numBoxOnly)
    {
        if (!hideCount)
            THISCALL_4(void, hook->GetDefaultFunc(), stack, x, y, numBoxOnly);
        return;
    }
    const BattleCanvas &c = wobble.canvas;
    const INT32 left = (std::max)(x - WOBBLE_LEFT, c.left), right = (std::min)(x + WOBBLE_RIGHT, c.right);
    const INT32 top = (std::max)(y - WOBBLE_UP, c.top), bottom = (std::min)(y + WOBBLE_DOWN, c.bottom);
    const INT32 width = right - left, height = bottom - top, size = c.pixelSize;
    static std::vector<UINT8> before;
    const size_t rowBytes = width > 0 ? size_t(width) * size : 0;
    UINT8 *const corner = c.base + top * c.pitch + left * size;
    if (width > 0 && height > 0)
    {
        before.resize(rowBytes * size_t(height));
        for (INT32 row = 0; row < height; ++row)
            std::memcpy(&before[row * rowBytes], corner + row * c.pitch, rowBytes);
    }

    UINT8 &moving = Field<UINT8>(stack, ST_MOVING);
    const UINT8 wasMoving = moving;
    if (hideCount)
        moving = 1; // only for this call: the game draws no creature count on a moving stack
    THISCALL_4(void, hook->GetDefaultFunc(), stack, x, y, numBoxOnly);
    moving = wasMoving;

    if (width <= 0 || height <= 0)
        return;
    static std::vector<UINT8> drawn;
    drawn.resize(rowBytes);
    INT32 head = -1; // the creature's top row
    for (INT32 row = 0; row < height; ++row)
    {
        UINT8 *const line = corner + row * c.pitch;
        const UINT8 *const old = &before[row * rowBytes];
        if (std::memcmp(line, old, rowBytes) == 0)
            continue;
        if (head < 0)
            head = row;
        const INT32 shift = WobbleShift(wobble.step, row - head, settings.disrupting.wobbleStrength);
        std::memcpy(&drawn[0], line, rowBytes);
        std::memcpy(line, old, rowBytes);
        for (INT32 column = 0; column < width; ++column)
        {
            const UINT value = ReadPixel(&drawn[size_t(column) * size], size);
            if (value == ReadPixel(old + column * size, size))
                continue;
            ++wobble.moved;
            const INT32 to = column + shift;
            if (to >= 0 && to < width)
                WritePixel(line + to * size, size, value);
        }
    }
}

bool PlayWobble(H3CombatManager *combat, const H3CombatCreature *target)
{
    const DisruptingSettings &s = settings.disrupting;
    Redraw(combat, 0, 0, 0);
    if (!FindBattleCanvas(combat, wobble.canvas))
    {
        LogOnce(0x1000, "Disrupting", "disrupting ray: the screen layout is not known, the target does not ripple");
        return false;
    }
    INT32 firstMoved = 0;
    const auto draw = [&](INT32 step, INT32 delayMs) {
        wobble.target = target;
        wobble.step = step;
        wobble.moved = 0;
        Redraw(combat, 0, delayMs, 1);
        wobble.target = nullptr;
    };
    for (INT32 step = 10; step < 70; step += 2)
    {
        if (step > 20 && step < 60 && step % 20 == 10)
            continue; // nothing is moved in these
        draw(step, s.wobbleMs);
        if (step == 10)
        {
            firstMoved = wobble.moved;
            char text[256];
            std::snprintf(text, sizeof(text),
                          "disrupting ray: the target at %d,%d ripples, %d pixels of it found; battlefield at %d,%d of "
                          "the buffer",
                          target->GetX(), target->GetY(), firstMoved, wobble.canvas.offsetX, wobble.canvas.offsetY);
            LogPlay(text);
            if (!firstMoved)
                break; // the stack is drawn some other way: do not wait for nothing
        }
        ShowBattlefield(combat);
    }
    if (firstMoved)
        Wait(ScaledDelay(s.wobbleHoldMs));
    Redraw(combat, 1, 0, 0);
    return firstMoved > 0;
}

// The living stack whose middle is the point castSpell aims at (target->midX(), target->midY()).
const H3CombatCreature *StackAtPoint(H3CombatManager *combat, INT32 x, INT32 y)
{
    for (INT32 i = 0; i < 2 * SIDE_STACKS; ++i)
    {
        const H3CombatCreature *stack = reinterpret_cast<const H3CombatCreature *>(
            reinterpret_cast<UINT_PTR>(combat) + CM_STACKS + i * ARMY_BYTES);
        if (Field<INT32>(stack, ST_COUNT) > 0 && stack->GetX() == x && stack->GetY() == y)
            return stack;
    }
    return nullptr;
}

// ------------------------------------------------------------------------------------------------
// Lightning: a bolt from the hand
// ------------------------------------------------------------------------------------------------
// doBolt(handleResets, sourceX, sourceY, destX, destY, splitFrequency, maxSplitLength, startThickness, endThickness,
//        color, angleDistortMin, angleDistortMax, segmentLength, drawsPerSegment, distortAlways, delay,
//        flashLighten). Chain Lightning calls it as (0, from, to, 0, 80, 9, 2, 0x131, 10, 80, segment,
//        (segment > 20) + 2, 0, 0, 0) with segment = distance / 10 limited to 8..30, waits 100 ms times the speed
//        factor and redraws. handleResets = 1 would also finish the acting stack's attack animation: not wanted here.
// drawBolt's white table (homm3-decomp DATA g_boltWhiteSpanColors, after the green one and before the spectrum):
// found by its bytes, as the address of data moves between game versions.
PUINT8 boltWhiteTable = nullptr;
constexpr UINT8 BOLT_TABLES[] = {
    0x98, 0xbc, 0x18, 0x7c, 0xd8, 0x7c, 0x24, 0xb4, 0x24, 0x0c, 0x84, 0x0c, 0x00, 0x60, 0x00, // green
    0xc0, 0xc0, 0xc0, 0xd0, 0xd0, 0xd0, 0xe0, 0xe0, 0xe0, 0xf0, 0xf0, 0xf0, 0xff, 0xff, 0xff, // white
    0xb4, 0x24, 0x24, 0xbc, 0x38, 0x38, 0xe0, 0x84, 0x2c, 0xec, 0xb8, 0x60, 0xf4, 0xd0, 0x7c, // spectrum...
};
constexpr size_t BOLT_WHITE_AT = 15;

PUINT8 FindBoltTable()
{
    const HMODULE game = GetModuleHandleA(nullptr);
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(game);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(reinterpret_cast<PUINT8>(game) + dos->e_lfanew);
    PUINT8 at = reinterpret_cast<PUINT8>(game);
    PUINT8 const end = at + nt->OptionalHeader.SizeOfImage;
    PUINT8 found = nullptr;
    INT32 matches = 0;
    while (at < end)
    {
        MEMORY_BASIC_INFORMATION info;
        if (!VirtualQuery(at, &info, sizeof(info)))
            break;
        PUINT8 const regionEnd = (std::min)(end, static_cast<PUINT8>(info.BaseAddress) + info.RegionSize);
        constexpr DWORD WRITE = PAGE_READWRITE | PAGE_EXECUTE_READWRITE;
        if (info.State == MEM_COMMIT && (info.Protect & WRITE) && !(info.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
        {
            for (PUINT8 p = at; p + sizeof(BOLT_TABLES) <= regionEnd; ++p)
                if (p[0] == BOLT_TABLES[0] && std::memcmp(p, BOLT_TABLES, sizeof(BOLT_TABLES)) == 0)
                {
                    found = p + BOLT_WHITE_AT;
                    ++matches;
                }
        }
        at = regionEnd;
    }
    return matches == 1 ? found : nullptr;
}

// While it lives, drawBolt's white table holds the given colours.
struct BoltTableSwap
{
    UINT8 saved[15] = {};
    bool active = false;
    explicit BoltTableSwap(const UINT8 (*steps)[3])
    {
        if (!steps || !boltWhiteTable)
            return;
        std::memcpy(saved, boltWhiteTable, sizeof(saved));
        std::memcpy(boltWhiteTable, steps, sizeof(saved));
        active = true;
    }
    ~BoltTableSwap()
    {
        if (active)
            std::memcpy(boltWhiteTable, saved, sizeof(saved));
    }
    BoltTableSwap(const BoltTableSwap &) = delete;
    BoltTableSwap &operator=(const BoltTableSwap &) = delete;
};

// doBolt's colour number for a json colour; `steps` gets the table colours when the white table is to be swapped.
INT32 BoltCode(const BoltColour &c, const UINT8 (*&steps)[3])
{
    steps = nullptr;
    if (!c.rgb)
        return c.code;
    if (settings.lightning.gradient && boltWhiteTable)
    {
        steps = c.steps;
        return BOLT_WHITE;
    }
    // One 16-bit pixel colour (5-6-5). The six numbers 300..305 mean tables, so they are stepped over.
    INT32 pixel = ((c.red >> 3) << 11) | ((c.green >> 2) << 5) | (c.blue >> 3);
    if (pixel >= BOLT_SPECTRUM && pixel <= BOLT_CHAIN)
        pixel = BOLT_CHAIN + 1;
    return pixel;
}

void DescribeBoltColour(const BoltColour &c, char *text, size_t size)
{
    if (!c.rgb)
        std::snprintf(text, size, "%d (the game's colour number)", c.code);
    else
        std::snprintf(text, size, "%d,%d,%d (%s)", c.red, c.green, c.blue,
                      !settings.lightning.gradient ? "one colour"
                      : boltWhiteTable             ? "gradient"
                                                   : "one colour, the bolt colour table was not found");
}

void PlayLightning(H3CombatManager *combat, INT32 fromX, INT32 fromY, INT32 toX, INT32 toY)
{
    const LightningSettings &s = settings.lightning;
    const double dx = double(toX - fromX);
    const double dy = double(toY - fromY);
    const INT32 segment = Limit(INT32(std::sqrt(dx * dx + dy * dy)) / 10, 8, 30);
    const UINT8(*steps)[3] = nullptr;
    const INT32 code = BoltCode(s.color, steps);

    char colour[96];
    DescribeBoltColour(s.color, colour, sizeof(colour));
    char text[256];
    std::snprintf(text, sizeof(text), "lightning: spell %d from %d,%d to %d,%d, colour %s, thickness %d -> %d",
                  cast.spell, fromX, fromY, toX, toY, colour, s.startThickness, s.endThickness);
    LogPlay(text);

    for (INT32 flash = 0; flash < s.flashes; ++flash)
    {
        {
            BoltTableSwap table(steps);
            THISCALL_18(void, DO_BOLT, combat, 0, fromX, fromY, toX, toY, s.forks, s.forkLength, s.startThickness,
                        s.endThickness, code, s.distortMin, s.distortMax, segment, (segment > 20) + 2, 0,
                        s.drawDelay, 0);
        }
        Wait(ScaledDelay(s.holdMs));
        Redraw(combat, 1, 0, 0); // takes the bolt off
        if (flash + 1 < s.flashes)
            Wait(ScaledDelay(s.gapMs));
    }
}

// ------------------------------------------------------------------------------------------------
// Death Ripple: the battlefield bends like water
// ------------------------------------------------------------------------------------------------
// One row of the saved picture, moved `shift` pixels to the right (left when negative); the uncovered edge repeats
// the edge pixel.
void ShiftRow(PUINT8 dst, const UINT8 *src, INT32 width, INT32 shift, INT32 pixelSize)
{
    shift = Limit(shift, -(width - 1), width - 1);
    if (shift > 0)
    {
        std::memcpy(dst + shift * pixelSize, src, size_t(width - shift) * pixelSize);
        for (INT32 x = 0; x < shift; ++x)
            std::memcpy(dst + x * pixelSize, src, pixelSize);
    }
    else if (shift < 0)
    {
        const INT32 left = -shift;
        std::memcpy(dst, src + left * pixelSize, size_t(width - left) * pixelSize);
        for (INT32 x = width - left; x < width; ++x)
            std::memcpy(dst + x * pixelSize, src + (width - 1) * pixelSize, pixelSize);
    }
    else
        std::memcpy(dst, src, size_t(width) * pixelSize);
}

void PlayRipple(H3CombatManager *combat)
{
    const RippleSettings &s = settings.ripple;
    Redraw(combat, 0, 0, 0); // the battlefield as it is now, into the buffer only
    BattleCanvas canvas;
    if (!FindBattleCanvas(combat, canvas))
    {
        LogOnce(8, "Ripple", "death ripple: the screen layout is not known, the wave is left out");
        return;
    }
    struct
    {
        PUINT8 base;
        INT32 pitch;
    } area = {canvas.base + canvas.top * canvas.pitch + canvas.left * canvas.pixelSize, canvas.pitch};
    const INT32 width = canvas.right - canvas.left;
    const INT32 height = canvas.bottom - canvas.top;
    const INT32 pixelSize = canvas.pixelSize;
    const size_t rowBytes = size_t(width) * pixelSize;

    // The picture of the battlefield; the wave moves its pixels and puts it back at the end.
    std::vector<UINT8> saved(rowBytes * size_t(height));
    for (INT32 row = 0; row < height; ++row)
        std::memcpy(&saved[row * rowBytes], area.base + row * area.pitch, rowBytes);

    char text[200];
    std::snprintf(text, sizeof(text),
                  "death ripple: spell %d, %d pictures, %dx%d, battlefield at %d,%d of the buffer (background "
                  "matches: corner %d, window %d of %d), %d bytes per pixel",
                  cast.spell, s.frames, width, height, canvas.offsetX, canvas.offsetY, canvas.matchesCorner,
                  canvas.matchesWindow, canvas.samples, pixelSize);
    LogPlay(text);

    std::vector<INT32> rowShift(height);
    std::vector<INT32> columnShift(width);
    for (INT32 f = 0; f < s.frames; ++f)
    {
        const double progress = (double(f) + 0.5) / double(s.frames);
        const double envelope = std::sin(PI * progress); // calm -> strongest -> calm
        const double phase = 2.0 * PI * double(s.waves) * progress;
        for (INT32 row = 0; row < height; ++row)
            rowShift[row] = Round(double(s.amplitude) * envelope *
                                  std::sin(2.0 * PI * double(row) / double(s.wavelength) - phase));
        if (s.vertical == 0)
        {
            for (INT32 row = 0; row < height; ++row)
                ShiftRow(area.base + row * area.pitch, &saved[row * rowBytes], width, rowShift[row], pixelSize);
        }
        else
        {
            for (INT32 column = 0; column < width; ++column)
                columnShift[column] = Round(double(s.vertical) * envelope *
                                            std::sin(2.0 * PI * double(column) / double(s.wavelength) - phase));
            for (INT32 row = 0; row < height; ++row)
            {
                PUINT8 dst = area.base + row * area.pitch;
                for (INT32 column = 0; column < width; ++column)
                {
                    const INT32 fromColumn = Limit(column - rowShift[row], 0, width - 1);
                    const INT32 fromRow = Limit(row - columnShift[column], 0, height - 1);
                    std::memcpy(dst + column * pixelSize, &saved[fromRow * rowBytes + fromColumn * pixelSize],
                                pixelSize);
                }
            }
        }
        ShowBattlefield(combat);
        Wait(ScaledDelay(s.frameMs));
    }

    for (INT32 row = 0; row < height; ++row)
        std::memcpy(area.base + row * area.pitch, &saved[row * rowBytes], rowBytes);
    ShowBattlefield(combat);
}

// ------------------------------------------------------------------------------------------------
// Good luck: the Heroes II rainbow
// ------------------------------------------------------------------------------------------------
// The shape follows the original game as measured by the fheroes2 project (Battle::Interface::RedrawActionLuck,
// "in the original game the threshold is about 140 pixels"). A band `thickness` pixels wide (15 in Heroes II) lands on
// the lucky stack at D (the middle of the stack moved by end_offset); L is the length of the rainbow.
//
// From the top (D lower than top_threshold): it leaves the top of the battlefield `ascend` pixels to one side of the
// stack, comes down in an arc that swings a little past the stack (`descend` pixels) and bends back onto it.
//   L = D.y - top,  ascend = (0.4845 L + 156.2) * spread%,  descend = max(1, 0.0342 L - 4.868),  bend = 0.8524 L + 17.7
//   sideways distance from the stack at depth y (0 at the top):
//     above the bend  (ascend + descend) * (0.84 s^2 + 0.16 s^10) - descend,   s = (bend - y) / bend
//     below the bend  descend * u^2 - descend,                                  u = (y - bend) / (L - bend)
//   The attacker's rainbow comes from the left, the defender's from the right; when there is no room on that side, from
//   the other one. It is drawn row by row, `thickness` pixels across each row.
// From the side (D higher up): it comes in from the edge of the battlefield on that side, rising 75 pixels above the
// stack and coming down onto it.
//   L = distance from the edge,  descend = max(1, 0.1233 L + 0.7555),  bend = 0.6498 L + 11.167 from the edge
//   height above the band's line at distance x from the edge:
//     before the bend (descend + 75) * s^2,                      s = (bend - x) / bend
//     after the bend  descend * (0.5 u^2 + 0.5 u^5),             u = (x - bend) / (L - bend)
//   with the band's top edge at max(10, D.y - descend) + that value; drawn column by column, `thickness` pixels down.
// Either way it appears from its start to the stack over grow_frames pictures, stays, and fades.
struct RainbowPixel
{
    INT16 x, y;     // battlefield coordinates
    UINT8 shade;    // 0 .. thickness - 1 across the band (0 = red side)
    UINT16 order;   // place along the rainbow: 0 at its start, 65535 at the stack
};

bool PlayRainbow(H3CombatManager *combat, const H3CombatCreature *target)
{
    const RainbowSettings &s = settings.rainbow;
    const INT32 *rect = reinterpret_cast<const INT32 *>(BATTLE_RECT);
    const INT32 left = rect[0], top = rect[1], right = rect[2], bottom = rect[3];
    if (right <= left || bottom <= top)
        return false;
    const INT32 thickness = s.thickness;
    const INT32 dX = Limit(target->GetX() + s.endOffsetX, left, right);
    const INT32 dY = Limit(target->GetY() + s.endOffsetY, top, bottom);

    // Heroes II: attacker from the left, defender from the right.
    bool fromRight = s.startSide == 0 ? Field<INT32>(target, ST_SIDE) == 1 : s.startSide > 0;
    const bool fromTop = dY > top + s.topThreshold;
    std::vector<RainbowPixel> pixels;

    if (fromTop)
    {
        const double length = double(dY - top);
        const double ascend = (0.4845 * length + 156.2) * double(s.spread) / 100.0;
        const double descend = (std::max)(1.0, 0.0342 * length - 4.868);
        const double bend = (std::min)(0.8524 * length + 17.7, length - 1.0);
        // No room on that side: the other side (only when the default side was taken).
        const double room = fromRight ? double(right - dX) : double(dX - left);
        if (s.startSide == 0 && room + thickness / 2 < ascend)
            fromRight = !fromRight;
        const double direction = fromRight ? 1.0 : -1.0;
        pixels.reserve(size_t(length + 1.0) * size_t(thickness));
        for (INT32 y = top; y <= dY; ++y)
        {
            const double depth = double(y - top);
            double offset;
            if (depth < bend && bend > 0.0)
            {
                const double k = (bend - depth) / bend;
                const double k2 = k * k;
                const double k10 = k2 * k2 * k2 * k2 * k2;
                offset = (ascend + descend) * (0.84 * k2 + 0.16 * k10) - descend;
            }
            else
            {
                const double u = length > bend ? (depth - bend) / (length - bend) : 1.0;
                offset = descend * u * u - descend;
            }
            const INT32 first = Round(double(dX) + direction * offset - double(thickness) / 2.0);
            const UINT16 order = UINT16(Limit(Round(depth / (length > 0.0 ? length : 1.0) * 65535.0), 0, 65535));
            for (INT32 k = 0; k < thickness; ++k)
            {
                const INT32 x = first + k;
                if (x < left || x > right)
                    continue;
                RainbowPixel pixel;
                pixel.x = INT16(x);
                pixel.y = INT16(y);
                pixel.shade = UINT8(fromRight ? k : thickness - 1 - k);
                pixel.order = order;
                pixels.push_back(pixel);
            }
        }
    }
    else
    {
        const INT32 edge = fromRight ? right : left;
        const double length = double(fromRight ? right - dX : dX - left);
        if (length < 1.0)
            return false;
        const double descend = (std::max)(1.0, 0.1233 * length + 0.7555);
        const double bend = (std::min)(0.6498 * length + 11.167, length - 1.0);
        const double rise = 75.0 * double(s.spread) / 100.0;
        const INT32 lineTop = (std::max)(top + 10, Round(double(dY) - descend));
        pixels.reserve(size_t(length + 1.0) * size_t(thickness));
        for (INT32 i = 0; i <= INT32(length); ++i)
        {
            const double along = double(i);
            double height;
            if (along < bend && bend > 0.0)
            {
                const double k = (bend - along) / bend;
                height = (descend + rise) * k * k;
            }
            else
            {
                const double u = length > bend ? (along - bend) / (length - bend) : 1.0;
                height = descend * (0.5 * u * u + 0.5 * u * u * u * u * u);
            }
            const INT32 x = fromRight ? edge - i : edge + i;
            const INT32 first = lineTop + Round(height);
            const UINT16 order = UINT16(Limit(Round(along / length * 65535.0), 0, 65535));
            for (INT32 k = 0; k < thickness; ++k)
            {
                const INT32 y = first + k;
                if (y < top || y > bottom || x < left || x > right)
                    continue;
                RainbowPixel pixel;
                pixel.x = INT16(x);
                pixel.y = INT16(y);
                pixel.shade = UINT8(k);
                pixel.order = order;
                pixels.push_back(pixel);
            }
        }
    }
    if (pixels.empty())
        return false;

    // First picture: the battlefield into the buffer with the frame timing, then the rainbow on it.
    Redraw(combat, 0, s.frameMs, 1);
    BattleCanvas canvas;
    if (!FindBattleCanvas(combat, canvas))
    {
        LogOnce(64, "Rainbow", "luck rainbow: the screen layout is not known, the game's own animation is shown");
        return false;
    }

    // Colours across the band: red .. violet, blended between seven anchors.
    static const UINT8 RAINBOW[7][3] = {{235, 40, 40},  {250, 140, 30}, {250, 230, 60}, {70, 200, 70},
                                        {60, 150, 245}, {80, 70, 210},  {160, 70, 210}};
    std::vector<UINT> colour(static_cast<size_t>(thickness));
    for (INT32 k = 0; k < thickness; ++k)
    {
        const double place = thickness > 1 ? double(k) * 6.0 / double(thickness - 1) : 0.0;
        const INT32 a = Limit(INT32(place), 0, 5);
        const double f = place - double(a);
        INT32 rgb[3];
        for (INT32 c = 0; c < 3; ++c)
            rgb[c] = Round(double(RAINBOW[a][c]) * (1.0 - f) + double(RAINBOW[a + 1][c]) * f);
        colour[size_t(k)] = MakeColour(rgb[0], rgb[1], rgb[2], canvas.pixelSize);
    }

    char text[256];
    std::snprintf(text, sizeof(text),
                  "luck rainbow: stack at %d,%d (side %d), lands at %d,%d, %s %s, %d pixels; battlefield at %d,%d "
                  "of the buffer (background matches: corner %d, window %d of %d)",
                  target->GetX(), target->GetY(), Field<INT32>(target, ST_SIDE), dX, dY,
                  fromTop ? "from the top," : "from the side,", fromRight ? "right" : "left", INT32(pixels.size()),
                  canvas.offsetX, canvas.offsetY, canvas.matchesCorner, canvas.matchesWindow, canvas.samples);
    LogPlay(text);

    const INT32 total = s.growFrames + s.holdFrames + s.fadeFrames;
    const INT32 fullAlpha = Limit(s.alpha * 256 / 100, 1, 256);
    for (INT32 f = 0; f < total; ++f)
    {
        if (f > 0)
            Redraw(combat, 0, s.frameMs, 1);
        double reach = 1.0;
        INT32 alpha = fullAlpha;
        if (f < s.growFrames)
            reach = double(f + 1) / double(s.growFrames);
        else if (f >= s.growFrames + s.holdFrames)
        {
            const INT32 k = f - s.growFrames - s.holdFrames + 1;
            alpha = fullAlpha * (s.fadeFrames + 1 - k) / (s.fadeFrames + 1);
        }
        const UINT32 limit = UINT32(reach * 65535.0 + 0.5);
        for (const RainbowPixel &p : pixels)
        {
            if (p.order > limit)
                break;
            if (p.x < canvas.left || p.x >= canvas.right || p.y < canvas.top || p.y >= canvas.bottom)
                continue;
            UINT8 *at = canvas.base + p.y * canvas.pitch + p.x * canvas.pixelSize;
            WritePixel(at, canvas.pixelSize,
                       Blend(ReadPixel(at, canvas.pixelSize), colour[p.shade], alpha, canvas.pixelSize));
        }
        ShowBattlefield(combat);
    }
    Redraw(combat, 1, 0, 0);
    return true;
}

// ------------------------------------------------------------------------------------------------
// Hooks
// ------------------------------------------------------------------------------------------------
// combatManager::castSpell: every cast goes through here (hero, AI, creatures, artifacts, ERM).
void __stdcall CastSpellHook(HiHook *hook, H3CombatManager *combat, INT32 spell, INT32 hex, INT32 casterKind,
                             INT32 hex2, INT32 mastery, INT32 power)
{
    const CastContext outer = cast;
    cast.active = true;
    cast.spell = spell;
    cast.casterKind = casterKind;
    cast.side = combat ? Field<INT32>(combat, CM_CURRENT_SIDE) : 0;
    cast.rippled = nullptr;
    THISCALL_7(void, hook->GetDefaultFunc(), combat, spell, hex, casterKind, hex2, mastery, power);
    cast = outer;
}

bool WantsColdRay(H3CombatManager *combat)
{
    return cast.active && !busy && settings.coldRay.enabled && settings.coldRay.spells.Has(cast.spell) &&
           CanAnimate(combat);
}

bool WantsDisruptingRay(H3CombatManager *combat)
{
    const ColdRaySettings &ray = settings.disrupting.ray;
    return cast.active && !busy && ray.enabled && ray.spells.Has(cast.spell) && CanAnimate(combat);
}

bool stackHookOn = false; // set by Install: army::drawToBuffer is hooked

// combatManager::shootAnimatedMissile(startX, startY, destX, destY, nsprites, angles, fileNames)
void __stdcall MissileHook(HiHook *hook, H3CombatManager *combat, INT32 startX, INT32 startY, INT32 destX,
                           INT32 destY, INT32 sprites, const float *angles, const char *const *fileNames)
{
    if (WantsColdRay(combat))
    {
        INT32 x = startX;
        INT32 y = startY;
        if (IsHeroCaster(cast.casterKind))
            ApplyHandOffset(cast.side, x, y);
        bool played;
        {
            BusyGuard guard;
            played = PlayRingRow(combat, settings.coldRay, "cold ray", 0x10000, x, y, destX, destY);
        }
        if (played)
            return;
    }
    else if (WantsDisruptingRay(combat))
    {
        const DisruptingSettings &s = settings.disrupting;
        INT32 x = startX;
        INT32 y = startY;
        if (IsHeroCaster(cast.casterKind))
            ApplyHandOffset(cast.side, x, y);
        BusyGuard guard;
        const bool played =
            (s.ray.def[0] && PlayRingRow(combat, s.ray, "disrupting ray", 0x100, x, y, destX, destY)) ||
            PlayDrawnRings(combat, x, y, destX, destY);
        if (!played)
            THISCALL_8(void, hook->GetDefaultFunc(), combat, startX, startY, destX, destY, sprites, angles, fileNames);
        if (s.wobble && stackHookOn)
        {
            const H3CombatCreature *target = StackAtPoint(combat, destX, destY);
            if (!target)
                LogOnce(0x2000, "Disrupting", "disrupting ray: no stack found at the end of the ray");
            else if (PlayWobble(combat, target))
                cast.rippled = target;
        }
        return;
    }
    THISCALL_8(void, hook->GetDefaultFunc(), combat, startX, startY, destX, destY, sprites, angles, fileNames);
}

bool lightningOn = false; // set by Install: Lightning Bolt from the hand is on and doBolt is the known code
bool boltOn = false;      // set by Install: doBolt is the known code (also for SE_PlayRay)

bool WantsLightning(H3CombatManager *combat, INT32 effect, const H3CombatCreature *target)
{
    if (!target || !cast.active || busy || !lightningOn)
        return false;
    const bool bolt = effect == MAGIC_LIGHTNING_BOLT && settings.lightning.spells.Has(cast.spell);
    const bool chain = effect == MAGIC_CHAIN_LIGHTNING_BOLT && cast.spell == SPELL_CHAIN_LIGHTNING &&
                       settings.lightning.chainLightning;
    return (bolt || chain) && CanAnimate(combat);
}

bool chainColourOn = false; // set by Install: doBolt is hooked for Chain Lightning's own bolts

// doBolt: Chain Lightning's bolts from stack to stack (castSpell passes colour 305) get the chain_color colour.
void __stdcall BoltHook(HiHook *hook, H3CombatManager *combat, INT32 handleResets, INT32 sourceX, INT32 sourceY,
                        INT32 destX, INT32 destY, INT32 splitFrequency, INT32 maxSplitLength, INT32 startThickness,
                        INT32 endThickness, INT32 color, INT32 angleDistortMin, INT32 angleDistortMax,
                        INT32 segmentLength, INT32 drawsPerSegment, INT32 distortAlways, INT32 delay,
                        INT32 flashLighten)
{
    const UINT8(*steps)[3] = nullptr;
    if (chainColourOn && !busy && cast.active && cast.spell == SPELL_CHAIN_LIGHTNING && color == BOLT_CHAIN)
    {
        color = BoltCode(settings.lightning.chainColor, steps);
        if (steps || color == BOLT_WHITE || color == BOLT_GREEN)
        {
            startThickness = (std::min)(startThickness, BOLT_TABLE_SPAN);
            endThickness = (std::min)(endThickness, BOLT_TABLE_SPAN);
        }
    }
    BoltTableSwap table(steps);
    THISCALL_18(void, hook->GetDefaultFunc(), combat, handleResets, sourceX, sourceY, destX, destY, splitFrequency,
                maxSplitLength, startThickness, endThickness, color, angleDistortMin, angleDistortMax, segmentLength,
                drawsPerSegment, distortAlways, delay, flashLighten);
}

// Good luck: animation 18 on the very stack whose strike or shot is running, and no spell cast inside it.
// The Fortune spell (one stack or many), !!BM:V18 and other plugins play the same number elsewhere: unchanged.
bool WantsRainbow(H3CombatManager *combat, INT32 effect, const H3CombatCreature *target)
{
    return rainbowOn && effect == MAGIC_FORTUNE && target && target == striking && !cast.active && !busy &&
           CanAnimate(combat);
}

// army::doAttack(target, direction): one melee strike (also a retaliation or a second strike).
INT32 __stdcall MeleeStrikeHook(HiHook *hook, H3CombatCreature *attacker, H3CombatCreature *target, INT32 direction)
{
    const H3CombatCreature *const outerStack = striking;
    const CastContext outerCast = cast; // a strike is no part of a spell, even if one started it
    striking = attacker;
    cast = CastContext();
    const INT32 result = THISCALL_3(INT32, hook->GetDefaultFunc(), attacker, target, direction);
    striking = outerStack;
    cast = outerCast;
    return result;
}

// army::rangeAttack(target): one shot.
void __stdcall RangeAttackHook(HiHook *hook, H3CombatCreature *attacker, H3CombatCreature *target)
{
    const H3CombatCreature *const outerStack = striking;
    const CastContext outerCast = cast;
    striking = attacker;
    cast = CastContext();
    THISCALL_2(void, hook->GetDefaultFunc(), attacker, target);
    striking = outerStack;
    cast = outerCast;
}

// combatManager::spellEffect(effect, target, delay, doWince): one spell animation on one stack.
void __stdcall SpellEffectHook(HiHook *hook, H3CombatManager *combat, INT32 effect, H3CombatCreature *target,
                               INT32 delay, INT32 doWince)
{
    // Disrupting Ray: the ripple took the place of the burst the spell plays on its target.
    if (cast.active && !busy && target && target == cast.rippled && !settings.disrupting.playOriginal &&
        effect == INT32(H3Spell::Get()[cast.spell].animationIndex))
    {
        cast.rippled = nullptr;
        return;
    }
    if (WantsRainbow(combat, effect, target))
    {
        bool played;
        {
            BusyGuard guard;
            played = PlayRainbow(combat, target);
        }
        if (played && !settings.rainbow.playOriginal)
            return;
    }
    if (WantsLightning(combat, effect, target))
    {
        INT32 x = 0;
        INT32 y = 0;
        if (CasterPoint(combat, x, y))
        {
            {
                BusyGuard guard;
                PlayLightning(combat, x, y, target->GetX(), target->GetY());
            }
            if (!settings.lightning.playOriginal)
                return;
        }
        else
            LogOnce(16, "Lightning", "lightning: the caster was not found, the game's own animation is shown");
    }
    THISCALL_5(void, hook->GetDefaultFunc(), combat, effect, target, delay, doWince);
}

// combatManager::showMassSpell(effected, effect, showWince): the DEF on every stack the spell hit.
void __stdcall MassSpellHook(HiHook *hook, H3CombatManager *combat, void *effected, INT32 effect, INT32 showWince)
{
    if (cast.active && !busy && settings.ripple.enabled && settings.ripple.spells.Has(cast.spell) &&
        CanAnimate(combat))
    {
        BusyGuard guard;
        PlayRipple(combat);
    }
    THISCALL_4(void, hook->GetDefaultFunc(), combat, effected, effect, showWince);
}

bool Near(float a, float b)
{
    return std::fabs(a - b) < 0.0005f;
}

// TPalette16::AdjustHSV: only the call with the clone's values (army::drawToBuffer) is changed.
void __stdcall AdjustHsvHook(HiHook *hook, void *palette, float hue, float hueAdjust, float saturation, float value)
{
    if (Near(hue, 0.67f) && Near(hueAdjust, 1.0f) && Near(saturation, 2.0f) && Near(value, 2.0f))
    {
        const CloneSettings &c = settings.clone;
        hue = c.hue < 0 ? 0.0f : float(c.hue) / 360.0f;
        hueAdjust = c.hue < 0 ? -1.0f : float(c.hueStrength) / 100.0f;
        saturation = float(c.saturation) / 100.0f;
        value = float(c.brightness) / 100.0f;
    }
    THISCALL_5(void, hook->GetDefaultFunc(), palette, hue, hueAdjust, saturation, value);
}

void LogSpells(LPCSTR name, BOOL enabled, const SpellList &spells, char *text, size_t size)
{
    size_t used = std::snprintf(text, size, "%s: %s, spells", name, enabled ? "on" : "off");
    for (const INT32 id : spells.ids)
        if (used < size)
            used += std::snprintf(text + used, size - used, " %d", id);
}

// ------------------------------------------------------------------------------------------------
// ERM functions: the plugin's pictures on demand. Pictures only: no damage, no spell, no sound, no message.
//   !!FU(SE_PlayRainbow):P(stack)/?(done);
//   !!FU(SE_PlayRay):P(kind)/(from)/(to)/?(done);
// ------------------------------------------------------------------------------------------------
constexpr INT32 RAY_COLD = 1;
constexpr INT32 RAY_LIGHTNING = 2;
constexpr INT32 RAY_DISRUPTING = 3;
constexpr INT32 FROM_LEFT_HERO = -1;  // the attacker's hero: its hand, as for its spells
constexpr INT32 FROM_RIGHT_HERO = -2; // the defender's hero

void ErmError(LPCSTR function, LPCSTR format, INT32 a = 0, INT32 b = 0)
{
    char detail[160];
    std::snprintf(detail, sizeof(detail), format, a, b);
    char text[224];
    std::snprintf(text, sizeof(text), "%s: %s", function, detail);
    Log("ERM", text);
}

// The battle, when it can show pictures now. A quick (hidden) battle shows nothing and says nothing.
H3CombatManager *ErmCombat(LPCSTR function)
{
    H3CombatManager *const combat = H3CombatManager::Get();
    if (!combat || !Field<const void *>(combat, CM_DLG) || Field<INT32>(combat, CM_FINISHED))
    {
        ErmError(function, "only in a battle");
        return nullptr;
    }
    if (busy)
    {
        ErmError(function, "another picture of the plugin is playing");
        return nullptr;
    }
    return CanAnimate(combat) ? combat : nullptr;
}

// A stack by its ERM number (side * 21 + slot, as !!BM#) with creatures in it.
const H3CombatCreature *ErmStack(LPCSTR function, H3CombatManager *combat, INT32 number)
{
    if (number < 0 || number >= 2 * SIDE_STACKS)
    {
        ErmError(function, "no such stack %d (0..41)", number);
        return nullptr;
    }
    const H3CombatCreature *const stack = reinterpret_cast<const H3CombatCreature *>(
        reinterpret_cast<UINT_PTR>(combat) + CM_STACKS + number * ARMY_BYTES);
    if (Field<INT32>(stack, ST_COUNT) <= 0)
    {
        ErmError(function, "stack %d has no creatures", number);
        return nullptr;
    }
    return stack;
}

// x1 stack (0..41); out x2 1 = drawn
void __stdcall PlayRainbowFunction(Era::TEvent *)
{
    constexpr LPCSTR FUNCTION = "SE_PlayRainbow";
    const INT32 number = Era::x[1];
    Era::x[2] = 0;
    H3CombatManager *const combat = ErmCombat(FUNCTION);
    if (!combat)
        return;
    const H3CombatCreature *const target = ErmStack(FUNCTION, combat, number);
    if (!target)
        return;
    BusyGuard guard;
    if (PlayRainbow(combat, target))
        Era::x[2] = 1;
    else
        ErmError(FUNCTION, "the battlefield is not known, nothing drawn");
}

// x1 kind (1 Cold Ray, 2 Lightning, 3 Disrupting Ray), x2 from (stack 0..41, or -1 / -2 the attacker's / the
// defender's hero), x3 to (stack 0..41); out x4 1 = drawn. The pictures and their json values are the spells' own;
// each starts at the middle of the stack (as castSpell does for a creature) and ends at the middle of the target.
void __stdcall PlayRayFunction(Era::TEvent *)
{
    constexpr LPCSTR FUNCTION = "SE_PlayRay";
    const INT32 kind = Era::x[1];
    const INT32 from = Era::x[2];
    const INT32 to = Era::x[3];
    Era::x[4] = 0;
    if (kind < RAY_COLD || kind > RAY_DISRUPTING)
    {
        ErmError(FUNCTION, "no such kind %d (1 cold ray, 2 lightning, 3 disrupting ray)", kind);
        return;
    }
    if (kind == RAY_LIGHTNING && !boltOn)
    {
        ErmError(FUNCTION, "lightning: doBolt is not the known code (see the Init lines)");
        return;
    }
    H3CombatManager *const combat = ErmCombat(FUNCTION);
    if (!combat)
        return;

    INT32 fromX = 0;
    INT32 fromY = 0;
    if (from == FROM_LEFT_HERO || from == FROM_RIGHT_HERO)
    {
        const INT32 side = from == FROM_LEFT_HERO ? 0 : 1;
        if (!HeroHandPoint(combat, side, fromX, fromY))
        {
            ErmError(FUNCTION, "side %d has no hero", side);
            return;
        }
        ApplyHandOffset(side, fromX, fromY);
    }
    else
    {
        const H3CombatCreature *const source = ErmStack(FUNCTION, combat, from);
        if (!source)
            return;
        fromX = source->GetX();
        fromY = source->GetY();
    }
    const H3CombatCreature *const target = ErmStack(FUNCTION, combat, to);
    if (!target)
        return;
    const INT32 toX = target->GetX();
    const INT32 toY = target->GetY();
    if (fromX == toX && fromY == toY)
    {
        ErmError(FUNCTION, "from and to are the same place (stacks %d and %d)", from, to);
        return;
    }

    char text[160];
    std::snprintf(text, sizeof(text), "SE_PlayRay: kind %d from %d (%d,%d) to stack %d (%d,%d)", kind, from, fromX,
                  fromY, to, toX, toY);
    LogPlay(text);

    BusyGuard guard;
    bool played = false;
    if (kind == RAY_COLD)
    {
        played = PlayRingRow(combat, settings.coldRay, "cold ray", 0x10000, fromX, fromY, toX, toY);
        Redraw(combat, 1, 0, 0); // castSpell draws the next picture itself; here the rings have to go
    }
    else if (kind == RAY_LIGHTNING)
    {
        PlayLightning(combat, fromX, fromY, toX, toY);
        played = true;
    }
    else
    {
        const DisruptingSettings &s = settings.disrupting;
        played = (s.ray.def[0] && PlayRingRow(combat, s.ray, "disrupting ray", 0x100, fromX, fromY, toX, toY)) ||
                 PlayDrawnRings(combat, fromX, fromY, toX, toY);
        if (s.ray.def[0])
            Redraw(combat, 1, 0, 0);
        if (played && s.wobble && stackHookOn)
            PlayWobble(combat, target);
    }
    if (played)
        Era::x[4] = 1;
    else
        ErmError(FUNCTION, "kind %d: nothing drawn (see the lines above)", kind);
}
} // namespace

void Install(PatcherInstance *patcher)
{
    static bool installed = false;
    if (installed || !patcher)
        return;
    installed = true;

    settings.Load();
    if (!settings.enabled)
    {
        Log("Init", "disabled (spell_effects.enabled = 0)");
        return;
    }

    // castSpell must be the function the plugin expects: it calls all three drawing functions.
    const INT32 missileCalls = CountCalls(CAST_SPELL, CAST_SPELL_SIZE, SHOOT_ANIMATED_MISSILE);
    const INT32 effectCalls = CountCalls(CAST_SPELL, CAST_SPELL_SIZE, SPELL_EFFECT_ON_STACK);
    const INT32 massCalls = CountCalls(CAST_SPELL, CAST_SPELL_SIZE, SHOW_MASS_SPELL);
    const bool boltKnown = SpeedTableReadMatches(DO_BOLT_SPEED_READ);
    boltOn = boltKnown;
    boltWhiteTable = FindBoltTable();
    char text[256];
    std::snprintf(text, sizeof(text),
                  "castSpell 0x%X calls: shootAnimatedMissile %d, spellEffect %d, showMassSpell %d; doBolt %s",
                  CAST_SPELL, missileCalls, effectCalls, massCalls, boltKnown ? "known" : "NOT the known code");
    Log("Init", text);

    const bool coldRay = settings.coldRay.enabled && missileCalls > 0;
    const bool disrupting = settings.disrupting.ray.enabled && missileCalls > 0;
    const bool lightning = settings.lightning.enabled && effectCalls > 0 && boltKnown;
    lightningOn = lightning;
    const bool ripple = settings.ripple.enabled && massCalls > 0;

    LogSpells("cold ray", coldRay, settings.coldRay.spells, text, sizeof(text));
    Log("Init", text);
    LogSpells("disrupting ray", disrupting, settings.disrupting.ray.spells, text, sizeof(text));
    Log("Init", text);
    LogSpells("lightning", lightning, settings.lightning.spells, text, sizeof(text));
    Log("Init", text);
    // Chain Lightning's own bolts: a colour other than the game's 305, and doBolt as the plugin knows it.
    const BoltColour &chain = settings.lightning.chainColor;
    const bool chainColour = (chain.rgb || chain.code != BOLT_CHAIN) && boltKnown && effectCalls > 0 &&
                             (ByteAt(DO_BOLT) == 0x55 || ByteAt(DO_BOLT) == 0xE9);
    {
        char hand[96];
        char chainText[96];
        DescribeBoltColour(settings.lightning.color, hand, sizeof(hand));
        DescribeBoltColour(chain, chainText, sizeof(chainText));
        std::snprintf(text, sizeof(text), "lightning colours: from the hand %s; Chain Lightning between stacks %s%s",
                      hand, chainText, chainColour ? "" : " (not changed: the game's own)");
        Log("Init", text);
    }
    LogSpells("death ripple", ripple, settings.ripple.spells, text, sizeof(text));
    Log("Init", text);

    // The clone tint: army::drawToBuffer calls AdjustHSV twice (Bloodlust red, Clone blue).
    const INT32 hsvCalls = CountCalls(DRAW_STACK, DRAW_STACK_SIZE, PALETTE_ADJUST_HSV);
    const bool clone = settings.clone.enabled && hsvCalls > 0;
    std::snprintf(text, sizeof(text), "clone colours: %s (drawToBuffer calls AdjustHSV %d times), hue %d, saturation %d, "
                  "brightness %d", clone ? "on" : "off", hsvCalls, settings.clone.hue, settings.clone.saturation,
                  settings.clone.brightness);
    Log("Init", text);
    if (clone)
        patcher->WriteHiHook(PALETTE_ADJUST_HSV, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(AdjustHsvHook));

    // Good luck: spellEffect(18, attacker) inside the strike or the shot; the same function lightning uses. Both
    // attack functions are hooked to know whose attack it is; each must start as the game's does ("push ebp") or
    // with another plugin's jump.
    const bool attacksHookable = (ByteAt(MELEE_STRIKE) == 0x55 || ByteAt(MELEE_STRIKE) == 0xE9) &&
                                 (ByteAt(RANGE_ATTACK) == 0x55 || ByteAt(RANGE_ATTACK) == 0xE9);
    bool rainbow = settings.rainbow.enabled && effectCalls > 0 && attacksHookable;
    if (rainbow)
    {
        rainbow = patcher->WriteHiHook(MELEE_STRIKE, SPLICE_, EXTENDED_, THISCALL_,
                                       reinterpret_cast<void *>(MeleeStrikeHook)) != nullptr;
        rainbow = rainbow && patcher->WriteHiHook(RANGE_ATTACK, SPLICE_, EXTENDED_, THISCALL_,
                                                  reinterpret_cast<void *>(RangeAttackHook)) != nullptr;
    }
    rainbowOn = rainbow;
    std::snprintf(text, sizeof(text),
                  "luck rainbow: %s (only for luck in a strike or a shot: the Fortune spell keeps its animation; "
                  "strike 0x%X calls spellEffect %d times, shot 0x%X %d times)",
                  rainbow ? "on" : settings.rainbow.enabled ? "OFF, the attack code is not the known one" : "off",
                  MELEE_STRIKE, CountCalls(MELEE_STRIKE, MELEE_STRIKE_SIZE, SPELL_EFFECT_ON_STACK), RANGE_ATTACK,
                  CountCalls(RANGE_ATTACK, RANGE_ATTACK_SIZE, SPELL_EFFECT_ON_STACK));
    Log("Init", text);

    if (chainColour)
        chainColourOn = patcher->WriteHiHook(DO_BOLT, SPLICE_, EXTENDED_, THISCALL_,
                                             reinterpret_cast<void *>(BoltHook)) != nullptr;

    if (!coldRay && !disrupting && !lightning && !ripple && !rainbow && !chainColourOn)
        return;
    // Also for the rainbow alone: a spell cast inside a strike is no luck.
    patcher->WriteHiHook(CAST_SPELL, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(CastSpellHook));
    if (coldRay || disrupting)
        patcher->WriteHiHook(SHOOT_ANIMATED_MISSILE, SPLICE_, EXTENDED_, THISCALL_,
                             reinterpret_cast<void *>(MissileHook));
    // The stack's drawing, for the ripple. A function starts with "push ebp", or with a jump: another plugin's hook.
    if (disrupting && settings.disrupting.wobble && effectCalls > 0 &&
        (ByteAt(DRAW_STACK) == 0x55 || ByteAt(DRAW_STACK) == 0xE9))
        stackHookOn = patcher->WriteHiHook(DRAW_STACK, SPLICE_, EXTENDED_, THISCALL_,
                                           reinterpret_cast<void *>(DrawStackHook)) != nullptr;
    if (disrupting)
        Log("Init", stackHookOn ? "disrupting ray: the target ripples" : "disrupting ray: no ripple on the target");
    if (lightning || rainbow || stackHookOn)
        patcher->WriteHiHook(SPELL_EFFECT_ON_STACK, SPLICE_, EXTENDED_, THISCALL_,
                             reinterpret_cast<void *>(SpellEffectHook));
    if (ripple)
        patcher->WriteHiHook(SHOW_MASS_SPELL, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(MassSpellHook));
}

void RegisterPlayFunctions()
{
    Era::RegisterHandler(PlayRainbowFunction, "SE_PlayRainbow");
    Era::RegisterHandler(PlayRayFunction, "SE_PlayRay");
}
} // namespace spell_effects
