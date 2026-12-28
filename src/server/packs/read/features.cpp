// SPDX-License-Identifier: GPL-3.0-or-later
// Feature.DIRECT_CODEC (net.minecraft.world.level.levelgen.feature, 26.3): every type there is, each to its row, by the codec of
// its class - trees are in tree_features.cpp. What a type does with the row is src/worldgen/{feature,cave,...}.cpp.
//
// As tools/mcgen/gen_features.py makes the jar's; where that has a table of what a state may be, for the states that the jar's
// files name, a pack's row has none, and the code asks the block's own rule.
#include <yyjson.h>

#include <algorithm>
#include <iterator>

#include "server/packs/read/feature_tables.hpp"
#include "server/packs/read/features.hpp"
#include "server/packs/read/template_rows.hpp"
#include "world/block.hpp"
#include "worldgen/props.hpp"

namespace server::packs {

namespace {

namespace blk = proto::gen::block;
using Type = ft::FeatureType;
using Prop = ft::Prop;

constexpr std::string_view kDirections[] = {"down", "up", "north", "south", "west", "east"};  // Direction.CODEC, by ordinal

}  // namespace

double real_in(Record& in, std::string_view key, double least, double most) {
    const double v = in.real(key);
    if (in.good() && !(v >= least && v <= most))
        in.no("Value " + std::to_string(v) + " outside of range [" + std::to_string(least) + ":" + std::to_string(most) +
              "]: " + std::string(key));
    return v;
}
double real_in_or(Record& in, std::string_view key, double otherwise, double least, double most) {
    return in.has(key) ? real_in(in, key, least, most) : otherwise;
}

bool FeatureRows::feature_row(Record& in, ft::Feature& out) {
    struct Kind {
        std::string_view name;
        Type type;
    };
    static constexpr Kind kKinds[] = {{"minecraft:bamboo", Type::kBamboo},
                                      {"minecraft:block_blob", Type::kBlockBlob},
                                      {"minecraft:block_column", Type::kBlockColumn},
                                      {"minecraft:block_pile", Type::kBlockPile},
                                      {"minecraft:blue_ice", Type::kBlueIce},
                                      {"minecraft:bonus_chest", Type::kBonusChest},
                                      {"minecraft:chorus_plant", Type::kChorusPlant},
                                      {"minecraft:coral_claw", Type::kCoralClaw},
                                      {"minecraft:coral_tree", Type::kCoralTree},
                                      {"minecraft:crevasse", Type::kCrevasse},
                                      {"minecraft:delta_feature", Type::kDelta},
                                      {"minecraft:disk", Type::kDisk},
                                      {"minecraft:end_gateway", Type::kEndGateway},
                                      {"minecraft:end_island", Type::kEndIsland},
                                      {"minecraft:end_platform", Type::kEndPlatform},
                                      {"minecraft:end_podium", Type::kEndPodium},
                                      {"minecraft:end_spike", Type::kEndSpike},
                                      {"minecraft:fallen_tree", Type::kFallenTree},
                                      {"minecraft:fill_layer", Type::kFillLayer},
                                      {"minecraft:fossil", Type::kFossil},
                                      {"minecraft:freeze_top_layer", Type::kFreezeTopLayer},
                                      {"minecraft:geode", Type::kGeode},
                                      {"minecraft:huge_brown_mushroom", Type::kHugeBrownMushroom},
                                      {"minecraft:huge_fungus", Type::kHugeFungus},
                                      {"minecraft:huge_red_mushroom", Type::kHugeRedMushroom},
                                      {"minecraft:iceberg", Type::kIceberg},
                                      {"minecraft:lake", Type::kLake},
                                      {"minecraft:large_speleothem", Type::kLargeSpeleothem},
                                      {"minecraft:monster_room", Type::kMonsterRoom},
                                      {"minecraft:multiface_growth", Type::kMultifaceGrowth},
                                      {"minecraft:netherrack_replace_blobs", Type::kReplaceBlobs},
                                      {"minecraft:no_op", Type::kNoOp},
                                      {"minecraft:ore", Type::kOre},
                                      {"minecraft:overlay", Type::kOverlay},
                                      {"minecraft:projected_random_patchy_square", Type::kPatchySquare},
                                      {"minecraft:random_boolean_selector", Type::kRandomBooleanSelector},
                                      {"minecraft:random_neighbor_spread", Type::kNeighborSpread},
                                      {"minecraft:random_selector", Type::kRandomSelector},
                                      {"minecraft:replace_single_block", Type::kReplaceBlock},
                                      {"minecraft:root_system", Type::kRootSystem},
                                      {"minecraft:scattered_ore", Type::kScatteredOre},
                                      {"minecraft:sculk_patch", Type::kSculkPatch},
                                      {"minecraft:sequence", Type::kSequence},
                                      {"minecraft:simple_block", Type::kSimpleBlock},
                                      {"minecraft:simple_random_selector", Type::kSimpleRandomSelector},
                                      {"minecraft:single_block_pillar", Type::kPillar},
                                      {"minecraft:speleothem", Type::kSpeleothem},
                                      {"minecraft:speleothem_cluster", Type::kSpeleothemCluster},
                                      {"minecraft:spike", Type::kSpike},
                                      {"minecraft:spring_feature", Type::kSpring},
                                      {"minecraft:stepped_column_cluster", Type::kColumnCluster},
                                      {"minecraft:template", Type::kTemplate},
                                      {"minecraft:tree", Type::kTree},
                                      {"minecraft:underwater_magma", Type::kUnderwaterMagma},
                                      {"minecraft:vegetation_patch", Type::kVegetationPatch},
                                      {"minecraft:vines", Type::kVines},
                                      {"minecraft:void_start_platform", Type::kVoidStartPlatform},
                                      {"minecraft:waterlogged_vegetation_patch", Type::kVegetationPatch},
                                      {"minecraft:weighted_random_selector", Type::kWeightedRandomSelector}};
    const std::string type = in.id("type");
    const auto* const kind = std::ranges::find(kKinds, type, &Kind::name);
    if (in.good() && kind == std::end(kKinds)) in.no("Unknown registry key in minecraft:worldgen/feature_type: " + type);
    if (!in.good()) return false;
    out = {kind->type, true, 0, 0, 0};
    Features(*this, in).read(out, type);
    return in.good();
}

template <class T>
u32 FeatureRows::Features::row(std::vector<T>& table, const T& it, std::string_view what) {
    return rows.add(in, table, it, what);
}

// Codec.list(BlockReplacement.CODEC): a run of kOreTargets.
std::pair<u32, u32> FeatureRows::Features::targets() {
    std::vector<ft::OreTarget> all;
    in.each("targets", [&](Record& one) { all.push_back({rows.rule(one, "target"), rows.state(one, "state")}); });
    return {rows.run<ft::OreTarget>(in, t.ore_targets, all, "targets of ores"), static_cast<u32>(all.size())};
}

u16 FeatureRows::Features::ore() {
    const auto [first, count] = targets();
    if (count > 255) in.no("An ore of more than 255 targets is not read by this server");
    return static_cast<u16>(row(t.ores,
                                ft::Ore{static_cast<u8>(in.whole("size", 0, 64)), static_cast<u8>(count), static_cast<u16>(first),
                                        in.number("discard_chance_on_air_exposure", 0.0f, 1.0f)},
                                "ores"));
}

// BlockState.CODEC of a field, of which the feature only ever takes the block: as the block is by itself.
u16 FeatureRows::Features::block_of(std::string_view key) {
    return static_cast<u16>(world::block_info(world::block_of(rows.state(in, key))).default_state);
}

// FluidState.CODEC: {id, properties: {source, level}}, each property as the fluid's default state has it - a source, of level 8 -
// where it is not said (or is none that there is: they are lenient; `falling`, which a fluid had before 26.4, is nothing).
u32 FeatureRows::Features::fluid_state(std::string_view key) {
    namespace fluids = proto::gen::fluid;
    u32 out = 0;
    in.within(key, [&](Record& its) {
        const u32 fluid = its.entry("id", "fluid");
        if (!its.good() || fluids::kFamily[fluid] == fluids::kNoFamily) return;
        bool source = true;
        u32 level = 8;
        if (const Record::Both said = its.look("properties"); said.tag.type == nbt::kCompound) {
            const nbt::Tag s = said.tag.get("source"), l = said.tag.get("level");
            if (s.type == nbt::kString && (s.str() == "true" || s.str() == "false")) source = s.str() == "true";
            if (l.type == nbt::kString && l.str().size() == 1 && l.str()[0] >= '1' && l.str()[0] <= '8')
                level = static_cast<u32>(l.str()[0] - '0');
        }
        for (u32 f = 1; f < fluids::kStateCount; ++f) {
            const auto state = static_cast<world::FluidState>(f);
            if (world::fluid_type(state) == fluid && world::fluid_source(state) == source && world::fluid_amount(state) == level)
                out = f;
        }
    });
    return out;
}

void FeatureRows::Features::read(ft::Feature& f, std::string_view type) {
    const auto list = [&](const std::vector<u16>& all) {
        f.a = rows.run<u16>(in, t.placed_lists, all, "lists of features"), f.b = static_cast<u32>(all.size());
    };
    switch (f.type) {
        case Type::kUnported:
        case Type::kNoOp:
        case Type::kBlueIce:
        case Type::kFreezeTopLayer:
        case Type::kEndIsland:
        case Type::kEndPlatform:
        case Type::kMonsterRoom:
        case Type::kBonusChest:
        case Type::kVoidStartPlatform: break;

        // ---- features of features
        case Type::kRandomSelector: {
            std::vector<ft::Chance> all;
            in.each("features",
                    [&](Record& one) { all.push_back({rows.placed(one, "feature"), one.number("chance", 0.0f, 1.0f)}); });
            f.a = rows.run<ft::Chance>(in, t.chances, all, "lists of features"), f.b = static_cast<u32>(all.size());
            f.c = rows.placed(in, "default");
            break;
        }
        case Type::kSimpleRandomSelector:
        case Type::kSequence:
        case Type::kOverlay: list(rows.placed_set(in, "features", true)); break;
        case Type::kWeightedRandomSelector: {
            std::vector<ft::Entry> all;
            const std::vector<i32> weights = read_weighted(
                in, "features", [&](Record& one, Record::Both data) { all.push_back({rows.placed_at(one, data), 0}); }, true);
            i32 total = 0;
            for (usize i = 0; i < weights.size() && i < all.size(); ++i)
                all[i].weight = weights[i], total = java_add(total, weights[i]);
            f.a = rows.run<ft::Entry>(in, t.weighted, all, "lists of features"), f.b = static_cast<u32>(all.size());
            f.c = static_cast<u32>(total);
            break;
        }
        case Type::kRandomBooleanSelector: f.a = rows.placed(in, "feature_true"), f.b = rows.placed(in, "feature_false"); break;
        case Type::kCoralTree:
        case Type::kCoralClaw: f.a = rows.placed(in, "feature"); break;

        // ---- in the ground
        case Type::kOre:
        case Type::kScatteredOre: f.a = ore(); break;
        case Type::kReplaceBlock: std::tie(f.a, f.b) = targets(); break;
        case Type::kDisk: {
            ft::Disk d{};
            d.provider = rows.provider(in, "state_provider"), d.target = rows.predicate(in, "target");
            d.radius = rows.ints(in, "radius", 0, 8), d.half_height = static_cast<u8>(in.whole("half_height", 0, 4));
            f.a = row(t.disks, d, "features");
            break;
        }
        case Type::kUnderwaterMagma:
            f.a = row(t.magmas,
                      ft::Magma{in.whole("floor_search_range", 0, 512), in.whole("placement_radius_around_floor", 0, 64),
                                in.number("placement_probability_per_valid_position", 0.0f, 1.0f)},
                      "features");
            break;
        case Type::kBlockBlob: f.a = rows.state(in, "state"), f.b = rows.predicate(in, "can_place_on"); break;
        case Type::kSpring: {
            const auto fluid = static_cast<world::FluidState>(fluid_state("state"));
            ft::Spring s{};
            s.state = world::fluid_block(fluid), s.fluid = static_cast<u8>(world::fluid_type(fluid));
            s.requires_block_below = in.flag_or("requires_block_below", true);
            s.rock_count = in.whole_or("rock_count", 4), s.hole_count = in.whole_or("hole_count", 1);
            s.valid_blocks = rows.blocks(in, "valid_blocks");
            f.a = row(t.springs, s, "features");
            break;
        }
        case Type::kLake: {
            ft::Lake l{};
            l.fluid = rows.provider(in, "fluid"), l.barrier = rows.provider(in, "barrier");
            l.can_place_feature = rows.predicate(in, "can_place_feature");
            l.can_replace_with_air_or_fluid = rows.predicate(in, "can_replace_with_air_or_fluid");
            l.can_replace_with_barrier = rows.predicate(in, "can_replace_with_barrier");
            f.a = row(t.lakes, l, "features");
            break;
        }
        case Type::kFillLayer:  // (DimensionType.Y_SIZE)
            f.a = static_cast<u32>(in.whole("height", 0, 4064)), f.b = rows.state(in, "state");
            break;

        // ---- on the ground
        case Type::kSpike:
            f.a = rows.state(in, "state"), f.b = rows.predicate(in, "can_place_on"), f.c = rows.predicate(in, "can_replace");
            break;
        case Type::kIceberg: f.a = rows.state(in, "state"); break;
        case Type::kSimpleBlock: f.a = rows.provider(in, "to_place"), f.c = in.flag_or("schedule_tick", false); break;
        case Type::kBlockPile: f.a = rows.provider(in, "state_provider"); break;
        case Type::kBlockColumn: {
            std::vector<ft::ColumnLayer> layers;
            in.each("layers",
                    [&](Record& one) { layers.push_back({rows.ints(one, "height", 0), rows.provider(one, "provider")}); });
            ft::Column c{};
            c.first = static_cast<u16>(rows.run<ft::ColumnLayer>(in, t.column_layers, layers, "layers of columns"));
            c.layers = static_cast<u16>(layers.size());
            c.direction = static_cast<u8>(in.one_of("direction", kDirections));
            c.allowed_placement = rows.predicate(in, "allowed_placement"), c.prioritize_tip = in.flag("prioritize_tip");
            f.a = row(t.columns, c, "features");
            break;
        }
        case Type::kBamboo: {
            // BambooFeature's own states: BAMBOO_TRUNK, BAMBOO_FINAL_LARGE, BAMBOO_TOP_LARGE, BAMBOO_TOP_SMALL - of age 1.
            const auto stalk = [](u32 leaves, u32 stage) {
                using world::with_property;
                constexpr auto kBamboo = static_cast<world::BlockState>(blk::kBamboo);
                return with_property(with_property(with_property(kBamboo, "age", 1), "leaves", leaves), "stage", stage);
            };
            enum : u32 { kNone, kSmall, kLarge };  // BambooLeaves
            NamedSet under;
            under.registry = "minecraft:block", under.tag = "minecraft:beneath_bamboo_podzol_replaceable";
            under.with(rows.r_.tags(), &rows.r_.files.may());
            f.a = row(
                t.bamboos,
                ft::Bamboo{in.number("probability", 0.0f, 1.0f), t.by_rule, stalk(kNone, 0), stalk(kLarge, 1), stalk(kLarge, 0),
                           stalk(kSmall, 0), static_cast<u16>(blk::kPodzol), rows.set(in, rows.states_of(under))},
                "features");
            break;
        }
        case Type::kVines: {  // Direction.values() without DOWN: the vine that hangs on that side of its block
            f.a = static_cast<u32>(t.provider_states.size());
            for (u32 d = world::kUp; d < 6; ++d)
                t.provider_states.push_back(worldgen::prop::with_flag(blk::kVine, worldgen::prop::side_of(d), true));
            break;
        }
        case Type::kHugeBrownMushroom:
        case Type::kHugeRedMushroom:
            // (Of a radius below nought there is no cap; bone meal asks how far below, but no world is so high.)
            f.a = row(t.mushrooms,
                      ft::Mushroom{rows.provider(in, "cap_provider"), rows.provider(in, "stem_provider"),
                                   std::max(in.whole_or("foliage_radius", 2), -4096), rows.predicate(in, "can_place_on"), 0, 0},
                      "features");
            break;
        case Type::kHugeFungus: {
            ft::Fungus h{};
            h.base = rows.state(in, "valid_base_block"), h.stem = rows.state(in, "stem_state"),
            h.hat = rows.state(in, "hat_state");
            h.decor = rows.state(in, "decor_state"), h.replaceable = rows.predicate(in, "replaceable_blocks");
            h.planted = in.flag_or("planted", false);
            // "hatState.is(Blocks.NETHER_WART_BLOCK)": the crimson one hangs weeping vines
            h.vines = world::block_of(h.hat) == world::block_of(static_cast<world::BlockState>(blk::kNetherWartBlock));
            f.a = row(t.fungi, h, "features");
            break;
        }
        case Type::kTree: tree(f); break;
        case Type::kFallenTree: fallen_tree(f); break;

        // ---- caves
        case Type::kVegetationPatch: {
            static constexpr std::string_view kSurfaces[] = {"ceiling", "floor"};  // CaveSurface
            ft::Patch p{};
            p.replaceable = rows.blocks(in, "replaceable"), p.ground_state = rows.provider(in, "ground_state");
            p.vegetation = rows.placed(in, "vegetation_feature"), p.ceiling = in.one_of("surface", kSurfaces) == 0;
            p.depth = rows.ints(in, "depth", 1, 128);
            p.extra_bottom_block_chance = in.number("extra_bottom_block_chance", 0.0f, 1.0f);
            p.vertical_range = in.whole("vertical_range", 1, 256),
            p.vegetation_chance = in.number("vegetation_chance", 0.0f, 1.0f);
            p.xz_radius = rows.ints(in, "xz_radius"),
            p.extra_edge_column_chance = in.number("extra_edge_column_chance", 0.0f, 1.0f);
            p.waterlogged = type == "minecraft:waterlogged_vegetation_patch";
            f.a = row(t.patches, p, "features");
            break;
        }
        case Type::kRootSystem: {
            ft::RootSystem s{};
            s.tree = rows.placed(in, "feature");
            s.required_vertical_space_for_tree = in.whole("required_vertical_space_for_tree", 1, 64);
            s.level_test_distance = in.whole("level_test_distance", 0, 16),
            s.max_level_deviation = in.whole("max_level_deviation", 0, 64);
            s.root_radius = in.whole("root_radius", 1, 64), s.root_replaceable = rows.blocks(in, "root_replaceable");
            s.root_provider = rows.provider(in, "root_state_provider");
            s.root_placement_attempts = in.whole("root_placement_attempts", 1, 256);
            s.root_column_max_height = in.whole("root_column_max_height", 1, 4096);
            s.hanging_root_radius = in.whole("hanging_root_radius", 1, 64);
            s.hanging_roots_vertical_span = in.whole("hanging_roots_vertical_span", 1, 16);
            s.hanging_root_provider = rows.provider(in, "hanging_root_state_provider");
            s.hanging_root_placement_attempts = in.whole("hanging_root_placement_attempts", 1, 256);
            s.allowed_vertical_water_for_tree = in.whole("allowed_vertical_water_for_tree", 1, 64);
            s.allowed_tree_position = rows.predicate(in, "allowed_tree_position");
            f.a = row(t.root_systems, s, "features");
            break;
        }
        case Type::kSpeleothem: {
            ft::Speleothem s{};
            s.base_block = block_of("base_block"), s.pointed_block = block_of("pointed_block");
            s.replaceable = rows.blocks(in, "replaceable_blocks");
            s.chance_of_taller_generation = in.number_or("chance_of_taller_generation", 0.2f, 0.0f, 1.0f);
            s.chance_of_directional_spread = in.number_or("chance_of_directional_spread", 0.7f, 0.0f, 1.0f);
            s.chance_of_spread_radius2 = in.number_or("chance_of_spread_radius2", 0.5f, 0.0f, 1.0f);
            s.chance_of_spread_radius3 = in.number_or("chance_of_spread_radius3", 0.5f, 0.0f, 1.0f);
            f.a = row(t.speleothems, s, "features");
            break;
        }
        case Type::kSpeleothemCluster: {
            ft::SpeleothemCluster c{};
            c.base_block = block_of("base_block"), c.pointed_block = block_of("pointed_block");
            c.replaceable = rows.blocks(in, "replaceable_blocks");
            c.floor_to_ceiling_search_range = in.whole("floor_to_ceiling_search_range", 1, 512);
            c.height = rows.ints(in, "height", 1, 128), c.radius = rows.ints(in, "radius", 1, 128);
            c.max_stalagmite_stalactite_height_diff = in.whole("max_stalagmite_stalactite_height_diff", 0, 64);
            c.height_deviation = in.whole("height_deviation", 1, 64);
            c.layer_thickness = rows.ints(in, "speleothem_block_layer_thickness", 0, 128);
            c.density = rows.floats(in, "density", 0.0f, 2.0f), c.wetness = rows.floats(in, "wetness", 0.0f, 2.0f);
            c.chance_at_max_distance_from_center = in.number("chance_of_speleothem_at_max_distance_from_center", 0.0f, 1.0f);
            c.max_distance_from_edge = in.whole("max_distance_from_edge_affecting_chance_of_speleothem", 1, 64);
            c.max_distance_from_center = in.whole("max_distance_from_center_affecting_height_bias", 1, 64);
            c.placement = ft::SpeleothemPlacement::kFloorAndCeiling, c.attached_base = false, c.in_water = true;
            if (in.good() && in.has("placement_options"))
                in.within("placement_options", [&](Record& of) {
                    static constexpr std::string_view kModes[] = {"floor_and_ceiling", "floor_only", "ceiling_only"};
                    static constexpr std::string_view kTransformers[] = {"none", "set_attached"};
                    c.placement = static_cast<ft::SpeleothemPlacement>(of.one_of("placement_mode", kModes));
                    c.attached_base = of.one_of("base_block_transformer", kTransformers) == 1;
                    c.in_water = of.flag("allow_water_placement");
                });
            f.a = row(t.speleothem_clusters, c, "features");
            break;
        }
        case Type::kCrevasse: {
            ft::Crevasse c{};
            c.max_width = in.whole("max_width", 2, 8), c.max_length = in.whole("max_length", 4, 16);
            c.min_footprint = in.whole("min_footprint", 1, 32);
            c.cursor_surface_search_range = in.whole("cursor_surface_search_range", 1);  // ExtraCodecs.POSITIVE_INT
            c.column_surface_search_range = in.whole("column_surface_search_range", 1);
            c.twistiness = in.number("twistiness", 0.0f, 16.0f), c.tapering = in.number("tapering", 0.0f, 1.0f);
            c.turn_factor = in.number("turn_factor", 0.0f, 1.0f);
            c.carve_depth = rows.ints(in, "carve_depth", 1), c.fill_depth = rows.ints(in, "fill_depth", 1);
            c.surface_block = rows.provider(in, "surface_block"), c.fill_block = rows.provider(in, "fill_block");
            c.carvable_blocks = rows.predicate(in, "carvable_blocks");
            c.acceptable_barrier = rows.predicate(in, "acceptable_barrier");
            f.a = row(t.crevasses, c, "features");
            break;
        }
        case Type::kLargeSpeleothem: {
            ft::LargeSpeleothem d{};
            d.base_block = block_of("base_block");
            d.replaceable = rows.blocks(in, "replaceable_blocks");
            d.floor_to_ceiling_search_range = in.whole_or("floor_to_ceiling_search_range", 30, 1, 512);
            const auto [least, most] = bounds("column_radius", 1, 16);  // (it is asked how far it goes, and never drawn)
            d.radius_min = least, d.radius_max = most;
            d.height_scale = rows.floats(in, "height_scale", 0.0f, 20.0f);
            d.max_column_radius_to_cave_height_ratio = in.number("max_column_radius_to_cave_height_ratio", 0.1f, 1.0f);
            d.stalactite_bluntness = rows.floats(in, "stalactite_bluntness", 0.1f, 10.0f);
            d.stalagmite_bluntness = rows.floats(in, "stalagmite_bluntness", 0.1f, 10.0f);
            d.wind_speed = rows.floats(in, "wind_speed", 0.0f, 2.0f);
            d.min_radius_for_wind = in.whole("min_radius_for_wind", 0, 100);
            d.min_bluntness_for_wind = in.number("min_bluntness_for_wind", 0.0f, 5.0f);
            f.a = row(t.large_speleothems, d, "features");
            break;
        }
        case Type::kGeode: geode(f); break;
        case Type::kMultifaceGrowth: {
            ft::Multiface m{};
            const u32 block = in.entry("block", "block");
            const u32 lichen = world::block_of(static_cast<world::BlockState>(blk::kGlowLichen)),
                      vein = world::block_of(static_cast<world::BlockState>(blk::kSculkVein));
            // "block instanceof MultifaceSpreadeableBlock": GlowLichenBlock and SculkVeinBlock.
            if (in.good() && block != lichen && block != vein) in.no("Growth block should be a multiface spreadeable block");
            if (!in.good()) break;
            m.block = static_cast<u16>(world::block_info(block).default_state), m.sculk = block == vein;
            m.search_range = in.whole_or("search_range", 10, 1, 64);
            m.floor = in.flag_or("can_place_on_floor", false), m.ceiling = in.flag_or("can_place_on_ceiling", false);
            m.wall = in.flag_or("can_place_on_wall", false);
            m.chance_of_spreading = in.number_or("chance_of_spreading", 0.5f, 0.0f, 1.0f);
            m.can_be_placed_on = rows.blocks(in, "can_be_placed_on");
            f.a = row(t.multifaces, m, "features");
            break;
        }
        case Type::kSculkPatch:
            f.a = row(t.sculk_patches,
                      ft::SculkPatch{in.whole("charge_count", 1, 32), in.whole("amount_per_charge", 1, 500),
                                     in.whole("spread_attempts", 1, 64), in.whole("growth_rounds", 0, 8),
                                     in.whole("spread_rounds", 0, 8)},
                      "features");
            break;

        // ---- templates
        case Type::kTemplate: templates(f); break;
        case Type::kFossil: {
            const auto names = [&](std::string_view key) {
                std::vector<u16> all;
                for (const Record::Both& one : in.elements(key)) {
                    std::string id;
                    if (!Record::is_id(one.json, id)) return in.no("Not a valid resource location: " + std::string(key)), all;
                    all.push_back(template_rows_of(rows.r_, rows.out_).row(in, id));
                }
                if (in.good() && all.empty()) in.no("List must have contents: " + std::string(key));
                return all;
            };
            const std::vector<u16> own = names("fossil_structures"), over = names("overlay_structures");
            if (in.good() && own.size() != over.size()) in.no("Fossil structure lists must be equal lengths");
            if (!in.good()) break;
            std::vector<ft::FossilTemplates> pairs;
            for (usize i = 0; i < own.size(); ++i) pairs.push_back({own[i], over[i]});
            ft::Fossil o{};
            o.structures = static_cast<u16>(rows.run<ft::FossilTemplates>(in, t.fossil_templates, pairs, "fossils"));
            o.count = static_cast<u16>(pairs.size());
            const ft::ProcessorList first = rows.world_.processors(in, "fossil_processors");
            const ft::ProcessorList second = rows.world_.processors(in, "overlay_processors");
            o.fossil_processors = first.first, o.fossil_processor_count = first.count;
            o.overlay_processors = second.first, o.overlay_processor_count = second.count;
            o.max_empty_corners_allowed = in.whole("max_empty_corners_allowed", 0, 7);
            f.a = row(t.fossils, o, "features");
            break;
        }

        // ---- the nether's
        case Type::kDelta: {
            ft::Delta d{};
            d.contents = rows.state(in, "contents"), d.rim = rows.state(in, "rim");
            d.size = rows.ints(in, "size", 0, 16), d.rim_size = rows.ints(in, "rim_size", 0, 16);
            f.a = row(t.deltas, d, "features");
            break;
        }
        case Type::kReplaceBlobs:
            f.a = rows.state(in, "target"), f.b = rows.state(in, "state"), f.c = rows.ints(in, "radius", 0, 12);
            break;
        case Type::kNeighborSpread: {
            ft::NeighborSpread s{};
            s.provider = rows.provider(in, "block"), s.accepted_neighbors = rows.blocks(in, "accepted_neighbors");
            s.can_replace = rows.predicate(in, "can_replace"), s.attempts = rows.ints(in, "attempts", 1, 3000);
            s.xz_offset = rows.ints(in, "xz_offset", -16, 16), s.y_offset = rows.ints(in, "y_offset", -16, 16);
            f.a = row(t.neighbor_spreads, s, "features");
            break;
        }
        case Type::kPillar: {
            ft::Pillar p{};
            p.provider = rows.provider(in, "block");
            p.can_replace = in.has("can_replace") ? rows.predicate(in, "can_replace") : rows.predicate_of(in, BlockPredicate{});
            const u32 way = in.one_of("direction", kDirections);
            if (in.good() && way > world::kUp) in.no("Expected a vertical direction");
            p.up = way == world::kUp, p.chance_to_continue = in.number_or("chance_to_continue", 1.0f, 0.0f, 1.0f);
            if (in.has("cap_feature")) {
                const u16 cap = rows.placed(in, "cap_feature");
                if (cap == 0xFFFF) in.no("There are more placed features than there is room for");
                p.cap = static_cast<u16>(cap + 1);
            }
            f.a = row(t.pillars, p, "features");
            break;
        }
        case Type::kPatchySquare: {
            ft::PatchySquare s{};
            s.provider = rows.provider(in, "block"), s.project_through = rows.predicate(in, "project_through");
            s.size = rows.ints(in, "size", 1, 16), s.max_projection_height = in.whole("max_projection_height", 0);
            f.a = row(t.patchy_squares, s, "features");
            break;
        }
        case Type::kColumnCluster: {
            ft::ColumnCluster c{};
            c.provider = rows.provider(in, "block"), c.continue_through = rows.predicate(in, "continue_through");
            c.can_replace = rows.predicate(in, "can_replace"), c.cannot_place_on = rows.blocks(in, "cannot_place_on");
            c.cluster_reach = rows.ints(in, "cluster_reach", 0, 13), c.column_count = rows.ints(in, "column_count", 1, 150);
            c.column_reach = rows.ints(in, "column_reach", 0, 3), c.height = rows.ints(in, "height", 1, 10);
            f.a = row(t.column_clusters, c, "features");
            break;
        }

        // ---- the end's
        case Type::kChorusPlant: {
            // ChorusPlantFeature: on what "BlockTags.SUPPORTS_CHORUS_PLANT" holds; ChorusFlowerBlock.generatePlant ends a branch
            // in a flower of AGE 5.
            NamedSet on;
            on.registry = "minecraft:block", on.tag = "minecraft:supports_chorus_plant";
            on.with(rows.r_.tags(), &rows.r_.files.may());
            f.a = rows.set(in, rows.states_of(on));
            f.b = world::with_property(static_cast<world::BlockState>(blk::kChorusFlower), "age", 5);
            break;
        }
        case Type::kEndGateway:
            f.a = static_cast<u32>(in.has("exit")) | static_cast<u32>(in.flag("exact")) << 1;
            if (in.has("exit")) f.b = position("exit");
            break;
        case Type::kEndPodium: f.a = in.flag_or("active", false); break;
        case Type::kEndSpike: {
            std::vector<ft::Spike> all;
            in.each("spikes", [&](Record& one) {
                all.push_back({one.whole_or("centerX", 0), one.whole_or("centerZ", 0), one.whole_or("radius", 0),
                               one.whole_or("height", 0), one.flag_or("guarded", false)});
            });
            f.a = in.flag_or("crystal_invulnerable", false);
            if (in.has("crystal_beam_target")) f.a |= (position("crystal_beam_target") + 1) << 1;
            f.b = rows.run<ft::Spike>(in, t.spikes, all, "spikes"), f.c = static_cast<u32>(all.size());
            break;
        }
    }
}

// BlockPos.CODEC of a field: a row of kFixedPositions.
u32 FeatureRows::Features::position(std::string_view key) {
    std::array<i32, 3> at{};
    if (!FeatureRows::place_of(in, {in.json(key), in.tag(key)}, at.data())) return 0;
    return rows.run<std::array<i32, 3>>(in, t.positions, std::span(&at, 1), "positions");
}

// IntProviders.codec(least, most), of one that is asked for its ends alone.
std::pair<i32, i32> FeatureRows::Features::bounds(std::string_view key, i32 least, i32 most) {
    IntProvider p;
    if (!read_int_provider(rows.r_, in, key, *rows.why_, p)) return {least, least};
    if (p.least() < least || p.most() > most)
        in.no("Value provider outside of " + std::to_string(least) + " to " + std::to_string(most) + ": " + std::string(key));
    return {p.least(), p.most()};
}

void FeatureRows::Features::geode(ft::Feature& f) {
    ft::Geode g{};
    in.within("blocks", [&](Record& b) {
        g.filling = rows.provider(b, "filling_provider"), g.inner_layer = rows.provider(b, "inner_layer_provider");
        g.alternate_inner_layer = rows.provider(b, "alternate_inner_layer_provider");
        g.middle_layer = rows.provider(b, "middle_layer_provider"), g.outer_layer = rows.provider(b, "outer_layer_provider");
        std::vector<u16> inside;
        for (const Record::Both& one : b.elements("inner_placements")) inside.push_back(rows.state(b, one));
        if (b.good() && inside.empty()) b.no("List must have contents: inner_placements");
        if (inside.size() > 0xFFFF) b.no("There are more states in it than this server draws from");
        g.inner_placements = static_cast<u32>(t.provider_states.size()),
        g.inner_placement_count = static_cast<u16>(inside.size());
        t.provider_states.insert(t.provider_states.end(), inside.begin(), inside.end());
        g.cannot_replace = rows.blocks(b, "cannot_replace"), g.invalid_blocks = rows.blocks(b, "invalid_blocks");
    });
    in.within("layers", [&](Record& l) {
        const auto size = [&](std::string_view key, double otherwise) { return real_in_or(l, key, otherwise, 0.01, 50.0); };
        g.filling_size = size("filling", 1.7), g.inner_layer_size = size("inner_layer", 2.2);
        g.middle_layer_size = size("middle_layer", 3.2), g.outer_layer_size = size("outer_layer", 4.2);
    });
    in.within("crack", [&](Record& c) {
        g.generate_crack_chance = real_in_or(c, "generate_crack_chance", 1.0, 0.0, 1.0);
        g.base_crack_size = real_in_or(c, "base_crack_size", 2.0, 0.0, 5.0);
        g.crack_point_offset = c.whole_or("crack_point_offset", 2, 0, 10);
    });
    g.use_potential_placements_chance = real_in_or(in, "use_potential_placements_chance", 0.35, 0.0, 1.0);
    g.use_alternate_layer0_chance = real_in_or(in, "use_alternate_layer0_chance", 0.0, 0.0, 1.0);
    g.placements_require_layer0_alternate = in.flag_or("placements_require_layer0_alternate", true);
    const auto drawn = [&](std::string_view key, i32 min, i32 max, i32 least, i32 most) {
        return in.has(key) ? rows.ints(in, key, least, most) : rows.uniform(in, min, max);
    };
    g.outer_wall_distance = drawn("outer_wall_distance", 4, 5, 1, 20);
    g.outer_wall_distance_max = in.has("outer_wall_distance") ? bounds("outer_wall_distance", 1, 20).second : 5;
    g.distribution_points = drawn("distribution_points", 3, 4, 1, 20), g.point_offset = drawn("point_offset", 1, 2, 0, 10);
    g.min_gen_offset = in.whole_or("min_gen_offset", -16), g.max_gen_offset = in.whole_or("max_gen_offset", 16);
    g.noise_multiplier = real_in_or(in, "noise_multiplier", 0.05, 0.0, 1.0);
    g.invalid_blocks_threshold = in.whole("invalid_blocks_threshold");
    f.a = row(t.geodes, g, "features");
}

void FeatureRows::Features::templates(ft::Feature& f) {
    static constexpr std::string_view kRotations[] = {"none", "clockwise_90", "180", "counterclockwise_90"};  // Rotation.CODEC
    std::vector<ft::Entry> all;
    const std::vector<i32> weights = read_weighted(
        in, "templates",
        [&](Record& one, Record::Both data) {
            one.within("data", [&](Record& its) {
                const std::string id = its.id("id");
                if (!its.good()) return;
                u32 ways = 0;
                if (its.has("rotations")) {
                    std::vector<u8> list(1);
                    for (const Record::Both& way : its.elements("rotations")) {
                        const std::string_view said = yyjson_is_str(way.json) ? text_of(way.json) : std::string_view();
                        const auto* const at = std::ranges::find(kRotations, said);
                        if (at == std::end(kRotations))
                            return void(its.no("Unknown element name: " + std::string(said) + " (rotations)"));
                        list.push_back(static_cast<u8>(at - kRotations));
                    }
                    if (list.size() > 256)
                        return void(its.no("A template of more than 255 rotations is not read by this server"));
                    list.front() = static_cast<u8>(list.size() - 1);
                    ways = rows.run<u8>(its, t.template_rotations, list, "rotations of templates");
                }
                all.push_back({template_rows_of(rows.r_, rows.out_).row(its, id) | ways << 16, 0});
            });
        },
        true);
    if (!in.good()) return;
    ft::TemplateFeature made{};
    for (usize i = 0; i < weights.size() && i < all.size(); ++i) all[i].weight = weights[i], made.total_weight += weights[i];
    made.entries = static_cast<u16>(rows.run<ft::Entry>(in, t.template_entries, all, "templates"));
    made.entry_count = static_cast<u16>(all.size());
    if (in.has("processors")) {
        const ft::ProcessorList its = rows.world_.processors(in, "processors");
        made.processors = its.first, made.processor_count = its.count;
    }
    f.a = row(t.template_features, made, "features");
}

}  // namespace server::packs
