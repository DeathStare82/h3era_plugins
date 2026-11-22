#pragma once
#include "framework.h"

namespace quicksand_landmine
{
// Addresses in the ERA executable (Heroes3 SoD 3.2 base, the one H3API targets).
// Function bodies were read in homm3-decomp (GOG Complete 4.0 build, src/spells.cpp), whose spells.obj
// sits 0x310 lower than ERA. H3API anchors four functions of the same object at that offset:
//   LoadSpell 0x59EF60           = initiateSpell     0x59EC50 + 0x310
//   CastSpell 0x5A0140           = castSpell         0x59FE30 + 0x310
//   CanCastSpellAtCoord 0x5A3CD0 = validSpellTarget  0x5A39C0 + 0x310
//   0x5A7BF0                     = modifySpellDamage 0x5A78E0 + 0x310
// A startup check re-verifies both bodies in the running exe before anything is hooked.
namespace addr
{
constexpr UINT32 INITIATE_SPELL = 0x59EF60; // combatManager::initiateSpell(spell, creatureSpell), __thiscall, ret 8
constexpr UINT32 INITIATE_SPELL_SIZE = 0xAA8;
constexpr UINT32 CAST_SPELL = 0x5A0140; // combatManager::castSpell(spell, hex, casterKind, hex2, mastery, power), ret 18h
constexpr UINT32 CAST_SPELL_SIZE = 0x2A4F;
} // namespace addr

// combatManager::m_onNativeTerrain[2] (+0x1329C, H3API _f_1329C): one byte per side, set at the start of the
// battle when that side has at least one stack on its native terrain. In a siege the battlefield terrain is
// the native terrain of the town, so the town's own creatures always count. Vanilla reads the enemy's byte in:
//   initiateSpell, Land Mine arm: byte set -> "no valid target" message, the spell cannot be cast
//   castSpell, Quicksand and Land Mine arms: copied into TObstacle::m_isVisible (+0x0A); a visible obstacle is
//   shown to the whole enemy side, the enemy AI walks around it, and checkLandmine never fires a visible mine
constexpr UINT32 ON_NATIVE_TERRAIN_OFFSET = 0x1329C;

struct Settings
{
    BOOL enabled = TRUE;
    // Quicksand stays hidden from the enemy even when the enemy has a stack on its native terrain.
    BOOL quicksand = TRUE;
    // Land Mine can always be cast, and the mines stay hidden (and explode) as against any other army.
    BOOL landMine = TRUE;

    void Load();
};

class QuicksandLandMineRules : public IGamePatch
{
    QuicksandLandMineRules();

    virtual void CreatePatches() override;

  public:
    static QuicksandLandMineRules &Get();
    static Settings &Config();
};
} // namespace quicksand_landmine
