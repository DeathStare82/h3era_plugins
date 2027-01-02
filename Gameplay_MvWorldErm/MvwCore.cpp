#include "MvwCore.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace mvw
{
UINT hookBits = 0;

namespace
{
std::string LogPath()
{
    char path[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    std::string dir(path, n);
    const size_t slash = dir.find_last_of("\\/");
    dir = slash == std::string::npos ? std::string() : dir.substr(0, slash + 1);
    return dir + "MvWorldErm.log";
}
} // namespace

// Opened, written and closed for every line, so that the lines before a crash are on disk.
void Log(const char *format, ...)
{
    static bool started = false;
    FILE *file = fopen(LogPath().c_str(), started ? "a" : "w");
    if (!file)
        return;
    if (!started)
    {
        started = true;
        SYSTEMTIME t;
        GetLocalTime(&t);
        fprintf(file, "MV_WorldErm %d, %04d-%02d-%02d %02d:%02d:%02d\n", int(PLUGIN_VERSION), t.wYear, t.wMonth,
                t.wDay, t.wHour, t.wMinute, t.wSecond);
    }
    va_list args;
    va_start(args, format);
    vfprintf(file, format, args);
    va_end(args);
    fputc('\n', file);
    fclose(file);
}

std::string CodeBytes(UINT address, INT32 count)
{
    std::string text;
    char hex[8];
    for (INT32 i = 0; i < count; ++i)
    {
        sprintf(hex, i ? " %02X" : "%02X", UINT(ByteAt(address + i)));
        text += hex;
    }
    return text;
}

bool HookAllowed(const char *key)
{
    bool found = false;
    const std::string full = std::string("mv_world_erm.hooks.") + key;
    const INT32 value = EraJS::readInt(full.c_str(), found);
    if (found && value == 0)
    {
        Log("  %-18s off in Lang/mv_world_erm.json (hooks.%s = 0)", key, key);
        return false;
    }
    return true;
}

namespace
{
constexpr UINT CALL_SEARCH = 0x60; // perWeek and perMonth are called in the first lines of perDay

bool CallsNearStart(UINT function, UINT target)
{
    for (UINT at = function; at < function + CALL_SEARCH; ++at)
        if (ByteAt(at) == 0xE8 && at + 5 + UINT(IntAt(at + 1)) == target)
            return true;
    return false;
}

bool Recognized(const Signature &signature)
{
    INT32 wrong = 0;
    for (const Operand &operand : signature.operands)
    {
        // Another mod's jump at the very start (5 bytes) is no problem: patcher_x86 runs both.
        if (!operand.value || (operand.offset < 5 && ByteAt(signature.function) == 0xE9))
            continue;
        const UINT value = UINT(IntAt(signature.function + operand.offset));
        if (value == operand.value)
            continue;
        ++wrong;
        Log("    +0x%X holds 0x%X, expected 0x%X", operand.offset, value, operand.value);
    }
    for (const UINT target : signature.calls)
    {
        if (!target || CallsNearStart(signature.function, target))
            continue;
        // A mod may have put its own function around the weekly or monthly one; the other marks still have to fit.
        Log("    no direct call of 0x%X", target);
    }
    return wrong == 0;
}
} // namespace

bool InstallHook(PatcherInstance *pi, const Signature &signature, INT32 calltype, void *replacement)
{
    if (!HookAllowed(signature.name))
        return false;
    const bool known = Recognized(signature);
    Log("  %-18s 0x%06X  %s  %s", signature.name, signature.function, CodeBytes(signature.function, 10).c_str(),
        known ? "connected" : "NOT connected: the game's code is different here");
    if (!known || !pi->WriteHiHook(signature.function, SPLICE_, EXTENDED_, calltype, replacement))
        return false;
    hookBits |= signature.bit;
    return true;
}

void ShowError(const char *function, const char *key, const char *english)
{
    bool found = false;
    const std::string full = std::string("mv_world_erm.error.") + key;
    const char *translated = EraJS::read(full.c_str(), found);
    const std::string text = std::string(function) + ": " + (found && translated ? translated : english);
    Log("error: %s: %s", function, english);
    if (Era::ShowErmError)
        Era::ShowErmError(text.c_str());
}

// ERA's own command for it: !!FU:S(number)/?(result), 0 = written with ?, 1 = a plain value, 2 = with d. The result goes
// through y1, which is free here: ERA gives every function call its own y variables.
namespace
{
INT32 AskErm(const char *command)
{
    constexpr INT32 UNKNOWN = -1;
    if (!Era::ExecErmCmd)
        return UNKNOWN;
    const INT32 saved = Era::y[1];
    Era::y[1] = UNKNOWN;
    Era::ExecErmCmd(command);
    const INT32 answer = Era::y[1];
    Era::y[1] = saved;
    return answer;
}
} // namespace

namespace
{
constexpr INT32 WRITTEN_ASK = 0, WRITTEN_D = 2;

INT32 HowWritten(INT32 parameter)
{
    char command[32];
    sprintf(command, "FU:S%d/?y1;", int(parameter));
    return AskErm(command);
}
} // namespace

bool IsQuestion(INT32 parameter)
{
    return HowWritten(parameter) == WRITTEN_ASK;
}

bool Given(INT32 parameter, INT32 now, INT32 &value)
{
    value = now;
    if (parameter > ParameterCount())
        return false;
    const INT32 written = HowWritten(parameter);
    if (written == WRITTEN_ASK)
        return false;
    value = written == WRITTEN_D ? now + Era::x[parameter] : Era::x[parameter];
    return true;
}

// !!FU:A?(result)
INT32 ParameterCount()
{
    const INT32 count = AskErm("FU:A?y1;");
    return count >= 0 ? count : 16;
}

namespace
{
INT32 ErmFunctionId(const char *name)
{
    // ERA keeps the number of every named ERM function in a variable of the same name (i^name^), set when a
    // script with that name is compiled.
    return Era::GetAssocVarIntValue ? Era::GetAssocVarIntValue(name) : 0;
}
} // namespace

bool ErmFunctionExists(const char *name)
{
    return ErmFunctionId(name) > 0;
}

namespace
{
bool Fire(const char *name, const INT32 *args, INT32 argCount, INT32 *answers)
{
    if (!Era::FireErmEvent || !Era::GetArgXVars || !Era::GetRetXVars)
        return false;
    const INT32 functionId = ErmFunctionId(name);
    if (functionId <= 0)
        return false;
    Era::TXVars *argVars = Era::GetArgXVars();
    Era::TXVars *retVars = Era::GetRetXVars();
    if (!argVars || !retVars)
        return false;
    INT32 *arguments = *argVars;
    INT32 *returned = *retVars;
    INT32 savedArguments[16];
    INT32 savedReturned[16];
    INT32 savedX[16]; // the plugin can be inside a function call itself (MVW_RenewMerchant)
    std::memcpy(savedArguments, arguments, sizeof(savedArguments));
    std::memcpy(savedReturned, returned, sizeof(savedReturned));
    std::memcpy(savedX, &Era::x[1], sizeof(savedX));
    std::memset(arguments, 0, sizeof(savedArguments));
    for (INT32 i = 0; i < argCount && i < 16; ++i)
        arguments[i] = args[i];
    std::memcpy(returned, arguments, sizeof(savedReturned));
    Era::FireErmEvent(functionId);
    if (answers)
        std::memcpy(answers, returned, sizeof(savedReturned));
    std::memcpy(arguments, savedArguments, sizeof(savedArguments));
    std::memcpy(returned, savedReturned, sizeof(savedReturned));
    std::memcpy(&Era::x[1], savedX, sizeof(savedX));
    return true;
}
} // namespace

bool CallErmFunction(const char *name, const INT32 *args, INT32 argCount)
{
    return Fire(name, args, argCount, nullptr);
}

bool AskErmFunction(const char *name, INT32 (&args)[16])
{
    return Fire(name, args, 16, args);
}

char *ErmZ(INT32 index)
{
    constexpr UINT LOCAL_Z = 0xA46D28; // z-1..z-10 of the ERM function that runs (as Combat_MvBattleErm reads them)
    if (index >= 1 && index <= 1000)
        return Era::z[index];
    if (index <= -1 && index >= -10)
        return reinterpret_cast<char *>(LOCAL_Z + (-index - 1) * sizeof(Era::TErmZVar));
    return nullptr;
}

std::string Text(const char *key, const char *english)
{
    bool found = false;
    const char *translated = EraJS::read((std::string("mv_world_erm.text.") + key).c_str(), found);
    return found && translated ? translated : english;
}

void Replace(std::string &text, const char *what, const std::string &with)
{
    const size_t length = std::strlen(what);
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + with.size()))
        text.replace(at, length, with);
}

H3Main *Game()
{
    H3Main *game = *reinterpret_cast<H3Main **>(adr::MAIN);
    return game && game->mainSetup.mapitems ? game : nullptr;
}

INT32 Today()
{
    const H3Main *game = *reinterpret_cast<H3Main **>(adr::MAIN);
    return game ? INT32(game->date.CurrentDay()) + 1 : 1; // H3API counts from 0
}

H3Hero *HeroByNumber(INT32 number)
{
    H3Main *game = Game();
    return game && number >= 0 && number < HEROES ? game->GetHero(number) : nullptr;
}

H3Hero *ActiveHero()
{
    const H3Player *player = *reinterpret_cast<H3Player **>(adr::CURRENT_PLAYER);
    return player ? HeroByNumber(player->currentHero) : nullptr;
}

INT32 ActivePlayer()
{
    return *reinterpret_cast<INT32 *>(adr::CURRENT_PLAYER_ID);
}

bool IsHumanPlayer(INT32 player)
{
    H3Main *game = Game();
    return game && player >= 0 && player < 8 && game->IsHuman(player);
}

bool FirstDayOfWeek()
{
    return (Today() - 1) % 7 == 0;
}
} // namespace mvw
