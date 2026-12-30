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

bool IsQuestion(INT32 parameter)
{
    char command[32];
    sprintf(command, "FU:S%d/?y1;", int(parameter));
    return AskErm(command) == 0;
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

bool CallErmFunction(const char *name, const INT32 *args, INT32 argCount)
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
    std::memcpy(arguments, savedArguments, sizeof(savedArguments));
    std::memcpy(returned, savedReturned, sizeof(savedReturned));
    std::memcpy(&Era::x[1], savedX, sizeof(savedX));
    return true;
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
} // namespace mvw
