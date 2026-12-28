// SPDX-License-Identifier: GPL-3.0-or-later
// What the rows of world generation's features say, as text: two tables whose rows have other numbers say the same if this is the
// same of both. What a row points at is written out where it stands - a set of block states by what is in it, a state provider
// with all its states -, but for a feature that has a name, which is that.
//
// Not said: by which way it is asked whether a block can stay, for that is no file's to say (a table of the jar's, or the block's
// own rule), and what a mushroom's cap and a plant of two blocks are made of, for which the same holds. That these do the same is
// seen where the features are placed: PlacedOracle.InTheWorldTheyDoTheSame.
#pragma once

#include <map>
#include <sstream>
#include <string>
#include <string_view>

#include "base/types.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_WORLDGEN_FEATURES_HPP

namespace placed_said {

namespace ft = proto::gen::worldgen::feature;

class Said {
  public:
    Said() {
        for (const ft::NamedFeature& f : ft::kNamedFeatures) name_of_[f.feature] = f.name;
    }

    std::string feature(u32 row) {
        return of([&] { say_feature(row); });
    }
    std::string placed(u32 row) {
        return of([&] { say_placed(row); });
    }

  private:
    template <class F>
    std::string of(F&& f) {
        out_.str({});
        f();
        return out_.str();
    }
    template <class... T>
    void put(const T&... v) {
        ((out_ << ' ' << number(v)), ...);
    }
    static i64 number(bool v) { return v; }
    static i64 number(i32 v) { return v; }
    static i64 number(u32 v) { return v; }
    static i64 number(u16 v) { return v; }
    static i64 number(u8 v) { return v; }
    static i64 number(i8 v) { return v; }
    static std::string number(float v) { return hex(v); }
    static std::string number(double v) { return hex(v); }
    static std::string number(std::string_view v) { return std::string(v); }
    static std::string number(const char* v) { return v; }
    static std::string hex(double v) {
        std::ostringstream s;
        s << std::hexfloat << v;
        return s.str();
    }

