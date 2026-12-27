// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/chunk_ways.hpp"

#include <immintrin.h>

#include <algorithm>
#include <iterator>
#include <utility>

#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_POI_HPP

namespace world {

namespace {

namespace physics = proto::gen::physics;
namespace path = proto::gen::path;

// What collision queries and entity physics want to know of a section before they look at its
// blocks one by one: bit 0, a state whose collision shape reaches out of its block
// (BlockState.hasLargeCollisionShape); bit 1, one that acts on an entity in it or on it; bit 2, one
// that breaks a fall (#fall_damage_resetting); bit 3, one a path keeps away from that is no fluid
// (a cactus, a fire: path::kDanger); bit 4, one that is a point of interest (a bed, a bell, a hive).
u32 traits_of_section(const Section& s) {
    if (s.bits == 0) return section_traits(s.single);
    u32 t = 0;
    if (s.bits == Section::kDirectBits) {
        for (u32 i = 0; i < Section::kVolume; ++i) t |= section_traits(s.get(i));
        return t;
    }
    for (u32 i = 0; i < s.palette_len; ++i)
        if (s.palette[i] != Section::kNoState) t |= section_traits(s.palette[i]);
    return t;
}

// ChunkSkyLightSources.findLowestSourceY, of a column whose highest block that is no air is the `highest` one from below.
i32 find_lowest_source(const Chunk& c, const Layout& l, i32 highest, u32 lx, u32 lz) {
    i32 top_y = l.min_y + highest + 1;  // the block whose state is `top`
    BlockState top = kAir;
    for (i32 si = highest >> 4; si >= 0; --si) {
        const Section& s = c.sections[si];
        if (s.only_air()) {
            top = kAir;
            top_y = (l.min_section + si) * 16;
            continue;
        }
        for (i32 ly = si == highest >> 4 ? highest & 15 : 15; ly >= 0; --ly) {
            const BlockState bottom = s.get(lx, static_cast<u32>(ly), lz);
            if (sky_edge_occluded(top, bottom)) return top_y;
            top = bottom;
            --top_y;
        }
    }
    return l.min_y - 1;
}

// Whether one of a section's layers is air from side to side - state 0: its two kin are for whoever looks at each block. Most
// of what lies over the ground in the section it is in.
ALWAYS_INLINE bool nothing_in(const BlockState* layer) {
    static_assert(kAir == 0);
    __m256i any = _mm256_setzero_si256();
    for (u32 i = 0; i < 256; i += 16) any = _mm256_or_si256(any, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(layer + i)));
    return _mm256_testz_si256(any, any);
}

}  // namespace

u32 section_traits(BlockState s) {
    const u32 p = physics::kState[s];
    const physics::Material& m = physics::kMaterials[p >> physics::kMaterialShift];
    return ((p & physics::kLarge) ? 1u : 0u) |
           ((m.inside != physics::kInsideNone || (m.flags & (physics::kStepSlime | physics::kHotFloor | physics::kStepTold)))
                ? 2u
                : 0u) |
           ((physics::kTagged[s] & physics::kFallResetting) ? 4u : 0u) |
           (((path::kDanger >> (path::kState[s] & path::kTypeMask)) & 1) ? 8u : 0u) | (proto::gen::poi::kOfState[s] ? 16u : 0u);
}

