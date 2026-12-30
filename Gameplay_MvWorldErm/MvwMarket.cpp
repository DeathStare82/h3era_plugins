// Artifact Merchants of towns and Black Markets of the map: what they sell and when it is renewed.
//
// How the game does it (homm3-decomp src/game.cpp, src/tradpost.cpp, src/philai.cpp):
//   * game::m_marketArtifacts[7] (H3Main::artifactMerchant) is ONE list for the Artifact Merchants of every town.
//     It is rolled when a map starts and again by game::perMonth() on the first day of every month.
//   * Every Black Market has a list of its own (H3Main::blackMarkets, the map object holds the index). It is rolled
//     when the map starts and never again.
//   * A list is 3 treasure, 3 minor and 1 major artifact. A sold artifact leaves an empty place (-1).
//
// "Every town sells its own" (MVW_SetMerchantMode 1): the plugin keeps a list for each town. While a player has the
// merchants' or the marketplace window of a town open, or a computer hero buys there, that town's list lies in the
// game's own list, so all of the game's code works with it; afterwards the shared list is put back.
#include "MvwCore.h"
#include <cstring>
#include <map>
#include <vector>

namespace mvw
{
namespace
{
constexpr INT32 SLOTS = 7;
constexpr INT32 EMPTY_PLACE = -1;
constexpr INT32 ARTIFACT_SCROLL = 1; // a scroll needs a spell, which a market list has no place for
constexpr INT32 SLOT_CLASS[SLOTS] = {2, 2, 2, 4, 4, 4, 8}; // the game's: treasure x3, minor x3, major
constexpr INT32 NATIVE_ARTIFACTS = 144;

// Town numbers with a special meaning in the ERM functions
constexpr INT32 TOWN_SHARED = -1; // the list all towns share
constexpr INT32 TOWN_SCREEN = -2; // the town whose screen is open
constexpr INT32 TOWN_ALL = -3;    // every town

constexpr LPCSTR TRIGGER_RENEW = "MVW_OnMarketRenew";
constexpr LPCSTR SAVE_SECTION = "DeathStare.MvWorldErm.Market";
constexpr INT32 SAVE_MAGIC = 0x4D57564D; // "MVWM"
constexpr INT32 SAVE_VERSION = 1;
constexpr INT32 SAVE_MAX_NUMBERS = 1 << 16;

struct Stock
{
    INT32 artifacts[SLOTS];
};
static_assert(sizeof(Stock) == sizeof(H3BlackMarket), "A market list is 7 numbers.");

struct TownMarket
{
    bool rolled = false; // stock holds a list (it is made when the mode is turned on or on first use)
    Stock stock = {{EMPTY_PLACE, EMPTY_PLACE, EMPTY_PLACE, EMPTY_PLACE, EMPTY_PLACE, EMPTY_PLACE, EMPTY_PLACE}};
    RenewRule rule; // -1 = as merchantRule says
};

// Everything that belongs to one game and goes into the saved game.
struct State
{
    bool ownStocks = false;            // MVW_SetMerchantMode
    RenewRule merchantRule;            // the shared list, and every town without a rule of its own; -1 = monthly
    RenewRule blackRule;               // every Black Market without a rule of its own; -1 = never
    std::map<INT32, TownMarket> towns; // by town number
    std::map<INT32, RenewRule> blackRules; // by Black Market index
} state;

// A renewal that MVW_OnMarketRenew has not been told about yet.
struct Renewal
{
    INT32 kind; // 0 = Artifact Merchants, 1 = Black Market
    INT32 index; // town number (-1 = shared list) / Black Market index
    INT32 reason; // 0 = the day came, 1 = MVW_RenewMerchant / MVW_RenewBlackMarket
};
std::vector<Renewal> pending;
bool inTrigger = false;

// The list of a town lying in the game's own list right now.
struct Exchange
{
    INT32 town = -1;
    Stock shared;
} exchange;

Stock &GameList()
{
    return *reinterpret_cast<Stock *>(&Game()->artifactMerchant);
}

Stock &SharedStock()
{
    return exchange.town >= 0 ? exchange.shared : GameList();
}

// ------------------------------------------------------------------------------------------------
// Rolling a list
// ------------------------------------------------------------------------------------------------

// The game marks every artifact it has given out and prefers the others until none are left. Many towns with short
// periods would use up that pool and change what the map gives, so the plugin's own rolls do not count.
class PoolGuard
{
  public:
    PoolGuard() { std::memcpy(used, Game()->randomArtifacts, sizeof(used)); }
    ~PoolGuard() { std::memcpy(Game()->randomArtifacts, used, sizeof(used)); }
    PoolGuard(const PoolGuard &) = delete;
    PoolGuard &operator=(const PoolGuard &) = delete;

