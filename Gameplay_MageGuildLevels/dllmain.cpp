// Gameplay_MageGuildLevels: every town type can have mage guild levels 1..5 (README_KO.md).
#include "MageGuildLevels.h"

Patcher *globalPatcher = nullptr;
PatcherInstance *_PI = nullptr;

namespace dllText
{
LPCSTR instanceName = "EraPlugin.Gameplay_MageGuildLevels.Multiverse";
}

static _ERH_(OnAfterWog)
{
    // After WoG has put its patches in, so the code checks see the final code.
    mgl::LoadConfig();
    mgl::InstallHooks(_PI);
}

static _ERH_(OnSavegameWrite)
{
    mgl::OnSaveGame();
}

static _ERH_(OnSavegameRead)
{
    mgl::OnReadSave();
}

static _ERH_(OnAfterLoadGame)
{
    mgl::OnGameLoaded();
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
            _REH_(OnSavegameWrite);
            _REH_(OnSavegameRead);
            _REH_(OnAfterLoadGame);
        }
    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
    case DLL_PROCESS_DETACH:
        break;
    }
    return TRUE;
}