    void set(u32 n) {
        u64 h = 0xcbf29ce484222325ull;
        for (u32 i = 0; i < ft::kStateSetBytes; ++i)
            h = (h ^ ft::kStateSets[usize{n} * ft::kStateSetBytes + i]) * 0x100000001b3ull;
        put("set", static_cast<u32>(h), static_cast<u32>(h >> 32));
    }
    void ints(u32 n) {
        const ft::Int& p = ft::kInts[n];
        put("int", static_cast<u8>(p.op));
        if (p.op == ft::IntOp::kWeightedList) {
            put(p.b, p.c);
            for (i32 i = p.a; i < p.a + p.b; ++i) put(ft::kIntEntries[i].weight), ints(ft::kIntEntries[i].value);
        } else if (p.op == ft::IntOp::kClamped) {
            put(p.a, p.b), ints(static_cast<u32>(p.c));
        } else {
            put(p.a, p.b, p.c, p.fa, p.fb);
        }
    }
    void heights(u32 n) {
        const ft::Height& p = ft::kHeights[n];
        put("height", static_cast<u8>(p.op));
        if (p.op == ft::HeightOp::kWeightedList) {
            put(p.max, p.inner);
            for (i32 i = p.min; i < p.min + p.max; ++i) put(ft::kHeightEntries[i].weight), heights(ft::kHeightEntries[i].value);
        } else {
            put(static_cast<u8>(p.min_anchor), p.min, static_cast<u8>(p.max_anchor), p.max, p.inner);
        }
    }
    void floats(u32 n) {
        const ft::Float& p = ft::kFloats[n];
        put("float", static_cast<u8>(p.op), p.a, p.b, p.c, p.d);
    }
    void predicate(u32 n) {
        const ft::Predicate& p = ft::kPredicates[n];
        put("if", static_cast<u8>(p.op), p.dx, p.dy, p.dz);
        switch (p.op) {
            case ft::PredicateOp::kStateIn: set(p.a); break;
            case ft::PredicateOp::kNot: predicate(p.a); break;
            case ft::PredicateOp::kAllOf:
            case ft::PredicateOp::kAnyOf:
                put(p.b);
                for (u32 i = p.a; i < p.a + p.b; ++i) predicate(ft::kPredicateLists[i]);
                break;
            case ft::PredicateOp::kVolume: predicate(p.a), put(p.to[0], p.to[1], p.to[2]); break;
            case ft::PredicateOp::kWouldSurvive: put(p.b); break;
            case ft::PredicateOp::kHeightRange: put(p.a, p.b, p.to[0], p.to[1]); break;
            case ft::PredicateOp::kBiomeIn:
                for (u32 i = p.a; i < p.a + p.b; ++i)
                    put(static_cast<u32>(ft::kPredicateBiomes[i]), static_cast<u32>(ft::kPredicateBiomes[i] >> 32));
                break;
            case ft::PredicateOp::kBelowHeightmap: put(p.a); break;
            case ft::PredicateOp::kInsideWorld:
            case ft::PredicateOp::kUnobstructed: break;
        }
    }
    void states(u32 first, u32 count) {
        put(count);
        for (u32 i = first; i < first + count; ++i) put(ft::kProviderStates[i]);
    }
    void layers(u32 first, u32 count) {
        put(count);
        for (u32 i = first; i < first + count; ++i) {
            const ft::ProviderLayer& l = ft::kProviderLayers[i];
            put(l.frequency, l.amplitude, l.offsets[0], l.offsets[1], l.offsets[2]);
            for (const u8 p : l.perms) put(p);
        }
    }
    void provider(u32 n) {
        const ft::Provider& p = ft::kProviders[n];
        put("state", static_cast<u8>(p.op));
        switch (p.op) {
            case ft::ProviderOp::kSimple: put(p.a); break;
            case ft::ProviderOp::kRuleBased:
                put(p.b);
                for (u32 i = p.a; i < p.a + p.b; ++i)
                    predicate(ft::kProviderRules[i].predicate), provider(ft::kProviderRules[i].provider);
                put(p.c != 0);
                if (p.c) provider(p.c - 1);
                break;
            case ft::ProviderOp::kWeighted:
                put(p.b, p.c);
                for (u32 i = p.a; i < p.a + p.b; ++i) put(ft::kProviderEntries[i].value, ft::kProviderEntries[i].weight);
                break;
            case ft::ProviderOp::kRotated:
                provider(p.a), put(p.d);
                for (u32 i = p.b; i < p.b + p.c; ++i) {
                    put(ft::kRotations[i].state);
                    for (const u16 to : ft::kRotations[i].to) put(to);
                }
                break;
            case ft::ProviderOp::kRandomizedInt:
                provider(p.a), ints(p.d);
                for (u32 i = p.b; i < p.b + p.c; ++i) {
                    const ft::IntStates& s = ft::kIntStates[i];
                    put(s.state, s.min), states(s.first, s.count);
                }
                break;
            case ft::ProviderOp::kRandomBlock: states(p.a, p.b); break;
            case ft::ProviderOp::kNoise: {
                const ft::NoiseProvider& q = ft::kNoiseProviders[p.a];
                put(static_cast<u8>(q.kind), q.scale, q.slow_scale, q.variety_min, q.variety_max, q.threshold, q.high_chance,
                    q.default_state);
                layers(q.noise, q.layers), layers(q.slow, q.slow_layers);
                states(q.states, q.state_count), states(q.low, q.low_count), states(q.high, q.high_count);
                break;
            }
            case ft::ProviderOp::kCopyProperties: provider(p.a); break;
            case ft::ProviderOp::kUnported: break;
        }
    }
    void rule(u32 n) {
        const ft::Rule& r = ft::kRules[n];
        put("rule", static_cast<u8>(r.op));
        switch (r.op) {
            case ft::RuleOp::kStateIn: set(static_cast<u32>(r.a)); break;
            case ft::RuleOp::kRandomStateIn: set(static_cast<u32>(r.a)), put(r.b); break;
            case ft::RuleOp::kHeight: put(r.a, r.b); break;
            case ft::RuleOp::kNot: rule(static_cast<u32>(r.a)); break;
            case ft::RuleOp::kAllOf:
            case ft::RuleOp::kAnyOf:
                put(r.b);
                for (i32 i = r.a; i < r.a + r.b; ++i) rule(ft::kRuleLists[i]);
                break;
        }
    }
    void targets(u32 first, u32 count) {
        put(count);
        for (u32 i = first; i < first + count; ++i) rule(ft::kOreTargets[i].rule), put(ft::kOreTargets[i].state);
    }

