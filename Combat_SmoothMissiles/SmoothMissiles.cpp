#include "SmoothMissiles.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

// How the game flies a missile (homm3-decomp, src/army.cpp and src/cmbtmgr.cpp, all four matched 100% to retail):
//
//   nframes = (distance + half step) / step;
//   period = (int)(s_combatSpeedMod[combat speed] * 33.0f);      // 100.0f for the catapult
//   for (frame = 0; frame < nframes; frame++) {
//       nextFrameTime = GameTime::get() + period;
//       erase the previous position (from the saved background), move one step;
//       saved.Grab(screen, x, y);                                  // background of the new position
//       missile->Draw(0, spriteFrame, 0, 0, w, h, screen, x, y, mirror, true);   // <- hooked call
//       g_windowManager->updateScreen(old rectangle + new rectangle, cut to the battlefield);
//       (catapult: the background is put back right here instead of at the next step)
//       GameTime::delayTil(nextFrameTime);
//   }
//
//   army::animateMissile                 archers, ballistas            40 px, 33 ms * speed factor
//   combatManager::shootMissile          castle arrow towers           40 px, 33 ms
//   combatManager::shootAnimatedMissile  Magic Arrow, Ice Bolt,        31 px, 33 ms, sprite frames cycle
//                                        Disrupting Ray, Enchanters
//   combatManager::shootBallisticMissile catapult, Cyclops wall attacks  20 px, 100 ms, arc, sprite frames cycle
//
// The missile always jumps a fixed distance; only the wait between the jumps follows the combat speed. At the fast
// speeds the wait is 0..13 ms, shorter than the monitor shows one picture, so a missile is seen in a few places.
//
// The plugin hooks the sprite draw call of each loop. When the game is about to draw the missile at its next
// position, its screen buffer holds the clean battlefield at the old and at the new position (the game has erased
// the old one and saved the background of the new one). The plugin shows the missile at in-between positions taken
// from the clock, saving and restoring the background under each of them itself, and lets the game draw its own
// position when that position is due. In-between positions lie on the straight line between the game's two
// positions, so they always fall inside the area the game updates next, and nothing is left behind. The game's
// save buffer, update rectangle and wait stay as they were. Optionally each step lasts at least as long as
// max_speed allows, which keeps fast missiles on the screen long enough to be seen.
//
// Addresses (h3era.exe, the SoD 3.2 layout H3API uses):
//   army.obj of homm3-decomp (GOG Complete 4.0) sits 0x2E0 higher: animateMissile 0x43F2C0 -> 0x43EFE0,
//   rangeAttack 0x43F900 -> 0x43F620 (the shot MvBattleErm hooks for luck).
//   cmbtmgr.obj sits 0x420 higher: damageWall 0x465990 -> 0x465570, powEffect 0x468990 -> 0x468570,
//   raiseSkeletons 0x469F20 -> 0x469B00, isQuickCombat 0x46A4A0 -> 0x46A080 (H3API and MvBattleErm addresses).
//   cmbtmgr.obj functions: shootBallisticMissile 0x467A00 -> 0x4675E0, shootAnimatedMissile 0x467DB0 -> 0x467990,
//   shootMissile 0x468220 -> 0x467E00.
//   The same shifts turn the speed-table relocations of the four loops (0x43F675, 0x4684B6, 0x467FED, 0x467B7B)
//   into exactly the operands ERA_SystemOptionsExtension rewrites: 0x43F392, 0x468093, 0x467BCA and 0x467758 (+3).

namespace smooth_missiles
{
namespace
{
constexpr LPCSTR LOG_SOURCE = "SmoothMissiles";

enum Kind : INT32
{
    KIND_ARCHERS,
    KIND_TOWERS,
    KIND_SPELLS,
    KIND_CATAPULT,
    KIND_COUNT
};

struct Loop
{
    LPCSTR name;
    LPCSTR key;        // smooth_missiles.<key> = 0 leaves this kind to the game
    UINT function;     // ERA address of the game function
    UINT size;
    UINT periodTable;  // fld / fmul dword ptr [reg*4 + s_combatSpeedMod] of the wait
    float periodMs;    // the game multiplies the speed factor by this
};

constexpr Loop LOOPS[KIND_COUNT] = {
    {"archers", "archers", 0x43EFE0, 0x63B, 0x43F392, 33.0f},    // army::animateMissile
    {"towers", "towers", 0x467E00, 0x48F, 0x468093, 33.0f},      // combatManager::shootMissile
    {"spells", "spells", 0x467990, 0x46A, 0x467BCA, 33.0f},      // combatManager::shootAnimatedMissile
    {"catapult", "catapult", 0x4675E0, 0x3AF, 0x467758, 100.0f}, // combatManager::shootBallisticMissile
};

constexpr UINT ARCHER_SHOT_CALL = 0x43F6FC;  // army::rangeAttack: call army::animateMissile(target), thiscall
constexpr UINT ARCHER_DRAW_CALL = 0x43F4AA;  // army::animateMissile, flight loop: call CSprite::Draw
constexpr UINT SPRITE_DRAW = 0x47B610;       // CSprite::Draw(seq, frame, sx, sy, sw, sh, dst, dx, dy, dw, dh, dpitch,
                                             //               hflip, tblit), thiscall
constexpr UINT UPDATE_SCREEN = 0x603190;     // heroWindowManager::updateScreen(x, y, w, h), thiscall, screen pixels
constexpr UINT DELAY_MS = 0x4F8A50;          // GameTime::delay(ms), fastcall: waits, handles messages and sound
constexpr UINT BATTLE_RECT = 0x694F68;       // combatManager::s_combatAreaLimits {0, 0, 799, 555}, inclusive
constexpr UINT COMBAT_SPEED = 0x69883C;      // g_config.m_combatSpeed

constexpr INT32 MAX_SPRITE_SIDE = 1024;

struct Settings
{
    BOOL enabled = TRUE;
    BOOL kinds[KIND_COUNT] = {TRUE, TRUE, TRUE, TRUE};
    INT32 maxSpeed = 2000; // pixels per second; 0 = the game's own speed
    INT32 minFrameMs = 4;  // shortest time between two pictures; 0 = as often as possible
    INT32 rayHoldMs = 150; // how long a finished ray stays on the screen; 0 = the game's (erased at once)

    void Load();
};

// Rectangle with inclusive edges.
struct Box
{
    INT32 l = 0, t = 0, r = -1, b = -1;

    bool Empty() const
    {
        return r < l || b < t;
    }
};

// Arguments of the game's CSprite::Draw call, except the position.
struct DrawCall
{
    void *sprite;
    INT32 seq, frame, sx, sy, sw, sh;
    PUINT8 dst;
    INT32 dw, dh, pitch, hflip, tblit;

    // The same picture source and destination; the sprite frame may change (animated missiles, catapult).
    bool SameMissile(const DrawCall &o) const
    {
        return sprite == o.sprite && seq == o.seq && sx == o.sx && sy == o.sy && sw == o.sw && sh == o.sh &&
               dst == o.dst && dw == o.dw && dh == o.dh && pitch == o.pitch && hflip == o.hflip && tblit == o.tblit;
    }
};

struct Flight
{
    bool active = false; // one of the four game functions is running
    Kind kind = KIND_ARCHERS;
    bool smooth = false; // the drawing of this flight passed the checks
    INT32 keys = 0;      // positions the game has drawn
    INT32 inBetween = 0; // pictures the plugin has shown
    DrawCall call = {};  // the game's last draw call (its sprite frame is used for the next in-between pictures)
    _ptr_ draw = 0;
    INT32 keyX = 0, keyY = 0; // the game's last position (top left corner of the sprite, drawing coordinates)
    double firstKeyTime = 0.0;
    double lastKeyTime = 0.0;
    double stepMs = 0.0;
    INT32 pixelSize = 0;
    INT32 offX = 0, offY = 0; // screen position of drawing coordinate (0, 0)
    INT32 screenW = 0, screenH = 0;
    Box battlefield;        // on the screen
    Box shown;              // where the screen shows a missile now
    bool saved = false;     // the background under the last in-between picture is in saveBuffer
    Box savedBox;           // that area, drawing coordinates
};

Settings settings;
Flight flight;
std::vector<UINT8> saveBuffer;
UINT loggedOnce = 0;
INT32 loggedFlights[KIND_COUNT] = {};
PatcherInstance *patcherInstance = nullptr;
bool archersSmooth = false;    // the archers' draw call is hooked
INT32 currentShooterType = -1; // creature type of the stack whose shot runs now (-1 = unknown)

// Ray settings (see "Rays" below).
constexpr INT32 MAX_RAY = 40;
constexpr INT32 ALL_CREATURES = -1; // settings for every ray creature
struct RayLook
{
    INT32 start = 0;  // thickness at the shooter, 1..40; 0 = not set here
    INT32 end = 0;    // thickness at the target, 1..40; 0 = not set here
    INT32 colour = 0; // 0 = not set here, 1..PRESET_COUNT = a preset, COLOUR_RGB = r, g, b
    UINT8 r = 0, g = 0, b = 0;

