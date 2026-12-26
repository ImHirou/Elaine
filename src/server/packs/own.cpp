// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/own.hpp"

#include <algorithm>
#include <span>

#include "base/types.hpp"
#include "server/items/loot.hpp"
#include "world/block.hpp"

namespace server::packs {

namespace {

// data/minecraft/<registry>/ of the jar, 26.3 (mcgen.py find; sorted). The loot tables are known by what they are of: a block, an
// entity, and those that have a row (gen::loot).
constexpr std::string_view kPredicates[] = {"block/fast_cooking", "tool/can_shear", "tool/can_silk_touch"};
constexpr std::string_view kIntProviders[] = {
    "brewing/uses_default",
    "compostable/always_add_one",
    "compostable/low",
    "compostable/low_medium",
    "compostable/medium",
    "compostable/medium_high",
    "cooking/fast_burn_time_reduction_factor",
    "cooking/normal_burn_time_reduction_factor",
    "cooking/time_bamboo",
    "cooking/time_blaze_rod",
    "cooking/time_boats",
    "cooking/time_coal",
    "cooking/time_coal_block",
    "cooking/time_dried_kelp_block",
    "cooking/time_dry_plants",
    "cooking/time_hanging_signs",
    "cooking/time_lava_bucket",
    "cooking/time_roots",
    "cooking/time_wood_blocks",
    "cooking/time_wood_items_extra_small",
    "cooking/time_wood_items_large",
    "cooking/time_wood_items_small",
    "cooking/time_wood_slabs",
    "cooking/time_wool",
    "cooking/time_wool_carpets",
    "cooking/time_wool_slabs",
};
constexpr std::string_view kFloatProviders[] = {
    "brewing/speed_default",
    "cooking/fast_speed_multiplier",
    "cooking/normal_speed_multiplier",
    "cooking/speed_default",
};
static_assert(std::ranges::is_sorted(kPredicates) && std::ranges::is_sorted(kIntProviders) &&
              std::ranges::is_sorted(kFloatProviders));

constexpr std::string_view kSpace = "minecraft:";

std::span<const std::string_view> named(std::string_view registry) {
    if (registry == "predicate") return kPredicates;
    if (registry == "context_int_provider") return kIntProviders;
    if (registry == "context_float_provider") return kFloatProviders;
    return {};
}

bool is_table(std::string_view id, std::string_view path) {
    const auto of = [&](std::string_view folder, u32 (*find)(std::string_view)) {
        return path.starts_with(folder) && find(std::string(kSpace) + std::string(path.substr(folder.size()))) != world::kNoId;
    };
    return of("blocks/", &world::find_block) || of("entities/", &world::find_entity_type) || loot::named_table(id) != 0;
}

}  // namespace

bool jar_has(std::string_view registry, std::string_view id) {
    if (!id.starts_with(kSpace)) return false;
    const std::string_view path = id.substr(kSpace.size());
    if (registry == "loot_table") return is_table(id, path);
    return std::ranges::binary_search(named(registry), path);
}

void each_of_jar(std::string_view registry, const std::function<void(std::string)>& fn) {
    const auto of = [&](std::string_view folder, std::string_view name) {
        fn(std::string(kSpace) + std::string(folder) + std::string(name));
    };
    if (registry == "loot_table") {
        for (u32 b = 0; world::block_name(b) != "?"; ++b) of("blocks/", world::block_name(b).substr(kSpace.size()));
        for (u32 t = 0; world::entity_type_name(t) != "?"; ++t) of("entities/", world::entity_type_name(t).substr(kSpace.size()));
        for (u32 i = 0; !loot::chest_table_name(i).empty(); ++i) fn(std::string(loot::chest_table_name(i)));
        for (u32 i = 0; !loot::equipment_table_name(i).empty(); ++i) fn(std::string(loot::equipment_table_name(i)));
    }
    for (const std::string_view path : named(registry)) of("", path);
}

}  // namespace server::packs