namespace {

template <class S>
void mark_traits(typename S::Chunk& c, u32 si, u32 traits) {
    S::put(c.large_sections, si, traits & 1), S::put(c.entity_sections, si, traits & 2), S::put(c.fall_sections, si, traits & 4);
    S::put(c.danger_sections, si, traits & 8), S::put(c.poi_sections, si, traits & 16);
}

template <class S>
u32 fill_section_masks_of(typename S::Chunk& c) {
    u32 any = 0;
    c.filled_sections = c.large_sections = c.entity_sections = c.fall_sections = c.fluid_sections = c.danger_sections =
        c.poi_sections = typename S::Mask{};
    for (u32 si = 0; si < c.sections_count; ++si) {
        const u32 traits = traits_of_section(c.sections[si]);
        if (!c.sections[si].only_air()) S::add(c.filled_sections, si);
        if (c.sections[si].fluids) S::add(c.fluid_sections, si);
        mark_traits<S>(c, si, traits);
        any |= traits;
    }
    S::sum_up_facts(c);
    return any & 3;
}

// Highest block per column matching each map's predicate, stored as (y + 1 - min_y), 0 when the
// column has none.
template <class S>
void prime_heightmaps_of(typename S::Chunk& c) {
    c.world_surface.fill(0);
    c.motion_blocking.fill(0);
    c.motion_blocking_no_leaves.fill(0);
    u8 need[256];
    std::memset(need, 7, sizeof need);
    u32 remaining = 3 * 256;
    BlockState states[Section::kVolume];
    for (i32 si = static_cast<i32>(c.sections_count) - 1; si >= 0 && remaining; --si) {
        const Section& s = c.sections[si];
        if (s.only_air()) continue;
        s.unpack(states);
        for (i32 ly = 15; ly >= 0 && remaining; --ly) {
            const BlockState* layer = states + ly * 256;
            if (nothing_in(layer)) continue;
            const u32 h = static_cast<u32>(si * 16 + ly + 1);
            for (u32 col = 0; col < 256; ++col) {
                const u32 n = need[col];
                if (!n) continue;
                const u32 f = flags_of(layer[col]);
                const u32 hit = n & (((f & state::kIsAir) ? 0u : 1u) | ((f & state::kMotionBlocking) ? 2u : 0u) |
                                     ((f & state::kMotionBlockingNoLeaves) ? 4u : 0u));
                if (!hit) continue;
                if (hit & 1) c.world_surface.set(col, h);
                if (hit & 2) c.motion_blocking.set(col, h);
                if (hit & 4) c.motion_blocking_no_leaves.set(col, h);
                need[col] = static_cast<u8>(n & ~hit);
                remaining -= static_cast<u32>(std::popcount(hit));
            }
        }
    }
}

template <class S>
void fill_sky_sources_of(typename S::Chunk& c, const Layout& l) {
    const i32 base = l.min_y - 1;  // ChunkSkyLightSources.minY
    // (Vanilla begins every column at the top of the highest section that holds anything. Air under air hides nothing from the
    // sky, so the highest block that is none is where there is something to see, and where that is has just been found.)
    for (u32 z = 0; z < 16; ++z)
        for (u32 x = 0; x < 16; ++x) {
            const u32 col = x + z * 16, surface = c.world_surface.get(col);
            const i32 source = surface ? find_lowest_source(c, l, static_cast<i32>(surface) - 1, x, z) : base;
            c.sky_sources.set(col, static_cast<u32>(std::max(source, base) - base));
        }
}

// Chunk::random and its bits of the masks, of the section `si` alone.
template <class S>
void count_random_ticks_of(typename S::Chunk& c, u32 si) {
    constexpr u32 kCounted = state::kRandomAlways | state::kSpreader | state::kNylium | state::kSoil;
    const Section& s = c.sections[si];
    u32 always = 0, dying = 0, targets = 0;
    // Most sections hold no state that counts: their palette says so.
    u32 any = 0;
    if (s.bits == 0) {
        any = state::kRandom[s.single];
    } else if (s.bits == Section::kDirectBits) {
        any = kCounted;
    } else {
        const u16* refs = s.refs();
        for (u32 i = 0; i < s.palette_len; ++i)
            if (refs[i]) any |= state::kRandom[s.palette[i]];
    }
    if (any & kCounted) {
        BlockState states[Section::kVolume];
        s.unpack(states);
        // What lies on the section's top layer: the bottom layer of the next one, air above the world.
        const Section* over = si + 1 < c.sections_count ? &c.sections[si + 1] : nullptr;
        for (u32 layer = 0; layer < Section::kVolume; layer += 256) {
            if (nothing_in(states + layer)) continue;
            for (u32 i = layer; i < layer + 256; ++i) {
                const u32 r = state::kRandom[states[i]];
                if (!(r & kCounted)) continue;
                always += (r & state::kRandomAlways) != 0;
                const BlockState above = i < Section::kVolume - 256 ? states[i + 256]
                                         : over                     ? over->get(i - (Section::kVolume - 256))
                                                                    : kAir;
                const u32 ra = state::kRandom[above];
                dying += random_dies(r, ra);
                targets += random_target(r, ra);
            }
        }
    }
    c.random[si] = {static_cast<u16>(always), static_cast<u16>(dying), static_cast<u16>(targets)};
    S::put(c.ticking_sections, si, s.ticking != 0), S::put(c.always_sections, si, always != 0);
    S::put(c.dying_sections, si, dying != 0), S::put(c.target_sections, si, targets != 0);
}

template <class S>
void count_random_ticks_of(typename S::Chunk& c) {
    c.ticking_sections = c.always_sections = c.dying_sections = c.target_sections = typename S::Mask{};
    for (u32 si = 0; si < c.sections_count; ++si) count_random_ticks_of<S>(c, si);
}

}  // namespace

