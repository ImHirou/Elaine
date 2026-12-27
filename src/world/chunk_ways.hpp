// SPDX-License-Identifier: GPL-3.0-or-later
// The three ways a chunk is laid out, and how code is written once for all of them.
//
//   Ordinary   up to 24 sections: world::Chunk and nothing else. Masks of 32 bits. The three dimensions of the game, and
//              whatever a data pack makes that is no taller.
//   Tall<1>    up to 62 sections (992 blocks): masks of one word of 64 bits - one bit less at each end, for light is
//              one section below and one above.
//   Tall<4>    up to 254 sections (4064 blocks, vanilla's own limit): masks of four words.
//
// A tall chunk is a world::Chunk with more behind it: the rest of its sections first, so that `c->sections[si]` is the same
// address in every way, then all that a chunk has by section, under the names it has in a Chunk. Code that reads blocks
// knows nothing of this. Code over masks, light, biomes or column maps is a template over the way, `S`: it takes a
// `typename S::Chunk&`, writes `c.sky[li]` or `c.filled_sections` as ever, and leaves to `S` what it does with a mask.
// For Ordinary each of these is the expression on a u32 that stands in its body, and what is compiled is what was
// compiled when there was one way.
//
// **Which way a dimension goes is asked once** - a call of something that is a chunk's worth of work (`with_way`), a tick -
// and never a block, a section or an entity. What those ask a dimension falls through a test they have anyway
// (Dimension::quick_, LightEngine::quick_): a tall dimension says there that nothing lies within it.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdlib>

#include "world/chunk.hpp"

namespace world {

// A bit a section, for more than 32 of them.
template <u32 W>
struct SectionMask {
    u64 w[W] = {};

    explicit operator bool() const {
        u64 any = 0;
        for (const u64 x : w) any |= x;
        return any != 0;
    }
    SectionMask operator|(const SectionMask& o) const {
        SectionMask out;
        for (u32 i = 0; i < W; ++i) out.w[i] = w[i] | o.w[i];
        return out;
    }
    SectionMask operator&(const SectionMask& o) const {
        SectionMask out;
        for (u32 i = 0; i < W; ++i) out.w[i] = w[i] & o.w[i];
        return out;
    }
    SectionMask& operator|=(const SectionMask& o) { return *this = *this | o; }
    SectionMask& operator&=(const SectionMask& o) { return *this = *this & o; }
    bool operator==(const SectionMask&) const = default;
};

// 256 column values of a tall chunk. (A height of up to 4065 takes twelve bits, of which a word holds five: 416 bytes beside
// these 512, for a division by a number that is not known. Packed as a client wants it when it is sent: chunk_codec.cpp.)
struct TallColumnMap {
    u16 v[256];
    ALWAYS_INLINE u32 get(u32 i) const { return v[i]; }
    ALWAYS_INLINE void set(u32 i, u32 h) { v[i] = static_cast<u16>(h); }
    void fill(u32 h) {
        for (u16& x : v) x = static_cast<u16>(h);
    }
};

template <u32 W>
struct TallChunk : Chunk {
    static constexpr u32 kSections = W * 64 - 2, kLight = W * 64;
    using Mask = SectionMask<W>;

    Section more[kSections - kMaxSections];  // (reached through Chunk::sections)

    // What a Chunk has by these names, of all its sections. (What each is: chunk.hpp.)
    Mask lit_alone;
    Mask sky_changed, block_changed;
    Mask filled_sections, large_sections, entity_sections, fall_sections, fluid_sections, danger_sections, poi_sections;
    Mask ticking_sections, always_sections, dying_sections, target_sections, active_sections;
    LightQueueOf<kLight>* queued = nullptr;
    RandomCounts random[kSections];
    u8 light_state[kLight] = {};
    LightLayer sky[kLight];
    LightLayer block[kLight];
    u16 biome[kSections] = {};
    TallColumnMap world_surface, motion_blocking, motion_blocking_no_leaves, sky_sources;

