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

// Ray thickness settings (see "Ray thickness" below). 0 = the game's value.
constexpr INT32 MAX_RAY = 40;
struct RayWidth
{
    INT32 start = 0;
    INT32 end = 0;
};
RayWidth rayDefault;                     // smooth_missiles.ray_thickness.start / end
std::map<INT32, RayWidth> rayByCreature; // smooth_missiles.ray_thickness.creatures.<type>.start / end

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
    value = EraJS::readInt("smooth_missiles.ray_thickness.start", found);
    if (found)
        rayDefault.start = Limit(value, 0, MAX_RAY);
    value = EraJS::readInt("smooth_missiles.ray_thickness.end", found);
    if (found)
        rayDefault.end = Limit(value, 0, MAX_RAY);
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
// Ray thickness
// ------------------------------------------------------------------------------------------------
// army::animateMissile, branch for creatures with the ray flag (homm3-decomp src/army.cpp):
//   g_combatManager->doBolt(1, startX, startY, targetX, targetY, 0, 0, 5, 4, color, 0, 0,
//                           distance / 15 + 15, 1, 0, 10, 0);
//   thickness 5 at the shooter, 4 at the target; color: Arch Mage BOLT_COLOR_2 (green), Beholder, Evil Eye, Psychic
//   and Magic Elemental BOLT_COLOR_4 (white), any other ray creature 0 (a plain 16-bit colour: black).
// combatManager::drawBolt paints each step of the bolt as a span `thickness` pixels wide (resetBoltAngle: first =
// -(t >> 1), last = first + t - 1). Green and white take each pixel's colour from a five-row table indexed by its
// distance from the nearer edge of the span (row 0 = rim, row 4 = middle), so a span wider than 10 pixels would read
// past the table. For wider green or white rays the plugin points drawBolt's six table operands at tables of its own
// and fills them for each ray with the five original rows stretched over that ray's half-width; for rays up to 10
// pixels they hold the original rows, so those look exactly as before. The game's tables are never changed.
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
constexpr INT32 BOLT_COLOR_GREEN = 0x12E;
constexpr INT32 BOLT_COLOR_WHITE = 0x130;
constexpr INT32 TABLE_RAY = 10;  // widest span the game's five-row tables cover
constexpr INT32 WIDE_ROWS = 32;  // rows of the plugin's tables (a 40-pixel span needs 20)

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
INT32 wideHalf = -1; // half-width the plugin's tables are filled for
INT32 loggedRays = 0;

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

const RayWidth &CreatureRay(INT32 type)
{
    const auto known = rayByCreature.find(type);
    if (known != rayByCreature.end())
        return known->second;
    RayWidth width;
    if (type >= 0)
    {
        char key[96];
        bool found = false;
        std::snprintf(key, sizeof(key), "smooth_missiles.ray_thickness.creatures.%d.start", type);
        INT32 value = EraJS::readInt(key, found);
        if (found)
            width.start = Limit(value, 0, MAX_RAY);
        std::snprintf(key, sizeof(key), "smooth_missiles.ray_thickness.creatures.%d.end", type);
        value = EraJS::readInt(key, found);
        if (found)
            width.end = Limit(value, 0, MAX_RAY);
    }
    return rayByCreature.emplace(type, width).first->second;
}

// The largest distance from the nearer edge drawBolt computes for a span of this thickness.
INT32 SpanHalf(INT32 thickness)
{
    const INT32 first = -(thickness >> 1);
    const INT32 last = first + thickness - 1;
    return (std::max)(-first - 1, last);
}

// Row r of the plugin's tables: the game's row r while the ray fits the game's table, else the five rows stretched
// over the ray's half-width (rim stays the rim, middle stays the middle).
void FillWideTables(INT32 half)
{
    if (half == wideHalf)
        return;
    wideHalf = half;
    for (INT32 row = 0; row < WIDE_ROWS; ++row)
    {
        const INT32 source = half <= 4 ? (std::min)(row, 4) : (std::min)(4, Round(row * 4.0 / half));
        std::memcpy(wideWhite[row], gameWhite[source], 3);
        std::memcpy(wideGreen[row], gameGreen[source], 3);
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
        LogOnce(64, "drawBolt is taken over by another mod: green and white rays stay at most 10 pixels wide");
        return false;
    }
    UINT white = 0;
    UINT green = 0;
    if (!TableOperands(WHITE_TABLE_SITES, white) || !TableOperands(GREEN_TABLE_SITES, green) || white != green + 0x10)
    {
        LogOnce(64, "drawBolt colour tables not where expected: green and white rays stay at most 10 pixels wide");
        return false;
    }
    std::memcpy(gameWhite, reinterpret_cast<const void *>(white), sizeof(gameWhite));
    std::memcpy(gameGreen, reinterpret_cast<const void *>(green), sizeof(gameGreen));
    wideHalf = -1;
    FillWideTables(0);
    for (UINT i = 0; i < 3; ++i)
    {
        patcherInstance->WriteDword(WHITE_TABLE_SITES[i], INT32(AddressOf(wideWhite) + i));
        patcherInstance->WriteDword(GREEN_TABLE_SITES[i], INT32(AddressOf(wideGreen) + i));
    }
    wideTables = WIDE_READY;
    Log("Ray", "drawBolt now reads the plugin's colour tables: green and white rays can be up to 40 pixels wide");
    return true;
}

// army::animateMissile -> combatManager::doBolt for a ray shot.
void __stdcall RayBoltHook(HiHook *hook, void *combat, INT32 handleResets, INT32 sourceX, INT32 sourceY, INT32 destX,
                           INT32 destY, INT32 splitFrequency, INT32 maxSplitLength, INT32 startThickness,
                           INT32 endThickness, INT32 color, INT32 distortMin, INT32 distortMax, INT32 segmentLength,
                           INT32 drawsPerSegment, INT32 distortAlways, INT32 delay, INT32 flashLighten)
{
    const RayWidth &creature = CreatureRay(currentShooterType);
    INT32 start = creature.start ? creature.start : rayDefault.start ? rayDefault.start : startThickness;
    INT32 end = creature.end ? creature.end : rayDefault.end ? rayDefault.end : endThickness;
    const bool tabled = color == BOLT_COLOR_GREEN || color == BOLT_COLOR_WHITE;
    INT32 widest = MAX_RAY;
    if (tabled && (start > TABLE_RAY || end > TABLE_RAY) && !WideTablesReady())
        widest = TABLE_RAY;
    start = Limit(start, 1, widest);
    end = Limit(end, 1, widest);
    if (tabled && wideTables == WIDE_READY)
        FillWideTables(SpanHalf((std::max)(start, end)));
    if (loggedRays < 3 && (start != startThickness || end != endThickness))
    {
        ++loggedRays;
        char text[128];
        std::snprintf(text, sizeof(text), "creature %d: thickness %d -> %d (game %d -> %d), colour 0x%X",
                      currentShooterType, start, end, startThickness, endThickness, UINT(color));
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
                maxSplitLength, start, end, color, distortMin, distortMax, segmentLength, drawsPerSegment,
                distortAlways, delay, flashLighten);
    rayHoldPending = false;
    // Any other green or white bolt keeps the game's look.
    if (tabled && wideTables == WIDE_READY)
        FillWideTables(0);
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
    std::snprintf(text, size, "rays: doBolt call 0x%X, thickness %d -> %d (0 = game 5 -> 4), hold %d ms", call,
                  rayDefault.start, rayDefault.end, settings.rayHoldMs);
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
        // Known call sites; another plugin (Combat_SwitchingCreatureAction) hooks the shot call too.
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
