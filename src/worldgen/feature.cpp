// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/feature.hpp"

#include <immintrin.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <limits>

#include "base/clock.hpp"
#include "base/few.hpp"
#include "base/log.hpp"
#include "phys/mth.hpp"
#include "proto/entity_codec.hpp"
#include "worldgen/jmath.hpp"
#include "worldgen/material.hpp"
#include "worldgen/mth.hpp"
#include "worldgen/pieces.hpp"
#include "worldgen/props.hpp"
#include "worldgen/rules.hpp"
#include "worldgen/survive.hpp"

namespace worldgen {

namespace hm = world::heightmap;
namespace blk = proto::gen::block;

namespace {

// Mth.nextInt(random, min, max): nothing is drawn where there is nothing to choose.
i32 next_between(FeatureRandom& random, i32 min, i32 max) { return min >= max ? min : random.next_int(max - min + 1) + min; }

u32 pick(const base::Rows<ft::Entry>& entries, u32 first, u32 count, i32 total, FeatureRandom& random) {
    return pick_weighted(entries.data(), first, count, total, random);
}

constexpr i64 kPlace = 4;  // Region::pay: a place that is kept until its turn comes

// Biome.BIOME_INFO_NOISE.getValue(x, z) of places that a file may have moved anywhere (a `noise_factor` of nought): out where no
// int counts any more SimplexNoise finds none of its corners near, which is 0, and of what is no number it makes none.
double noise_far_out(double x, double z) {
    constexpr double kFar = 1073741824.0;
    if (std::isnan(x + z) || std::isnan(x - z)) return std::numeric_limits<double>::quiet_NaN();
    return std::fabs(x) < kFar && std::fabs(z) < kFar ? static_cast<double>(biome_info_noise(x, z)) : 0.0;
}

// The row of a state, of rows in the order of their states. Null: it has none.
template <class Row>
const Row* row_of(const Row* rows, u32 count, u32 state) {
    const Row* const end = rows + count;
    const Row* const at = std::lower_bound(rows, end, state, [](const Row& r, u32 s) { return r.state < s; });
    return at != end && at->state == state ? at : nullptr;
}

}  // namespace

// WeightedList.getRandomOrThrow: the entry a draw below the sum of the weights falls into.
u32 pick_weighted(const ft::Entry* entries, u32 first, u32 count, i32 total, FeatureRandom& random) {
    i32 selection = random.next_int(total);
    for (u32 i = first; i < first + count; ++i) {
        selection -= entries[i].weight;
        if (selection < 0) return entries[i].value;
    }
    DCHECK(false);
    return entries[first].value;
}

i32 sample(const ft::Int& p, FeatureRandom& random) {
    switch (p.op) {
        case ft::IntOp::kConstant: return p.a;
        case ft::IntOp::kUniform:  // Mth.randomBetweenInclusive
            return random.next_int(p.b - p.a + 1) + p.a;
        case ft::IntOp::kTrapezoid: {
            if (p.c == 0 && p.b == -p.a) {
                const i32 first = random.next_int(p.b + 1);
                return first - random.next_int(p.b + 1);
            }
            const i32 range = p.b - p.a;
            if (p.c == range) return random.next_int(range + 1) + p.a;
            const i32 plateau_start = (range - p.c) / 2, plateau_end = range - plateau_start;
            const i32 first = random.next_int(plateau_end + 1);
            return p.a + first + random.next_int(plateau_start + 1);
        }
        case ft::IntOp::kWeightedList:
            return sample(ft::kInts[pick(ft::kIntEntries, static_cast<u32>(p.a), static_cast<u32>(p.b), p.c, random)], random);
        case ft::IntOp::kClamped:  // Mth.clamp of ints
            return std::min(std::max(sample(ft::kInts[p.c], random), p.a), p.b);
        case ft::IntOp::kClampedNormal: {
            // Mth.normal, then Mth.clamp of floats: all of it in float.
            const float value = p.fa + static_cast<float>(random.next_gaussian()) * p.fb;
            const float min = static_cast<float>(p.a), max = static_cast<float>(p.b);
            return static_cast<i32>(value < min ? min : std::min(value, max));
        }
        case ft::IntOp::kBiasedToBottom: {
            const i32 limit = random.next_int(p.b - p.a + 1);
            return p.a + random.next_int(limit + 1);
        }
        case ft::IntOp::kVeryBiasedToBottom: {
            const i32 outer = random.next_int(p.b - p.a + 1);
            const i32 limit = random.next_int(outer + 1);
            return p.a + random.next_int(limit + 1);
        }
    }
    return 0;
}

// VerticalAnchor.resolveY: WorldGenerationContext.getMinGenY and getGenDepth are the noise's, which lies
// within the dimension's height.
i32 resolve(ft::Anchor anchor, i32 by, const settings::Preset& preset) {
    switch (anchor) {
        case ft::Anchor::kAbsolute: return by;
        case ft::Anchor::kAboveBottom: return preset.min_y + by;
        case ft::Anchor::kBelowTop: return preset.height - 1 + preset.min_y - by;
        case ft::Anchor::kSeaLevel: return preset.sea_level + by;
    }
    return by;
}

i32 sample(const ft::Height& p, FeatureRandom& random, const settings::Preset& preset) {
    if (p.op == ft::HeightOp::kWeightedList)
        return sample(ft::kHeights[pick(ft::kHeightEntries, static_cast<u32>(p.min), static_cast<u32>(p.max), p.inner, random)],
                      random, preset);
    const i32 min = resolve(p.min_anchor, p.min, preset), max = resolve(p.max_anchor, p.max, preset);
    switch (p.op) {
        case ft::HeightOp::kConstant: return min;
        case ft::HeightOp::kUniform:
            if (min > max) return min;
            return random.next_int(max - min + 1) + min;
        case ft::HeightOp::kTrapezoid: {
            if (min > max) return min;
            const i32 range = max - min;
            if (p.inner >= range) return random.next_int(range + 1) + min;
            const i32 plateau_start = (range - p.inner) / 2, plateau_end = range - plateau_start;
            const i32 first = random.next_int(plateau_end + 1);
            return min + first + random.next_int(plateau_start + 1);
        }
        case ft::HeightOp::kBiasedToBottom: {
            if (max - min - p.inner + 1 <= 0) return min;
            const i32 limit = random.next_int(max - min - p.inner + 1);
            return random.next_int(limit + p.inner) + min;
        }
        case ft::HeightOp::kVeryBiasedToBottom: {
            if (max - min - p.inner + 1 <= 0) return min;
            const i32 upper = next_between(random, min + p.inner, max);
            const i32 biased = next_between(random, min, upper - 1);
            return next_between(random, min, biased - 1 + p.inner);
        }
        case ft::HeightOp::kWeightedList: break;
    }
    return 0;
}

bool test(Region& region, const ft::Predicate& p, Pos at) {
    switch (p.op) {
        case ft::PredicateOp::kStateIn: return in_state_set(p.a, region.block(at.x + p.dx, at.y + p.dy, at.z + p.dz));
        case ft::PredicateOp::kNot: return !test(region, ft::kPredicates[p.a], at);
        case ft::PredicateOp::kAllOf:
            if (!region.pay(p.b)) return false;
            for (u32 i = p.a; i < p.a + p.b; ++i)
                if (!test(region, ft::kPredicates[ft::kPredicateLists[i]], at)) return false;
            return true;
        case ft::PredicateOp::kAnyOf:
            if (!region.pay(p.b)) return false;
            for (u32 i = p.a; i < p.a + p.b; ++i)
                if (test(region, ft::kPredicates[ft::kPredicateLists[i]], at)) return true;
            return false;
        case ft::PredicateOp::kInsideWorld: return !region.outside_height(at.y + p.dy);
        case ft::PredicateOp::kVolume: {
            const ft::Predicate& match = ft::kPredicates[p.a];
            // (A box holds 35 937 places at the most, and what is asked of each may be another box.)
            if (!region.pay((p.to[0] - p.dx + 1) * (p.to[1] - p.dy + 1) * (p.to[2] - p.dz + 1))) return false;
            for (i32 x = p.dx; x <= p.to[0]; ++x)
                for (i32 z = p.dz; z <= p.to[2]; ++z)
                    for (i32 y = p.dy; y <= p.to[1]; ++y)
                        if (!test(region, match, {at.x + x, at.y + y, at.z + z})) return false;
            return true;
        }
        case ft::PredicateOp::kWouldSurvive:
            return survives(region, ft::kSurvive[p.a], p.b, at.x + p.dx, at.y + p.dy, at.z + p.dz);
        case ft::PredicateOp::kBiomeIn:  // MatchingBiomesPredicate: "level.getBiome(pos)"
            return base::BitView{&ft::kPredicateBiomes[p.a], p.b}.has(region.biome(at.x, at.y, at.z));
        case ft::PredicateOp::kUnobstructed:  // "level.isUnobstructed(null, Shapes.block().move(pos))"
            return region.unobstructed(at.x, at.y, at.z);
        case ft::PredicateOp::kHeightRange: {
            // HeightRangePredicate: its anchors in the world it is asked in (WorldGenerationContext.of).
            const settings::Preset& preset = region.world().preset();
            return at.y >= resolve(static_cast<ft::Anchor>(p.to[0]), static_cast<i32>(p.a), preset) &&
                   at.y <= resolve(static_cast<ft::Anchor>(p.to[1]), static_cast<i32>(p.b), preset);
        }
    }
    return false;
}

// The modifiers that make one place of a place, or none: `at` is where it is moved to.
Decorator::Carried Decorator::carry(const ft::Modifier& m, FeatureRandom& random, Pos& at, const Top* top) {
    Region& region = region_;
    const auto on = [](bool yes) { return yes ? Carried::kOn : Carried::kGone; };
    switch (m.op) {
        case ft::ModifierOp::kInSquare: {
            const i32 x = random.next_int(16) + at.x;
            const i32 z = random.next_int(16) + at.z;
            at = {x, at.y, z};
            return Carried::kOn;
        }
        case ft::ModifierOp::kHeightRange: at.y = sample(ft::kHeights[m.a], random, region.world().preset()); return Carried::kOn;
        case ft::ModifierOp::kHeightmap:
            at.y = region.height(static_cast<u32>(m.a), at.x, at.z);
            return on(at.y > region.min_y());
        case ft::ModifierOp::kBiome: {
            // (Within a feature there is none, and vanilla throws: "Tried to biome check an unregistered feature, or a feature
            // that should not restrict the biome".)
            if (UNLIKELY(!top)) return region.stop(), Carried::kGone;
            const u32 biome = region.biome(at.x, at.y, at.z);
            return on(order_.has(biome, top->step, top->index));  // hasFeature
        }
        case ft::ModifierOp::kRarityFilter: return on(random.next_float() < 1.0f / static_cast<float>(m.a));
        case ft::ModifierOp::kRandomChance: return on(random.next_float() < m.f);
        case ft::ModifierOp::kBlockPredicateFilter: return on(test(region, ft::kPredicates[m.a], at));
        case ft::ModifierOp::kOffset: {
            const i32 x = sample(ft::kInts[m.a], random);
            const i32 y = sample(ft::kInts[m.b], random);
            const i32 z = sample(ft::kInts[m.c], random);
            at = {at.x + x, at.y + y, at.z + z};
            return Carried::kOn;
        }
        case ft::ModifierOp::kEnvironmentScan: {
            const ft::Predicate& target = ft::kPredicates[m.a];
            const ft::Predicate& allowed = ft::kPredicates[m.b];
            if (!test(region, allowed, at)) return Carried::kGone;
            for (u32 i = 0; i < m.d; ++i) {
                if (test(region, target, at)) return Carried::kOn;
                at.y += m.flags & 1 ? 1 : -1;
                if (region.outside_height(at.y)) return Carried::kGone;
                if (!test(region, allowed, at)) break;
            }
            return on(test(region, target, at));
        }
        case ft::ModifierOp::kSurfaceWaterDepthFilter: {
            const i32 floor = region.height(hm::kOceanFloor, at.x, at.z);
            const i32 surface = region.height(hm::kWorldSurface, at.x, at.z);
            return on(surface - floor <= m.a);
        }
        case ft::ModifierOp::kSurfaceRelativeThresholdFilter: {
            // (Where no bound is written it is an int's own, and the sum wraps as Java's does.)
            const i32 surface = region.height(static_cast<u32>(m.a), at.x, at.z);
            return on(java_add(surface, m.b) <= at.y && at.y <= java_add(surface, m.c));
        }
        default: return Carried::kMany;
    }
}

void Decorator::modify(const ft::Modifier& m, FeatureRandom& random, Pos at, const Top* top, std::vector<Pos>& out) {
    Region& region = region_;
    // (Intrinsic to all that repeat: "IntStream.range(0, count).mapToObj(_ -> origin)", of a number that may be any.)
    const auto repeat = [&](i32 count) {
        if (count <= 0 || !region.pay(kPlace * count)) return;
        out.insert(out.end(), static_cast<usize>(count), at);
    };
    Pos to = at;
    if (const Carried carried = carry(m, random, to, top); carried != Carried::kMany) {
        if (carried == Carried::kOn) out.push_back(to);
        return;
    }
    switch (m.op) {
        case ft::ModifierOp::kCount: {
            return repeat(sample(ft::kInts[m.a], random));
        }
        case ft::ModifierOp::kNoiseThresholdCount: {
            const double noise =
                static_cast<double>(biome_info_noise(static_cast<double>(at.x) / 200.0, static_cast<double>(at.z) / 200.0));
            return repeat(noise < ft::kDoubles[m.d] ? m.a : m.b);
        }
        case ft::ModifierOp::kNoiseBasedCount: {
            const double factor = ft::kDoubles[m.d], offset = ft::kDoubles[m.d + 1];
            const double noise = noise_far_out(static_cast<double>(at.x) / factor, static_cast<double>(at.z) / factor);
            return repeat(proto::java_int(std::ceil((noise + offset) * static_cast<double>(m.a))));
        }
        case ft::ModifierOp::kCuboid: {
            const i32 height = sample(ft::kInts[m.b], random);
            const i32 width = sample(ft::kInts[m.a], random);
            const i32 length = sample(ft::kInts[m.a], random);
            const bool edges = m.flags & 1, inside = m.flags & 2;
            if (!region.pay(kPlace * (width + 1) * (height + 1) * (length + 1))) return;
            for (i32 x = 0; x <= width; ++x)
                for (i32 y = 0; y <= height; ++y)
                    for (i32 z = 0; z <= length; ++z) {
                        const bool on_x = x == 0 || x == width, on_y = y == 0 || y == height, on_z = z == 0 || z == length;
                        if (!edges && ((on_x && on_y) || (on_z && on_y) || (on_x && on_z))) continue;
                        if (!inside && !(on_x || on_y || on_z)) continue;
                        out.push_back({at.x + x, at.y + y, at.z + z});
                    }
            return;
        }
        case ft::ModifierOp::kRandomlySelected:  // Util.getRandom
            modify(ft::kModifiers[static_cast<u32>(m.a) + static_cast<u32>(random.next_int(m.b))], random, at, top, out);
            return;
        case ft::ModifierOp::kCountOnEveryLayer: {
            // CountOnEveryLayerPlacement: so many places on the topmost floor of their columns, then on the
            // floor under that, and so on down while any column had one. (The count is drawn before every
            // place and once more at the end of a layer: "i < count.sample(random)".)
            const auto empty = [](u16 state) {
                const u32 block = world::block_of(state);
                return world::is_air(state) || block == world::block_of(blk::kWater) || block == world::block_of(blk::kLava);
            };
            for (i32 layer = 0;; ++layer) {
                bool found_any = false;
                for (i32 i = 0; i < sample(ft::kInts[m.a], random); ++i) {
                    const i32 x = random.next_int(16) + at.x;
                    const i32 z = random.next_int(16) + at.z;
                    // findOnGroundYPosition: the layer-th block, from the top, that is empty over one that is not.
                    if (!region.pay(region.height(hm::kMotionBlocking, x, z) - region.min_y())) return;
                    i32 floors = 0;
                    u16 current = region.block(x, region.height(hm::kMotionBlocking, x, z), z);
                    for (i32 y = region.height(hm::kMotionBlocking, x, z); y >= region.min_y() + 1; --y) {
                        const u16 below = region.block(x, y - 1, z);
                        if (!empty(below) && empty(current) && world::block_of(below) != world::block_of(blk::kBedrock)) {
                            if (floors == layer) {
                                out.push_back({x, y, z});
                                found_any = true;
                                break;
                            }
                            ++floors;
                        }
                        current = below;
                    }
                }
                if (!found_any) return;
            }
        }
        case ft::ModifierOp::kFixedPlacement:
            if (!region.pay(m.b)) return;
            for (i32 i = 0; i < m.b; ++i) {
                const i32* p = ft::kFixedPositions[m.a + i];
                if (p[0] >> 4 == at.x >> 4 && p[2] >> 4 == at.z >> 4) out.push_back({p[0], p[1], p[2]});
            }
            return;
        default: DCHECK(false);  // (carry's)
    }
}

bool Decorator::place(u32 placed_at, FeatureRandom& random, Pos origin, const Top* top) {
    const ft::Placed& placed = ft::kPlaced[placed_at];
    const bool record = record_ != nullptr && top != nullptr;
    const auto feature = [&](Pos at) {
        if (record) {
            record_->push_back(at);
            return true;
        }
        return place_feature(placed.feature, random, at);
    };
    if (placed.modifiers == 0) return feature(origin);
    FeatureWork& w = work_;
    // A feature placed here may place others the same way: each works above what its caller left.
    const usize waiting = w.waiting.size(), made = w.made.size();
    bool any = false;
    w.waiting.push_back(origin);
    w.waiting_at.push_back(0);
    while (w.waiting.size() > waiting) {
        if (UNLIKELY(!region_.pay(1))) {  // (Region::Share: it has cost all it may)
            w.waiting.resize(waiting), w.waiting_at.resize(waiting);
            break;
        }
        Pos at = w.waiting.back();
        u32 index = w.waiting_at.back();
        w.waiting.pop_back();
        w.waiting_at.pop_back();
        // What one place is made of goes on at once - it is the next in line -, up to a modifier that makes several.
        Carried carried = Carried::kOn;
        while (index < placed.modifiers &&
               (carried = carry(ft::kModifiers[placed.first + index], random, at, top)) == Carried::kOn)
            ++index;
        if (carried == Carried::kGone) continue;
        if (index == placed.modifiers) {
            any |= feature(at);
            continue;
        }
        modify(ft::kModifiers[placed.first + index], random, at, top, w.made);
        if (index + 1 < placed.modifiers) {
            for (usize i = w.made.size(); i-- > made;) {
                w.waiting.push_back(w.made[i]);
                w.waiting_at.push_back(static_cast<u16>(index + 1));
            }
        } else {
            const usize end = w.made.size();
            for (usize i = made; i < end && !region_.spent(); ++i) {
                const Pos next = w.made[i];
                any |= feature(next);
            }
        }
        w.made.resize(made);
    }
    return any;
}

bool Decorator::place_feature(u32 feature, FeatureRandom& random, Pos at) {
    const ft::Feature& f = ft::kFeatures[feature];
    switch (f.type) {
        case ft::FeatureType::kUnported: return false;
        case ft::FeatureType::kNoOp: return true;
        case ft::FeatureType::kRandomSelector:
            if (!region_.pay(f.b)) return false;
            for (u32 i = f.a; i < f.a + f.b; ++i)
                if (random.next_float() < ft::kChances[i].chance) return place(ft::kChances[i].placed, random, at, nullptr);
            return place(f.c, random, at, nullptr);
        case ft::FeatureType::kSimpleRandomSelector:
            if (UNLIKELY(f.b == 0)) return region_.stop(), false;  // (a tag that nothing is in: "bound must be positive")
            return place(ft::kPlacedLists[f.a + static_cast<u32>(random.next_int(static_cast<i32>(f.b)))], random, at, nullptr);
        case ft::FeatureType::kWeightedRandomSelector:
            if (f.c == 0 || !region_.pay(f.b)) return false;  // (WeightedList.getRandom: of no weight there is none)
            return place(pick(ft::kWeighted, f.a, f.b, static_cast<i32>(f.c), random), random, at, nullptr);
        case ft::FeatureType::kRandomBooleanSelector: return place(random.next_boolean() ? f.a : f.b, random, at, nullptr);
        case ft::FeatureType::kSequence:
            for (u32 i = f.a; i < f.a + f.b; ++i)
                if (!place(ft::kPlacedLists[i], random, at, nullptr) || region_.spent()) return false;
            return true;
        case ft::FeatureType::kOverlay: {
            bool any = false;
            for (u32 i = f.a; i < f.a + f.b && !region_.spent(); ++i) any |= place(ft::kPlacedLists[i], random, at, nullptr);
            return any;
        }
        case ft::FeatureType::kOre: return place_ore(ft::kOres[f.a], random, at);
        case ft::FeatureType::kDisk: return place_disk(ft::kDisks[f.a], random, at);
        case ft::FeatureType::kUnderwaterMagma: return place_underwater_magma(ft::kMagmas[f.a], random, at);
        case ft::FeatureType::kBlockBlob: return place_block_blob(static_cast<u16>(f.a), ft::kPredicates[f.b], random, at);
        case ft::FeatureType::kSpring: return place_spring(ft::kSprings[f.a], at);
        case ft::FeatureType::kLake: return place_lake(ft::kLakes[f.a], random, at);
        case ft::FeatureType::kBlueIce: return place_blue_ice(random, at);
        case ft::FeatureType::kSpike:
            return place_spike(static_cast<u16>(f.a), ft::kPredicates[f.b], ft::kPredicates[f.c], random, at);
        case ft::FeatureType::kIceberg: return place_iceberg(static_cast<u16>(f.a), random, at);
        case ft::FeatureType::kFreezeTopLayer: return place_freeze_top_layer(at);
        case ft::FeatureType::kSimpleBlock: return place_simple_block(f, random, at);
        case ft::FeatureType::kBlockColumn: return place_block_column(ft::kColumns[f.a], random, at);
        case ft::FeatureType::kBamboo: return place_bamboo(ft::kBamboos[f.a], random, at);
        case ft::FeatureType::kVines: return place_vines(f.a, at);
        case ft::FeatureType::kBlockPile: return place_block_pile(ft::kProviders[f.a], random, at);
        case ft::FeatureType::kHugeFungus: return place_huge_fungus(ft::kFungi[f.a], random, at);
        case ft::FeatureType::kCoralTree: return place_coral_tree(f.a, random, at);
        case ft::FeatureType::kCoralClaw: return place_coral_claw(f.a, random, at);
        case ft::FeatureType::kHugeBrownMushroom: return place_huge_mushroom(ft::kMushrooms[f.a], false, random, at);
        case ft::FeatureType::kHugeRedMushroom: return place_huge_mushroom(ft::kMushrooms[f.a], true, random, at);
        case ft::FeatureType::kTree: return place_tree(ft::kTrees[f.a], random, at);
        case ft::FeatureType::kFallenTree: return place_fallen_tree(ft::kFallenTrees[f.a], random, at);
        case ft::FeatureType::kVegetationPatch: return place_vegetation_patch(ft::kPatches[f.a], random, at);
        case ft::FeatureType::kRootSystem: return place_root_system(ft::kRootSystems[f.a], random, at);
        case ft::FeatureType::kSpeleothem: return place_speleothem(ft::kSpeleothems[f.a], random, at);
        case ft::FeatureType::kSpeleothemCluster: return place_speleothem_cluster(ft::kSpeleothemClusters[f.a], random, at);
        case ft::FeatureType::kLargeDripstone: return place_large_dripstone(ft::kLargeDripstones[f.a], random, at);
        case ft::FeatureType::kGeode: return place_geode(ft::kGeodes[f.a], random, at);
        case ft::FeatureType::kMultifaceGrowth: return place_multiface_growth(ft::kMultifaces[f.a], random, at);
        case ft::FeatureType::kSculkPatch: return place_sculk_patch(ft::kSculkPatches[f.a], random, at);
        case ft::FeatureType::kMonsterRoom: return place_monster_room(random, at);
        case ft::FeatureType::kTemplate: return place_template(ft::kTemplateFeatures[f.a], random, at);
        case ft::FeatureType::kFossil: return place_fossil(ft::kFossils[f.a], random, at);
        case ft::FeatureType::kDelta: return place_delta(ft::kDeltas[f.a], random, at);
        case ft::FeatureType::kReplaceBlobs:
            return place_replace_blobs(static_cast<u16>(f.a), static_cast<u16>(f.b), ft::kInts[f.c], random, at);
        case ft::FeatureType::kScatteredOre: return place_scattered_ore(ft::kOres[f.a], random, at);
        case ft::FeatureType::kNeighborSpread: return place_neighbor_spread(ft::kNeighborSpreads[f.a], random, at);
        case ft::FeatureType::kPillar: return place_pillar(ft::kPillars[f.a], random, at);
        case ft::FeatureType::kPatchySquare: return place_patchy_square(ft::kPatchySquares[f.a], random, at);
        case ft::FeatureType::kColumnCluster: return place_column_cluster(ft::kColumnClusters[f.a], random, at);
        case ft::FeatureType::kEndIsland: return place_end_island(random, at);
        case ft::FeatureType::kEndGateway:
            return place_end_gateway(f.a & 1 ? ft::kFixedPositions[f.b] : nullptr, (f.a & 2) != 0, at);
        case ft::FeatureType::kEndSpike: return place_end_spike(f, random, at);
        case ft::FeatureType::kChorusPlant: return place_chorus_plant(f.a, static_cast<u16>(f.b), random, at);
        case ft::FeatureType::kEndPlatform: return place_end_platform(at);
        case ft::FeatureType::kEndPodium: return place_end_podium(f.a != 0, at);
        case ft::FeatureType::kBonusChest: return place_bonus_chest(random, at);
        case ft::FeatureType::kVoidStartPlatform: return place_void_start_platform(at);
        case ft::FeatureType::kFillLayer: return place_fill_layer(static_cast<i32>(f.a), static_cast<u16>(f.b), at);
        case ft::FeatureType::kReplaceBlock: return place_replacement(f.a, f.b, random, at);
    }
    return false;
}

namespace {

// The rows along z of the largest box an ore lies in: of one of 64, 26 blocks wide and 14 high.
constexpr i32 kOreRows = 26 * 14;

// Mth.ceil(float)
i32 ceil_int(float v) {
    const i32 truncated = static_cast<i32>(v);
    return v > static_cast<float>(truncated) ? truncated + 1 : truncated;
}

// What an ore of so many spheres has of each whatever its place: how far along its line it lies, and how much it swells there.
struct OreLine {
    static constexpr i32 kMost = 64;
    double along[kMost], swell[kMost];
};
const OreLine& ore_line(i32 size) {
    static const std::vector<OreLine> all = [] {
        std::vector<OreLine> made(OreLine::kMost + 1);
        for (i32 of = 1; of <= OreLine::kMost; ++of)
            for (i32 i = 0; i < of; ++i) {
                const float step = static_cast<float>(i) / static_cast<float>(of);
                OreLine& line = made[static_cast<usize>(of)];
                line.along[i] = static_cast<double>(step);
                line.swell[i] = static_cast<double>(phys::mth_sin(static_cast<double>(3.1415927f * step)) + 1.0f);
            }
        return made;
    }();
    return all[static_cast<usize>(size)];
}

// A sphere of an ore is no more than four and a half blocks from its middle to its end: a dozen blocks across.
constexpr i32 kOreAcross = 12;
// ((from + k + 0.5 - middle) / r) squared, of so many blocks in a row.
ALWAYS_INLINE void squares(double* to, i32 from, i32 n, double middle, double r) {
    const __m256d half = _mm256_set1_pd(0.5), m = _mm256_set1_pd(middle), by = _mm256_set1_pd(r);
    for (i32 k = 0; k < n; k += 4) {
        const __m256d at = _mm256_add_pd(_mm256_set1_pd(static_cast<double>(from + k)), _mm256_setr_pd(0.0, 1.0, 2.0, 3.0));
        const __m256d d = _mm256_div_pd(_mm256_sub_pd(_mm256_add_pd(at, half), m), by);
        _mm256_store_pd(to + k, _mm256_mul_pd(d, d));
    }
}

// Whether all an ore asks of a block is which state it is.
bool ore_by_states(const ft::Ore& ore) {
    for (u32 t = ore.first; t < static_cast<u32>(ore.first) + ore.targets; ++t)
        if (ft::kRules[ft::kOreTargets[t].rule].op != ft::RuleOp::kStateIn) return false;
    return true;
}

struct Spheres {
    const double *x, *y, *z, *r;  // (a radius under nothing: it lies within another)
    i32 count;
};

// The blocks of the spheres together, laid by rows along x, which lie side by side in a section.
bool lay_ore(Region& region, const ft::Ore& ore, const Spheres& spheres, Region::Pos start, i32 size_xz, i32 size_y) {
    u32 rows[kOreRows];  // a bit a block along x, by y * size_xz + z
    std::fill_n(rows, size_xz * size_y, 0u);
    const __m256d one = _mm256_set1_pd(1.0);
    for (i32 i = 0; i < spheres.count; ++i) {
        const double r = spheres.r[i];
        if (r < 0.0) continue;
        const double xx = spheres.x[i], yy = spheres.y[i], zz = spheres.z[i];
        const i32 x_min = std::max(floor_int(xx - r), start.x), y_min = std::max(floor_int(yy - r), start.y),
                  z_min = std::max(floor_int(zz - r), start.z);
        const i32 x_max = std::max(floor_int(xx + r), x_min), y_max = std::max(floor_int(yy + r), y_min),
                  z_max = std::max(floor_int(zz + r), z_min);
        const i32 count = x_max - x_min + 1;
        DCHECK(x_max < start.x + size_xz && y_max < start.y + size_y && z_max < start.z + size_xz && count <= kOreAcross);
        alignas(32) double along[kOreAcross], up[kOreAcross], across[kOreAcross], so_far[kOreAcross];
        squares(along, x_min, count, xx, r);
        squares(up, y_min, y_max - y_min + 1, yy, r);
        squares(across, z_min, z_max - z_min + 1, zz, r);
        const i32 y_low = std::max(y_min, region.min_y()), y_high = std::min(y_max, region.min_y() + region.world_height() - 1);
        for (i32 y = y_low; y <= y_high; ++y) {
            for (i32 k = 0; k < count; k += 4)
                _mm256_store_pd(so_far + k, _mm256_add_pd(_mm256_load_pd(along + k), _mm256_set1_pd(up[y - y_min])));
            for (i32 z = z_min; z <= z_max; ++z) {
                const __m256d last = _mm256_set1_pd(across[z - z_min]);
                u32 inside = 0;
                for (i32 k = 0; k < count; k += 4)
                    inside |= static_cast<u32>(_mm256_movemask_pd(
                                  _mm256_cmp_pd(_mm256_add_pd(_mm256_load_pd(so_far + k), last), one, _CMP_NGE_UQ)))
                              << k;
                rows[(y - start.y) * size_xz + (z - start.z)] |= (inside & ((1u << count) - 1)) << (x_min - start.x);
            }
        }
    }
    const auto becomes = [&](u16 state) {
        for (u32 t = ore.first; t < static_cast<u32>(ore.first) + ore.targets; ++t)
            if (in_state_set(static_cast<u32>(ft::kRules[ft::kOreTargets[t].rule].a), state))
                return u32{ft::kOreTargets[t].state};
        return Region::kStays;
    };
    u32 placed = 0;
    for (i32 y = 0; y < size_y; ++y)
        for (i32 z = 0; z < size_xz; ++z)
            if (const u32 run = rows[y * size_xz + z])
                placed += region.replace_row(start.x, start.y + y, start.z + z, run, becomes);
    return placed > 0;
}

}  // namespace

// OreFeature.place and doPlace: a blob of ore along a line through the origin - a string of
// spheres, each a random size, the middle ones larger - laid into whatever its targets say it may
// replace. It reads and writes the sections themselves (BulkSectionAccess): no heightmap moves.
//
// (A chunk has two hundred of these, and they were two fifths of what decorating it costs: an ore for which nothing more is
// drawn is laid by rows (lay_ore); of the others four blocks along z are looked at at a time, and of all of them four
// spheres. What is drawn is drawn block by block - x, then y, then z -, as vanilla has it.)
bool Decorator::place_ore(const ft::Ore& ore, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    const i32 size = ore.size;
    DCHECK(size <= OreLine::kMost);
    const float dir = random.next_float() * 3.1415927f;
    const float spread_xy = static_cast<float>(size) / 8.0f;
    const i32 max_radius = ceil_int((static_cast<float>(size) / 16.0f * 2.0f + 1.0f) / 2.0f);
    const i32 first_y = random.next_int(3), second_y = random.next_int(3);
    const i32 x_start = origin.x - ceil_int(spread_xy) - max_radius;
    const i32 y_start = origin.y - 2 - max_radius;
    const i32 z_start = origin.z - ceil_int(spread_xy) - max_radius;
    const i32 size_xz = 2 * (ceil_int(spread_xy) + max_radius), size_y = 2 * (2 + max_radius);
    if (!region.pay(size_xz * size_y * size_xz / 4 * i64{ore.targets})) return false;
    // Only where the box the blob lies in reaches down to the ground somewhere.
    if (y_start > region.highest_floor()) return false;
    bool buried = false;
    for (i32 x = x_start; x <= x_start + size_xz && !buried; ++x)
        for (i32 z = z_start; z <= z_start + size_xz && !buried; ++z)
            buried = y_start <= region.height(world::heightmap::kOceanFloorWg, x, z);
    if (!buried) return false;
    const double sine = jmath::sin(static_cast<double>(dir)), cosine = jmath::cos(static_cast<double>(dir));
    const double x0 = static_cast<double>(origin.x) + sine * static_cast<double>(spread_xy);
    const double x1 = static_cast<double>(origin.x) - sine * static_cast<double>(spread_xy);
    const double z0 = static_cast<double>(origin.z) + cosine * static_cast<double>(spread_xy);
    const double z1 = static_cast<double>(origin.z) - cosine * static_cast<double>(spread_xy);
    const double y0 = static_cast<double>(origin.y + first_y - 2);
    const double y1 = static_cast<double>(origin.y + second_y - 2);

    alignas(32) double sx[OreLine::kMost], sy[OreLine::kMost], sz[OreLine::kMost], sr[OreLine::kMost];
    const OreLine& line = ore_line(size);
    for (i32 i = 0; i < size; ++i) {
        sx[i] = lerp(line.along[i], x0, x1);
        sy[i] = lerp(line.along[i], y0, y1);
        sz[i] = lerp(line.along[i], z0, z1);
        const double ss = random.next_double() * static_cast<double>(size) / 16.0;
        sr[i] = (line.swell[i] * ss + 1.0) / 2.0;
    }
    for (i32 i = size; i % 4 != 0; ++i) sx[i] = sy[i] = sz[i] = 0.0, sr[i] = -1.0;
    // A sphere that lies wholly within another is not gone through: each is held against those behind it, until it is
    // found to lie in one itself.
    const __m256d nothing = _mm256_setzero_pd(), one = _mm256_set1_pd(1.0);
    for (i32 i = 0; i < size - 1; ++i) {
        if (sr[i] <= 0.0) continue;
        const __m256d x = _mm256_set1_pd(sx[i]), y = _mm256_set1_pd(sy[i]), z = _mm256_set1_pd(sz[i]), r = _mm256_set1_pd(sr[i]);
        for (i32 k = (i + 1) & ~3; k < size; k += 4) {
            const __m256d dx = _mm256_sub_pd(x, _mm256_load_pd(sx + k)), dy = _mm256_sub_pd(y, _mm256_load_pd(sy + k));
            const __m256d dz = _mm256_sub_pd(z, _mm256_load_pd(sz + k)), other = _mm256_load_pd(sr + k);
            const __m256d dr = _mm256_sub_pd(r, other);
            const __m256d apart =
                _mm256_add_pd(_mm256_add_pd(_mm256_mul_pd(dx, dx), _mm256_mul_pd(dy, dy)), _mm256_mul_pd(dz, dz));
            const __m256d within = _mm256_cmp_pd(_mm256_mul_pd(dr, dr), apart, _CMP_GT_OQ);
            u32 hit = static_cast<u32>(_mm256_movemask_pd(_mm256_and_pd(within, _mm256_cmp_pd(other, nothing, _CMP_GT_OQ))));
            if (k <= i) hit &= ~((2u << (i - k)) - 1);
            if (!hit) continue;
            const u32 larger = static_cast<u32>(_mm256_movemask_pd(_mm256_cmp_pd(dr, nothing, _CMP_GT_OQ)));
            const u32 ends = hit & ~larger;
            u32 gone = hit & larger;
            if (ends) gone &= (ends & (~ends + 1)) - 1;
            for (; gone; gone &= gone - 1) sr[k + std::countr_zero(gone)] = -1.0;
            if (ends) {
                sr[i] = -1.0;
                break;
            }
        }
    }

    // An ore nothing more is drawn for - most are - is what its spheres cover together, in whatever order they are gone through.
    DCHECK(size_xz <= 32 && size_xz * size_y <= kOreRows);
    if (ore.discard_chance_on_air_exposure <= 0.0f && ore_by_states(ore) && !region.logged()) {
        const Pos start{x_start, y_start, z_start};
        return lay_ore(region, ore, Spheres{sx, sy, sz, sr, size}, start, size_xz, size_y);
    }
    i32 placed = 0;
    // What has been looked at: a bit a block along z, a word a row. (Vanilla numbers the blocks of the box in a BitSet; no
    // block of a sphere lies beyond the box, so each has a number of its own there.)
    u32 tested[kOreRows];
    std::fill_n(tested, size_xz * size_y, 0u);
    const float discard = ore.discard_chance_on_air_exposure;
    for (i32 i = 0; i < size; ++i) {
        const double r = sr[i];
        if (r < 0.0) continue;
        const double xx = sx[i], yy = sy[i], zz = sz[i];
        const i32 x_min = std::max(floor_int(xx - r), x_start), y_min = std::max(floor_int(yy - r), y_start),
                  z_min = std::max(floor_int(zz - r), z_start);
        const i32 x_max = std::max(floor_int(xx + r), x_min), y_max = std::max(floor_int(yy + r), y_min),
                  z_max = std::max(floor_int(zz + r), z_min);
        DCHECK(x_max < x_start + size_xz && y_max < y_start + size_y && z_max < z_start + size_xz);
        // How far each layer and each row is from the middle, squared.
        alignas(32) double up[kOreAcross], across[kOreAcross];
        const i32 count = z_max - z_min + 1;
        DCHECK(count <= kOreAcross && y_max - y_min < kOreAcross);
        squares(up, y_min, y_max - y_min + 1, yy, r);
        squares(across, z_min, count, zz, r);
        const i32 y_low = std::max(y_min, region.min_y()), y_high = std::min(y_max, region.min_y() + region.world_height() - 1);
        for (i32 x = x_min; x <= x_max; ++x) {
            const double xd = (static_cast<double>(x) + 0.5 - xx) / r;
            if (xd * xd >= 1.0) continue;
            for (i32 y = y_low; y <= y_high; ++y) {
                const double so_far = xd * xd + up[y - y_min];
                if (so_far >= 1.0) continue;
                u32 inside = 0;
                for (i32 k = 0; k < count; k += 4)
                    inside |= static_cast<u32>(_mm256_movemask_pd(_mm256_cmp_pd(
                                  _mm256_add_pd(_mm256_set1_pd(so_far), _mm256_load_pd(across + k)), one, _CMP_NGE_UQ)))
                              << k;
                inside &= (1u << count) - 1;
                u32& row = tested[(x - x_start) * size_y + (y - y_start)];
                u32 fresh = (inside << (z_min - z_start)) & ~row;
                row |= fresh;
                for (; fresh; fresh &= fresh - 1) {
                    const i32 z = z_start + std::countr_zero(fresh);
                    if (!region.can_write(x, z)) continue;
                    const u16 state = region.raw(x, y, z);
                    for (u32 t = ore.first; t < static_cast<u32>(ore.first) + ore.targets; ++t) {
                        // AbstractOreFeature.canPlaceOre: the target's test; then, for an ore that shuns the
                        // open, a draw - and failing that, no air on any of its six sides.
                        if (!rule_holds(ft::kRules[ft::kOreTargets[t].rule], state, y, random)) continue;
                        bool can = true;
                        if (discard > 0.0f && (discard >= 1.0f || random.next_float() < discard)) {
                            can = !(world::is_air(region.raw(x, y - 1, z)) || world::is_air(region.raw(x, y + 1, z)) ||
                                    world::is_air(region.raw(x, y, z - 1)) || world::is_air(region.raw(x, y, z + 1)) ||
                                    world::is_air(region.raw(x - 1, y, z)) || world::is_air(region.raw(x + 1, y, z)));
                        }
                        if (!can) continue;
                        region.put_raw(x, y, z, ft::kOreTargets[t].state);
                        ++placed;
                        break;
                    }
                }
            }
        }
    }
    return placed > 0;
}

// ---------------------------------------------------------------------------- what the features share

namespace {

// state.is(Blocks.WATER), state.is(Blocks.SNOW): any state of the block.
bool is_water(u16 state) { return world::block_of(state) == world::block_of(blk::kWater); }
bool is_snow_layer(u16 state) { return world::block_of(state) == world::block_of(blk::kSnow); }

// FluidTags.WATER: water, running or not.
constexpr u32 kWaterFamily = proto::gen::fluid::kFamily[proto::gen::fluid::kWater];

// Biome.shouldFreeze(level, pos, false): cold, and a source of water in a block of water.
bool should_freeze(Region& region, u16 biome, i32 x, i32 y, i32 z) {
    if (warm_enough_to_rain(biome, x, y, z, region.sea_level())) return false;
    if (region.outside_height(y) || region.block_light(x, y, z) >= 10) return false;
    const u16 state = region.block(x, y, z);
    return world::holds_water_source(state) && is_water(state);
}

// Biome.shouldSnow: snow falls there, and a layer of it can lie on what is below.
bool should_snow(Region& region, u16 biome, i32 x, i32 y, i32 z) {
    if (!has_precipitation(biome) || warm_enough_to_rain(biome, x, y, z, region.sea_level())) return false;
    if (region.outside_height(y) || region.block_light(x, y, z) >= 10) return false;
    const u16 state = region.block(x, y, z);
    if (!world::is_air(state) && !is_snow_layer(state)) return false;
    return in_state_set(ft::kSetSnowSurvivesOn, region.block(x, y - 1, z));
}

}  // namespace

// The noises of the state providers that go by one (NoiseBasedStateProvider): made of a fixed seed, so
// the same in every world - laid out once as the layers they are.
struct FlowerNoises {
    std::vector<Layer> layers;  // by ft::kProviderLayers

