// SPDX-License-Identifier: GPL-3.0-or-later
// What a spawner of either kind makes, as its tag says it: SpawnData, its CustomSpawnRules, and the EquipmentTable a mob it
// makes is dressed from (26.3). Plain data, read from a tag and written into one as the codecs do it - no world in it: the
// spawner (server/blocks/spawners.cpp), the trial spawner and its configs (trial_config.hpp) and the unit tests
// (tests/unit/trial_test.cpp) share it.
#pragma once

#include <string>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "item/stack.hpp"
#include "nbt/nbt.hpp"

namespace server {

// EquipmentTable: a loot table, and how likely a slot it filled drops what is in it.
struct EquipmentTable {
    std::string loot_table;  // LootTable.KEY_CODEC: "minecraft:equipment/trial_chamber"
    u8 named = 0;            // the slots it says something of, a bit an EquipmentSlot ordinal
    float chance[item::equip::kCount] = {};
};

// SpawnData: an entity's tag (an id kept only if it reads as one), the light it may be made in, and what it wears.
struct SpawnData {
    std::vector<u8> entity = {0};  // a compound's payload: an empty one is its end alone
    u32 type = ~0u;                // EntityType.by: the type its "id" names; ~0: none, or one there is no such type of
    bool has_id = false;           // "getString("id").isPresent()" - of a type there is not as well
    bool custom = false;           // custom_spawn_rules
    i32 block_min = 0, block_max = 15, sky_min = 0, sky_max = 15;
    bool dressed = false;  // equipment
    EquipmentTable equipment;
};

// WeightedList's entries.
struct WeightedSpawn {
    SpawnData data;
    i32 weight = 1;
};

// SpawnData.CODEC. False: it makes none of it - no compound, no "entity". What else is wrong the codec complains of and goes
// on without (`whole`: false then): rules whose light is outside nought to fifteen are none, equipment without a table is
// none, a slot's chance that is no number is not there. (TagValueInput.read takes what is left; a field that is
// lenientOptionalFieldOf wants it whole.)
bool read_spawn_data(nbt::Tag t, SpawnData& out, bool* whole = nullptr);
// ...and as the entries of the compound that is open.
void write_spawn_data(const SpawnData& d, nbt::Writer& w);
// SpawnData's constructor: `entity` with its "id" as an identifier is written out, or without one that is none.
void set_spawned_entity(SpawnData& d, nbt::Tag entity);
// The entity it makes, as a document over `bytes` (which it reads in place: kept as long as it is).
bool parse_spawned_entity(const SpawnData& d, base::ByteBuf& bytes, nbt::Doc& doc);
// WeightedList.codec(SpawnData.CODEC): the entries that read. False: no list.
bool read_spawns(nbt::Tag list, std::vector<WeightedSpawn>& out);
void write_spawns(nbt::Writer& w, std::string_view name, const std::vector<WeightedSpawn>& spawns);

// WeightedList.getRandom, of anything with a `weight`: what to draw below - 0: nothing in it weighs anything, and no draw -
// and which entry a draw lands in.
template <typename T>
u32 total_weight(const std::vector<T>& list) {
    u32 total = 0;
    for (const T& e : list) total += static_cast<u32>(e.weight);
    return total;
}
template <typename T>
u32 at_weight(const std::vector<T>& list, u32 drawn) {
    u32 i = 0;
    for (; i + 1 < list.size() && drawn >= static_cast<u32>(list[i].weight); ++i) drawn -= static_cast<u32>(list[i].weight);
    return i;
}
// ...and of a list that is read (`total`: what is in it by now), whether one more of `weight` comes in: NON_NEGATIVE_INT - and
// a WeightedList of more than an int in all is one vanilla stops at ("Sum of weights must be <= 2147483647").
inline bool takes_weight(nbt::Tag weight, u64& total) {
    const i32 w = weight.numeric() ? weight.as_int() : -1;
    if (w < 0 || total + static_cast<u64>(w) > INT32_MAX) return false;
    total += static_cast<u64>(w);
    return true;
}

// LootTable.KEY_CODEC: the canonical name of an identifier, or "" for what is none.
std::string loot_table_key(nbt::Tag t);

}  // namespace server
