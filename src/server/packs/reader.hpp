// SPDX-License-Identifier: GPL-3.0-or-later
// What is read out of the packs that are on with the start and with every `/reload`, into one Library
// (ServerFunctionLibrary.reload, ReloadableServerRegistries.reload) - docs/conventions/data-packs.md, "What is read".
//
// Which files there are, and which of them counts, is Resources' to say (server/packs/resources.hpp). A reader here is a function
// that goes through a folder of those and puts what it makes of each file into the library: another kind is another such
// function, called by read_library in vanilla's order, and its row in server/packs/kinds.cpp.
//
// Long: a big pack is thousands of files, each opened, unpacked and read line by line. It is a worker's to do, or whoever's opens
// the world - never a tick's.
#pragma once

#include <memory>

#include "base/types.hpp"
#include "server/packs/library.hpp"
#include "server/packs/resources.hpp"

namespace server {

namespace cmd {
class Registry;
}

namespace packs {

// What a function's lines are held against.
struct Compilation {
    u8 level = 2;  // what they may do: function-permission-level
    // The server's commands, into a registry of this reading's own (Game::fill_commands). Null: no line is looked at (a test).
    void (*commands)(cmd::Registry&) = nullptr;
};

// What is wrong with a function or a tag is said in the log, and that is not there. A loot table, a predicate or an item modifier
// that is wrong is a registry that is, to vanilla: `broken` counts them, and whoever asked for a reload keeps what there was.
// `all`: null: no pack is on, and there is nothing to read. `version`: this library's (Library::version). `last`: the one it
// comes after, for what a client is told of the two (Library::parts); null: it is the first. On a thread that has a store for
// stacks (item::ThreadPatches). Null: all->may() is over - one of the packs is more than is read of any, or the server stops.
std::shared_ptr<const Library> read_library(const Resources* all, const Compilation& lines, u32 version, u32& broken,
                                            const Library* last = nullptr);

}  // namespace packs
}  // namespace server
