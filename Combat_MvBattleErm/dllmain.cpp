// MV_BattleErm: battle functions for ERM, called as !!FU(MVB_...):P...; (see README.md).
#include "MvCore.h"

Patcher *globalPatcher = nullptr;
PatcherInstance *_PI = nullptr;

namespace dllText
{
LPCSTR instanceName = "EraPlugin." PROJECT_NAME ".daemon_n";
}

static _ERH_(OnAfterWog)
{
    // After WoG has put its own patches in, so the byte checks see the final code.
    mvb::InstallRuleHooks(_PI);
    mvb::InstallExtraHooks(_PI);
    mvb::InstallAbilityHooks(_PI);
    // mvb::InstallAiHooks(_PI);  // 크래시 원인 확인을 위해 AI 훅만 임시 비활성화
}

static _ERH_(OnGameLeave)
{
    mvb::ResetGameState();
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
            _REH_(OnGameLeave);
            mvb::RegisterAnimations();
            mvb::RegisterStackFunctions();
            mvb::RegisterRules();
            mvb::RegisterExtras();
            mvb::RegisterAbilities();
            mvb::RegisterAi();
        }
    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
    case DLL_PROCESS_DETACH:
        break;
    }
    return TRUE;
}
