// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/numbers.hpp"

#include <algorithm>
#include <iterator>
#include <optional>

#include "proto/gen/current.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/own.hpp"
#include "server/packs/resources.hpp"
#include "world/block.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_ATTRIBUTES_HPP
#include PROTO_GEN_BLOCK_DATA_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_POI_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server::packs {

namespace {

namespace gen = proto::gen;
namespace reg = proto::reg;
namespace sreg = proto::gen::static_registry;

// How many entries a registry may have in one run: whatever a table names is a u16, and what a mob is one of it keeps as a byte,
// in which nought is none (entity::Cold::variant, sound).
u32 most_here(const reg::Registry& r) {
    return r.key.ends_with("_variant") && r.key != "minecraft:painting_variant" ? 0xfe : reg::kMostNumbers;
}
// ...and how many a file may tell apart, all that there ever were: a biome of a chunk is a u16, a structure of its boxes a byte
// (world::StructureBox).
u32 most_in_a_file(const reg::Registry& r) { return r.key == "minecraft:worldgen/structure" ? 0xff : reg::kMostNumbers; }

// Whether a file of ours may hold a number of one: chunks (biomes, the boxes of structures), stacks (whatever a component is made
// of) and players. Who writes a number of another registry into a file enters it here first.
bool in_files(const reg::Registry& r) {
    static constexpr std::string_view kNot[] = {// what world generation is made of, and what is read by its name where it is kept
                                                "minecraft:worldgen/carver",
                                                "minecraft:worldgen/feature",
                                                "minecraft:worldgen/placed_feature",
                                                "minecraft:worldgen/structure_set",
                                                "minecraft:worldgen/processor_list",
                                                "minecraft:worldgen/template_pool",
                                                "minecraft:worldgen/noise_settings",
                                                "minecraft:worldgen/noise",
                                                "minecraft:worldgen/density_function",
                                                "minecraft:worldgen/material_rule",
                                                "minecraft:worldgen/material_condition",
                                                "minecraft:worldgen/world_preset",
                                                "minecraft:worldgen/flat_level_generator_preset",
                                                "minecraft:worldgen/multi_noise_biome_source_parameter_list",
                                                "minecraft:worldgen/block_state_provider",
                                                "minecraft:trial_spawner",
                                                "minecraft:enchantment_provider",
                                                "minecraft:test_environment",
                                                "minecraft:test_instance",
                                                "minecraft:villager_trade",
                                                "minecraft:trade_set",
                                                "minecraft:chat_type",
                                                "minecraft:world_clock",
                                                "minecraft:timeline",
                                                "minecraft:dimension_type"};
    return std::ranges::find(kNot, r.key) == std::end(kNot);
}

std::string_view folder_of(const reg::Registry& r) { return r.key.substr(std::string_view("minecraft:").size()); }

}  // namespace

bool takes_entries(std::string_view folder) {
    const Kind* const kind = kind_named(folder);
    return kind && kind->read();
}

