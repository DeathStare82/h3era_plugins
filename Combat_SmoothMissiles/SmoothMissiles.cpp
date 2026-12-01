#include "SmoothMissiles.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

// How the game flies a missile (homm3-decomp, src/army.cpp, army::animateMissile, matched 100% to retail):
//
//   nframes = (distance + 20) / 40;   step = (target - start) / nframes;
//   missileperiod = (int)(s_combatSpeedMod[combat speed] * 33.0f);
//   for (frame = 0; frame < nframes; frame++) {
//       nextFrameTime = GameTime::get() + missileperiod;
//       if (frame != 0) { saved.Draw(screen, x, y); x += stepX; y += stepY; }  // erase the previous position
//       saved.Grab(screen, x, y);                                              // background of the new one
//       m_missileIcon->Draw(0, missileFrame, 0, 0, w, h, screen, x, y, mirror, true);   // <- hooked call
//       g_windowManager->updateScreen(old rectangle + new rectangle, cut to the battlefield);
//       GameTime::delayTil(nextFrameTime);
//   }
//
// The missile always jumps about 40 pixels; only the wait between the jumps follows the combat speed. At the fast
// speeds the wait is 0..13 ms, shorter than the monitor shows one picture, so the arrow is seen in a few places.
//
// The plugin hooks the sprite draw call of that loop. When the game is about to draw the missile at its next
// position, its screen buffer holds the clean battlefield at the old and at the new position (the game has just
// erased the old one and saved the background of the new one). The plugin shows the missile at in-between
// positions taken from the clock, saving and restoring the background under each of them itself, and lets the game
// draw its own position when that position is due. The game's save buffer, update rectangle and wait stay as they
// were, so nothing is left behind on the battlefield. Optionally each step lasts at least as long as max_speed
// allows, which keeps fast missiles on the screen long enough to be seen.
//
// Addresses (h3era.exe, the SoD 3.2 layout H3API uses). army.obj of homm3-decomp (GOG Complete 4.0) sits 0x2E0
// higher: animateMissile 0x43F2C0 -> 0x43EFE0, rangeAttack 0x43F900 -> 0x43F620. The same shift turns the two
// speed-table relocations of animateMissile (0x43F538, 0x43F675) into 0x43F258 and 0x43F395, the operands that
// ERA_SystemOptionsExtension rewrites (0x43F255 + 3, 0x43F392 + 3).

namespace smooth_missiles
{
namespace
{
constexpr LPCSTR LOG_SOURCE = "SmoothMissiles";

constexpr UINT RANGE_ATTACK_CALL = 0x43F6FC; // army::rangeAttack: call army::animateMissile(target), thiscall
constexpr UINT MISSILE_DRAW_CALL = 0x43F4AA; // army::animateMissile, flight loop: call CSprite::Draw
constexpr UINT SPRITE_DRAW = 0x47B610;       // CSprite::Draw(seq, frame, sx, sy, sw, sh, dst, dx, dy, dw, dh, dpitch,
                                             //               hflip, tblit), thiscall
constexpr UINT UPDATE_SCREEN = 0x603190;     // heroWindowManager::updateScreen(x, y, w, h), thiscall, screen pixels
constexpr UINT DELAY_MS = 0x4F8A50;          // GameTime::delay(ms), fastcall: waits, handles messages and sound
constexpr UINT BATTLE_RECT = 0x694F68;       // combatManager::s_combatAreaLimits {0, 0, 799, 555}, inclusive

// missileperiod = (int)(s_combatSpeedMod[g_config.m_combatSpeed] * 33.0f), read the way the game reads it:
constexpr UINT PERIOD_SPEED_OPERAND = 0x43F387; // mov eax, [g_config.m_combatSpeed]  (A1 imm32 at 0x43F386)
constexpr UINT PERIOD_TABLE_LOAD = 0x43F392;    // fld dword ptr [eax*4 + table]       (D9 04 85 imm32)
constexpr UINT PERIOD_FACTOR_MUL = 0x43F399;    // fmul dword ptr [33.0f]              (D8 0D imm32)
constexpr UINT COMBAT_SPEED = 0x69883C;         // g_config.m_combatSpeed (MvBattleErm uses the same address)

constexpr INT32 MAX_SPRITE_SIDE = 1024;

struct Settings
{
    BOOL enabled = TRUE;
    INT32 maxSpeed = 2000; // pixels per second; 0 = the game's own speed
    INT32 minFrameMs = 4;  // shortest time between two pictures; 0 = as often as possible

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

