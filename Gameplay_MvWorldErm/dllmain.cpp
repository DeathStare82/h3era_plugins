// MV_WorldErm: ERM functions for everything outside battles, called as !!FU(MVW_...):P...; (see README_KO.md).
#include "MvwCore.h"

Patcher *globalPatcher = nullptr;
PatcherInstance *_PI = nullptr;

namespace dllText
{
LPCSTR instanceName = "EraPlugin." PROJECT_NAME ".daemon_n";
}

namespace
{
// The hooks go in when the first map of this session starts or is loaded: some mods patch the game after
// OnAfterWoG, and a patch written over a hook crashes the game (seen with MV_BattleErm 11 to 15).
void InstallHooksOnce()
{
    static bool done = false;
    if (done || !_PI)
        return;
    done = true;
    mvw::InstallTerrain(_PI); // normally done already, in the menu
    mvw::Log("First map of this session: connecting to the game");
    mvw::InstallMarketHooks(_PI);
    mvw::InstallDwellingHooks(_PI);
    mvw::InstallHillFortHooks(_PI);
    mvw::InstallSkills();
    mvw::InstallWisdomHooks(_PI);
    mvw::InstallEventHooks(_PI);
    mvw::InstallBattleHooks(_PI);
    mvw::InstallObjectHooks(_PI);
    mvw::InstallManaHooks(_PI);
    mvw::Log("Connected parts: %u (all = %u)", mvw::hookBits, UINT(mvw::HOOK_ALL));
}

// !!FU(MVW_Debug):P?(version)/?(connected parts)/?(all parts);
void __stdcall OnDebug(Era::TEvent *)
{
    Era::x[1] = mvw::PLUGIN_VERSION;
    Era::x[2] = INT32(mvw::hookBits);
    Era::x[3] = INT32(mvw::HOOK_ALL);
}
} // namespace

// The main window exists: every plugin is loaded, the .bin files are applied, no map has been made yet.
static _ERH_(OnAfterCreateWindow)
{
    mvw::InstallTerrain(_PI);
}

// A new map, before its scripts (!?PI and the like). Not for a loaded game and not for F12.
static _ERH_(OnBeforeErmInstructions)
{
    InstallHooksOnce();
    mvw::ResetMarket();
    mvw::ResetDwelling();
    mvw::ResetTerrain();
    mvw::ResetHillFort();
    mvw::ResetSkills();
    mvw::ResetWisdom();
    mvw::ResetEvents();
    mvw::ResetBattle();
    mvw::ResetObjects();
    mvw::ResetMana();
}

static _ERH_(OnBeforeLoadGame)
{
    InstallHooksOnce();
    mvw::ResetEvents();
    mvw::ResetBattle();
}

static _ERH_(OnGameEnter)
{
    InstallHooksOnce(); // normally done already
    if (!(mvw::hookBits & mvw::HOOK_BATTLE)) // else with the first message of the map, after all scripts
        mvw::StartObjects();
}

static _ERH_(OnGameLeave)
{
    mvw::ResetMarket();
    mvw::ResetDwelling();
    mvw::ResetTerrain();
    mvw::ResetHillFort();
    mvw::ResetSkills();
    mvw::ResetWisdom();
    mvw::ResetEvents();
    mvw::ResetBattle();
    mvw::ResetObjects();
    mvw::ResetMana();
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
    static bool initialized = false;
    if (ul_reason_for_call == DLL_PROCESS_ATTACH && !initialized)
    {
        initialized = true;
        globalPatcher = GetPatcher();
        if (globalPatcher)
            _PI = globalPatcher->CreateInstance(dllText::instanceName);
        Era::ConnectEra(hModule, dllText::instanceName);
        _REH_(OnAfterCreateWindow);
        _REH_(OnBeforeErmInstructions);
        _REH_(OnBeforeLoadGame);
        _REH_(OnGameEnter);
        _REH_(OnGameLeave);
        Era::RegisterHandler(OnDebug, "MVW_Debug");
        mvw::RegisterTowns();
        mvw::RegisterMarket();
        mvw::RegisterDwelling();
        mvw::RegisterTerrain();
        mvw::RegisterHillFort();
        mvw::RegisterSkills();
        mvw::RegisterWisdom();
        mvw::RegisterObjects();
        mvw::RegisterBattle();
        mvw::RegisterMana();
    }
    return TRUE;
}