    const LightLayer& sky_layer(u32 li) const { return sky[li].present() || !queued ? sky[li] : queued->sky[li]; }
    const LightLayer& block_layer(u32 li) const { return block[li].present() || !queued ? block[li] : queued->block[li]; }
};
static_assert(offsetof(Chunk, sections) + sizeof(SectionRow) == sizeof(Chunk) &&
              offsetof(Chunk, sections) % sizeof(Section) == 0);
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"  // (a base, and no virtual one: every compiler we have can say it)
static_assert(offsetof(TallChunk<1>, more) == sizeof(Chunk) && offsetof(TallChunk<4>, more) == sizeof(Chunk),
              "a tall chunk's sections do not go on where a chunk's end");
#pragma GCC diagnostic pop
static_assert(TallChunk<4>::kSections == kMostSections);

struct Ordinary {
    using Chunk = world::Chunk;
    using Mask = u32;
    using Queue = LightQueue;
    using Columns = ColumnMap;
    static constexpr u32 kSections = kMaxSections, kLight = kMaxLightSections;
    static constexpr bool kTall = false;

    ALWAYS_INLINE static Chunk& of(world::Chunk& c) { return c; }
    ALWAYS_INLINE static const Chunk& of(const world::Chunk& c) { return c; }

    ALWAYS_INLINE static void add(Mask& m, u32 i) { m |= 1u << i; }
    ALWAYS_INLINE static void drop(Mask& m, u32 i) { m &= ~(1u << i); }
    ALWAYS_INLINE static void put(Mask& m, u32 i, bool on) { m = on ? m | 1u << i : m & ~(1u << i); }
    ALWAYS_INLINE static void flip(Mask& m, u32 i) { m ^= 1u << i; }
    ALWAYS_INLINE static bool has(Mask m, u32 i) { return (m >> i & 1) != 0; }
    ALWAYS_INLINE static bool any(Mask m) { return m != 0; }
    ALWAYS_INLINE static Mask run(u32 first, u32 last) { return (2u << last) - (1u << first); }  // both of them in it
    ALWAYS_INLINE static Mask three(u32 first) { return 7u << first; }
    static constexpr Mask all() { return ~0u; }
    ALWAYS_INLINE static Mask up(Mask m) { return m << 1; }  // each a section higher
    ALWAYS_INLINE static Mask down(Mask m) { return m >> 1; }
    ALWAYS_INLINE static i32 highest(Mask m) { return 31 - std::countl_zero(m); }  // -1: none
    ALWAYS_INLINE static u32 count(Mask m) { return static_cast<u32>(std::popcount(m)); }
    ALWAYS_INLINE static bool grounded(Mask m) { return (m & (m + 1)) == 0; }  // from the lowest up without a gap
    template <class F>
    ALWAYS_INLINE static void each(Mask m, F&& f) {
        for (; m; m &= m - 1) f(static_cast<u32>(std::countr_zero(m)));
    }
    // How many light sections there are, for what is as long as they are many: of this way a number the compiler knows.
    static constexpr u32 light_sections(u32) { return kLight; }

    // What a tall chunk says of itself where a Chunk has it (Chunk::tall).
    ALWAYS_INLINE static void sum_up_ticking(Chunk&) {}
    ALWAYS_INLINE static void sum_up_facts(Chunk&) {}
    ALWAYS_INLINE static void danger_at(Chunk&, u32) {}
    ALWAYS_INLINE static void begin_changes(Chunk&) {}
};

template <u32 W>
struct Tall {
    using Chunk = TallChunk<W>;
    using Mask = SectionMask<W>;
    using Queue = LightQueueOf<TallChunk<W>::kLight>;
    using Columns = TallColumnMap;
    static constexpr u32 kSections = TallChunk<W>::kSections, kLight = TallChunk<W>::kLight;
    static constexpr bool kTall = true;

    ALWAYS_INLINE static Chunk& of(world::Chunk& c) {
        DCHECK(c.sections_count > kMaxSections && c.sections_count <= kSections);
        return static_cast<Chunk&>(c);
    }
    ALWAYS_INLINE static const Chunk& of(const world::Chunk& c) { return of(const_cast<world::Chunk&>(c)); }

