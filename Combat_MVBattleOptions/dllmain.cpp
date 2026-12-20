// Combat options window of the Multiverse mod: the health bar switch takes the place of the two unit information rows,
// and two new buttons finish the battle as a quick combat (what the Q key does) or start it again from the beginning.
#include "BattleOptions.h"
#include "framework.h"

Patcher *globalPatcher = nullptr;
PatcherInstance *_PI = nullptr;

namespace dllText
{
LPCSTR instanceName = "EraPlugin." PROJECT_NAME ".DeathStare82";
}

static _ERH_(OnAfterWog)
{
    battleOptions::Install(_PI);
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
    static bool initialized = false;
    if (ul_reason_for_call == DLL_PROCESS_ATTACH && !initialized)
    {
        initialized = true;
        globalPatcher = GetPatcher();
        _PI = globalPatcher->CreateInstance(dllText::instanceName);
        Era::ConnectEra(hModule, dllText::instanceName);
        _REH_(OnAfterWog);
    }
    return TRUE;
}
