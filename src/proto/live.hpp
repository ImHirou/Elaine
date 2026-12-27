// SPDX-License-Identifier: GPL-3.0-or-later
// The generated tables that a data pack may change (docs/conventions/data-packs.md, "Four ways to keep a table";
// tools/mcgen/gen_live.py lists them). Each is declared in the header it belongs to, and defined in proto/live.cpp.
#pragma once

#include <span>
#include <string_view>

#include "base/types.hpp"
#include "proto/registries.hpp"

namespace proto::gen {

// One that goes by the number of an entry of a registry that packs add to: `ahead` rows, and behind them `each` for every entry
// there is. Whoever reads a kind that adds to that registry makes the rows of all of them: a table that is shorter would be read
// beyond its end.
struct ByEntry {
    std::string_view table;  // "damage::kTypes"
    const u32* rows;         // how many it has
    u32 registry, each, ahead;

    u32 needs() const { return ahead + each * reg::registries[registry].count; }
};
std::span<const ByEntry> tables_by_entry();

// Whether that lies in one of the tables that a thread reads which does not stand while a `/reload` changes tables: the hub's
// asks whose clock a dimension has, whether it has weather, and what a biome is called. They are made as the server starts, and
// for good.
bool read_by_the_hub(const void* at);

}  // namespace proto::gen