    bool SameAs(const DrawCall &o) const
    {
        return sprite == o.sprite && seq == o.seq && frame == o.frame && sx == o.sx && sy == o.sy && sw == o.sw &&
               sh == o.sh && dst == o.dst && dw == o.dw && dh == o.dh && pitch == o.pitch && hflip == o.hflip &&
               tblit == o.tblit;
    }
};

struct Flight
{
    bool active = false; // army::animateMissile is running
    bool smooth = false; // the drawing of this flight passed the checks
    INT32 keys = 0;      // positions the game has drawn
    INT32 inBetween = 0; // pictures the plugin has shown
    DrawCall call = {};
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

struct PeriodCode
{
    bool known = false;
    UINT speedAddress = 0;
    bool factorIsDouble = false;
    UINT factorAddress = 0;
};

Settings settings;
Flight flight;
PeriodCode periodCode;
std::vector<UINT8> saveBuffer;
UINT loggedOnce = 0;
INT32 loggedFlights = 0;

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
// The game's missile period
// ------------------------------------------------------------------------------------------------

bool PeriodCodeMatches()
{
    const UINT8 *fld = reinterpret_cast<const UINT8 *>(PERIOD_TABLE_LOAD);
    if (fld[0] != 0xD9 || fld[1] != 0x04 || (fld[2] & 0xC7) != 0x85)
        return false;
    const UINT8 index = (fld[2] >> 3) & 7;
    // The speed is loaded right before: A1 imm32 (eax) or 8B /r with a 32-bit address (other registers).
    const UINT8 *load = reinterpret_cast<const UINT8 *>(PERIOD_SPEED_OPERAND);
    const bool loadMatches = (index == 0 && load[-1] == 0xA1) || (load[-2] == 0x8B && load[-1] == (0x05 | index << 3));
    if (!loadMatches)
        return false;
    const UINT8 *mul = reinterpret_cast<const UINT8 *>(PERIOD_FACTOR_MUL);
    return (mul[0] == 0xD8 || mul[0] == 0xDC) && mul[1] == 0x0D;
}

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

void ResolvePeriodCode()
{
    if (!PeriodCodeMatches())
        return;
    const UINT speedAddress = DwordAt(PERIOD_SPEED_OPERAND);
    const bool factorIsDouble = ByteAt(PERIOD_FACTOR_MUL) == 0xDC;
    const UINT factorAddress = DwordAt(PERIOD_FACTOR_MUL + 2);
    if (speedAddress != COMBAT_SPEED || !InGameImage(factorAddress, factorIsDouble ? 8 : 4))
        return;
    periodCode.speedAddress = speedAddress;
    periodCode.factorIsDouble = factorIsDouble;
    periodCode.factorAddress = factorAddress;
    periodCode.known = true;
}

// The wait the game puts after each missile position, in ms; -1 when its code is not the known one.
// The speed table is read through the instruction every time: ERA_SystemOptionsExtension replaces it.
INT32 NativePeriod()
{
    if (!periodCode.known || !PeriodCodeMatches())
        return -1;
    const INT32 speed = *reinterpret_cast<const INT32 *>(periodCode.speedAddress);
    const float *table = *reinterpret_cast<float *const *>(PERIOD_TABLE_LOAD + 3);
    if (speed < 0 || speed > 63 || !table)
        return -1;
    const double factor = periodCode.factorIsDouble ? *reinterpret_cast<const double *>(periodCode.factorAddress)
                                                    : double(*reinterpret_cast<const float *>(periodCode.factorAddress));
    const double period = double(table[speed]) * factor;
    if (!(period >= 0.0 && period < 10000.0))
        return -1;
    return INT32(period);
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
        std::snprintf(text, sizeof(text), "another hook sits on the missile draw call (0x%X): flights are left as they are",
                      UINT(flight.draw));
        LogOnce(1, text);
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
    // The missile starts at the shooter, so its centre is on the battlefield if the coordinates are understood.
    const INT32 centerX = x + offX + c.sw / 2;
    const INT32 centerY = y + offY + c.sh / 2;
    if (centerX < battlefield.l - c.sw || centerX > battlefield.r + c.sw || centerY < battlefield.t - c.sh ||
        centerY > battlefield.b + c.sh)
    {
        std::snprintf(text, sizeof(text), "missile start %d,%d is not on the battlefield %d,%d - %d,%d", centerX,
                      centerY, battlefield.l, battlefield.t, battlefield.r, battlefield.b);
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

// ------------------------------------------------------------------------------------------------
// Hooks
// ------------------------------------------------------------------------------------------------

// army::rangeAttack -> army::animateMissile: one missile flight.
void __stdcall RangeAttackHook(HiHook *hook, void *shooter, void *target)
{
    flight = Flight();
    flight.active = true;
    THISCALL_2(void, hook->GetDefaultFunc(), shooter, target);
    if (flight.smooth && loggedFlights < 3)
    {
        ++loggedFlights;
        char text[192];
        std::snprintf(text, sizeof(text), "%d game positions, %d in-between pictures, %.1f ms per step, period %d ms",
                      flight.keys, flight.inBetween, flight.stepMs, NativePeriod());
        Log("Flight", text);
    }
    flight = Flight();
}

// The game draws the missile at its next position (x, y).
INT32 __stdcall MissileDrawHook(HiHook *hook, void *sprite, INT32 seq, INT32 frame, INT32 sx, INT32 sy, INT32 sw,
                                INT32 sh, PUINT8 dst, INT32 x, INT32 y, INT32 dw, INT32 dh, INT32 pitch, INT32 hflip,
                                INT32 tblit)
{
    const DrawCall call = {sprite, seq, frame, sx, sy, sw, sh, dst, dw, dh, pitch, hflip, tblit};
    if (!flight.active)
        return THISCALL_15(INT32, hook->GetDefaultFunc(), sprite, seq, frame, sx, sy, sw, sh, dst, x, y, dw, dh, pitch,
                           hflip, tblit);

    const double entry = NowMs();
    if (flight.keys == 0)
    {
        // First position: at the shooter. The game shows it and waits its own period.
        flight.keys = 1;
        flight.call = call;
        flight.draw = hook->GetDefaultFunc();
        flight.smooth = settings.enabled && StartFlight(x, y);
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
    if (flight.smooth && !flight.call.SameAs(call))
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
        const INT32 native = NativePeriod();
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

    if (flight.stepMs > 0.0)
        AnimateTo(x, y, segmentStart);
    RestoreInBetween();
    const INT32 result = CallDraw(call, x, y);
    // The game puts this position on the screen right after the call, over the area of both of its positions,
    // which also covers every in-between picture of this step.
    flight.shown = ToScreen(DrawableBox(x, y));
    flight.keyX = x;
    flight.keyY = y;
    flight.lastKeyTime = NowMs();
    return result;
}
} // namespace

void Install(PatcherInstance *patcher)
{
    static bool installed = false;
    if (installed || !patcher)
        return;
    installed = true;

    settings.Load();
    char text[256];
    if (!settings.enabled)
    {
        Log("Init", "disabled (smooth_missiles.enabled = 0)");
        return;
    }
    if (ByteAt(MISSILE_DRAW_CALL) != 0xE8 || ByteAt(RANGE_ATTACK_CALL) != 0xE8)
    {
        std::snprintf(text, sizeof(text), "the missile code is not the known one (0x%X: %02X, 0x%X: %02X); nothing hooked",
                      MISSILE_DRAW_CALL, ByteAt(MISSILE_DRAW_CALL), RANGE_ATTACK_CALL, ByteAt(RANGE_ATTACK_CALL));
        Log("Init", text);
        return;
    }
    const UINT drawTarget = MISSILE_DRAW_CALL + 5 + IntAt(MISSILE_DRAW_CALL + 1);
    ResolvePeriodCode();

    patcher->WriteHiHook(RANGE_ATTACK_CALL, CALL_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(RangeAttackHook));
    patcher->WriteHiHook(MISSILE_DRAW_CALL, CALL_, EXTENDED_, THISCALL_, reinterpret_cast<void *>(MissileDrawHook));

    std::snprintf(text, sizeof(text),
                  "hooked; draw call goes to 0x%X (game 0x%X); max_speed %d px/s, min_frame_ms %d; missile period code %s",
                  drawTarget, SPRITE_DRAW, settings.maxSpeed, settings.minFrameMs,
                  periodCode.known ? "found" : "not found (measured instead)");
    Log("Init", text);
}
} // namespace smooth_missiles