bool make_numbers(const Resources* all, KeptNumbers& kept, bool (*takes)(std::string_view folder), base::LiveRows& out,
                  std::string& err) {
    if (!all && kept.of.empty()) return true;
    // (Of a registry that no client is told of the names are the jar's files' alone.)
    std::optional<OwnPack> lent;
    const OwnPack* const jar = all && all->jar() ? all->jar() : &lent.emplace();
    bool apart = false;
    for (u32 at = 0; at < reg::kRegistries; ++at) {
        reg::Registry& r = reg::registries[at];
        const std::string_view folder = folder_of(r);
        const Resources* const view = !takes || takes(folder) ? all : nullptr;
        // The jar's, in their order. (The dimensions are the world's own, which no file of the jar's says.)
        const u32 kind = jar->kind_of(folder);
        std::vector<std::string> of_the_jar;
        if (!r.names && kind != OwnPack::kNone)
            of_the_jar.assign(jar->kinds()[kind].names.begin(), jar->kinds()[kind].names.end());
        const std::span<const std::string> own_names = out.hold(std::move(of_the_jar));
        std::vector<std::string_view> names(own_names.begin(), own_names.end());
        if (r.names) names.assign(r.names, r.names + r.jar);
        // What there is: of the jar's a mark, of the packs' the names, in vanilla's order.
        enum State : u8 { kNot, kThere, kWrong };
        std::vector<State> jars(r.jar, !view || !view->jar() || kind == OwnPack::kNone ? kThere : kNot);
        std::vector<std::string> added;
        std::set<std::string, std::less<>> wrong;  // ...of those
        const auto there_is = [&](std::string id, State state) {
            if (const auto own = std::ranges::find(names, std::string_view(id)); own != names.end()) {
                jars[static_cast<usize>(own - names.begin())] = state;
                return;
            }
            if (state == kWrong) wrong.insert(id);
            added.push_back(std::move(id));
        };
        if (view)
            view->each_name(folder, ".json", [&](std::string id, std::span<const Resources::Resource> stack) {
                there_is(std::move(id), stack.empty() ? kWrong : kThere);
            });

        auto its = std::ranges::lower_bound(kept.of, r.key, {}, &KeptNumbers::Of::registry);
        const bool known = its != kept.of.end() && its->registry == r.key;
        if (known && its->jar != r.jar) {
            err = "the world gave numbers to what data packs added to " + std::string(r.key) + " when the jar had " +
                  std::to_string(its->jar) + " entries of it, and there are " + std::to_string(r.jar) +
                  " in this server's: it was saved by another version, and cannot be read";
            return false;
        }
        if (added.empty() && !known && (r.names || !view) && std::ranges::all_of(jars, [](State s) { return s == kThere; }))
            continue;  // (as it is)
        // Which numbers they have in a file; and in that order they are numbered here.
        std::vector<std::string> in_file = known ? its->names : std::vector<std::string>();
        std::unordered_map<std::string_view, u32> place;
        std::vector<std::string> fresh;
        for (u32 i = 0; i < in_file.size(); ++i) place.emplace(in_file[i], i);
        std::vector<u32> places;
        for (std::string& id : added) {
            const auto old = place.find(id);
            places.push_back(old != place.end() ? old->second : static_cast<u32>(in_file.size() + fresh.size()));
            if (old == place.end()) fresh.push_back(std::move(id));
        }
        for (std::string& id : fresh) in_file.push_back(std::move(id));
        std::sort(places.begin(), places.end());
        const bool in_a_file = in_files(r);
        if (const u32 most = most_here(r); r.jar + added.size() > most) {
            err = "the data packs add " + std::to_string(added.size()) + " entries to " + std::string(r.key) +
                  ": there are no more than " + std::to_string(most - r.jar) + " numbers";
            return false;
        }
        if (const u32 most = most_in_a_file(r); in_a_file && r.jar + in_file.size() > most) {
            err = "the data packs add " + std::to_string(added.size()) + " entries to " + std::string(r.key) + ", and " +
                  std::to_string(in_file.size() - added.size()) + " more were added before: the world's files can tell no more " +
                  "than " + std::to_string(most - r.jar) + " apart";
            return false;
        }
        if (in_a_file && !fresh.empty()) {
            if (!known) its = kept.of.insert(its, {std::string(r.key), r.jar, {}});
            its->jar = r.jar;
            its->names = in_file;
        }

        const std::span<const std::string> held = out.hold(std::move(in_file));
        std::vector<u64> absent((r.jar + places.size() + 63) / 64);
        bool some_absent = !wrong.empty();
        const auto is_absent = [&](u32 number) { absent[number >> 6] |= u64{1} << (number & 63); };
        reg::Registry made = r;
        for (u32 i = 0; i < r.jar; ++i) {
            if (jars[i] == kThere) continue;
            is_absent(i);
            some_absent = true;
            if (jars[i] == kWrong) continue;
            names[i] = {};
            made.sure = std::min(made.sure, i);
        }
        std::vector<u32> from(held.size(), reg::kGone);
        bool moved = !places.empty() && places.back() != places.size() - 1;
        for (u32 i = 0; i < held.size(); ++i)  // (what was a pack's once and is the jar's now, in a file of before)
            if (const auto own = std::ranges::find(names, std::string_view(held[i])); own != names.end())
                from[i] = static_cast<u32>(own - names.begin()), moved = true;
        for (u32 i = 0; i < places.size(); ++i) {
            from[places[i]] = r.jar + i;
            names.push_back(held[places[i]]);
            if (wrong.contains(names.back())) is_absent(r.jar + i);
        }
        if (some_absent) made.absent = out.hold(std::move(absent)).data();
        made.count = r.jar + static_cast<u32>(places.size());
        made.kept = r.jar + static_cast<u32>(in_a_file ? held.size() : places.size());
        // (As a rule they stand in a file as they do here: none is gone that another came behind.)
        if (in_a_file && moved) {
            for (u32& p : places) p += r.jar;
            made.from = out.hold(std::move(from)).data();
            made.to = out.hold(std::move(places)).data();
            apart = true;
        }
        if (made.sure == r.jar && !moved) made.sure = made.count;
        made.names = out.hold(std::move(names)).data();
        out.set(r, made);
    }
    if (apart) out.set(reg::apart, true);
    return true;
}

