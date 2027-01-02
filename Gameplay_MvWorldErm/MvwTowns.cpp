// Towns: which number a town has, and a few facts to walk through all towns of the map.
#include "MvwCore.h"

namespace mvw
{
INT32 TownCount()
{
    const H3Main *game = Game();
    return game && game->towns.begin() ? INT32(game->towns.end() - game->towns.begin()) : 0;
}

H3Town *TownByNumber(INT32 number)
{
    return number >= 0 && number < TownCount() ? Game()->towns.begin() + number : nullptr;
}

INT32 TownNumber(const H3Town *town)
{
    const INT32 count = TownCount();
    if (!town || !count)
        return -1;
    const UINT first = reinterpret_cast<UINT>(Game()->towns.begin());
    const UINT address = reinterpret_cast<UINT>(town);
    if (address < first || (address - first) % sizeof(H3Town) || (address - first) / sizeof(H3Town) >= UINT(count))
        return -1;
    return INT32((address - first) / sizeof(H3Town));
}

INT32 ScreenTown()
{
    const H3TownManager *manager = *reinterpret_cast<H3TownManager **>(adr::TOWN_MANAGER);
    return manager ? TownNumber(manager->town) : -1;
}

bool IsBuilt(const H3Town *town, INT32 building, bool orReplaced)
{
    constexpr UINT HAS_BUILDING = 0x4305A0; // town::hasBuilding(building, count replaced ones too): a byte
    return (THISCALL_3(INT32, HAS_BUILDING, town, building, orReplaced ? 1 : 0) & 0xFF) != 0;
}

namespace
{
constexpr INT32 BUILDING_ARTIFACT_MERCHANTS = 17; // Tower, Dungeon and Conflux only
constexpr INT32 TOWN_TOWER = 2;
constexpr INT32 TOWN_DUNGEON = 5;
constexpr INT32 TOWN_CONFLUX = 8;

// !!FU(MVW_FindTown):P(x)/(y)/(z)/?(town number);   -1 = no town there. The coordinates of the town's gate.
void __stdcall OnFindTown(Era::TEvent *)
{
    INT32 found = -1;
    for (INT32 i = 0; i < TownCount(); ++i)
    {
        const H3Town *town = TownByNumber(i);
        if (town->x == Era::x[1] && town->y == Era::x[2] && town->z == Era::x[3])
            found = i;
    }
    Era::x[4] = found;
}

// !!FU(MVW_TownInfo):P(town number)/?(number of towns)/?(x)/?(y)/?(z)/?(town type)/?(merchants built)/?(owner);
//   merchants built: 1 = this town has its Artifact Merchants, 0 = not built, -1 = this town type has none
//   No such town: x, y, z, type and owner are -1.
void __stdcall OnTownInfo(Era::TEvent *)
{
    const H3Town *town = TownByNumber(Era::x[1]);
    Era::x[2] = TownCount();
    Era::x[3] = town ? town->x : -1;
    Era::x[4] = town ? town->y : -1;
    Era::x[5] = town ? town->z : -1;
    Era::x[6] = town ? town->type : -1;
    Era::x[7] = -1;
    Era::x[8] = town ? town->owner : -1;
    if (town && (town->type == TOWN_TOWER || town->type == TOWN_DUNGEON || town->type == TOWN_CONFLUX))
        Era::x[7] = town->IsBuildingBuilt(BUILDING_ARTIFACT_MERCHANTS) ? 1 : 0;
}
} // namespace

void RegisterTowns()
{
    Era::RegisterHandler(OnFindTown, "MVW_FindTown");
    Era::RegisterHandler(OnTownInfo, "MVW_TownInfo");
}
} // namespace mvw
