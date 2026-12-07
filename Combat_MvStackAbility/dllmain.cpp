// MV_StackAbility: creature (unit) and stack abilities in battle for ERM.
#include "SaCore.h"

Patcher *globalPatcher = nullptr;
PatcherInstance *_PI = nullptr;

namespace dllText
{
LPCSTR instanceName = "EraPlugin." PROJECT_NAME ".daemon_n";
}

namespace
{
// !!FU(MSA_Debug):P?(version)/?(hook bits)/?(all hooks on = this);
void __stdcall OnDebug(Era::TEvent *)
{
    Era::x[1] = msa::PLUGIN_VERSION;
    Era::x[2] = INT32(msa::hookBits & msa::HOOK_ALL);
    Era::x[3] = INT32(msa::HOOK_ALL);
}
} // namespace

static _ERH_(OnAfterWog)
{
    msa::Log("Game start: the hooks go in at the first battle");
}

// Every hook goes in at the start of the first battle, after every other mod (and the HD mod) has put its own
// patches in: a patch written over a hook later breaks it (MV_BattleErm 11..15 crashed so on entering a battle).
static _ERH_(OnBeforeBattleUniversal)
{
    msa::InstallLateHooks(_PI);
}

// After every mod's own battle-start handlers, before the first turn: a hook overwritten there is logged before
// the battle runs into it.
static _ERH_(OnSetupBattleField)
{
    msa::CheckWatchedSites("battlefield set up");
}

static _ERH_(OnAfterBattleUniversal)
{
    msa::CheckWatchedSites("after a battle");
}

static _ERH_(OnGameLeave)
{
    msa::ResetGameState();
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
            Era::RegisterHandler(OnDebug, "MSA_Debug");
            msa::RegisterRules();
            msa::RegisterTeleport();
            msa::RegisterAbilities();
        }
        break;
    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
    case DLL_PROCESS_DETACH:
        break;
    }
    return TRUE;
}
