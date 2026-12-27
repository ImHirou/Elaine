// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/kinds.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <vector>

#include "base/log.hpp"
#include "server/packs/resources.hpp"

namespace server::packs {

namespace {

constexpr std::string_view kJson = ".json";
constexpr u64 kLookSteps = 50;  // of an Allowance: a file's folder looked up and counted
constexpr Kind kKinds[] = {
    // ReloadableServerResources, ReloadableServerRegistries
    {"function", ".mcfunction", When::kReload, true},
    {"loot_table", kJson, When::kReload, true},
    {"predicate", kJson, When::kReload, true},
    {"item_modifier", kJson, When::kReload, true},
    {"context_float_provider", kJson, When::kReload, true},
    {"context_int_provider", kJson, When::kReload, true},
    {"slot_source", kJson, When::kReload, true},
    {"advancement", kJson, When::kReload, false},
    {"recipe", kJson, When::kReload, false},
    {"structure", ".nbt", When::kReload, true},  // (listed: each is read when it is first asked for)
    // RegistryDataLoader.WORLD_REGISTRIES, in its order
    {"dimension_type", kJson, When::kOnce, false},
    {"worldgen/biome", kJson, When::kOnce, false},
    {"chat_type", kJson, When::kOnce, false},
    {"worldgen/carver", kJson, When::kOnce, false},
    {"worldgen/feature", kJson, When::kOnce, false},
    {"worldgen/placed_feature", kJson, When::kOnce, false},
    {"worldgen/structure", kJson, When::kOnce, false},
    {"worldgen/structure_set", kJson, When::kOnce, false},
    {"worldgen/processor_list", kJson, When::kOnce, false},
    {"worldgen/template_pool", kJson, When::kOnce, false},
    {"worldgen/noise_settings", kJson, When::kOnce, false},
    {"worldgen/noise", kJson, When::kOnce, false},
    {"worldgen/density_function", kJson, When::kOnce, false},
    {"worldgen/material_rule", kJson, When::kOnce, false},
    {"worldgen/material_condition", kJson, When::kOnce, false},
    {"worldgen/world_preset", kJson, When::kOnce, false},
    {"worldgen/flat_level_generator_preset", kJson, When::kOnce, false},
    {"trim_pattern", kJson, When::kOnce, false},
    {"trim_material", kJson, When::kOnce, false},
    {"trial_spawner", kJson, When::kOnce, false},
    {"wolf_variant", kJson, When::kOnce, false},
    {"wolf_sound_variant", kJson, When::kOnce, false},
    {"pig_variant", kJson, When::kOnce, false},
    {"pig_sound_variant", kJson, When::kOnce, false},
    {"frog_variant", kJson, When::kOnce, false},
    {"cat_variant", kJson, When::kOnce, false},
    {"cat_sound_variant", kJson, When::kOnce, false},
    {"cow_variant", kJson, When::kOnce, false},
    {"cow_sound_variant", kJson, When::kOnce, false},
    {"sulfur_cube_archetype", kJson, When::kOnce, false},
    {"chicken_variant", kJson, When::kOnce, false},
    {"chicken_sound_variant", kJson, When::kOnce, false},
    {"zombie_nautilus_variant", kJson, When::kOnce, false},
    {"painting_variant", kJson, When::kOnce, false},
    {"damage_type", kJson, When::kOnce, false},
    {"worldgen/multi_noise_biome_source_parameter_list", kJson, When::kOnce, false},
    {"banner_pattern", kJson, When::kOnce, false},
    {"enchantment", kJson, When::kOnce, false},
    {"enchantment_provider", kJson, When::kOnce, false},
    {"jukebox_song", kJson, When::kOnce, false},
    {"instrument", kJson, When::kOnce, false},
    {"test_environment", kJson, When::kOnce, false},
    {"test_instance", kJson, When::kOnce, false},
    {"dialog", kJson, When::kOnce, false},
    {"world_clock", kJson, When::kOnce, false},
    {"timeline", kJson, When::kOnce, false},
    {"villager_trade", kJson, When::kOnce, false},
    {"trade_set", kJson, When::kOnce, false},
    {"decorated_pot_pattern", kJson, When::kOnce, false},
    {"block_transformer", kJson, When::kOnce, false},
    {"worldgen/block_state_provider", kJson, When::kOnce, false},
    // ...DIMENSION_REGISTRIES
    {"dimension", kJson, When::kOnce, false},
};
// Of the tags, those that are read here.
constexpr std::string_view kTagsRead[] = {"tags/function"};

}  // namespace

std::span<const Kind> kinds() { return kKinds; }

bool kind_of(std::string_view path, std::string* folder, When* when, bool* read) {
    const auto is = [&](std::string_view of, When moment, bool is_read) {
        if (folder) *folder = of;
        if (when) *when = moment;
        if (read) *read = is_read;
        return true;
    };
    if (path.starts_with("tags/")) {
        // (A registry's folder is one word, or two of them behind "worldgen".)
        usize end = path.find('/', 5);
        if (path.starts_with("tags/worldgen/")) end = path.find('/', 14);
        if (end == std::string_view::npos || !path.ends_with(kJson)) return false;
        const std::string_view of = path.substr(0, end);
        return is(of, When::kReload, std::find(std::begin(kTagsRead), std::end(kTagsRead), of) != std::end(kTagsRead));
    }
    for (const Kind& k : kKinds)
        if (path.size() > k.folder.size() + k.ending.size() && path[k.folder.size()] == '/' && path.starts_with(k.folder) &&
            path.ends_with(k.ending))
            return is(k.folder, k.when, k.read);
    return false;
}

void warn_of_unread(const Resources& all, When when) {
    std::vector<std::map<std::string, u32>> unread(all.packs().size());
    all.each_file([&](std::string_view, std::string_view path, std::span<const Resources::Resource> stack) {
        std::string folder;
        When moment{};
        bool read = false;
        if (all.own(stack.back()) && stack.size() == 1) return;
        if (!all.may().step(kLookSteps * stack.size())) return;
        if (!kind_of(path, &folder, &moment, &read) || read || moment != when) return;
        for (const Resources::Resource& r : stack)
            if (!all.own(r)) ++unread[r.pack][folder];
    });
    for (usize p = 0; p < unread.size(); ++p) {
        if (unread[p].empty()) continue;
        std::string list;
        for (const auto& [folder, count] : unread[p])
            list += (list.empty() ? "" : ", ") + std::to_string(count) + " of " + folder;
        LOG_WARN("The data pack %s holds what this server does not read yet: %s", all.packs()[p].id.c_str(), list.c_str());
    }
}

}  // namespace server::packs