  private:
    INT8 used[NATIVE_ARTIFACTS];
};

void Roll(Stock &stock)
{
    for (INT32 slot = 0; slot < SLOTS; ++slot)
    {
        INT32 artifact = EMPTY_PLACE;
        for (INT32 attempt = 0; attempt < 30; ++attempt)
        {
            artifact = THISCALL_2(INT32, fn::RANDOM_ARTIFACT, Game(), SLOT_CLASS[slot]);
            bool twice = false;
            for (INT32 before = 0; before < slot; ++before)
                twice = twice || stock.artifacts[before] == artifact;
            if (!twice || artifact < 0)
                break;
        }
        stock.artifacts[slot] = artifact < 0 ? EMPTY_PLACE : artifact;
    }
}

// The list of a town, made if there is none yet.
Stock &TownStock(INT32 town)
{
    if (exchange.town == town)
        return GameList();
    TownMarket &market = state.towns[town];
    if (!market.rolled)
    {
        PoolGuard guard;
        Roll(market.stock);
        market.rolled = true;
    }
    return market.stock;
}

bool SellsArtifacts(const H3Town *town)
{
    return town->type == 2 || town->type == 5 || town->type == 8; // Tower, Dungeon, Conflux
}

// ------------------------------------------------------------------------------------------------
// Black Markets
// ------------------------------------------------------------------------------------------------
INT32 BlackMarketCount()
{
    const H3Main *game = Game();
    return game && game->blackMarkets.begin() ? INT32(game->blackMarkets.end() - game->blackMarkets.begin()) : 0;
}

Stock &BlackStock(INT32 index)
{
    return *reinterpret_cast<Stock *>(Game()->blackMarkets.begin() + index);
}

// Index of the Black Market whose entrance is at x/y/z (a hero may stand on it), -1 = none.
INT32 BlackMarketAt(INT32 x, INT32 y, INT32 z)
{
    H3Main *game = Game();
    if (!game)
        return -1;
    H3MainSetup &map = game->mainSetup;
    if (x < 0 || y < 0 || z < 0 || x >= INT32(map.mapSize) || y >= INT32(map.mapSize) ||
        z > (map.hasUnderground ? 1 : 0))
        return -1;
    const H3MapItem *item = map.mapitems + x + (y + z * INT32(map.mapSize)) * INT32(map.mapSize);
    if (!item->IsEntrance() || item->GetRealType() != eObject::BLACK_MARKET)
        return -1;
    const INT32 index = INT32(item->GetRealSetup());
    return index >= 0 && index < BlackMarketCount() ? index : -1;
}

bool FindBlackMarket(INT32 index, INT32 &x, INT32 &y, INT32 &z)
{
    const H3Main *game = Game();
    const INT32 size = game ? INT32(game->mainSetup.mapSize) : 0;
    const INT32 levels = game && game->mainSetup.hasUnderground ? 2 : 1;
    for (z = 0; z < levels; ++z)
        for (y = 0; y < size; ++y)
            for (x = 0; x < size; ++x)
                if (BlackMarketAt(x, y, z) == index)
                    return true;
    x = y = z = -1;
    return false;
}

// ------------------------------------------------------------------------------------------------
// Renewal
// ------------------------------------------------------------------------------------------------
RenewRule EffectiveMerchantRule(INT32 town)
{
    if (town >= 0)
    {
        const auto found = state.towns.find(town);
        if (found != state.towns.end() && found->second.rule.Own())
            return found->second.rule;
    }
    return state.merchantRule.Own() ? state.merchantRule : MonthlyRule();
}

RenewRule EffectiveBlackRule(INT32 index)
{
    const auto found = state.blackRules.find(index);
    if (found != state.blackRules.end() && found->second.Own())
        return found->second;
    return state.blackRule.Own() ? state.blackRule : NeverRule();
}

void RenewTown(INT32 town, INT32 reason)
{
    Stock &stock = TownStock(town);
    Roll(stock);
    pending.push_back({0, town, reason});
}

// Tells the script about the renewals, one call each. Not from inside itself: a renewal the script asks for in
// MVW_OnMarketRenew changes the list and that is all.
void FireRenewals()
{
    if (inTrigger || pending.empty())
        return;
    std::vector<Renewal> events;
    events.swap(pending);
    if (!Game() || !ErmFunctionExists(TRIGGER_RENEW))
        return;
    inTrigger = true;
    for (const Renewal &event : events)
    {
        INT32 args[6] = {event.kind, event.index, -1, -1, -1, event.reason};
        if (event.kind == 1)
        {
            if (!FindBlackMarket(event.index, args[2], args[3], args[4]))
                continue; // the object is gone from the map
        }
        else if (const H3Town *town = TownByNumber(event.index))
        {
            args[2] = town->x;
            args[3] = town->y;
            args[4] = town->z;
        }
        CallErmFunction(TRIGGER_RENEW, args, 6);
    }
    pending.clear(); // renewals made inside the trigger
    inTrigger = false;
}

// After the game has begun a new day.
void OnNewDay(const Stock &sharedBefore)
{
    const INT32 today = Today();
    pending.clear(); // of yesterday, if ERA had no daily event to tell the script about them
    if (state.merchantRule.Own() && IsDue(MonthlyRule(), today))
        SharedStock() = sharedBefore; // the game has just rolled it, but a period of the script's own is set
    PoolGuard guard;
    if (state.ownStocks)
    {
        for (INT32 i = 0; i < TownCount(); ++i)
        {
            const auto found = state.towns.find(i);
            if (found != state.towns.end() && found->second.rolled && IsDue(EffectiveMerchantRule(i), today))
                RenewTown(i, 0);
        }
    }
    else if (IsDue(EffectiveMerchantRule(TOWN_SHARED), today))
    {
        if (state.merchantRule.Own())
            Roll(SharedStock()); // else the game has done it
        pending.push_back({0, TOWN_SHARED, 0});
    }
    for (INT32 i = 0; i < BlackMarketCount(); ++i)
    {
        if (!IsDue(EffectiveBlackRule(i), today))
            continue;
        Roll(BlackStock(i));
        pending.push_back({1, i, 0});
    }
}

// ------------------------------------------------------------------------------------------------
// Hooks
// ------------------------------------------------------------------------------------------------

// Puts a town's list into the game's list for as long as the object lives.
class TownListInGame
{
  public:
    explicit TownListInGame(INT32 town)
    {
        if (!Game() || !state.ownStocks || town < 0 || exchange.town >= 0)
            return;
        const Stock stock = TownStock(town);
        exchange.shared = GameList();
        exchange.town = town;
        GameList() = stock;
        active = true;
    }
    ~TownListInGame()
    {
        if (!active || !Game())
            return;
        const INT32 town = exchange.town;
        const Stock stock = GameList(); // what is left after buying
        exchange.town = -1;
        GameList() = exchange.shared;
        TownMarket &market = state.towns[town];
        market.stock = stock;
        market.rolled = true;
    }
    TownListInGame(const TownListInGame &) = delete;
    TownListInGame &operator=(const TownListInGame &) = delete;

