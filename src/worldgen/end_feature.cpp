// SPDX-License-Identifier: GPL-3.0-or-later
// The end's features (net.minecraft.world.level.levelgen.feature of the 26.3 jar): EndIslandFeature,
// EndGatewayFeature, EndSpikeFeature, ChorusPlantFeature, EndPlatformFeature - what the end's biomes
// place in a chunk that is made - and EndPodiumFeature, which the dragon's fight alone places, as it does a
// gateway and a spike of its own (server/end/fight.cpp, in a Region of the living world: Game::live_run).
#include <algorithm>
#include <cmath>

#include "nbt/nbt.hpp"
#include "worldgen/end_spikes.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/jmath.hpp"
#include "worldgen/props.hpp"

namespace worldgen {

namespace blk = proto::gen::block;

namespace {

// Mth.floor(float), Mth.ceil(float), of the few blocks an island is wide.
i32 floor_float(float v) { return static_cast<i32>(std::floor(v)); }
i32 ceil_float(float v) { return static_cast<i32>(std::ceil(v)); }

bool is_chorus(u16 state) {
    const u32 block = world::block_of(state);
    return block == world::block_of(blk::kChorusPlant) || block == world::block_of(blk::kChorusFlower);
}

// Direction.Plane.HORIZONTAL, in its order: north, east, south, west.
constexpr i32 kHorizontal[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};
constexpr u32 opposite(u32 d) { return (d + 2) & 3; }

// ChorusFlowerBlock.generatePlant and growTreeRecursive, in a region (every block set with flags 2).
struct Chorus {
    Region& region;
    FeatureRandom& random;
    u32 supports;  // BlockTags.SUPPORTS_CHORUS_PLANT
    u16 flower;    // a chorus flower of AGE 5
    Pos start;
    i32 max_spread;

    bool empty(i32 x, i32 y, i32 z) { return world::is_air(region.block(x, y, z)); }

    // allNeighborsEmpty: the four beside it but the one `ignore` is (4: none) hold nothing.
    bool neighbours_empty(Pos p, u32 ignore) {
        for (u32 d = 0; d < 4; ++d)
            if (d != ignore && !empty(p.x + kHorizontal[d][0], p.y, p.z + kHorizontal[d][1])) return false;
        return true;
    }

    // ChorusPlantBlock.getStateWithConnections, of the plant's default state.
    u16 connected(i32 x, i32 y, i32 z) {
        const u16 down = region.block(x, y - 1, z), up = region.block(x, y + 1, z), north = region.block(x, y, z - 1),
                  east = region.block(x + 1, y, z), south = region.block(x, y, z + 1), west = region.block(x - 1, y, z);
        u16 state = static_cast<u16>(blk::kChorusPlant);
        state = prop::with_flag(state, prop::Prop::kDown, is_chorus(down) || in_state_set(supports, down));
        state = prop::with_flag(state, prop::Prop::kUp, is_chorus(up));
        state = prop::with_flag(state, prop::Prop::kNorth, is_chorus(north));
        state = prop::with_flag(state, prop::Prop::kEast, is_chorus(east));
        state = prop::with_flag(state, prop::Prop::kSouth, is_chorus(south));
        state = prop::with_flag(state, prop::Prop::kWest, is_chorus(west));
        return state;
    }

    void plant(i32 x, i32 y, i32 z) { region.set_block(x, y, z, connected(x, y, z), 2); }

