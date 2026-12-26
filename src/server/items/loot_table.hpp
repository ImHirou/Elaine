// SPDX-License-Identifier: GPL-3.0-or-later
// Loot tables, conditions and modifiers that are read while the server runs: out of a data pack, or out of what somebody
// types. (The jar's own tables are rows a generator made, which server/items/loot.cpp runs.)
#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "nbt/nbt.hpp"
#include "server/items/item_modifier.hpp"

namespace server {

struct LootTable {};  // pools, entries, functions

// A table and a condition as their codecs read them (LootTable.DIRECT_CODEC, LootItemCondition.DIRECT_CODEC). False, with `why`
// in words of our own, for what is wrong.
bool read_loot_table(nbt::Tag tag, LootTable& out, std::string& why);
bool read_loot_condition(nbt::Tag tag, LootCondition& out, std::string& why);

}  // namespace server