    FlowerNoises() : layers(std::size(ft::kProviderLayers)) {
        for (usize i = 0; i < layers.size(); ++i) {
            const ft::ProviderLayer& from = ft::kProviderLayers[i];
            Layer& made = layers[i];
            made.noise.offset_x = from.offsets[0];
            made.noise.offset_y = from.offsets[1];
            made.noise.offset_z = from.offsets[2];
            made.noise.fudge_y_scale = 0.0;
            std::copy(std::begin(from.perms), std::end(from.perms), made.noise.perms);
            made.noise.pair_up();
            made.frequency = from.frequency;
            made.amplitude = from.amplitude;
        }
    }
    Noise of(u32 first, u32 count) const { return {&layers[first], count, false}; }
};
std::shared_ptr<const FlowerNoises> make_flower_noises() { return std::make_shared<const FlowerNoises>(); }

namespace {

// NoiseProvider.getRandomState(states, noiseValue): which of so many states a noise value picks.
u32 by_noise(float noise_value, u32 count) {
    const float v = (1.0f + noise_value) / 2.0f;
    const float placement = v >= 0.0f ? std::min(v, 0.9999f) : 0.0f;  // (what is no number is the first: "(int) NaN" is nought)
    return static_cast<u32>(static_cast<i32>(placement * static_cast<float>(count)));
}

// Mth.clampedMap
double clamped_map(double value, double from_min, double from_max, double to_min, double to_max) {
    const double factor = (value - from_min) / (from_max - from_min);
    if (factor < 0.0) return to_min;
    if (factor > 1.0) return to_max;
    return lerp(factor, to_min, to_max);
}

}  // namespace

// NoiseProvider, NoiseThresholdProvider, DualNoiseProvider: the flowers of a field go by where they are.
u16 Decorator::noise_state(const ft::NoiseProvider& p, FeatureRandom& random, Pos at) {
    if (!region_.pay(p.layers + i64{p.slow_layers} * (1 + std::max(p.variety_max, 0)))) return ft::kProviderStates[p.states];
    const FlowerNoises& flowers = *region_.world().generation().flowers;
    const Noise noise = flowers.of(p.noise, p.layers);
    const double scale = static_cast<double>(p.scale);
    // NoiseBasedStateProvider.getNoiseValue
    const float value =
        noise.get(static_cast<double>(at.x) * scale, static_cast<double>(at.y) * scale, static_cast<double>(at.z) * scale);
    switch (p.kind) {
        case ft::NoiseKind::kNoise: return ft::kProviderStates[p.states + by_noise(value, p.state_count)];
        case ft::NoiseKind::kNoiseThreshold: {
            if (static_cast<double>(value) < static_cast<double>(p.threshold))
                return ft::kProviderStates[p.low + static_cast<u32>(random.next_int(static_cast<i32>(p.low_count)))];
            if (random.next_float() < p.high_chance)
                return ft::kProviderStates[p.high + static_cast<u32>(random.next_int(static_cast<i32>(p.high_count)))];
            return p.default_state;
        }
        case ft::NoiseKind::kDualNoise: {
            // A slower noise says how many kinds grow here, and which: each from a place of its own on it.
            const Noise slow = flowers.of(p.slow, p.slow_layers);
            const auto slow_value = [&](i32 x, i32 y, i32 z) {
                return slow.get(static_cast<double>(static_cast<float>(x) * p.slow_scale),
                                static_cast<double>(static_cast<float>(y) * p.slow_scale),
                                static_cast<double>(static_cast<float>(z) * p.slow_scale));
            };
            const double variety_noise = static_cast<double>(slow_value(at.x, at.y, at.z));
            const i32 variety = proto::java_int(clamped_map(variety_noise, -1.0, 1.0, static_cast<double>(p.variety_min),
                                                            static_cast<double>(p.variety_max + 1)));
            u16 possible[65];  // (InclusiveRange.codec(Codec.INT, 1, 64), and one more where the noise is at its most)
            DCHECK(variety <= 65);
            // (A `slow_scale` of 1e38 leaves no number of a place: of a list of none "get(0)" is an exception.)
            if (UNLIKELY(variety < 1)) return region_.stop(), ft::kProviderStates[p.states];
            for (i32 i = 0; i < variety; ++i)
                possible[i] =
                    ft::kProviderStates[p.states + by_noise(slow_value(at.x + i * 54545, at.y, at.z + i * 34234), p.state_count)];
            return possible[by_noise(value, static_cast<u32>(variety))];
        }
    }
    return 0;
}

// BlockStateProvider.getOptionalState: a state, or none (-1).
i32 Decorator::optional_state(const ft::Provider& p, FeatureRandom& random, Pos at) {
    switch (p.op) {
        case ft::ProviderOp::kSimple: return static_cast<i32>(p.a);
        case ft::ProviderOp::kRuleBased:
            if (!region_.pay(p.b)) return -1;
            for (u32 i = p.a; i < p.a + p.b; ++i) {
                const ft::ProviderRule& rule = ft::kProviderRules[i];
                if (!test(region_, ft::kPredicates[rule.predicate], at)) continue;
                const i32 state = optional_state(ft::kProviders[rule.provider], random, at);
                if (state >= 0) return state;
            }
            return p.c ? optional_state(ft::kProviders[p.c - 1], random, at) : -1;
        case ft::ProviderOp::kWeighted:
            if (!region_.pay(p.b / 8)) return -1;
            return static_cast<i32>(pick(ft::kProviderEntries, p.a, p.b, static_cast<i32>(p.c), random));
        case ft::ProviderOp::kRotated: {
            // RotatedBlockProvider: the direction first (Direction.getRandom), then the state it turns.
            const u32 direction = p.d ? p.d - 1 : static_cast<u32>(random.next_int(6));
            const u16 inner = state_of(ft::kProviders[p.a], random, at);
            if (const ft::Rotation* const row = row_of(&ft::kRotations[p.b], p.c, inner)) return row->to[direction];
            return prop::turned_to(inner, direction);  // (what stood there, where the provider had nothing to give)
        }
        case ft::ProviderOp::kRandomizedInt: {
            // RandomizedIntStateProvider: a number is drawn only for a state that has the property.
            const u16 inner = state_of(ft::kProviders[p.a], random, at);
            const ft::IntStates* const row = row_of(&ft::kIntStates[p.b], p.c, inner);
            if (!row) return inner;
            const i64 value = i64{sample(ft::kInts[p.d], random)} - row->min;
            // (StateHolder.setValue: "Cannot set property {} to {} on {}, it is not an allowed value")
            if (UNLIKELY(value < 0 || value >= row->count)) return region_.stop(), inner;
            return ft::kProviderStates[row->first + static_cast<u32>(value)];
        }
        case ft::ProviderOp::kRandomBlock:  // HolderSet.getRandomElement
            return p.b ? ft::kProviderStates[p.a + static_cast<u32>(random.next_int(static_cast<i32>(p.b)))] : -1;
        case ft::ProviderOp::kNoise: return noise_state(ft::kNoiseProviders[p.a], random, at);
        case ft::ProviderOp::kCopyProperties:
            return world::with_properties_of(state_of(ft::kProviders[p.a], random, at), region_.block(at.x, at.y, at.z));
        case ft::ProviderOp::kUnported: break;
    }
    DCHECK(false);  // (a feature with a provider that is not ported is not placed)
    return -1;
}

// BlockStateProvider.getState: where a provider of rules has no state, what is there stays.
u16 Decorator::state_of(const ft::Provider& p, FeatureRandom& random, Pos at) {
    const i32 state = optional_state(p, random, at);
    return state >= 0 ? static_cast<u16>(state) : region_.block(at.x, at.y, at.z);
}

// Feature.markAboveForPostProcessing: the two blocks above, as far as there is no air.
void Decorator::mark_above(i32 x, i32 y, i32 z) {
    for (i32 i = 0; i < 2; ++i) {
        ++y;
        if (world::is_air(region_.block(x, y, z))) return;
        region_.mark_post_process(x, y, z);
    }
}

// What the tables have of a state that is placed so, but how it stays: "instanceof DoublePlantBlock" is two blocks, each half as
// it is where there is no water, then as it is in water (DoublePlantBlock.placeAt).
ft::SimpleBlock simple_block_of(u16 state) {
    namespace kind = proto::gen::block_kind;
    ft::SimpleBlock out{state, 0, {}};
    const u32 its = world::block_info_of(state).kind;
    if (its != kind::kDoublePlant && its != kind::kTallSeagrass && its != kind::kSmallDripleaf && its != kind::kPitcherCrop)
        return out;
    for (u32 i = 0; i < 4; ++i)  // (upper, lower)
        out.halves[i] = prop::with_flag(prop::with(state, prop::Prop::kHalf, i & 1 ? 0 : 1), prop::Prop::kWaterlogged, i >= 2);
    return out;
}

// SimpleBlockFeature: one block of what a provider says, if that could stay there - a plant of two
// blocks with both its halves.
bool Decorator::place_simple_block(const ft::Feature& f, FeatureRandom& random, Pos o) {
    Region& region = region_;
    const i32 made = optional_state(ft::kProviders[f.a], random, o);
    if (made < 0) return false;
    // (Of the jar's features the table has every state that the provider can give. A data pack's have none there.)
    const ft::SimpleBlock* row = nullptr;
    for (u32 i = f.b; i < f.b + (f.c >> 1) && !row; ++i)
        if (ft::kSimpleBlocks[i].state == made) row = &ft::kSimpleBlocks[i];
    ft::SimpleBlock any;
    if (UNLIKELY(!row)) {
        if (!stays_by_rule(region, static_cast<u32>(made), o.x, o.y, o.z)) return false;
        row = &(any = simple_block_of(static_cast<u16>(made)));
    } else if (!survives(region, ft::kSurvive[row->survive], static_cast<u32>(made), o.x, o.y, o.z)) {
        return false;
    }
    if (row->halves[0] | row->halves[1]) {
        const u16 above = region.block(o.x, o.y + 1, o.z);
        // ("Objects.equals(stateToPlace.getFluidState(), aboveState.getFluidState()) && aboveState.canBeReplaced()")
        const bool same_fluid =
            world::fluid_of(static_cast<world::BlockState>(made)) == world::fluid_of(static_cast<world::BlockState>(above));
        if (!world::is_air(above) && !(same_fluid && world::is_replaceable(above))) return false;
        // DoublePlantBlock.placeAt: each half as it is where it stands - in water, or not (copyWaterloggedFrom).
        const auto water_at = [&](i32 y) {
            return world::fluid_family(world::fluid_of(region.block(o.x, y, o.z))) == kWaterFamily;
        };
        region.set_block(o.x, o.y, o.z, row->halves[water_at(o.y) ? 2 : 0], 2);
        region.set_block(o.x, o.y + 1, o.z, row->halves[water_at(o.y + 1) ? 3 : 1], 2);
    } else if (world::block_of(static_cast<u16>(made)) == world::block_of(blk::kPaleMossCarpet)) {
        place_mossy_carpet(region, o);
    } else {
        region.set_block(o.x, o.y, o.z, static_cast<u16>(made), 2);
    }
    if (f.c & 1) region.schedule_tick(o.x, o.y, o.z, world::block_of(region.block(o.x, o.y, o.z)), false);
    return true;
}

// BlockColumnFeature: layers of blocks one after the other in a direction - a cactus with its flower,
// kelp with its tip - as far as the way is free; what does not fit is taken off the layers at one end.
bool Decorator::place_block_column(const ft::Column& column, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    if (!region.pay(column.layers)) return false;
    base::Few<i32, 16> heights(column.layers);
    i32 total = 0;
    for (u32 i = 0; i < column.layers; ++i) {
        heights[i] = sample(ft::kInts[ft::kColumnLayers[column.first + i].height], random);
        total = java_add(total, heights[i]);
    }
    if (total == 0) return false;
    const i32 dx = world::kStepX[column.direction], dy = world::kStepY[column.direction], dz = world::kStepZ[column.direction];
    const ft::Predicate& allowed = ft::kPredicates[column.allowed_placement];
    Pos next{origin.x + dx, origin.y + dy, origin.z + dz};
    for (i32 y = 0; y < total; ++y) {
        if (!region.pay(1)) return false;
        if (!test(region, allowed, next)) {
            // truncate: from the first layer on where the tip counts, else from the last.
            i32 remove = total - y;
            const i32 step = column.prioritize_tip ? 1 : -1;
            for (i32 i = column.prioritize_tip ? 0 : static_cast<i32>(column.layers) - 1;
                 i >= 0 && i < static_cast<i32>(column.layers) && remove > 0; i += step) {
                const i32 from_layer = std::min(heights[i], remove);
                remove -= from_layer;
                heights[i] -= from_layer;
            }
            break;
        }
        next = {next.x + dx, next.y + dy, next.z + dz};
    }
    Pos place = origin;
    for (u32 i = 0; i < column.layers; ++i) {
        const ft::Provider& provider = ft::kProviders[ft::kColumnLayers[column.first + i].provider];
        for (i32 y = 0; y < heights[i]; ++y) {
            if (!region.pay(1)) return false;
            region.set_block(place.x, place.y, place.z, state_of(provider, random, place), 2);
            place = {place.x + dx, place.y + dy, place.z + dz};
        }
    }
    return true;
}

// BambooFeature: a stalk of bamboo with its leaves at the top, and now and then podzol round its foot.
bool Decorator::place_bamboo(const ft::Bamboo& bamboo, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    if (!world::is_air(region.block(origin.x, origin.y, origin.z))) return false;
    if (!survives(region, ft::kSurvive[bamboo.survive], blk::kBamboo, origin.x, origin.y, origin.z)) return true;
    const i32 height = random.next_int(12) + 5;
    if (random.next_float() < bamboo.probability) {
        const i32 r = random.next_int(4) + 1;
        for (i32 x = origin.x - r; x <= origin.x + r; ++x)
            for (i32 z = origin.z - r; z <= origin.z + r; ++z) {
                const i32 xd = x - origin.x, zd = z - origin.z;
                if (xd * xd + zd * zd > r * r) continue;
                const i32 y = region.height(hm::kWorldSurface, x, z) - 1;
                if (in_state_set(bamboo.podzol_replaces, region.block(x, y, z))) region.set_block(x, y, z, bamboo.podzol, 2);
            }
    }
    i32 y = origin.y;
    for (i32 i = 0; i < height && world::is_air(region.block(origin.x, y, origin.z)); ++i) {
        region.set_block(origin.x, y, origin.z, bamboo.trunk, 2);
        ++y;
    }
    if (y - origin.y >= 3) {
        region.set_block(origin.x, y, origin.z, bamboo.final_large, 2);
        region.set_block(origin.x, y - 1, origin.z, bamboo.top_large, 2);
        region.set_block(origin.x, y - 2, origin.z, bamboo.top_small, 2);
    }
    return true;
}

// BlockPileFeature (a village's hay, melons, snow): a heap two blocks high around a place, thinner
// further out - each block where there is air over something firm, or, by the toss of a coin, over a path.
bool Decorator::place_block_pile(const ft::Provider& provider, FeatureRandom& random, Pos o) {
    Region& region = region_;
    if (o.y < region.min_y() + 5) return false;
    const i32 xr = 2 + random.next_int(2);
    const i32 zr = 2 + random.next_int(2);
    const auto try_place = [&](i32 x, i32 y, i32 z) {
        if (!world::is_air(region.block(x, y, z))) return;
        const u16 below = region.block(x, y - 1, z);
        const bool may = world::block_of(below) == world::block_of(blk::kDirtPath)
                             ? random.next_boolean()
                             : in_state_set(ft::kSetSturdy[world::kUp], below);
        if (!may) return;
        const i32 made = optional_state(provider, random, {x, y, z});
        if (made >= 0) region.set_block(x, y, z, static_cast<u16>(made), 260);
    };
    // (BlockPos.betweenClosed: x goes fastest, then y, then z.)
    for (i32 z = o.z - zr; z <= o.z + zr; ++z)
        for (i32 y = o.y; y <= o.y + 1; ++y)
            for (i32 x = o.x - xr; x <= o.x + xr; ++x) {
                const i32 xd = o.x - x, zd = o.z - z;
                const float far = random.next_float() * 10.0f;
                if (!(static_cast<float>(xd * xd + zd * zd) > far - random.next_float() * 6.0f))
                    try_place(x, y, z);
                else if (static_cast<double>(random.next_float()) < 0.031)
                    try_place(x, y, z);
            }
    return true;
}

// VinesFeature: a vine on the first side of an empty block that it can hold on to (never from below).
bool Decorator::place_vines(u32 states, Pos o) {
    Region& region = region_;
    if (!world::is_air(region.block(o.x, o.y, o.z))) return false;
    for (u32 d = world::kUp; d < 6; ++d) {  // Direction.values()
        if (!in_state_set(ft::kSetVineAttaches[d],
                          region.block(o.x + world::kStepX[d], o.y + world::kStepY[d], o.z + world::kStepZ[d])))
            continue;
        region.set_block(o.x, o.y, o.z, ft::kProviderStates[states + d - 1], 2);
        return true;
    }
    return false;
}

namespace {

// Direction.Plane.HORIZONTAL: north, east, south, west - and a turn to the right of each.
constexpr u32 kHorizontal[4] = {world::kNorth, world::kEast, world::kSouth, world::kWest};
u32 clockwise(u32 direction) {
    switch (direction) {
        case world::kNorth: return world::kEast;
        case world::kEast: return world::kSouth;
        case world::kSouth: return world::kWest;
        default: return world::kNorth;
    }
}
u32 counter_clockwise(u32 direction) { return clockwise(clockwise(clockwise(direction))); }
// Util.shuffle
void shuffle(u32* list, i32 size, FeatureRandom& random) {
    for (i32 i = size; i > 1; --i) std::swap(list[i - 1], list[random.next_int(i)]);
}
Pos moved(Pos at, u32 direction) {
    return {at.x + world::kStepX[direction], at.y + world::kStepY[direction], at.z + world::kStepZ[direction]};
}

}  // namespace

// CoralTreeFeature: a trunk of coral blocks and branches off its top, each block a placed feature of its own.
bool Decorator::place_coral_tree(u32 block, FeatureRandom& random, Pos origin) {
    Pos at = origin;
    const i32 trunk_height = random.next_int(3) + 1;
    for (i32 i = 0; i < trunk_height; ++i) {
        if (!place(block, random, at, nullptr)) return true;
        ++at.y;
    }
    const Pos trunk_top = at;
    const i32 branches = random.next_int(3) + 2;
    u32 directions[4] = {kHorizontal[0], kHorizontal[1], kHorizontal[2], kHorizontal[3]};
    shuffle(directions, 4, random);
    for (i32 b = 0; b < branches; ++b) {
        const u32 direction = directions[b];
        at = moved(trunk_top, direction);
        const i32 branch_height = random.next_int(5) + 2;
        i32 segment = 0;
        for (i32 j = 0; j < branch_height; ++j) {
            if (!place(block, random, at, nullptr)) break;
            ++segment;
            ++at.y;
            if (j == 0 || (segment >= 2 && random.next_float() < 0.25f)) {
                at = moved(at, direction);
                segment = 0;
            }
        }
    }
    return true;
}

// CoralClawFeature: a block and two or three arms that reach out to one side and up.
bool Decorator::place_coral_claw(u32 block, FeatureRandom& random, Pos origin) {
    if (!place(block, random, origin, nullptr)) return false;
    const u32 claw = kHorizontal[random.next_int(4)];
    const i32 branches = random.next_int(2) + 2;
    u32 possible[3] = {claw, clockwise(claw), counter_clockwise(claw)};
    shuffle(possible, 3, random);
    for (i32 b = 0; b < branches; ++b) {
        const u32 branch = possible[b];
        Pos at = origin;
        const i32 sideway = random.next_int(2) + 1;
        at = moved(at, branch);
        u32 segment;
        i32 inway;
        if (branch == claw) {
            segment = claw;
            inway = random.next_int(3) + 2;
        } else {
            ++at.y;
            segment = random.next_int(2) == 0 ? branch : static_cast<u32>(world::kUp);
            inway = random.next_int(3) + 3;
        }
        for (i32 i = 0; i < sideway; ++i) {
            if (!place(block, random, at, nullptr)) break;
            at = moved(at, segment);
        }
        at = moved(at, world::opposite(segment));
        ++at.y;
        for (i32 i = 0; i < inway; ++i) {
            at = moved(at, claw);
            if (!place(block, random, at, nullptr)) break;
            if (random.next_float() < 0.25f) ++at.y;
        }
    }
    return true;
}

// HugeFungusFeature: a stem on its nylium - three wide one time in sixteen where it is not planted - and a hat
// of wart blocks with shroomlights in it, under which the crimson one hangs weeping vines. One that is planted
// (bone meal on a fungus) grows through the plants in its way, and breaks what stands on something.
bool Decorator::place_huge_fungus(const ft::Fungus& fungus, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    if (world::block_of(region.block(origin.x, origin.y - 1, origin.z)) != world::block_of(fungus.base)) return false;
    i32 total = 4 + random.next_int(10);  // Mth.nextInt(random, 4, 13)
    if (random.next_int(12) == 0) total *= 2;
    if (!fungus.planted && origin.y + total + 1 >= region.world().height())
        return false;  // chunkGenerator.getGenDepth(): the noise's
    bool huge = false;
    if (!fungus.planted) huge = random.next_float() < 0.06f;
    region.set_block(origin.x, origin.y, origin.z, world::kAir, 260);
    const auto replaceable = [&](Pos p, bool plants) {
        if (in_state_set(ft::kSetReplaceable, region.block(p.x, p.y, p.z))) return true;
        return plants && test(region, ft::kPredicates[fungus.replaceable], p);
    };
    // placeStem
    const i32 stem_radius = huge ? 1 : 0;
    for (i32 dx = -stem_radius; dx <= stem_radius; ++dx)
        for (i32 dz = -stem_radius; dz <= stem_radius; ++dz) {
            const bool corner = huge && std::abs(dx) == stem_radius && std::abs(dz) == stem_radius;
            for (i32 dy = 0; dy < total; ++dy) {
                const Pos p{origin.x + dx, origin.y + dy, origin.z + dz};
                if (!replaceable(p, true)) continue;
                if (fungus.planted) {
                    if (!world::is_air(region.block(p.x, p.y - 1, p.z))) region.destroy_block(p.x, p.y, p.z);
                    region.set_block(p.x, p.y, p.z, fungus.stem, 3);
                } else if (corner) {
                    if (random.next_float() < 0.1f) region.set_block(p.x, p.y, p.z, fungus.stem, 3);
                } else {
                    region.set_block(p.x, p.y, p.z, fungus.stem, 3);
                }
            }
        }
    // tryPlaceWeepingVines -> WeepingVinesFeature.placeWeepingVinesColumn: down from under a block of the hat.
    const auto vines = [&](Pos hat) {
        Pos p{hat.x, hat.y - 1, hat.z};
        if (!world::is_air(region.block(p.x, p.y, p.z))) return;
        i32 goal = 1 + random.next_int(5);  // Mth.nextInt(random, 1, 5)
        if (random.next_int(7) == 0) goal *= 2;
        for (i32 height = 0; height <= goal; ++height, --p.y) {
            if (!world::is_air(region.block(p.x, p.y, p.z))) continue;
            if (height == goal || !world::is_air(region.block(p.x, p.y - 1, p.z))) {
                const i32 age = 23 + random.next_int(3);  // Mth.nextInt(random, 23, 25)
                region.set_block(p.x, p.y, p.z, static_cast<u16>(ft::kWeepingVines + age), 2);
                break;
            }
            region.set_block(p.x, p.y, p.z, ft::kWeepingVinesPlant, 2);
        }
    };
    const auto hat_block = [&](Pos p, float decor, float hat, float vine) {  // placeHatBlock
        if (random.next_float() < decor) {
            region.set_block(p.x, p.y, p.z, fungus.decor, 3);
        } else if (random.next_float() < hat) {
            region.set_block(p.x, p.y, p.z, fungus.hat, 3);
            if (random.next_float() < vine) vines(p);
        }
    };
    // placeHat
    const i32 hat_height = std::min(random.next_int(1 + total / 3) + 5, total);
    const i32 hat_start = total - hat_height;
    for (i32 dy = hat_start; dy <= total; ++dy) {
        const i32 thin = random.next_int(3);
        i32 radius = dy < total - thin ? 2 : 1;
        if (hat_height > 8 && dy < hat_start + 4) radius = 3;
        if (huge) ++radius;
        for (i32 dx = -radius; dx <= radius; ++dx)
            for (i32 dz = -radius; dz <= radius; ++dz) {
                const bool edge_x = dx == -radius || dx == radius, edge_z = dz == -radius || dz == radius;
                const bool inside = !edge_x && !edge_z && dy != total;
                const bool corner = edge_x && edge_z;
                const bool bottom = dy < hat_start + 3;
                const Pos p{origin.x + dx, origin.y + dy, origin.z + dz};
                if (!replaceable(p, false)) continue;
                if (fungus.planted && !world::is_air(region.block(p.x, p.y - 1, p.z))) region.destroy_block(p.x, p.y, p.z);
                if (bottom) {
                    if (inside) continue;
                    // placeHatDropBlock
                    if (world::block_of(region.block(p.x, p.y - 1, p.z)) == world::block_of(fungus.hat)) {
                        region.set_block(p.x, p.y, p.z, fungus.hat, 3);
                    } else if (static_cast<double>(random.next_float()) < 0.15) {
                        region.set_block(p.x, p.y, p.z, fungus.hat, 3);
                        if (fungus.vines && random.next_int(11) == 0) vines(p);
                    }
                } else if (inside) {
                    hat_block(p, 0.1f, 0.2f, fungus.vines ? 0.1f : 0.0f);
                } else if (corner) {
                    hat_block(p, 0.01f, 0.7f, fungus.vines ? 0.083f : 0.0f);
                } else {
                    hat_block(p, 5.0E-4f, 0.98f, fungus.vines ? 0.07f : 0.0f);
                }
            }
    }
    return true;
}

namespace {

// A cap's block of a data pack's with those faces (place_huge_mushroom: `faces`, `up`) - as it is, if it has not all of them:
// "state.hasProperty(WEST) && state.hasProperty(EAST) && ...".
u16 with_faces(u16 state, i32 up, u32 faces) {
    using prop::Prop;
    constexpr Prop kSides[] = {Prop::kSouth, Prop::kNorth, Prop::kEast, Prop::kWest};
    for (const Prop side : kSides)
        if (!prop::has(state, side)) return state;
    if (up >= 0 && !prop::has(state, Prop::kUp)) return state;
    for (u32 i = 0; i < 4; ++i) state = prop::with_flag(state, kSides[i], faces >> i & 1);
    return up < 0 ? state : prop::with_flag(state, Prop::kUp, up != 0);
}

}  // namespace

// AbstractHugeMushroomFeature, HugeBrownMushroomFeature and HugeRedMushroomFeature: a stem and a
// cap - flat and wide, or a dome - whose blocks show their skin on the sides that are outside.
bool Decorator::place_huge_mushroom(const ft::Mushroom& mushroom, bool red, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    // (`foliage_radius` is any int. With one below nought no loop below begins.)
    const i64 across = 2 * i64{std::max(mushroom.foliage_radius, 0)} + 1;
    if (across > 1024 || !region.pay(across * across * 12)) return region.stop(), false;
    // getTreeHeight
    i32 height = random.next_int(3) + 4;
    if (random.next_int(12) == 0) height *= 2;
    // isValidPosition. (The red mushroom's radius is asked for with a height of -1 and is 0 at every
    // level: only the place of the stem is looked at.)
    if (origin.y < region.min_y() + 1 || origin.y + height + 1 > region.min_y() + region.world_height() - 1) return false;
    if (!test(region, ft::kPredicates[mushroom.can_place_on], {origin.x, origin.y - 1, origin.z})) return false;
    for (i32 dy = 0; dy <= height; ++dy) {
        const i32 radius = red || dy <= 3 ? 0 : mushroom.foliage_radius;
        for (i32 dx = -radius; dx <= radius; ++dx)
            for (i32 dz = -radius; dz <= radius; ++dz)
                if (!in_state_set(ft::kSetMushroomHasRoomIn, region.block(origin.x + dx, origin.y + dy, origin.z + dz)))
                    return false;
    }
    // placeMushroomBlock
    const auto put = [&](i32 x, i32 y, i32 z, u16 state) {
        if (in_state_set(ft::kSetMushroomGrowsThrough, region.block(x, y, z))) region.set_block(x, y, z, state, 3);
    };
    // A block of the cap as the provider gives it, with the faces the cap says: `faces` by west << 3 |
    // east << 2 | north << 1 | south, `up` as it is where none is given (-1).
    const auto cap = [&](i32 up, u32 faces) -> u16 {
        const u16 state = state_of(ft::kProviders[mushroom.cap], random, origin);
        for (u32 i = mushroom.caps; i < static_cast<u32>(mushroom.caps) + mushroom.cap_count; ++i)
            if (ft::kMushroomCaps[i].state == state)
                return ft::kMushroomCaps[i].to[static_cast<u32>(up < 0 ? ft::kMushroomCaps[i].up : up) << 4 | faces];
        return with_faces(state, up, faces);
    };
    const i32 r = mushroom.foliage_radius;
    if (!red) {
        for (i32 dx = -r; dx <= r; ++dx)
            for (i32 dz = -r; dz <= r; ++dz) {
                const bool min_x = dx == -r, max_x = dx == r, min_z = dz == -r, max_z = dz == r;
                const bool x_edge = min_x || max_x, z_edge = min_z || max_z;
                if (x_edge && z_edge) continue;
                const bool west = min_x || (z_edge && dx == 1 - r), east = max_x || (z_edge && dx == r - 1);
                const bool north = min_z || (x_edge && dz == 1 - r), south = max_z || (x_edge && dz == r - 1);
                put(origin.x + dx, origin.y + height, origin.z + dz,
                    cap(-1, static_cast<u32>(west) << 3 | static_cast<u32>(east) << 2 | static_cast<u32>(north) << 1 | south));
            }
    } else {
        for (i32 dy = height - 3; dy <= height; ++dy) {
            const i32 radius = dy < height ? r : r - 1;
            const i32 center = r - 2;
            for (i32 dx = -radius; dx <= radius; ++dx)
                for (i32 dz = -radius; dz <= radius; ++dz) {
                    const bool x_edge = dx == -radius || dx == radius, z_edge = dz == -radius || dz == radius;
                    if (dy < height && x_edge == z_edge) continue;
                    put(origin.x + dx, origin.y + dy, origin.z + dz,
                        cap(dy >= height - 1, static_cast<u32>(dx < -center) << 3 | static_cast<u32>(dx > center) << 2 |
                                                  static_cast<u32>(dz < -center) << 1 | static_cast<u32>(dz > center)));
                }
        }
    }
    // placeTrunk
    for (i32 dy = 0; dy < height; ++dy)
        put(origin.x, origin.y + dy, origin.z, state_of(ft::kProviders[mushroom.stem], random, origin));
    return true;
}

// DiskFeature: a round patch, a few blocks thick, of what its provider says wherever its target is.
bool Decorator::place_disk(const ft::Disk& disk, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    bool placed_any = false;
    const i32 top = origin.y + disk.half_height, bottom = origin.y - disk.half_height - 1;
    const i32 r = sample(ft::kInts[disk.radius], random);
    if (!region.pay((2 * r + 1) * (2 * r + 1) * (top - bottom))) return false;
    const ft::Predicate& target = ft::kPredicates[disk.target];
    const ft::Provider& provider = ft::kProviders[disk.provider];
    for (i32 z = origin.z - r; z <= origin.z + r; ++z) {  // (BlockPos.betweenClosed: x first)
        for (i32 x = origin.x - r; x <= origin.x + r; ++x) {
            const i32 xd = x - origin.x, zd = z - origin.z;
            if (xd * xd + zd * zd > r * r) continue;
            // placeColumn, from the top down
            bool placed_above = false;
            for (i32 y = top; y > bottom; --y) {
                if (!test(region, target, {x, y, z})) {
                    placed_above = false;
                    continue;
                }
                const i32 state = optional_state(provider, random, {x, y, z});
                if (state < 0) continue;
                region.set_block(x, y, z, static_cast<u16>(state), 2);
                if (!placed_above) mark_above(x, y, z);
                placed_any = true;
                placed_above = true;
            }
        }
    }
    return placed_any;
}

// UnderwaterMagmaFeature: magma blocks in the floor under a column of water, where they are
// walled in on every side but the top.
bool Decorator::place_underwater_magma(const ft::Magma& magma, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    // Column.scan, downwards: the floor is where the water ends, if that is within reach.
    if (!is_water(region.block(origin.x, origin.y, origin.z))) return false;
    i32 floor = origin.y;
    for (i32 i = 1; i < magma.floor_search_range && is_water(region.block(origin.x, floor, origin.z)); ++i) --floor;
    if (is_water(region.block(origin.x, floor, origin.z))) return false;
    // BlockState.getFaceOcclusionShape(direction) is not a whole face: what is behind it shows.
    const auto visible = [&](i32 x, i32 y, i32 z, world::Direction covered) {
        return !in_state_set(ft::kSetFaceOccludes[static_cast<u32>(covered)], region.block(x, y, z));
    };
    const i32 r = magma.placement_radius_around_floor;
    if (!region.pay(i64{2 * r + 1} * (2 * r + 1) * (2 * r + 1))) return false;
    i32 placed = 0;
    for (i32 z = origin.z - r; z <= origin.z + r; ++z) {  // (BlockPos.betweenClosedStream: x first, then y)
        for (i32 y = floor - r; y <= floor + r; ++y) {
            for (i32 x = origin.x - r; x <= origin.x + r; ++x) {
                if (!(random.next_float() < magma.placement_probability_per_valid_position)) continue;
                // isValidPlacement
                const u16 state = region.block(x, y, z);
                if (is_water(state) || world::is_air(state) || visible(x, y - 1, z, world::kUp)) continue;
                if (visible(x, y, z - 1, world::kSouth) || visible(x + 1, y, z, world::kWest) ||
                    visible(x, y, z + 1, world::kNorth) || visible(x - 1, y, z, world::kEast))
                    continue;
                region.set_block(x, y, z, blk::kMagmaBlock, 2);
                ++placed;
            }
        }
    }
    return placed > 0;
}

// BlockBlobFeature: three lumps of a block, each beside the last, on the first ground below
// that it may lie on (the mossy rocks of an old forest).
bool Decorator::place_block_blob(u16 state, const ft::Predicate& can_place_on, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    while (origin.y > region.min_y() + 3 && !test(region, can_place_on, {origin.x, origin.y - 1, origin.z}) && region.pay(1))
        --origin.y;
    if (origin.y <= region.min_y() + 3) return false;
    for (i32 c = 0; c < 3; ++c) {
        const i32 xr = random.next_int(2);
        const i32 yr = random.next_int(2);
        const i32 zr = random.next_int(2);
        const float tr = static_cast<float>(xr + yr + zr) * 0.333f + 0.5f;
        for (i32 dz = -zr; dz <= zr; ++dz)
            for (i32 dy = -yr; dy <= yr; ++dy)
                for (i32 dx = -xr; dx <= xr; ++dx)
                    if (!(static_cast<double>(dx * dx + dy * dy + dz * dz) > static_cast<double>(tr * tr)))
                        region.set_block(origin.x + dx, origin.y + dy, origin.z + dz, state, 3);
        const i32 mx = -1 + random.next_int(2);
        const i32 my = -random.next_int(2);
        const i32 mz = -1 + random.next_int(2);
        origin = {origin.x + mx, origin.y + my, origin.z + mz};
    }
    return true;
}

// SpringFeature: a block of a fluid in a wall - rock on so many sides, air on so many - that
// begins to run when the chunk first ticks.
bool Decorator::place_spring(const ft::Spring& spring, Pos o) {
    Region& region = region_;
    const auto rock = [&](i32 x, i32 y, i32 z) { return in_state_set(spring.valid_blocks, region.block(x, y, z)); };
    const auto hole = [&](i32 x, i32 y, i32 z) { return world::is_air(region.block(x, y, z)); };
    if (!rock(o.x, o.y + 1, o.z)) return false;
    if (spring.requires_block_below && !rock(o.x, o.y - 1, o.z)) return false;
    const u16 current = region.block(o.x, o.y, o.z);
    if (!world::is_air(current) && !in_state_set(spring.valid_blocks, current)) return false;
    const i32 rocks = rock(o.x - 1, o.y, o.z) + rock(o.x + 1, o.y, o.z) + rock(o.x, o.y, o.z - 1) + rock(o.x, o.y, o.z + 1) +
                      rock(o.x, o.y - 1, o.z);
    const i32 holes = hole(o.x - 1, o.y, o.z) + hole(o.x + 1, o.y, o.z) + hole(o.x, o.y, o.z - 1) + hole(o.x, o.y, o.z + 1) +
                      hole(o.x, o.y - 1, o.z);
    if (rocks != spring.rock_count || holes != spring.hole_count) return false;
    region.set_block(o.x, o.y, o.z, spring.state, 2);
    region.schedule_tick(o.x, o.y, o.z, spring.fluid, true);
    return true;
}

// LakeFeature: a hollow of a few blobs in a box of 16 x 8 x 16, its lower half filled with a
// fluid, its upper half with air, and walled in with a barrier where the ground was solid.
bool Decorator::place_lake(const ft::Lake& lake, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    if (origin.y <= region.min_y() + 4) return false;
    origin = {origin.x - 8, origin.y - 4, origin.z - 8};
    bool grid[2048] = {};
    const auto in = [&](i32 xx, i32 zz, i32 yy) -> bool& { return grid[(xx * 16 + zz) * 8 + yy]; };
    const i32 spots = random.next_int(4) + 4;
    for (i32 i = 0; i < spots; ++i) {
        const double xr = random.next_double() * 6.0 + 3.0;
        const double yr = random.next_double() * 4.0 + 2.0;
        const double zr = random.next_double() * 6.0 + 3.0;
        const double xp = random.next_double() * (16.0 - xr - 2.0) + 1.0 + xr / 2.0;
        const double yp = random.next_double() * (8.0 - yr - 4.0) + 2.0 + yr / 2.0;
        const double zp = random.next_double() * (16.0 - zr - 2.0) + 1.0 + zr / 2.0;
        for (i32 xx = 1; xx < 15; ++xx)
            for (i32 zz = 1; zz < 15; ++zz)
                for (i32 yy = 1; yy < 7; ++yy) {
                    const double xd = (static_cast<double>(xx) - xp) / (xr / 2.0);
                    const double yd = (static_cast<double>(yy) - yp) / (yr / 2.0);
                    const double zd = (static_cast<double>(zz) - zp) / (zr / 2.0);
                    const double d = xd * xd + yd * yd + zd * zd;
                    if (d < 1.0) in(xx, zz, yy) = true;
                }
    }
    const u16 fluid = state_of(ft::kProviders[lake.fluid], random, origin);
    // A cell of the box that is not hollow and has a hollow one beside it, above or below it.
    const auto edge = [&](i32 xx, i32 zz, i32 yy) {
        return !in(xx, zz, yy) &&
               ((xx < 15 && in(xx + 1, zz, yy)) || (xx > 0 && in(xx - 1, zz, yy)) || (zz < 15 && in(xx, zz + 1, yy)) ||
                (zz > 0 && in(xx, zz - 1, yy)) || (yy < 7 && in(xx, zz, yy + 1)) || (yy > 0 && in(xx, zz, yy - 1)));
    };
    const ft::Predicate& can_place = ft::kPredicates[lake.can_place_feature];
    for (i32 xx = 0; xx < 16; ++xx)
        for (i32 zz = 0; zz < 16; ++zz)
            for (i32 yy = 0; yy < 8; ++yy) {
                if (!edge(xx, zz, yy)) continue;
                const Pos at{origin.x + xx, origin.y + yy, origin.z + zz};
                const u16 state = region.block(at.x, at.y, at.z);
                if (yy >= 4 && in_state_set(ft::kSetLiquid, state)) return false;
                if (yy < 4 && !world::is_solid(state) && state != fluid) return false;
                if (!test(region, can_place, at)) return false;
            }
    const ft::Predicate& can_replace = ft::kPredicates[lake.can_replace_with_air_or_fluid];
    for (i32 xx = 0; xx < 16; ++xx)
        for (i32 zz = 0; zz < 16; ++zz)
            for (i32 yy = 0; yy < 8; ++yy) {
                if (!in(xx, zz, yy)) continue;
                const Pos at{origin.x + xx, origin.y + yy, origin.z + zz};
                if (!test(region, can_replace, at)) continue;
                const bool place_air = yy >= 4;
                region.set_block(at.x, at.y, at.z, place_air ? static_cast<u16>(blk::kCaveAir) : fluid, 2);
                if (place_air) {
                    region.schedule_tick(at.x, at.y, at.z, world::block_of(blk::kCaveAir), false);
                    mark_above(at.x, at.y, at.z);
                }
            }
    const u16 barrier = state_of(ft::kProviders[lake.barrier], random, origin);
    if (!world::is_air(barrier)) {
        const ft::Predicate& can_wall = ft::kPredicates[lake.can_replace_with_barrier];
        for (i32 xx = 0; xx < 16; ++xx)
            for (i32 zz = 0; zz < 16; ++zz)
                for (i32 yy = 0; yy < 8; ++yy) {
                    if (!edge(xx, zz, yy)) continue;
                    if (yy >= 4 && random.next_int(2) == 0) continue;
                    const Pos at{origin.x + xx, origin.y + yy, origin.z + zz};
                    if (!world::is_solid(region.block(at.x, at.y, at.z)) || !test(region, can_wall, at)) continue;
                    region.set_block(at.x, at.y, at.z, barrier, 2);
                    mark_above(at.x, at.y, at.z);
                }
    }
    // A lake of water has ice on it where it is cold.
    // (LakeFeature: "fluid.getFluidState().is(FluidTags.WATER)")
    if (world::fluid_family(world::fluid_of(fluid)) == kWaterFamily) {
        for (i32 xx = 0; xx < 16; ++xx)
            for (i32 zz = 0; zz < 16; ++zz) {
                const Pos at{origin.x + xx, origin.y + 4, origin.z + zz};
                if (should_freeze(region, region.biome(at.x, at.y, at.z), at.x, at.y, at.z) && test(region, can_replace, at))
                    region.set_block(at.x, at.y, at.z, blk::kIce, 2);
            }
    }
    return true;
}

// BlueIceFeature: blue ice under the sea, grown from a block beside packed ice.
bool Decorator::place_blue_ice(FeatureRandom& random, Pos o) {
    Region& region = region_;
    static constexpr i32 kStep[6][3] = {{0, -1, 0}, {0, 1, 0},  {0, 0, -1},
                                        {0, 0, 1},  {-1, 0, 0}, {1, 0, 0}};  // Direction.values()
    if (o.y > region.sea_level() - 1) return false;
    if (!is_water(region.block(o.x, o.y, o.z)) && !is_water(region.block(o.x, o.y - 1, o.z))) return false;
    bool packed = false;
    for (u32 d = 1; d < 6 && !packed; ++d)
        packed = region.block(o.x + kStep[d][0], o.y + kStep[d][1], o.z + kStep[d][2]) == blk::kPackedIce;
    if (!packed) return false;
    region.set_block(o.x, o.y, o.z, blk::kBlueIce, 2);
    for (i32 i = 0; i < 200; ++i) {
        const i32 up = random.next_int(5);
        const i32 y_off = up - random.next_int(6);
        i32 xz_diff = 3;
        if (y_off < 2) xz_diff += y_off / 2;
        if (xz_diff < 1) continue;
        const i32 x1 = random.next_int(xz_diff);
        const i32 x2 = random.next_int(xz_diff);
        const i32 z1 = random.next_int(xz_diff);
        const i32 z2 = random.next_int(xz_diff);
        const Pos at{o.x + x1 - x2, o.y + y_off, o.z + z1 - z2};
        const u16 state = region.block(at.x, at.y, at.z);
        if (!world::is_air(state) && !is_water(state) && state != blk::kPackedIce && state != blk::kIce) continue;
        for (const auto& step : kStep) {
            if (region.block(at.x + step[0], at.y + step[1], at.z + step[2]) != blk::kBlueIce) continue;
            region.set_block(at.x, at.y, at.z, blk::kBlueIce, 2);
            break;
        }
    }
    return true;
}

// SpikeFeature: a spike of ice on the snow - now and then a tall one - with a root below it.
bool Decorator::place_spike(u16 state, const ft::Predicate& can_place_on, const ft::Predicate& can_replace, FeatureRandom& random,
                            Pos origin) {
    Region& region = region_;
    while (world::is_air(region.block(origin.x, origin.y, origin.z)) && origin.y > region.min_y() + 2 && region.pay(1))
        --origin.y;
    if (!test(region, can_place_on, origin)) return false;
    origin.y += random.next_int(4);
    const i32 height = random.next_int(4) + 7;
    const i32 width = height / 4 + random.next_int(2);
    if (width > 1 && random.next_int(60) == 0) origin.y += 10 + random.next_int(30);
    const auto put = [&](i32 x, i32 y, i32 z) {
        if (world::is_air(region.block(x, y, z)) || test(region, can_replace, {x, y, z})) region.set_block(x, y, z, state, 3);
    };
    for (i32 y_off = 0; y_off < height; ++y_off) {
        const float scale = (1.0f - static_cast<float>(y_off) / static_cast<float>(height)) * static_cast<float>(width);
        const i32 new_width = ceil_int(scale);
        for (i32 xo = -new_width; xo <= new_width; ++xo) {
            const float dx = static_cast<float>(std::abs(xo)) - 0.25f;
            for (i32 zo = -new_width; zo <= new_width; ++zo) {
                const float dz = static_cast<float>(std::abs(zo)) - 0.25f;
                if ((xo != 0 || zo != 0) && dx * dx + dz * dz > scale * scale) continue;
                if ((xo == -new_width || xo == new_width || zo == -new_width || zo == new_width) && random.next_float() > 0.75f)
                    continue;
                put(origin.x + xo, origin.y + y_off, origin.z + zo);
                if (y_off != 0 && new_width > 1) put(origin.x + xo, origin.y - y_off, origin.z + zo);
            }
        }
    }
    const i32 pillar = std::clamp(width - 1, 0, 1);
    for (i32 xo = -pillar; xo <= pillar; ++xo) {
        for (i32 zo = -pillar; zo <= pillar; ++zo) {
            i32 y = origin.y - 1;
            i32 run = 50;
            if (std::abs(xo) == 1 && std::abs(zo) == 1) run = random.next_int(5);
            while (y > 50) {
                const u16 there = region.block(origin.x + xo, y, origin.z + zo);
                if (!world::is_air(there) && !test(region, can_replace, {origin.x + xo, y, origin.z + zo}) && there != state)
                    break;
                region.set_block(origin.x + xo, y, origin.z + zo, state, 3);
                --y;
                if (--run <= 0) {
                    y -= random.next_int(5) + 1;
                    run = random.next_int(5);
                }
            }
        }
    }
    return true;
}

namespace {

// IcebergFeature's arithmetic. (Math.pow(x, 2.0) is x * x.)
i32 radius_round(FeatureRandom& random, i32 y_off, i32 height, i32 width) {
    const float k = 3.5f - random.next_float();
    float scale =
        (1.0f - static_cast<float>(static_cast<double>(y_off) * static_cast<double>(y_off)) / (static_cast<float>(height) * k)) *
        static_cast<float>(width);
    if (height > 15 + random.next_int(5)) {
        const i32 temp_y_off = y_off < 3 + random.next_int(6) ? y_off / 2 : y_off;
        scale = (1.0f - static_cast<float>(temp_y_off) / (static_cast<float>(height) * k * 0.4f)) * static_cast<float>(width);
    }
    return ceil_int(scale / 2.0f);
}
i32 radius_ellipse(i32 y_off, i32 height, i32 width) {
    const float scale = (1.0f - static_cast<float>(static_cast<double>(y_off) * static_cast<double>(y_off)) /
                                    (static_cast<float>(height) * 1.0f)) *
                        static_cast<float>(width);
    return ceil_int(scale / 2.0f);
}
i32 radius_steep(FeatureRandom& random, i32 y_off, i32 height, i32 width) {
    const float k = 1.0f + random.next_float() / 2.0f;
    const float scale = (1.0f - static_cast<float>(y_off) / (static_cast<float>(height) * k)) * static_cast<float>(width);
    return ceil_int(scale / 2.0f);
}
// signedDistanceEllipse, with the cosine and sine of its angle.
double distance_ellipse(i32 xo, i32 zo, i32 origin_x, i32 origin_z, i32 a, i32 c, double cosine, double sine) {
    const double along =
        (static_cast<double>(xo - origin_x) * cosine - static_cast<double>(zo - origin_z) * sine) / static_cast<double>(a);
    const double across =
        (static_cast<double>(xo - origin_x) * sine + static_cast<double>(zo - origin_z) * cosine) / static_cast<double>(c);
    return along * along + across * across - 1.0;
}
bool is_iceberg(u16 state) { return state == blk::kPackedIce || state == blk::kSnowBlock || state == blk::kBlueIce; }

}  // namespace

// IcebergFeature: a round or a long iceberg at the sea's level - a cone above the water, a blunter
// one below it, smoothed, and sometimes with a bay cut out of it.
bool Decorator::place_iceberg(u16 main, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    origin.y = region.sea_level();
    const bool snow_on_top = random.next_double() > 0.7;
    const double shape_angle = random.next_double() * 2.0 * 3.141592653589793;
    const i32 shape_ellipse_a = 11 - random.next_int(5);
    const i32 shape_ellipse_c = 3 + random.next_int(3);
    const bool is_ellipse = random.next_double() > 0.7;
    i32 over_water_height = is_ellipse ? random.next_int(6) + 6 : random.next_int(15) + 3;
    if (!is_ellipse && random.next_double() > 0.9) over_water_height += random.next_int(19) + 7;
    const i32 under_water_height = std::min(over_water_height + random.next_int(11), 18);
    const i32 wider = random.next_int(7);
    const i32 width = std::min(over_water_height + wider - random.next_int(5), 11);
    const i32 a = is_ellipse ? shape_ellipse_a : 11;
    // (An angle that comes from a double: our own cosine, which is the JVM's but for the last bit
    // of one angle in nine hundred - jmath.hpp.)
    const double cosine = jmath::cos(shape_angle), sine = jmath::sin(shape_angle);

    // setIcebergBlock
    const auto set_block = [&](Pos at, i32 h_diff, i32 height) {
        const u16 state = region.block(at.x, at.y, at.z);
        if (!world::is_air(state) && state != blk::kSnowBlock && state != blk::kIce && !is_water(state)) return;
        const bool randomness = !is_ellipse || random.next_double() > 0.05;
        const i32 divisor = is_ellipse ? 3 : 2;
        if (snow_on_top && !is_water(state) &&
            !(static_cast<double>(h_diff) >
              static_cast<double>(random.next_int(std::max(1, height / divisor))) + static_cast<double>(height) * 0.6) &&
            randomness)
            region.set_block(at.x, at.y, at.z, blk::kSnowBlock, 3);
        else
            region.set_block(at.x, at.y, at.z, main, 3);
    };
    // generateIcebergBlock
    const auto generate = [&](i32 height, i32 xo, i32 y_off, i32 zo, i32 radius, i32 ellipse_a) {
        double signed_dist;
        if (is_ellipse) {
            // getEllipseC
            i32 c = shape_ellipse_c;
            if (y_off > 0 && height - y_off <= 3) c = c - (4 - (height - y_off));
            signed_dist = distance_ellipse(xo, zo, 0, 0, ellipse_a, c, cosine, sine);
        } else {
            // signedDistanceCircle
            const float off = 10.0f * std::clamp(random.next_float(), 0.2f, 0.8f) / static_cast<float>(radius);
            signed_dist = static_cast<double>(off) + static_cast<double>(xo) * static_cast<double>(xo) +
                          static_cast<double>(zo) * static_cast<double>(zo) -
                          static_cast<double>(radius) * static_cast<double>(radius);
        }
        if (!(signed_dist < 0.0)) return;
        const double compare = is_ellipse ? -0.5 : static_cast<double>(-6 - random.next_int(3));
        if (signed_dist > compare && random.next_double() > 0.9) return;
        set_block({origin.x + xo, origin.y + y_off, origin.z + zo}, height - y_off, height);
    };

    for (i32 xo = -a; xo < a; ++xo)
        for (i32 zo = -a; zo < a; ++zo)
            for (i32 y_off = 0; y_off < over_water_height; ++y_off) {
                const i32 radius = is_ellipse ? radius_ellipse(y_off, over_water_height, width)
                                              : radius_round(random, y_off, over_water_height, width);
                if (is_ellipse || xo < radius) generate(over_water_height, xo, y_off, zo, radius, a);
            }

    // smooth: what hangs in the air goes, and what sticks out on three sides.
    {
        const i32 reach = is_ellipse ? shape_ellipse_a : width / 2;
        for (i32 x = -reach; x <= reach; ++x)
            for (i32 z = -reach; z <= reach; ++z)
                for (i32 y_off = 0; y_off <= over_water_height; ++y_off) {
                    const Pos at{origin.x + x, origin.y + y_off, origin.z + z};
                    const u16 state = region.block(at.x, at.y, at.z);
                    if (!is_iceberg(state) && !is_snow_layer(state)) continue;
                    if (world::is_air(region.block(at.x, at.y - 1, at.z))) {
                        region.set_block(at.x, at.y, at.z, world::kAir, 3);
                        region.set_block(at.x, at.y + 1, at.z, world::kAir, 3);
                    } else if (is_iceberg(state)) {
                        const i32 open =
                            !is_iceberg(region.block(at.x - 1, at.y, at.z)) + !is_iceberg(region.block(at.x + 1, at.y, at.z)) +
                            !is_iceberg(region.block(at.x, at.y, at.z - 1)) + !is_iceberg(region.block(at.x, at.y, at.z + 1));
                        if (open >= 3) region.set_block(at.x, at.y, at.z, world::kAir, 3);
                    }
                }
    }

    for (i32 xo = -a; xo < a; ++xo)
        for (i32 zo = -a; zo < a; ++zo)
            for (i32 y_off = -1; y_off > -under_water_height; --y_off) {
                const i32 new_a =
                    is_ellipse ? ceil_int(static_cast<float>(a) *
                                          (1.0f - static_cast<float>(static_cast<double>(y_off) * static_cast<double>(y_off)) /
                                                      (static_cast<float>(under_water_height) * 8.0f)))
                               : a;
                const i32 radius = radius_steep(random, -y_off, under_water_height, width);
                if (xo < radius) generate(under_water_height, xo, y_off, zo, radius, new_a);
            }

    const bool do_cut_out = is_ellipse ? random.next_double() > 0.1 : random.next_double() > 0.7;
    if (!do_cut_out) return true;

    // generateCutOut
    const i32 sign_x = random.next_boolean() ? -1 : 1;
    const i32 sign_z = random.next_boolean() ? -1 : 1;
    const i32 height = over_water_height;
    i32 x_off = random.next_int(std::max(width / 2 - 2, 1));
    if (random.next_boolean()) x_off = width / 2 + 1 - random.next_int(std::max(width - width / 2 - 1, 1));
    i32 z_off = random.next_int(std::max(width / 2 - 2, 1));
    if (random.next_boolean()) z_off = width / 2 + 1 - random.next_int(std::max(width - width / 2 - 1, 1));
    if (is_ellipse) x_off = z_off = random.next_int(std::max(shape_ellipse_a - 5, 1));  // (one draw for the two)
    const i32 local_x = sign_x * x_off, local_z = sign_z * z_off;
    const double angle = is_ellipse ? shape_angle + 1.5707963267948966 : random.next_double() * 2.0 * 3.141592653589793;
    const double cut_cosine = jmath::cos(angle), cut_sine = jmath::sin(angle);
    const auto carve = [&](i32 radius, i32 y_off, bool under_water) {
        const i32 ca = radius + 1 + shape_ellipse_a / 3;
        const i32 cc = std::min(radius - 3, 3) + shape_ellipse_c / 2 - 1;
        for (i32 xo = -ca; xo < ca; ++xo)
            for (i32 zo = -ca; zo < ca; ++zo) {
                if (!(distance_ellipse(xo, zo, local_x, local_z, ca, cc, cut_cosine, cut_sine) < 0.0)) continue;
                const Pos at{origin.x + xo, origin.y + y_off, origin.z + zo};
                const u16 state = region.block(at.x, at.y, at.z);
                if (!is_iceberg(state) && state != blk::kSnowBlock) continue;
                if (under_water) {
                    region.set_block(at.x, at.y, at.z, blk::kWater, 3);
                } else {
                    region.set_block(at.x, at.y, at.z, world::kAir, 3);
                    // removeFloatingSnowLayer
                    if (is_snow_layer(region.block(at.x, at.y + 1, at.z))) region.set_block(at.x, at.y + 1, at.z, world::kAir, 3);
                }
            }
    };
    for (i32 y_off = 0; y_off < height - 3; ++y_off) {
        const i32 radius = radius_round(random, y_off, height, width);
        carve(radius, y_off, false);
    }
    for (i32 y_off = -1; y_off > -height + random.next_int(5); --y_off) {
        const i32 radius = radius_steep(random, -y_off, height, width);
        carve(radius, y_off, true);
    }
    return true;
}

// SnowAndFreezeFeature: ice on the water and snow on the ground of a chunk, where its biome is
// cold enough.
bool Decorator::place_freeze_top_layer(Pos origin) {
    Region& region = region_;
    for (i32 dx = 0; dx < 16; ++dx) {
        for (i32 dz = 0; dz < 16; ++dz) {
            const i32 x = origin.x + dx, z = origin.z + dz;
            const i32 y = region.height(hm::kMotionBlocking, x, z);
            const u16 biome = region.biome(x, y, z);
            if (should_freeze(region, biome, x, y - 1, z)) region.set_block(x, y - 1, z, blk::kIce, 2);
            if (!should_snow(region, biome, x, y, z)) continue;
            region.set_block(x, y, z, blk::kSnow, 2);
            // A block that shows whether snow lies on it does.
            const u16 below = region.block(x, y - 1, z);
            for (const auto& snowy : ft::kSnowy)
                if (snowy[0] == below) region.set_block(x, y - 1, z, snowy[1], 2);
        }
    }
    return true;
}

namespace {

// A feature that took more than one may, or that vanilla would have ended in an exception for: once a minute, for a pack that has
// one has it in every chunk.
void warn_of_stopped(u32 placed, Pos at) {
    static std::atomic<u64> next{0};
    const u64 now = base::now_ns();
    u64 due = next.load(std::memory_order_relaxed);
    if (now < due || !next.compare_exchange_strong(due, now + 60'000'000'000ull, std::memory_order_relaxed)) return;
    const std::string_view name = ft::kPlacedNames[placed];
    LOG_WARN(
        "The feature %.*s was not placed to its end in the chunk at %d, %d: it takes more work than one may, or draws a "
        "number out of none. (Said once a minute at the most)",
        static_cast<int>(name.size()), name.data(), at.x >> 4, at.z >> 4);
}

}  // namespace

void Decorator::decorate() {
    Region& region = region_;
    // SectionPos.origin of the chunk at the world's lowest section: its corner, at the bottom.
    const Pos origin{region.center_x() * 16, region.min_y(), region.center_z() * 16};
    // (One source for the whole of it, as vanilla has: a second number of a gaussian that a
    // feature left undrawn is the next feature's first.)
    FeatureRandom random{XoroshiroRandom{u64{0}, u64{0}}};
    const i64 decoration_seed = random.set_decoration_seed(region.world().seed(), origin.x, origin.z);
    base::Bits& biomes = work_.biomes;
    region.possible_biomes(biomes);
    biomes.keep(region.world().preset().biomes);
    const u32 steps = std::max(ft::kSteps, order_.steps());  // (a pack's biome may have more of them than there are steps)
    for (u32 step = 0; step < steps; ++step) {
        // The structures of the step come before its features.
        if (starts_ && !record_ && step < ft::kSteps) place_structures(region, work_, random, decoration_seed, step, *starts_);
        if (step >= order_.steps()) continue;
        // The features of every biome that is somewhere in the nine chunks, each once, by index.
        base::Bits& has = work_.step;
        has.clear();
        biomes.each([&](u32 biome) { has.add(order_.of(biome, step)); });
        has.each([&](u32 index) {
            const u32 placed = order_.placed(step, index);
            if (!only_.empty() && !only_[order_.slot(step, index)]) return;
            if (record_ ? !ft::kPlaced[placed].where : !ft::kPlaced[placed].ported) return;
            const Region::Share share(region, Region::kFeatureWork);
            random.set_feature_seed(decoration_seed, static_cast<i32>(index), static_cast<i32>(step));
            const Top top{step, index};
            if (log_) log_->push_back(top);
            u64 writes = 0xcbf29ce484222325ull;
            if (trace_) region.set_log(&writes);
            place(placed, random, origin, &top);
            if (UNLIKELY(region.spent())) warn_of_stopped(placed, origin);
            if (trace_) {
                region.set_log(nullptr);
                // (The source is the feature's own until the next is seeded: a long more of it moves nothing.)
                trace_->push_back({step, index, writes, random.next_long()});
            }
        });
    }
    if (!record_) region.center().decorated = true;  // (ChunkStatus.FEATURES)
}

// ---------------------------------------------------------------------------- what data packs alone have

// FillLayerFeature: a layer of a block, wherever there is air so many blocks over the world's floor.
bool Decorator::place_fill_layer(i32 height, u16 state, Pos origin) {
    const i32 y = region_.min_y() + height;
    for (i32 dx = 0; dx < 16; ++dx)
        for (i32 dz = 0; dz < 16; ++dz) {
            const i32 x = origin.x + dx, z = origin.z + dz;
            if (world::is_air(region_.block(x, y, z))) region_.set_block(x, y, z, state, 2);
        }
    return true;
}

// ReplaceBlockFeature: the block there becomes what the first of the targets that it is of says.
bool Decorator::place_replacement(u32 first, u32 count, FeatureRandom& random, Pos o) {
    if (!region_.pay(count)) return false;
    for (u32 t = first; t < first + count; ++t) {
        if (!rule_holds(ft::kRules[ft::kOreTargets[t].rule], region_.block(o.x, o.y, o.z), o.y, random)) continue;
        region_.set_block(o.x, o.y, o.z, ft::kOreTargets[t].state, 2);
        break;
    }
    return true;
}

// ---------------------------------------------------------------------------- what no biome has

// BonusChestFeature: a chest somewhere in the chunk of the origin - its columns in an order that is drawn, the first with room
// on its ground - and a torch on each side of it where one can stand.
bool Decorator::place_bonus_chest(FeatureRandom& random, Pos origin) {
    Region& region = region_;
    i32 xs[16], zs[16];
    const auto shuffled = [&](i32(&list)[16], i32 first) {  // Util.toShuffledList(IntStream.rangeClosed(...), random)
        for (i32 i = 0; i < 16; ++i) list[i] = first + i;
        for (i32 i = 16; i > 1; --i) std::swap(list[i - 1], list[random.next_int(i)]);
    };
    shuffled(xs, origin.x >> 4 << 4);
    shuffled(zs, origin.z >> 4 << 4);
    for (const i32 x : xs)
        for (const i32 z : zs) {
            const Pos chest{x, region.height(world::heightmap::kMotionBlockingNoLeaves, x, z), z};
            const u16 there = region.block(x, chest.y, z);
            bool dynamic = false;
            if (!world::is_air(there) && (!world::collision_boxes(there, dynamic).empty() || dynamic)) continue;
            region.set_block(x, chest.y, z, static_cast<u16>(blk::kChest), 2);
            if (region.block_entity(x, chest.y, z)) {  // RandomizableContainer.setBlockEntityLootTable
                const i64 seed = random.next_long();
                base::ByteBuf& tag = work_.tag;
                tag.clear();
                nbt::Writer w(tag);
                w.root(nbt::kCompound);
                w.put_string("LootTable", "minecraft:chests/spawn_bonus_chest");
                if (seed != 0) w.put_long("LootTableSeed", seed);
                end_block_entity(w, "minecraft:chest", chest);
                region.set_block_entity_tag(x, chest.y, z, {tag.data, tag.len});
            }
            for (const u32 d : kHorizontal) {
                const Pos torch{x + world::kStepX[d], chest.y, z + world::kStepZ[d]};
                // BaseTorchBlock.canSurvive: "canSupportCenter(level, pos.below(), Direction.UP)"
                if (world::face_sturdy_center(region.block(torch.x, torch.y - 1, torch.z), world::kUp))
                    region.set_block(torch.x, torch.y, torch.z, static_cast<u16>(blk::kTorch), 2);
            }
            return true;
        }
    return false;
}

// VoidStartPlatformFeature: the part that lies in the origin's chunk of a platform of stone about (8, 8) - three blocks over the
// origin -, with a block of cobblestone in its middle. (Elsewhere nothing is placed, and that is no failure.)
bool Decorator::place_void_start_platform(Pos origin) {
    const i32 cx = origin.x >> 4, cz = origin.z >> 4;
    if (std::max(std::abs(cx), std::abs(cz)) > 1) return true;
    for (i32 z = cz * 16; z <= cz * 16 + 15; ++z)
        for (i32 x = cx * 16; x <= cx * 16 + 15; ++x) {
            if (std::max(std::abs(8 - x), std::abs(8 - z)) > 16) continue;
            region_.set_block(x, origin.y + 3, z, static_cast<u16>(x == 8 && z == 8 ? blk::kCobblestone : blk::kStone), 2);
        }
    return true;
}

}  // namespace worldgen
