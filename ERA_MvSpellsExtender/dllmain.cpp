// MV_SpellsExtender: spells 81+ as real spells, JSON changes of every spell and of how it is cast (README_KO.md).
#include "MvSpells.h"

Patcher *globalPatcher = nullptr;
PatcherInstance *_PI = nullptr;

namespace dllText
{
LPCSTR instanceName = "EraPlugin.ERA_MvSpellsExtender.Multiverse";
}

namespace
{
bool savegameHadSection = false;

// !!FU(MVS_Debug):P?(version)/?(JSON spells)/?(highest JSON spell)/?(hooks on)/?(spell table size);
void __stdcall OnDebug(Era::TEvent *)
{
    Era::x[1] = mvs::PLUGIN_VERSION;
    Era::x[2] = mvs::JsonSpellCount();
    Era::x[3] = mvs::HighestJsonId();
    Era::x[4] = INT32(mvs::hookBits);
    Era::x[5] = mvs::TableSize();
}
} // namespace

static _ERH_(OnAfterWog)
{
    // After WoG has put its patches in (and moved the spell table), so the code checks see the final code.
    mvs::Log("Game start: spell table %d entries at 0x%X", mvs::TableSize(), reinterpret_cast<UINT>(H3Spell::Get()));
    mvs::LoadJson();
    mvs::ApplyJson(true, true);
    mvs::InstallSpellDataHooks(_PI);
    mvs::InstallHeroHooks(_PI);
    mvs::InstallGuildHooks(_PI);
    mvs::InstallCastHooks(_PI);
    mvs::InstallMapObjectHooks(_PI);
    mvs::InstallBookTextHook(_PI);
    mvs::LoadRecallSettings();
    mvs::InstallRecallHooks(_PI);
    mvs::Log("Hooks on: %u (all = %u)", mvs::hookBits, UINT(mvs::HOOK_ALL));
}

static _ERH_(OnAfterReloadLanguageData)
{
    mvs::LoadJson();
    mvs::ApplyJson(true, true);
    mvs::LoadRecallSettings();
}

// Leaving the adventure map (to the main menu, before a load, at the end of a game): the next game starts empty.
// Not reset at the start of a new game: starting heroes placed in a town learn its guild spells while the map is
// being set up (0x4C9E62), before ERA starts the scripts.
static _ERH_(OnGameLeave)
{
    mvs::ResetHeroSpells();
    mvs::ResetShrineSpells();
}

static _ERH_(OnSavegameWrite)
{
    mvs::SaveHeroSpells();
}

static _ERH_(OnSavegameRead)
{
    savegameHadSection = mvs::LoadHeroSpells();
}

static _ERH_(OnAfterLoadGame)
{
    // WoG keeps the spell table in the savegame. A game saved before this plugin was installed has no JSON data
    // in it, so the JSON spells are written again. Games saved with the plugin keep their own values (also the
    // ones a script changed with !!SS), like every other spell.
    if (!savegameHadSection)
        mvs::ApplyJson(true, false);
    savegameHadSection = false;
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
            _REH_(OnAfterReloadLanguageData);
            _REH_(OnGameLeave);
            _REH_(OnSavegameWrite);
            _REH_(OnSavegameRead);
            _REH_(OnAfterLoadGame);
            Era::RegisterHandler(OnDebug, "MVS_Debug");
            mvs::RegisterHeroFunctions();
            mvs::RegisterCastFunctions();
            mvs::RegisterRecallFunctions();
        }
    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
    case DLL_PROCESS_DETACH:
        break;
    }
    return TRUE;
}
