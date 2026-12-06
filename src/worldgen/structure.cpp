// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/structure.hpp"

#include <cmath>

#include "worldgen/jmath.hpp"
#include "worldgen/mth.hpp"

#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

namespace worldgen {

namespace st = proto::gen::worldgen::structure;
namespace wg = proto::gen::worldgen;

namespace {

constexpr u64 kNoBiomes[2] = {0, 0};

bool has(const u64 biomes[2], u32 biome) { return (biomes[biome >> 6] >> (biome & 63)) & 1; }

// RandomSpreadType.evaluate
i32 spread(st::Spread type, StartRandom& random, i32 limit) {
    if (type == st::Spread::kLinear) return random.next_int(limit);
    const i32 a = random.next_int(limit);
    const i32 b = random.next_int(limit);
    return (a + b) / 2;
}

// Math.round(double): the nearest long, a half up - and the int a cast makes of it.
i32 java_round(double v) { return static_cast<i32>(static_cast<i64>(std::floor(v + 0.5))); }

}  // namespace

u32 structure_count() { return st::kStructureCount; }
std::string_view structure_name(u32 structure) { return st::kStructures[structure].name; }
u32 find_structure(std::string_view name) {
    for (u32 i = 0; i < st::kStructureCount; ++i)
        if (st::kStructures[i].name == name) return i;
    return ~0u;
}
u32 structure_tag_count() { return st::kTagCount; }
std::string_view structure_tag_name(u32 tag) { return st::kTags[tag].name; }
bool structure_tag(std::string_view name, std::vector<u16>& out) {
    for (const st::Tag& tag : st::kTags) {
        if (tag.name != name) continue;
        out.assign(st::kTagStructures + tag.first, st::kTagStructures + tag.first + tag.count);
        return true;
    }
    return false;
}
u64 ported_structures() {
    u64 ported = 0;
    for (u32 i = 0; i < st::kStructureCount; ++i)
        if (st::kStructures[i].ported) ported |= u64{1} << i;
    return ported;
}

// ---------------------------------------------------------------------------- the climate of a start

u16 StartClimate::biome(i32 qx, i32 qy, i32 qz) {
    // Climate.Sampler.sample: the six functions at the cell's block, each by itself.
    const i32 x = qx << 2, y = qy << 2, z = qz << 2;
    const float temperature = sampler.value(wg::root::kRouterTemperature, x, y, z);
    const float vegetation = sampler.value(wg::root::kRouterVegetation, x, y, z);
    const float continents = sampler.value(wg::root::kRouterContinents, x, y, z);
    const float erosion = sampler.value(wg::root::kRouterErosion, x, y, z);
    const float depth = sampler.value(wg::root::kRouterDepth, x, y, z);
    const float ridges = sampler.value(wg::root::kRouterRidges, x, y, z);
    last = climate_search(climate_target(temperature, vegetation, continents, erosion, depth, ridges), last);
    return climate_biome(last);
}

bool StartClimate::could_exist_in_column(const u64 biomes[2], i32 x, i32 z, i32 min_y, i32 max_y) {
    const i32 qx = x >> 2, qz = z >> 2, min_qy = min_y >> 2, max_qy = max_y >> 2;
    // MultiNoiseBiomeSource.createResolverForChunk: the six functions over the column's cells, each as a volume.
    const Volume v{1, max_qy - min_qy + 1, 1, qx << 2, min_qy << 2, qz << 2, 4, 4, 4};
    Scratch& scratch = sampler.scratch();
    const Scratch::Mark mark = scratch.mark();
    const u32 size = v.size();
    float* climate = scratch.take(size * 6);
    static constexpr u32 kRoots[6] = {wg::root::kRouterTemperature, wg::root::kRouterVegetation, wg::root::kRouterContinents,
                                      wg::root::kRouterErosion,     wg::root::kRouterDepth,      wg::root::kRouterRidges};
    for (u32 i = 0; i < 6; ++i) sampler.volume(kRoots[i], climate + i * size, v);
    bool could = false;
    for (i32 qy = 0; qy < v.size_y && !could; ++qy) {
        const u32 at = v.index(0, qy, 0);
        last = climate_search(climate_target(climate[at], climate[size + at], climate[2 * size + at], climate[3 * size + at],
                                             climate[4 * size + at], climate[5 * size + at]),
                              last);
        could = has(biomes, climate_biome(last));
    }
    scratch.release(mark);
    return could;
}

// ---------------------------------------------------------------------------- placements

StructurePlacements::StructurePlacements(const Overworld& world, u64 enabled) : world_(world), enabled_(enabled) {
    static_assert(st::kStructureCount <= 64 && st::kSetCount <= 32);
    for (u32 set = 0; set < st::kSetCount; ++set) {
        const st::Set& s = st::kSets[set];
        // ChunkGeneratorStructureState.hasBiomesForStructureSet: one of its structures has a biome of this world.
        for (u32 e = s.first; e < static_cast<u32>(s.first + s.entries); ++e) {
            const u64* of = biomes(st::kEntries[e].structure);
            if ((of[0] & st::kPossibleBiomes[0]) | (of[1] & st::kPossibleBiomes[1])) possible_ |= 1u << set;
        }
        if (!s.rings || !possible(set)) continue;
        // ChunkGeneratorStructureState.generateRingPositions: the places the rings alone give, and
        // for each the source its search for a biome will draw from.
        DCHECK(ring_set_ == ~0u);
        ring_set_ = set;
        ring_count_ = static_cast<u32>(s.count);
        rings_ = std::make_unique<Ring[]>(ring_count_);
        const i32 distance = s.spacing, count = s.count;
        i32 spread_now = s.separation;
        LegacyRandom random(world.seed());  // (createForNormal: the rings' seed is the world's)
        double angle = random.next_double() * 3.141592653589793 * 2.0;
        i32 in_circle = 0, circle = 0;
        for (i32 i = 0; i < count; ++i) {
            const double dist = static_cast<double>(4 * distance + distance * circle * 6) +
                                (random.next_double() - 0.5) * (static_cast<double>(distance) * 2.5);
            const i32 x = java_round(jmath::cos(angle) * dist);
            const i32 z = java_round(jmath::sin(angle) * dist);
            rings_[i] = {x, z, random.next_long()};  // (RandomSource.fork: a source of the next long)
            angle += 6.283185307179586 / static_cast<double>(spread_now);
            if (++in_circle == spread_now) {
                ++circle;
                in_circle = 0;
                spread_now += 2 * spread_now / (circle + 1);
                spread_now = std::min(spread_now, count - i);
                angle += random.next_double() * 3.141592653589793 * 2.0;
            }
        }
    }
}

const u64* StructurePlacements::biomes(u32 structure) const {
    return enabled_ >> structure & 1 ? st::kStructures[structure].biomes : kNoBiomes;
}

ChunkAt StructurePlacements::potential_chunk(u32 set, i32 cx, i32 cz) const {
    const st::Set& s = st::kSets[set];
    const i32 gx = floor_div(cx, s.spacing), gz = floor_div(cz, s.spacing);
    StartRandom random{LegacyRandom(0)};
    random.set_large_feature_with_salt(world_.seed(), gx, gz, s.salt);
    const i32 limit = s.spacing - s.separation;
    const i32 sx = spread(s.spread, random, limit);
    const i32 sz = spread(s.spread, random, limit);
    return {gx * s.spacing + sx, gz * s.spacing + sz};
}

bool StructurePlacements::passes_frequency(u32 set, i32 cx, i32 cz) const {
    const st::Set& s = st::kSets[set];
    if (s.frequency >= 1.0f) return true;
    const i64 seed = world_.seed();
    StartRandom random{LegacyRandom(0)};
    switch (s.reduction) {
        case st::Reduction::kDefault:
            // probabilityReducer: setLargeFeatureWithSalt(seed, salt, x, z) - the salt where the x goes,
            // the x where the z goes and the z as the salt, as vanilla has it.
            random.set_large_feature_with_salt(seed, s.salt, cx, cz);
            return random.next_float() < s.frequency;
        case st::Reduction::kLegacyType1: {
            // legacyPillagerOutpostReducer: the chunk's place in sixteens, as ints, against the seed.
            const i32 x = cx >> 4, z = cz >> 4;
            random.set_seed(static_cast<i64>(x ^ static_cast<i32>(static_cast<u32>(z) << 4)) ^ seed);
            random.next_int();
            return random.next_int(static_cast<i32>(1.0f / s.frequency)) == 0;
        }
        case st::Reduction::kLegacyType2:
            random.set_large_feature_with_salt(seed, cx, cz, 10387320);  // legacyArbitrarySaltProbabilityReducer
            return random.next_float() < s.frequency;
        case st::Reduction::kLegacyType3:
            random.set_large_feature_seed(seed, cx, cz);  // legacyProbabilityReducerWithDouble
            return random.next_double() < static_cast<double>(s.frequency);
    }
    return false;
}

ChunkAt StructurePlacements::ring(u32 index, RingSearch& search) const {
    if (search.known.size() != ring_count_) {
        search.known.assign(ring_count_, 0);
        search.found.assign(ring_count_, {});
    }
    if (search.known[index]) return search.found[index];
    // BiomeSource.findBiomeHorizontal around the middle of the chunk the rings gave, 112 blocks
    // each way, cell by cell - z, then x: the first cell of a preferred biome, and each later one
    // instead with one chance in as many as were found (a draw each).
    const Ring& ring = rings_[index];
    const u64* preferred = st::kSets[ring_set_].preferred;
    const i32 centre_x = (ring.x * 16 + 8) >> 2, centre_z = (ring.z * 16 + 8) >> 2;
    constexpr i32 kRadius = 112 >> 2;
    search.sampler.reset();  // (createCachingResolver: a context of the search's own)
    StartClimate climate{search.sampler};
    LegacyRandom random(ring.fork);
    ChunkAt at = {ring.x, ring.z};
    i32 found = 0;
    for (i32 z = -kRadius; z <= kRadius; ++z)
        for (i32 x = -kRadius; x <= kRadius; ++x) {
            const i32 qx = centre_x + x, qz = centre_z + z;
            if (!has(preferred, climate.biome(qx, 0, qz))) continue;
            if (found == 0 || random.next_int(found + 1) == 0) at = {qx >> 2, qz >> 2};
            ++found;
        }
    search.found[index] = at;
    search.known[index] = 1;
    return at;
}

bool StructurePlacements::placement_chunk(u32 set, i32 cx, i32 cz, RingSearch& search) const {
    const st::Set& s = st::kSets[set];
    if (!s.rings) return potential_chunk(set, cx, cz) == ChunkAt{cx, cz};
    // ConcentricRingsStructurePlacement: one of the ring's places. A search moves a start seven
    // chunks at most from where the rings put it, so only the starts that near are asked where they are.
    for (u32 i = 0; i < ring_count_; ++i) {
        if (std::abs(rings_[i].x - cx) > 8 || std::abs(rings_[i].z - cz) > 8) continue;
        if (ring(i, search) == ChunkAt{cx, cz}) return true;
    }
    return false;
}

bool StructurePlacements::is_structure_chunk(u32 set, i32 cx, i32 cz, RingSearch& search) const {
    if (!placement_chunk(set, cx, cz, search) || !passes_frequency(set, cx, cz)) return false;
    // ExclusionZone.isPlacementForbidden: no chunk of the other set within so many chunks
    // (ChunkGeneratorStructureState.hasStructureChunkInRange - where that set's starts may be, not where one is).
    const st::Set& s = st::kSets[set];
    if (s.exclusion_set < 0) return true;
    const u32 other = static_cast<u32>(s.exclusion_set);
    for (i32 x = cx - s.exclusion_chunks; x <= cx + s.exclusion_chunks; ++x)
        for (i32 z = cz - s.exclusion_chunks; z <= cz + s.exclusion_chunks; ++z)
            if (is_structure_chunk(other, x, z, search)) return false;
    return true;
}

// ---------------------------------------------------------------------------- what a chunk tries

void create_structures(const StructurePlacements& placements, i64 seed, i32 cx, i32 cz, RingSearch& search, StartAttempt attempt,
                       void* ctx) {
    for (u32 set = 0; set < st::kSetCount; ++set) {
        if (!placements.possible(set) || !placements.is_structure_chunk(set, cx, cz, search)) continue;
        const st::Set& s = st::kSets[set];
        const st::Entry* entries = st::kEntries + s.first;
        if (s.entries == 1) {
            attempt(ctx, entries[0].structure);
            continue;
        }
        // Which of them, by their weights - and of the rest, when that one does not start.
        constexpr u32 kMost = 32;
        DCHECK(s.entries <= kMost);
        u16 left[kMost];
        u32 count = s.entries;
        i32 total = 0;
        for (u32 i = 0; i < count; ++i) {
            left[i] = static_cast<u16>(i);
            total += entries[i].weight;
        }
        StartRandom random{LegacyRandom(0)};
        random.set_large_feature_seed(seed, cx, cz);
        while (count != 0) {
            i32 choice = random.next_int(total);
            u32 index = 0;
            for (; index < count; ++index) {
                choice -= entries[left[index]].weight;
                if (choice < 0) break;
            }
            const st::Entry& picked = entries[left[index]];
            if (attempt(ctx, picked.structure)) break;
            for (u32 i = index; i + 1 < count; ++i) left[i] = left[i + 1];
            --count;
            total -= picked.weight;
        }
    }
}

}  // namespace worldgen
