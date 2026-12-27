// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/light_alone.hpp"

#include "world/chunk_ways.hpp"

#include <immintrin.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <memory>

namespace world {

namespace {

// The layers there is room for, of the way S; and as many as a dimension of it has, where that is not all (chunk_ways.hpp).
template <class S>
constexpr i32 kLayers = static_cast<i32>(S::kLight) * 16;

// A layer of the chunk, a bit a block: z << 4 | x.
using Plane = __m256i;

ALWAYS_INLINE Plane none() { return _mm256_setzero_si256(); }
ALWAYS_INLINE Plane all() { return _mm256_set1_epi32(-1); }
ALWAYS_INLINE bool any(Plane p) { return !_mm256_testz_si256(p, p); }
ALWAYS_INLINE Plane both(Plane a, Plane b) { return _mm256_and_si256(a, b); }
ALWAYS_INLINE Plane either(Plane a, Plane b) { return _mm256_or_si256(a, b); }
ALWAYS_INLINE Plane without(Plane a, Plane b) { return _mm256_andnot_si256(b, a); }

// The same blocks, each a step further; what steps out of the chunk is gone.
ALWAYS_INLINE Plane to_west(Plane p) { return _mm256_srli_epi16(p, 1); }
ALWAYS_INLINE Plane to_east(Plane p) { return _mm256_slli_epi16(p, 1); }
ALWAYS_INLINE Plane to_north(Plane p) { return _mm256_alignr_epi8(_mm256_permute2x128_si256(p, p, 0x81), p, 2); }
ALWAYS_INLINE Plane to_south(Plane p) { return _mm256_alignr_epi8(p, _mm256_permute2x128_si256(p, p, 0x08), 14); }

// A layer that is put together block by block. (In numbers of its own, and read as a Plane from there: the same memory written
// as the one and read as the other is what a compiler takes for two things.)
struct alignas(32) Bits {
    u32 w[8];
    void put(u32 i) { w[i >> 5] |= 1u << (i & 31); }
    Plane plane() const { return _mm256_load_si256(reinterpret_cast<const __m256i*>(w)); }
};

// Some of the layers.
template <class S>
struct Layers {
    static constexpr u32 kWords = (kLayers<S> + 63) / 64;
    u64 w[kWords] = {};

    void set(i32 y) { w[y >> 6] |= u64{1} << (y & 63); }
    void set(i32 from, i32 to) {
        for (i32 y = from; y < to; ++y) set(y);
    }
    // ...and those beside them.
    Layers wider() const {
        Layers out;
        for (u32 i = 0; i < kWords; ++i) {
            out.w[i] = w[i] | w[i] << 1 | w[i] >> 1;
            if (i > 0) out.w[i] |= w[i - 1] >> 63;
            if (i + 1 < kWords) out.w[i] |= w[i + 1] << 63;
        }
        return out;
    }
    void add(const Layers& o) {
        for (u32 i = 0; i < kWords; ++i) w[i] |= o.w[i];
    }
    bool empty() const {
        for (const u64 x : w)
            if (x) return false;
        return true;
    }
    template <class F>
    void each(F&& f) const {
        for (u32 i = 0; i < kWords; ++i)
            for (u64 left = w[i]; left; left &= left - 1) f(static_cast<i32>(i * 64) + std::countr_zero(left));
    }
};

// What a palette's states are to light.
enum : u8 { kOpen = 1, kShaped = 2, kShines = 4 };
u8 facts_of(BlockState s) {
    // (A state lets light through at the loss of one level, or stops it: there are none between - tests/unit/light_test.cpp.)
    return static_cast<u8>((opacity(s) == 1 ? kOpen : 0) | (has_empty_shape(s) ? 0 : kShaped) | (emission(s) ? kShines : 0));
}
// All that is said of any state a section holds.
u8 facts_of(const Section& s) {
    if (s.bits == 0) return facts_of(s.single);
    if (s.bits == Section::kDirectBits) return kOpen | kShaped | kShines;
    u8 out = 0;
    const u16* refs = s.refs();
    for (u32 i = 0; i < s.palette_len; ++i)
        if (refs[i]) out |= facts_of(s.palette[i]);
    return out;
}

// The blocks of a section whose state is one that `is` holds for: sixteen layers.
template <class Is>
void where(const Section& s, Bits* out, Is&& is) {
    std::memset(out, s.bits == 0 && is(s.single) ? 0xFF : 0, 16 * sizeof(Bits));
    if (s.bits == 0) return;
    if (s.bits == Section::kDirectBits) {
        for (u32 i = 0; i < Section::kVolume; ++i)
            if (is(load_le<u16>(s.data + 2 * i))) out[i >> 8].put(i & 255);
        return;
    }
    alignas(64) u8 slots[Section::kVolume];
    unpack_indices(s.data, s.bits, slots);
    // By sixteen slots at a time, a byte a slot - and of a block those of the sixteen its slot is one of.
    for (u32 first = 0; first < s.palette_len; first += 16) {
        alignas(16) u8 yes[16] = {};
        bool some = false;
        for (u32 i = first; i < std::min<u32>(first + 16, s.palette_len); ++i)
            if (is(s.palette[i])) yes[i & 15] = 0xFF, some = true;
        if (!some) continue;
        const __m256i table = _mm256_broadcastsi128_si256(_mm_load_si128(reinterpret_cast<const __m128i*>(yes)));
        const __m256i high = _mm256_set1_epi8(static_cast<char>(first)), mask = _mm256_set1_epi8(static_cast<char>(0xF0));
        for (u32 i = 0; i < Section::kVolume; i += 32) {
            const __m256i at = _mm256_load_si256(reinterpret_cast<const __m256i*>(slots + i));
            const __m256i mine = _mm256_cmpeq_epi8(_mm256_and_si256(at, mask), high);
            out[i >> 8].w[i >> 5 & 7] |=
                static_cast<u32>(_mm256_movemask_epi8(_mm256_and_si256(_mm256_shuffle_epi8(table, at), mine)));
        }
    }
}

// (Of an ordinary chunk 247 KB. Of the tallest there is 2.4 MB, of which only what its dimension has is looked at.)
template <class S>
struct Work {
    static constexpr i32 kMost = kLayers<S>;
    Plane open[kMost];      // where light can go
    Plane lit[kMost];       // what has its level
    Plane level[kMost][4];  // the levels, a plane a bit
    // The blocks of the level at hand, and of the one below it: from the layer under the lowest on.
    Plane now[kMost + 2], next[kMost + 2];
    Plane shine[kMost][4];   // how brightly each block shines by itself, a plane a bit
    Bits shut[6][kMost];     // the blocks light does not leave in a direction: their faces and those beside them close the gap
    Bits begins[kMost + 1];  // the columns in which the open sky begins
    typename S::Mask have_open;  // the light sections `open` is of
};

template <class S>
class Alone {
    using Layers = world::Layers<S>;