// ---------------------------------------------------------------------------- names

const Numbers::Of& Numbers::of(std::string_view registry) const {
    std::unique_ptr<const Of>& its = made_[std::string(registry)];
    if (its) return *its;
    auto made = std::make_unique<Of>();
    const auto each = [&](u32 count, auto&& name) {
        made->names_.reserve(count);
        for (u32 i = 0; i < count; ++i) made->names_.push_back(name(i));
    };
    const auto listed = [&](const auto& names) {
        each(static_cast<u32>(std::size(names)), [&](u32 i) { return std::string_view(names[i]); });
    };
    const reg::Registry* r = reg::registry_named(registry);
    // (Of one that no client is told of, and whose files this server does not take yet, the registry has no names: what the
    // program has of it is asked.)
    if (r && !r->names) r = nullptr;
    if (r) {
        each(static_cast<u32>(r->all().size()), [&](u32 i) { return r->names[i]; });
    } else if (registry == "block") {
        each(gen::state::kBlockCount, [](u32 i) { return world::block_name(i); });
    } else if (registry == "item") {
        each(gen::item::kCount, [](u32 i) { return world::item_name(i); });
    } else if (registry == "entity_type") {
        listed(gen::entity_type::kNames);
    } else if (registry == "fluid") {
        listed(gen::fluid::kNames);
    } else if (registry == "game_event") {
        listed(gen::game_event::kNames);
    } else if (registry == "point_of_interest_type") {
        listed(gen::poi::kNames);
    } else if (registry == "potion") {
        listed(sreg::kPotionNames);
    } else if (registry == "mob_effect") {
        listed(sreg::kMobEffectNames);
    } else if (registry == "sound_event") {
        listed(sreg::kSoundEventNames);
    } else if (registry == "particle_type") {
        listed(sreg::kParticleTypeNames);
    } else if (registry == "map_decoration_type") {
        listed(sreg::kMapDecorationTypeNames);
    } else if (registry == "villager_type") {
        listed(gen::villager_type::kNames);
    } else if (registry == "villager_profession") {
        listed(gen::villager_profession::kNames);
    } else if (registry == "block_entity_type") {
        listed(gen::block_entity_type::kNames);
    } else if (registry == "attribute") {
        each(gen::attribute::kCount, [](u32 i) { return std::string_view(gen::attribute::kInfo[i].name); });
    } else if (registry == "data_component_type") {
        listed(gen::component::kNames);
    } else if (registry == "worldgen/structure") {
        static const std::vector<std::string> kInFull = [] {
            std::vector<std::string> out;
            for (u32 i = 0; i < worldgen::structure_count(); ++i)
                out.push_back("minecraft:" + std::string(worldgen::structure_name(i)));
            return out;
        }();
        listed(kInFull);
    }
    for (u32 i = 0; i < made->names_.size(); ++i) {
        if (made->names_[i].empty()) continue;
        if (!r || reg::has(*r, i))
            made->by_name_.emplace(made->names_[i], i);
        else
            made->wrong_.insert(made->names_[i]);
    }
    its = std::move(made);
    return *its;
}

}  // namespace server::packs
