// SPDX-License-Identifier: GPL-3.0-or-later
// TreeFeature and FallenTreeFeature as a file has them (net.minecraft.world.level.levelgen.feature and its trunkplacers,
// foliageplacers, featuresize, rootplacers, treedecorators, 26.3): each class's codec to its row, as tools/mcgen/gen_trees.py
// makes the jar's. What a class does with it is src/worldgen/tree.cpp.
#include <yyjson.h>

#include <algorithm>
#include <array>
#include <iterator>

#include "server/packs/read/features.hpp"
#include "world/block.hpp"

namespace server::packs {

namespace {

namespace blk = proto::gen::block;

constexpr std::string_view kDirections[] = {"down", "up", "north", "south", "west", "east"};  // Direction.CODEC, by ordinal

template <class Enum>
struct Kind {
    std::string_view name;
    Enum type;
};
// The `type` of a record, of a registry of so many. False, and it is said: it is none.
template <class Enum, usize N>
bool kind_of(Record& its, const Kind<Enum> (&all)[N], std::string_view registry, Enum& out) {
    const std::string type = its.id("type");
    const auto* const at = std::ranges::find(all, type, &Kind<Enum>::name);
    if (its.good() && at == std::end(all))
        its.no("Unknown registry key in minecraft:worldgen/" + std::string(registry) + ": " + type);
    if (its.good()) out = at->type;
    return its.good();
}

u16 with(u32 state, std::string_view property, u32 value) {
    return world::with_property(static_cast<world::BlockState>(state), property, value);
}

}  // namespace

// TrunkPlacer.CODEC
u16 FeatureRows::Features::trunk(Record& its) {
    using Type = ft::TrunkType;
    static constexpr Kind<Type> kKinds[] = {{"minecraft:straight_trunk_placer", Type::kStraight},
                                            {"minecraft:forking_trunk_placer", Type::kForking},
                                            {"minecraft:giant_trunk_placer", Type::kGiant},
                                            {"minecraft:mega_jungle_trunk_placer", Type::kMegaJungle},
                                            {"minecraft:dark_oak_trunk_placer", Type::kDarkOak},
                                            {"minecraft:fancy_trunk_placer", Type::kFancy},
                                            {"minecraft:bending_trunk_placer", Type::kBending},
                                            {"minecraft:upwards_branching_trunk_placer", Type::kUpwardsBranching},
                                            {"minecraft:cherry_trunk_placer", Type::kCherry},
                                            {"minecraft:poplar_trunk_placer", Type::kPoplar}};
    ft::Trunk out{};
    if (!kind_of(its, kKinds, "trunk_placer_type", out.type)) return 0;
    out.base_height = its.whole("base_height", 0, 32);
    out.height_rand_a = its.whole("height_rand_a", 0, 24), out.height_rand_b = its.whole("height_rand_b", 0, 24);
    switch (out.type) {
        case Type::kStraight:
            if (its.has("trunk_width")) out.a = rows.ints(its, "trunk_width", 1), out.b = 1;
            break;
        case Type::kBending:
            out.a = its.whole_or("min_height_for_leaves", 1, 1), out.b = rows.ints(its, "bend_length", 1, 64);
            break;
        case Type::kUpwardsBranching:
            out.a = rows.ints(its, "extra_branch_steps", 1), out.b = rows.ints(its, "extra_branch_length", 0);
            out.f = its.number("place_branch_per_log_probability", 0.0f, 1.0f), out.set = rows.blocks(its, "can_grow_through");
            break;
        case Type::kCherry: {
            out.a = rows.ints(its, "branch_count", 1, 3), out.b = rows.ints(its, "branch_horizontal_length", 2, 16);
            // UniformInt.MAP_CODEC: the two bounds, with no type beside them.
            i32 low = 0, high = 1;
            its.within("branch_start_offset_from_top", [&](Record& of) {
                low = of.whole("min_inclusive", -16, 0), high = of.whole("max_inclusive", -16, 0);
                if (of.good() && high < low) of.no("Max must be at least min");
                if (of.good() && high - low < 1)
                    of.no("Need at least 2 blocks variation for the branch starts to fit both branches");
            });
            // (branchStartOffsetFromTop, and the second branch's: the same range one shorter at its top.)
            if (its.good()) out.c = rows.uniform(its, low, high), out.d = rows.uniform(its, low, high - 1);
            out.e = rows.ints(its, "branch_end_offset_from_top", -16, 16);
            break;
        }
        case Type::kPoplar:
            out.a = rows.ints(its, "trunk_height_above_branches", 0, 8), out.b = rows.ints(its, "branch_amount", 1, 4);
            break;
        default: break;
    }
    return rows.add(its, t.trunks, out, "trunks");
}

// FoliagePlacer.CODEC
u16 FeatureRows::Features::foliage(Record& its) {
    using Type = ft::FoliageType;
    static constexpr Kind<Type> kKinds[] = {
        {"minecraft:blob_foliage_placer", Type::kBlob},         {"minecraft:spruce_foliage_placer", Type::kSpruce},
        {"minecraft:pine_foliage_placer", Type::kPine},         {"minecraft:acacia_foliage_placer", Type::kAcacia},
        {"minecraft:bush_foliage_placer", Type::kBush},         {"minecraft:fancy_foliage_placer", Type::kFancy},
        {"minecraft:jungle_foliage_placer", Type::kMegaJungle}, {"minecraft:mega_pine_foliage_placer", Type::kMegaPine},
        {"minecraft:dark_oak_foliage_placer", Type::kDarkOak},  {"minecraft:random_spread_foliage_placer", Type::kRandomSpread},
        {"minecraft:cherry_foliage_placer", Type::kCherry},     {"minecraft:poplar_foliage_placer", Type::kPoplar}};
    ft::Foliage out{};
    if (!kind_of(its, kKinds, "foliage_placer_type", out.type)) return 0;
    out.radius = rows.ints(its, "radius", 0, 16), out.offset = rows.ints(its, "offset", 0, 16);
    const auto chance = [&](std::string_view key) { return its.number(key, 0.0f, 1.0f); };
    switch (out.type) {
        case Type::kBlob:
        case Type::kBush:
        case Type::kFancy:
        case Type::kMegaJungle: out.a = its.whole("height", 0, 16); break;
        case Type::kPine: out.a = rows.ints(its, "height", 0, 24); break;
        case Type::kSpruce: out.a = rows.ints(its, "trunk_height", 0, 24); break;
        case Type::kMegaPine: out.a = rows.ints(its, "crown_height", 0, 24); break;
        case Type::kRandomSpread:
            out.a = rows.ints(its, "foliage_height", 1, 512), out.b = its.whole("leaf_placement_attempts", 0, 256);
            break;
        case Type::kCherry:
            out.a = rows.ints(its, "height", 4, 16);
            out.f[0] = chance("wide_bottom_layer_hole_chance"), out.f[1] = chance("corner_hole_chance");
            out.f[2] = chance("hanging_leaves_chance"), out.f[3] = chance("hanging_leaves_extension_chance");
            break;
        case Type::kPoplar: out.a = rows.ints(its, "height", 5, 16), out.f[0] = chance("side_hole_chance"); break;
        case Type::kAcacia:
        case Type::kDarkOak: break;
    }
    return rows.add(its, t.foliages, out, "foliages");
}

// FeatureSize.CODEC
u16 FeatureRows::Features::size(Record& its) {
    static constexpr Kind<bool> kKinds[] = {{"minecraft:two_layers_feature_size", false},
                                            {"minecraft:three_layers_feature_size", true}};
    ft::TreeSize out{};
    if (!kind_of(its, kKinds, "feature_size_type", out.three)) return 0;
    out.limit = its.whole_or("limit", 1, 0, out.three ? 80 : 81);
    if (out.three)
        out.upper_limit = its.whole_or("upper_limit", 1, 0, 80), out.middle_size = its.whole_or("middle_size", 1, 0, 16);
    out.lower_size = its.whole_or("lower_size", 0, 0, 16), out.upper_size = its.whole_or("upper_size", 1, 0, 16);
    out.min_clipped_height = its.has("min_clipped_height") ? its.whole("min_clipped_height", 0, 80) : -1;
    return rows.add(its, t.tree_sizes, out, "sizes of trees");
}

// RootPlacer.CODEC: MangroveRootPlacer is the one there is.
u16 FeatureRows::Features::roots(Record& its) {
    static constexpr Kind<u8> kKinds[] = {{"minecraft:mangrove_root_placer", 0}};
    ft::Roots out{};
    if (u8 one = 0; !kind_of(its, kKinds, "root_placer_type", one)) return 0;
    out.trunk_offset_y = rows.ints(its, "trunk_offset_y"), out.root_provider = rows.provider(its, "root_provider");
    its.within_if_there("above_root_placement", [&](Record& above) {
        out.has_above = true, out.above_provider = rows.provider(above, "above_root_provider");
        out.above_chance = above.number("above_root_placement_chance", 0.0f, 1.0f);
    });
    its.within("mangrove_root_placement", [&](Record& m) {
        out.can_grow_through = rows.blocks(m, "can_grow_through"), out.muddy_roots_in = rows.blocks(m, "muddy_roots_in");
        out.muddy_roots_provider = rows.provider(m, "muddy_roots_provider");
        out.max_root_width = m.whole("max_root_width", 1, 12), out.max_root_length = m.whole("max_root_length", 1, 64);
        out.random_skew_chance = m.number("random_skew_chance", 0.0f, 1.0f);
    });
    return rows.add(its, t.roots, out, "roots");
}

// TreeDecorator.CODEC
void FeatureRows::Features::decorator(Record& its, ft::TreeDecorator& out) {
    using Type = ft::TreeDecoratorType;
    static constexpr Kind<Type> kKinds[] = {{"minecraft:trunk_vine", Type::kTrunkVine},
                                            {"minecraft:leave_vine", Type::kLeaveVine},
                                            {"minecraft:pale_moss", Type::kPaleMoss},
                                            {"minecraft:creaking_heart", Type::kCreakingHeart},
                                            {"minecraft:cocoa", Type::kCocoa},
                                            {"minecraft:shelf_mushroom", Type::kShelfMushroom},
                                            {"minecraft:beehive", Type::kBeehive},
                                            {"minecraft:alter_ground", Type::kAlterGround},
                                            {"minecraft:attached_to_leaves", Type::kAttachedToLeaves},
                                            {"minecraft:place_on_ground", Type::kPlaceOnGround},
                                            {"minecraft:attached_to_logs", Type::kAttachedToLogs}};
    out = {};
    if (!kind_of(its, kKinds, "tree_decorator_type", out.type)) return;
    const auto chance = [&](std::string_view key) { return its.number(key, 0.0f, 1.0f); };
    const auto directions = [&] {
        // How many << 24, then each in three bits: eight of them at the most, though a file may name one as often as it likes.
        const std::vector<Record::Both> all = its.elements("directions");
        u32 packed = static_cast<u32>(all.size()) << 24;
        if (its.good() && all.empty()) its.no("List must have contents: directions");
        if (all.size() > 8) its.no("A decorator of more than eight directions is not read by this server");
        for (usize i = 0; its.good() && i < all.size(); ++i) {
            const std::string_view said = yyjson_is_str(all[i].json) ? text_of(all[i].json) : std::string_view();
            const auto* const at = std::ranges::find(kDirections, said);
            if (at == std::end(kDirections)) return its.no("Unknown element name: " + std::string(said) + " (directions)"), 0u;
            packed |= static_cast<u32>(at - kDirections) << 3 * i;
        }
        return packed;
    };
    switch (out.type) {
        // The block that the decorator's code names, as it places it (cocoa and the shelf with an age and a facing of their own).
        case Type::kBeehive:
            out.f[0] = chance("probability"), out.a = with(blk::kBeeNest, "facing", 1);  // (north, south, west, east)
            break;
        case Type::kCocoa: out.f[0] = chance("probability"), out.a = static_cast<i32>(blk::kCocoa); break;
        case Type::kLeaveVine: out.f[0] = chance("probability"), out.a = static_cast<i32>(blk::kVine); break;
        case Type::kShelfMushroom: out.f[0] = chance("probability"), out.a = static_cast<i32>(blk::kShelfMushroom); break;
        case Type::kCreakingHeart:
            // (creaking_heart_state: uprooted, dormant, awake; natural: true, false)
            out.f[0] = chance("probability"), out.a = with(with(blk::kCreakingHeart, "creaking_heart_state", 1), "natural", 0);
            break;
        case Type::kTrunkVine: out.a = static_cast<i32>(blk::kVine); break;
        case Type::kAlterGround: out.provider = rows.provider(its, "provider"); break;
        case Type::kAttachedToLeaves:
            out.f[0] = chance("probability"), out.provider = rows.provider(its, "block_provider");
            out.a = its.whole("exclusion_radius_xz", 0, 16), out.b = its.whole("exclusion_radius_y", 0, 16);
            out.c = its.whole("required_empty_blocks", 1, 16), out.d = directions();
            break;
        case Type::kAttachedToLogs:
            out.f[0] = chance("probability"), out.provider = rows.provider(its, "block_provider"), out.d = directions();
            break;
        case Type::kPlaceOnGround:
            out.provider = rows.provider(its, "block_state_provider"), out.a = its.whole_or("tries", 128, 1);
            out.b = its.whole_or("radius", 2, 0), out.c = its.whole_or("height", 1, 0);
            break;
        case Type::kPaleMoss: {
            out.f[0] = chance("leaves_probability"), out.f[1] = chance("trunk_probability"),
            out.f[2] = chance("ground_probability");
            // PaleMossDecorator looks the feature up as it places it - "registry.get(VegetationFeatures.PALE_MOSS_PATCH)" - and
            // does without where there is none.
            const u32 patch = rows.feature_named("minecraft:pale_moss_patch");
            if (rows.is_read_now("minecraft:pale_moss_patch"))
                return its.no("minecraft:pale_moss_patch is made of itself"), void();
            out.a = static_cast<i32>(patch == kNone ? t.nothing : patch), out.b = static_cast<i32>(blk::kPaleHangingMoss);
            if (patch != kNone) t.deepest = std::max(t.deepest, static_cast<u8>(t.depth_of_feature[patch] + 1));
            break;
        }
    }
}
std::pair<u16, u16> FeatureRows::Features::decorators(std::string_view key) {
    std::vector<ft::TreeDecorator> all;
    in.each(key, [&](Record& one) { decorator(one, all.emplace_back()); });
    if (!in.good() || all.empty()) return {u16{0}, u16{0}};
    return {static_cast<u16>(rows.run<ft::TreeDecorator>(in, t.tree_decorators, all, "decorators of trees")),
            static_cast<u16>(all.size())};
}

void FeatureRows::Features::tree(ft::Feature& f) {
    ft::Tree made{};
    made.trunk_provider = rows.provider(in, "trunk_provider");
    in.within("trunk_placer", [&](Record& its) { made.trunk = trunk(its); });
    made.foliage_provider = rows.provider(in, "foliage_provider");
    in.within("foliage_placer", [&](Record& its) { made.foliage = foliage(its); });
    in.within_if_there("root_placer", [&](Record& its) {
        const u16 row = roots(its);
        if (row == 0xFFFF) its.no("There are more roots than there is room for");
        made.roots = static_cast<u16>(row + 1);
    });
    in.within("minimum_size", [&](Record& its) { made.size = size(its); });
    std::tie(made.decorators, made.decorator_count) = decorators("decorators");
    // ("Codec.BOOL.fieldOf("ignore_vines").orElse(false)": whatever else stands there is false)
    yyjson_val* const vines = in.look("ignore_vines").json;
    made.ignore_vines = vines && yyjson_is_true(vines);
    made.below_trunk_provider = rows.provider(in, "below_trunk_provider");
    f.a = rows.add(in, t.trees, made, "trees");
}

void FeatureRows::Features::fallen_tree(ft::Feature& f) {
    ft::FallenTree made{};
    made.trunk_provider = rows.provider(in, "trunk_provider"), made.log_length = rows.ints(in, "log_length", 0, 16);
    std::tie(made.stump_decorators, made.stump_decorator_count) = decorators("stump_decorators");
    std::tie(made.log_decorators, made.log_decorator_count) = decorators("log_decorators");
    f.a = rows.add(in, t.fallen_trees, made, "trees");
}

}  // namespace server::packs
