// SPDX-License-Identifier: GPL-3.0-or-later
// What is read out of the packs that are on with the start and with every `/reload`, into one Library
// (ReloadableServerResources.loadResources) - docs/conventions/data-packs.md, "What is read".
//
// Which files there are, and which of them counts, is Resources' to say (server/packs/resources.hpp); who reads which kind, and
// in what order, the table of kinds (server/packs/kinds.hpp).
//
// Long: a big pack is thousands of files, each opened, unpacked and read line by line. It is a worker's to do, or whoever's opens
// the world - never a tick's.
#pragma once

#include <memory>

#include "base/types.hpp"
#include "server/packs/library.hpp"
#include "server/packs/reading.hpp"
#include "server/packs/resources.hpp"

namespace server::packs {

// What is wrong with a function or a tag is said in the log, and that is not there. What is wrong of a registry - a loot table, a
// predicate - is a registry that is, to vanilla: `broken` counts it, and whoever asked for a reload keeps what there was. `all`:
// null: no pack is on, and there is nothing to read. `version`: this library's (Library::version). `last`: the one it comes
// after, for what a client is told of the two (Library::parts); null: it is the first, and `tags` are those that the server
// starts with (Once::tags). On a thread that has a store for stacks (item::ThreadPatches). Null: all->may() is over - one of the
// packs is more than is read of any, or the server stops.
std::shared_ptr<const Library> read_library(const Resources* all, const Compilation& lines, u32 version, u32& broken,
                                            const Library* last = nullptr, std::shared_ptr<const proto::Tags> tags = nullptr);

}  // namespace server::packs