  private:
    bool active = false;
};

void __stdcall Game_PerDay(HiHook *hook, H3Main *game)
{
    Stock before = {};
    if (Game())
        before = SharedStock();
    THISCALL_1(void, hook->GetDefaultFunc(), game);
    if (Game())
        OnNewDay(before);
}

void __stdcall Town_ArtifactMerchants(HiHook *hook)
{
    TownListInGame list(ScreenTown());
    CDECL_0(void, hook->GetDefaultFunc());
}

void __stdcall Town_Marketplace(HiHook *hook)
{
    TownListInGame list(ScreenTown());
    CDECL_0(void, hook->GetDefaultFunc());
}

void __stdcall AI_BuyArtifacts(HiHook *hook, H3Hero *hero, H3Town *town)
{
    TownListInGame list(TownNumber(town));
    FASTCALL_2(void, hook->GetDefaultFunc(), hero, town);
}

const Signature SIGNATURES[] = {
    {HOOK_NEW_DAY, "new_day", fn::PER_DAY, {{0x14, adr::GAME_OVER}}, {fn::PER_WEEK, fn::PER_MONTH}},
    {HOOK_MERCHANTS,
     "town_merchants",
     fn::ARTIFACT_MERCHANTS,
     {{0x64, adr::CURRENT_PLAYER}, {0x6B, adr::MAIN}, {0xEC, adr::TOWN_MANAGER}},
     {}},
    {HOOK_MARKETPLACE,
     "town_marketplace",
     fn::MARKETPLACE,
     {{0x03, adr::CURRENT_PLAYER}, {0x0A, adr::MAIN}, {0x8A, adr::TOWN_MANAGER}},
     {}},
    {HOOK_AI,
     "ai_buying",
     fn::AI_BUY_ARTIFACTS,
     {{0x22, adr::CURRENT_PLAYER},
      {0x43, adr::MAIN},
      {0xD3, adr::CURRENT_PLAYER},
      {0x109, adr::MAIN},
      {0x151, adr::CURRENT_PLAYER},
      {0x194, adr::MAIN},
      {0x1E8, adr::MAIN}},
     {}},
};

// ------------------------------------------------------------------------------------------------
// ERM functions
// ------------------------------------------------------------------------------------------------
bool MapLoaded(LPCSTR function)
{
    if (Game())
        return true;
    ShowError(function, "no_map", "there is no map yet");
    return false;
}

INT32 ArtifactCount()
{
    const INT32 count = IntAt(adr::ARTIFACT_COUNT);
    return count >= NATIVE_ARTIFACTS && count <= 100000 ? count : NATIVE_ARTIFACTS;
}

// 0 = leave the place as it is (ERM passes 0 for a value left out), -1 = empty.
bool CheckArtifact(LPCSTR function, INT32 artifact)
{
    if (artifact == 0 || artifact == EMPTY_PLACE || (artifact > ARTIFACT_SCROLL && artifact < ArtifactCount()))
        return true;
    ShowError(function, "artifact", "wrong artifact number (-1 = empty place; a spell scroll, 1, cannot be sold)");
    return false;
}

bool CheckSlot(LPCSTR function, INT32 slot)
{
    if (slot >= 1 && slot <= SLOTS)
        return true;
    ShowError(function, "slot", "the place must be 1..7");
    return false;
}

bool CheckPeriod(LPCSTR function, INT32 days)
{
    if (days < -1 || days > MAX_RENEW_DAYS)
    {
        ShowError(function, "days", "the number of days must be -1..10000");
        return false;
    }
    if (days >= 0 && !(hookBits & HOOK_NEW_DAY))
    {
        ShowError(function, "hook", "this part is not connected to the game, see MvWorldErm.log");
        return false;
    }
    return true;
}

// The towns meant by the first value of a function. For the lists; TOWN_SHARED in the result = the shared list.
bool ParseTowns(LPCSTR function, INT32 value, bool edit, std::vector<INT32> &towns)
{
    if (value == TOWN_SHARED || (value == TOWN_ALL && !state.ownStocks))
    {
        towns.push_back(TOWN_SHARED);
        return true;
    }
    if (value == TOWN_ALL)
    {
        for (INT32 i = 0; i < TownCount(); ++i)
            if (SellsArtifacts(TownByNumber(i)))
                towns.push_back(i);
        return true;
    }
    const INT32 town = value == TOWN_SCREEN ? ScreenTown() : value;
    if (!TownByNumber(town))
    {
        ShowError(function, "no_town", "there is no town with this number");
        return false;
    }
    if (!state.ownStocks && edit)
    {
        ShowError(function, "mode", "turn on lists of their own for the towns first: !!FU(MVW_SetMerchantMode):P1;");
        return false;
    }
    towns.push_back(state.ownStocks ? town : TOWN_SHARED);
    return true;
}

Stock &StockOf(INT32 town)
{
    return town == TOWN_SHARED ? SharedStock() : TownStock(town);
}

// The Black Markets meant by x/y/z (x1..x3); x = -1: all of them.
bool ParseBlackMarkets(LPCSTR function, bool allAllowed, std::vector<INT32> &markets)
{
    if (Era::x[1] == -1 && allAllowed)
    {
        for (INT32 i = 0; i < BlackMarketCount(); ++i)
            markets.push_back(i);
        return true;
    }
    const INT32 index = BlackMarketAt(Era::x[1], Era::x[2], Era::x[3]);
    if (index < 0)
    {
        ShowError(function, "no_black_market", "there is no Black Market at these coordinates");
        return false;
    }
    markets.push_back(index);
    return true;
}

// Writes 7 values (x[first]..) into a list, 0 = leave as it is.
void EditStock(Stock &stock, const INT32 *artifacts)
{
    for (INT32 i = 0; i < SLOTS; ++i)
        if (artifacts[i] != 0)
            stock.artifacts[i] = artifacts[i];
}

bool CheckArtifacts(LPCSTR function, const INT32 *artifacts)
{
    for (INT32 i = 0; i < SLOTS; ++i)
        if (!CheckArtifact(function, artifacts[i]))
            return false;
    return true;
}

// !!FU(MVW_SetMerchantMode):P(0 = all towns share one list, as in the game / 1 = every town sells its own);
void __stdcall OnSetMerchantMode(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_SetMerchantMode";
    if (!MapLoaded(NAME))
        return;
    const bool own = Era::x[1] != 0;
    constexpr UINT NEEDED = HOOK_MERCHANTS | HOOK_MARKETPLACE;
    if (own && (hookBits & NEEDED) != NEEDED)
    {
        ShowError(NAME, "hook", "this part is not connected to the game, see MvWorldErm.log");
        return;
    }
    state.ownStocks = own;
    if (!own)
        return; // the towns' lists stay and are used again when the mode is turned on later
    PoolGuard guard; // one guard for all towns: they get different artifacts as long as there are enough
    for (INT32 i = 0; i < TownCount(); ++i)
        if (SellsArtifacts(TownByNumber(i)))
        {
            TownMarket &market = state.towns[i];
            if (!market.rolled)
                Roll(market.stock);
            market.rolled = true;
        }
}

// !!FU(MVW_GetMerchantMode):P?(mode);
void __stdcall OnGetMerchantMode(Era::TEvent *)
{
    Era::x[1] = state.ownStocks ? 1 : 0;
}

// !!FU(MVW_SetMerchantSlot):P(town)/(place 1..7)/(artifact);
void __stdcall OnSetMerchantSlot(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_SetMerchantSlot";
    const INT32 slot = Era::x[2];
    const INT32 artifact = Era::x[3];
    std::vector<INT32> towns;
    if (!MapLoaded(NAME) || !CheckSlot(NAME, slot) || !CheckArtifact(NAME, artifact) ||
        !ParseTowns(NAME, Era::x[1], true, towns) || artifact == 0)
        return;
    for (const INT32 town : towns)
        StockOf(town).artifacts[slot - 1] = artifact;
}

// !!FU(MVW_GetMerchantSlot):P(town)/(place 1..7)/?(artifact);
void __stdcall OnGetMerchantSlot(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_GetMerchantSlot";
    const INT32 slot = Era::x[2];
    std::vector<INT32> towns;
    Era::x[3] = EMPTY_PLACE;
    if (MapLoaded(NAME) && CheckSlot(NAME, slot) && ParseTowns(NAME, Era::x[1], false, towns) && !towns.empty())
        Era::x[3] = StockOf(towns[0]).artifacts[slot - 1];
}

// !!FU(MVW_SetMerchantArts):P(town)/(artifact 1)/.../(artifact 7);
void __stdcall OnSetMerchantArts(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_SetMerchantArts";
    std::vector<INT32> towns;
    if (!MapLoaded(NAME) || !CheckArtifacts(NAME, &Era::x[2]) || !ParseTowns(NAME, Era::x[1], true, towns))
        return;
    for (const INT32 town : towns)
        EditStock(StockOf(town), &Era::x[2]);
}

// !!FU(MVW_GetMerchantArts):P(town)/?(artifact 1)/.../?(artifact 7);
void __stdcall OnGetMerchantArts(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_GetMerchantArts";
    std::vector<INT32> towns;
    const bool found = MapLoaded(NAME) && ParseTowns(NAME, Era::x[1], false, towns) && !towns.empty();
    for (INT32 i = 0; i < SLOTS; ++i)
        Era::x[2 + i] = found ? StockOf(towns[0]).artifacts[i] : EMPTY_PLACE;
}

// !!FU(MVW_SetMerchantRenew):P(town)/(days)/(day);
//   town -1: the shared list and every town without a period of its own.
//   days -1: as in the game (every month) / as the general period says; 0: never; N: every N days
//   day: on which of the N days, 1..N (left out = the first)
void __stdcall OnSetMerchantRenew(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_SetMerchantRenew";
    const INT32 value = Era::x[1];
    if (!MapLoaded(NAME) || !CheckPeriod(NAME, Era::x[2]))
        return;
    const RenewRule rule = MakeRule(Era::x[2], Era::x[3]);
    if (value == TOWN_SHARED)
    {
        state.merchantRule = rule;
        return;
    }
    if (value == TOWN_ALL)
    {
        for (INT32 i = 0; i < TownCount(); ++i)
            if (SellsArtifacts(TownByNumber(i)))
                state.towns[i].rule = rule;
        return;
    }
    const INT32 town = value == TOWN_SCREEN ? ScreenTown() : value;
    if (TownByNumber(town))
        state.towns[town].rule = rule;
    else
        ShowError(NAME, "no_town", "there is no town with this number");
}

void AnswerRule(INT32 first, const RenewRule &own, const RenewRule &effective)
{
    const INT32 today = Today();
    Era::x[first] = own.days;
    Era::x[first + 1] = own.day;
    Era::x[first + 2] = NextDue(effective, today);
    Era::x[first + 3] = today;
}

// !!FU(MVW_GetMerchantRenew):P(town)/?(days)/?(day)/?(next renewal, 0 = never)/?(today);   days are counted from the
//   first day of the game = 1
void __stdcall OnGetMerchantRenew(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_GetMerchantRenew";
    if (!MapLoaded(NAME))
        return;
    if (Era::x[1] == TOWN_SHARED)
    {
        AnswerRule(2, state.merchantRule, EffectiveMerchantRule(TOWN_SHARED));
        return;
    }
    const INT32 town = Era::x[1] == TOWN_SCREEN ? ScreenTown() : Era::x[1];
    if (!TownByNumber(town))
    {
        ShowError(NAME, "no_town", "there is no town with this number");
        return;
    }
    const auto found = state.towns.find(town);
    AnswerRule(2, found == state.towns.end() ? RenewRule() : found->second.rule,
               EffectiveMerchantRule(state.ownStocks ? town : TOWN_SHARED));
}

// !!FU(MVW_RenewMerchant):P(town);   new random artifacts right now
void __stdcall OnRenewMerchant(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_RenewMerchant";
    std::vector<INT32> towns;
    if (!MapLoaded(NAME) || !ParseTowns(NAME, Era::x[1], true, towns))
        return;
    {
        PoolGuard guard;
        for (const INT32 town : towns)
        {
            Roll(StockOf(town));
            pending.push_back({0, town, 1});
        }
    }
    FireRenewals();
}

// !!FU(MVW_SetBlackMarketSlot):P(x)/(y)/(z)/(place 1..7)/(artifact);   x = -1: every Black Market of the map
void __stdcall OnSetBlackMarketSlot(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_SetBlackMarketSlot";
    const INT32 slot = Era::x[4];
    const INT32 artifact = Era::x[5];
    std::vector<INT32> markets;
    if (!MapLoaded(NAME) || !CheckSlot(NAME, slot) || !CheckArtifact(NAME, artifact) ||
        !ParseBlackMarkets(NAME, true, markets) || artifact == 0)
        return;
    for (const INT32 market : markets)
        BlackStock(market).artifacts[slot - 1] = artifact;
}

// !!FU(MVW_GetBlackMarketSlot):P(x)/(y)/(z)/(place 1..7)/?(artifact);
void __stdcall OnGetBlackMarketSlot(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_GetBlackMarketSlot";
    const INT32 slot = Era::x[4];
    std::vector<INT32> markets;
    Era::x[5] = EMPTY_PLACE;
    if (MapLoaded(NAME) && CheckSlot(NAME, slot) && ParseBlackMarkets(NAME, false, markets))
        Era::x[5] = BlackStock(markets[0]).artifacts[slot - 1];
}

// !!FU(MVW_SetBlackMarketArts):P(x)/(y)/(z)/(artifact 1)/.../(artifact 7);   x = -1: every Black Market
void __stdcall OnSetBlackMarketArts(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_SetBlackMarketArts";
    std::vector<INT32> markets;
    if (!MapLoaded(NAME) || !CheckArtifacts(NAME, &Era::x[4]) || !ParseBlackMarkets(NAME, true, markets))
        return;
    for (const INT32 market : markets)
        EditStock(BlackStock(market), &Era::x[4]);
}

// !!FU(MVW_GetBlackMarketArts):P(x)/(y)/(z)/?(artifact 1)/.../?(artifact 7);
void __stdcall OnGetBlackMarketArts(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_GetBlackMarketArts";
    std::vector<INT32> markets;
    const bool found = MapLoaded(NAME) && ParseBlackMarkets(NAME, false, markets);
    for (INT32 i = 0; i < SLOTS; ++i)
        Era::x[4 + i] = found ? BlackStock(markets[0]).artifacts[i] : EMPTY_PLACE;
}

// !!FU(MVW_SetBlackMarketRenew):P(x)/(y)/(z)/(days)/(day);   x = -1: every Black Market without a period of its own.
//   days -1: as in the game (never) / as the general period says
void __stdcall OnSetBlackMarketRenew(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_SetBlackMarketRenew";
    if (!MapLoaded(NAME) || !CheckPeriod(NAME, Era::x[4]))
        return;
    const RenewRule rule = MakeRule(Era::x[4], Era::x[5]);
    if (Era::x[1] == -1)
    {
        state.blackRule = rule;
        return;
    }
    std::vector<INT32> markets;
    if (ParseBlackMarkets(NAME, false, markets))
        state.blackRules[markets[0]] = rule;
}

// !!FU(MVW_GetBlackMarketRenew):P(x)/(y)/(z)/?(days)/?(day)/?(next renewal, 0 = never)/?(today);
void __stdcall OnGetBlackMarketRenew(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_GetBlackMarketRenew";
    if (!MapLoaded(NAME))
        return;
    if (Era::x[1] == -1)
    {
        AnswerRule(4, state.blackRule, EffectiveBlackRule(-1));
        return;
    }
    std::vector<INT32> markets;
    if (!ParseBlackMarkets(NAME, false, markets))
        return;
    const auto found = state.blackRules.find(markets[0]);
    AnswerRule(4, found == state.blackRules.end() ? RenewRule() : found->second, EffectiveBlackRule(markets[0]));
}

// !!FU(MVW_RenewBlackMarket):P(x)/(y)/(z);   x = -1: every Black Market
void __stdcall OnRenewBlackMarket(Era::TEvent *)
{
    constexpr LPCSTR NAME = "MVW_RenewBlackMarket";
    std::vector<INT32> markets;
    if (!MapLoaded(NAME) || !ParseBlackMarkets(NAME, true, markets))
        return;
    {
        PoolGuard guard;
        for (const INT32 market : markets)
        {
            Roll(BlackStock(market));
            pending.push_back({1, market, 1});
        }
    }
    FireRenewals();
}

// ------------------------------------------------------------------------------------------------
// Events
// ------------------------------------------------------------------------------------------------

// ERA's daily event comes for every player at the start of the turn, so the first one comes before anybody plays.
// The new day itself is no place for scripts: the game has no current player at that moment.
void __stdcall OnEveryDay(Era::TEvent *)
{
    FireRenewals();
}

void __stdcall OnSavegameWrite(Era::TEvent *)
{
    std::vector<INT32> data = {SAVE_MAGIC,
                               SAVE_VERSION,
                               state.ownStocks ? 1 : 0,
                               state.merchantRule.days,
                               state.merchantRule.day,
                               state.blackRule.days,
                               state.blackRule.day,
                               INT32(state.towns.size())};
    for (const auto &entry : state.towns)
    {
        const Stock &stock = entry.first == exchange.town && Game() ? GameList() : entry.second.stock;
        data.push_back(entry.first);
        data.push_back(entry.second.rolled ? 1 : 0);
        data.insert(data.end(), stock.artifacts, stock.artifacts + SLOTS);
        data.push_back(entry.second.rule.days);
        data.push_back(entry.second.rule.day);
    }
    data.push_back(INT32(state.blackRules.size()));
    for (const auto &entry : state.blackRules)
    {
        data.push_back(entry.first);
        data.push_back(entry.second.days);
        data.push_back(entry.second.day);
    }
    INT32 numbers = INT32(data.size());
    Era::WriteSavegameSection(sizeof(numbers), &numbers, SAVE_SECTION);
    Era::WriteSavegameSection(INT32(numbers * sizeof(INT32)), data.data(), SAVE_SECTION);
}

// Reads the numbers one after another; anything missing makes the whole section invalid.
class Reader
{
  public:
    explicit Reader(const std::vector<INT32> &data) : data(data) {}
    INT32 Next()
    {
        if (at >= data.size())
        {
            valid = false;
            return 0;
        }
        return data[at++];
    }
    RenewRule Rule()
    {
        const INT32 days = Next();
        return MakeRule(days, Next());
    }
    INT32 Count()
    {
        const INT32 count = Next();
        if (count < 0 || size_t(count) > data.size())
            valid = false;
        return valid ? count : 0;
    }
    bool valid = true;

