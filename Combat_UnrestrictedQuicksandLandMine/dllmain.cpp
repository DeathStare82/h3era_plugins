// Quicksand and Land Mine without the native-terrain restriction, for HoMM3 ERA.
#include "framework.h"
#include "QuicksandLandMineRules.h"

Patcher *globalPatcher = nullptr;
PatcherInstance *_PI = nullptr;

namespace dllText
{
LPCSTR instanceName = "EraPlugin." PROJECT_NAME ".daemon_n";
}

static _ERH_(OnAfterWog)
{
    auto &config = quicksand_landmine::QuicksandLandMineRules::Config();
    config.Load();
    if (config.enabled && (config.quicksand || config.landMine))
        quicksand_landmine::QuicksandLandMineRules::Get();
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
    static bool initialized = false;
    switch (ul_reason_for_call)
    {
    case DLL_PROCESS_ATTACH:
        if (!initialized)
        {
            initialized = true;
            globalPatcher = GetPatcher();
            _PI = globalPatcher->CreateInstance(dllText::instanceName);
            Era::ConnectEra(hModule, dllText::instanceName);
            _REH_(OnAfterWog);
        }
    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
    case DLL_PROCESS_DETACH:
        break;
    }
    return TRUE;
}
