// SPDX-License-Identifier: GPL-3.0-or-later
// The data packs as a server starts (Main.main, WorldLoader.load, MinecraftServer.configurePackRepository) -
// docs/conventions/data-packs.md, "Two moments".
//
// Vanilla reads what packs hold at two moments, and so does this server:
//
//   once      ahead of the world: the registries a world is made of and everything a client is told of as it logs in - biomes and
//   what
//             generates them, dimensions, enchantments, damage types, variants, trims, dialogs, tests... A `/reload` does not
//             touch them: read_once.
//   anew      behind it, and again with every `/reload`: recipes, advancements, loot tables, predicates, the tags of every
//   registry,
//             functions, templates: read_first here, the keeper's worker later (server/packs/keeper.cpp) - both by read_library.
//
// Both ask one view of the packs (`WorldInfo::packs.resources`), which is laid once, in find_packs, and let go of when the second
// is over. **Where no pack is on but the program's own there is none**: what that holds is the server's tables, and nobody looks
// at a file of it - neither of the two moments costs anything then.
//
// All of it is the thread's that opens the world, before any other is there.
#pragma once

#include <string>

#include "base/types.hpp"

namespace server {

struct Settings;
struct WorldInfo;
namespace cmd {
class Registry;
}

namespace packs {

// Which packs there are and which of them are on, by what the world was kept with - its world.json, or the level.dat of one that
// is to be imported -, or, where there is no world yet, by `initial-enabled-packs` and `initial-disabled-packs`; and all that
// those hold. Written into `world.packs` and `world.kept.packs`. Nothing else of the world is read, and it is not locked yet.
// False, with `err`: one of those files is there and cannot be read. The server does not start: without what it says every pack
// that was switched off would be on again.
bool find_packs(const Settings& s, WorldInfo& world, std::string& err);

// What is read once. **Here a reader for one of those kinds is called** (server/packs/kinds.hpp: When::kOnce), with
// `world.packs.resources` in its hand - where there are any - and the world not opened; what it makes is WorldInfo's to keep.
// There is none yet: what the packs have of them is named in the log. False, with `err`: the server does not start (vanilla:
// "Failed to load datapacks, can't proceed with server load").
bool read_once(WorldInfo& world, std::string& err);

// What a `/reload` reads, for the first time: `world.packs.library`. A loot table, a predicate or a modifier that is wrong is
// left out, and so is a pack that is more than is read of any; the log says so (vanilla does not start with the one, and may not
// come to an end with the other). `commands`: Game::fill_commands.
void read_first(WorldInfo& world, void (*commands)(cmd::Registry&));

}  // namespace packs
}  // namespace server