u32 fill_section_masks(Chunk& c) {
    return with_way(c.sections_count, [&]<class S>(S) { return fill_section_masks_of<S>(S::of(c)); });
}
void prime_heightmaps(Chunk& c) {
    with_way(c.sections_count, [&]<class S>(S) { prime_heightmaps_of<S>(S::of(c)); });
}
void fill_sky_sources(Chunk& c, const Layout& l) {
    with_way(c.sections_count, [&]<class S>(S) { fill_sky_sources_of<S>(S::of(c), l); });
}
void count_random_ticks(Chunk& c) {
    with_way(c.sections_count, [&]<class S>(S) { count_random_ticks_of<S>(S::of(c)); });
}

// ---- of a chunk that is no ordinary one (Chunk::tall)

namespace {
template <class F>
decltype(auto) of_tall(const Chunk& c, F&& f) {
    return c.sections_count <= Tall<1>::kSections ? f(Tall<1>::of(c)) : f(Tall<4>::of(c));
}
}  // namespace

u32 Chunk::tall_height(u32 map, u32 column) const {
    return of_tall(*this, [&](const auto& c) {
        return map == kWorldSurface     ? c.world_surface.get(column)
               : map == kMotionBlocking ? c.motion_blocking.get(column)
                                        : c.motion_blocking_no_leaves.get(column);
    });
}
u16* Chunk::tall_biome(u32 si) {
    return of_tall(*this, [&](const auto& c) { return const_cast<u16*>(&c.biome[si]); });
}
void fill_biome(Chunk& c, u16 id) {
    with_way(c.sections_count, [&]<class S>(S) { std::fill_n(S::of(c).biome, c.sections_count, id); });
}
i32 Chunk::highest_filled() const {
    return with_way(sections_count, [&]<class S>(S) { return S::highest(S::of(*this).filled_sections); });
}
bool Chunk::filled(u32 si) const {
    return with_way(sections_count, [&]<class S>(S) { return S::has(S::of(*this).filled_sections, si); });
}

StateTables state_tables;
constinit StartTables start_tables{
    .biomes = {&proto::gen::tag::biome::kSets[0][0], proto::gen::tag::biome::kWords, proto::gen::reg::worldgen_biome::kCount},
    .stay = {}};

