// SPDX-License-Identifier: GPL-3.0-or-later
// The data packs as a server starts (Main.main, WorldLoader.load, MinecraftServer.configurePackRepository) -
// docs/conventions/data-packs.md, "Two moments".
//
// Vanilla reads what packs hold at two moments, and so does this server:
//
//   once      the registries a world is made of and everything a client is told of as it logs in - biomes and what generates
//             them, dimensions, enchantments, damage types, variants, trims, dialogs, tests... A `/reload` does not touch them.
//   anew      with the start, and again with every `/reload`: recipes, advancements, loot tables, predicates, the tags of every
//             registry, functions, templates: by read_library, here and on the keeper's worker (server/packs/keeper.cpp).
//
// As it starts both come ahead of the world, one behind the other (read_packs), and ask one view of the packs
// (`WorldInfo::packs.resources`), which is laid once, in find_packs, and let go of when they are done: so a pack that is refused
// is in neither. **Where no pack is on but the program's own there is none**: what that holds is the server's tables, and nobody
// looks at a file of it - neither of the two moments costs anything then.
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
// those hold. Written into `world.packs` and `world.kept.packs`. Nothing else of the world is read; it is held already
// (hold_world). False, with `err`: one of those files is there and cannot be read - without what it says every pack that was
// switched off would be on again -, or a pack that is there cannot be, and has what a world does not go on without: the server
// does not start.
bool find_packs(const Settings& s, WorldInfo& world, std::string& err);

// WorldLoader.load, but for what is there already: gives numbers to what the packs add to a registry (`world.kept.numbers`;
// Once::numbered says that some are new), reads what is read once (`world.once`) and what a `/reload` reads
// (`world.packs.library`), by the readers of server/packs/kinds.hpp, and lets go of `world.packs.resources`. The world is not
// opened yet. What is wrong is left out and the log says so - vanilla does not start then -, and so is a pack that is more than
// is read of any. But of what a world is made of nothing may be wrong, and no such pack may have something of it: false, with
// `err`, and the server does not start. An entry of a registry that is left out keeps its number, and what has it keeps it.
// `commands`: Game::fill_commands. On a thread that has a store for stacks.
bool read_packs(WorldInfo& world, void (*commands)(cmd::Registry&), std::string& err);

}  // namespace packs
}  // namespace server
