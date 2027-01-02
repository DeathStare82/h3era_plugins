#pragma once
// Gameplay_MageGuildLevels: the highest mage guild level of every town type can be chosen (1..5).
//
// What limits the guilds in the game (h3era.exe, checked against its disassembly):
//   1. 0x697740  __int64 [9]      which buildings a town type has at all. Castle has no guild 5, Stronghold and
//                                 Fortress have no guild 4 and 5. Copied into every town (+0x160) when a map starts.
//   2. 0x6977E8  __int64 [9][44]  what a building needs first. This is the table of the build editor (MTwEdit).
//   3. 0x46102B  the town hall screen has the limits 3 / 3 / 4 written into its code.
//   4. The town screen: the draw order (0x642EC4), the outline names (0x68A3DC) and the coordinates (0x68AA0C) have no
//      entry for the missing levels. Building one without them would crash the game.
// The plugin fills in all four. Table addresses are read from the game's code, so moved tables are followed.

#include "framework.h"

namespace mgl
{
constexpr INT32 PLUGIN_VERSION = 1;
constexpr INT32 TOWN_TYPES = 9;
constexpr INT32 BUILDINGS = 44;
constexpr INT32 GUILD_LEVELS = 5;

void LoadConfig();                    // Lang/mage_guild_levels.json and MTwEdit's TownsSetup.mop
void InstallHooks(PatcherInstance *pi);

void OnSaveGame();                    // remembers which guild levels the map allowed in each town
void OnReadSave();
void OnGameLoaded();                  // brings the towns of a loaded game in line with the settings
} // namespace mgl
