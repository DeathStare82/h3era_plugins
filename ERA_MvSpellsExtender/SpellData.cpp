// MV_SpellsExtender: spells from Lang/mv_spells.json written into the WoG spell table.
#include "MvSpells.h"
#include <algorithm>
#include <cstdlib>
#include <deque>

namespace mvs
{
namespace
{
std::vector<JsonSpell> spells;      // ascending by id
std::vector<INT32> ids;             // the same ids
std::deque<std::string> stringPool; // texts the spell table points to; never freed (a few KB per language reload)

INT32 framesSpells = -1; // frames in group 0 of Spells.def (spell book) and SpellScr.def (guild, scrolls)
INT32 framesScrolls = -1;
bool graphicsChecked = false;

const char *Persist(const std::string &text)
{
    stringPool.push_back(text);
    return stringPool.back().c_str();
}

std::string Key(INT32 id, const char *field)
{
    return "mv_spells." + std::to_string(id) + "." + field;
}

bool ReadText(INT32 id, const char *field, std::string &out)
{
    bool found = false;
    const char *text = EraJS::read(Key(id, field), found);
    if (!found || !text)
        return false;
    out = text;
    return true;
}

// "6/5/5/5" -> {6,5,5,5}. Spaces are allowed. false when a part is not a whole number.
bool ParseList(const std::string &text, std::vector<INT32> &out)
{
    out.clear();
    size_t start = 0;
    while (start <= text.size())
    {
        size_t slash = text.find('/', start);
        if (slash == std::string::npos)
            slash = text.size();
        const std::string part = text.substr(start, slash - start);
        INT32 value = 0;
        if (!EraJS::ParseNumber(part.c_str(), value))
            return false;
        out.push_back(value);
        start = slash + 1;
    }
    return !out.empty();
}

// Reads "field": "a/b/c/d". One value fills all four ("5" = 5/5/5/5).
void ReadFour(INT32 id, const char *field, INT32 (&target)[4])
{
    std::string text;
    if (!ReadText(id, field, text))
        return;
    std::vector<INT32> values;
    if (!ParseList(text, values))
    {
        Log("  spell %d: \"%s\": \"%s\" is not a list of numbers like \"6/5/5/5\"", id, field, text.c_str());
        return;
    }
    for (INT32 i = 0; i < 4; ++i)
        target[i] = values.size() == 1 ? values[0] : i < INT32(values.size()) ? values[i] : 0;
}

bool ReadNumber(INT32 id, const char *field, INT32 &target)
{
    std::string text;
    if (!ReadText(id, field, text))
        return false;
    INT32 value = 0;
    if (!EraJS::ParseNumber(text.c_str(), value))
    {
        Log("  spell %d: \"%s\": \"%s\" is not a number", id, field, text.c_str());
        return false;
    }
    target = value;
    return true;
}

struct FlagKey
{
    const char *key;
    UINT32 bit;
};
// H3Spell::flags, one 0/1 key per bit. Only "battle" is on when the key is missing.
const FlagKey FLAG_KEYS[] = {
    {"battle", 0x1},             {"adventure", 0x2},        {"duration", 0x4},       {"creature", 0x8},
    {"single", 0x10},            {"shooter_only", 0x20},    {"mass_at_expert", 0x40}, {"location", 0x80},
    {"obstacle", 0x100},         {"damage", 0x200},         {"mind", 0x400},         {"friendly_mass", 0x800},
    {"no_siege", 0x1000},        {"from_artifact", 0x2000}, {"ai_defense", 0x4000},  {"ai_damage", 0x8000},
    {"ai_area", 0x10000},        {"ai_mass_damage", 0x20000}, {"ai_effect", 0x40000}, {"ai_creatures", 0x80000},
    {"ai_adventure", 0x100000},
};

// "radius": "0/1/1/2" (by mastery). One value fills all four. -1 = as the game does it.
void ReadRadius(INT32 id, JsonSpell &spell)
{
    std::string text;
    if (!ReadText(id, "radius", text))
        return;
    std::vector<INT32> values;
    if (!ParseList(text, values))
    {
        Log("  spell %d: \"radius\": \"%s\" should look like \"0/1/1/2\"", id, text.c_str());
        return;
    }
    for (INT32 i = 0; i < 4; ++i)
    {
        INT32 value = values.size() == 1 ? values[0] : i < INT32(values.size()) ? values[i] : -1;
        spell.radius[i] = value < -1 ? -1 : value > MAX_RADIUS ? MAX_RADIUS : value;
    }
}

// Reads every key of "mv_spells.<id>". false when there is none.
bool ReadSpell(INT32 id, JsonSpell &spell)
{
    spell.id = id;
    bool any = false;
    std::string text;

    spell.hasName = ReadText(id, "name", spell.name);
    spell.full = spell.hasName && id >= FIRST_JSON_SPELL;
    any |= spell.hasName;
    spell.shortName = spell.name;
    spell.hasShortName = ReadText(id, "short_name", spell.shortName);
    any |= spell.hasShortName;

    spell.hasLevel = ReadNumber(id, "level", spell.level);
    any |= spell.hasLevel;
    if (spell.level < 1 || spell.level > 5)
    {
        if (spell.hasLevel)
            Log("  spell %d: level %d is outside 1..5, using %d", id, spell.level, spell.level < 1 ? 1 : 5);
        spell.level = spell.level < 1 ? 1 : 5;
    }

    // "school": air/fire/water/earth, e.g. "1/0/0/1" = air and earth
    if (ReadText(id, "school", text))
    {
        any = true;
        std::vector<INT32> parts;
        if (ParseList(text, parts))
        {
            static const INT32 BITS[4] = {1, 2, 4, 8}; // air, fire, water, earth (H3Spell::school)
            for (size_t i = 0; i < parts.size() && i < 4; ++i)
                if (parts[i])
                    spell.school |= BITS[i];
            spell.hasSchool = true;
        }
        else
            Log("  spell %d: \"school\": \"%s\" should look like \"1/0/0/1\" (air/fire/water/earth)", id,
                text.c_str());
    }

    for (const FlagKey &flag : FLAG_KEYS)
    {
        INT32 on = 0;
        if (ReadNumber(id, flag.key, on))
        {
            any = true;
            spell.flagsSet |= flag.bit;
            if (on)
                spell.flags |= flag.bit;
        }
        else if (spell.full && flag.bit == 0x1)
            spell.flags |= flag.bit; // a new spell is a battle spell unless "battle": "0"
    }

    spell.hasMana = ReadText(id, "mana", text);
    ReadFour(id, "mana", spell.mana);
    spell.hasPower = ReadNumber(id, "power", spell.power);
    spell.hasEffect = ReadText(id, "effect", text);
    ReadFour(id, "effect", spell.effect);
    spell.hasAiValue = ReadText(id, "ai_value", text);
    ReadFour(id, "ai_value", spell.aiValue);
    spell.hasAnimation = ReadNumber(id, "animation", spell.animation);
    any |= spell.hasMana || spell.hasPower || spell.hasEffect || spell.hasAiValue || spell.hasAnimation;

    if (ReadText(id, "guild_chance", text))
    {
        any = true;
        spell.hasGuild = ParseList(text, spell.guildChance);
        if (!spell.hasGuild)
        {
            Log("  spell %d: \"guild_chance\": \"%s\" is not a list of numbers", id, text.c_str());
            spell.guildChance.clear();
        }
    }
    if (INT32(spell.guildChance.size()) > MAX_TOWN_TYPES)
        spell.guildChance.resize(MAX_TOWN_TYPES);

    if (ReadText(id, "artifacts", text))
    {
        any = true;
        if (!text.empty() && text != "0" && !ParseList(text, spell.artifacts))
        {
            Log("  spell %d: \"artifacts\": \"%s\" is not a list of numbers", id, text.c_str());
            spell.artifacts.clear();
        }
    }
    spell.artifacts.erase(std::remove_if(spell.artifacts.begin(), spell.artifacts.end(),
                                         [](INT32 art) { return art <= 0; }),
                          spell.artifacts.end());

    spell.hasSound = ReadText(id, "sound", spell.sound);
    any |= spell.hasSound;
    static const char *DESC_KEYS[4] = {"desc_0", "desc_1", "desc_2", "desc_3"};
    for (INT32 i = 0; i < 4; ++i)
    {
        spell.description[i] = spell.name;
        spell.hasDescription[i] = ReadText(id, DESC_KEYS[i], spell.description[i]);
        any |= spell.hasDescription[i];
    }

    // How it is cast. 0 / -1 / no key = as the game does it.
    INT32 value = 0;
    if (ReadNumber(id, "cast_where", value))
    {
        any = true;
        spell.castWhere = value >= WHERE_BATTLE && value <= WHERE_BOTH ? value : WHERE_NATIVE;
    }
    if (ReadNumber(id, "cast_target", value))
    {
        any = true;
        spell.castTarget = value >= TARGET_ENEMY && value <= TARGET_ALL ? value : TARGET_NATIVE;
    }
    if (ReadNumber(id, "cast_mode", value))
    {
        any = true;
        spell.castMode = value == MODE_INSTANT || value == MODE_TARGETED ? value : MODE_NATIVE;
    }
    if (ReadText(id, "radius", text))
    {
        any = true;
        ReadRadius(id, spell);
    }
    if (ReadNumber(id, "cast_by_erm", value))
    {
        any = true;
        spell.castByErm = value == 1;
    }
    if (ReadNumber(id, "in_book", value))
    {
        any = true;
        spell.inBook = value == 1 || value == 2 ? value : value == 0 ? 0 : -1;
    }
    if (ReadNumber(id, "shrine", value))
    {
        any = true;
        spell.shrine = value == 1 ? 1 : value == 0 ? 0 : -1;
    }
    if (ReadNumber(id, "book_damage", value))
    {
        any = true;
        spell.bookDamage = value == 0 ? 0 : value == 1 ? 1 : -1;
    }

    // H3Spell::type (-1 enemy, 0 any, 1 own): from cast_target, else from the old key "target" (-1/0/1).
    static const INT32 TYPE_OF_TARGET[4] = {0, -1, 1, 0};
    if (spell.castTarget > 0)
    {
        spell.type = TYPE_OF_TARGET[spell.castTarget];
        spell.hasType = true;
    }
    else if (ReadNumber(id, "target", value))
    {
        any = true;
        spell.type = value < -1 ? -1 : value > 1 ? 1 : value;
        spell.hasType = true;
    }

    if (!any)
        return false;
    if (spell.full)
        spell.hasLevel = spell.hasSchool = spell.hasType = spell.hasAnimation = spell.hasMana = spell.hasPower =
            spell.hasEffect = spell.hasAiValue = spell.hasGuild = spell.hasSound = spell.hasShortName = true;
    if (spell.full)
        for (bool &has : spell.hasDescription)
            has = true;

    spell.cName = Persist(spell.name);
    spell.cShortName = Persist(spell.shortName);
    for (INT32 i = 0; i < 4; ++i)
        spell.cDescription[i] = Persist(spell.description[i]);
    spell.cSound = Persist(spell.sound);
    return true;
}

// A "full" entry writes every field; any other entry only the keys that were written.
void Fill(H3Spell &target, const JsonSpell &spell)
{
    if (spell.hasType)
        *reinterpret_cast<INT32 *>(&target.type) = spell.type;
    if (spell.hasSound)
        target.soundName = spell.cSound;
    if (spell.hasAnimation)
        target.animationIndex = UINT32(spell.animation);
    if (spell.full)
        target.flags = spell.flags;
    else
        target.flags = (target.flags & ~spell.flagsSet) | (spell.flags & spell.flagsSet);
    if (spell.castWhere != WHERE_NATIVE) // the same bits: 1 battle, 2 adventure map
        target.flags = (target.flags & ~3u) | UINT32(spell.castWhere);
    if (spell.hasName)
        target.name = spell.cName;
    if (spell.hasName || spell.hasShortName)
        target.shortName = spell.cShortName;
    if (spell.hasLevel)
        target.level = spell.level;
    if (spell.hasSchool)
        *reinterpret_cast<INT32 *>(&target.school) = spell.school;
    if (spell.hasPower)
        target.spEffect = spell.power;
    for (INT32 i = 0; i < 4; ++i)
    {
        if (spell.hasMana)
            target.manaCost[i] = spell.mana[i];
        if (spell.hasEffect)
            target.baseValue[i] = spell.effect[i];
        if (spell.hasAiValue)
            target.aiValue[i] = UINT32(spell.aiValue[i]);
        if (spell.hasDescription[i])
            target.description[i] = spell.cDescription[i];
    }
    if (spell.hasGuild)
        for (INT32 t = 0; t < NATIVE_TOWN_TYPES; ++t)
            target.chanceToGet[t] = t < INT32(spell.guildChance.size()) ? spell.guildChance[t] : 0;
}

INT32 GroupFrames(const H3LoadedDef *def)
{
    if (!def || !def->groups || def->groupsCount < 1 || !def->groups[0])
        return 0;
    return def->groups[0]->count;
}

INT32 DefFrames(const char *name)
{
    H3LoadedDef *def = H3LoadedDef::Load(name);
    if (!def)
        return -1;
    const INT32 frames = GroupFrames(def);
    def->Dereference();
    return frames;
}

void CheckGraphics()
{
    if (graphicsChecked)
        return;
    framesSpells = DefFrames("Spells.def");
    framesScrolls = DefFrames("SpellScr.def");
    if (framesSpells < 0 || framesScrolls < 0)
    {
        Log("Spells.def / SpellScr.def could not be loaded yet (%d / %d frames); will look again", framesSpells,
            framesScrolls);
        return;
    }
    graphicsChecked = true;
    Log("Graphics: Spells.def %d frames, SpellScr.def %d frames", framesSpells, framesScrolls);
    for (INT32 id : ids)
        if (id >= HERO_SPELL_BYTES && !HasGraphics(id))
            Log("  spell %d has no frame %d in %s: it is not put into mage guilds or the spell book", id, id,
                id >= framesSpells ? "Spells.def" : "SpellScr.def");
}

_LHF_(HookSpTraitsEnd)
{
    // Both ways out of WoG's ParseSpTraitsTxt (first load, or restoring the backup on a new game / load):
    // the JSON spells go back into both tables.
    ApplyJson(true, true);
    return EXEC_DEFAULT;
}
} // namespace

INT32 TableSize()
{
    // WoG's own limit, the same number ERA reads for SN:H^spell^.
    if (!CodeMatches(adr::SS_SPELL_LIMIT - 3, "81 7D FC"))
        return FIRST_JSON_SPELL;
    const INT32 size = *reinterpret_cast<const INT32 *>(adr::SS_SPELL_LIMIT);
    return size < FIRST_JSON_SPELL ? FIRST_JSON_SPELL : size > MAX_SPELLS ? MAX_SPELLS : size;
}

bool TableReady()
{
    // The SS receiver and the game must both use WoG's table at 0x7BD2C0.
    return CodeMatches(0x77521C, "81 C1 C0 D2 7B 00") &&
           reinterpret_cast<UINT>(H3Spell::Get()) == adr::WOG_SPELLS && TableSize() > FIRST_JSON_SPELL;
}

void LoadJson()
{
    spells.clear();
    ids.clear();
    const INT32 size = TableSize();
    for (INT32 id = 0; id < size; ++id)
    {
        JsonSpell spell;
        if (ReadSpell(id, spell))
        {
            spells.push_back(spell);
            ids.push_back(id);
        }
    }
    Log("JSON: %d entries (table size %d)", INT32(spells.size()), size);
    for (const JsonSpell &s : spells)
        Log("  %3d %s level %d school %d flags 0x%X/0x%X mana %d/%d/%d/%d guild %s | where %d target %d mode %d "
            "radius %d/%d/%d/%d erm %d book %d shrine %d book_damage %d",
            s.id, s.full ? "new " : "edit", s.level, s.school, s.flags, s.full ? 0xFFFFFFFFu : s.flagsSet, s.mana[0],
            s.mana[1], s.mana[2], s.mana[3], s.hasGuild ? "yes" : "no", s.castWhere, s.castTarget, s.castMode,
            s.radius[0], s.radius[1], s.radius[2], s.radius[3], s.castByErm ? 1 : 0, s.inBook, s.shrine, s.bookDamage);
    if (graphicsChecked)
    {
        graphicsChecked = false; // log the frame check again for the new list
        CheckGraphics();
    }
}

void ApplyJson(bool live, bool backup)
{
    if (spells.empty())
        return;
    if (!TableReady())
    {
        static bool logged = false;
        if (!logged)
        {
            logged = true;
            Log("The spell table is not WoG's 200-entry table at 0x7BD2C0 (pointer 0x%X): JSON spells not written",
                reinterpret_cast<UINT>(H3Spell::Get()));
        }
        return;
    }
    H3Spell *table = reinterpret_cast<H3Spell *>(adr::WOG_SPELLS);
    // WoG's backup copy, used to reset the table for every new game and load (checked through WoG's own code).
    H3Spell *copy = CodeMatches(0x7757C8, "81 C6 10 B2 8A 02") && CodeMatches(0x775966, "81 C7 10 B2 8A 02")
                        ? reinterpret_cast<H3Spell *>(adr::WOG_SPELLS_BACKUP)
                        : nullptr;
    for (const JsonSpell &spell : spells)
    {
        if (live)
            Fill(table[spell.id], spell);
        if (backup && copy)
            Fill(copy[spell.id], spell);
    }
}

const JsonSpell *FindJsonSpell(INT32 spell)
{
    const auto found = std::lower_bound(ids.begin(), ids.end(), spell);
    if (found == ids.end() || *found != spell)
        return nullptr;
    return &spells[found - ids.begin()];
}

const std::vector<INT32> &JsonIds()
{
    return ids;
}

bool HasGraphics(INT32 spell)
{
    CheckGraphics();
    if (!graphicsChecked)
        return false;
    return spell >= 0 && spell < framesSpells && spell < framesScrolls;
}

INT32 JsonSpellCount()
{
    return INT32(spells.size());
}

INT32 HighestJsonId()
{
    return ids.empty() ? -1 : ids.back();
}

void InstallSpellDataHooks(PatcherInstance *pi)
{
    // 0x775989: pop edi / pop esi / pop ebx / mov esp,ebp - the common end of ParseSpTraitsTxt (0x77577F)
    if (CodeMatches(0x775989, "5F 5E 5B 8B E5 5D C3") && pi->WriteLoHook(0x775989, HookSpTraitsEnd))
        hookBits |= HOOK_SPTRAITS;
    else
        Log("  sptraits hook skipped: 0x775989 is not the expected WoG code (JSON is still applied at start)");
    // Spells.def / SpellScr.def are checked when a guild is first made (the game's files are surely loaded then).
}
} // namespace mvs
