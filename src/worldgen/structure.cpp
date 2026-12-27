// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/structure.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "base/few.hpp"
#include "world/generator.hpp"
#include "worldgen/jmath.hpp"
#include "worldgen/mth.hpp"
#include "worldgen/names.hpp"

#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

namespace worldgen {

namespace st = proto::gen::worldgen::structure;
namespace wg = proto::gen::worldgen;

namespace {

// RandomSpreadType.evaluate
i32 spread(st::Spread type, StartRandom& random, i32 limit) {
    if (type == st::Spread::kLinear) return random.next_int(limit);
    const i32 a = random.next_int(limit);
    const i32 b = random.next_int(limit);
    return (a + b) / 2;
}

// Math.round(double): the nearest long, a half up - and the int a cast makes of it.
// (A file may say what makes it no number at all - rings of a spread of nought -: that is nought, as in Java.)
i32 java_round(double v) { return v == v ? static_cast<i32>(static_cast<i64>(std::floor(v + 0.5))) : 0; }

// (int)float, as Java casts.
i32 java_int(float v) {
    if (v != v) return 0;
    return v >= 2147483648.0f ? INT32_MAX : v < -2147483648.0f ? INT32_MIN : static_cast<i32>(v);
}

}  // namespace

u32 structure_count() { return std::size(st::kStructures); }
std::string_view structure_name(u32 structure) { return st::kStructures[structure].name; }
u32 find_structure(std::string_view name) {
    for (u32 i = 0; i < structure_count(); ++i)
        if (is_named(st::kStructures[i].name, name)) return i;
    return ~0u;
}
u32 structure_tag_count() { return std::size(st::kTags); }
std::string_view structure_tag_name(u32 tag) { return st::kTags[tag].name; }
bool structure_tag(std::string_view name, std::vector<u16>& out) {
    for (const st::Tag& tag : st::kTags) {
        if (!is_named(tag.name, name)) continue;
        out.assign(&st::kTagStructures[tag.first], &st::kTagStructures[tag.first] + tag.count);
        return true;
    }
    return false;
}
base::Bits ported_structures() {
    base::Bits ported;
    for (u32 i = 0; i < structure_count(); ++i)
        if (st::kStructures[i].ported) ported.set(i);
    return ported;
}

u32 own_structure_count() { return std::size(st::jar::kStructures); }
base::Bits own_structures() {
    base::Bits own;
    for (u32 i = 0; i < std::size(st::jar::kStructures); ++i)
        if (st::jar::kStructures[i].ported) own.set(i);
    return own;
}

base::Bits with_those_of_packs(base::Bits own) {
    if (!base::BitView(own).any()) return own;
    for (u32 i = st::kStructureCount; i < structure_count(); ++i)
        if (st::kStructures[i].ported) own.set(i);
    return own;
}

// ---------------------------------------------------------------------------- the climate of a start

u16 StartClimate::biome(i32 qx, i32 qy, i32 qz) {
    return only >= 0 ? static_cast<u16>(only) : biome_by_value(sampler, of, qx, qy, qz, last);
}

bool StartClimate::could_exist_in_column(base::BitView biomes, i32 x, i32 z, i32 min_y, i32 max_y) {
    const wg::Preset& preset = of.preset;
    const i32 qx = x >> 2, qz = z >> 2, min_qy = min_y >> 2, max_qy = max_y >> 2;
    if (preset.biome_source != wg::BiomeSource::kMultiNoise) {
        // BiomeSource.createResolverForChunk: the resolver itself, a cell at a time.
        for (i32 qy = min_qy; qy <= max_qy; ++qy)
            if (biomes.has(biome(qx, qy, qz))) return true;
        return false;
    }
    // MultiNoiseBiomeSource.createResolverForChunk: the six functions over the column's cells, each as a volume.
    const Volume v{1, max_qy - min_qy + 1, 1, qx << 2, min_qy << 2, qz << 2, 4, 4, 4};
    Scratch& scratch = sampler.scratch();
    const Scratch::Mark mark = scratch.mark();
    const u32 size = v.size();
    float* climate = scratch.take(size * 6);
    const u32 roots[6] = {preset.temperature, preset.vegetation, preset.continents, preset.erosion, preset.depth, preset.ridges};
    for (u32 i = 0; i < 6; ++i) sampler.volume(roots[i], climate + i * size, v);
    bool could = false;
    for (i32 qy = 0; qy < v.size_y && !could; ++qy) {
        const u32 at = v.index(0, qy, 0);
        last = climate_search(of,
                              climate_target(climate[at], climate[size + at], climate[2 * size + at], climate[3 * size + at],
                                             climate[4 * size + at], climate[5 * size + at]),
                              last);
        could = biomes.has(climate_biome(last));
    }
    scratch.release(mark);
    return could;
}

// ---------------------------------------------------------------------------- placements

StructurePlacements::StructurePlacements(const NoiseWorld& world, base::Bits enabled, const world::FlatSettings* flat)
    : world_(world), enabled_(std::move(enabled)), rings_seed_(flat ? 0 : world.seed()) {
    bool at_origin = false;
    const bool own = flat && flat->own_sets;
    for (const u32 set :
         own ? std::span<const u16>(flat->sets) : std::span<const u16>(st::kSetOrder.data(), st::kSetOrder.size())) {
        const st::Set& s = st::kSets[set];
        if (UNLIKELY(possible(set))) continue;  // (named twice: what it would start has started)
        // ChunkGeneratorStructureState.hasBiomesForStructureSet: one of its structures has a biome of this world.
        for (u32 e = s.first; e < static_cast<u32>(s.first + s.entries); ++e) {
            if (biomes(st::kEntries[e].structure).meets(world.preset().biomes)) possible_.set(set), any_ = true;
        }
        if (!possible(set)) continue;
        order_.push_back(static_cast<u16>(set));
        if (s.placed == st::Placed::kRings) lay_rings(set);
        at_origin |= s.placed == st::Placed::kOrigin;
    }
    // NoiseBasedChunkGenerator.getOrigin: where the search for a player's first place ends - of settings that have no points to
    // look for the middle, and so of layers (ChunkGenerator.getOrigin).
    if (UNLIKELY(at_origin && !flat)) {
        Sampler climate(world.noises());
        i32 x = 0, z = 0;
        spawn_origin(climate, world.preset(), x, z);
        origin_ = {x >> 4, z >> 4};
    }
}

// ChunkGeneratorStructureState.generateRingPositions: the places the rings alone give, and for each the source its search for a
// biome will draw from.
void StructurePlacements::lay_rings(u32 set) {
    const st::Set& s = st::kSets[set];
    const i32 distance = s.spacing, count = s.count;
    ring_sets_.push_back({set, ring_count(), static_cast<u32>(count)});
    i32 spread_now = s.separation;
    LegacyRandom random(rings_seed_);  // (createForNormal: the rings' seed is the world's; createForFlat: nought)
    double angle = random.next_double() * 3.141592653589793 * 2.0;
    i32 in_circle = 0, circle = 0;
    for (i32 i = 0; i < count; ++i) {
        const double dist = static_cast<double>(4 * distance + distance * circle * 6) +
                            (random.next_double() - 0.5) * (static_cast<double>(distance) * 2.5);
        // (Math.cos of an angle that is no number, or has none that is as large, is none.)
        const bool turns = std::isfinite(angle);
        const i32 x = turns ? java_round(jmath::cos(angle) * dist) : 0;
        const i32 z = turns ? java_round(jmath::sin(angle) * dist) : 0;
        rings_.push_back({x, z, random.next_long(), set});  // (RandomSource.fork: a source of the next long)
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

base::BitView StructurePlacements::biomes(u32 structure) const {
    return enabled_.has(structure) ? st::kStructures[structure].biomes : base::BitView();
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
            return random.next_int(java_int(1.0f / s.frequency)) == 0;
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
    if (search.known.size() != rings_.size()) {
        search.known.assign(rings_.size(), 0);
        search.found.assign(rings_.size(), {});
    }
    if (search.known[index]) return search.found[index];
    // BiomeSource.findBiomeHorizontal around the middle of the chunk the rings gave, 112 blocks
    // each way, cell by cell - z, then x: the first cell of a preferred biome, and each later one
    // instead with one chance in as many as were found (a draw each).
    const Ring& ring = rings_[index];
    const base::BitView preferred = st::kSets[ring.set].preferred;
    if (const wg::Preset& preset = world_.preset(); preset.biome_source == wg::BiomeSource::kFixed) {
        // FixedBiomeSource.findBiomeHorizontal: anywhere, if it is of that biome at all.
        ChunkAt at = {ring.x, ring.z};
        if (preferred.has(wg::kBiomeSquares[preset.first_square])) {
            LegacyRandom random(ring.fork);
            at.x = (ring.x * 16 + 8 - 112 + random.next_int(2 * 112 + 1)) >> 4;
            at.z = (ring.z * 16 + 8 - 112 + random.next_int(2 * 112 + 1)) >> 4;
        }
        search.found[index] = at, search.known[index] = 1;
        return at;
    }
    const i32 centre_x = (ring.x * 16 + 8) >> 2, centre_z = (ring.z * 16 + 8) >> 2;
    constexpr i32 kRadius = 112 >> 2;
    search.sampler.reset();  // (createCachingResolver: a context of the search's own)
    StartClimate climate{search.sampler, world_.generation()};
    LegacyRandom random(ring.fork);
    ChunkAt at = {ring.x, ring.z};
    i32 found = 0;
    for (i32 z = -kRadius; z <= kRadius; ++z)
        for (i32 x = -kRadius; x <= kRadius; ++x) {
            const i32 qx = centre_x + x, qz = centre_z + z;
            if (!preferred.has(climate.biome(qx, 0, qz))) continue;
            if (found == 0 || random.next_int(found + 1) == 0) at = {qx >> 2, qz >> 2};
            ++found;
        }
    search.found[index] = at;
    search.known[index] = 1;
    return at;
}

bool StructurePlacements::placement_chunk(u32 set, i32 cx, i32 cz, RingSearch& search) const {
    const st::Set& s = st::kSets[set];
    if (s.placed == st::Placed::kSpread) return potential_chunk(set, cx, cz) == ChunkAt{cx, cz};
    if (s.placed == st::Placed::kOrigin) return origin_ == ChunkAt{cx, cz};
    // ConcentricRingsStructurePlacement: one of the ring's places. A search moves a start seven
    // chunks at most from where the rings put it, so only the starts that near are asked where they are.
    const auto of = std::ranges::find(ring_sets_, set, &RingSet::set);
    if (of == ring_sets_.end()) return false;  // (one that another keeps away from, and that has no biome here)
    for (u32 i = of->first; i < of->first + of->count; ++i) {
        if (std::abs(rings_[i].x - cx) > 8 || std::abs(rings_[i].z - cz) > 8) continue;
        if (ring(i, search) == ChunkAt{cx, cz}) return true;
    }
    return false;
}

bool StructurePlacements::is_structure_chunk(u32 set, i32 cx, i32 cz, RingSearch& search) const {
    if (!placement_chunk(set, cx, cz, search) || !passes_frequency(set, cx, cz)) return false;
    // (Which keeps away from which leads back to none: a reader of a pack's files sees to that.)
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
                       StartAttempt started, void* ctx) {
    for (const u32 set : placements.order()) {
        if (!placements.is_structure_chunk(set, cx, cz, search)) continue;
        const st::Set& s = st::kSets[set];
        const st::Entry* entries = &st::kEntries[s.first];
        // (Vanilla asks this first, which costs a look at each structure of each set: neither question moves anything.)
        bool has = false;
        for (u32 e = 0; e < s.entries && !has; ++e) has = started(ctx, entries[e].structure);
        if (UNLIKELY(has)) continue;
        if (s.entries == 1) {
            attempt(ctx, entries[0].structure);
            continue;
        }
        // Which of them, by their weights - and of the rest, when that one does not start.
        base::Few<u16, 32> left(s.entries);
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
