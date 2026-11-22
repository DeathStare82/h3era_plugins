#include "QuicksandLandMineRules.h"

#include <cstdio>

// Removes the native-terrain restriction from Quicksand and Land Mine.
//
// How vanilla decides (homm3-decomp src/spells.cpp):
//   initiateSpell, case SPELL_LAND_MINE:
//       if (m_onNativeTerrain[1 - m_currentSide]) "no valid target" message, nothing is cast
//   castSpell, case SPELL_QUICKSAND / SPELL_LAND_MINE:
//       TObstacle obstacle = { ..., owner = m_currentSide, isVisible = m_onNativeTerrain[1 - m_currentSide], ... }
//   checkLandmine:
//       if (obstacle->isVisible(army side)) return 0;   // a visible mine never explodes for that side
// So a single enemy stack on its native terrain (in a siege: any creature of the town's faction, because the
// battlefield terrain is the town's native terrain) blocks Land Mine and reveals Quicksand to the whole enemy side.
//
// The plugin wraps both functions and, only for these two spells, presents both native-terrain bytes as 0 for
// the duration of the call. The bytes are restored right after the call, so nothing else in the battle changes.

namespace quicksand_landmine
{
namespace
{
constexpr LPCSTR LOG_SOURCE = "UnrestrictedQuicksandLandMine";

Settings g_settings;

void Log(LPCSTR operation, LPCSTR text)
{
    if (Era::WriteLog)
        Era::WriteLog(LOG_SOURCE, operation, text);
}

bool IsHandledSpell(INT32 spell)
{
    return (spell == eSpell::QUICK_SAND && g_settings.quicksand) ||
           (spell == eSpell::LAND_MINE && g_settings.landMine);
}

// Clears both native-terrain bytes for one call into the game and puts the saved values back afterwards.
// Both sides are cleared because the byte the game reads depends on who is casting; on these paths the
// caster's own byte is never read, so clearing it changes nothing.
class NativeTerrainHidden
{
  public:
    explicit NativeTerrainHidden(void *combatManager)
        : m_flags(reinterpret_cast<BYTE *>(combatManager) + ON_NATIVE_TERRAIN_OFFSET)
    {
        m_saved[0] = m_flags[0];
        m_saved[1] = m_flags[1];
        m_flags[0] = 0;
        m_flags[1] = 0;
    }
    ~NativeTerrainHidden()
    {
        m_flags[0] = m_saved[0];
        m_flags[1] = m_saved[1];
    }
    NativeTerrainHidden(const NativeTerrainHidden &) = delete;
    NativeTerrainHidden &operator=(const NativeTerrainHidden &) = delete;

  private:
    BYTE *m_flags;
    BYTE m_saved[2];
};

// combatManager::initiateSpell: the human player picked a spell in the spellbook.
void __stdcall InitiateSpellHook(HiHook *hook, void *combatManager, INT32 spell, INT32 creatureSpell)
{
    if (IsHandledSpell(spell))
    {
        NativeTerrainHidden hidden(combatManager);
        THISCALL_3(void, hook->GetDefaultFunc(), combatManager, spell, creatureSpell);
        return;
    }
    THISCALL_3(void, hook->GetDefaultFunc(), combatManager, spell, creatureSpell);
}

// combatManager::castSpell: every cast goes through here (human, AI, creatures, ERM), and this is where the
// quicksand / mine obstacles are created.
void __stdcall CastSpellHook(HiHook *hook, void *combatManager, INT32 spell, INT32 hex, INT32 casterType,
                             INT32 hex2, INT32 mastery, INT32 power)
{
    if (IsHandledSpell(spell))
    {
        NativeTerrainHidden hidden(combatManager);
        THISCALL_7(void, hook->GetDefaultFunc(), combatManager, spell, hex, casterType, hex2, mastery, power);
        return;
    }
    THISCALL_7(void, hook->GetDefaultFunc(), combatManager, spell, hex, casterType, hex2, mastery, power);
}

// Counts instructions that address m_onNativeTerrain. `m_onNativeTerrain[1 - side]` may be encoded with the
// displacement of either byte (+0x1329C, or +0x1329D after folding the "1 -"), so both are accepted.
int CountNativeTerrainReads(UINT32 start, UINT32 size)
{
    const BYTE *code = reinterpret_cast<const BYTE *>(start);
    int count = 0;
    for (UINT32 i = 0; i + 4 <= size; ++i)
    {
        const UINT32 value = *reinterpret_cast<const UINT32 *>(code + i);
        if (value == ON_NATIVE_TERRAIN_OFFSET || value == ON_NATIVE_TERRAIN_OFFSET + 1)
            ++count;
    }
    return count;
}
} // namespace

void Settings::Load()
{
    const auto readBool = [](LPCSTR key, BOOL &target) {
        bool found = false;
        const int value = EraJS::readInt(key, found);
        if (found)
            target = value != 0;
    };
    readBool("unrestricted_quicksand_landmine.enabled", enabled);
    readBool("unrestricted_quicksand_landmine.quicksand", quicksand);
    readBool("unrestricted_quicksand_landmine.land_mine", landMine);
}

QuicksandLandMineRules::QuicksandLandMineRules() : IGamePatch("EraPlugin.UnrestrictedQuicksandLandMine.Rules")
{
    CreatePatches();
}

QuicksandLandMineRules &QuicksandLandMineRules::Get()
{
    static auto *instance = new QuicksandLandMineRules;
    return *instance;
}

Settings &QuicksandLandMineRules::Config()
{
    return g_settings;
}

void QuicksandLandMineRules::CreatePatches()
{
    if (m_isInited)
        return;
    m_isInited = true;

    // Make sure these are the spell functions of the running exe before hooking them.
    const int initiateReads = CountNativeTerrainReads(addr::INITIATE_SPELL, addr::INITIATE_SPELL_SIZE);
    const int castReads = CountNativeTerrainReads(addr::CAST_SPELL, addr::CAST_SPELL_SIZE);

    char text[192];
    std::snprintf(text, sizeof(text),
                  "native terrain flag reads: initiateSpell %d (expected 1), castSpell %d (expected 2); "
                  "quicksand %d, land_mine %d",
                  initiateReads, castReads, g_settings.quicksand ? 1 : 0, g_settings.landMine ? 1 : 0);
    Log("Init", text);

    bool installed = false;

    if (initiateReads < 1)
        Log("Init", "initiateSpell does not match this executable; the Land Mine cast check is left as is");
    else if (WriteHiHook(addr::INITIATE_SPELL, THISCALL_, reinterpret_cast<void *>(InitiateSpellHook)))
        installed = true;
    else
        Log("Init", "Failed to hook initiateSpell");

    if (castReads < 1)
        Log("Init", "castSpell does not match this executable; quicksand and mines keep vanilla visibility");
    else if (WriteHiHook(addr::CAST_SPELL, THISCALL_, reinterpret_cast<void *>(CastSpellHook)))
        installed = true;
    else
        Log("Init", "Failed to hook castSpell");

    m_isEnabled = installed;
}
} // namespace quicksand_landmine
