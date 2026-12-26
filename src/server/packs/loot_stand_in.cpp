// SPDX-License-Identifier: GPL-3.0-or-later
// Stands in for the reader of loot tables and conditions (server/items/loot_table.hpp) until there is one: this file goes when
// it comes, and nothing else changes. A file whose root could be one is taken, whatever is in it - it makes nothing and nobody
// asks it -, so that what lies over what, and what is wrong with a file that is no JSON, is as it will be.
#include "server/items/loot_table.hpp"

namespace server {

bool read_loot_table(nbt::Tag tag, LootTable&, std::string& why) {
    if (tag.type == nbt::kCompound) return true;
    why = "a loot table is an object";
    return false;
}

bool read_loot_condition(nbt::Tag tag, LootCondition&, std::string& why) {
    if (tag.type == nbt::kCompound || tag.type == nbt::kList) return true;  // (a list: all of them - DIRECT_CODEC)
    why = "a condition is an object, or a list of them";
    return false;
}

}  // namespace server