    void modifier(const ft::Modifier& m) {
        using Op = ft::ModifierOp;
        put("where", static_cast<u8>(m.op), m.flags);
        switch (m.op) {
            case Op::kCount:
            case Op::kCountOnEveryLayer: ints(static_cast<u32>(m.a)); break;
            case Op::kHeightRange: heights(static_cast<u32>(m.a)); break;
            case Op::kBlockPredicateFilter: predicate(static_cast<u32>(m.a)); break;
            case Op::kOffset: ints(static_cast<u32>(m.a)), ints(static_cast<u32>(m.b)), ints(static_cast<u32>(m.c)); break;
            case Op::kCuboid: ints(static_cast<u32>(m.a)), ints(static_cast<u32>(m.b)); break;
            case Op::kEnvironmentScan: predicate(static_cast<u32>(m.a)), predicate(static_cast<u32>(m.b)), put(m.d); break;
            case Op::kNoiseThresholdCount: put(m.a, m.b, ft::kDoubles[m.d]); break;
            case Op::kNoiseBasedCount: put(m.a, ft::kDoubles[m.d], ft::kDoubles[m.d + 1]); break;
            case Op::kRandomlySelected:
                put(m.b);
                for (i32 i = m.a; i < m.a + m.b; ++i) modifier(ft::kModifiers[i]);
                break;
            case Op::kFixedPlacement:
                put(m.b);
                for (i32 i = m.a; i < m.a + m.b; ++i)
                    put(ft::kFixedPositions[i][0], ft::kFixedPositions[i][1], ft::kFixedPositions[i][2]);
                break;
            default: put(m.a, m.b, m.c, m.f); break;
        }
    }
    void say_placed(u32 row) {
        const ft::Placed& p = ft::kPlaced[row];
        put("placed", p.modifiers, p.ported);
        for (u32 i = p.first; i < u32{p.first} + p.modifiers; ++i) modifier(ft::kModifiers[i]);
        feature_ref(p.feature);
    }
    void placed_ref(u32 row) {
        if (const std::string_view name = ft::kPlacedNames[row]; !name.empty()) return put("[", name, "]");
        say_placed(row);
    }
    void feature_ref(u32 row) {
        if (const auto at = name_of_.find(row); at != name_of_.end()) return put("<", at->second, ">");
        say_feature(row);
    }

    void decorators(u32 first, u32 count) {
        using Type = ft::TreeDecoratorType;
        put(count);
        for (u32 i = first; i < first + count; ++i) {
            const ft::TreeDecorator& d = ft::kTreeDecorators[i];
            put(static_cast<u8>(d.type), d.f[0], d.f[1], d.f[2], d.b, d.c, d.d);
            d.type == Type::kPaleMoss ? feature_ref(static_cast<u32>(d.a)) : put(d.a);
            if (d.type == Type::kAlterGround || d.type == Type::kAttachedToLeaves || d.type == Type::kAttachedToLogs ||
                d.type == Type::kPlaceOnGround)
                provider(d.provider);
        }
    }
    void tree(const ft::Tree& p) {
        provider(p.trunk_provider), provider(p.foliage_provider), provider(p.below_trunk_provider), put(p.ignore_vines);
        const ft::Trunk& t = ft::kTrunks[p.trunk];
        put("trunk", static_cast<u8>(t.type), t.base_height, t.height_rand_a, t.height_rand_b, t.f);
        switch (t.type) {
            case ft::TrunkType::kBending: put(t.a), ints(static_cast<u32>(t.b)); break;
            case ft::TrunkType::kUpwardsBranching: ints(static_cast<u32>(t.a)), ints(static_cast<u32>(t.b)), set(t.set); break;
            case ft::TrunkType::kCherry:
                for (const i32 n : {t.a, t.b, t.c, t.d, t.e}) ints(static_cast<u32>(n));
                break;
            case ft::TrunkType::kPoplar: ints(static_cast<u32>(t.a)), ints(static_cast<u32>(t.b)); break;
            default: break;
        }
        const ft::Foliage& f = ft::kFoliages[p.foliage];
        put("foliage", static_cast<u8>(f.type), f.b, f.f[0], f.f[1], f.f[2], f.f[3]), ints(f.radius), ints(f.offset);
        using Type = ft::FoliageType;
        if (f.type == Type::kPine || f.type == Type::kSpruce || f.type == Type::kMegaPine || f.type == Type::kRandomSpread ||
            f.type == Type::kCherry || f.type == Type::kPoplar)
            ints(static_cast<u32>(f.a));
        else
            put(f.a);
        const ft::TreeSize& s = ft::kTreeSizes[p.size];
        put("size", s.three, s.limit, s.upper_limit, s.lower_size, s.middle_size, s.upper_size, s.min_clipped_height);
        put("roots", p.roots != 0);
        if (p.roots) {
            const ft::Roots& r = ft::kRoots[p.roots - 1];
            ints(r.trunk_offset_y), provider(r.root_provider), put(r.has_above, r.above_chance);
            if (r.has_above) provider(r.above_provider);
            set(r.can_grow_through), set(r.muddy_roots_in), provider(r.muddy_roots_provider);
            put(r.max_root_width, r.max_root_length, r.random_skew_chance);
        }
        decorators(p.decorators, p.decorator_count);
    }

