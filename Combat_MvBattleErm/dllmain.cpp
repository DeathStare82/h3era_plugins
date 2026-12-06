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
    // After WoG has put its own patches in, so the byte checks see the final code. The creature abilities and the
    // AI are hooked later, at the first battle (mvb::InstallLateHooks): some mods (and the HD mod) patch the game
    // after this event, and a patch written over one of those hooks is the likely cause of the crash on entering a
    // battle reported with versions 11 to 15.
    mvb::Log("Game start: rule hooks");
    mvb::InstallRuleHooks(_PI);
    mvb::InstallExtraHooks(_PI);
    mvb::Log("  hook bits %u, resist sites %d", mvb::hookBits, mvb::resistSites);
}

static _ERH_(OnBeforeBattleUniversal)
{
    mvb::InstallLateHooks(_PI);
}

// After every mod's own battle-start handlers, before the first turn: a hook overwritten there is logged before
// the battle runs into it.
static _ERH_(OnSetupBattleField)
{
    mvb::CheckWatchedSites("battlefield set up");
}

static _ERH_(OnAfterBattleUniversal)
{
    mvb::CheckWatchedSites("after a battle");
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
            _REH_(OnBeforeBattleUniversal); // before the handlers the modules below register for it
            _REH_(OnSetupBattleField);
            _REH_(OnAfterBattleUniversal);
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