  public:
    Alone(typename S::Chunk& c, const Layout& l, ChunkArena& arena, Work<S>& w)
        : c_(c), l_(l), arena_(arena), w_(w), layers_(static_cast<i32>(S::light_sections(l.sections)) * 16) {
        w_.have_open = {};
        const i32 sections = static_cast<i32>(l.sections);
        for (i32 si = 0; si < sections; ++si) {
            if (c.sections[si].only_air()) continue;
            stores_ |= S::three(static_cast<u32>(si));  // (light section si + 1, and those under and over it)
            facts_[si] = facts_of(c.sections[si]);
            shaped_ |= (facts_[si] & kShaped) != 0;
        }
        // Under a section that stores no light and lies below one that does it is as light as at the bottom of that one, and
        // light comes from there into the chunks around (LightEngine::sky_propagate_from_empty_sections). What floats is
        // left to who follows the light from block to block: the islands of the end, and nothing else that is generated.
        if (l.has_skylight && !S::grounded(stores_)) stores_ = {};
        c.lit_alone = stores_;
        if (S::any(stores_) && shaped_) shut_faces();
    }

    void sky() {
        // Where the sky begins in each column, and in the column where it begins highest: over that everything is lit.
        const i32 base = -1 - (l_.min_section - 1) * 16 +
                         l_.min_y;  // (Chunk::sky_sources counts from under the world; a layer from a section lower)
        i32 lowest = layers(), highest = 0;
        std::memset(w_.begins, 0, static_cast<usize>(layers() + 1) * sizeof(Bits));
        for (u32 i = 0; i < 256; ++i) {
            const u32 raw = c_.sky_sources.get(i);
            const i32 y =
                raw == 0 ? 0 : static_cast<i32>(raw) + base;  // (LightEngine::lowest_source_y: to the bottom, and beyond it)
            w_.begins[y].put(i);
            lowest = std::min(lowest, y);
            highest = std::max(highest, y);
        }
        clear();
        // The sky itself, of the layers where there is anything beside it.
        Layers begin;
        Plane open_sky = none();
        for (i32 y = 0; y < highest; ++y) {
            open_sky = either(open_sky, w_.begins[y].plane());
            if (!stores(y) || y < lowest) continue;
            w_.lit[y] = w_.now[y + 1] = open_sky;
            for (Plane& bit : w_.level[y]) bit = open_sky;
            begin.set(y);
        }
        // (Its lowest layer above them has neighbours beside it that are none of it only below.)
        if (highest < layers() && stores(highest)) {
            w_.lit[highest] = w_.now[highest + 1] = all();
            begin.set(highest);
        }
        flood(begin, 14, {}, highest);
        write(c_.sky, highest);
    }