    void say_feature(u32 row) {
        using Type = ft::FeatureType;
        const ft::Feature& f = ft::kFeatures[row];
        put("feature", static_cast<u8>(f.type), f.ported);
        const auto list = [&] {
            put(f.b);
            for (u32 i = f.a; i < f.a + f.b; ++i) placed_ref(ft::kPlacedLists[i]);
        };
        switch (f.type) {
            case Type::kRandomSelector:
                put(f.b);
                for (u32 i = f.a; i < f.a + f.b; ++i) put(ft::kChances[i].chance), placed_ref(ft::kChances[i].placed);
                placed_ref(f.c);
                break;
            case Type::kSimpleRandomSelector:
            case Type::kSequence:
            case Type::kOverlay: list(); break;
            case Type::kWeightedRandomSelector:
                put(f.b, f.c);
                for (u32 i = f.a; i < f.a + f.b; ++i) put(ft::kWeighted[i].weight), placed_ref(ft::kWeighted[i].value);
                break;
            case Type::kRandomBooleanSelector: placed_ref(f.a), placed_ref(f.b); break;
            case Type::kCoralTree:
            case Type::kCoralClaw: placed_ref(f.a); break;
            case Type::kOre:
            case Type::kScatteredOre: {
                const ft::Ore& o = ft::kOres[f.a];
                put(o.size, o.discard_chance_on_air_exposure), targets(o.first, o.targets);
                break;
            }
            case Type::kReplaceBlock: targets(f.a, f.b); break;
            case Type::kDisk: {
                const ft::Disk& d = ft::kDisks[f.a];
                provider(d.provider), predicate(d.target), ints(d.radius), put(d.half_height);
                break;
            }
            case Type::kUnderwaterMagma: {
                const ft::Magma& m = ft::kMagmas[f.a];
                put(m.floor_search_range, m.placement_radius_around_floor, m.placement_probability_per_valid_position);
                break;
            }
            case Type::kBlockBlob: put(f.a), predicate(f.b); break;
            case Type::kSpring: {
                const ft::Spring& s = ft::kSprings[f.a];
                put(s.state, s.fluid, s.requires_block_below, s.rock_count, s.hole_count), set(s.valid_blocks);
                break;
            }
            case Type::kLake: {
                const ft::Lake& l = ft::kLakes[f.a];
                provider(l.fluid), provider(l.barrier), predicate(l.can_place_feature),
                    predicate(l.can_replace_with_air_or_fluid), predicate(l.can_replace_with_barrier);
                break;
            }
            case Type::kSpike: put(f.a), predicate(f.b), predicate(f.c); break;
            case Type::kIceberg: put(f.a); break;
            case Type::kSimpleBlock: provider(f.a), put(f.c & 1); break;
            case Type::kBlockPile: provider(f.a); break;
            case Type::kBlockColumn: {
                const ft::Column& c = ft::kColumns[f.a];
                put(c.layers, c.direction, c.prioritize_tip), predicate(c.allowed_placement);
                for (u32 i = c.first; i < u32{c.first} + c.layers; ++i)
                    ints(ft::kColumnLayers[i].height), provider(ft::kColumnLayers[i].provider);
                break;
            }
            case Type::kBamboo: {
                const ft::Bamboo& b = ft::kBamboos[f.a];
                put(b.probability, b.trunk, b.final_large, b.top_large, b.top_small, b.podzol), set(b.podzol_replaces);
                break;
            }
            case Type::kVines: states(f.a, 5); break;
            case Type::kHugeBrownMushroom:
            case Type::kHugeRedMushroom: {
                const ft::Mushroom& m = ft::kMushrooms[f.a];
                provider(m.cap), provider(m.stem), put(m.foliage_radius), predicate(m.can_place_on);
                break;
            }
            case Type::kHugeFungus: {
                const ft::Fungus& h = ft::kFungi[f.a];
                put(h.base, h.stem, h.hat, h.decor, h.planted, h.vines), predicate(h.replaceable);
                break;
            }
            case Type::kTree: tree(ft::kTrees[f.a]); break;
            case Type::kFallenTree: {
                const ft::FallenTree& t = ft::kFallenTrees[f.a];
                provider(t.trunk_provider), ints(t.log_length);
                decorators(t.stump_decorators, t.stump_decorator_count), decorators(t.log_decorators, t.log_decorator_count);
                break;
            }
            case Type::kVegetationPatch: {
                const ft::Patch& p = ft::kPatches[f.a];
                set(p.replaceable), provider(p.ground_state), placed_ref(p.vegetation), ints(p.depth), ints(p.xz_radius);
                put(p.ceiling, p.extra_bottom_block_chance, p.vertical_range, p.vegetation_chance, p.extra_edge_column_chance,
                    p.waterlogged);
                break;
            }
            case Type::kRootSystem: {
                const ft::RootSystem& r = ft::kRootSystems[f.a];
                placed_ref(r.tree), set(r.root_replaceable), provider(r.root_provider), provider(r.hanging_root_provider),
                    predicate(r.allowed_tree_position);
                put(r.required_vertical_space_for_tree, r.level_test_distance, r.max_level_deviation, r.root_radius,
                    r.root_placement_attempts, r.root_column_max_height, r.hanging_root_radius, r.hanging_roots_vertical_span,
                    r.hanging_root_placement_attempts, r.allowed_vertical_water_for_tree);
                break;
            }
            case Type::kSpeleothem: {
                const ft::Speleothem& s = ft::kSpeleothems[f.a];
                put(s.base_block, s.pointed_block, s.chance_of_taller_generation, s.chance_of_directional_spread,
                    s.chance_of_spread_radius2, s.chance_of_spread_radius3),
                    set(s.replaceable);
                break;
            }
            case Type::kSpeleothemCluster: {
                const ft::SpeleothemCluster& c = ft::kSpeleothemClusters[f.a];
                put(c.base_block, c.pointed_block), set(c.replaceable), ints(c.height), ints(c.radius), ints(c.layer_thickness),
                    floats(c.density), floats(c.wetness);
                put(c.floor_to_ceiling_search_range, c.max_stalagmite_stalactite_height_diff, c.height_deviation,
                    c.chance_at_max_distance_from_center, c.max_distance_from_edge, c.max_distance_from_center,
                    static_cast<u8>(c.placement), c.attached_base, c.in_water);
                break;
            }
            case Type::kCrevasse: {
                const ft::Crevasse& c = ft::kCrevasses[f.a];
                put(c.max_width, c.max_length, c.min_footprint, c.cursor_surface_search_range, c.column_surface_search_range,
                    c.twistiness, c.tapering, c.turn_factor);
                ints(c.carve_depth), ints(c.fill_depth), provider(c.surface_block), provider(c.fill_block);
                predicate(c.carvable_blocks), predicate(c.acceptable_barrier);
                break;
            }
            case Type::kLargeSpeleothem: {
                const ft::LargeSpeleothem& d = ft::kLargeSpeleothems[f.a];
                put(d.base_block), set(d.replaceable), floats(d.height_scale), floats(d.stalactite_bluntness),
                    floats(d.stalagmite_bluntness), floats(d.wind_speed);
                put(d.floor_to_ceiling_search_range, d.radius_min, d.radius_max, d.max_column_radius_to_cave_height_ratio,
                    d.min_radius_for_wind, d.min_bluntness_for_wind);
                break;
            }
            case Type::kGeode: {
                const ft::Geode& g = ft::kGeodes[f.a];
                for (const u16 p : {g.filling, g.inner_layer, g.alternate_inner_layer, g.middle_layer, g.outer_layer})
                    provider(p);
                states(g.inner_placements, g.inner_placement_count), set(g.cannot_replace), set(g.invalid_blocks);
                put(g.filling_size, g.inner_layer_size, g.middle_layer_size, g.outer_layer_size, g.generate_crack_chance,
                    g.base_crack_size, g.crack_point_offset, g.use_potential_placements_chance, g.use_alternate_layer0_chance,
                    g.placements_require_layer0_alternate, g.outer_wall_distance_max, g.min_gen_offset, g.max_gen_offset,
                    g.noise_multiplier, g.invalid_blocks_threshold);
                ints(g.outer_wall_distance), ints(g.distribution_points), ints(g.point_offset);
                break;
            }
            case Type::kMultifaceGrowth: {
                const ft::Multiface& m = ft::kMultifaces[f.a];
                put(m.block, m.search_range, m.floor, m.ceiling, m.wall, m.chance_of_spreading, m.sculk), set(m.can_be_placed_on);
                break;
            }
            case Type::kSculkPatch: {
                const ft::SculkPatch& p = ft::kSculkPatches[f.a];
                put(p.charge_count, p.amount_per_charge, p.spread_attempts, p.growth_rounds, p.spread_rounds);
                break;
            }
            case Type::kTemplate: {
                const ft::TemplateFeature& t = ft::kTemplateFeatures[f.a];
                put(t.entry_count, t.total_weight, t.processors, t.processor_count);
                for (u32 i = t.entries; i < u32{t.entries} + t.entry_count; ++i) {
                    const u32 way = ft::kTemplateEntries[i].value >> 16;
                    put(ft::kTemplateEntries[i].value & 0xFFFF, ft::kTemplateEntries[i].weight);
                    for (u32 k = 0; way && k <= ft::kTemplateRotations[way]; ++k) put(ft::kTemplateRotations[way + k]);
                }
                break;
            }
            case Type::kFossil: {
                const ft::Fossil& s = ft::kFossils[f.a];
                put(s.count, s.fossil_processors, s.fossil_processor_count, s.overlay_processors, s.overlay_processor_count,
                    s.max_empty_corners_allowed);
                for (u32 i = s.structures; i < u32{s.structures} + s.count; ++i)
                    put(ft::kFossilTemplates[i].fossil, ft::kFossilTemplates[i].overlay);
                break;
            }
            case Type::kDelta: {
                const ft::Delta& d = ft::kDeltas[f.a];
                put(d.contents, d.rim), ints(d.size), ints(d.rim_size);
                break;
            }
            case Type::kReplaceBlobs: put(f.a, f.b), ints(f.c); break;
            case Type::kNeighborSpread: {
                const ft::NeighborSpread& s = ft::kNeighborSpreads[f.a];
                provider(s.provider), set(s.accepted_neighbors), predicate(s.can_replace), ints(s.attempts), ints(s.xz_offset),
                    ints(s.y_offset);
                break;
            }
            case Type::kPillar: {
                const ft::Pillar& p = ft::kPillars[f.a];
                provider(p.provider), predicate(p.can_replace), put(p.up, p.chance_to_continue, p.cap != 0);
                if (p.cap) placed_ref(p.cap - 1u);
                break;
            }
            case Type::kPatchySquare: {
                const ft::PatchySquare& s = ft::kPatchySquares[f.a];
                provider(s.provider), predicate(s.project_through), ints(s.size), put(s.max_projection_height);
                break;
            }
            case Type::kColumnCluster: {
                const ft::ColumnCluster& c = ft::kColumnClusters[f.a];
                provider(c.provider), predicate(c.continue_through), predicate(c.can_replace), set(c.cannot_place_on);
                ints(c.cluster_reach), ints(c.column_count), ints(c.column_reach), ints(c.height);
                break;
            }
            case Type::kChorusPlant: set(f.a), put(f.b); break;
            case Type::kEndGateway:
                put(f.a);
                if (f.a & 1) put(ft::kFixedPositions[f.b][0], ft::kFixedPositions[f.b][1], ft::kFixedPositions[f.b][2]);
                break;
            case Type::kEndSpike:
                put(f.a & 1, f.c);
                if (f.a >> 1)
                    put(ft::kFixedPositions[(f.a >> 1) - 1][0], ft::kFixedPositions[(f.a >> 1) - 1][1],
                        ft::kFixedPositions[(f.a >> 1) - 1][2]);
                for (u32 i = f.b; i < f.b + f.c; ++i)
                    put(ft::kSpikes[i].x, ft::kSpikes[i].z, ft::kSpikes[i].radius, ft::kSpikes[i].height, ft::kSpikes[i].guarded);
                break;
            default: put(f.a, f.b, f.c); break;
        }
    }

    std::map<u32, std::string_view> name_of_;
    std::ostringstream out_;
};

}  // namespace placed_said
