#include "H2SpellEffects.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

// Heroes II style battle animations for three spells.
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
//   Lightning Bolt                  The game drops a lightning sprite on the target from above
//                                   (combatManager::spellEffect(1, target, 10, false)). The plugin draws a bolt
//                                   from the caster's hand to the target with the game's own bolt routine
//                                   (combatManager::doBolt, the one Chain Lightning uses between its targets).
//   Death Ripple                    Before the game shows its DEF on every stack (combatManager::showMassSpell),
//                                   the plugin bends the battlefield picture with a travelling wave.
//
// How the game casts (homm3-decomp src/spells.cpp, combatManager::castSpell):
//   castX, castY = the hand of the battle hero (table of the battle hero DEFs, see HeroHandPoint) or, for a
//                  creature caster, the middle of the acting stack;
//   the hero plays its casting frames, then the spell's own arm of the switch:
//     SPELL_ICE_BOLT:       shootAnimatedMissile(castX, castY, target->midX(), target->midY(), 5, angles, sprites)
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
// Before hooking, the plugin checks that castSpell really calls the three functions (call rel32 to each address).

namespace h2_spell_effects
{
namespace
{
constexpr LPCSTR LOG_SOURCE = "H2SpellEffects";

// ------------------------------------------------------------------------------------------------
// Game code and data
// ------------------------------------------------------------------------------------------------
constexpr UINT CAST_SPELL = 0x5A0140;             // castSpell(spell, hex, casterKind, hex2, mastery, power)
constexpr UINT CAST_SPELL_SIZE = 0x2A4F;
constexpr UINT SHOOT_ANIMATED_MISSILE = 0x467990; // shootAnimatedMissile(sx, sy, dx, dy, nsprites, angles, names)
constexpr UINT SPELL_EFFECT_ON_STACK = 0x4963C0;  // spellEffect(effect, army *target, delay, bool doWince)
constexpr UINT SHOW_MASS_SPELL = 0x5A6AD0;        // showMassSpell(bool (&effected)[2][20], effect, bool wince)
constexpr UINT DO_BOLT = 0x5A5F30;                // doBolt(17 arguments), see PlayLightning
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

// Hand of a battle hero when the table cannot be read (the original table holds 91..102 and 52..68).
constexpr INT32 DEFAULT_CAST_X = 96;
constexpr INT32 DEFAULT_CAST_Y = 60;

constexpr double PI = 3.14159265358979323846;

// ------------------------------------------------------------------------------------------------
// Settings (Lang/h2_spell_effects.json)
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
};

struct LightningSettings
{
    BOOL enabled = TRUE;
    SpellList spells;
    BOOL chainLightning = FALSE; // also start Chain Lightning from the hand
    INT32 color = 0x131;         // 305 = Chain Lightning colours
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

struct Settings
{
    BOOL enabled = TRUE;
    INT32 handOffsetX = 0; // towards the enemy
    INT32 handOffsetY = 0; // down
    ColdRaySettings coldRay;
    LightningSettings lightning;
    RippleSettings ripple;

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

void Settings::Load()
{
    ReadBool("h2_spell_effects.enabled", enabled);
    ReadInt("h2_spell_effects.hand_offset_x", handOffsetX, -200, 200);
    ReadInt("h2_spell_effects.hand_offset_y", handOffsetY, -200, 200);

    ColdRaySettings &c = coldRay;
    ReadBool("h2_spell_effects.cold_ray.enabled", c.enabled);
    ReadSpells("h2_spell_effects.cold_ray.spells", c.spells, "16");
    ReadText("h2_spell_effects.cold_ray.def", c.def, sizeof(c.def));
    ReadInt("h2_spell_effects.cold_ray.ring_spacing", c.spacing, 4, 400);
    ReadInt("h2_spell_effects.cold_ray.skip_start", c.skipStart, 0, 400);
    ReadInt("h2_spell_effects.cold_ray.spawn_every", c.spawnEvery, 1, 20);
    ReadInt("h2_spell_effects.cold_ray.rings_per_step", c.ringsPerStep, 1, 20);
    ReadInt("h2_spell_effects.cold_ray.frame_ms", c.frameMs, 0, 1000);
    ReadInt("h2_spell_effects.cold_ray.ring_life", c.ringLife, 0, 200);
    ReadInt("h2_spell_effects.cold_ray.end_hold", c.endHold, 0, 100);
    ReadBool("h2_spell_effects.cold_ray.transparent", c.transparent);
    ReadBool("h2_spell_effects.cold_ray.mirror_left", c.mirrorLeft);
    ReadBool("h2_spell_effects.cold_ray.size_by_distance", c.sizeByDistance);
    ReadBool("h2_spell_effects.cold_ray.grow_in", c.growIn);
    ReadBool("h2_spell_effects.cold_ray.add_window_offset", c.addWindowOffset);
    ReadInt("h2_spell_effects.cold_ray.shift_x", c.shiftX, -1000, 1000);
    ReadInt("h2_spell_effects.cold_ray.shift_y", c.shiftY, -1000, 1000);

    LightningSettings &l = lightning;
    ReadBool("h2_spell_effects.lightning.enabled", l.enabled);
    ReadSpells("h2_spell_effects.lightning.spells", l.spells, "17");
    ReadBool("h2_spell_effects.lightning.chain_lightning", l.chainLightning);
    ReadInt("h2_spell_effects.lightning.color", l.color, 0, 0xFFFF);
    ReadInt("h2_spell_effects.lightning.start_thickness", l.startThickness, 1, 30);
    ReadInt("h2_spell_effects.lightning.end_thickness", l.endThickness, 1, 30);
    ReadInt("h2_spell_effects.lightning.forks", l.forks, 0, 400);
    ReadInt("h2_spell_effects.lightning.fork_length", l.forkLength, 2, 400);
    ReadInt("h2_spell_effects.lightning.distort_min", l.distortMin, 0, 90);
    ReadInt("h2_spell_effects.lightning.distort_max", l.distortMax, 0, 90);
    ReadInt("h2_spell_effects.lightning.draw_delay", l.drawDelay, 0, 100);
    ReadInt("h2_spell_effects.lightning.hold_ms", l.holdMs, 0, 3000);
    ReadInt("h2_spell_effects.lightning.flashes", l.flashes, 1, 10);
    ReadInt("h2_spell_effects.lightning.gap_ms", l.gapMs, 0, 1000);
    ReadBool("h2_spell_effects.lightning.play_original", l.playOriginal);
    // The white and green colour tables of drawBolt cover spans of up to 10 pixels; the spectrum ones 15.
    const bool tabled = l.color == 0x12C || l.color == 0x12E || l.color == 0x12F || l.color == 0x130;
    if (tabled)
    {
        l.startThickness = (std::min)(l.startThickness, 10);
        l.endThickness = (std::min)(l.endThickness, 10);
    }

    RippleSettings &r = ripple;
    ReadBool("h2_spell_effects.death_ripple.enabled", r.enabled);
    ReadSpells("h2_spell_effects.death_ripple.spells", r.spells, "24");
    ReadInt("h2_spell_effects.death_ripple.frames", r.frames, 1, 200);
    ReadInt("h2_spell_effects.death_ripple.frame_ms", r.frameMs, 0, 1000);
    ReadInt("h2_spell_effects.death_ripple.amplitude", r.amplitude, 0, 100);
    ReadInt("h2_spell_effects.death_ripple.vertical_amplitude", r.vertical, 0, 100);
    ReadInt("h2_spell_effects.death_ripple.wavelength", r.wavelength, 4, 1000);
    ReadInt("h2_spell_effects.death_ripple.waves", r.waves, 0, 20);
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
// Where the spell leaves the caster
// ------------------------------------------------------------------------------------------------
struct CastContext
{
    bool active = false;
    INT32 spell = -1;
    INT32 casterKind = CASTER_HERO;
    INT32 side = 0;
};

CastContext cast;
bool busy = false; // one of the plugin's animations is playing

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
// Cold Ray: a row of rings
// ------------------------------------------------------------------------------------------------
struct Point
{
    INT32 x, y;
};

bool PlayColdRay(H3CombatManager *combat, INT32 fromX, INT32 fromY, INT32 toX, INT32 toY)
{
    const ColdRaySettings &s = settings.coldRay;
    char text[384];
    H3LoadedDef *def = H3LoadedDef::Load(s.def);
    if (!def)
    {
        std::snprintf(text, sizeof(text), "cold ray: DEF \"%s\" not found, the game's own missile is shown", s.def);
        LogOnce(2, "ColdRay", text);
        return false;
    }
    const INT32 frames = GroupFrames(def, 0);
    Area area;
    if (frames <= 0 || !BattlefieldArea(combat, area))
    {
        std::snprintf(text, sizeof(text), "cold ray: DEF \"%s\" has no frames in group 0 or the screen is not known",
                      s.def);
        LogOnce(4, "ColdRay", text);
        def->Dereference();
        return false;
    }
    ScreenBuffer screen;
    const bool haveScreen = GameScreen(screen);
    const bool windowOffset = s.addWindowOffset != FALSE;
    if (!windowOffset && !haveScreen)
    {
        LogOnce(32, "ColdRay", "cold ray: the screen buffer is not known, the game's own missile is shown");
        def->Dereference();
        return false;
    }

    // Moves the whole row (cold_ray.shift_x / shift_y), for fine tuning.
    fromX += s.shiftX;
    toX += s.shiftX;
    fromY += s.shiftY;
    toY += s.shiftY;

    // Ring centres from the hand to the target, both ends included, about `spacing` apart.
    const double dx = double(toX - fromX);
    const double dy = double(toY - fromY);
    const double distance = std::sqrt(dx * dx + dy * dy);
    const double skip = (std::min)(double(s.skipStart), distance);
    std::vector<Point> rings;
    if (distance - skip < 1.0)
        rings.push_back(Point{toX, toY});
    else
    {
        const INT32 steps = Limit(Round((distance - skip) / double(s.spacing)), 1, 200);
        for (INT32 i = 0; i <= steps; ++i)
        {
            const double part = (skip + (distance - skip) * double(i) / double(steps)) / distance;
            rings.push_back(Point{fromX + Round(dx * part), fromY + Round(dy * part)});
        }
    }

    const INT32 count = INT32(rings.size());
    const bool byDistance = s.sizeByDistance != FALSE;
    const bool growIn = s.growIn != FALSE;

    // The DEF frame (size) of each ring with size_by_distance: ring 0 (at the hand) the first frame, the last ring
    // (at the target) the last frame, the rings between them in proportion to their place on the line.
    std::vector<INT32> sizeFrame(size_t(count), frames - 1);
    if (count > 1)
        for (INT32 i = 0; i < count; ++i)
            sizeFrame[size_t(i)] = Limit(Round(double(frames - 1) * double(i) / double(count - 1)), 0, frames - 1);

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
                  "cold ray: spell %d, %d rings of \"%s\" (%d frames, %dx%d) from %d,%d to %d,%d; combat window at "
                  "%d,%d, screen %dx%d; %s; %s",
                  cast.spell, count, s.def, frames, INT32(def->widthDEF), INT32(def->heightDEF), fromX, fromY, toX,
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
// Lightning: a bolt from the hand
// ------------------------------------------------------------------------------------------------
// doBolt(handleResets, sourceX, sourceY, destX, destY, splitFrequency, maxSplitLength, startThickness, endThickness,
//        color, angleDistortMin, angleDistortMax, segmentLength, drawsPerSegment, distortAlways, delay,
//        flashLighten). Chain Lightning calls it as (0, from, to, 0, 80, 9, 2, 0x131, 10, 80, segment,
//        (segment > 20) + 2, 0, 0, 0) with segment = distance / 10 limited to 8..30, waits 100 ms times the speed
//        factor and redraws. handleResets = 1 would also finish the acting stack's attack animation: not wanted here.
void PlayLightning(H3CombatManager *combat, INT32 fromX, INT32 fromY, INT32 toX, INT32 toY)
{
    const LightningSettings &s = settings.lightning;
    const double dx = double(toX - fromX);
    const double dy = double(toY - fromY);
    const INT32 segment = Limit(INT32(std::sqrt(dx * dx + dy * dy)) / 10, 8, 30);

    char text[192];
    std::snprintf(text, sizeof(text), "lightning: spell %d from %d,%d to %d,%d, colour %d, thickness %d -> %d",
                  cast.spell, fromX, fromY, toX, toY, s.color, s.startThickness, s.endThickness);
    LogPlay(text);

    for (INT32 flash = 0; flash < s.flashes; ++flash)
    {
        THISCALL_18(void, DO_BOLT, combat, 0, fromX, fromY, toX, toY, s.forks, s.forkLength, s.startThickness,
                    s.endThickness, s.color, s.distortMin, s.distortMax, segment, (segment > 20) + 2, 0, s.drawDelay,
                    0);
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
    Area area;
    if (!BattlefieldArea(combat, area))
    {
        LogOnce(8, "Ripple", "death ripple: the screen layout is not known, the wave is left out");
        return;
    }
    const INT32 width = area.width;
    const INT32 height = area.height;
    const INT32 pixelSize = area.pixelSize;
    const size_t rowBytes = size_t(width) * pixelSize;

    // The picture the game shows now; the wave moves its pixels and puts it back at the end.
    std::vector<UINT8> saved(rowBytes * size_t(height));
    for (INT32 row = 0; row < height; ++row)
        std::memcpy(&saved[row * rowBytes], area.base + row * area.pitch, rowBytes);

    char text[160];
    std::snprintf(text, sizeof(text), "death ripple: spell %d, %d pictures, %dx%d at %d,%d, %d bytes per pixel",
                  cast.spell, s.frames, width, height, area.left, area.top, pixelSize);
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
        ShowArea(area);
        Wait(ScaledDelay(s.frameMs));
    }

    for (INT32 row = 0; row < height; ++row)
        std::memcpy(area.base + row * area.pitch, &saved[row * rowBytes], rowBytes);
    ShowArea(area);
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
    THISCALL_7(void, hook->GetDefaultFunc(), combat, spell, hex, casterKind, hex2, mastery, power);
    cast = outer;
}

bool WantsColdRay(H3CombatManager *combat)
{
    return cast.active && !busy && settings.coldRay.enabled && settings.coldRay.spells.Has(cast.spell) &&
           CanAnimate(combat);
}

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
            played = PlayColdRay(combat, x, y, destX, destY);
        }
        if (played)
            return;
    }
    THISCALL_8(void, hook->GetDefaultFunc(), combat, startX, startY, destX, destY, sprites, angles, fileNames);
}

bool WantsLightning(H3CombatManager *combat, INT32 effect, const H3CombatCreature *target)
{
    if (!target || !cast.active || busy || !settings.lightning.enabled)
        return false;
    const bool bolt = effect == MAGIC_LIGHTNING_BOLT && settings.lightning.spells.Has(cast.spell);
    const bool chain = effect == MAGIC_CHAIN_LIGHTNING_BOLT && cast.spell == SPELL_CHAIN_LIGHTNING &&
                       settings.lightning.chainLightning;
    return (bolt || chain) && CanAnimate(combat);
}

// combatManager::spellEffect(effect, target, delay, doWince): one spell animation on one stack.
void __stdcall SpellEffectHook(HiHook *hook, H3CombatManager *combat, INT32 effect, H3CombatCreature *target,
                               INT32 delay, INT32 doWince)
{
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

void LogSpells(LPCSTR name, BOOL enabled, const SpellList &spells, char *text, size_t size)
{
    size_t used = std::snprintf(text, size, "%s: %s, spells", name, enabled ? "on" : "off");
    for (const INT32 id : spells.ids)
        if (used < size)
            used += std::snprintf(text + used, size - used, " %d", id);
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
        Log("Init", "disabled (h2_spell_effects.enabled = 0)");
        return;
    }

    // castSpell must be the function the plugin expects: it calls all three drawing functions.
    const INT32 missileCalls = CountCalls(CAST_SPELL, CAST_SPELL_SIZE, SHOOT_ANIMATED_MISSILE);
    const INT32 effectCalls = CountCalls(CAST_SPELL, CAST_SPELL_SIZE, SPELL_EFFECT_ON_STACK);
    const INT32 massCalls = CountCalls(CAST_SPELL, CAST_SPELL_SIZE, SHOW_MASS_SPELL);
    const bool boltKnown = SpeedTableReadMatches(DO_BOLT_SPEED_READ);
    char text[256];
    std::snprintf(text, sizeof(text),
                  "castSpell 0x%X calls: shootAnimatedMissile %d, spellEffect %d, showMassSpell %d; doBolt %s",
                  CAST_SPELL, missileCalls, effectCalls, massCalls, boltKnown ? "known" : "NOT the known code");
    Log("Init", text);

    const bool coldRay = settings.coldRay.enabled && missileCalls > 0;
    const bool lightning = settings.lightning.enabled && effectCalls > 0 && boltKnown;
    const bool ripple = settings.ripple.enabled && massCalls > 0;

    LogSpells("cold ray", coldRay, settings.coldRay.spells, text, sizeof(text));
    Log("Init", text);
    LogSpells("lightning", lightning, settings.lightning.spells, text, sizeof(text));
    Log("Init", text);
    LogSpells("death ripple", ripple, settings.ripple.spells, text, sizeof(text));
    Log("Init", text);

    if (!coldRay && !lightning && !ripple)
        return;
    patcher->WriteHiHook(CAST_SPELL, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(CastSpellHook));
    if (coldRay)
        patcher->WriteHiHook(SHOOT_ANIMATED_MISSILE, SPLICE_, EXTENDED_, THISCALL_,
                             reinterpret_cast<void *>(MissileHook));
    if (lightning)
        patcher->WriteHiHook(SPELL_EFFECT_ON_STACK, SPLICE_, EXTENDED_, THISCALL_,
                             reinterpret_cast<void *>(SpellEffectHook));
    if (ripple)
        patcher->WriteHiHook(SHOW_MASS_SPELL, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(MassSpellHook));
}
} // namespace h2_spell_effects