    void block() {
        Layers shining[16];
        bool some = false;
        for (u32 si = 0; si < l_.sections; ++si) {
            if (!(facts_[si] & kShines)) continue;
            const i32 y0 = static_cast<i32>(si + 1) * 16;
            for (u32 bit = 0; bit < 4; ++bit) {
                Bits layers[16];
                where(c_.sections[si], layers, [&](BlockState s) { return (emission(s) >> bit & 1) != 0; });
                for (i32 y = 0; y < 16; ++y) w_.shine[y0 + y][bit] = layers[y].plane();
            }
            for (i32 y = y0; y < y0 + 16; ++y) {
                const Plane* const p = w_.shine[y];
                if (!any(either(either(p[0], p[1]), either(p[2], p[3])))) continue;
                for (u32 level = 1; level < 16; ++level)
                    if (any(shines(y, level))) shining[level].set(y), some = true;
            }
        }
        if (!some) {
            S::each(stores_, [&](u32 li) { c_.block[li].v = 1; });
            return;
        }
        clear();
        flood({}, 15, shining, layers());
        write(c_.block, layers());
    }

  private:
    // How many layers there are: of an ordinary chunk a number the compiler knows.
    i32 layers() const {
        if constexpr (S::kTall)
            return layers_;
        else
            return kLayers<S>;
    }
    bool stores(i32 y) const { return S::has(stores_, static_cast<u32>(y >> 4)); }
    Plane shines(i32 y, u32 level) const {
        Plane p = all();
        for (u32 bit = 0; bit < 4; ++bit) p = level >> bit & 1 ? both(p, w_.shine[y][bit]) : without(p, w_.shine[y][bit]);
        return p;
    }
    // (A section that stores no light lets none through: there is nowhere to write it to.)
    const Plane& open(i32 y) {
        const u32 li = static_cast<u32>(y) >> 4;
        if (!S::has(w_.have_open, li)) {
            S::add(w_.have_open, li);
            Plane* const out = &w_.open[li * 16];
            if (!S::has(stores_, li) || li == 0 || li > l_.sections) {
                std::fill_n(out, 16, S::has(stores_, li) ? all() : none());
            } else {
                Bits layers[16];
                where(c_.sections[li - 1], layers, [](BlockState s) { return opacity(s) == 1; });
                for (u32 i = 0; i < 16; ++i) out[i] = layers[i].plane();
            }
        }
        return w_.open[y];
    }
    void clear() {
        std::fill_n(w_.now, layers() + 2, none());
        S::each(stores_, [&](u32 li) {
            const usize y = usize{li} * 16;
            std::fill_n(&w_.lit[y], 16, none());
            std::fill_n(&w_.level[y][0], 64, none());
        });
    }

    // From the brightest level down: the blocks of `now` give the next one to those beside them that have none yet, and
    // those that shine so brightly by themselves join in. `below`: the layers from there on are lit already.
    void flood(Layers active, u32 first, const Layers* shining, i32 below) {
        for (u32 level = first; level > 0; --level) {
            Layers look = active.empty() ? Layers{} : active.wider();
            if (shining) look.add(shining[level]);
            Layers found;
            look.each([&](i32 y) {
                if (y >= below || y >= layers() || !stores(y)) return;
                const Plane here = w_.now[y + 1], under = w_.now[y], over = w_.now[y + 2];
                Plane p;
                if (LIKELY(!shaped_)) {
                    p = either(either(either(to_west(here), to_east(here)), either(to_north(here), to_south(here))),
                               either(under, over));
                } else {
                    const auto leaves = [&](Plane from, u32 d, i32 at) { return without(from, w_.shut[d][at].plane()); };
                    p = either(either(to_west(leaves(here, kWest, y)), to_east(leaves(here, kEast, y))),
                               either(to_north(leaves(here, kNorth, y)), to_south(leaves(here, kSouth, y))));
                    if (y > 0) p = either(p, leaves(under, kUp, y - 1));
                    if (y + 1 < layers()) p = either(p, leaves(over, kDown, y + 1));
                }
                if (any(p)) p = both(p, open(y));
                if (shining && (shining[level].w[y >> 6] >> (y & 63) & 1)) p = either(p, shines(y, level));
                p = without(p, w_.lit[y]);
                if (!any(p)) return;
                w_.next[y + 1] = p;
                w_.lit[y] = either(w_.lit[y], p);
                for (u32 bit = 0; bit < 4; ++bit)
                    if (level >> bit & 1) w_.level[y][bit] = either(w_.level[y][bit], p);
                found.set(y);
            });
            active.each([&](i32 y) { w_.now[y + 1] = none(); });
            found.each([&](i32 y) {
                w_.now[y + 1] = w_.next[y + 1];
                w_.next[y + 1] = none();
            });
            active = found;
        }
        active.each([&](i32 y) { w_.now[y + 1] = none(); });
    }

