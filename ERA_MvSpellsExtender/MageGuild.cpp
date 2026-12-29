// MV_SpellsExtender: mage guilds also offer the JSON spells.
//
// The game's guild generator (0x5BEA00, __thiscall town, map town setup) works like this for every town at the
// start of a map, level by level and slot by slot (level 1: 6 slots, 2: 5, 3: 4, 4: 3, 5: 2; the last slot of
// each level is the one the Tower's Library opens):
//   1. total = sum of chanceToGet[town type] over the spells of that level that are not banned and not taken yet;
//      a spell the map maker required for this town is taken at once.
//   2. r = random 1..total; walk the same spells again, r -= chance; the spell where r <= 0 is taken.
//   3. total = 0 means an empty slot (-1).
// So the chances are weights: they do not have to add up to 100.
//
// The hook replaces steps 1-3 (0x5BEA73..0x5BEC79) with the same steps over spells 0..69 followed by the JSON
// spells 70+ (for example spell 70, Stone Gaze, once the JSON makes it a hero spell). With no JSON spell of a level, every slot gets exactly what the game would have picked.
#include "MvSpells.h"

namespace mvs
{
namespace
{
constexpr UINT GUILD_PICK = 0x5BEA73;     // mov eax, 0x6782A4 (after the banned spells are known)
constexpr UINT GUILD_CONTINUE = 0x5BEC79; // mov edi, [esi+0x154] (works out the guild's visible slots)
constexpr UINT TOWN_TYPE = 0x04;          // INT8
constexpr UINT TOWN_SPELLS = 0x44;        // INT32 [5][6]
constexpr UINT SETUP_REQUIRED = 0x7C;     // bitset of 70 spells the map maker requires in this town

bool Bit(const UINT32 *bits, INT32 index)
{
    return (bits[index >> 5] >> (index & 31)) & 1;
}

INT32 Random(INT32 low, INT32 high)
{
    return FASTCALL_2(INT32, fn::RANDOM_RANGE, low, high);
}

INT32 NativeChance(const H3Spell *table, INT32 spell, INT32 townType)
{
    // The same read as the game (0x5BEAED), also for town types past 8.
    return reinterpret_cast<const INT32 *>(&table[spell].chanceToGet[0])[townType];
}

INT32 JsonChance(const H3Spell *table, INT32 spell, INT32 townType)
{
    INT32 chance = 0;
    if (townType >= 0 && townType < NATIVE_TOWN_TYPES)
        chance = table[spell].chanceToGet[townType]; // the table value, so !!SS:H changes count
    else if (const JsonSpell *json = FindJsonSpell(spell))
        chance = townType >= 0 && townType < INT32(json->guildChance.size()) ? json->guildChance[townType] : 0;
    return chance > 0 ? chance : 0;
}

void Generate(UINT8 *town, const UINT8 *setup, UINT32 *banned)
{
    const H3Spell *table = H3Spell::Get();
    const INT32 townType = *reinterpret_cast<const INT8 *>(town + TOWN_TYPE);
    const UINT32 *required = setup ? reinterpret_cast<const UINT32 *>(setup + SETUP_REQUIRED) : nullptr;

    // JSON spells 70+ that can be shown in a guild (they need a frame in Spells.def and SpellScr.def).
    // Spells 81+ also need WoG's 200-entry table.
    std::vector<INT32> extra;
    const bool tableReady = TableReady();
    for (INT32 id : JsonIds())
        if (id >= HERO_SPELL_BYTES && (id < FIRST_JSON_SPELL || tableReady) && HasGraphics(id))
            extra.push_back(id);
    std::vector<bool> taken(extra.size(), false);

    for (INT32 level = 1; level <= 5; ++level)
    {
        const INT32 slots = *reinterpret_cast<const INT8 *>(adr::SLOT_TABLE - 1 + level) + 1;
        for (INT32 slot = 0; slot < slots; ++slot)
        {
            INT32 *target = reinterpret_cast<INT32 *>(town + TOWN_SPELLS + 0x18 * (level - 1) + 4 * slot);
            INT32 total = 0;
            INT32 chosen = -1;
            for (INT32 s = 0; s < HERO_SPELL_BYTES; ++s)
            {
                if (Bit(banned, s) || table[s].level != level)
                    continue;
                total += NativeChance(table, s, townType);
                if (required && Bit(required, s))
                {
                    chosen = s;
                    break;
                }
            }
            if (chosen < 0)
            {
                for (size_t i = 0; i < extra.size(); ++i)
                    if (!taken[i] && table[extra[i]].level == level)
                        total += JsonChance(table, extra[i], townType);
                if (total <= 0)
                {
                    *target = -1;
                    continue;
                }
                INT32 r = Random(1, total);
                for (INT32 s = 0; s < HERO_SPELL_BYTES && chosen < 0; ++s)
                {
                    if (Bit(banned, s) || table[s].level != level)
                        continue;
                    r -= NativeChance(table, s, townType);
                    if (r <= 0)
                        chosen = s;
                }
                for (size_t i = 0; i < extra.size() && chosen < 0; ++i)
                {
                    if (taken[i] || table[extra[i]].level != level)
                        continue;
                    r -= JsonChance(table, extra[i], townType);
                    if (r <= 0)
                        chosen = extra[i];
                }
            }
            *target = chosen;
            if (chosen < 0)
                continue;
            if (chosen < HERO_SPELL_BYTES)
                banned[chosen >> 5] |= 1u << (chosen & 31);
            else
                for (size_t i = 0; i < extra.size(); ++i)
                    if (extra[i] == chosen)
                        taken[i] = true;
        }
    }
}

_LHF_(HookGuildPick)
{
    UINT8 *town = *reinterpret_cast<UINT8 **>(c->ebp - 0x4);
    const UINT8 *setup = *reinterpret_cast<UINT8 **>(c->ebp + 0x8);
    UINT32 *banned = reinterpret_cast<UINT32 *>(c->ebp - 0x2C); // spells 0..69 banned on the map or in this town
    if (!town)
        return EXEC_DEFAULT;
    Generate(town, setup, banned);
    *reinterpret_cast<UINT32 *>(c->ebp - 0x1C) = adr::SLOT_TABLE - 1; // as 0x5BEA87 sets it; read at 0x5BECCA
    c->esi = INT32(town);
    c->return_address = GUILD_CONTINUE;
    return NO_EXEC_DEFAULT;
}
} // namespace

void InstallGuildHooks(PatcherInstance *pi)
{
    if (CodeMatches(GUILD_PICK, "B8 A4 82 67 00 C7 45 F8 01 00 00 00") &&
        CodeMatches(GUILD_CONTINUE, "8B BE 54 01 00 00") && pi->WriteLoHook(GUILD_PICK, HookGuildPick))
        hookBits |= HOOK_GUILD;
    else
        Log("  guild hook skipped: 0x5BEA73 is not the expected code - guilds keep the game's spells only");
}
} // namespace mvs
