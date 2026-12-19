// Battle animations for ERM: DEF on hexes, DEF on stacks, free missiles, simultaneous stack and hero animations.
#include "MvCore.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace mvb
{
namespace
{
constexpr INT32 HEX_HEIGHT = 0x34;     // 52
constexpr INT32 HEX_CENTER_UP = 0x25;  // 0x496590 type 1: centre = square.y - 37
constexpr INT32 DEFAULT_FRAME_DELAY = 100;
constexpr INT32 DEFAULT_MISSILE_STEP = 40;  // 0x43F308: one step per 40 pixels
constexpr INT32 DEFAULT_MISSILE_DELAY = 33; // 0x43F392: 33 ms per step (times the combat speed factor)
constexpr INT32 RAY_STEP = 31;              // 0x467990: the animated missiles (Enchanters' ray) step 31 pixels
constexpr INT32 GROUP_STANDING = 2;
constexpr INT32 GROUP_HIT = 3;
constexpr INT32 HERO_GROUP_CAST = 4;
constexpr INT32 DEFAULT_CAST_CLIMAX = 5; // 0x63BD4C table, the same for every battle hero DEF

bool animating = false; // the functions below share game fields: no nesting

struct AnimGuard
{
    AnimGuard() { animating = true; }
    ~AnimGuard() { animating = false; }
};

std::vector<INT32> hexQueue;
std::vector<INT32> stackDefQueue;
struct StackAnimEntry
{
    INT32 id;
    INT32 group; // -1 = the group given to MVB_StackAnimPlay
};
std::vector<StackAnimEntry> stackAnimQueue;

INT32 Arg(INT32 n)
{
    return Era::x[n];
}

INT32 OrDefault(INT32 value, INT32 fallback)
{
    return value > 0 ? value : fallback;
}

void Error(const char *function, const char *what, const char *detail = nullptr)
{
    char text[512];
    if (detail)
        _snprintf_s(text, sizeof(text), _TRUNCATE, "%s: %s (%s)", function, what, detail);
    else
        _snprintf_s(text, sizeof(text), _TRUNCATE, "%s: %s", function, what);
    if (Era::ShowErmError)
        Era::ShowErmError(text);
}

INT32 GroupFrames(const H3LoadedDef *def, INT32 group)
{
    // The same checks as the game (0x5A6BD9): group exists in activeGroups and has frames.
    if (!def || !def->groups || group < 0 || group >= def->groupsCount)
        return 0;
    if (def->activeGroups && !def->activeGroups[group])
        return 0;
    const H3LoadedDef::DefGroup *frames = def->groups[group];
    return frames ? frames->count : 0;
}

H3LoadedDef *LoadDef(const char *function, INT32 nameArg)
{
    const char *name = ErmString(nameArg);
    if (!name)
    {
        Error(function, "DEF name is missing");
        return nullptr;
    }
    H3LoadedDef *def = H3LoadedDef::Load(name);
    if (!def)
    {
        Error(function, "DEF not found", name);
        return nullptr;
    }
    if (GroupFrames(def, 0) <= 0)
    {
        def->Dereference();
        Error(function, "DEF has no frames in group 0", name);
        return nullptr;
    }
    return def;
}

// The original spell animation table is in read-only memory (.rdata of HEROES3.EXE); WoG moves it, but write
// through VirtualProtect so it works either way.
void WriteInt(INT32 *where, INT32 value)
{
    DWORD oldProtect = 0;
    if (VirtualProtect(where, sizeof(INT32), PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        *where = value;
        VirtualProtect(where, sizeof(INT32), oldProtect, &oldProtect);
    }
}

// ------------------------------------------------------------------------------------------------
// Drawing DEF frames into the battle picture
// ------------------------------------------------------------------------------------------------
// The game's two DEF blitters share their arguments:
//   0x47BA90 (spell animations on hexes, as 0x496590 uses it), 0x47B610 (missiles, as 0x43F4AA uses it)
//   (group, frame, srcX, srcY, srcWidth, srcHeight, buffer, x, y, bufferWidth, bufferHeight, pitch, mirror, flag)
// The game hands over the whole screen buffer and battlefield coordinates (as squares give them), also when HD mod
// shows the combat window in the middle of a bigger screen: HD then moves the spell animations with the window by
// itself. Up to version 18 the plugin added the window position as well, so a DEF on a hex was moved twice and
// appeared far right of and below its hex (the same was found and fixed in Combat_SpellEffects' cold ray).
//
// Lang json mv_battle_erm.draw: hex_add_window (DEFs on hexes), missile_add_window (MVB_ missiles)
//   0 = draw exactly as the game does, 1 = the plugin adds the window position, -1 = find out before the first one.
constexpr UINT BLIT_SPELL = 0x47BA90;
constexpr UINT BLIT_MISSILE = 0x47B610;

struct DrawOptions
{
    INT32 hexAddWindow = 0;
    INT32 missileAddWindow = -1;
};

const DrawOptions &DrawSettings()
{
    static DrawOptions options;
    static bool loaded = false;
    if (!loaded)
    {
        loaded = true;
        bool found = false;
        INT32 value = EraJS::readInt("mv_battle_erm.draw.hex_add_window", found);
        if (found)
            options.hexAddWindow = value;
        value = EraJS::readInt("mv_battle_erm.draw.missile_add_window", found);
        if (found)
            options.missileAddWindow = value;
    }
    return options;
}

H3LoadedPcx16 *ScreenPicture(INT32 &pixelSize)
{
    H3LoadedPcx16 *screen = H3WindowManager::Get()->screenPcx16;
    if (!screen || !screen->buffer || screen->width <= 0 || screen->height <= 0)
        return nullptr;
    pixelSize = screen->scanlineSize / screen->width; // 2, or 4 in HD mod's 32-bit mode
    return screen;
}

// The game's way. As its own spell effects (0x494F30), nothing is drawn below the battlefield (the button panel).
void BlitAsGame(UINT blitter, H3LoadedDef *def, INT32 group, INT32 frame, INT32 x, INT32 y, bool mirror, INT32 flag)
{
    INT32 pixelSize = 0;
    H3LoadedPcx16 *screen = ScreenPicture(pixelSize);
    if (!screen)
        return;
    const INT32 bottom = reinterpret_cast<const INT32 *>(adr::BATTLE_RECT)[3];
    const INT32 height = (std::min)(INT32(def->heightDEF), bottom - y + 1);
    if (height <= 0)
        return;
    THISCALL_15(void, blitter, def, group, frame, 0, 0, def->widthDEF, height, screen->buffer, x, y, screen->width,
                screen->height, screen->scanlineSize, mirror ? 1 : 0, flag);
}

// With the window position. The buffer handed over is the battlefield part of the screen, so the blitter's own
// clipping keeps the picture inside the battlefield.
void BlitInWindow(H3CombatManager *combat, UINT blitter, H3LoadedDef *def, INT32 group, INT32 frame, INT32 x, INT32 y,
                  bool mirror, INT32 flag)
{
    INT32 pixelSize = 0;
    H3LoadedPcx16 *screen = ScreenPicture(pixelSize);
    if (!screen)
        return;
    INT32 originX, originY;
    BattleOrigin(combat, originX, originY);
    PUINT8 buffer = screen->buffer;
    INT32 width = screen->width;
    INT32 height = screen->height;
    x += originX;
    y += originY;

    const INT32 *rect = reinterpret_cast<const INT32 *>(adr::BATTLE_RECT);
    const INT32 left = (std::max)(originX + rect[0], 0);
    const INT32 top = (std::max)(originY + rect[1], 0);
    const INT32 right = (std::min)(originX + rect[2] + 1, screen->width);
    const INT32 bottom = (std::min)(originY + rect[3] + 1, screen->height);
    if ((pixelSize == 2 || pixelSize == 4) && right > left && bottom > top)
    {
        buffer += top * screen->scanlineSize + left * pixelSize;
        width = right - left;
        height = bottom - top;
        x -= left;
        y -= top;
    }
    THISCALL_15(void, blitter, def, group, frame, 0, 0, def->widthDEF, def->heightDEF, buffer, x, y, width, height,
                screen->scanlineSize, mirror ? 1 : 0, flag);
}

void DrawDefOnBattlefield(H3CombatManager *combat, UINT blitter, H3LoadedDef *def, INT32 group, INT32 frame, INT32 x,
                          INT32 y, bool mirror, INT32 flag, bool addWindow)
{
    if (addWindow)
        BlitInWindow(combat, blitter, def, group, frame, x, y, mirror, flag);
    else
        BlitAsGame(blitter, def, group, frame, x, y, mirror, flag);
}

// ---- Who adds the window position to a missile? ----
// Two things are looked at, in the screen buffer only (nothing of it is shown):
//   - where the game has put the battlefield: its clean background picture (combat->drawBuffer) is compared with the
//     buffer at the corner and at the window position;
//   - where the blitter really draws: a missile frame is drawn as the game does, and the pixels that changed are
//     counted at the place asked for and at that place plus the window position.
// The plugin adds the window position only when the battlefield is there and the blitter does not go there by itself.
INT32 BackgroundMatches(const H3LoadedPcx16 *screen, const H3LoadedPcx16 *back, INT32 offsetX, INT32 offsetY,
                        INT32 pixelSize)
{
    const INT32 *rect = reinterpret_cast<const INT32 *>(adr::BATTLE_RECT);
    INT32 matches = 0;
    for (INT32 y = rect[1] + 90; y <= rect[3] - 8; y += 23)
        for (INT32 x = rect[0] + 16; x <= rect[2] - 16; x += 37)
        {
            const INT32 sx = offsetX + x, sy = offsetY + y;
            if (sx < 0 || sy < 0 || sx >= screen->width || sy >= screen->height || x >= back->width ||
                y >= back->height)
                continue;
            if (std::memcmp(screen->buffer + sy * screen->scanlineSize + sx * pixelSize,
                            back->buffer + y * back->scanlineSize + x * pixelSize, pixelSize) == 0)
                ++matches;
        }
    return matches;
}

struct PixelCopy // a rectangle of the screen buffer as it was
{
    INT32 left, top, right, bottom;
    std::vector<UINT8> bytes;

    PixelCopy(const H3LoadedPcx16 *screen, INT32 pixelSize, INT32 x, INT32 y, INT32 w, INT32 h)
        : left((std::max)(x, 0)), top((std::max)(y, 0)), right((std::min)(x + w, screen->width)),
          bottom((std::min)(y + h, screen->height))
    {
        for (INT32 row = top; row < bottom && right > left; ++row)
        {
            const UINT8 *from = screen->buffer + row * screen->scanlineSize + left * pixelSize;
            bytes.insert(bytes.end(), from, from + (right - left) * pixelSize);
        }
    }
    INT32 Changed(const H3LoadedPcx16 *screen, INT32 pixelSize) const
    {
        INT32 changed = 0;
        size_t at = 0;
        for (INT32 row = top; row < bottom && right > left; ++row)
            for (INT32 x = left; x < right; ++x, at += pixelSize)
                if (std::memcmp(screen->buffer + row * screen->scanlineSize + x * pixelSize, &bytes[at], pixelSize))
                    ++changed;
        return changed;
    }
};

bool MissileAddsWindow(H3CombatManager *combat, H3LoadedDef *def, INT32 group, INT32 frame)
{
    const INT32 setting = DrawSettings().missileAddWindow;
    if (setting >= 0)
        return setting != 0;
    INT32 originX, originY;
    BattleOrigin(combat, originX, originY);
    if (!originX && !originY)
        return false; // the window is in the corner: both ways are the same
    static bool known = false, answer = true; // not known: as before version 19
    static INT32 knownX = 0, knownY = 0, tries = 0;
    if (knownX != originX || knownY != originY)
    {
        known = false;
        tries = 0;
        knownX = originX;
        knownY = originY;
    }
    if (known || tries >= 5)
        return known ? answer : true;
    ++tries;
    INT32 pixelSize = 0;
    Redraw(combat, 0, 0, 0, 0, 1, 0); // a fresh battlefield in the buffer
    H3LoadedPcx16 *screen = ScreenPicture(pixelSize);
    const H3LoadedPcx16 *back = combat->drawBuffer;
    if (!screen || (pixelSize != 2 && pixelSize != 4) || !back || !back->buffer || back->width <= 0 ||
        back->scanlineSize / back->width != pixelSize)
        return true;
    const INT32 atCorner = BackgroundMatches(screen, back, 0, 0, pixelSize);
    const INT32 atWindow = BackgroundMatches(screen, back, originX, originY, pixelSize);
    const INT32 *rect = reinterpret_cast<const INT32 *>(adr::BATTLE_RECT);
    const INT32 width = def->widthDEF, height = def->heightDEF;
    const INT32 x = (rect[0] + rect[2] - width) / 2, y = (rect[1] + rect[3] - height) / 2; // mid-battlefield
    const PixelCopy asked(screen, pixelSize, x, y, width, height);
    const PixelCopy moved(screen, pixelSize, x + originX, y + originY, width, height);
    BlitAsGame(BLIT_MISSILE, def, group, frame, x, y, false, 1);
    const INT32 changedAsked = asked.Changed(screen, pixelSize), changedMoved = moved.Changed(screen, pixelSize);
    if (changedAsked != changedMoved && atCorner != atWindow)
    {
        const bool battlefieldInWindow = atWindow > atCorner;
        const bool blitterMoves = changedMoved > changedAsked;
        answer = battlefieldInWindow && !blitterMoves;
        known = true;
    }
    Log("missile drawing: combat window at %d,%d; background matches: corner %d, window %d; a test frame changed %d "
        "pixels where asked, %d moved by the window -> %s",
        originX, originY, atCorner, atWindow, changedAsked, changedMoved,
        !known ? "not clear, the plugin adds the window position" : answer ? "the plugin adds the window position"
                                                                           : "drawn as the game does");
    Redraw(combat, 0, 0, 0, 0, 1, 0); // the test frame out of the buffer again
    return known ? answer : true;
}

void PlayStackSound(const H3CombatCreature *stack, INT32 group)
{
    UINT offset = 0;
    if (group == 0 || group == 20 || group == 21)
        offset = st::SOUND_MOVE;
    else if (group >= 11 && group <= 13)
        offset = st::SOUND_ATTACK;
    else if (group >= 14 && group <= 19)
        offset = st::SOUND_SHOT;
    else if (group == GROUP_HIT)
        offset = st::SOUND_HIT;
    else if (group == 4)
        offset = st::SOUND_DEFEND;
    else if (group == 5)
        offset = st::SOUND_DEATH;
    if (!offset)
        return;
    H3WavFile *wav = Field<H3WavFile *>(stack, offset);
    if (wav)
        THISCALL_2(void, 0x59A510, H3SoundManager::Get(), wav); // what the game does at 0x43F155
}

// List parameters: P(count)/(item 1)/.../(item 15). The count comes first because ERM passes 0 for every
// parameter left out, and 0 is a real hex and a real stack.
INT32 ListCount()
{
    return Arg(1) < 0 ? 0 : (std::min)(Arg(1), 15);
}

INT32 ListItem(INT32 i)
{
    return Arg(2 + i);
}

void AddUnique(std::vector<INT32> &list, INT32 value)
{
    if (std::find(list.begin(), list.end(), value) == list.end())
        list.push_back(value);
}

// ------------------------------------------------------------------------------------------------
// DEF on hexes
// ------------------------------------------------------------------------------------------------

// !!FU(MVB_HexDefAdd):P(count)/(hex1)/.../(hex15);   any number of calls, then MVB_HexDefPlay.
void __stdcall OnHexDefAdd(Era::TEvent *)
{
    for (INT32 i = 0; i < ListCount(); ++i)
        if (ListItem(i) >= 0 && ListItem(i) < HEXES)
            AddUnique(hexQueue, ListItem(i));
}

// !!FU(MVB_HexDefAddV):P(first v index)/(count);   hexes taken from v(first) .. v(first + count - 1)
void __stdcall OnHexDefAddV(Era::TEvent *)
{
    const INT32 first = Arg(1);
    const INT32 count = Arg(2);
    if (first < 1 || count <= 0 || first + count - 1 > 10000)
    {
        Error("MVB_HexDefAddV", "v index range must be within v1..v10000");
        return;
    }
    for (INT32 i = 0; i < count; ++i)
    {
        const INT32 hex = Era::v[first + i];
        if (hex >= 0 && hex < HEXES)
            AddUnique(hexQueue, hex);
    }
}

void __stdcall OnHexDefClear(Era::TEvent *)
{
    hexQueue.clear();
}

// !!FU(MVB_HexDefPlay):P^def^/(position)/(delay)/(mirror)/(transparent)/(dx)/(dy)/^sound^;
//   position 0 = stands on the hex, 1 = centred on the hex, 2 = left edge of the hex, 3 = battlefield corner (0,0)
//   delay = ms per frame (0 = 100), scaled by the combat speed option like every battle animation.
void __stdcall OnHexDefPlay(Era::TEvent *)
{
    std::vector<INT32> hexes;
    hexes.swap(hexQueue); // the list is used once, whatever happens below
    H3CombatManager *combat = Combat();
    if (!combat || animating || !CanAnimate(combat) || hexes.empty())
        return;
    H3LoadedDef *def = LoadDef("MVB_HexDefPlay", Arg(1));
    if (!def)
        return;
    AnimGuard guard;
    const INT32 position = Arg(2);
    const INT32 delay = OrDefault(Arg(3), DEFAULT_FRAME_DELAY);
    const bool mirror = Arg(4) != 0;
    const bool transparent = Arg(5) != 0;
    const INT32 dx = Arg(6);
    const INT32 dy = Arg(7);
    const INT32 width = def->widthDEF;
    const INT32 height = def->heightDEF;

    struct Point
    {
        INT32 x, y;
    };
    std::vector<Point> points;
    for (const INT32 hex : hexes)
    {
        const H3CombatSquare &square = Square(combat, hex);
        Point p;
        switch (position)
        {
        case 1: // 0x496590 type 1
            p.x = square.x - width / 2;
            p.y = square.y - height / 2 - HEX_CENTER_UP;
            break;
        case 2: // 0x496590 type 4
            p.x = square.left;
            p.y = square.top + HEX_HEIGHT - height;
            break;
        case 3:
            p.x = 0;
            p.y = 0;
            break;
        default: // 0x496590 type 0
            p.x = square.x - width / 2;
            p.y = square.top + HEX_HEIGHT - height;
            break;
        }
        p.x += dx;
        p.y += dy;
        points.push_back(p);
    }

    const bool addWindow = DrawSettings().hexAddWindow != 0;
    const INT32 frames = GroupFrames(def, 0);
    static INT32 logged = 0;
    if (logged < 5)
    {
        ++logged;
        INT32 originX, originY;
        BattleOrigin(combat, originX, originY);
        Log("hex DEF: %s, %d frames, %dx%d, position %d, hex %d at %d,%d -> picture at %d,%d; combat window at %d,%d; %s",
            def->GetName(), frames, width, height, position, hexes[0], INT32(Square(combat, hexes[0]).x),
            INT32(Square(combat, hexes[0]).y), points[0].x, points[0].y, originX, originY,
            addWindow ? "the plugin adds the window position" : "drawn as the game does");
    }
    PlaySoundName(ErmString(Arg(8)));
    for (INT32 frame = 0; frame < frames; ++frame)
    {
        // The game's own steps (0x4966DD): battlefield into the screen buffer with frame timing, the DEF on top,
        // then the battlefield rectangle onto the screen.
        Redraw(combat, 0, 0, 0, delay, 1, 1);
        for (const Point &p : points)
            DrawDefOnBattlefield(combat, BLIT_SPELL, def, 0, frame, p.x, p.y, mirror, transparent ? 1 : 0, addWindow);
        ShowBattlefield(combat);
    }
    Redraw(combat, 1, 0, 0, 0, 1, 0);
    def->Dereference();
}

// ------------------------------------------------------------------------------------------------
// DEF on stacks (the game's own spell animation drawing: 2-hex stacks centred, left-looking stacks mirrored)
// ------------------------------------------------------------------------------------------------

// !!FU(MVB_StackDefAdd):P(count)/(stack1)/.../(stack15);   stack = 0..41 (side * 21 + index, as !!BM)
void __stdcall OnStackDefAdd(Era::TEvent *)
{
    for (INT32 i = 0; i < ListCount(); ++i)
        if (ListItem(i) >= 0 && ListItem(i) < STACK_IDS)
            AddUnique(stackDefQueue, ListItem(i));
}

// !!FU(MVB_StackDefAddSide):P(side);   every living stack of side 0 or 1, -1 = both sides
void __stdcall OnStackDefAddSide(Era::TEvent *)
{
    H3CombatManager *combat = Combat();
    if (!combat)
        return;
    for (INT32 id = 0; id < STACK_IDS; ++id)
        if ((Arg(1) < 0 || id / SIDE_STACKS == Arg(1)) && LiveStack(combat, id))
            AddUnique(stackDefQueue, id);
}

void __stdcall OnStackDefClear(Era::TEvent *)
{
    stackDefQueue.clear();
}

// Plays a DEF on several stacks at once with the game's own per-stack magic animation drawing.
// The stack drawing (0x43E4B5) draws combat->MAGIC_DEF frame MAGIC_FRAME on every stack with MAGIC_TARGET set,
// positioned by MagicAni[MAGIC_ID].Type and mirrored for stacks that look left. Entry 0 is borrowed for the type.
void PlayDefOnStacksNow(H3CombatManager *combat, H3LoadedDef *def, H3CombatCreature *const *stacks, INT32 count,
                        INT32 position, INT32 delay, bool showHit, bool transparent, const char *sound)
{
    AnimGuard guard;
    INT32 *const magicType = reinterpret_cast<INT32 *>(DwordAt(adr::MAGIC_TYPE_OPERAND)); // &MagicAni[0].Type
    void *const oldDef = Field<void *>(combat, cm::MAGIC_DEF);
    const INT32 oldId = Field<INT32>(combat, cm::MAGIC_ID);
    const INT32 oldFrame = Field<INT32>(combat, cm::MAGIC_FRAME);
    const INT32 oldType = *magicType;
    WriteInt(magicType, (position & 0xF) | (transparent ? 0x100 : 0));
    Field<void *>(combat, cm::MAGIC_DEF) = def;
    Field<INT32>(combat, cm::MAGIC_ID) = 0;

    const INT32 frames = GroupFrames(def, 0);
    std::vector<INT32> hitFrames(count, 0);
    INT32 total = frames;
    for (INT32 i = 0; i < count; ++i)
    {
        Field<UINT8>(stacks[i], st::MAGIC_TARGET) = 1;
        if (showHit && Field<INT32>(stacks[i], st::ANIM) != GROUP_HIT)
        {
            hitFrames[i] = GroupFrames(Field<H3LoadedDef *>(stacks[i], st::DEF), GROUP_HIT);
            if (hitFrames[i] > 0)
            {
                Field<INT32>(stacks[i], st::ANIM) = GROUP_HIT;
                Field<INT32>(stacks[i], st::FRAME) = 0;
                total = (std::max)(total, hitFrames[i]);
            }
        }
    }
    PlaySoundName(sound);
    for (INT32 t = 0; t < total; ++t)
    {
        for (INT32 i = 0; i < count; ++i)
        {
            if (t >= frames)
                Field<UINT8>(stacks[i], st::MAGIC_TARGET) = 0;
            if (hitFrames[i] > 0)
            {
                if (t < hitFrames[i])
                    Field<INT32>(stacks[i], st::FRAME) = t;
                else if (Field<INT32>(stacks[i], st::ANIM) == GROUP_HIT)
                {
                    Field<INT32>(stacks[i], st::ANIM) = GROUP_STANDING;
                    Field<INT32>(stacks[i], st::FRAME) = 0;
                }
            }
        }
        Field<INT32>(combat, cm::MAGIC_FRAME) = (std::min)(t, frames - 1);
        Redraw(combat, 1, 0, 0, delay, 1, 1);
    }
    for (INT32 i = 0; i < count; ++i)
    {
        Field<UINT8>(stacks[i], st::MAGIC_TARGET) = 0;
        if (hitFrames[i] > 0 && Field<INT32>(stacks[i], st::ANIM) == GROUP_HIT)
        {
            Field<INT32>(stacks[i], st::ANIM) = GROUP_STANDING;
            Field<INT32>(stacks[i], st::FRAME) = 0;
        }
    }
    Field<void *>(combat, cm::MAGIC_DEF) = oldDef;
    Field<INT32>(combat, cm::MAGIC_ID) = oldId;
    Field<INT32>(combat, cm::MAGIC_FRAME) = oldFrame;
    WriteInt(magicType, oldType);
    Redraw(combat, 1, 0, 0, 0, 1, 0);
}

// !!FU(MVB_StackDefPlay):P^def^/(position)/(delay)/(show hit)/(transparent)/^sound^;
//   position: the game's spell animation types: 0 = on the ground under the stack, 1 = centred on the creature,
//             2 = above the creature, 3 = the game's type 3
//   show hit = 1: the stacks play their "getting hit" animation at the same time (as BM:V / 0x4963C0 does)
void __stdcall OnStackDefPlay(Era::TEvent *)
{
    std::vector<INT32> ids;
    ids.swap(stackDefQueue);
    H3CombatManager *combat = Combat();
    if (!combat || animating || !CanAnimate(combat) || ids.empty())
        return;
    if (!(hookBits & HOOK_MAGIC_TYPE))
    {
        Error("MVB_StackDefPlay", "the spell animation table was changed by another mod; use MVB_HexDefPlay");
        return;
    }
    std::vector<H3CombatCreature *> stacks;
    for (const INT32 id : ids)
        if (H3CombatCreature *stack = LiveStack(combat, id))
            stacks.push_back(stack);
    if (stacks.empty())
        return;
    H3LoadedDef *def = LoadDef("MVB_StackDefPlay", Arg(1));
    if (!def)
        return;
    PlayDefOnStacksNow(combat, def, stacks.data(), INT32(stacks.size()), Arg(2), OrDefault(Arg(3), DEFAULT_FRAME_DELAY),
                       Arg(4) != 0, Arg(5) != 0, ErmString(Arg(6)));
    def->Dereference();
}

// ------------------------------------------------------------------------------------------------
// Missiles
// ------------------------------------------------------------------------------------------------

// Flight settings. The defaults and the settings file are those of the Combat_SmoothMissiles plugin
// (Lang/smooth_missiles.json), so MVB missiles fly like the game's own missiles do with that plugin:
//   smooth_missiles.enabled / .mvb   0 = step by step as before (both must be 1 for smooth flight)
//   smooth_missiles.max_speed        pixels per second at most (default 2000, 0 = no limit)
//   smooth_missiles.min_frame_ms     shortest time between two pictures (default 4)
// MVB_SetMissileFlight overrides them for the rest of the game; the last parameters of each missile function
// (speed, frame ms, DEF frame ms) for that missile.
struct FileFlight
{
    bool found = false; // at least one smooth_missiles key was read
    bool enabled = true;
    INT32 maxSpeed = 2000;
    INT32 minFrameMs = 4;
};

INT32 Limit(INT32 value, INT32 low, INT32 high)
{
    return value < low ? low : value > high ? high : value;
}

const FileFlight &FileSettings()
{
    static FileFlight settings;
    static bool loaded = false;
    if (!loaded)
    {
        loaded = true;
        bool found = false;
        INT32 value = EraJS::readInt("smooth_missiles.enabled", found);
        if (found)
        {
            settings.found = true;
            settings.enabled = settings.enabled && value != 0;
        }
        value = EraJS::readInt("smooth_missiles.mvb", found);
        if (found)
        {
            settings.found = true;
            settings.enabled = settings.enabled && value != 0;
        }
        value = EraJS::readInt("smooth_missiles.max_speed", found);
        if (found)
        {
            settings.found = true;
            settings.maxSpeed = Limit(value, 0, 100000);
        }
        value = EraJS::readInt("smooth_missiles.min_frame_ms", found);
        if (found)
        {
            settings.found = true;
            settings.minFrameMs = Limit(value, 0, 100);
        }
    }
    return settings;
}

// MVB_SetMissileFlight, kept until the game is left. 0 = the settings file (or the default).
struct ErmFlight
{
    INT32 smooth = 0;   // 1 on, 2 off
    INT32 maxSpeed = 0; // pixels per second, -1 = no limit
    INT32 frameMs = 0;  // -1 = as often as possible
    INT32 animMs = 0;   // ms per DEF frame of animated missiles (0 = one frame per step, as the game does)
} ermFlight;

// The last three parameters of each missile function: this missile only, 0 = as the settings above say.
struct CallFlight
{
    INT32 speed = 0;   // pixels per second exactly, whatever the combat speed and max speed
    INT32 frameMs = 0; // smooth flight with a picture every this many ms, -1 = as often as possible
    INT32 animMs = 0;  // ms per DEF frame of animated missiles
};

// The x variables first, first + 1 and first + 2 of the call.
CallFlight ReadCallFlight(INT32 first)
{
    CallFlight call;
    call.speed = Limit(Arg(first), 0, 100000);
    call.frameMs = Arg(first + 1) < 0 ? -1 : Limit(Arg(first + 1), 0, 1000);
    call.animMs = Limit(Arg(first + 2), 0, 10000);
    return call;
}

struct Flight
{
    bool smooth = true;
    double maxSpeed = 0.0;   // pixels per second, 0 = no limit
    double frameMs = 0.0;    // shortest time between two pictures
    double animMs = 0.0;     // 0 = one DEF frame per step
    double fixedSpeed = 0.0; // pixels per second
};

Flight ResolveFlight(const CallFlight &call)
{
    const FileFlight &file = FileSettings();
    Flight flight;
    flight.smooth = call.frameMs != 0 ? true
                    : ermFlight.smooth == 1 ? true
                    : ermFlight.smooth == 2 ? false
                                            : file.enabled;
    const INT32 maxSpeed = ermFlight.maxSpeed ? ermFlight.maxSpeed : file.maxSpeed;
    flight.maxSpeed = maxSpeed > 0 ? double(maxSpeed) : 0.0;
    const INT32 frameMs = call.frameMs ? call.frameMs : ermFlight.frameMs ? ermFlight.frameMs : file.minFrameMs;
    flight.frameMs = frameMs > 0 ? double(frameMs) : 0.0;
    const INT32 animMs = call.animMs > 0 ? call.animMs : ermFlight.animMs;
    flight.animMs = animMs > 0 ? double(animMs) : 0.0;
    flight.fixedSpeed = call.speed > 0 ? double(call.speed) : 0.0;
    return flight;
}

// The combat speed factor of the game's missiles: the speed table army::animateMissile reads at 0x43F392
// (fld dword ptr [eax*4 + table]). ERA_SystemOptionsExtension points that operand at its ten-speed table, the same
// one 0x493FC0 uses. Falls back to the original three speeds.
double SpeedFactor()
{
    constexpr UINT MISSILE_SPEED_TABLE_READ = 0x43F392;
    const UINT8 *code = reinterpret_cast<const UINT8 *>(MISSILE_SPEED_TABLE_READ);
    const INT32 speed = IntAt(adr::COMBAT_SPEED);
    const bool known = ((code[0] == 0xD9 && code[1] == 0x04) || (code[0] == 0xD8 && code[1] == 0x0C)) &&
                       (code[2] & 0xC7) == 0x85;
    if (known && speed >= 0 && speed < 64)
    {
        const float *table = *reinterpret_cast<const float *const *>(MISSILE_SPEED_TABLE_READ + 3);
        if (table && table[speed] >= 0.0f && table[speed] < 100.0f)
            return table[speed];
    }
    return reinterpret_cast<const float *>(adr::COMBAT_SPEED_FACTOR)[speed >= 0 && speed <= 2 ? speed : 0];
}

double NowMs()
{
    static double msPerTick = 0.0;
    if (msPerTick == 0.0)
    {
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        msPerTick = 1000.0 / double(frequency.QuadPart);
    }
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return double(counter.QuadPart) * msPerTick;
}

// Waits the way the game does (messages and sound keep going), the last 2 ms on the clock.
void WaitUntil(double time)
{
    for (;;)
    {
        const double left = time - NowMs();
        if (left <= 0.0)
            return;
        if (left >= 2.0)
            FASTCALL_1(void, fn::DELAY_MS, INT32(left) - 1);
        else
            Sleep(0);
    }
}

INT32 RoundToInt(double value)
{
    return INT32(std::floor(value + 0.5));
}

// Frame for an angle (degrees, +90 = straight up, -90 = straight down), as 0x469540 picks a missile frame:
// the first frame whose angle is closer than the next one. Angles come from cranim.txt of a creature type,
// or are spread evenly from +90 (first frame) to -90 (last frame).
INT32 FrameForAngle(INT32 frames, float angle, INT32 angleCreature)
{
    if (frames <= 1)
        return 0;
    float angles[64];
    const INT32 n = (std::min)(frames, 64);
    const UINT8 *cranim = reinterpret_cast<const UINT8 *>(DwordAt(adr::CRANIM_TABLE));
    // Creature type 0 (Pikemen) never shoots, so 0 and below mean "evenly spread".
    const bool fromCreature = angleCreature > 0 && angleCreature < 4096 && cranim && n <= 12;
    for (INT32 i = 0; i < n; ++i)
        angles[i] = fromCreature ? reinterpret_cast<const float *>(cranim + angleCreature * 0x54 + 0xC)[i]
                                 : 90.0f - 180.0f * float(i) / float(n - 1);
    INT32 i = 1;
    while (i < n && (angles[i - 1] + angles[i]) / 2.0f >= angle)
        ++i;
    return i - 1;
}

// mode 0: frame by angle in group 0 (arrows, bolts); mode 1: frames of group 0 played in turn (fireballs, orbs);
// mode 2: group by angle (group 0 = up ... last group = down), frames of that group played in turn.
// speed = pixels per step, delay = ms per step before the combat speed: together they give the game-like flight
// time; the flight settings above may lengthen it (max speed) or the call's speed replace it.
void FlyLoadedMissile(H3CombatManager *combat, H3LoadedDef *def, INT32 fromX, INT32 fromY, INT32 toX, INT32 toY,
                      INT32 speed, INT32 delay, INT32 mode, INT32 angleCreature, const char *sound,
                      const CallFlight &call)
{
    AnimGuard guard;
    speed = OrDefault(speed, DEFAULT_MISSILE_STEP);
    delay = OrDefault(delay, DEFAULT_MISSILE_DELAY);
    const INT32 dx = toX - fromX;
    const INT32 dy = toY - fromY;
    const double distance = std::sqrt(double(dx) * dx + double(dy) * dy);
    const INT32 steps = (std::max)(1, INT32(distance / speed + 0.5));
    const float angle = float(std::atan2(double(-dy), double(std::abs(dx))) * 57.29577951308232); // 0x4694F8
    const bool mirror = dx < 0; // missile DEFs point right; the game mirrors them for shots to the left (0x43F46A)

    INT32 group = 0;
    if (mode == 2)
    {
        INT32 groups = 0;
        while (groups < def->groupsCount && GroupFrames(def, groups) > 0)
            ++groups;
        group = FrameForAngle((std::max)(groups, 1), angle, -1);
    }
    const INT32 frames = (std::max)(1, GroupFrames(def, group));
    const INT32 angleFrame = mode == 0 ? FrameForAngle(frames, angle, angleCreature) : 0;
    const INT32 width = def->widthDEF;
    const INT32 height = def->heightDEF;

    // The plain loop below waits delay ms per step and 0x493FC0 scales that by the combat speed.
    const Flight flight = ResolveFlight(call);
    double total = double(delay) * SpeedFactor() * steps;
    if (flight.fixedSpeed > 0.0)
        total = distance * 1000.0 / flight.fixedSpeed;
    else if (flight.smooth && flight.maxSpeed > 0.0)
        total = (std::max)(total, distance * 1000.0 / flight.maxSpeed);
    const bool timed = flight.smooth || flight.fixedSpeed > 0.0 || flight.animMs > 0.0;

    const bool addWindow = MissileAddsWindow(combat, def, group, angleFrame);
    const auto draw = [&](INT32 frame, INT32 x, INT32 y) {
        DrawDefOnBattlefield(combat, BLIT_MISSILE, def, group, frame, x - width / 2, y - height / 2, mirror, 1,
                             addWindow);
    };
    PlaySoundName(sound);
    if (timed && total >= 1.0)
    {
        // Positions and DEF frames taken from the clock. Smooth: a picture as often as the battlefield can be
        // redrawn (at most one per frame ms) on the straight line. Not smooth: the game's steps, on time.
        const double stepMs = total / steps;
        const double start = NowMs();
        for (;;)
        {
            const double now = NowMs();
            const double elapsed = now - start;
            const double part = (std::min)(elapsed / total, 1.0);
            const INT32 step = (std::min)(INT32(part * steps), steps);
            INT32 x, y;
            if (flight.smooth)
            {
                x = fromX + RoundToInt(dx * part);
                y = fromY + RoundToInt(dy * part);
            }
            else
            {
                x = fromX + dx * step / steps;
                y = fromY + dy * step / steps;
            }
            INT32 frame = angleFrame;
            if (mode != 0)
                frame = (flight.animMs > 0.0 ? INT32(elapsed / flight.animMs) : step) % frames;
            Redraw(combat, 0, 0, 0, 0, 1, 0);
            draw(frame, x, y);
            ShowBattlefield(combat);
            if (part >= 1.0)
                break;
            double wake;
            if (flight.smooth)
                wake = now + flight.frameMs;
            else
            {
                wake = start + double(step + 1) * stepMs;
                if (mode != 0 && flight.animMs > 0.0)
                    wake = (std::min)(wake, start + (std::floor(elapsed / flight.animMs) + 1.0) * flight.animMs);
            }
            WaitUntil((std::min)(wake, start + total));
        }
    }
    else
    {
        for (INT32 step = 0; step <= steps; ++step)
        {
            const INT32 x = fromX + dx * step / steps;
            const INT32 y = fromY + dy * step / steps;
            const INT32 frame = mode == 0 ? angleFrame : step % frames;
            Redraw(combat, 0, 0, 0, delay, 1, 1);
            draw(frame, x, y);
            ShowBattlefield(combat);
        }
    }
    Redraw(combat, 1, 0, 0, 0, 1, 0);
}

void FlyMissile(const char *function, H3CombatManager *combat, INT32 nameArg, INT32 fromX, INT32 fromY, INT32 toX,
                INT32 toY, INT32 speed, INT32 delay, INT32 mode, INT32 angleCreature, INT32 soundArg,
                const CallFlight &call)
{
    if (!combat || animating || !CanAnimate(combat))
        return;
    H3LoadedDef *def = LoadDef(function, nameArg);
    if (!def)
        return;
    FlyLoadedMissile(combat, def, fromX, fromY, toX, toY, speed, delay, mode, angleCreature, ErmString(soundArg),
                     call);
    def->Dereference();
}

INT32 HexCenterX(H3CombatManager *combat, INT32 hex)
{
    return Square(combat, hex).x;
}

INT32 HexCenterY(H3CombatManager *combat, INT32 hex)
{
    return Square(combat, hex).top + HEX_HEIGHT / 2;
}

// The five DEF missile functions share their parameters from x4 on:
//   x4 step (pixels per step, 0 = 40) and x5 delay (ms per step, 0 = 33): the game's way to time a flight
//      (times the combat speed factor); x6 mode; x7 angle creature; x8 / x9 dy of the start / end point
//      (- up, + down, pixels); x10 ^sound^;
//   x11 speed (pixels per second exactly, 0 = by step and delay), x12 frame ms (smooth, a picture every this many ms,
//      -1 = as often as possible, 0 = the flight settings), x13 DEF frame ms (0 = the flight settings).
// MVB_MissileEnchanter has the last three at x7..x9.

// !!FU(MVB_Missile):P^def^/(from hex)/(to hex)/(step)/(delay)/(mode)/(angle creature)/(from dy)/(to dy)/^sound^/
//                    (speed)/(frame ms)/(DEF frame ms);   between hex centres
//   angle creature = creature type whose cranim.txt missile angles are used (0 or -1 = evenly spread angles).
void __stdcall OnMissile(Era::TEvent *)
{
    const CallFlight call = ReadCallFlight(11);
    H3CombatManager *combat = Combat();
    const INT32 from = Arg(2);
    const INT32 to = Arg(3);
    if (!combat)
        return;
    if (from < 0 || from >= HEXES || to < 0 || to >= HEXES)
    {
        Error("MVB_Missile", "hex must be 0..186");
        return;
    }
    FlyMissile("MVB_Missile", combat, Arg(1), HexCenterX(combat, from), HexCenterY(combat, from) + Arg(8),
               HexCenterX(combat, to), HexCenterY(combat, to) + Arg(9), Arg(4), Arg(5), Arg(6), Arg(7), Arg(10), call);
}

// 0x469460: a shot starts at the shooter's hex + its cranim missile offset (mirrored when the shooter looks left).
void ShooterOrigin(H3CombatManager *combat, H3CombatCreature *shooter, INT32 &x, INT32 &y)
{
    const INT32 type = Field<INT32>(shooter, st::TYPE);
    const H3CombatSquare &square = Square(combat, Field<INT32>(shooter, st::POSITION));
    INT32 offsetX = 0;
    INT32 offsetY = 0;
    const UINT8 *cranim = reinterpret_cast<const UINT8 *>(DwordAt(adr::CRANIM_TABLE));
    if (cranim && type >= 0 && type < 4096)
    {
        offsetX = *reinterpret_cast<const INT16 *>(cranim + type * 0x54 + 4);
        offsetY = *reinterpret_cast<const INT16 *>(cranim + type * 0x54 + 6);
    }
    x = Field<INT32>(shooter, st::FACING) ? square.x + offsetX : square.x - offsetX;
    y = square.y + offsetY;
}

// !!FU(MVB_MissileStack):P^def^/(from stack)/(to stack)/(step)/(delay)/(mode)/(angle creature)/^sound^/(from dy)/
//                         (to dy)/(speed)/(frame ms)/(DEF frame ms);
//   starts where the shooter's arrow starts (cranim.txt missile offset, by the way the stack looks) and ends at
//   the middle of the target's body, as a real shot does. Here the sound is x8 and the dy are x9, x10.
//   angle creature 0 = the shooter's own type (default), -1 = evenly spread angles, n = creature type n.
void __stdcall OnMissileStack(Era::TEvent *)
{
    const CallFlight call = ReadCallFlight(11);
    H3CombatManager *combat = Combat();
    if (!combat)
        return;
    H3CombatCreature *shooter = LiveStack(combat, Arg(2));
    H3CombatCreature *target = LiveStack(combat, Arg(3));
    if (!shooter || !target)
        return;
    INT32 fromX = 0;
    INT32 fromY = 0;
    ShooterOrigin(combat, shooter, fromX, fromY);
    const INT32 type = Field<INT32>(shooter, st::TYPE);
    const INT32 angleCreature = Arg(7) == 0 ? type : Arg(7);
    FlyMissile("MVB_MissileStack", combat, Arg(1), fromX, fromY + Arg(9), target->GetX(), target->GetY() + Arg(10),
               Arg(4), Arg(5), Arg(6), angleCreature, Arg(8), call);
}

// !!FU(MVB_MissileHexStack):P^def^/(from hex)/(to stack)/(step)/(delay)/(mode)/(angle creature)/(from dy)/(to dy)/
//                           ^sound^/(speed)/(frame ms)/(DEF frame ms);
//   from a hex centre to the middle of the target's body (as a shot ends)
void __stdcall OnMissileHexStack(Era::TEvent *)
{
    const CallFlight call = ReadCallFlight(11);
    H3CombatManager *combat = Combat();
    if (!combat)
        return;
    const INT32 from = Arg(2);
    if (from < 0 || from >= HEXES)
    {
        Error("MVB_MissileHexStack", "hex must be 0..186");
        return;
    }
    H3CombatCreature *target = LiveStack(combat, Arg(3));
    if (!target)
        return;
    FlyMissile("MVB_MissileHexStack", combat, Arg(1), HexCenterX(combat, from), HexCenterY(combat, from) + Arg(8),
               target->GetX(), target->GetY() + Arg(9), Arg(4), Arg(5), Arg(6), Arg(7), Arg(10), call);
}

// !!FU(MVB_MissileStackHex):P^def^/(from stack)/(to hex)/(step)/(delay)/(mode)/(angle creature)/(from dy)/(to dy)/
//                           ^sound^/(speed)/(frame ms)/(DEF frame ms);   from where the stack's arrow starts to a hex
//   angle creature 0 = the stack's own type (as MVB_MissileStack), -1 = evenly spread angles, n = creature type n.
void __stdcall OnMissileStackHex(Era::TEvent *)
{
    const CallFlight call = ReadCallFlight(11);
    H3CombatManager *combat = Combat();
    if (!combat)
        return;
    const INT32 to = Arg(3);
    if (to < 0 || to >= HEXES)
    {
        Error("MVB_MissileStackHex", "hex must be 0..186");
        return;
    }
    H3CombatCreature *shooter = LiveStack(combat, Arg(2));
    if (!shooter)
        return;
    INT32 fromX = 0;
    INT32 fromY = 0;
    ShooterOrigin(combat, shooter, fromX, fromY);
    const INT32 angleCreature = Arg(7) == 0 ? Field<INT32>(shooter, st::TYPE) : Arg(7);
    FlyMissile("MVB_MissileStackHex", combat, Arg(1), fromX, fromY + Arg(8), HexCenterX(combat, to),
               HexCenterY(combat, to) + Arg(9), Arg(4), Arg(5), Arg(6), angleCreature, Arg(10), call);
}

// The Enchanters' ray of light: 0x5A00F0 calls 0x467990 (combatManager::ShootAnimatedMissile) with five DEFs and
// their angles. That function takes the DEF whose angle is nearest (the angle as atan(dy / -|dx|), the same test as
// FrameForAngle), centres it on the path, mirrors it to the left, plays its frames one per 31-pixel step and waits
// 33 ms times the combat speed factor per step.
constexpr UINT RAY_ANGLES = 0x642210; // FLOAT[5]
constexpr UINT RAY_DEFS = 0x6421FC;   // const char *[5]: c20spx0.def .. c20spx4.def
constexpr INT32 RAY_SPRITES = 5;

bool InGameImage(UINT address)
{
    const UINT base = static_cast<UINT>(reinterpret_cast<UINT_PTR>(GetModuleHandleA(nullptr)));
    const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (!dos || dos->e_magic != IMAGE_DOS_SIGNATURE)
        return false;
    const IMAGE_NT_HEADERS *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    return nt->Signature == IMAGE_NT_SIGNATURE && address >= base && address < base + nt->OptionalHeader.SizeOfImage;
}

// The ray DEF for a flight, nullptr when the game's table is not the expected one.
H3LoadedDef *LoadRayDef(INT32 dx, INT32 dy)
{
    const float *angles = reinterpret_cast<const float *>(RAY_ANGLES);
    const char *const *names = reinterpret_cast<const char *const *>(RAY_DEFS);
    for (INT32 i = 0; i < RAY_SPRITES; ++i)
    {
        const UINT name = static_cast<UINT>(reinterpret_cast<UINT_PTR>(names[i]));
        if (!(angles[i] >= -90.5f && angles[i] <= 90.5f) || !InGameImage(name) || !names[i][0])
            return nullptr;
    }
    INT32 index = RAY_SPRITES - 1;
    if (dx == 0)
        index = dy > 0 ? RAY_SPRITES - 1 : 0;
    else
    {
        const float angle = float(std::atan(double(dy) / double(dx < 0 ? dx : -dx)) * 57.2957763671875);
        for (INT32 i = 1; i < RAY_SPRITES; ++i)
            if ((angles[i - 1] + angles[i]) / 2.0f < angle)
            {
                index = i - 1;
                break;
            }
    }
    H3LoadedDef *def = H3LoadedDef::Load(names[index]);
    if (def && GroupFrames(def, 0) <= 0)
    {
        def->Dereference();
        return nullptr;
    }
    return def;
}

// !!FU(MVB_MissileEnchanter):P(from)/(to)/(mode)/(from dy)/(to dy)/^sound^/(speed)/(frame ms)/(DEF frame ms);
//   the Enchanters' ray of light (see above), flown like the other MVB missiles (flight settings, x7..x9 as their
//   x11..x13). mode 0 stack -> stack (as an Enchanter's shot: from where its arrow starts to the middle of the
//   target's body), 1 stack -> hex, 2 hex -> stack, 3 hex -> hex.
void __stdcall OnMissileEnchanter(Era::TEvent *)
{
    const char *const name = "MVB_MissileEnchanter";
    const CallFlight call = ReadCallFlight(7);
    H3CombatManager *combat = Combat();
    if (!combat)
        return;
    const INT32 mode = Arg(3);
    if (mode < 0 || mode > 3)
    {
        Error(name, "mode must be 0..3");
        return;
    }
    const bool fromStack = mode == 0 || mode == 1;
    const bool toStack = mode == 0 || mode == 2;
    INT32 x[2] = {0, 0};
    INT32 y[2] = {0, 0};
    for (INT32 end = 0; end < 2; ++end)
    {
        const INT32 value = Arg(1 + end);
        if (end == 0 ? fromStack : toStack)
        {
            H3CombatCreature *stack = LiveStack(combat, value);
            if (!stack)
                return;
            if (end == 0)
                ShooterOrigin(combat, stack, x[0], y[0]);
            else
            {
                x[1] = stack->GetX();
                y[1] = stack->GetY();
            }
        }
        else
        {
            if (value < 0 || value >= HEXES)
            {
                Error(name, "hex must be 0..186");
                return;
            }
            x[end] = HexCenterX(combat, value);
            y[end] = HexCenterY(combat, value);
        }
    }
    y[0] += Arg(4);
    y[1] += Arg(5);
    if (animating || !CanAnimate(combat))
        return;
    H3LoadedDef *def = LoadRayDef(x[1] - x[0], y[1] - y[0]);
    if (!def)
    {
        // Not the expected table: the game draws it itself, at the game's speed.
        AnimGuard guard;
        PlaySoundName(ErmString(Arg(6)));
        THISCALL_8(void, 0x467990, combat, x[0], y[0], x[1], y[1], RAY_SPRITES, RAY_ANGLES, RAY_DEFS);
        return;
    }
    FlyLoadedMissile(combat, def, x[0], y[0], x[1], y[1], RAY_STEP, DEFAULT_MISSILE_DELAY, 1, -1, ErmString(Arg(6)),
                     call);
    def->Dereference();
}

// !!FU(MVB_MissilePx):P^def^/(x1)/(y1)/(x2)/(y2)/(step)/(delay)/(mode)/(angle creature)/^sound^/(speed)/(frame ms)/
//                      (DEF frame ms);   battlefield pixels: (0,0) = top left corner of the combat window, wherever
//   HD mod puts it. Here step, delay, mode, angle creature are x6..x9.
void __stdcall OnMissilePx(Era::TEvent *)
{
    const CallFlight call = ReadCallFlight(11);
    FlyMissile("MVB_MissilePx", Combat(), Arg(1), Arg(2), Arg(3), Arg(4), Arg(5), Arg(6), Arg(7), Arg(8), Arg(9),
               Arg(10), call);
}

// !!FU(MVB_SetMissileFlight):P(smooth)/(max speed)/(frame ms)/(DEF frame ms);   for the rest of the game
//   0 = the settings file (smooth_missiles.json of Combat_SmoothMissiles) or its default, for every value.
//   smooth 1 = on, 2 = off (step by step as before); max speed in pixels per second, -1 = no limit;
//   frame ms = shortest time between two pictures, -1 = as often as possible;
//   DEF frame ms = time of one DEF frame of animated missiles (modes 1 and 2), 0 = one frame per step.
void __stdcall OnSetMissileFlight(Era::TEvent *)
{
    ermFlight.smooth = Arg(1) == 1 || Arg(1) == 2 ? Arg(1) : 0;
    ermFlight.maxSpeed = Arg(2) < 0 ? -1 : Limit(Arg(2), 0, 100000);
    ermFlight.frameMs = Arg(3) < 0 ? -1 : Limit(Arg(3), 0, 1000);
    ermFlight.animMs = Limit(Arg(4), 0, 10000);
}

// !!FU(MVB_GetMissileFlight):P?(smooth 1/0)/?(max speed, 0 = none)/?(frame ms)/?(DEF frame ms, 0 = per step)/
//                             ?(settings file found 1/0);   the values a missile uses when its call leaves them 0
void __stdcall OnGetMissileFlight(Era::TEvent *)
{
    const Flight flight = ResolveFlight(CallFlight());
    Era::x[1] = flight.smooth ? 1 : 0;
    Era::x[2] = INT32(flight.maxSpeed);
    Era::x[3] = INT32(flight.frameMs);
    Era::x[4] = INT32(flight.animMs);
    Era::x[5] = FileSettings().found ? 1 : 0;
}

// ------------------------------------------------------------------------------------------------
// Several stacks animate at once (the way Enchanters cast: all frames advance together, one redraw per frame)
// ------------------------------------------------------------------------------------------------

// !!FU(MVB_StackAnimAdd):P(count)/(stack1)/.../(stack15);
void __stdcall OnStackAnimAdd(Era::TEvent *)
{
    for (INT32 i = 0; i < ListCount(); ++i)
    {
        const INT32 id = ListItem(i);
        if (id < 0 || id >= STACK_IDS)
            continue;
        bool found = false;
        for (const StackAnimEntry &entry : stackAnimQueue)
            found = found || entry.id == id;
        if (!found)
            stackAnimQueue.push_back(StackAnimEntry{id, -1});
    }
}

// !!FU(MVB_StackAnimSet):P(stack)/(group);   this stack plays its own group (others use the group of Play)
void __stdcall OnStackAnimSet(Era::TEvent *)
{
    const INT32 id = Arg(1);
    if (id < 0 || id >= STACK_IDS)
        return;
    for (StackAnimEntry &entry : stackAnimQueue)
        if (entry.id == id)
        {
            entry.group = Arg(2);
            return;
        }
    stackAnimQueue.push_back(StackAnimEntry{id, Arg(2)});
}

// !!FU(MVB_StackAnimAddSide):P(side);   -1 = both sides
void __stdcall OnStackAnimAddSide(Era::TEvent *)
{
    H3CombatManager *combat = Combat();
    if (!combat)
        return;
    for (INT32 id = 0; id < STACK_IDS; ++id)
    {
        if ((Arg(1) >= 0 && id / SIDE_STACKS != Arg(1)) || !LiveStack(combat, id))
            continue;
        bool found = false;
        for (const StackAnimEntry &entry : stackAnimQueue)
            found = found || entry.id == id;
        if (!found)
            stackAnimQueue.push_back(StackAnimEntry{id, -1});
    }
}

void __stdcall OnStackAnimClear(Era::TEvent *)
{
    stackAnimQueue.clear();
}

// !!FU(MVB_StackAnimPlay):P(group)/(delay)/(stand after)/(sound);
//   group: creature DEF group (11..13 attack, 14..16 shoot, 3 getting hit, 4 defend, 5 death, ...); -1 = only
//   the stacks given with MVB_StackAnimSet. stand after: 0/1 = back to standing (default), 2 = keep the last frame.
//   sound 1 = the first stack's sound for that group.
void __stdcall OnStackAnimPlay(Era::TEvent *)
{
    std::vector<StackAnimEntry> entries;
    entries.swap(stackAnimQueue);
    H3CombatManager *combat = Combat();
    if (!combat || animating || !CanAnimate(combat) || entries.empty())
        return;
    AnimGuard guard;
    const INT32 delay = OrDefault(Arg(2), DEFAULT_FRAME_DELAY);
    // An omitted ERM parameter is 0, so 0 and 1 both mean "back to standing"; 2 keeps the last frame.
    const bool returnToStand = Arg(3) != 2;

    struct Running
    {
        H3CombatCreature *stack;
        INT32 group;
        INT32 frames;
    };
    std::vector<Running> running;
    INT32 total = 0;
    for (const StackAnimEntry &entry : entries)
    {
        H3CombatCreature *stack = LiveStack(combat, entry.id);
        const INT32 group = entry.group >= 0 ? entry.group : Arg(1);
        if (!stack || group < 0)
            continue;
        const INT32 frames = GroupFrames(Field<H3LoadedDef *>(stack, st::DEF), group);
        if (frames <= 0)
            continue;
        Field<INT32>(stack, st::ANIM) = group;
        Field<INT32>(stack, st::FRAME) = 0;
        running.push_back(Running{stack, group, frames});
        total = (std::max)(total, frames);
    }
    if (running.empty())
        return;
    if (Arg(4))
        PlayStackSound(running[0].stack, running[0].group);
    for (INT32 t = 0; t < total; ++t)
    {
        for (const Running &r : running)
            Field<INT32>(r.stack, st::FRAME) = (std::min)(t, r.frames - 1);
        Redraw(combat, 1, 0, 0, delay, 1, 1); // 0x4963C0 animates a stack being hit this way
    }
    if (returnToStand)
    {
        for (const Running &r : running)
        {
            if (!IsLive(r.stack))
                continue;
            Field<INT32>(r.stack, st::ANIM) = GROUP_STANDING;
            Field<INT32>(r.stack, st::FRAME) = 0;
        }
        Redraw(combat, 1, 0, 0, 0, 1, 0);
    }
}

// ------------------------------------------------------------------------------------------------
// Battle heroes
// ------------------------------------------------------------------------------------------------

H3LoadedDef *HeroDef(H3CombatManager *combat, INT32 side)
{
    if (!combat || side < 0 || side > 1 || !Field<void *>(combat, cm::HERO + side * 4))
        return nullptr;
    return Field<H3LoadedDef *>(combat, cm::HERO_DEF + side * 4);
}

INT32 CastClimax(H3CombatManager *combat, INT32 side)
{
    // 0x5A04F0: table[sex + faction * 2].castFrame (0x63BD44 + 0x10 * index + 8); 5 for every original DEF.
    const UINT8 *hero = Field<const UINT8 *>(combat, cm::HERO + side * 4);
    if (!hero || !CodeMatches(0x5A051B, "8B 82"))
        return DEFAULT_CAST_CLIMAX;
    const UINT tableField = DwordAt(0x5A051D); // operand of "mov eax,[edx+castFrameTable]"
    const UINT8 *heroInfo = reinterpret_cast<const UINT8 *>(DwordAt(0x67DCE8));
    const UINT8 *classes = reinterpret_cast<const UINT8 *>(DwordAt(0x67DCEC));
    if (!heroInfo || !classes)
        return DEFAULT_CAST_CLIMAX;
    const INT32 heroId = *reinterpret_cast<const INT32 *>(hero + 0x1A);
    const INT32 heroClass = *reinterpret_cast<const INT32 *>(hero + 0x30);
    if (heroId < 0 || heroId >= 1024 || heroClass < 0 || heroClass >= 64)
        return DEFAULT_CAST_CLIMAX;
    const INT32 sex = *reinterpret_cast<const INT32 *>(heroInfo + heroId * 0x5C);
    const INT32 faction = *reinterpret_cast<const INT32 *>(classes + heroClass * 0x40);
    const INT32 index = sex + faction * 2;
    if (index < 0 || index >= 18)
        return DEFAULT_CAST_CLIMAX;
    const INT32 climax = *reinterpret_cast<const INT32 *>(tableField + index * 0x10);
    return climax > 0 && climax < 64 ? climax : DEFAULT_CAST_CLIMAX;
}

void PlayHero(H3CombatManager *combat, INT32 side, INT32 group, INT32 first, INT32 last, INT32 delay, bool stand)
{
    for (INT32 frame = first; frame <= last; ++frame)
    {
        Field<INT32>(combat, cm::HERO_ANIM_GROUP + side * 4) = group;
        Field<INT32>(combat, cm::HERO_ANIM_FRAME + side * 4) = frame;
        Redraw(combat, 1, 0, 0, delay, 1, 1); // 0x5A0525: one redraw per hero frame
    }
    if (stand)
    {
        // 0x5A244B: back to group 0 frame 0
        Field<INT32>(combat, cm::HERO_ANIM_GROUP + side * 4) = 0;
        Field<INT32>(combat, cm::HERO_ANIM_FRAME + side * 4) = 0;
        Redraw(combat, 1, 0, 0, 0, 1, 0);
    }
}

// !!FU(MVB_HeroAnim):P(side)/(group)/(first frame)/(last frame)/(delay)/(stand after);
//   battle hero DEF groups: 0 standing, 1 idle, 2 defeat, 3 victory, 4 casting a spell
//   last frame 0 or -1 = the last frame of the group. stand after: 0/1 = back to standing (default), 2 = keep it.
void __stdcall OnHeroAnim(Era::TEvent *)
{
    H3CombatManager *combat = Combat();
    const INT32 side = Arg(1);
    if (!combat || animating || !CanAnimate(combat))
        return;
    H3LoadedDef *def = HeroDef(combat, side);
    const INT32 group = Arg(2);
    const INT32 frames = GroupFrames(def, group);
    if (frames <= 0)
        return;
    AnimGuard guard;
    const INT32 first = (std::max)(0, (std::min)(Arg(3), frames - 1));
    const INT32 last = Arg(4) <= 0 || Arg(4) >= frames ? frames - 1 : (std::max)(first, Arg(4));
    PlayHero(combat, side, group, first, last, OrDefault(Arg(5), DEFAULT_FRAME_DELAY), Arg(6) != 2);
}

// !!FU(MVB_HeroCast):P(side)/(part)/(delay);
//   part 0 = the whole casting animation; 1 = up to the moment the spell leaves the hands (keeps that frame);
//   2 = the rest, then standing. Put spell animations between part 1 and part 2, as the game does.
void __stdcall OnHeroCast(Era::TEvent *)
{
    H3CombatManager *combat = Combat();
    const INT32 side = Arg(1);
    if (!combat || animating || !CanAnimate(combat))
        return;
    H3LoadedDef *def = HeroDef(combat, side);
    const INT32 frames = GroupFrames(def, HERO_GROUP_CAST);
    if (frames <= 0)
        return;
    AnimGuard guard;
    const INT32 climax = (std::min)(CastClimax(combat, side), frames);
    const INT32 delay = OrDefault(Arg(3), DEFAULT_FRAME_DELAY);
    switch (Arg(2))
    {
    case 1:
        PlayHero(combat, side, HERO_GROUP_CAST, 0, climax - 1, delay, false);
        break;
    case 2:
        PlayHero(combat, side, HERO_GROUP_CAST, (std::min)(climax, frames - 1), frames - 1, delay, true);
        break;
    default:
        PlayHero(combat, side, HERO_GROUP_CAST, 0, frames - 1, delay, true);
        break;
    }
}

// !!FU(MVB_HeroInfo):P(side)/?(has hero)/?(cast frames)/?(cast climax)/?(group now)/?(frame now)/?(groups);
void __stdcall OnHeroInfo(Era::TEvent *)
{
    H3CombatManager *combat = Combat();
    const INT32 side = Arg(1);
    H3LoadedDef *def = combat ? HeroDef(combat, side) : nullptr;
    Era::x[2] = def ? 1 : 0;
    Era::x[3] = GroupFrames(def, HERO_GROUP_CAST);
    Era::x[4] = def ? CastClimax(combat, side) : 0;
    Era::x[5] = def ? Field<INT32>(combat, cm::HERO_ANIM_GROUP + side * 4) : -1;
    Era::x[6] = def ? Field<INT32>(combat, cm::HERO_ANIM_FRAME + side * 4) : -1;
    Era::x[7] = def ? def->groupsCount : 0;
}
} // namespace

void RegisterAnimations()
{
    Era::RegisterHandler(OnHexDefAdd, "MVB_HexDefAdd");
    Era::RegisterHandler(OnHexDefAddV, "MVB_HexDefAddV");
    Era::RegisterHandler(OnHexDefClear, "MVB_HexDefClear");
    Era::RegisterHandler(OnHexDefPlay, "MVB_HexDefPlay");
    Era::RegisterHandler(OnStackDefAdd, "MVB_StackDefAdd");
    Era::RegisterHandler(OnStackDefAddSide, "MVB_StackDefAddSide");
    Era::RegisterHandler(OnStackDefClear, "MVB_StackDefClear");
    Era::RegisterHandler(OnStackDefPlay, "MVB_StackDefPlay");
    Era::RegisterHandler(OnMissile, "MVB_Missile");
    Era::RegisterHandler(OnMissileStack, "MVB_MissileStack");
    Era::RegisterHandler(OnMissilePx, "MVB_MissilePx");
    Era::RegisterHandler(OnMissileHexStack, "MVB_MissileHexStack");
    Era::RegisterHandler(OnMissileStackHex, "MVB_MissileStackHex");
    Era::RegisterHandler(OnMissileEnchanter, "MVB_MissileEnchanter");
    Era::RegisterHandler(OnSetMissileFlight, "MVB_SetMissileFlight");
    Era::RegisterHandler(OnGetMissileFlight, "MVB_GetMissileFlight");
    Era::RegisterHandler(OnStackAnimAdd, "MVB_StackAnimAdd");
    Era::RegisterHandler(OnStackAnimSet, "MVB_StackAnimSet");
    Era::RegisterHandler(OnStackAnimAddSide, "MVB_StackAnimAddSide");
    Era::RegisterHandler(OnStackAnimClear, "MVB_StackAnimClear");
    Era::RegisterHandler(OnStackAnimPlay, "MVB_StackAnimPlay");
    Era::RegisterHandler(OnHeroAnim, "MVB_HeroAnim");
    Era::RegisterHandler(OnHeroCast, "MVB_HeroCast");
    Era::RegisterHandler(OnHeroInfo, "MVB_HeroInfo");
}

void ResetAnimationQueues()
{
    hexQueue.clear();
    stackDefQueue.clear();
    stackAnimQueue.clear();
}

void ResetAnimationGame()
{
    ermFlight = ErmFlight();
}

// Shared with MvExtras.cpp ---------------------------------------------------------------------------
bool AnimationRunning()
{
    return animating;
}

void ShowError(const char *function, const char *what, const char *detail)
{
    Error(function, what, detail);
}

INT32 DefGroupFrames(const H3LoadedDef *def, INT32 group)
{
    return GroupFrames(def, group);
}

H3LoadedDef *LoadErmDef(const char *function, INT32 nameArg)
{
    return LoadDef(function, nameArg);
}

bool PlayStackGroup(H3CombatManager *combat, H3CombatCreature *stack, INT32 group, INT32 delay, bool sound)
{
    if (!combat || !stack || animating || !CanAnimate(combat) || !IsLive(stack))
        return false;
    const INT32 frames = GroupFrames(Field<H3LoadedDef *>(stack, st::DEF), group);
    if (frames <= 0)
        return false;
    AnimGuard guard;
    if (sound)
        PlayStackSound(stack, group);
    Field<INT32>(stack, st::ANIM) = group;
    for (INT32 t = 0; t < frames; ++t)
    {
        Field<INT32>(stack, st::FRAME) = t;
        Redraw(combat, 1, 0, 0, OrDefault(delay, DEFAULT_FRAME_DELAY), 1, 1);
    }
    Field<INT32>(stack, st::ANIM) = GROUP_STANDING;
    Field<INT32>(stack, st::FRAME) = 0;
    Redraw(combat, 1, 0, 0, 0, 1, 0);
    return true;
}

bool PlayDefOnStacks(H3CombatManager *combat, H3LoadedDef *def, H3CombatCreature *const *stacks, INT32 count,
                     INT32 position, INT32 delay, const char *sound)
{
    if (!combat || !def || !stacks || count <= 0 || animating || !CanAnimate(combat) || !(hookBits & HOOK_MAGIC_TYPE))
        return false;
    PlayDefOnStacksNow(combat, def, stacks, count, position, OrDefault(delay, DEFAULT_FRAME_DELAY), false, false,
                       sound);
    return true;
}
} // namespace mvb
