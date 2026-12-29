// MV_SpellsExtender: log file and code checks.
#include "MvSpells.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mvs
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
    return dir + "MvSpellsExtender.log";
}
} // namespace

// MvSpellsExtender.log next to the game executable. Written anew every time the game starts.
void Log(const char *format, ...)
{
    static bool started = false;
    FILE *file = nullptr;
    if (fopen_s(&file, LogPath().c_str(), started ? "a" : "w") != 0 || !file)
        return;
    if (!started)
    {
        started = true;
        SYSTEMTIME t;
        GetLocalTime(&t);
        fprintf(file, "MV_SpellsExtender %d, %04d-%02d-%02d %02d:%02d:%02d\n", PLUGIN_VERSION, t.wYear, t.wMonth,
                t.wDay, t.wHour, t.wMinute, t.wSecond);
    }
    va_list args;
    va_start(args, format);
    vfprintf(file, format, args);
    va_end(args);
    fputc('\n', file);
    fclose(file);
}

UINT8 ByteAt(UINT address)
{
    return *reinterpret_cast<const UINT8 *>(address);
}

bool CallErmFunction(const char *name, const INT32 *args, INT32 count, INT32 *results)
{
    if (!Era::FireErmEvent || !Era::GetArgXVars || !Era::GetRetXVars || !Era::GetAssocVarIntValue || !name)
        return false;
    // ERA keeps the number of every named ERM function in a variable of the same name (i^name^); 0 = no script
    // has that function.
    const INT32 functionId = Era::GetAssocVarIntValue(name);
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
    std::memcpy(savedArguments, arguments, sizeof(savedArguments));
    std::memcpy(savedReturned, returned, sizeof(savedReturned));
    std::memset(arguments, 0, sizeof(savedArguments));
    for (INT32 i = 0; i < count && i < 16; ++i)
        arguments[i] = args[i];
    std::memcpy(returned, arguments, sizeof(savedReturned)); // unchanged x come back as they went in
    Era::FireErmEvent(functionId);
    if (results)
        std::memcpy(results, returned, 16 * sizeof(INT32));
    std::memcpy(arguments, savedArguments, sizeof(savedArguments));
    std::memcpy(returned, savedReturned, sizeof(savedReturned));
    return true;
}

// "55 8B EC" = these bytes at the address; "??" = any byte.
bool CodeMatches(UINT address, const char *hexBytes)
{
    const UINT8 *code = reinterpret_cast<const UINT8 *>(address);
    const char *p = hexBytes;
    while (*p)
    {
        while (*p == ' ')
            ++p;
        if (!*p)
            break;
        if (p[0] != '?')
        {
            char pair[3] = {p[0], p[1], 0};
            const UINT8 expected = UINT8(std::strtoul(pair, nullptr, 16));
            if (*code != expected)
                return false;
        }
        ++code;
        p += 2;
    }
    return true;
}
} // namespace mvs