  private:
    const std::vector<INT32> &data;
    size_t at = 0;
};

bool ReadState(State &loaded)
{
    INT32 numbers = 0;
    if (Era::ReadSavegameSection(sizeof(numbers), &numbers, SAVE_SECTION) != sizeof(numbers))
        return false; // a game saved without this plugin
    if (numbers < 9 || numbers > SAVE_MAX_NUMBERS)
        return false;
    std::vector<INT32> data(numbers);
    const INT32 bytes = INT32(numbers * sizeof(INT32));
    if (Era::ReadSavegameSection(bytes, data.data(), SAVE_SECTION) != bytes)
        return false;
    Reader reader(data);
    if (reader.Next() != SAVE_MAGIC || reader.Next() != SAVE_VERSION)
        return false;
    loaded.ownStocks = reader.Next() != 0;
    loaded.merchantRule = reader.Rule();
    loaded.blackRule = reader.Rule();
    for (INT32 left = reader.Count(); left > 0 && reader.valid; --left)
    {
        TownMarket &market = loaded.towns[reader.Next()];
        market.rolled = reader.Next() != 0;
        for (INT32 &artifact : market.stock.artifacts)
            artifact = reader.Next();
        market.rule = reader.Rule();
    }
    for (INT32 left = reader.Count(); left > 0 && reader.valid; --left)
    {
        const INT32 index = reader.Next();
        loaded.blackRules[index] = reader.Rule();
    }
    return reader.valid;
}

void __stdcall OnSavegameRead(Era::TEvent *)
{
    ResetMarket();
    State loaded;
    if (ReadState(loaded))
        state = loaded;
}
} // namespace

void ResetMarket()
{
    state = State();
    pending.clear();
    inTrigger = false;
    // Only forgotten, not put back: the game whose list it was is gone (ERA's quick exit leaves windows this way).
    exchange.town = -1;
}

void InstallMarketHooks(PatcherInstance *pi)
{
    Log("Artifact Merchants and Black Markets:");
    InstallHook(pi, SIGNATURES[0], THISCALL_, reinterpret_cast<void *>(Game_PerDay));
    InstallHook(pi, SIGNATURES[1], CDECL_, reinterpret_cast<void *>(Town_ArtifactMerchants));
    InstallHook(pi, SIGNATURES[2], CDECL_, reinterpret_cast<void *>(Town_Marketplace));
    InstallHook(pi, SIGNATURES[3], FASTCALL_, reinterpret_cast<void *>(AI_BuyArtifacts));
}

void RegisterMarket()
{
    Era::RegisterHandler(OnSetMerchantMode, "MVW_SetMerchantMode");
    Era::RegisterHandler(OnGetMerchantMode, "MVW_GetMerchantMode");
    Era::RegisterHandler(OnSetMerchantSlot, "MVW_SetMerchantSlot");
    Era::RegisterHandler(OnGetMerchantSlot, "MVW_GetMerchantSlot");
    Era::RegisterHandler(OnSetMerchantArts, "MVW_SetMerchantArts");
    Era::RegisterHandler(OnGetMerchantArts, "MVW_GetMerchantArts");
    Era::RegisterHandler(OnSetMerchantRenew, "MVW_SetMerchantRenew");
    Era::RegisterHandler(OnGetMerchantRenew, "MVW_GetMerchantRenew");
    Era::RegisterHandler(OnRenewMerchant, "MVW_RenewMerchant");
    Era::RegisterHandler(OnSetBlackMarketSlot, "MVW_SetBlackMarketSlot");
    Era::RegisterHandler(OnGetBlackMarketSlot, "MVW_GetBlackMarketSlot");
    Era::RegisterHandler(OnSetBlackMarketArts, "MVW_SetBlackMarketArts");
    Era::RegisterHandler(OnGetBlackMarketArts, "MVW_GetBlackMarketArts");
    Era::RegisterHandler(OnSetBlackMarketRenew, "MVW_SetBlackMarketRenew");
    Era::RegisterHandler(OnGetBlackMarketRenew, "MVW_GetBlackMarketRenew");
    Era::RegisterHandler(OnRenewBlackMarket, "MVW_RenewBlackMarket");
    Era::RegisterHandler(OnEveryDay, "OnEveryDay");
    Era::RegisterHandler(OnSavegameWrite, "OnSavegameWrite");
    Era::RegisterHandler(OnSavegameRead, "OnSavegameRead");
}
} // namespace mvw
