// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/fingerprint.hpp"

#include <cstdio>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "proto/gen/current.hpp"
#include "server/packs/kinds.hpp"

#include PROTO_GEN_WORLDGEN_FEATURES_HPP

namespace server::packs {

namespace {

// FNV-1a, 64 bits: nobody gains by two packs that have the same.
struct Hash {
    u64 is = 0xcbf29ce484222325ull;
    void add(std::string_view text) {
        for (const char c : text) is = (is ^ static_cast<u8>(c)) * 0x100000001b3ull;
        is = (is ^ 0xff) * 0x100000001b3ull;  // (where one ends: no text has that byte)
    }
};

using Named = std::pair<std::string_view, std::string_view>;  // a registry, and a tag of it

}  // namespace

// The tags that vanilla's generation asks by itself, beside those that its files name: every field of BlockTags, FluidTags,
// BiomeTags and FeatureTags that a class of net.minecraft.world.level.{levelgen,biome} reads, ChunkGenerator and WorldGenRegion
// (26.3). (Whether a plant can stay where it is put is asked of its block, which goes by a tag of its own as often as not: those
// are not here.)
constexpr Named kAsked[] = {{"minecraft:block", "minecraft:air"},
                            {"minecraft:block", "minecraft:base_stone_overworld"},
                            {"minecraft:block", "minecraft:beneath_bamboo_podzol_replaceable"},
                            {"minecraft:block", "minecraft:blocks_motion_in_heightmap"},
                            {"minecraft:block", "minecraft:blocks_motion_in_heightmap_no_leaves"},
                            {"minecraft:block", "minecraft:features_cannot_replace"},
                            {"minecraft:block", "minecraft:ice"},
                            {"minecraft:block", "minecraft:leaves"},
                            {"minecraft:block", "minecraft:logs"},
                            {"minecraft:block", "minecraft:replaceable_by_mushrooms"},
                            {"minecraft:block", "minecraft:replaceable_by_trees"},
                            {"minecraft:block", "minecraft:slabs"},
                            {"minecraft:block", "minecraft:stairs"},
                            {"minecraft:block", "minecraft:supports_chorus_plant"},
                            {"minecraft:block", "minecraft:uncarvable"},
                            {"minecraft:block", "minecraft:walls"},
                            {"minecraft:fluid", "minecraft:lava"},
                            {"minecraft:fluid", "minecraft:water"},
                            {"minecraft:worldgen/biome", "minecraft:mineshaft_blocking"},
                            {"minecraft:worldgen/biome", "minecraft:required_ocean_monument_surrounding"},
                            {"minecraft:worldgen/feature", "minecraft:can_spawn_from_bone_meal"}};
std::span<const std::pair<std::string_view, std::string_view>> tags_of_generation() { return kAsked; }

// What packs say of it into the hash; whether there is anything of theirs.
static bool add_files(const Reading& r, Hash& hash) {
    constexpr std::string_view kTags = "tags/worldgen";
    bool any = false;
    std::string bytes, why;
    // Which tags count is said by the jar's files, whether or not their kind is read here yet, and by the list above; of those
    // whose members are not the jar's.
    const proto::Tags &own = proto::Tags::of_the_jar(), &now = r.tags();
    std::set<Named> counted;
    const auto tag = [&](std::string_view registry, std::string_view name) {
        const proto::Tags::Tag *const was = own.find(registry, name), *const its = now.find(registry, name);
        if ((was != nullptr) == (its != nullptr) && (!was || was->members == its->members)) return;
        if (!counted.emplace(registry, name).second) return;
        any = true;
        hash.add(registry), hash.add(name);
        if (!its) return hash.add("gone");
        const Numbers::Of& names = r.numbers.of(registry.substr(std::string_view("minecraft:").size()));
        for (const u32 member : its->members) hash.add(names.name(member));
    };
    for (const auto& [registry, name] : kAsked) tag(registry, name);
    // ...and those by which the code of features was made (FeatureRows::go_by_tags): a block's own, some of them.
    for (const proto::gen::worldgen::feature::TagSet& set : proto::gen::worldgen::feature::kTagSets)
        for (const std::string_view name : {set.with[0], set.with[1], set.without})
            if (!name.empty())
                tag(name.starts_with('#') ? "minecraft:fluid" : "minecraft:block", name.substr(name.starts_with('#')));
    std::vector<std::string> registries;
    for (const std::string_view registry : Numbers::registries()) registries.push_back("minecraft:" + std::string(registry));
    for (const Kind& kind : kinds()) {
        if (!kind.refuses || kind.folder == "worldgen/world_preset" || kind.folder == "worldgen/flat_level_generator_preset")
            continue;  // (those are what a world may be made of: one that is made has its own)
        // (Not a dimension type's: which timelines run in one, and what burns there for ever, moves no block that is generated.)
        if (kind.folder.starts_with("worldgen/"))
            for (const std::string_view name : r.changed_tags_of(kind.folder))
                for (const std::string& registry : registries) tag(registry, name);
        if (!kind.read() || !r.files.touched(kind.folder)) continue;
        any = true;
        hash.add(kind.folder);
        r.files.each(kind.folder, kind.ending, [&](const std::string& id, std::span<const Resources::Resource> stack) {
            hash.add(id);
            // (Nor what the world itself was made with, which stays what it is, whatever the packs are: only that it counts.)
            if (r.files.own(stack.back()) || !r.files.pack_of(stack.back()).texts.empty()) return;
            if (r.files.read(stack.back(), bytes, why)) hash.add(bytes);
        });
    }
    // (What the packs' own files name by a tag of theirs is one of these.)
    if (any)
        r.files.each_file([&](std::string_view space, std::string_view path, std::span<const Resources::Resource> stack) {
            if (!path.starts_with(kTags)) return;
            for (const Resources::Resource& file : stack) {
                if (r.files.own(file) || !r.files.read(file, bytes, why)) continue;
                hash.add(space), hash.add(path), hash.add(bytes);
            }
        });
    return any;
}

std::string fingerprint(const Reading* of, std::string_view more) {
    Hash hash;
    const bool any = of && add_files(*of, hash);
    if (!more.empty()) hash.add(more);
    if (!any && more.empty()) return {};
    char text[17];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(hash.is));
    return text;
}

}  // namespace server::packs