    void grow(Pos current, i32 depth) {
        i32 height = random.next_int(4) + 1;
        if (depth == 0) ++height;
        for (i32 i = 0; i < height; ++i) {
            const Pos target{current.x, current.y + i + 1, current.z};
            if (!neighbours_empty(target, 4)) return;
            plant(target.x, target.y, target.z);
            plant(target.x, target.y - 1, target.z);
        }
        bool placed_stem = false;
        if (depth < 4) {
            i32 stems = random.next_int(4);
            if (depth == 0) ++stems;
            for (i32 i = 0; i < stems; ++i) {
                const u32 d = static_cast<u32>(random.next_int(4));  // getRandomDirection: Util.getRandom of the four
                const Pos target{current.x + kHorizontal[d][0], current.y + height, current.z + kHorizontal[d][1]};
                if (std::abs(target.x - start.x) >= max_spread || std::abs(target.z - start.z) >= max_spread) continue;
                if (!empty(target.x, target.y, target.z) || !empty(target.x, target.y - 1, target.z) ||
                    !neighbours_empty(target, opposite(d)))
                    continue;
                placed_stem = true;
                plant(target.x, target.y, target.z);
                plant(target.x + kHorizontal[opposite(d)][0], target.y, target.z + kHorizontal[opposite(d)][1]);
                grow(target, depth + 1);
            }
        }
        if (!placed_stem) region.set_block(current.x, current.y + height, current.z, flower, 2);
    }
};

}  // namespace

// EndSpikeFeature.getSpikesForLevel and SpikeCacheLoader.load: ten pillars on a circle of 42 blocks,
// their sizes shuffled by a source of sixteen bits of the seed ("random.nextLong() & 65535L" of a
// SingleThreadedRandomSource - the legacy one - seeded with the level's seed).
void end_spikes_of(i64 seed, EndSpike (&out)[kEndSpikes]) {
    LegacyRandom by_seed(seed);
    const i64 key = by_seed.next_long() & 65535;
    i32 sizes[10];
    for (i32 i = 0; i < 10; ++i) sizes[i] = i;
    LegacyRandom random(key);
    for (i32 i = 10; i > 1; --i) {  // Util.toShuffledList(IntStream.range(0, 10), random)
        const i32 swap_to = random.next_int(i);
        const i32 was = sizes[swap_to];
        sizes[swap_to] = sizes[i - 1];
        sizes[i - 1] = was;
    }
    for (i32 i = 0; i < 10; ++i) {
        // "2.0 * (-Math.PI + 0.3141592653589793 * i)", between -2 pi and -0.2 pi: our sine and cosine take
        // the angle turned the other way (they are the nearest double, and odd and even as the true ones
        // are). Only Mth.floor of 42 times them counts - and their sign where they are nought: -1 at -pi.
        const double angle = 2.0 * (-3.141592653589793 + 0.3141592653589793 * static_cast<double>(i));
        out[i].x = static_cast<i32>(std::floor(42.0 * jmath::cos_own(-angle)));
        out[i].z = static_cast<i32>(std::floor(42.0 * -jmath::sin_own(-angle)));
        const i32 size = sizes[i];
        out[i].radius = 2 + size / 3;
        out[i].height = 76 + size * 3;
        out[i].guarded = size == 1 || size == 2;
    }
}

namespace {

// EndIslandFeature: a small island of end stone in the void, a disc a layer that narrows downwards.
template <class Random>
bool end_island(Region& region, Random& random, Pos o) {
    float size = static_cast<float>(random.next_int(3)) + 4.0f;
    if (!region.pay(1024)) return false;
    for (i32 y = 0; size > 0.5f; --y) {
        for (i32 x = floor_float(-size); x <= ceil_float(size); ++x)
            for (i32 z = floor_float(-size); z <= ceil_float(size); ++z) {
                if (static_cast<float>(x * x + z * z) > (size + 1.0f) * (size + 1.0f)) continue;
                region.set_block(o.x + x, o.y + y, o.z + z, blk::kEndStone, 3);
            }
        const float shrink = static_cast<float>(random.next_int(2)) + 0.5f;
        size = size - shrink;
    }
    return true;
}

}  // namespace

bool Decorator::place_end_island(FeatureRandom& random, Pos o) { return end_island(region_, random, o); }

// ...as a gateway that finds no ground places it (TheEndGatewayBlockEntity.findOrCreateValidTeleportPos): drawn from the place
// alone, "RandomSource.create(newExitPortalPos.asLong())" - the legacy source.
bool Decorator::place_end_island_at(i64 seed, Pos o) {
    LegacyRandom random(seed);
    return end_island(region_, random, o);
}

// EndGatewayFeature: a gateway between bedrock, open to the four sides, whose block entity is told
// where it leads (TheEndGatewayBlockEntity.setExitPosition), if the feature knows (`exit`: three ints, or null -
// one that is to find its exit when somebody goes through). Every block with Feature.setBlock (flags 3), in
// BlockPos.betweenClosed's order: x, then y, then z.
bool Decorator::place_end_gateway(const i32* exit, bool exact, Pos o) {
    Region& region = region_;
    region.charge(1000);
    for (i32 z = o.z - 1; z <= o.z + 1; ++z)
        for (i32 y = o.y - 2; y <= o.y + 2; ++y)
            for (i32 x = o.x - 1; x <= o.x + 1; ++x) {
                const bool same_x = x == o.x, same_y = y == o.y, same_z = z == o.z;
                const bool end = std::abs(y - o.y) == 2;
                if (same_x && same_y && same_z) {
                    region.set_block(x, y, z, blk::kEndGateway, 3);
                    if (!exit || !region.block_entity(x, y, z)) continue;
                    // What a gateway's block entity saves (saveAdditional): its age, nought as it is made,
                    // where it leads, and ExactTeleport only where it is true.
                    base::ByteBuf tag;
                    nbt::Writer w(tag);
                    w.root(nbt::kCompound);
                    w.put_long("Age", 0);
                    if (exact) w.put_byte("ExactTeleport", 1);
                    w.begin_compound("components");
                    w.end_compound();
                    const i32 exit_portal[3] = {exit[0], exit[1], exit[2]};  // (BlockPos.CODEC: an int array)
                    w.put_int_array("exit_portal", exit_portal);
                    w.put_string("id", "minecraft:end_gateway");
                    w.put_int("x", x);
                    w.put_int("y", y);
                    w.put_int("z", z);
                    w.end_compound();
                    region.set_block_entity_tag(x, y, z, {tag.data, tag.len});
                } else if (same_y) {
                    region.set_block(x, y, z, world::kAir, 3);
                } else if (end && same_x && same_z) {
                    region.set_block(x, y, z, blk::kBedrock, 3);
                } else if ((same_x || same_z) && !end) {
                    region.set_block(x, y, z, blk::kBedrock, 3);
                } else {
                    region.set_block(x, y, z, world::kAir, 3);
                }
            }
    return true;
}

// EndSpikeFeature.placeSpike, up to its crystal: obsidian up to its height and air around it above y 65, bars round
// the top of a guarded one. Blocks with Feature.setBlock (flags 3).
void Decorator::place_spike_pillar(const EndSpike& spike) {
    Region& region = region_;
    const i32 r = spike.radius;
    const double within = static_cast<double>(r * r + 1);
    for (i32 z = spike.z - r; z <= spike.z + r; ++z)
        for (i32 y = region.min_y(); y <= spike.height + 10; ++y)
            for (i32 x = spike.x - r; x <= spike.x + r; ++x) {
                // distToLowCornerSqr(centerX, y, centerZ), in doubles
                const double dx = static_cast<double>(x) - static_cast<double>(spike.x);
                const double dz = static_cast<double>(z) - static_cast<double>(spike.z);
                if (dx * dx + dz * dz <= within && y < spike.height)
                    region.set_block(x, y, z, blk::kObsidian, 3);
                else if (y > 65)
                    region.set_block(x, y, z, world::kAir, 3);
            }
    if (!spike.guarded) return;
    for (i32 dx = -2; dx <= 2; ++dx)
        for (i32 dz = -2; dz <= 2; ++dz)
            for (i32 dy = 0; dy <= 3; ++dy) {
                const bool x_side = std::abs(dx) == 2, z_side = std::abs(dz) == 2, top = dy == 3;
                if (!x_side && !z_side && !top) continue;
                const bool x_edge = dx == -2 || dx == 2 || top, z_edge = dz == -2 || dz == 2 || top;
                u16 bars = static_cast<u16>(blk::kIronBars);
                bars = prop::with_flag(bars, prop::Prop::kNorth, x_edge && dz != -2);
                bars = prop::with_flag(bars, prop::Prop::kSouth, x_edge && dz != 2);
                bars = prop::with_flag(bars, prop::Prop::kWest, z_edge && dx != -2);
                bars = prop::with_flag(bars, prop::Prop::kEast, z_edge && dx != 2);
                region.set_block(spike.x + dx, spike.height + dy, spike.z + dz, bars, 3);
            }
}

// ...and behind the crystal what it stands on: bedrock under its blockPosition, and there FireBlock.getState - which over
// bedrock is plain fire as it is placed (bedrock is no soul fire's base, and its top is sturdy:
// FireBlock.getStateForPlacement's default).
void Decorator::place_spike_top(const EndSpike& spike) {
    region_.set_block(spike.x, spike.height, spike.z, blk::kBedrock, 3);
    region_.set_block(spike.x, spike.height + 1, spike.z, blk::kFire, 3);
}

// EndSpikeFeature, of the level's ten spikes - or of those that a data pack's says itself: the one whose middle is in the chunk,
// and an end crystal on it.
bool Decorator::place_end_spike(const ft::Feature& feature, FeatureRandom& random, Pos origin) {
    const bool invulnerable = feature.a & 1;
    const i32* const target = feature.a >> 1 ? ft::kFixedPositions[(feature.a >> 1) - 1] : nullptr;
    EndSpike of_the_level[kEndSpikes];
    if (feature.c == 0) end_spikes_of(region_.world().seed(), of_the_level);
    const u32 count = feature.c ? feature.c : kEndSpikes;
    if (!region_.pay(i64{count} + (feature.c ? 0 : 2000))) return false;
    for (u32 i = 0; i < count; ++i) {
        EndSpike spike;
        if (feature.c) {
            const ft::Spike& own = ft::kSpikes[feature.b + i];
            // (A radius below nought is one: BlockPos.betweenClosed goes from the lesser corner, and what lies near is asked by
            // its square.)
            spike = {own.x, own.z, static_cast<i32>(std::min<i64>(std::abs(i64{own.radius}), 1 << 20)), own.height, own.guarded};
        } else {
            spike = of_the_level[i];
        }
        if (spike.x >> 4 != origin.x >> 4 || spike.z >> 4 != origin.z >> 4) continue;  // isCenterWithinChunk
        // (Of any radius and any height. What lies beyond the chunks around is nobody's to write, in vanilla either.)
        const i64 side = 2 * i64{spike.radius} + 1, up = i64{spike.height} + 11 - region_.min_y();
        if (side > 1024 || up > 8192 || !region_.pay(side * side * std::max<i64>(up, 0))) return region_.stop(), false;
        place_spike_pillar(spike);
        // The crystal (EntityTypes.END_CRYSTAL.create, snapTo the middle of the block over the spike,
        // turned at random), as the tag it is to be made of: what it is, where, and whether it can be hurt
        // (setPermanentlyInvulnerable, saved as Invulnerable).
        const float yaw = random.next_float() * 360.0f;
        base::ByteBuf tag;
        nbt::Writer w(tag);
        w.root(nbt::kCompound);
        w.put_string("id", "minecraft:end_crystal");
        w.begin_list("Pos", nbt::kDouble, 3);
        w.put_double(static_cast<double>(spike.x) + 0.5);
        w.put_double(static_cast<double>(spike.height + 1));
        w.put_double(static_cast<double>(spike.z) + 0.5);
        w.begin_list("Rotation", nbt::kFloat, 2);
        w.put_float(yaw);
        w.put_float(0.0f);
        if (invulnerable) w.put_byte("Invulnerable", 1);
        if (target) w.put_int_array("beam_target", {target, 3});
        w.end_compound();
        region_.add_entity(spike.x, spike.z, {tag.data, tag.len});
        place_spike_top(spike);
    }
    return true;
}

// EndPodiumFeature: the way home, lit (`active`) or not - a bowl of bedrock with a pillar in it and four torches, end stone
// under its rim, and nothing over it as high as a ball about it reaches. What it is lit over breaks and drops
// (dropPreviousAndSetBlock); all else is set (Feature.setBlock, flags 3), in BlockPos.betweenClosed's order.
bool Decorator::place_end_podium(bool active, Pos o) {
    Region& region = region_;
    const auto drop_and_set = [&](i32 x, i32 y, i32 z, u16 state) {
        // "if (!level.getBlockState(pos).is(block)) { level.destroyBlock(pos, true, null); setBlock(level, pos, ...); }"
        if (world::block_of(region.block(x, y, z)) == world::block_of(state)) return;
        region.destroy_block(x, y, z);
        region.set_block(x, y, z, state, 3);
    };
    for (i32 z = o.z - 4; z <= o.z + 4; ++z)
        for (i32 y = o.y - 1; y <= o.y + 32; ++y)
            for (i32 x = o.x - 4; x <= o.x + 4; ++x) {
                // Vec3i.closerThan(origin, 2.5) and (origin, 3.5): "distSqr(pos) < Mth.square(distance)"
                const i32 dx = x - o.x, dy = y - o.y, dz = z - o.z, d2 = dx * dx + dy * dy + dz * dz;
                const bool inside_rim = d2 <= 6;       // (6.25)
                if (!inside_rim && d2 > 12) continue;  // (12.25)
                if (y < o.y) {
                    if (inside_rim)
                        region.set_block(x, y, z, blk::kBedrock, 3);
                    else if (active)
                        drop_and_set(x, y, z, blk::kEndStone);
                    else
                        region.set_block(x, y, z, blk::kEndStone, 3);
                } else if (y > o.y) {
                    if (active)
                        drop_and_set(x, y, z, world::kAir);
                    else
                        region.set_block(x, y, z, world::kAir, 3);
                } else if (!inside_rim) {
                    region.set_block(x, y, z, blk::kBedrock, 3);
                } else if (active) {
                    drop_and_set(x, y, z, blk::kEndPortal);
                } else {
                    region.set_block(x, y, z, world::kAir, 3);
                }
            }
    for (i32 up = 0; up < 4; ++up) region.set_block(o.x, o.y + up, o.z, blk::kBedrock, 3);
    // "centerOfPillar.relative(face)": WALL_TORCH, whose states are its FACING in its order: north, south, west, east.
    static constexpr u16 kFacing[4] = {0, 3, 1, 2};  // (of kHorizontal's: north, east, south, west)
    for (u32 d = 0; d < 4; ++d)
        region.set_block(o.x + kHorizontal[d][0], o.y + 2, o.z + kHorizontal[d][1],
                         static_cast<u16>(blk::kWallTorch + kFacing[d]), 3);
    return true;
}

// ChorusPlantFeature: a chorus plant on end stone where there is room - ChorusFlowerBlock.generatePlant,
// eight blocks of spread at most.
bool Decorator::place_chorus_plant(u32 supports, u16 flower, FeatureRandom& random, Pos o) {
    Region& region = region_;
    if (!world::is_air(region.block(o.x, o.y, o.z)) || !in_state_set(supports, region.block(o.x, o.y - 1, o.z))) return false;
    if (!region.pay(4096)) return false;
    Chorus chorus{region, random, supports, flower, o, 8};
    chorus.plant(o.x, o.y, o.z);
    chorus.grow(o, 0);
    return true;
}

// EndPlatformFeature: createEndPlatform(level, origin, false) - five by five of obsidian and three of air
// over it, setBlockAndUpdate where the block is not that already ("is(block)": air is air of its own kind).
bool Decorator::place_end_platform(Pos o) {
    region_.charge(1000);
    for (i32 dz = -2; dz <= 2; ++dz)
        for (i32 dx = -2; dx <= 2; ++dx)
            for (i32 dy = -1; dy < 3; ++dy) {
                const u16 block = dy == -1 ? static_cast<u16>(blk::kObsidian) : world::kAir;
                if (region_.block(o.x + dx, o.y + dy, o.z + dz) == block) continue;
                region_.set_block(o.x + dx, o.y + dy, o.z + dz, block, 3);
            }
    return true;
}

}  // namespace worldgen