    bool Empty() const
    {
        return start == 0 && end == 0 && colour == 0;
    }
};
std::map<INT32, RayLook> rayFromJson; // filled on first use per type; ALL_CREATURES = the general keys
std::map<INT32, RayLook> rayFromErm;  // !!FU(SmoothMissiles_Ray...); kept in saved games

void Log(LPCSTR operation, LPCSTR text)
{
    if (Era::WriteLog)
        Era::WriteLog(LOG_SOURCE, operation, text);
}

void LogOnce(UINT bit, LPCSTR text)
{
    if (loggedOnce & bit)
        return;
    loggedOnce |= bit;
    Log("Flight", text);
}

INT32 Limit(INT32 value, INT32 low, INT32 high)
{
    return value < low ? low : value > high ? high : value;
}

void Settings::Load()
{
    bool found = false;
    INT32 value = EraJS::readInt("smooth_missiles.enabled", found);
    if (found)
        enabled = value != 0;
    value = EraJS::readInt("smooth_missiles.max_speed", found);
    if (found)
        maxSpeed = Limit(value, 0, 100000);
    value = EraJS::readInt("smooth_missiles.min_frame_ms", found);
    if (found)
        minFrameMs = Limit(value, 0, 100);
    value = EraJS::readInt("smooth_missiles.ray_hold_ms", found);
    if (found)
        rayHoldMs = Limit(value, 0, 5000);
    for (INT32 kind = 0; kind < KIND_COUNT; ++kind)
    {
        char key[64];
        std::snprintf(key, sizeof(key), "smooth_missiles.%s", LOOPS[kind].key);
        value = EraJS::readInt(key, found);
        if (found)
            kinds[kind] = value != 0;
    }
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

// Waits the way the game does (GameTime::delay keeps the window and the sound going), the last 2 ms on the clock.
void WaitUntil(double time)
{
    for (;;)
    {
        const double left = time - NowMs();
        if (left <= 0.0)
            return;
        if (left >= 2.0)
            FASTCALL_1(void, DELAY_MS, INT32(left) - 1);
        else
            Sleep(0);
    }
}

INT32 Round(double value)
{
    return INT32(std::floor(value + 0.5));
}

Box Intersect(const Box &a, const Box &b)
{
    Box c;
    c.l = (std::max)(a.l, b.l);
    c.t = (std::max)(a.t, b.t);
    c.r = (std::min)(a.r, b.r);
    c.b = (std::min)(a.b, b.b);
    return c;
}

Box Union(const Box &a, const Box &b)
{
    if (a.Empty())
        return b;
    if (b.Empty())
        return a;
    Box c;
    c.l = (std::min)(a.l, b.l);
    c.t = (std::min)(a.t, b.t);
    c.r = (std::max)(a.r, b.r);
    c.b = (std::max)(a.b, b.b);
    return c;
}

// ------------------------------------------------------------------------------------------------
// The game code
// ------------------------------------------------------------------------------------------------

// fld dword ptr [reg*4 + disp32] (D9 04 sib) or fmul dword ptr [reg*4 + disp32] (D8 0C sib): the speed table read
// whose operand ERA_SystemOptionsExtension replaces. Finding it where expected also confirms the function address.
// True when [address, address + size) lies inside the game executable's image.
bool InGameImage(UINT address, UINT size)
{
    const UINT base = static_cast<UINT>(reinterpret_cast<UINT_PTR>(GetModuleHandleA(nullptr)));
    const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (!dos || dos->e_magic != IMAGE_DOS_SIGNATURE)
        return false;
    const IMAGE_NT_HEADERS *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return false;
    return address >= base && address + size <= base + nt->OptionalHeader.SizeOfImage;
}

bool SpeedTableReadMatches(UINT address)
{
    const UINT8 *code = reinterpret_cast<const UINT8 *>(address);
    const bool opcode = (code[0] == 0xD9 && code[1] == 0x04) || (code[0] == 0xD8 && code[1] == 0x0C);
    return opcode && (code[2] & 0xC7) == 0x85;
}

bool PeriodTableReadMatches(Kind kind)
{
    return SpeedTableReadMatches(LOOPS[kind].periodTable);
}

// The wait the game puts after each position of this kind, in ms; -1 when its code is not the known one.
INT32 NativePeriod(Kind kind)
{
    if (!PeriodTableReadMatches(kind))
        return -1;
    const INT32 speed = IntAt(COMBAT_SPEED);
    const float *table = *reinterpret_cast<float *const *>(LOOPS[kind].periodTable + 3);
    if (speed < 0 || speed > 63 || !table)
        return -1;
    const float period = table[speed] * LOOPS[kind].periodMs;
    if (!(period >= 0.0f && period < 10000.0f))
        return -1;
    return INT32(period);
}

// The one call of `target` inside a function, 0 when there is not exactly one.
UINT FindCallTo(const Loop &loop, UINT target)
{
    UINT found = 0;
    INT32 count = 0;
    for (UINT address = loop.function; address + 5 <= loop.function + loop.size; ++address)
    {
        if (ByteAt(address) == 0xE8 && address + 5 + IntAt(address + 1) == target)
        {
            found = address;
            ++count;
        }
    }
    return count == 1 ? found : 0;
}

// ------------------------------------------------------------------------------------------------
// Drawing
// ------------------------------------------------------------------------------------------------

INT32 CallDraw(const DrawCall &c, INT32 x, INT32 y)
{
    return THISCALL_15(INT32, flight.draw, c.sprite, c.seq, c.frame, c.sx, c.sy, c.sw, c.sh, c.dst, x, y, c.dw, c.dh,
                       c.pitch, c.hflip, c.tblit);
}

// The sprite rectangle at (x, y), cut to what the blitter may write: the destination it is given and the screen.
Box DrawableBox(INT32 x, INT32 y)
{
    const DrawCall &c = flight.call;
    Box box;
    box.l = (std::max)(x, 0);
    box.t = (std::max)(y, 0);
    box.r = (std::min)(x + c.sw, (std::min)(c.dw, flight.screenW - flight.offX)) - 1;
    box.b = (std::min)(y + c.sh, (std::min)(c.dh, flight.screenH - flight.offY)) - 1;
    return box;
}

Box ToScreen(const Box &box)
{
    if (box.Empty())
        return box;
    Box s = box;
    s.l += flight.offX;
    s.r += flight.offX;
    s.t += flight.offY;
    s.b += flight.offY;
    return s;
}

void CopyBox(const Box &box, bool toScreen)
{
    const DrawCall &c = flight.call;
    const size_t rowBytes = size_t(box.r - box.l + 1) * flight.pixelSize;
    for (INT32 row = box.t; row <= box.b; ++row)
    {
        PUINT8 screen = c.dst + row * c.pitch + box.l * flight.pixelSize;
        PUINT8 copy = saveBuffer.data() + size_t(row - box.t) * rowBytes;
        if (toScreen)
            std::memcpy(screen, copy, rowBytes);
        else
            std::memcpy(copy, screen, rowBytes);
    }
}

// Puts back the background under the last in-between picture (in the screen buffer, not on the monitor).
void RestoreInBetween()
{
    if (!flight.saved)
        return;
    CopyBox(flight.savedBox, true);
    flight.saved = false;
}

void ShowOnScreen(const Box &screenBox)
{
    const Box box = Intersect(screenBox, flight.battlefield);
    if (box.Empty())
        return;
    THISCALL_5(void, UPDATE_SCREEN, H3WindowManager::Get(), box.l, box.t, box.r - box.l + 1, box.b - box.t + 1);
}

void DrawInBetween(INT32 x, INT32 y)
{
    RestoreInBetween();
    const Box box = DrawableBox(x, y);
    if (!box.Empty())
    {
        CopyBox(box, false);
        flight.saved = true;
        flight.savedBox = box;
        CallDraw(flight.call, x, y);
    }
    const Box screenBox = ToScreen(box);
    // The old picture is taken off the monitor in the same update as the new one is put on.
    ShowOnScreen(Union(flight.shown, screenBox));
    flight.shown = screenBox;
    ++flight.inBetween;
}

// Shows the missile between the game's last position and (x, y) until the step ends at segmentStart + stepMs.
void AnimateTo(INT32 x, INT32 y, double segmentStart)
{
    const double segmentEnd = segmentStart + flight.stepMs;
    const double gap = double(settings.minFrameMs);
    const INT32 fromX = flight.keyX;
    const INT32 fromY = flight.keyY;
    INT32 lastX = fromX;
    INT32 lastY = fromY;
    double last = segmentStart;
    for (;;)
    {
        const double when = (std::max)(NowMs(), last + gap);
        // The game's own position is due before another picture could be seen.
        if (when + gap * 0.5 + 0.5 >= segmentEnd)
            break;
        WaitUntil(when);
        const double now = NowMs();
        const double part = (now - segmentStart) / flight.stepMs;
        if (part >= 1.0)
            break;
        last = now;
        const INT32 qx = fromX + Round(double(x - fromX) * part);
        const INT32 qy = fromY + Round(double(y - fromY) * part);
        if (qx == lastX && qy == lastY)
            continue;
        DrawInBetween(qx, qy);
        lastX = qx;
        lastY = qy;
    }
    WaitUntil(segmentEnd);
}

// Checks how the game draws this missile, once per flight. Smoothing needs the drawing coordinates to map onto the
// game's screen buffer the way the plugin expects; otherwise the flight is left to the game.
bool StartFlight(INT32 x, INT32 y)
{
    char text[256];
    const DrawCall &c = flight.call;
    if (flight.draw != SPRITE_DRAW)
    {
        std::snprintf(text, sizeof(text), "another hook sits on the %s draw call (0x%X): left as it is",
                      LOOPS[flight.kind].name, UINT(flight.draw));
        LogOnce(1u << (8 + flight.kind), text);
        return false;
    }
    H3WindowManager *windows = H3WindowManager::Get();
    H3LoadedPcx16 *screen = windows ? windows->screenPcx16 : nullptr;
    if (!screen || !screen->buffer || screen->width <= 0 || screen->height <= 0)
        return false;
    const INT32 pixelSize = screen->scanlineSize / screen->width;
    if ((pixelSize != 2 && pixelSize != 4) || c.pitch != screen->scanlineSize || c.sw <= 0 || c.sh <= 0 ||
        c.sw > MAX_SPRITE_SIDE || c.sh > MAX_SPRITE_SIDE)
    {
        std::snprintf(text, sizeof(text), "unknown screen layout (pixel %d, pitch %d / %d, sprite %dx%d)", pixelSize,
                      c.pitch, screen->scanlineSize, c.sw, c.sh);
        LogOnce(2, text);
        return false;
    }
    // Where the drawing buffer starts in the screen (HD mod moves the battle window into a bigger screen).
    if (c.dst < screen->buffer || c.dst - screen->buffer >= screen->scanlineSize * screen->height)
    {
        LogOnce(4, "the missile is not drawn into the game's screen buffer");
        return false;
    }
    const INT32 offset = INT32(c.dst - screen->buffer);
    if ((offset % c.pitch) % pixelSize != 0)
        return false;
    const INT32 offX = (offset % c.pitch) / pixelSize;
    const INT32 offY = offset / c.pitch;

    H3CombatManager *combat = H3CombatManager::Get();
    if (!combat || !combat->dlg)
        return false;
    const INT32 originX = combat->dlg->GetX();
    const INT32 originY = combat->dlg->GetY();
    // Either the buffer starts at the battle window, or it is the whole screen and the coordinates include the window.
    if (!(offX == 0 && offY == 0) && !(offX == originX && offY == originY))
    {
        std::snprintf(text, sizeof(text), "unknown battle window offset (buffer %d,%d, window %d,%d)", offX, offY,
                      originX, originY);
        LogOnce(8, text);
        return false;
    }
    const INT32 *rect = reinterpret_cast<const INT32 *>(BATTLE_RECT);
    Box battlefield;
    battlefield.l = rect[0] + originX;
    battlefield.t = rect[1] + originY;
    battlefield.r = rect[2] + originX;
    battlefield.b = rect[3] + originY;
    Box screenBox;
    screenBox.l = 0;
    screenBox.t = 0;
    screenBox.r = screen->width - 1;
    screenBox.b = screen->height - 1;
    battlefield = Intersect(battlefield, screenBox);
    if (battlefield.Empty())
        return false;
    // Every missile starts on the battlefield (shooter, tower, hero, catapult), so its centre is there if the
    // coordinates are understood.
    const INT32 centerX = x + offX + c.sw / 2;
    const INT32 centerY = y + offY + c.sh / 2;
    if (centerX < battlefield.l - c.sw || centerX > battlefield.r + c.sw || centerY < battlefield.t - c.sh ||
        centerY > battlefield.b + c.sh)
    {
        std::snprintf(text, sizeof(text), "%s missile start %d,%d is not on the battlefield %d,%d - %d,%d",
                      LOOPS[flight.kind].name, centerX, centerY, battlefield.l, battlefield.t, battlefield.r,
                      battlefield.b);
        LogOnce(16, text);
        return false;
    }

    flight.pixelSize = pixelSize;
    flight.offX = offX;
    flight.offY = offY;
    flight.screenW = screen->width;
    flight.screenH = screen->height;
    flight.battlefield = battlefield;
    saveBuffer.resize(size_t(c.sw) * size_t(c.sh) * size_t(pixelSize));
    return true;
}

// The game draws the missile at its next position (x, y).
INT32 OnDraw(Kind kind, HiHook *hook, const DrawCall &call, INT32 x, INT32 y)
{
    if (!flight.active || flight.kind != kind)
        return THISCALL_15(INT32, hook->GetDefaultFunc(), call.sprite, call.seq, call.frame, call.sx, call.sy, call.sw,
                           call.sh, call.dst, x, y, call.dw, call.dh, call.pitch, call.hflip, call.tblit);

    const double entry = NowMs();
    if (flight.keys == 0)
    {
        // First position, at the shooter. The game shows it and waits its own period.
        flight.keys = 1;
        flight.call = call;
        flight.draw = hook->GetDefaultFunc();
        flight.smooth = StartFlight(x, y);
        flight.keyX = x;
        flight.keyY = y;
        flight.firstKeyTime = entry;
        const INT32 result = CallDraw(call, x, y);
        if (flight.smooth)
            flight.shown = ToScreen(DrawableBox(x, y));
        flight.lastKeyTime = NowMs();
        return result;
    }

    ++flight.keys;
    if (flight.smooth && !flight.call.SameMissile(call))
    {
        LogOnce(32, "the missile drawing changed during a flight: the rest of it is left to the game");
        flight.smooth = false;
    }
    if (!flight.smooth)
    {
        flight.keyX = x;
        flight.keyY = y;
        return CallDraw(call, x, y);
    }

    double segmentStart = flight.lastKeyTime;
    if (flight.keys == 2)
    {
        // The time since the first position is the game's own period (plus drawing). The calculated period bounds it
        // in case something else held the game up once.
        double period = entry - flight.firstKeyTime;
        const INT32 native = NativePeriod(kind);
        if (native >= 0)
            period = (std::min)(period, double(native) + 1.0);
        double limited = 0.0;
        if (settings.maxSpeed > 0)
        {
            const double distance = std::sqrt(double(x - flight.keyX) * double(x - flight.keyX) +
                                              double(y - flight.keyY) * double(y - flight.keyY));
            limited = distance * 1000.0 / double(settings.maxSpeed);
        }
        flight.stepMs = (std::max)(period, limited);
        segmentStart = entry;
    }

    // In-between pictures use the sprite frame the game showed at its last position.
    if (flight.stepMs > 0.0)
        AnimateTo(x, y, segmentStart);
    RestoreInBetween();
    const INT32 result = CallDraw(call, x, y);
    // The game puts this position on the screen right after the call, over the area of both of its positions,
    // which also covers every in-between picture of this step.
    flight.call = call;
    flight.shown = ToScreen(DrawableBox(x, y));
    flight.keyX = x;
    flight.keyY = y;
    flight.lastKeyTime = NowMs();
    return result;
}

template <Kind K>
INT32 __stdcall DrawHook(HiHook *hook, void *sprite, INT32 seq, INT32 frame, INT32 sx, INT32 sy, INT32 sw, INT32 sh,
                         PUINT8 dst, INT32 x, INT32 y, INT32 dw, INT32 dh, INT32 pitch, INT32 hflip, INT32 tblit)
{
    const DrawCall call = {sprite, seq, frame, sx, sy, sw, sh, dst, dw, dh, pitch, hflip, tblit};
    return OnDraw(K, hook, call, x, y);
}

// ------------------------------------------------------------------------------------------------
// Flights
// ------------------------------------------------------------------------------------------------

// Starts a flight; returns the state of the flight around it (the Enchanters' magic arrow flies inside an archer
// shot) to be put back when this one ends.
Flight BeginFlight(Kind kind)
{
    const Flight outer = flight;
    flight = Flight();
    flight.active = true;
    flight.kind = kind;
    return outer;
}

void EndFlight(const Flight &outer)
{
    if (flight.smooth && loggedFlights[flight.kind] < 2)
    {
        ++loggedFlights[flight.kind];
        char text[192];
        std::snprintf(text, sizeof(text), "%s: %d game positions, %d in-between pictures, %.1f ms per step, period %d ms",
                      LOOPS[flight.kind].name, flight.keys, flight.inBetween, flight.stepMs,
                      NativePeriod(flight.kind));
        Log("Flight", text);
    }
    flight = outer;
}

// army::rangeAttack -> army::animateMissile(target). Also tells the ray hook which creature shoots.
void __stdcall ArcherShotHook(HiHook *hook, void *shooter, void *target)
{
    const INT32 outerType = currentShooterType;
    // army::m_creatureType, H3CombatCreature::type (+0x34)
    currentShooterType = shooter ? *reinterpret_cast<const INT32 *>(reinterpret_cast<const UINT8 *>(shooter) + 0x34)
                                 : -1;
    if (archersSmooth)
    {
        const Flight outer = BeginFlight(KIND_ARCHERS);
        THISCALL_2(void, hook->GetDefaultFunc(), shooter, target);
        EndFlight(outer);
    }
    else
        THISCALL_2(void, hook->GetDefaultFunc(), shooter, target);
    currentShooterType = outerType;
}

// combatManager::shootMissile(startX, startY, destX, destY, angles, missile)
void __stdcall TowerShotHook(HiHook *hook, void *combat, INT32 startX, INT32 startY, INT32 destX, INT32 destY,
                             const float *angles, void *missile)
{
    const Flight outer = BeginFlight(KIND_TOWERS);
    THISCALL_7(void, hook->GetDefaultFunc(), combat, startX, startY, destX, destY, angles, missile);
    EndFlight(outer);
}

// combatManager::shootAnimatedMissile(startX, startY, destX, destY, nsprites, angles, fileNames)
void __stdcall SpellShotHook(HiHook *hook, void *combat, INT32 startX, INT32 startY, INT32 destX, INT32 destY,
                             INT32 sprites, const float *angles, const char *const *fileNames)
{
    const Flight outer = BeginFlight(KIND_SPELLS);
    THISCALL_8(void, hook->GetDefaultFunc(), combat, startX, startY, destX, destY, sprites, angles, fileNames);
    EndFlight(outer);
}

// combatManager::shootBallisticMissile(startX, startY, destX, destY, missile)
void __stdcall CatapultShotHook(HiHook *hook, void *combat, INT32 startX, INT32 startY, INT32 destX, INT32 destY,
                                void *missile)
{
    const Flight outer = BeginFlight(KIND_CATAPULT);
    THISCALL_6(void, hook->GetDefaultFunc(), combat, startX, startY, destX, destY, missile);
    EndFlight(outer);
}

void *const FLIGHT_HOOKS[KIND_COUNT] = {
    reinterpret_cast<void *>(ArcherShotHook),
    reinterpret_cast<void *>(TowerShotHook),
    reinterpret_cast<void *>(SpellShotHook),
    reinterpret_cast<void *>(CatapultShotHook),
};

void *const DRAW_HOOKS[KIND_COUNT] = {
    reinterpret_cast<void *>(&DrawHook<KIND_ARCHERS>),
    reinterpret_cast<void *>(&DrawHook<KIND_TOWERS>),
    reinterpret_cast<void *>(&DrawHook<KIND_SPELLS>),
    reinterpret_cast<void *>(&DrawHook<KIND_CATAPULT>),
};

// ------------------------------------------------------------------------------------------------
// Rays
// ------------------------------------------------------------------------------------------------
// army::animateMissile, branch for creatures with the ray flag (homm3-decomp src/army.cpp):
//   g_combatManager->doBolt(1, startX, startY, targetX, targetY, 0, 0, 5, 4, color, 0, 0,
//                           distance / 15 + 15, 1, 0, 10, 0);
//   thickness 5 at the shooter, 4 at the target; color: Arch Mage BOLT_COLOR_2 (green), Beholder, Evil Eye, Psychic
//   and Magic Elemental BOLT_COLOR_4 (white), any other ray creature 0 (a plain 16-bit colour: black). Mods (the
//   creature editors' "ray colour") pass other values here.
//
// combatManager::drawBolt paints each step of the bolt as a span `thickness` pixels wide, across the bolt
// (resetBoltAngle: first = -(t >> 1), last = first + t - 1). The colour value decides each pixel:
//   0x12E green, 0x130 white   five-row table by the distance from the nearer edge (row 0 rim, row 4 middle):
//                              a span wider than 10 pixels reads past the table.
//   0x131 chain lightning      blue-white steps by that distance, any width.
//   0x12C, 0x12F spectrum      a fifteen-row rainbow by the position across the span (red .. yellow first, or
//                              purple .. blue first). addBolt lays their spans out for screen-edge flashes: from a
//                              source inside the screen always horizontally (m_shallow = 0), whatever the bolt's
//                              direction. A ray going sideways then gets its span along its own path - a one-pixel
//                              line - and a slanted one a thin red line with a yellow seam. That is the "red ray"
//                              of the creature editors.
//   anything else              a raw 16-bit pixel.
//
// The plugin hooks doBolt's call in the ray branch and may change the thickness and the colour value there. For the
// gradient colours it points drawBolt's six white and green table operands at tables of its own and fills the white
// one for the ray (dark rim, the colour, bright core), so they take the white table's path: spans across the bolt
// whatever its direction, any width up to 40. Green and white keep the game's five rows (stretched over wider
// rays); after every ray the plugin's tables hold the game's rows again, so every other bolt looks as before. The
// game's own tables are never changed.
//
// doBolt 0x5A5C20 and drawBolt 0x5A5440 belong to spells.obj, which sits 0x310 lower in homm3-decomp than in ERA
// (see Combat_UnrestrictedQuicksandLandMine). doBolt's speed-table relocation 0x5A5D0F turns into 0x5A601F, the
// operand ERA_SystemOptionsExtension rewrites (0x5A601C + 3). drawBolt's table operands come from homm3-decomp
// config/retail/reloc-aliases.tsv: white +2/+1/+0 at 0x5A55CA, 0x5A55DF, 0x5A5610, green at 0x5A5624, 0x5A5637,
// 0x5A5668; the green table sits 0x10 before the white one.
constexpr UINT DO_BOLT = 0x5A5F30;            // combatManager::doBolt, thiscall, 17 arguments
constexpr UINT DO_BOLT_SPEED_READ = 0x5A601C; // fmul dword ptr [reg*4 + s_combatSpeedMod]
constexpr UINT DRAW_BOLT = 0x5A5750;          // combatManager::drawBolt
constexpr UINT WHITE_TABLE_SITES[3] = {0x5A5920, 0x5A58EF, 0x5A58DA}; // operands: table + 0, + 1, + 2
constexpr UINT GREEN_TABLE_SITES[3] = {0x5A5978, 0x5A5947, 0x5A5934};
constexpr INT32 BOLT_SPECTRUM = 0x12C;
constexpr INT32 BOLT_GREEN = 0x12E;
constexpr INT32 BOLT_SPECTRUM_REVERSED = 0x12F;
constexpr INT32 BOLT_WHITE = 0x130;
constexpr INT32 BOLT_LIGHTNING = 0x131;
constexpr INT32 TABLE_RAY = 10;    // widest span the game's five-row tables cover
constexpr INT32 SPECTRUM_RAY = 15; // widest span the spectrum covers
constexpr INT32 WIDE_ROWS = 32;    // rows of the plugin's tables (a 40-pixel span needs 20)

// Colours. The numbers are the ones !!FU(SmoothMissiles_RayColor) takes.
enum Preset : INT32
{
    PRESET_RED = 1,
    PRESET_ORANGE,
    PRESET_YELLOW,
    PRESET_GREEN, // the game's (Arch Mage)
    PRESET_LIME,
    PRESET_CYAN,
    PRESET_BLUE,
    PRESET_PURPLE,
    PRESET_PINK,
    PRESET_WHITE, // the game's (Beholder)
    PRESET_BLACK,
    PRESET_LIGHTNING, // the game's chain lightning colours
    PRESET_COUNT = PRESET_LIGHTNING
};
constexpr INT32 COLOUR_RGB = 100;

struct PresetInfo
{
    LPCSTR name;
    INT32 bolt; // the game's colour value, or 0 for a gradient of r, g, b
    UINT8 r, g, b;
    float core; // how far the middle of a gradient goes towards white
};
const PresetInfo PRESETS[PRESET_COUNT + 1] = {
    {"none", 0, 0, 0, 0, 0.0f},
    {"red", 0, 230, 25, 20, 0.55f},
    {"orange", 0, 255, 120, 0, 0.55f},
    {"yellow", 0, 255, 215, 0, 0.55f},
    {"green", BOLT_GREEN, 0, 0, 0, 0.0f},
    {"lime", 0, 120, 230, 30, 0.55f},
    {"cyan", 0, 0, 205, 255, 0.55f},
    {"blue", 0, 35, 80, 255, 0.55f},
    {"purple", 0, 160, 50, 230, 0.55f},
    {"pink", 0, 255, 80, 190, 0.55f},
    {"white", BOLT_WHITE, 0, 0, 0, 0.0f},
    {"black", 0, 0, 0, 0, 0.12f},
    {"lightning", BOLT_LIGHTNING, 0, 0, 0, 0.0f},
};
constexpr float RGB_CORE = 0.55f;

enum WideTables
{
    WIDE_UNTRIED,
    WIDE_READY,
    WIDE_UNAVAILABLE
};
WideTables wideTables = WIDE_UNTRIED;
UINT8 gameWhite[5][3];
UINT8 gameGreen[5][3];
UINT8 wideWhite[WIDE_ROWS][3];
UINT8 wideGreen[WIDE_ROWS][3];
bool fixSpectrum = true;        // smooth_missiles.ray_color.fix_spectrum
std::vector<INT32> loggedTypes; // creature types whose first ray went to the log

// The hold of a finished ray. doBolt draws the ray in segments and shows each; when the ray has reached the target
// it calls drawFrame(true, false, false, 0, true, false) at once (its handleResets tail), which redraws the
// battlefield and so erases the ray. Nothing waits in between, so at the fast combat speeds the monitor often shows
// the ray half grown or not at all. While a creature's ray runs, the plugin's drawFrame hook catches that first call
// made from inside doBolt (by its return address), puts the whole ray on the screen once more and waits
// ray_hold_ms before letting the battlefield be redrawn.
constexpr UINT DRAW_FRAME = 0x493FC0;  // combatManager::drawFrame(update, limitCreature, limitDraw, delay, bg, wait)
constexpr UINT DO_BOLT_SIZE = 0x5C2;   // homm3-decomp: VA(0x005a5c20, 0x5C2)
bool rayHoldPending = false;           // a creature's ray is being drawn and has not been held yet
Box rayBox;                            // the ray's area, battle window coordinates

// "red", "4", "#FF8000" -> the colour of a look. False when the text is none of these.
bool ParseColour(const char *text, RayLook &look)
{
    if (!text)
        return false;
    while (*text == ' ')
        ++text;
    if (*text == '#')
    {
        char *end = nullptr;
        const unsigned long rgb = std::strtoul(text + 1, &end, 16);
        if (end != text + 7)
            return false;
        look.colour = COLOUR_RGB;
        look.r = UINT8(rgb >> 16);
        look.g = UINT8(rgb >> 8);
        look.b = UINT8(rgb);
        return true;
    }
    if (*text >= '0' && *text <= '9')
    {
        const long number = std::strtol(text, nullptr, 10);
        if (number < 0 || number > PRESET_COUNT)
            return false;
        look.colour = INT32(number);
        return true;
    }
    for (INT32 preset = 1; preset <= PRESET_COUNT; ++preset)
    {
        if (_stricmp(text, PRESETS[preset].name) == 0)
        {
            look.colour = preset;
            return true;
        }
    }
    return false;
}

// The json settings of a creature type (ALL_CREATURES: the general ones), read on first use.
const RayLook &JsonRay(INT32 type)
{
    const auto known = rayFromJson.find(type);
    if (known != rayFromJson.end())
        return known->second;
    RayLook look;
    char key[112];
    bool found = false;
    if (type == ALL_CREATURES)
    {
        INT32 value = EraJS::readInt("smooth_missiles.ray_thickness.start", found);
        if (found)
            look.start = Limit(value, 0, MAX_RAY);
        value = EraJS::readInt("smooth_missiles.ray_thickness.end", found);
        if (found)
            look.end = Limit(value, 0, MAX_RAY);
        value = EraJS::readInt("smooth_missiles.ray_color.fix_spectrum", found);
        if (found)
            fixSpectrum = value != 0;
        std::snprintf(key, sizeof(key), "smooth_missiles.ray_color.all");
    }
    else
    {
        std::snprintf(key, sizeof(key), "smooth_missiles.ray_thickness.creatures.%d.start", type);
        INT32 value = EraJS::readInt(key, found);
        if (found)
            look.start = Limit(value, 0, MAX_RAY);
        std::snprintf(key, sizeof(key), "smooth_missiles.ray_thickness.creatures.%d.end", type);
        value = EraJS::readInt(key, found);
        if (found)
            look.end = Limit(value, 0, MAX_RAY);
        std::snprintf(key, sizeof(key), "smooth_missiles.ray_color.creatures.%d", type);
    }
    const char *colour = EraJS::read(key, found);
    if (found && !ParseColour(colour, look))
    {
        char text[160];
        std::snprintf(text, sizeof(text), "%s = \"%s\" is not a colour (a name, 0..%d or #RRGGBB)", key, colour,
                      PRESET_COUNT);
        Log("Ray", text);
    }
    return rayFromJson.emplace(type, look).first->second;
}

const RayLook *ErmRay(INT32 type)
{
    const auto known = rayFromErm.find(type);
    return known == rayFromErm.end() ? nullptr : &known->second;
}

// What a ray of this creature type looks like: ERM for the type, ERM for all, json for the type, json for all.
RayLook ResolveRay(INT32 type)
{
    const RayLook *sources[4] = {ErmRay(type), ErmRay(ALL_CREATURES), type >= 0 ? &JsonRay(type) : nullptr,
                                 &JsonRay(ALL_CREATURES)};
    RayLook look;
    for (const RayLook *source : sources)
    {
        if (!source)
            continue;
        if (!look.start)
            look.start = source->start;
        if (!look.end)
            look.end = source->end;
        if (!look.colour && source->colour)
        {
            look.colour = source->colour;
            look.r = source->r;
            look.g = source->g;
            look.b = source->b;
        }
    }
    return look;
}

// The largest distance from the nearer edge drawBolt computes for a span of this thickness.
INT32 SpanHalf(INT32 thickness)
{
    const INT32 first = -(thickness >> 1);
    const INT32 last = first + thickness - 1;
    return (std::max)(-first - 1, last);
}

// The game's green and white rows, stretched over a ray's half-width (rim stays the rim, middle stays the middle);
// half 4 or less keeps them as they are.
void FillGameRows(INT32 half)
{
    for (INT32 row = 0; row < WIDE_ROWS; ++row)
    {
        const INT32 source = half <= 4 ? (std::min)(row, 4) : (std::min)(4, Round(row * 4.0 / half));
        std::memcpy(wideWhite[row], gameWhite[source], 3);
        std::memcpy(wideGreen[row], gameGreen[source], 3);
    }
}

UINT8 Mix(UINT8 from, UINT8 to, double part)
{
    return UINT8(Limit(Round(from + (double(to) - from) * part), 0, 255));
}

// A gradient in the plugin's white table: dark rim, the colour half way in, the core towards white.
void FillGradient(INT32 half, UINT8 r, UINT8 g, UINT8 b, float core)
{
    const UINT8 rim[3] = {Mix(r, 0, 0.3), Mix(g, 0, 0.3), Mix(b, 0, 0.3)};
    const UINT8 base[3] = {r, g, b};
    const UINT8 middle[3] = {Mix(r, 255, core), Mix(g, 255, core), Mix(b, 255, core)};
    for (INT32 row = 0; row < WIDE_ROWS; ++row)
    {
        const double part = half > 0 ? (std::min)(1.0, double(row) / half) : 0.5;
        for (INT32 c = 0; c < 3; ++c)
            wideWhite[row][c] = part < 0.5 ? Mix(rim[c], base[c], part * 2.0) : Mix(base[c], middle[c], part * 2.0 - 1.0);
    }
}

bool TableOperands(const UINT *sites, UINT &table)
{
    table = DwordAt(sites[0]);
    return DwordAt(sites[1]) == table + 1 && DwordAt(sites[2]) == table + 2 && InGameImage(table, 15);
}

UINT AddressOf(const void *pointer)
{
    return static_cast<UINT>(reinterpret_cast<UINT_PTR>(pointer));
}

// Points drawBolt's green and white table reads at the plugin's tables, the first time a ray needs it.
bool WideTablesReady()
{
    if (wideTables != WIDE_UNTRIED)
        return wideTables == WIDE_READY;
    wideTables = WIDE_UNAVAILABLE;
    const UINT8 entry = ByteAt(DRAW_BOLT);
    if (entry == 0xE9 || entry == 0xE8)
    {
        LogOnce(64, "drawBolt is taken over by another mod: green and white rays stay at most 10 pixels wide, "
                    "other colours are drawn as one flat colour");
        return false;
    }
    UINT white = 0;
    UINT green = 0;
    if (!TableOperands(WHITE_TABLE_SITES, white) || !TableOperands(GREEN_TABLE_SITES, green) || white != green + 0x10)
    {
        LogOnce(64, "drawBolt colour tables not where expected: green and white rays stay at most 10 pixels wide, "
                    "other colours are drawn as one flat colour");
        return false;
    }
    std::memcpy(gameWhite, reinterpret_cast<const void *>(white), sizeof(gameWhite));
    std::memcpy(gameGreen, reinterpret_cast<const void *>(green), sizeof(gameGreen));
    FillGameRows(0);
    for (UINT i = 0; i < 3; ++i)
    {
        patcherInstance->WriteDword(WHITE_TABLE_SITES[i], INT32(AddressOf(wideWhite) + i));
        patcherInstance->WriteDword(GREEN_TABLE_SITES[i], INT32(AddressOf(wideGreen) + i));
    }
    wideTables = WIDE_READY;
    Log("Ray", "drawBolt now reads the plugin's colour tables");
    return true;
}

// A 16-bit pixel (5-6-5) of r, g, b for drawBolt's raw path; kept off the six special values.
INT32 RawColour(UINT8 r, UINT8 g, UINT8 b)
{
    INT32 pixel = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
    if (pixel >= BOLT_SPECTRUM && pixel <= BOLT_LIGHTNING)
        pixel = BOLT_LIGHTNING + 1;
    return pixel;
}

LPCSTR ColourName(INT32 colour)
{
    switch (colour)
    {
    case 0:
        return "black (raw 0)";
    case BOLT_SPECTRUM:
        return "rainbow 0x12C";
    case 0x12D:
        return "0x12D (raw dark blue)";
    case BOLT_GREEN:
        return "green";
    case BOLT_SPECTRUM_REVERSED:
        return "rainbow 0x12F";
    case BOLT_WHITE:
        return "white";
    case BOLT_LIGHTNING:
        return "lightning";
    default:
        return "raw";
    }
}

// army::animateMissile -> combatManager::doBolt for a ray shot.
void __stdcall RayBoltHook(HiHook *hook, void *combat, INT32 handleResets, INT32 sourceX, INT32 sourceY, INT32 destX,
                           INT32 destY, INT32 splitFrequency, INT32 maxSplitLength, INT32 startThickness,
                           INT32 endThickness, INT32 color, INT32 distortMin, INT32 distortMax, INT32 segmentLength,
                           INT32 drawsPerSegment, INT32 distortAlways, INT32 delay, INT32 flashLighten)
{
    const INT32 type = currentShooterType;
    RayLook look = ResolveRay(type);
    INT32 start = look.start ? look.start : startThickness;
    INT32 end = look.end ? look.end : endThickness;

    // The colour asked for; the game's (or the creature editor's) when nothing is set.
    INT32 preset = look.colour;
    bool fixed = false;
    if (!preset && fixSpectrum && (color == BOLT_SPECTRUM || color == BOLT_SPECTRUM_REVERSED))
    {
        preset = color == BOLT_SPECTRUM ? PRESET_RED : PRESET_PURPLE;
        fixed = true;
    }
    INT32 bolt = color;
    bool gradient = false;
    if (preset == COLOUR_RGB)
        gradient = true;
    else if (preset >= 1 && preset <= PRESET_COUNT)
    {
        const PresetInfo &info = PRESETS[preset];
        if (info.bolt)
            bolt = info.bolt;
        else
        {
            gradient = true;
            look.r = info.r;
            look.g = info.g;
            look.b = info.b;
        }
    }
    const float core = preset == COLOUR_RGB ? RGB_CORE : PRESETS[preset >= 1 && preset <= PRESET_COUNT ? preset : 0].core;

    const bool tables = (gradient || bolt == BOLT_GREEN || bolt == BOLT_WHITE) &&
                        (gradient || start > TABLE_RAY || end > TABLE_RAY) && WideTablesReady();
    INT32 widest = MAX_RAY;
    if (gradient && tables)
        bolt = BOLT_WHITE;
    else if (gradient)
        bolt = RawColour(look.r, look.g, look.b);
    else if ((bolt == BOLT_GREEN || bolt == BOLT_WHITE) && !tables)
        widest = TABLE_RAY;
    else if (bolt == BOLT_SPECTRUM || bolt == BOLT_SPECTRUM_REVERSED)
        widest = SPECTRUM_RAY;
    start = Limit(start, 1, widest);
    end = Limit(end, 1, widest);
    if (tables)
    {
        const INT32 half = SpanHalf((std::max)(start, end));
        FillGameRows(half);
        if (gradient)
            FillGradient(half, look.r, look.g, look.b, core);
    }

    if (std::find(loggedTypes.begin(), loggedTypes.end(), type) == loggedTypes.end() && loggedTypes.size() < 32)
    {
        loggedTypes.push_back(type);
        char text[224];
        std::snprintf(text, sizeof(text),
                      "creature %d: colour %s 0x%X%s -> %s 0x%X (preset %d%s), thickness %d -> %d (game %d -> %d)",
                      type, ColourName(color), UINT(color), fixed ? " (rainbow fixed)" : "",
                      gradient && tables ? "gradient" : gradient ? "flat" : ColourName(bolt), UINT(bolt), preset,
                      preset == COLOUR_RGB ? " rgb" : "", start, end, startThickness, endThickness);
        Log("Ray", text);
    }

    // The area of the whole ray, as doBolt clamps its ends (addBolt) and widens its updates (half the thickness).
    const INT32 half = ((std::max)(start, end) >> 1) + 1;
    rayBox.l = (std::min)(Limit(sourceX, 0, 799), Limit(destX, 0, 799)) - half;
    rayBox.r = (std::max)(Limit(sourceX, 0, 799), Limit(destX, 0, 799)) + half;
    rayBox.t = (std::min)(Limit(sourceY, 0, 555), Limit(destY, 0, 555)) - half;
    rayBox.b = (std::max)(Limit(sourceY, 0, 555), Limit(destY, 0, 555)) + half;
    rayHoldPending = handleResets != 0 && settings.rayHoldMs > 0;
    THISCALL_18(void, hook->GetDefaultFunc(), combat, handleResets, sourceX, sourceY, destX, destY, splitFrequency,
                maxSplitLength, start, end, bolt, distortMin, distortMax, segmentLength, drawsPerSegment,
                distortAlways, delay, flashLighten);
    rayHoldPending = false;
    // Every other green or white bolt keeps the game's look.
    if (tables)
        FillGameRows(0);
}

// Shows the whole ray (battle window coordinates) on the monitor.
void ShowRay(void *combat)
{
    H3WindowManager *windows = H3WindowManager::Get();
    H3LoadedPcx16 *screen = windows ? windows->screenPcx16 : nullptr;
    H3CombatManager *battle = reinterpret_cast<H3CombatManager *>(combat);
    if (!screen || !battle || !battle->dlg)
        return;
    const INT32 originX = battle->dlg->GetX();
    const INT32 originY = battle->dlg->GetY();
    const INT32 *rect = reinterpret_cast<const INT32 *>(BATTLE_RECT);
    Box box = Intersect(rayBox, Box{rect[0], rect[1], rect[2], rect[3]});
    if (box.Empty())
        return;
    box.l += originX;
    box.r += originX;
    box.t += originY;
    box.b += originY;
    box = Intersect(box, Box{0, 0, screen->width - 1, screen->height - 1});
    if (box.Empty())
        return;
    THISCALL_5(void, UPDATE_SCREEN, windows, box.l, box.t, box.r - box.l + 1, box.b - box.t + 1);
}

// combatManager::drawFrame: holds a finished creature ray before doBolt's tail redraws the battlefield.
void __stdcall DrawFrameHook(HiHook *hook, void *combat, INT32 update, INT32 limitCreature, INT32 limitDraw,
                             INT32 delay, INT32 background, INT32 wait)
{
    if (rayHoldPending)
    {
        const UINT caller = UINT(hook->GetReturnAddress());
        if (caller > DO_BOLT && caller < DO_BOLT + DO_BOLT_SIZE)
        {
            rayHoldPending = false;
            const double until = NowMs() + double(settings.rayHoldMs);
            ShowRay(combat);
            WaitUntil(until);
        }
        else
        {
            char text[128];
            std::snprintf(text, sizeof(text), "ray hold: battlefield redrawn from 0x%X during a ray, not held", caller);
            LogOnce(128, text);
        }
    }
    THISCALL_7(void, hook->GetDefaultFunc(), combat, update, limitCreature, limitDraw, delay, background, wait);
}

// ------------------------------------------------------------------------------------------------
// ERM: !!FU(SmoothMissiles_RayThickness), !!FU(SmoothMissiles_RayColor), !!FU(SmoothMissiles_RayColorRGB)
// ------------------------------------------------------------------------------------------------
// Settings made by ERM win over the json ones, are kept in saved games (like ERM variables) and start empty in a
// new game. Creature -1 = every ray creature (a creature's own setting still wins).
constexpr LPCSTR SAVE_SECTION = "SmoothMissiles.Rays";
constexpr INT32 SAVE_MAGIC = 0x53594152; // "RAYS"
constexpr INT32 SAVE_VERSION = 1;
constexpr INT32 MAX_ERM_CREATURE = 9999;

struct SavedRay
{
    INT32 type, start, end, colour;
    UINT8 r, g, b, unused;
};

void ErmError(LPCSTR function, LPCSTR what)
{
    char text[256];
    std::snprintf(text, sizeof(text), "%s: %s", function, what);
    if (Era::ShowErmError)
        Era::ShowErmError(text);
    Log("ERM", text);
}

// The ERM settings of a type, or nullptr (after an error) when the type is not a creature number or -1.
RayLook *ErmLook(LPCSTR function, INT32 type)
{
    if (type < ALL_CREATURES || type > MAX_ERM_CREATURE)
    {
        ErmError(function, "creature must be a creature number, or -1 for all ray creatures");
        return nullptr;
    }
    return &rayFromErm[type];
}

void ForgetIfEmpty(INT32 type)
{
    const auto known = rayFromErm.find(type);
    if (known != rayFromErm.end() && known->second.Empty())
        rayFromErm.erase(known);
}

// !!FU(SmoothMissiles_RayThickness):P(creature)/(start)/(end);   1..40 pixels, 0 = back to json / game
void __stdcall OnRayThickness(Era::TEvent *)
{
    constexpr LPCSTR NAME = "SmoothMissiles_RayThickness";
    const INT32 type = Era::x[1];
    const INT32 start = Era::x[2];
    const INT32 end = Era::x[3];
    if (start < 0 || start > MAX_RAY || end < 0 || end > MAX_RAY)
    {
        ErmError(NAME, "thickness must be 1..40 (0 = back to the json / game value)");
        return;
    }
    RayLook *look = ErmLook(NAME, type);
    if (!look)
        return;
    look->start = start;
    look->end = end;
    ForgetIfEmpty(type);
}

// !!FU(SmoothMissiles_RayColor):P(creature)/(preset);   1..12, 0 = back to json / game
void __stdcall OnRayColor(Era::TEvent *)
{
    constexpr LPCSTR NAME = "SmoothMissiles_RayColor";
    const INT32 type = Era::x[1];
    const INT32 preset = Era::x[2];
    if (preset < 0 || preset > PRESET_COUNT)
    {
        ErmError(NAME, "colour must be 1..12 (0 = back to the json / game colour)");
        return;
    }
    RayLook *look = ErmLook(NAME, type);
    if (!look)
        return;
    look->colour = preset;
    look->r = look->g = look->b = 0;
    ForgetIfEmpty(type);
}

// !!FU(SmoothMissiles_RayColorRGB):P(creature)/(red)/(green)/(blue);   0..255 each
void __stdcall OnRayColorRGB(Era::TEvent *)
{
    constexpr LPCSTR NAME = "SmoothMissiles_RayColorRGB";
    const INT32 type = Era::x[1];
    const INT32 r = Era::x[2];
    const INT32 g = Era::x[3];
    const INT32 b = Era::x[4];
    if (r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255)
    {
        ErmError(NAME, "red, green and blue must be 0..255");
        return;
    }
    RayLook *look = ErmLook(NAME, type);
    if (!look)
        return;
    look->colour = COLOUR_RGB;
    look->r = UINT8(r);
    look->g = UINT8(g);
    look->b = UINT8(b);
}

void __stdcall OnNewGame(Era::TEvent *)
{
    rayFromErm.clear();
}

void __stdcall OnSavegameWrite(Era::TEvent *)
{
    const INT32 header[3] = {SAVE_MAGIC, SAVE_VERSION, INT32(rayFromErm.size())};
    Era::WriteSavegameSection(sizeof(header), const_cast<INT32 *>(header), SAVE_SECTION);
    for (const auto &entry : rayFromErm)
    {
        SavedRay record = {entry.first, entry.second.start, entry.second.end, entry.second.colour,
                           entry.second.r, entry.second.g, entry.second.b, 0};
        Era::WriteSavegameSection(sizeof(record), &record, SAVE_SECTION);
    }
}

void __stdcall OnSavegameRead(Era::TEvent *)
{
    rayFromErm.clear();
    INT32 header[3] = {};
    if (Era::ReadSavegameSection(sizeof(header), header, SAVE_SECTION) != sizeof(header))
        return; // a game saved without this plugin, or with nothing set by ERM
    if (header[0] != SAVE_MAGIC || header[1] != SAVE_VERSION || header[2] < 0 || header[2] > MAX_ERM_CREATURE + 2)
    {
        Log("Save", "unknown ray settings in the saved game, ignored");
        return;
    }
    for (INT32 i = 0; i < header[2]; ++i)
    {
        SavedRay record = {};
        if (Era::ReadSavegameSection(sizeof(record), &record, SAVE_SECTION) != sizeof(record))
            break;
        if (record.type < ALL_CREATURES || record.type > MAX_ERM_CREATURE)
            continue;
        RayLook look;
        look.start = Limit(record.start, 0, MAX_RAY);
        look.end = Limit(record.end, 0, MAX_RAY);
        look.colour = (record.colour >= 0 && record.colour <= PRESET_COUNT) || record.colour == COLOUR_RGB
                          ? record.colour
                          : 0;
        look.r = record.r;
        look.g = record.g;
        look.b = record.b;
        if (!look.Empty())
            rayFromErm[record.type] = look;
    }
}

void RegisterErm()
{
    Era::RegisterHandler(OnRayThickness, "SmoothMissiles_RayThickness");
    Era::RegisterHandler(OnRayColor, "SmoothMissiles_RayColor");
    Era::RegisterHandler(OnRayColorRGB, "SmoothMissiles_RayColorRGB");
    Era::RegisterHandler(OnNewGame, "OnBeforeErmInstructions");
    Era::RegisterHandler(OnSavegameWrite, "OnSavegameWrite");
    Era::RegisterHandler(OnSavegameRead, "OnSavegameRead");
}

// Hooks the doBolt call of the ray branch; returns a line for the log.
bool InstallRays(PatcherInstance *patcher, char *text, size_t size)
{
    if (!SpeedTableReadMatches(DO_BOLT_SPEED_READ))
    {
        std::snprintf(text, size, "rays: doBolt code at 0x%X is not the known one, left as it is", DO_BOLT_SPEED_READ);
        return false;
    }
    const UINT call = FindCallTo(LOOPS[KIND_ARCHERS], DO_BOLT);
    if (!call)
    {
        std::snprintf(text, size, "rays: doBolt call not found in army::animateMissile, left as it is");
        return false;
    }
    patcher->WriteHiHook(call, CALL_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(RayBoltHook));
    if (settings.rayHoldMs > 0)
        patcher->WriteHiHook(DRAW_FRAME, SPLICE_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(DrawFrameHook));
    const RayLook &all = JsonRay(ALL_CREATURES);
    std::snprintf(text, size,
                  "rays: doBolt call 0x%X, thickness %d -> %d (0 = game 5 -> 4), colour %d, fix_spectrum %d, hold %d ms",
                  call, all.start, all.end, all.colour, fixSpectrum ? 1 : 0, settings.rayHoldMs);
    return true;
}

// Hooks one kind; returns a line for the log.
void InstallKind(PatcherInstance *patcher, Kind kind, char *text, size_t size)
{
    const Loop &loop = LOOPS[kind];
    if (!settings.kinds[kind])
    {
        std::snprintf(text, size, "%s off", loop.name);
        return;
    }
    if (!PeriodTableReadMatches(kind))
    {
        std::snprintf(text, size, "%s: code at 0x%X is not the known one, left as it is", loop.name, loop.periodTable);
        return;
    }

    UINT drawCall = 0;
    if (kind == KIND_ARCHERS)
    {
        // Known call sites; another plugin (Combat_MVStackActions) hooks the shot call too.
        if (ByteAt(ARCHER_DRAW_CALL) == 0xE8 && ByteAt(ARCHER_SHOT_CALL) == 0xE8)
            drawCall = ARCHER_DRAW_CALL;
    }
    else
        drawCall = FindCallTo(loop, SPRITE_DRAW);
    if (!drawCall)
    {
        std::snprintf(text, size, "%s: sprite draw call not found in 0x%X..0x%X, left as it is", loop.name,
                      loop.function, loop.function + loop.size);
        return;
    }

    // The archers' shot call (army::rangeAttack) is hooked once in Install: the ray thickness needs it too.
    if (kind == KIND_ARCHERS)
        archersSmooth = true;
    else
        patcher->WriteHiHook(loop.function, SPLICE_, EXTENDED_, THISCALL_, FLIGHT_HOOKS[kind]);
    patcher->WriteHiHook(drawCall, CALL_, EXTENDED_, THISCALL_, DRAW_HOOKS[kind]);
    std::snprintf(text, size, "%s: draw call 0x%X (to 0x%X), period %d ms", loop.name, drawCall,
                  drawCall + 5 + IntAt(drawCall + 1), NativePeriod(kind));
}
} // namespace

void Install(PatcherInstance *patcher)
{
    static bool installed = false;
    if (installed || !patcher)
        return;
    installed = true;
    patcherInstance = patcher;
    // The ERM functions exist even when the plugin is switched off, so scripts calling them keep working.
    RegisterErm();

    settings.Load();
    if (!settings.enabled)
    {
        Log("Init", "disabled (smooth_missiles.enabled = 0)");
        return;
    }
    char text[256];
    std::snprintf(text, sizeof(text), "max_speed %d px/s, min_frame_ms %d", settings.maxSpeed, settings.minFrameMs);
    Log("Init", text);
    for (INT32 kind = 0; kind < KIND_COUNT; ++kind)
    {
        InstallKind(patcher, Kind(kind), text, sizeof(text));
        Log("Init", text);
    }
    const bool rays = InstallRays(patcher, text, sizeof(text));
    Log("Init", text);
    // army::rangeAttack -> army::animateMissile: archer flights and the shooter's creature type for the rays.
    if ((archersSmooth || rays) && ByteAt(ARCHER_SHOT_CALL) == 0xE8)
        patcher->WriteHiHook(ARCHER_SHOT_CALL, CALL_, EXTENDED_, THISCALL_, FLIGHT_HOOKS[KIND_ARCHERS]);
}
} // namespace smooth_missiles
