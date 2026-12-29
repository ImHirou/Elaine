// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/kinds.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <vector>

#include "base/log.hpp"
#include "server/packs/numbers.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/carvers.hpp"
#include "server/packs/read/feature_rows.hpp"
#include "server/packs/read/generation.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/sounds.hpp"
#include "server/packs/read/spawns.hpp"
#include "server/packs/read/template_rows.hpp"
#include "server/packs/read/world_rows.hpp"
#include "server/packs/resources.hpp"

namespace server::packs {

namespace {

constexpr std::string_view kJson = ".json";
constexpr u64 kLookSteps = 50;  // of an Allowance: a file's folder looked up and counted
using ReadOnce = void (*)(const Reading&, Once&);
constexpr Kind once(std::string_view folder, ReadOnce reader = nullptr) { return {folder, kJson, When::kOnce, nullptr, reader}; }
constexpr Kind of_the_world(std::string_view folder, ReadOnce reader = nullptr) {
    return {folder, kJson, When::kOnce, nullptr, reader, true};
}

// The registries first, the functions last: a line of one may name what stands in a registry (ReloadableServerResources).
constexpr Kind kKinds[] = {
    // ReloadableServerRegistries (RELOADABLE_REGISTRIES), the templates, ReloadableServerResources
    {"loot_table", kJson, When::kReload, &read_loot},
    {"predicate", kJson, When::kReload, &read_loot},
    {"context_float_provider", kJson, When::kReload, &read_loot},
    {"context_int_provider", kJson, When::kReload, &read_loot},
    {"item_modifier", kJson, When::kReload, &read_loot},
    {"slot_source", kJson, When::kReload, &read_loot},
    {"advancement", kJson, When::kReload, &read_advancements},
    {"recipe", kJson, When::kReload, &read_recipes},
    {"structure", ".nbt", When::kReload, &read_templates},  // (listed: each is read when it is first asked for)
    {"function", ".mcfunction", When::kReload, &read_functions},
    // RegistryDataLoader.WORLD_REGISTRIES, in its order
    of_the_world("dimension_type", &read_environment),
    once("chat_type", &read_chat_types),
    of_the_world("worldgen/carver", &read_carvers),
    of_the_world("worldgen/feature", &read_placed_features),
    of_the_world("worldgen/placed_feature", &read_placed_features),
    of_the_world("worldgen/biome", &read_biomes),  // (vanilla's second; here behind what it names: read/world.hpp)
    of_the_world("worldgen/structure", &read_structures),
    of_the_world("worldgen/structure_set", &read_structures),
    of_the_world("worldgen/processor_list", &read_structures),
    of_the_world("worldgen/template_pool", &read_structures),
    of_the_world("worldgen/noise_settings", &read_generation),
    of_the_world("worldgen/noise", &read_generation),
    of_the_world("worldgen/density_function", &read_generation),
    of_the_world("worldgen/material_rule", &read_generation),
    of_the_world("worldgen/material_condition", &read_generation),
    of_the_world("worldgen/world_preset", &read_world_presets),
    of_the_world("worldgen/flat_level_generator_preset", &read_world_presets),
    once("trim_pattern", &read_looks),
    once("trim_material", &read_looks),
    once("trial_spawner", &read_trial_spawners),
    once("wolf_variant", &read_variants),
    once("wolf_sound_variant", &read_voices),
    once("pig_variant", &read_variants),
    once("pig_sound_variant", &read_voices),
    once("frog_variant", &read_variants),
    once("cat_variant", &read_variants),
    once("cat_sound_variant", &read_voices),
    once("cow_variant", &read_variants),
    once("cow_sound_variant", &read_voices),
    once("sulfur_cube_archetype", &read_archetypes),
    once("chicken_variant", &read_variants),
    once("chicken_sound_variant", &read_voices),
    once("zombie_nautilus_variant", &read_variants),
    once("painting_variant", &read_paintings),
    once("damage_type", &read_damage_types),
    of_the_world("worldgen/multi_noise_biome_source_parameter_list", &read_generation),
    once("banner_pattern", &read_looks),
    once("enchantment", &read_enchantments),
    once("enchantment_provider", &read_enchantment_providers),
    once("jukebox_song", &read_songs),
    once("instrument", &read_instruments),
    once("test_environment", &read_tests),
    once("test_instance", &read_tests),
    once("dialog", &read_dialogs),
    once("world_clock", &read_environment),
    once("timeline", &read_environment),
    once("villager_trade", &read_trades),
    once("trade_set", &read_trades),
    once("decorated_pot_pattern", &read_looks),
    once("block_transformer", &read_transformers),
    of_the_world("worldgen/block_state_provider", &read_state_providers),
    once("block_sound_set", &read_block_sounds),
    once("dispense_behavior", &read_dispense),
    // ...DIMENSION_REGISTRIES
    of_the_world("dimension", &read_dimensions),
};
// Tags are of a registry, and there are of no others: a folder `tags/blocks/`, as it was called once, is nothing. Read are those
// of functions, those of every registry of whose entries this server has the names (tags.hpp), and those of what a `/reload`
// reads anew: loot tables and what they are made of, recipes, advancements (named_tags.hpp; no client is told of them).
constexpr std::string_view kTags = "tags/";
bool of_tags(std::string_view registry) { return registry == "function" || Numbers::has(registry) || kind_named(registry); }

}  // namespace

std::span<const Kind> kinds() { return kKinds; }

bool kind_of(std::string_view path, std::string* folder, When* when, bool* read) {
    const auto is = [&](std::string_view of, When moment, bool is_read) {
        if (folder) *folder = of;
        if (when) *when = moment;
        if (read) *read = is_read;
        return true;
    };
    if (path.starts_with(kTags)) {
        // (A registry's folder is one word, or two of them behind "worldgen".)
        usize end = path.find('/', kTags.size());
        if (path.starts_with("tags/worldgen/")) end = path.find('/', 14);
        if (end == std::string_view::npos || !path.ends_with(kJson)) return false;
        const std::string_view of = path.substr(0, end);
        return of_tags(of.substr(kTags.size())) && is(of, When::kReload, true);
    }
    for (const Kind& k : kKinds)
        if (path.size() > k.folder.size() + k.ending.size() && path[k.folder.size()] == '/' && path.starts_with(k.folder) &&
            path.ends_with(k.ending))
            return is(k.folder, k.when, k.read());
    return false;
}

const Kind* kind_named(std::string_view folder) {
    const auto at = std::ranges::find(kKinds, folder, &Kind::folder);
    return at != std::end(kKinds) ? at : nullptr;
}

bool lies_there_at_the_start(std::string_view folder) {
    if (folder.starts_with(kTags)) return of_tags(folder.substr(kTags.size()));
    const Kind* const k = kind_named(folder);
    return k && k->read();
}
bool lies_there_at_a_reload(std::string_view folder) {
    return lies_there_at_the_start(folder) && (folder.starts_with(kTags) || kind_named(folder)->when == When::kReload);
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

namespace {

// (The kinds a reader has stand in the table one behind the other, or not: it is called with the first.)
template <class Fn, class Out>
void call(Fn Kind::* which, const Reading& r, Out& out) {
    const proto::ThreadTags of_these_packs(r.changed_tags);  // (a predicate, a component, a line ask the thread's)
    for (const Kind* k = kKinds; k != std::end(kKinds); ++k)
        if (k->*which && std::none_of(kKinds, k, [&](const Kind& ahead) { return ahead.*which == k->*which; }) &&
            !r.files.may().over())
            (k->*which)(r, out);
}

}  // namespace

void read_kinds(const Reading& r, Library& out) { call(&Kind::reload, r, out); }
void read_kinds(const Reading& r, Once& out) {
    call(&Kind::once, r, out);
    if (!r.files.may().over()) lay_spawns(r, out);
    if (out.sounds) out.sounds->put(out.rows);
    if (out.features) out.features->put(out.rows), out.features.reset();
    if (out.carvers) out.carvers->put(out.rows), out.carvers.reset();
    if (out.world) out.world->done(), out.world.reset();
    if (out.generators) out.generators->put(out.rows), out.generators.reset();  // (it reads by `r`, which ends here)
    if (out.spawns) out.spawns->put(out.rows);
    if (!r.files.may().over()) template_rows_of(r, out).put(out);
}

}  // namespace server::packs