    // The light sections' layers. From the layer `full` on every block has all the light there is.
    void write(LightLayer* out, i32 full) {
        S::each(stores_, [&](u32 li) {
            const i32 y0 = static_cast<i32>(li) * 16;
            if (y0 >= full) {
                out[li].v = 17 + 15;
                return;
            }
            bool some = full < y0 + 16;
            for (i32 y = y0; y < y0 + 16 && !some; ++y) some = any(w_.lit[y]);
            if (!some) {
                out[li].v = 1;  // (a layer there is, without any light in it)
                return;
            }
            u8* const bytes = static_cast<u8*>(arena_.alloc(LightLayer::kBytes));
            for (i32 y = 0; y < 16; ++y) {
                if (y0 + y >= full) {
                    std::memset(bytes + y * 128, 0xFF, static_cast<usize>(16 - y) * 128);
                    break;
                }
                alignas(32) u16 rows[4][16];
                for (u32 bit = 0; bit < 4; ++bit)
                    _mm256_store_si256(reinterpret_cast<__m256i*>(rows[bit]), w_.level[y0 + y][bit]);
                for (u32 z = 0; z < 16; ++z)
                    store_le<u64>(bytes + static_cast<u32>(y) * 128 + z * 8, _pdep_u64(rows[0][z], 0x1111111111111111ull) |
                                                                                 _pdep_u64(rows[1][z], 0x2222222222222222ull) |
                                                                                 _pdep_u64(rows[2][z], 0x4444444444444444ull) |
                                                                                 _pdep_u64(rows[3][z], 0x8888888888888888ull));
            }
            out[li].v = reinterpret_cast<uintptr_t>(bytes);
        });
    }

    BlockState state(i32 x, i32 y, i32 z) const {  // y: a layer
        const i32 si = (y >> 4) - 1;
        if (si < 0 || si >= static_cast<i32>(l_.sections)) return kAir;
        return c_.sections[si].get(static_cast<u32>(x), static_cast<u32>(y & 15), static_cast<u32>(z));
    }
    // Stairs, slabs, a layer of snow: where two faces close the gap between two blocks no light goes through, whatever
    // the blocks let through.
    void shut_faces() {
        for (Bits(&d)[kLayers<S>] : w_.shut) std::memset(d, 0, static_cast<usize>(layers()) * sizeof(Bits));
        for (u32 si = 0; si < l_.sections; ++si) {
            if (!(facts_[si] & kShaped)) continue;
            Bits layers[16];
            where(c_.sections[si], layers, [](BlockState s) { return !has_empty_shape(s); });
            for (u32 row = 0; row < Section::kVolume / 32; ++row)
                for (u32 left = layers[row >> 3].w[row & 7]; left; left &= left - 1) {
                    const u32 i = row * 32 + static_cast<u32>(std::countr_zero(left));
                    const i32 x = static_cast<i32>(i & 15), z = static_cast<i32>(i >> 4 & 15);
                    const i32 y = static_cast<i32>((si + 1) * 16 + (i >> 8));
                    const BlockState here = state(x, y, z);
                    for (u32 d = 0; d < 6; ++d) {
                        const i32 nx = x + kStepX[d], ny = y + kStepY[d], nz = z + kStepZ[d];
                        if (((nx | nz) & ~15) != 0) continue;
                        const BlockState there = state(nx, ny, nz);
                        if (shape_occludes(here, there, d)) w_.shut[d][y].put(static_cast<u32>(z << 4 | x));
                        if (shape_occludes(there, here, opposite(d)))
                            w_.shut[opposite(d)][ny].put(static_cast<u32>(nz << 4 | nx));
                    }
                }
        }
    }

    typename S::Chunk& c_;
    const Layout& l_;
    ChunkArena& arena_;
    Work<S>& w_;
    const i32 layers_;
    typename S::Mask stores_ = {};  // light sections: those that hold light for the sake of the chunk's own blocks
    u8 facts_[S::kSections] = {};
    bool shaped_ = false;
};

}  // namespace

void light_alone(Chunk& c, const Layout& l, ChunkArena& arena) {
    with_way(l.sections, [&]<class S>(S) {
        thread_local std::unique_ptr<Work<S>> work;
        if (!work) work = std::make_unique<Work<S>>();
        Alone<S> alone(S::of(c), l, arena, *work);
        if (!S::any(S::of(c).lit_alone)) return;
        if (l.has_skylight) alone.sky();
        alone.block();
    });
}

}  // namespace world