void keep_start_tables() {
    static std::vector<u8> connect, wall_above;
    static std::vector<unsigned long long> biomes;
    connect.assign(std::begin(state::kConnect), std::end(state::kConnect));
    wall_above.assign(std::begin(state::kWallAbove), std::end(state::kWallAbove));
    const proto::gen::tag::Rows& sets = proto::gen::tag::biome::kRows;
    biomes.assign(sets.rows, sets.rows + usize{sets.words} * proto::gen::tag::biome::kCount);
    // Those of StayTables: one copy of each, and pointers into it.
    static std::vector<u8> support, grow, holds, tree, fluids;
    static std::vector<proto::gen::fire::Odds> fire;
    static std::vector<unsigned long long> block_sets, fluid_sets;
    const auto copied = [](auto& to, const auto& table) { return to.assign(std::begin(table), std::end(table)), to.data(); };
    const auto sets_of = [](auto& to, const auto& rows) {
        return to.assign(&rows[0][0], &rows[0][0] + sizeof rows / sizeof rows[0][0]), to.data();
    };
    namespace tag = proto::gen::tag;
    start_tables = {
        connect.data(),
        wall_above.data(),
        {biomes.data(), sets.words, sets.entries},
        {copied(support, state::kSupportBytes), copied(grow, state::kGrow), copied(holds, state::kHolds),
         copied(tree, state::kTree), connect.data(), copied(fire, proto::gen::fire::kOdds), copied(fluids, fluid::kFlags),
         sets_of(block_sets, tag::block::kSets), sets_of(fluid_sets, tag::fluid::kSets)}};
}

StateTablesChange::StateTablesChange() : traits_(state::kCount), random_(std::begin(state::kRandom), std::end(state::kRandom)) {
    static_assert(sizeof state::kRandom[0] == 1);
    for (u32 s = 0; s < state::kCount; ++s) traits_[s] = static_cast<u8>(section_traits(static_cast<BlockState>(s)));
}
void StateTablesChange::done() {
    bool any = false;
    const auto note = [&](std::vector<u32>& changed, u32 s) {
        if (!any) ++state_tables.number;
        any = true;
        changed.resize(state::kCount);
        changed[s] = state_tables.number;
    };
    for (u32 s = 0; s < state::kCount; ++s) {
        if (section_traits(static_cast<BlockState>(s)) != traits_[s]) note(state_tables.traits, s);
        if (state::kRandom[s] != random_[s]) note(state_tables.random, s);
    }
}

namespace {
// What is left of renew_facts where the tables have changed since those numbered `by`.
template <class S>
bool renew_facts_of(typename S::Chunk& c, u32 by) {
    // Whether a section holds a state of which that has changed since: its palette says so.
    const auto has_one = [by](const Section& s, const std::vector<u32>& changed) {
        if (changed.empty()) return false;
        const auto another = [&](BlockState state) { return state != Section::kNoState && changed[state] > by; };
        if (s.bits == 0) return another(s.single);
        return s.bits == Section::kDirectBits || std::any_of(s.palette, s.palette + s.palette_len, another);
    };
    bool any = false, over = false;  // `over`: the section above it was one
    for (u32 si = c.sections_count; si-- > 0;) {
        const Section& s = c.sections[si];
        if (has_one(s, state_tables.traits)) mark_traits<S>(c, si, traits_of_section(s)), any = true;
        // (What lies on a block is asked too, and on the highest of a section lies the lowest of the next.)
        const bool its = has_one(s, state_tables.random);
        if (its || over) count_random_ticks_of<S>(c, si), any = true;
        over = its;
    }
    if (any) S::sum_up_facts(c), S::sum_up_ticking(c);
    return any;
}
}  // namespace

bool renew_facts(Chunk& c) {
    const u32 by = std::exchange(c.facts_by, state_tables.number);
    if (LIKELY(by == state_tables.number)) return false;
    return with_way(c.sections_count, [&]<class S>(S) { return renew_facts_of<S>(S::of(c), by); });
}

u32 derive(Chunk& c, const Layout& l) {
    c.sections_count = static_cast<u8>(l.sections);
    c.light_count = static_cast<u16>(l.sections + 2);
    c.facts_by = state_tables.number;
    return with_way(l.sections, [&]<class S>(S) {
        typename S::Chunk& of = S::of(c);
        count_random_ticks_of<S>(of);
        const u32 any = fill_section_masks_of<S>(of);
        prime_heightmaps_of<S>(of);
        if (l.has_skylight) fill_sky_sources_of<S>(of, l);
        return any;
    });
}

}  // namespace world