    static void add(Mask& m, u32 i) { m.w[i >> 6] |= u64{1} << (i & 63); }
    static void drop(Mask& m, u32 i) { m.w[i >> 6] &= ~(u64{1} << (i & 63)); }
    static void put(Mask& m, u32 i, bool on) { on ? add(m, i) : drop(m, i); }
    static void flip(Mask& m, u32 i) { m.w[i >> 6] ^= u64{1} << (i & 63); }
    static bool has(const Mask& m, u32 i) { return (m.w[i >> 6] >> (i & 63) & 1) != 0; }
    static bool any(const Mask& m) { return static_cast<bool>(m); }
    static Mask run(u32 first, u32 last) {
        Mask out;
        for (u32 i = first >> 6; i <= last >> 6; ++i) {
            const u32 lo = i == first >> 6 ? first & 63 : 0, hi = i == last >> 6 ? last & 63 : 63;
            out.w[i] = ~u64{0} >> (63 - (hi - lo)) << lo;
        }
        return out;
    }
    static Mask three(u32 first) { return run(first, first + 2); }
    static Mask all() { return run(0, kLight - 1); }
    static Mask up(const Mask& m) {
        Mask out;
        for (u32 i = 0; i < W; ++i) out.w[i] = m.w[i] << 1 | (i ? m.w[i - 1] >> 63 : 0);
        return out;
    }
    static Mask down(const Mask& m) {
        Mask out;
        for (u32 i = 0; i < W; ++i) out.w[i] = m.w[i] >> 1 | (i + 1 < W ? m.w[i + 1] << 63 : 0);
        return out;
    }
    static i32 highest(const Mask& m) {
        for (u32 i = W; i-- > 0;)
            if (m.w[i]) return static_cast<i32>(i * 64) + 63 - std::countl_zero(m.w[i]);
        return -1;
    }
    static u32 count(const Mask& m) {
        u32 n = 0;
        for (const u64 x : m.w) n += static_cast<u32>(std::popcount(x));
        return n;
    }
    static bool grounded(const Mask& m) {
        const i32 top = highest(m);
        return top < 0 || m == run(0, static_cast<u32>(top));
    }
    template <class F>
    static void each(const Mask& m, F&& f) {
        const Mask as_it_is = m;  // (`f` may change it, as it may a u32 that was handed over)
        for (u32 i = 0; i < W; ++i)
            for (u64 left = as_it_is.w[i]; left; left &= left - 1) f(i * 64 + static_cast<u32>(std::countr_zero(left)));
    }
    static u32 light_sections(u32 sections) { return sections + 2; }

    // Dimension::status_changed asks whether anything of the chunk ticks at random; poi::Index::adopt whether it holds a point
    // of interest; ai::Cells::danger_near which of its sections hold what a path keeps away from, and knows of 32.
    static void sum_up_ticking(Chunk& c) {
        c.world::Chunk::active_sections = c.active_sections ? 1 : 0;
        c.world::Chunk::ticking_sections = c.ticking_sections ? 1 : 0;
    }
    static void sum_up_facts(Chunk& c) {
        c.world::Chunk::poi_sections = c.poi_sections ? 1 : 0;
        c.world::Chunk::danger_sections = 0;
        each(c.danger_sections | c.fluid_sections, [&](u32 si) { danger_at(c, si); });
    }
    // Section 32 is told as the first again, and so on. It is asked for one section, or for two that lie one on the other, by
    // (2 << upper) - (1 << lower), each modulo 32: for 31 and 32 that has the bits 31 and 1. So what is in the first of a round
    // is said to be in its second as well.
    static void danger_at(Chunk& c, u32 si) { c.world::Chunk::danger_sections |= 1u << (si & 31) | ((si & 31) == 0 ? 2u : 0u); }
    // The chunk is put on the light engine's list of what has changed: nothing has yet.
    static void begin_changes(Chunk& c) { c.sky_changed = c.block_changed = {}; }
};

// f(Way{}), of the way that a dimension of so many sections goes.
template <class F>
ALWAYS_INLINE decltype(auto) with_way(u32 sections, F&& f) {
    if (LIKELY(sections <= Ordinary::kSections)) return f(Ordinary{});
    if (sections <= Tall<1>::kSections) return f(Tall<1>{});
    DCHECK(sections <= Tall<4>::kSections);
    return f(Tall<4>{});
}
// Of a function template over the way that is called from another file, each of the three has to be made in its own.
#define WORLD_FOR_WAYS(M) M(Ordinary) M(Tall<1>) M(Tall<4>)

// What a chunk of so many sections takes, and one made in so much memory.
inline usize chunk_bytes(u32 sections) {
    return with_way(sections, []<class S>(S) { return sizeof(typename S::Chunk); });
}

}  // namespace world
