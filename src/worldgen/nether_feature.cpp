// SPDX-License-Identifier: GPL-3.0-or-later
// The features only the nether has: the deltas' pools of lava, blobs of basalt and blackstone,
// ancient debris, glowstone, the basalt's pillars and columns
// (net.minecraft.world.level.levelgen.feature of the 26.3 jar). Their rows are generated
// (gen_features.emit_nether); what they are made of - providers, predicates, numbers - is
// feature.cpp's.
#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "world/block.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/rules.hpp"

namespace worldgen {

namespace blk = proto::gen::block;

namespace {

bool is_block(u16 state, u32 of) { return world::block_of(state) == world::block_of(static_cast<u16>(of)); }

// BlockPos.withinBoxByManhattanDistance: the blocks within reach of `origin` on each axis, nearest
// first - of one distance by x, then y, then z, a block to the south before its mirror to the
// north. `visit` says false to stop.
template <class Visit>
void within_box_by_manhattan_distance(Pos origin, i32 reach_x, i32 reach_y, i32 reach_z, Visit&& visit) {
    const i32 max_depth = reach_x + reach_y + reach_z;
    for (i32 depth = 0; depth <= max_depth; ++depth) {
        const i32 max_x = std::min(reach_x, depth);
        for (i32 x = -max_x; x <= max_x; ++x) {
            const i32 max_y = std::min(reach_y, depth - std::abs(x));
            for (i32 y = -max_y; y <= max_y; ++y) {
                const i32 z = depth - std::abs(x) - std::abs(y);
                if (z > reach_z) continue;
                if (!visit(Pos{origin.x + x, origin.y + y, origin.z + z})) return;
                if (z != 0 && !visit(Pos{origin.x + x, origin.y + y, origin.z - z})) return;
            }
        }
    }
}

i32 manhattan(Pos a, Pos b) { return std::abs(a.x - b.x) + std::abs(a.y - b.y) + std::abs(a.z - b.z); }

// Math.round(float): the nearest int, a half up.
i32 java_round(float v) { return static_cast<i32>(std::floor(static_cast<double>(v) + 0.5)); }

// Direction.values(): down, up, north, south, west, east.
constexpr i32 kSix[6][3] = {{0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};

}  // namespace

// DeltaFeature: a pool - lava in the nether's deltas - and, nine times in ten, a rim of another
// block beside it: every block near the origin, nearest first, that is "clear" (isClear: not the
// pool's own block, none of a few the feature leaves alone, air above it and no air on any other
// side) becomes rim, and the block the rim's size away from it becomes pool if that is clear too.
bool Decorator::place_delta(const ft::Delta& delta, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    const auto clear = [&](Pos p) {
        const u16 state = region.block(p.x, p.y, p.z);
        if (is_block(state, delta.contents)) return false;
        // CANNOT_REPLACE
        for (const u32 kept : {blk::kBedrock, blk::kNetherBricks, blk::kNetherBrickFence, blk::kNetherBrickStairs,
                               blk::kNetherWart, blk::kChest, blk::kSpawner})
            if (is_block(state, kept)) return false;
        for (u32 d = 0; d < 6; ++d) {
            const bool air = world::is_air(region.block(p.x + kSix[d][0], p.y + kSix[d][1], p.z + kSix[d][2]));
            if (air != (d == 1)) return false;  // (Direction.UP is the second)
        }
        return true;
    };
    bool any = false;
    const bool spawn_rim = random.next_double() < 0.9;
    const i32 rim_x = spawn_rim ? sample(ft::kInts[delta.rim_size], random) : 0;
    const i32 rim_z = spawn_rim ? sample(ft::kInts[delta.rim_size], random) : 0;
    const bool has_rim = spawn_rim && rim_x != 0 && rim_z != 0;
    const i32 radius_x = sample(ft::kInts[delta.size], random);
    const i32 radius_z = sample(ft::kInts[delta.size], random);
    const i32 limit = std::max(radius_x, radius_z);
    if (!region.pay((2 * radius_x + 1) * (2 * radius_z + 1) * 12)) return false;
    within_box_by_manhattan_distance(origin, radius_x, 0, radius_z, [&](Pos p) {
        if (manhattan(p, origin) > limit) return false;
        if (!clear(p)) return true;
        if (has_rim) {
            any = true;
            region.set_block(p.x, p.y, p.z, delta.rim);
        }
        const Pos pool{p.x + rim_x, p.y, p.z + rim_z};
        if (clear(pool)) {
            any = true;
            region.set_block(pool.x, pool.y, pool.z, delta.contents);
        }
        return true;
    });
    return any;
}

// ReplaceBlobsFeature: from the origin down to the first block of the target's kind, and around that
// every such block within a blob of three radii becomes the other.
bool Decorator::place_replace_blobs(u16 target, u16 replace, const ft::Int& radius, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    // (origin.mutable().clamp(Y, level.getMinY() + 1, level.getMaxY()); findTarget)
    Pos centre = origin;
    centre.y = std::clamp(centre.y, region.min_y() + 1, region.min_y() + region.world_height() - 1);
    if (!region.pay(centre.y - region.min_y())) return false;
    for (;; --centre.y) {
        if (centre.y <= region.min_y() + 1) return false;
        if (is_block(region.block(centre.x, centre.y, centre.z), target)) break;
    }
    const i32 radius_x = sample(radius, random);
    const i32 radius_y = sample(radius, random);
    const i32 radius_z = sample(radius, random);
    const i32 limit = std::max(radius_x, std::max(radius_y, radius_z));
    bool any = false;
    if (!region.pay((2 * radius_x + 1) * (2 * radius_y + 1) * (2 * radius_z + 1) * 2)) return false;
    within_box_by_manhattan_distance(centre, radius_x, radius_y, radius_z, [&](Pos p) {
        if (manhattan(p, centre) > limit) return false;
        if (is_block(region.block(p.x, p.y, p.z), target)) {
            region.set_block(p.x, p.y, p.z, replace);
            any = true;
        }
        return true;
    });
    return any;
}

// ScatteredOreFeature: so many tries, each a block a little away from the origin - farther with
// every try, up to seven - that becomes the ore if its target holds and, for an ore that shuns the
// open, nothing beside it is air (AbstractOreFeature.canPlaceOre).
bool Decorator::place_scattered_ore(const ft::Ore& ore, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    const i32 tries = random.next_int(ore.size + 1);
    const float discard = ore.discard_chance_on_air_exposure;
    if (!region.pay(tries * (80 + i64{ore.targets} * 8))) return false;
    for (i32 i = 0; i < tries; ++i) {
        const float reach = static_cast<float>(std::min(i, 7));
        const auto away = [&] {  // getRandomPlacementInOneAxisRelativeToOrigin
            const float a = random.next_float();
            const float b = random.next_float();
            return java_round((a - b) * reach);
        };
        const i32 xd = away();
        const i32 yd = away();
        const i32 zd = away();
        const Pos at{origin.x + xd, origin.y + yd, origin.z + zd};
        const u16 state = region.block(at.x, at.y, at.z);
        for (u32 t = ore.first; t < static_cast<u32>(ore.first) + ore.targets; ++t) {
            if (!rule_holds(region_, ft::kRules[ft::kOreTargets[t].rule], state, at.y, random)) continue;
            bool can = true;
            if (discard > 0.0f && (discard >= 1.0f || random.next_float() < discard)) {
                for (u32 d = 0; d < 6 && can; ++d)
                    can = !world::is_air(region.block(at.x + kSix[d][0], at.y + kSix[d][1], at.z + kSix[d][2]));
            }
            if (!can) continue;
            region.set_block(at.x, at.y, at.z, ft::kOreTargets[t].state, 2);
            break;
        }
    }
    return true;
}

// RandomNeighborSpreadFeature: glowstone, and the wart blocks weeping vines hang from - a block at
// the origin, then attempts around it: a place the predicate lets go takes a block if exactly one
// of its six neighbours is of the accepted kind (the search ends at the second).
bool Decorator::place_neighbor_spread(const ft::NeighborSpread& spread, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    const ft::Provider& block = ft::kProviders[spread.provider];
    region.set_block(origin.x, origin.y, origin.z, state_of(block, random, origin), 2);
    const i32 attempts = sample(ft::kInts[spread.attempts], random);
    if (!region.pay(attempts * 24)) return false;
    for (i32 i = 0; i < attempts; ++i) {
        const i32 x = sample(ft::kInts[spread.xz_offset], random);
        const i32 y = sample(ft::kInts[spread.y_offset], random);
        const i32 z = sample(ft::kInts[spread.xz_offset], random);
        const Pos at{origin.x + x, origin.y + y, origin.z + z};
        if (!test(region, ft::kPredicates[spread.can_replace], at)) continue;
        i32 neighbours = 0;
        for (u32 d = 0; d < 6 && neighbours <= 1; ++d)
            neighbours +=
                in_state_set(spread.accepted_neighbors, region.block(at.x + kSix[d][0], at.y + kSix[d][1], at.z + kSix[d][2]));
        if (neighbours == 1) region.set_block(at.x, at.y, at.z, state_of(block, random, at), 2);
    }
    return true;
}

// SingleBlockPillarFeature: a pillar of the provider's block, up or down from the origin while the
// predicate lets go, a draw is under the chance (drawn also where the chance is 1) and the world
// goes on; where it ended, the feature that caps it.
bool Decorator::place_pillar(const ft::Pillar& pillar, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    const i32 step = pillar.up ? 1 : -1;
    Pos at = origin;
    while (test(region, ft::kPredicates[pillar.can_replace], at) && random.next_float() < pillar.chance_to_continue &&
           !region.outside_height(at.y) && region.pay(8)) {
        region.set_block(at.x, at.y, at.z, state_of(ft::kProviders[pillar.provider], random, at), 2);
        at.y += step;
    }
    at.y -= step;
    if (pillar.cap) place(pillar.cap - 1u, random, at, nullptr);  // (PlacedFeature.place: no biome is asked)
    return true;
}

// ProjectedRandomPatchySquare: the foot of a basalt pillar - a square around the place, a block of
// it left out the likelier the nearer a corner, each let down through what the predicate holds for
// by a few blocks and set only where the provider has a state for it there.
bool Decorator::place_patchy_square(const ft::PatchySquare& square, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    const i32 size = sample(ft::kInts[square.size], random);
    const i32 bound = size * size + 1;
    for (i32 dx = -size; dx <= size; ++dx)
        for (i32 dz = -size; dz <= size; ++dz) {
            const i32 probability = std::abs(dx) * std::abs(dz);
            if (random.next_int(bound) >= bound - probability) continue;
            Pos base{origin.x + dx, origin.y, origin.z + dz};
            // (At least one look below, also where it may not be let down at all.)
            for (i32 drop = square.max_projection_height;
                 region.pay(6) && test(region, ft::kPredicates[square.project_through], {base.x, base.y - 1, base.z});) {
                --base.y;
                if (--drop <= 0) break;
            }
            const i32 state = optional_state(ft::kProviders[square.provider], random, base);
            if (state >= 0) region.set_block(base.x, base.y, base.z, static_cast<u16>(state), 2);
        }
    return true;
}

// SteppedColumnClusterFeature: the basalt columns of the deltas - so many columns at random places
// around the origin, each lower the farther it is, and each itself a square of blocks standing on
// what is under them (down a few to the ground, or up a few to the air), lower towards its edge.
bool Decorator::place_column_cluster(const ft::ColumnCluster& cluster, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    const ft::Predicate& can_replace = ft::kPredicates[cluster.can_replace];
    const ft::Predicate& continue_through = ft::kPredicates[cluster.continue_through];
    // canPlaceAt: a block that may be replaced, over one that is neither air nor of what no column stands on.
    const auto can_place_at = [&](Pos p) {
        if (!test(region, can_replace, p)) return false;
        const u16 below = region.block(p.x, p.y - 1, p.z);
        return !world::is_air(below) && !in_state_set(cluster.cannot_place_on, below);
    };
    if (!can_place_at(origin)) return false;
    const i32 column_height = sample(ft::kInts[cluster.height], random);
    const i32 reach = std::min(column_height, sample(ft::kInts[cluster.cluster_reach], random));
    const i32 count = sample(ft::kInts[cluster.column_count], random);
    const i32 top_of_world = region.min_y() + region.world_height() - 1;
    bool placed = false;
    // BlockPos.randomBetweenClosed: x, y - of the one layer, drawn all the same - and z.
    for (i32 n = 0; n < count; ++n) {
        const i32 x = origin.x - reach + random.next_int(2 * reach + 1);
        random.next_int(1);
        const i32 z = origin.z - reach + random.next_int(2 * reach + 1);
        const Pos column{x, origin.y, z};
        const i32 blocks = column_height - manhattan(column, origin);
        if (blocks < 0) continue;
        const i32 column_reach = sample(ft::kInts[cluster.column_reach], random);
        if (!region.pay((2 * column_reach + 1) * (2 * column_reach + 1) * (blocks + 1) * 4)) return placed;
        // placeColumn (BlockPos.betweenClosed: x fastest, then z - the one layer of y between).
        for (i32 dz = -column_reach; dz <= column_reach; ++dz)
            for (i32 dx = -column_reach; dx <= column_reach; ++dx) {
                const Pos p{column.x + dx, column.y, column.z + dz};
                const i32 step_limit = std::abs(dx) + std::abs(dz);
                Pos cursor = p;
                bool found = false;
                if (test(region, can_replace, p)) {
                    // findSurface: down, as far as the block is from the column's middle.
                    for (i32 limit = step_limit; cursor.y > region.min_y() + 1 && limit > 0; --limit, --cursor.y)
                        if ((found = can_place_at(cursor))) break;
                } else {
                    // findAir: up, as far; never through what no column stands on.
                    for (i32 limit = step_limit; cursor.y <= top_of_world && limit > 0; --limit, ++cursor.y) {
                        const u16 state = region.block(cursor.x, cursor.y, cursor.z);
                        if (in_state_set(cluster.cannot_place_on, state)) break;
                        if ((found = world::is_air(state))) break;
                    }
                }
                if (!found) continue;
                for (i32 left = blocks - step_limit / 2; left >= 0; --left) {
                    if (test(region, can_replace, cursor)) {
                        region.set_block(cursor.x, cursor.y, cursor.z,
                                         state_of(ft::kProviders[cluster.provider], random, cursor));
                        placed = true;
                    } else if (!test(region, continue_through, cursor)) {
                        break;
                    }
                    ++cursor.y;
                }
            }
    }
    return placed;
}

}  // namespace worldgen
