// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/climate.hpp"

#include <immintrin.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <memory>
#include <numeric>
#include <vector>

#include "world/biomes.hpp"
#include "world/generator.hpp"
#include "worldgen/bounds.hpp"
#include "worldgen/jmath.hpp"

#include PROTO_GEN_WORLDGEN_CLIMATE_HPP

namespace worldgen {

namespace wg = proto::gen::worldgen;

namespace {

// Climate.RTree.Node.distance: the squares of how far the target lies outside the node's box
// (Climate.Parameter.distance), parameter by parameter.
ALWAYS_INLINE i64 distance(const wg::ClimateNode& n, const ClimateTarget& t) {
    i64 sum = 0;
    for (u32 i = 0; i < 7; ++i) {
        const i64 above = java_sub(t.v[i], i64{n.max[i]}), below = java_sub(i64{n.min[i]}, t.v[i]);
        const i64 d = above > 0 ? above : std::max<i64>(below, 0);
        sum = java_add(sum, java_mul(d, d));
    }
    return sum;
}

// Climate.RTree.SubTree.search (a leaf's is itself).
i32 search(i32 at, const ClimateTarget& t, i32 candidate) {
    const wg::ClimateNode& n = wg::kClimate[at];
    if (n.children == 0) return at;
    i64 min_distance = candidate == kNoLeaf ? INT64_MAX : distance(wg::kClimate[candidate], t);
    i32 closest = candidate;
    for (u32 i = 0; i < n.children; ++i) {
        const i32 child = static_cast<i32>(n.first + i);
        const i64 child_distance = distance(wg::kClimate[child], t);
        if (min_distance <= child_distance) continue;
        const i32 leaf = search(child, t, closest);
        const i64 leaf_distance = leaf == child ? child_distance : distance(wg::kClimate[leaf], t);
        if (min_distance <= leaf_distance) continue;
        min_distance = leaf_distance;
        closest = leaf;
    }
    return closest;
}

// Whether a leaf of another biome than `best`'s is as near to the target as `best` is: then which
// of them a search ends at depends on where it began.
bool tied(i32 at, const ClimateTarget& t, i32 best, i64 best_distance) {
    const wg::ClimateNode& n = wg::kClimate[at];
    if (n.children == 0) return at != best && n.first != wg::kClimate[best].first;
    for (u32 i = 0; i < n.children; ++i) {
        const i32 child = static_cast<i32>(n.first + i);
        if (distance(wg::kClimate[child], t) <= best_distance && tied(child, t, best, best_distance)) return true;
    }
    return false;
}

// LinearCongruentialGenerator.next
ALWAYS_INLINE u64 lcg_next(u64 rval, u64 c) { return rval * (rval * 6364136223846793005ull + 1442695040888963407ull) + c; }

// BiomeManager.getFiddle: a tenth of the low bits, as a step of at most 0.45 either way.
ALWAYS_INLINE double fiddle(u64 rval) {
    const double uniform = static_cast<double>(static_cast<i64>(rval) >> 24 & 1023) / 1024.0;  // Math.floorMod(rval >> 24, 1024)
    return (uniform - 0.5) * 0.9;
}

// ...and those of a cell's corner, each way.
struct Fiddles {
    double x, y, z;
};
ALWAYS_INLINE Fiddles fiddles(i64 seed, i32 x, i32 y, i32 z) {
    const u64 s = static_cast<u64>(seed), ux = static_cast<u64>(static_cast<i64>(x)), uy = static_cast<u64>(static_cast<i64>(y));
    const u64 uz = static_cast<u64>(static_cast<i64>(z));
    u64 rval = s;
    rval = lcg_next(rval, ux);
    rval = lcg_next(rval, uy);
    rval = lcg_next(rval, uz);
    rval = lcg_next(rval, ux);
    rval = lcg_next(rval, uy);
    rval = lcg_next(rval, uz);
    const double fx = fiddle(rval);
    rval = lcg_next(rval, s);
    const double fy = fiddle(rval);
    rval = lcg_next(rval, s);
    return {fx, fy, fiddle(rval)};
}

// BiomeManager.getFiddledDistance: "Mth.square(distanceZ + fiddleZ) + Mth.square(distanceY + fiddleY) + Mth.square(distanceX +
// fiddleX)". `OfChunk`: CachedChunkBiomeResolver's, the other way round.
template <bool OfChunk>
ALWAYS_INLINE double fiddled_distance(i64 seed, i32 x, i32 y, i32 z, double dx, double dy, double dz) {
    const Fiddles f = fiddles(seed, x, y, z);
    const double a = dz + f.z, b = dy + f.y, c = dx + f.x;
    return OfChunk ? c * c + b * b + a * a : a * a + b * b + c * c;
}

}  // namespace

i32 climate_search_tree(const ClimateTarget& target, i32 last, u32 root) { return search(static_cast<i32>(root), target, last); }

namespace {

// How far a parameter lies outside of what a box spans of it (Climate.Parameter.distance), squared.
ALWAYS_INLINE i64 square_beyond(i64 value, i64 min, i64 max) {
    const i64 above = value - max, below = min - value;
    const i64 d = above > 0 ? above : std::max<i64>(below, 0);
    return d * d;
}

}  // namespace

// The nearest boxes without the tree. A search through it costs some three hundred looks at a box (six thousand cycles: a
// chunk's cells were a quarter of its terrain), and of all that one thing changes from a cell to the one above it: the depth.
//
// So a climate is taken without its depth first. Of the boxes that span one range of depths, which is the nearest then
// does not depend on the depth, and there are few such ranges: of the overworld's 7594 boxes 3795 are at depth 0, the same
// ones once more at depth 1, and four are something else. And those 3795 fill the space of the other five parameters without a
// gap or an overlap (looked at when the index is made): between the faces that any of them has along each parameter, a
// climate lies in one cell of a grid, and in the one box the cell is part of - or, where it lies beyond the outermost faces,
// nearest to the box that has the cell at the edge. On a face it is in the boxes on both sides.
//
// What is left is a handful of boxes for a whole column of cells (Near), each so far away without the depth, and for a cell
// the least of their sums.
//
// A pack's boxes may leave gaps, lie over one another, or have so many faces that no grid holds them. What was said of the depths
// is true of those as well: of the boxes that span one range of them the nearest are found by going through all, eight at a time
// and what eight lie in ahead of the eight. (Terralith's 1708 boxes in some thousand cycles a column, where the tree took four
// thousand a cell.)
class ClimateIndex {
  public:
    struct Near {
        static constexpr u32 kMost = 80;  // (32 boxes that meet in a corner, at two depths, and the few of other depths)
        static constexpr u32 kMostRanges = 32;
        u32 count = 0;
        i32 leaf[kMost];
        i64 distance[kMost];              // of all but the depth
        i32 shallow[kMost], deep[kMost];  // the depths the box spans
        u32 guess[kMostRanges] = {};      // of each range (Ranged) the box that was the nearest last
    };

    explicit ClimateIndex(i32 root) {
        rank_.resize(std::size(wg::kClimate));
        std::vector<i32> leaves;
        collect(root, leaves);
        whole_ = lay(leaves);
        if (whole_) return;
        // (Nothing of all this is kept then.)
        for (std::vector<i32>& faces : faces_) faces = {};
        for (std::vector<u16>& grid : cell_) grid = {};
        others_ = {}, grids_ = 0;
        by_range(leaves);
    }

    // Whether the boxes fill their space, so that a climate is looked up.
    bool whole() const { return whole_; }
    // Whether the nearest to a column of cells can be found together; else there is only the tree.
    bool of_columns() const { return whole_ || !ranged_.empty(); }
    // Whether how far a climate lies from any box can be said. Vanilla adds up the squares of its six parameters' ways as a whole
    // number of 64 bits, which runs over where they are longer than this (a parameter of 120 000, where the boxes are within
    // two). Then the nearest is whatever the tree comes by.
    static constexpr i64 kFar = 1'200'000'000;
    static bool measures(const ClimateTarget& t) {
        bool all = true;
        for (const i64 v : t.v) all &= v >= -kFar && v <= kFar;
        return all;
    }
    usize laid() const { return laid_; }

    // The boxes that can be the nearest to a climate, whatever its depth is. False: there are more of them than there is room
    // for.
    bool near(const ClimateTarget& t, Near& out) const {
        if (UNLIKELY(!whole_)) return near_of_ranges(t, out);
        u32 count = 0;
        const auto add = [&](i32 leaf, i64 distance) {
            const wg::ClimateNode& n = wg::kClimate[leaf];
            out.leaf[count] = leaf;
            out.distance[count] = distance;
            out.shallow[count] = n.min[kDepth];
            out.deep[count] = n.max[kDepth];
            ++count;
        };
        if (grids_ != 0) {
            u32 at[32] = {0}, ways = 1;  // the cells it lies in: two along every parameter in which it is on a face
            i64 beyond = 0;
            for (u32 p = 0; p < kPlace; ++p) {
                const std::vector<i32>& faces = faces_[p];
                const i64 v = t.v[kOf[p]];
                const u32 last = static_cast<u32>(faces.size()) - 2;  // the last of the ranges between two faces
                u32 range = 0;
                bool face = false;
                if (v <= faces.front()) {
                    beyond += (faces.front() - v) * (faces.front() - v);
                } else if (v >= faces.back()) {
                    range = last;
                    beyond += (v - faces.back()) * (v - faces.back());
                } else {
                    while (faces[range + 1] <= v) ++range;
                    face = faces[range] == v;
                }
                for (u32 i = 0; i < ways; ++i) at[i] = at[i] * (last + 1) + range;
                if (UNLIKELY(face)) {
                    for (u32 i = 0; i < ways; ++i) at[ways + i] = at[i] - 1;
                    ways *= 2;
                }
            }
            for (u32 g = 0; g < grids_; ++g) {
                const u32 first = count;
                for (u32 i = 0; i < ways; ++i) {
                    const i32 leaf = cell_[g][at[i]];
                    if (std::find(out.leaf + first, out.leaf + count, leaf) == out.leaf + count) add(leaf, beyond);
                }
            }
        }
        for (const i32 leaf : others_) {
            const wg::ClimateNode& n = wg::kClimate[leaf];
            i64 distance = 0;
            for (u32 p = 0; p < 7; ++p)
                if (p != kDepth) distance += square_beyond(t.v[p], n.min[p], n.max[p]);
            add(leaf, distance);
        }
        out.count = count;
        return true;
    }

    // The leaf a search from `last` ends at. Of several that are equally near that is `last`, if it is one of them, or the
    // first the tree comes by. `tied`: whether one of them is of another biome.
    i32 pick(const Near& near, i64 depth, i32 last, bool* tied = nullptr) const {
        i64 least = std::numeric_limits<i64>::max();
        u32 best = 0, ties = 0;
        for (u32 i = 0; i < near.count; ++i) {
            const i64 d = near.distance[i] + square_beyond(depth, near.shallow[i], near.deep[i]);
            if (d < least) {
                least = d;
                best = i;
                ties = 0;
            } else if (d == least) {
                ++ties;
            }
        }
        if (LIKELY(ties == 0)) return near.leaf[best];
        i32 found = near.leaf[best];
        for (u32 i = 0; i < near.count; ++i) {
            if (near.distance[i] + square_beyond(depth, near.shallow[i], near.deep[i]) != least) continue;
            const i32 leaf = near.leaf[i];
            if (tied && wg::kClimate[leaf].first != wg::kClimate[near.leaf[best]].first) *tied = true;
            if (found != last && (leaf == last || rank_[static_cast<usize>(leaf)] < rank_[static_cast<usize>(found)]))
                found = leaf;
        }
        return found;
    }

  private:
    // A list of a data pack's may be of any boxes: forty that have no face in common make a grid of three thousand million cells.
    // (The overworld's 7594 make one of some thirty thousand.)
    static constexpr usize kMostCells = usize{1} << 22, kMostFaces = 1024;

    bool lay(const std::vector<i32>& leaves) {
        struct Depths {
            i32 min, max;
            std::vector<i32> leaves;
        };
        std::vector<Depths> by_depth;
        for (const i32 leaf : leaves) {
            const wg::ClimateNode& n = wg::kClimate[leaf];
            auto it = by_depth.begin();
            while (it != by_depth.end() && (it->min != n.min[kDepth] || it->max != n.max[kDepth])) ++it;
            if (it == by_depth.end()) it = by_depth.insert(it, {n.min[kDepth], n.max[kDepth], {}});
            it->leaves.push_back(leaf);
            if (by_depth.size() > Near::kMost) return false;  // (there is one of each at the least that is near)
        }
        for (const Depths& d : by_depth)
            for (const i32 leaf : d.leaves) {
                if (d.leaves.size() <= kFew) {
                    others_.push_back(leaf);
                    continue;
                }
                const wg::ClimateNode& n = wg::kClimate[leaf];
                for (u32 p = 0; p < kPlace; ++p) faces_[p].push_back(n.min[kOf[p]]), faces_[p].push_back(n.max[kOf[p]]);
            }
        usize cells = 1;
        for (std::vector<i32>& faces : faces_) {
            std::sort(faces.begin(), faces.end());
            faces.erase(std::unique(faces.begin(), faces.end()), faces.end());
            const usize ranges = faces.empty() ? 0 : faces.size() - 1;
            if (faces.size() > kMostFaces || (ranges != 0 && cells > kMostCells / ranges)) return false;
            cells *= ranges;
        }
        for (const Depths& d : by_depth) {
            if (d.leaves.size() <= kFew) continue;
            if (grids_ == std::size(cell_)) return false;
            std::vector<u16>& grid = cell_[grids_++];
            grid.assign(cells, kNone);
            laid_ += cells;
            for (const i32 leaf : d.leaves)
                if (!enter(grid, leaf)) return false;
            if (std::find(grid.begin(), grid.end(), kNone) != grid.end()) return false;
        }
        return others_.size() + 32 * grids_ <= Near::kMost;
    }

    // The boxes that span one range of depths, eight to a block: of each parameter but the depth the eight least and the eight
    // most. And over them blocks of eight boxes that are each what a block lies in.
    static constexpr u32 kSix = 6;
    static constexpr u32 kOfSix[kSix] = {0, 1, 2, 3, 5, 6};
    struct alignas(32) Eight {
        i32 min[kSix][8], max[kSix][8];
        void put(u32 at, const i32 (&least)[kSix], const i32 (&most)[kSix]) {
            for (u32 p = 0; p < kSix; ++p) min[p][at] = least[p], max[p][at] = most[p];
        }
    };
    struct Ranged {
        i32 shallow, deep;
        std::vector<i32> leaves;
        std::vector<Eight> blocks, over;
    };
    void by_range(const std::vector<i32>& leaves) {
        for (const i32 leaf : leaves) {
            const wg::ClimateNode& n = wg::kClimate[leaf];
            auto it = std::ranges::find_if(
                ranged_, [&](const Ranged& r) { return r.shallow == n.min[kDepth] && r.deep == n.max[kDepth]; });
            if (it == ranged_.end()) {
                if (ranged_.size() == Near::kMostRanges) return ranged_.clear();
                it = ranged_.insert(it, {n.min[kDepth], n.max[kDepth], {}, {}, {}});
            }
            it->leaves.push_back(leaf);  // (in the tree's order: those side by side lie near each other)
        }
        const auto blocks_of = [&](usize count, auto&& box) {
            std::vector<Eight> out((count + 7) / 8);
            i32 least[kSix], most[kSix];
            for (usize i = 0; i < out.size() * 8; ++i) {
                box(std::min(i, count - 1), least,
                    most);  // (the last is there more than once: who finds it again passes it over)
                out[i / 8].put(static_cast<u32>(i % 8), least, most);
            }
            return out;
        };
        for (Ranged& r : ranged_) {
            r.blocks = blocks_of(r.leaves.size(), [&](usize i, i32(&least)[kSix], i32(&most)[kSix]) {
                const wg::ClimateNode& n = wg::kClimate[r.leaves[i]];
                for (u32 p = 0; p < kSix; ++p) least[p] = n.min[kOfSix[p]], most[p] = n.max[kOfSix[p]];
            });
            r.over = blocks_of(r.blocks.size(), [&](usize i, i32(&least)[kSix], i32(&most)[kSix]) {
                const usize there = std::min<usize>(r.leaves.size() - i * 8, 8);
                for (u32 p = 0; p < kSix; ++p) {
                    least[p] = *std::min_element(r.blocks[i].min[p], r.blocks[i].min[p] + there);
                    most[p] = *std::max_element(r.blocks[i].max[p], r.blocks[i].max[p] + there);
                }
            });
        }
    }
    // How far a climate lies from each of eight boxes, squared: the even ones and the odd ones.
    struct Eighth {
        __m256i even, odd;
        // Which of them are no further than `least`.
        u32 within(i64 least) const {
            const __m256i most = _mm256_set1_epi64x(least);
            const u32 e = static_cast<u32>(_mm256_movemask_pd(_mm256_castsi256_pd(_mm256_cmpgt_epi64(even, most))));
            const u32 o = static_cast<u32>(_mm256_movemask_pd(_mm256_castsi256_pd(_mm256_cmpgt_epi64(odd, most))));
            return ~(_pdep_u32(e, 0x55) | _pdep_u32(o, 0xAA)) & 255;
        }
        i64 of(u32 i) const {
            alignas(32) i64 all[2][4];
            _mm256_store_si256(reinterpret_cast<__m256i*>(all[0]), even),
                _mm256_store_si256(reinterpret_cast<__m256i*>(all[1]), odd);
            return all[i & 1][i >> 1];
        }
    };
    ALWAYS_INLINE static Eighth away(const Eight& of, const __m256i (&t)[kSix]) {
        Eighth out{_mm256_setzero_si256(), _mm256_setzero_si256()};
        for (u32 p = 0; p < kSix; ++p) {
            const __m256i above = _mm256_sub_epi32(t[p], _mm256_load_si256(reinterpret_cast<const __m256i*>(of.max[p])));
            const __m256i below = _mm256_sub_epi32(_mm256_load_si256(reinterpret_cast<const __m256i*>(of.min[p])), t[p]);
            const __m256i d = _mm256_max_epi32(_mm256_max_epi32(above, below), _mm256_setzero_si256()),
                          odd = _mm256_srli_epi64(d, 32);
            out.even = _mm256_add_epi64(out.even, _mm256_mul_epi32(d, d));
            out.odd = _mm256_add_epi64(out.odd, _mm256_mul_epi32(odd, odd));
        }
        return out;
    }
    bool near_of_ranges(const ClimateTarget& t, Near& out) const {
        __m256i at[kSix];
        for (u32 p = 0; p < kSix; ++p) at[p] = _mm256_set1_epi32(static_cast<i32>(t.v[kOfSix[p]]));  // (measures)
        u32 count = 0;
        for (usize i = 0; i < ranged_.size(); ++i) {
            const Ranged& r = ranged_[i];
            const u32 first = count;
            u32& guess = out.guess[i];
            i64 least = away(r.blocks[guess / 8], at).of(guess % 8);
            for (usize o = 0; o < r.over.size(); ++o) {
                const Eighth over = away(r.over[o], at);
                for (u32 some = over.within(least); some; some &= some - 1) {
                    const u32 block = static_cast<u32>(o) * 8 + static_cast<u32>(std::countr_zero(some));
                    if (block >= r.blocks.size() || over.of(block % 8) > least) continue;  // (one ahead of it had a nearer one)
                    const Eighth its = away(r.blocks[block], at);
                    for (u32 which = its.within(least); which; which &= which - 1) {
                        const u32 k = static_cast<u32>(std::countr_zero(which));
                        const i64 d = its.of(k);
                        if (block * 8 + k >= r.leaves.size() || d > least) continue;
                        if (d < least) least = d, count = first, guess = block * 8 + k;
                        if (UNLIKELY(count == Near::kMost)) return false;
                        out.leaf[count] = r.leaves[block * 8 + k], out.distance[count] = d;
                        out.shallow[count] = r.shallow, out.deep[count] = r.deep;
                        ++count;
                    }
                }
            }
        }
        out.count = count;
        return true;
    }

    static constexpr u32 kPlace = 5, kDepth = 4;
    static constexpr u32 kOf[kPlace] = {0, 1, 2, 3, 5};  // temperature, humidity, continentalness, erosion, weirdness
    static constexpr usize kFew = 8;                     // boxes of one range of depths that are looked at one by one
    static constexpr u16 kNone = 0xFFFF;

    void collect(i32 at, std::vector<i32>& leaves) {
        const wg::ClimateNode& n = wg::kClimate[at];
        if (n.children == 0) {
            rank_[static_cast<usize>(at)] = static_cast<u16>(leaves.size());
            leaves.push_back(at);
        }
        for (u32 i = 0; i < n.children; ++i) collect(static_cast<i32>(n.first + i), leaves);
    }
    // A box takes the cells it is made of. False: one is another's already, or the box has no inside.
    bool enter(std::vector<u16>& grid, i32 leaf) const {
        const wg::ClimateNode& n = wg::kClimate[leaf];
        if (n.min[6] != 0 || n.max[6] != 0) return false;
        u32 from[kPlace], to[kPlace], at[kPlace];
        for (u32 p = 0; p < kPlace; ++p) {
            const std::vector<i32>& faces = faces_[p];
            from[p] = static_cast<u32>(std::ranges::lower_bound(faces, n.min[kOf[p]]) - faces.begin());
            to[p] = static_cast<u32>(std::ranges::lower_bound(faces, n.max[kOf[p]]) - faces.begin());
            if (from[p] >= to[p]) return false;
            at[p] = from[p];
        }
        for (;;) {
            usize index = 0;
            for (u32 p = 0; p < kPlace; ++p) index = index * (faces_[p].size() - 1) + at[p];
            if (grid[index] != kNone) return false;
            grid[index] = static_cast<u16>(leaf);
            u32 p = kPlace;
            while (p != 0 && ++at[p - 1] == to[p - 1]) --p, at[p] = from[p];
            if (p == 0) return true;
        }
    }

    bool whole_ = false;
    usize laid_ = 0;  // how many cells there were, whether they came to be an index or not
    std::vector<i32> faces_[kPlace];
    std::vector<u16> cell_[2];  // the leaf of every cell, for each range of depths that has a grid of its own
    u32 grids_ = 0;
    std::vector<i32> others_;
    std::vector<Ranged> ranged_;  // (where there is no grid)
    std::vector<u16> rank_;       // of a leaf, how many the tree comes by before it
};

std::shared_ptr<const ClimateIndex> make_climate_index(u32 root) {
    return std::make_shared<const ClimateIndex>(static_cast<i32>(root));
}

bool climate_is_indexed(const Generation& of) { return of.climate().whole(); }
usize climate_index_cells(const Generation& of) { return of.climate().laid(); }

i32 climate_search(const Generation& of, const ClimateTarget& target, i32 last) {
    const ClimateIndex& index = of.climate();
    // (Where no way can be told from another it matters which leaf a search begins with. In vanilla that is the last of the
    // thread's; here it has to be the same whoever asks.)
    if (UNLIKELY(!ClimateIndex::measures(target))) return climate_search_tree(target, kNoLeaf, of.preset.climate_root);
    ClimateIndex::Near near;
    if (UNLIKELY(!index.of_columns() || !index.near(target, near)))
        return climate_search_tree(target, last, of.preset.climate_root);
    return index.pick(near, target.v[4], last);
}

namespace {

template <class F>
bool of_all_six(const wg::Preset& p, F&& is) {
    bool all = p.biome_source == wg::BiomeSource::kMultiNoise;
    for (const u32 node : {p.temperature, p.vegetation, p.continents, p.erosion, p.depth, p.ridges}) all = all && is(node);
    return all;
}

}  // namespace

bool one_climate(const Noises& noises, const wg::Preset& p) {
    return of_all_six(p, [&](u32 node) { return noises.bounds().same_either_way(node); });
}
bool one_climate_of_chunks(const Noises& noises, const wg::Preset& p) {
    return of_all_six(p, [&](u32 node) { return noises.bounds().steady(node); });
}

namespace {

// TheEndBiomeSource.getNoiseBiome: the middle island within 64 chunks of the middle of the world;
// further out, by how high the islands stand (the router's erosion) at the middle of the cell's
// chunk. (The squares are longs' in vanilla.)
u16 end_biome(Sampler& sampler, const wg::Preset& preset, i32 qx, i32 qy, i32 qz) {
    namespace biome = proto::reg::worldgen_biome;
    const i32 chunk_x = (qx << 2) >> 4, chunk_z = (qz << 2) >> 4;
    if (static_cast<i64>(chunk_x) * chunk_x + static_cast<i64>(chunk_z) * chunk_z <= 4096)
        return static_cast<u16>(biome::kTheEnd);
    const double height =
        static_cast<double>(sampler.value(preset.erosion, (chunk_x * 2 + 1) * 8, qy << 2, (chunk_z * 2 + 1) * 8));
    if (height > 0.25) return static_cast<u16>(biome::kEndHighlands);
    if (height >= -0.0625) return static_cast<u16>(biome::kEndMidlands);
    return static_cast<u16>(height < -0.21875 ? biome::kSmallEndIslands : biome::kEndBarrens);
}

// BiomeSource.getNoiseBiome of a source that no climate is asked for: a cell's biome is a function of the cell alone.
u16 place_biome(Sampler& sampler, const wg::Preset& preset, i32 qx, i32 qy, i32 qz) {
    const u16* const squares = &wg::kBiomeSquares[preset.first_square];
    if (preset.biome_source == wg::BiomeSource::kFixed) return squares[0];
    if (preset.biome_source == wg::BiomeSource::kCheckerboard)
        return squares[floor_mod((qx >> preset.square_shift) + (qz >> preset.square_shift), preset.squares)];
    return end_biome(sampler, preset, qx, qy, qz);
}

// The climate of columns of cells, a column by itself: the six functions of a multi-noise preset
// (MultiNoiseBiomeSource.createResolverForChunk). Five of them do not depend on the height as a rule, by what they are made of
// (Bounds::level), and are asked for once a column.
struct ColumnsClimate {
    i32 height;
    float* place[5];       // temperature, vegetation, continents, erosion, ridges: by column, or by cell as the depth
    bool once[5];          // ...which of them are by column
    float* depth;          // by cell: column * height + y
    bool flat = true;      // (all five are by column)
    bool measures = true;  // (ClimateIndex::measures, of all of them)

    // `v`: cells four blocks apart; column x + z * v.size_x.
    ColumnsClimate(Sampler& sampler, const wg::Preset& preset, const Volume& v) : height(v.size_y) {
        const u16 functions[5] = {preset.temperature, preset.vegetation, preset.continents, preset.erosion, preset.ridges};
        const Bounds& bounds = sampler.noises().bounds();
        constexpr float kFar = static_cast<float>(ClimateIndex::kFar) / 10000.0f;
        for (const u16 node : {functions[0], functions[1], functions[2], functions[3], functions[4], preset.depth})
            measures = measures && bounds[node].least >= -kFar && bounds[node].most <= kFar;
        Scratch& scratch = sampler.scratch();
        const Volume layer{v.size_x, 1, v.size_z, v.min_x, 0, v.min_z, v.step_x, v.step_y, v.step_z};
        for (u32 i = 0; i < 5; ++i) {
            // (One that hangs on what was asked before is asked for all heights, as vanilla asks: what holds a slice makes a
            // layer of that itself.)
            const u16 node = functions[i];
            once[i] = bounds.level(node) && (bounds.steady(node) || wg::kNodes[node].op == wg::Op::kSliceY);
            flat = flat && once[i];
            place[i] = scratch.take(once[i] ? layer.size() : v.size());
            sampler.volume(node, place[i], once[i] ? layer : v);
        }
        depth = scratch.take(v.size());
        sampler.volume(preset.depth, depth, v);
    }
    ClimateTarget target(u32 column, i32 y) const {
        const u32 cell = column * static_cast<u32>(height) + static_cast<u32>(y);
        const auto of = [&](u32 i) { return place[i][once[i] ? column : cell]; };
        return climate_target(of(0), of(1), of(2), of(3), depth[cell], of(4));
    }
};

}  // namespace

u16 biome_by_value(Sampler& sampler, const Generation& of, i32 qx, i32 qy, i32 qz, i32& last) {
    const wg::Preset& preset = of.preset;
    if (preset.biome_source != wg::BiomeSource::kMultiNoise) return place_biome(sampler, preset, qx, qy, qz);
    // Climate.Sampler.sample: the six functions at the cell's block, each by itself.
    const i32 x = qx << 2, y = qy << 2, z = qz << 2;
    const float temperature = sampler.value(preset.temperature, x, y, z);
    const float vegetation = sampler.value(preset.vegetation, x, y, z);
    const float continents = sampler.value(preset.continents, x, y, z);
    const float erosion = sampler.value(preset.erosion, x, y, z);
    const float depth = sampler.value(preset.depth, x, y, z);
    const float ridges = sampler.value(preset.ridges, x, y, z);
    last = climate_search(of, climate_target(temperature, vegetation, continents, erosion, depth, ridges), last);
    return climate_biome(last);
}

namespace {

template <bool OfChunk>
QuartCell nearest_cell(i64 zoom_seed, i32 x, i32 y, i32 z) {
    const i32 ax = x - 2, ay = y - 2, az = z - 2;
    const i32 px = ax >> 2, py = ay >> 2, pz = az >> 2;
    const double fx = static_cast<double>(ax & 3) / 4.0, fy = static_cast<double>(ay & 3) / 4.0,
                 fz = static_cast<double>(az & 3) / 4.0;
    u32 nearest = 0;
    double least = std::numeric_limits<double>::infinity();
    for (u32 i = 0; i < 8; ++i) {
        const bool x_even = (i & 4) == 0, y_even = (i & 2) == 0, z_even = (i & 1) == 0;
        const double d = fiddled_distance<OfChunk>(zoom_seed, x_even ? px : px + 1, y_even ? py : py + 1, z_even ? pz : pz + 1,
                                                   x_even ? fx : fx - 1.0, y_even ? fy : fy - 1.0, z_even ? fz : fz - 1.0);
        if (least > d) {
            nearest = i;
            least = d;
        }
    }
    return {(nearest & 4) == 0 ? px : px + 1, (nearest & 2) == 0 ? py : py + 1, (nearest & 1) == 0 ? pz : pz + 1};
}

}  // namespace

QuartCell zoom_cell(i64 zoom_seed, i32 x, i32 y, i32 z) { return nearest_cell<false>(zoom_seed, x, y, z); }
QuartCell zoom_cell_of_chunk(i64 zoom_seed, i32 x, i32 y, i32 z) { return nearest_cell<true>(zoom_seed, x, y, z); }

ZoomedBiomes::ZoomedBiomes(const BiomeGrid& grid, i64 zoom_seed)
    : grid_(grid),
      seed_(zoom_seed),
      heights_(grid.height + 1),
      first_(1 - grid.qy0 - (i64{grid.qx0} * kAcross + grid.qz0) * heights_) {
    const i32 height = grid.height;
    for (i32 x = 0; x < kAcross; ++x)
        for (i32 z = 0; z < kAcross; ++z) {
            const u16* const a = &grid.cells[(x * BiomeGrid::kWidth + z) * height];
            const u16 *const b = a + height, *const c = a + BiomeGrid::kWidth * height, *const d = c + height;
            u16* const out = &one_[(x * kAcross + z) * heights_];
            // (Under the lowest cell and over the highest one there is that cell again.)
            const auto one = [&](i32 low, i32 high) {
                const i32 differ = (b[low] ^ a[low]) | (c[low] ^ a[low]) | (d[low] ^ a[low]) | (a[high] ^ a[low]) |
                                   (b[high] ^ a[low]) | (c[high] ^ a[low]) | (d[high] ^ a[low]);
                return differ ? kSeveral : a[low];
            };
            out[0] = one(0, 0);
            for (i32 y = 1; y < height; ++y) out[y] = one(y - 1, y);
            out[height] = one(height - 1, height - 1);
        }
    for (Corners& c : near_) c.known = false;
}

const ZoomedBiomes::Corners& ZoomedBiomes::corners(i32 px, i32 py, i32 pz) const {
    Corners& c = near_[(py & 3) | (pz & 3) << 2 | (px & 1) << 4];
    if (!c.known || c.px != px || c.py != py || c.pz != pz) {
        c.known = true;
        c.px = px, c.py = py, c.pz = pz;
        for (u32 i = 0; i < 8; ++i) {
            const Fiddles f =
                fiddles(seed_, px + static_cast<i32>(i >> 2), py + static_cast<i32>(i >> 1 & 1), pz + static_cast<i32>(i & 1));
            c.x[i] = f.x, c.y[i] = f.y, c.z[i] = f.z;
        }
    }
    return c;
}

u16 ZoomedBiomes::nearest(i32 x, i32 y, i32 z) const {
    const i32 ax = x - 2, ay = y - 2, az = z - 2;
    const i32 px = ax >> 2, py = ay >> 2, pz = az >> 2;
    const Corners& c = corners(px, py, pz);
    // Four corners at a time: "Mth.square(distanceX + fiddleX) + Mth.square(distanceY + fiddleY) + Mth.square(distanceZ +
    // fiddleZ)".
    const double fx = static_cast<double>(ax & 3) / 4.0, fy = static_cast<double>(ay & 3) / 4.0,
                 fz = static_cast<double>(az & 3) / 4.0;
    const auto distances = [&](u32 from) {
        const __m256d dz = _mm256_add_pd(_mm256_setr_pd(fz, fz - 1.0, fz, fz - 1.0), _mm256_load_pd(c.z + from));
        const __m256d dy = _mm256_add_pd(_mm256_setr_pd(fy, fy, fy - 1.0, fy - 1.0), _mm256_load_pd(c.y + from));
        const __m256d dx = _mm256_add_pd(_mm256_set1_pd(from ? fx - 1.0 : fx), _mm256_load_pd(c.x + from));
        return _mm256_add_pd(_mm256_add_pd(_mm256_mul_pd(dx, dx), _mm256_mul_pd(dy, dy)), _mm256_mul_pd(dz, dz));
    };
    alignas(32) double d[8];
    _mm256_store_pd(d, distances(0));
    _mm256_store_pd(d + 4, distances(4));
    u32 nearest = 0;
    for (u32 i = 1; i < 8; ++i)
        if (d[nearest] > d[i]) nearest = i;
    return grid_.at(px + static_cast<i32>(nearest >> 2), py + static_cast<i32>(nearest >> 1 & 1),
                    pz + static_cast<i32>(nearest & 1));
}

bool ZoomedBiomes::section(u32 si, u16& one, u16* ids) const {
    // The five by five by five boxes of blocks that lie between the same eight cells: 2, 4, 4, 4 and 2 blocks a side.
    constexpr i32 kFrom[5] = {0, 2, 6, 10, 14}, kTo[5] = {2, 6, 10, 14, 16};
    static_assert(kAcross == 5);
    const auto boxes = [&](i32 x, i32 z) { return &one_[(x * kAcross + z) * heights_ + static_cast<i64>(si) * 4]; };
    one = boxes(0, 0)[0];
    u32 differ = one == kSeveral;
    for (i32 x = 0; x < 5; ++x)
        for (i32 z = 0; z < 5; ++z)
            for (i32 y = 0; y < 5; ++y) differ |= static_cast<u32>(boxes(x, z)[y] ^ one);
    if (LIKELY(!differ)) return false;

    const i32 qy = grid_.qy0 + static_cast<i32>(si) * 4 - 1;
    for (i32 x = 0; x < 5; ++x)
        for (i32 z = 0; z < 5; ++z)
            for (i32 y = 0; y < 5; ++y) {
                if (const u16 all = boxes(x, z)[y]; all != kSeveral) {
                    for (i32 by = kFrom[y]; by < kTo[y]; ++by)
                        for (i32 bz = kFrom[z]; bz < kTo[z]; ++bz)
                            std::fill_n(&ids[by << 8 | bz << 4 | kFrom[x]], kTo[x] - kFrom[x], all);
                    continue;
                }
                // Blocks of one box have their corners in common, and each square of a distance with fifteen others.
                const i32 px = grid_.qx0 + x, py = qy + y, pz = grid_.qz0 + z;
                const Corners& c = corners(px, py, pz);
                alignas(32) double sx[8][4], sy[8][4], sz[8][4];
                __m256d biome[8];
                for (u32 i = 0; i < 8; ++i) {
                    const auto squares = [](double* out, double by, bool far) {
                        const __m256d at = _mm256_setr_pd(0.0, 0.25, 0.5, 0.75);
                        const __m256d d = _mm256_add_pd(far ? _mm256_sub_pd(at, _mm256_set1_pd(1.0)) : at, _mm256_set1_pd(by));
                        _mm256_store_pd(out, _mm256_mul_pd(d, d));
                    };
                    squares(sx[i], c.x[i], (i & 4) != 0), squares(sy[i], c.y[i], (i & 2) != 0),
                        squares(sz[i], c.z[i], (i & 1) != 0);
                    const u16 its =
                        grid_.at(px + static_cast<i32>(i >> 2), py + static_cast<i32>(i >> 1 & 1), pz + static_cast<i32>(i & 1));
                    biome[i] = _mm256_set1_pd(static_cast<double>(its));
                }
                // (A box at the edge of the section is half of one: its blocks are the third and the fourth, or the first two.)
                const i32 x0 = x * 4 - 2, y0 = y * 4 - 2, z0 = z * 4 - 2;
                for (i32 by = kFrom[y]; by < kTo[y]; ++by)
                    for (i32 bz = kFrom[z]; bz < kTo[z]; ++bz) {
                        const auto distance = [&](u32 i) {
                            return _mm256_add_pd(_mm256_add_pd(_mm256_load_pd(sx[i]), _mm256_set1_pd(sy[i][by - y0])),
                                                 _mm256_set1_pd(sz[i][bz - z0]));
                        };
                        __m256d least = distance(0), nearest = biome[0];
                        for (u32 i = 1; i < 8; ++i) {
                            const __m256d d = distance(i), nearer = _mm256_cmp_pd(d, least, _CMP_LT_OQ);
                            least = _mm256_blendv_pd(least, d, nearer);
                            nearest = _mm256_blendv_pd(nearest, biome[i], nearer);
                        }
                        alignas(16) i32 found[4];
                        _mm_store_si128(reinterpret_cast<__m128i*>(found), _mm256_cvtpd_epi32(nearest));
                        for (i32 bx = kFrom[x]; bx < kTo[x]; ++bx) ids[by << 8 | bz << 4 | bx] = static_cast<u16>(found[bx - x0]);
                    }
            }
    return true;
}

u16 CarverBiomes::at(const QuartCell& cell) {
    if (grid && cell.y >= grid->qy0 && cell.y < grid->qy0 + grid->height &&
        LIKELY(grid->sure[(cell.x - grid->qx0) * BiomeGrid::kWidth + cell.z - grid->qz0])) {
        left_out.push_back(cell);
        return grid->at(cell.x, cell.y, cell.z);
    }
    for (const QuartCell& c : left_out) biome_by_value(climate, of, c.x, c.y, c.z, last);
    left_out.clear();
    return biome_by_value(climate, of, cell.x, cell.y, cell.z, last);
}

namespace {

// Where a cell of a chunk stands among those that fill_biomes makes: section by section, by y << 4 | z << 2 | x.
u32 cell_of(i32 x, i32 y, i32 z) { return static_cast<u32>(y >> 2) * 64 + static_cast<u32>((y & 3) << 4 | z << 2 | x); }

}  // namespace

void BiomeColumns::begin(Sampler& sampler, const Generation& of, i32 chunk_x, i32 chunk_z, i32 chunks, i32 min_y, u32 sections) {
    DCHECK(chunks >= 1 && chunks <= kMostChunks);
    const wg::Preset& preset = of.preset;
    of_ = &of;
    qx0_ = chunk_x * 4 - 1;
    qz0_ = chunk_z * 4 - 1;
    width_ = chunks * 4 + 2;
    min_y_ = min_y;
    height_ = static_cast<i32>(sections) * 4;
    std::fill_n(unsure_, width_ * width_, false);
    if (preset.biome_source != wg::BiomeSource::kMultiNoise) {
        // A cell's biome is a function of the cell alone here (no search remembers the one before).
        for (i32 x = 0; x < width_; ++x)
            for (i32 z = 0; z < width_; ++z)
                for (i32 y = 0; y < height_; ++y)
                    cells_[(x * width_ + z) * height_ + y] = place_biome(sampler, preset, qx0_ + x, (min_y >> 2) + y, qz0_ + z);
        return;
    }
    if (UNLIKELY(!one_climate_of_chunks(sampler.noises(), preset))) {
        // Each chunk that has a cell here by itself, as vanilla fills it.
        u16 theirs[BiomeGrid::kMostCells * 16];
        DCHECK(static_cast<usize>(height_) * 16 <= std::size(theirs));
        for (i32 cz = -1; cz <= chunks; ++cz)
            for (i32 cx = -1; cx <= chunks; ++cx) {
                sampler.reset();
                fill_biomes(sampler, of, chunk_x + cx, chunk_z + cz, min_y, sections, theirs);
                for (i32 x = std::max(cx * 4 + 1, 0); x < std::min(cx * 4 + 5, width_); ++x)
                    for (i32 z = std::max(cz * 4 + 1, 0); z < std::min(cz * 4 + 5, width_); ++z)
                        for (i32 y = 0; y < height_; ++y)
                            cells_[(x * width_ + z) * height_ + y] = theirs[cell_of(x - cx * 4 - 1, y, z - cz * 4 - 1)];
            }
        return;
    }
    // The functions of the climate come out the same whichever volume they are sampled over that begins as low, so these are the
    // climates every chunk would find by itself. A cell where no other biome is as near is that biome whatever was asked before
    // it.
    const Volume v{width_, height_, width_, qx0_ * 4, min_y, qz0_ * 4, 4, 4, 4};
    Scratch& scratch = sampler.scratch();
    const Scratch::Mark mark = scratch.mark();
    const ColumnsClimate climate(sampler, preset, v);
    const ClimateIndex& index = of.climate();
    const bool of_columns = climate.flat && climate.measures && index.of_columns();
    ClimateIndex::Near near;
    i32 last = kNoLeaf;
    for (i32 z = 0; z < width_; ++z) {
        for (i32 x = 0; x < width_; ++x) {
            const u32 column = static_cast<u32>(x + z * width_);
            u16* const out = &cells_[(x * width_ + z) * height_];
            bool& unsure = unsure_[x * width_ + z];
            const bool by_column = of_columns && LIKELY(index.near(climate.target(column, 0), near));
            for (i32 y = 0; y < height_; ++y) {
                if (by_column) {
                    last =
                        index.pick(near, quantize_coord(climate.depth[column * static_cast<u32>(height_) + static_cast<u32>(y)]),
                                   last, &unsure);
                } else {
                    const ClimateTarget t = climate.target(column, y);
                    last = climate_search(of, t, last);
                    unsure = unsure || tied(preset.climate_root, t, last, distance(wg::kClimate[last], t));
                }
                out[y] = climate_biome(last);
            }
        }
    }
    scratch.release(mark);
}

void BiomeColumns::grid(Sampler& sampler, i32 chunk_x, i32 chunk_z, BiomeGrid& grid, u16* own) const {
    constexpr i32 kW = BiomeGrid::kWidth;
    grid.qx0 = chunk_x * 4 - 1;
    grid.qy0 = min_y_ >> 2;
    grid.qz0 = chunk_z * 4 - 1;
    grid.height = height_;
    const i32 dx = grid.qx0 - qx0_, dz = grid.qz0 - qz0_;
    DCHECK(dx >= 0 && dz >= 0 && dx + kW <= width_ && dz + kW <= width_);
    const auto column = [&](i32 x, i32 z) { return &grid.cells[(x * kW + z) * height_]; };
    // Which of the nine chunks a column of the grid is a cell of; and there, quart -1 is its 3, quart 4 its 0.
    const auto side = [](i32 q) { return q == 0 ? 0 : q == kW - 1 ? 2 : 1; };
    bool unsure[3][3] = {};
    for (i32 x = 0; x < kW; ++x)
        for (i32 z = 0; z < kW; ++z) {
            const i32 from = (dx + x) * width_ + dz + z;
            std::copy_n(&cells_[from * height_], height_, column(x, z));
            grid.sure[x * kW + z] = !unsure_[from];
            unsure[side(x)][side(z)] |= unsure_[from];
        }
    // A chunk with a cell in which it mattered is filled whole, the way vanilla does.
    for (i32 nx = 0; nx < 3; ++nx)
        for (i32 nz = 0; nz < 3; ++nz) {
            if (LIKELY(!unsure[nx][nz])) continue;
            u16 theirs[BiomeGrid::kMostCells * 16];
            DCHECK(static_cast<usize>(height_) * 16 <= std::size(theirs));
            sampler.reset();
            fill_biomes(sampler, *of_, chunk_x + nx - 1, chunk_z + nz - 1, min_y_, static_cast<u32>(height_) / 4, theirs);
            for (i32 x = 0; x < kW; ++x)
                for (i32 z = 0; z < kW; ++z) {
                    if (side(x) != nx || side(z) != nz) continue;
                    const i32 lx = (x - 1) & 3, lz = (z - 1) & 3;
                    for (i32 y = 0; y < height_; ++y) column(x, z)[y] = theirs[cell_of(lx, y, lz)];
                }
        }
    grid.present.clear(std::size(wg::kBiomeTemperature));
    u64* const present = grid.present.words();
    for (i32 i = 0; i < kW * kW * height_; ++i) present[grid.cells[i] >> 6] |= u64{1} << (grid.cells[i] & 63);
    if (!own) return;
    for (i32 x = 0; x < 4; ++x)
        for (i32 z = 0; z < 4; ++z)
            for (i32 y = 0; y < height_; ++y) own[cell_of(x, y, z)] = column(x + 1, z + 1)[y];
}

void fill_biome_grid(Sampler& sampler, const Generation& of, i32 chunk_x, i32 chunk_z, i32 min_y, u32 sections, BiomeGrid& grid,
                     u16* own) {
    thread_local std::unique_ptr<BiomeColumns> columns;
    if (!columns) columns = std::make_unique<BiomeColumns>();
    columns->begin(sampler, of, chunk_x, chunk_z, 1, min_y, sections);
    columns->grid(sampler, chunk_x, chunk_z, grid, own);
}

void upscale_biomes(const BiomeGrid& grid, i64 zoom_seed, u32 sections, world::ChunkArena& arena, u16* biome,
                    world::BiomeSection*& several, base::Bits* palettes) {
    several = nullptr;
    bool one = true;
    for (i32 i = 1; one && i < BiomeGrid::kWidth * BiomeGrid::kWidth * grid.height; ++i) one = grid.cells[i] == grid.cells[0];
    if (one) {  // (nearly every chunk, but at an edge: and all of the end's middle, and of a flat world)
        std::fill_n(biome, sections, grid.cells[0]);
        if (palettes) palettes->set(grid.cells[0]);
        return;
    }
    const ZoomedBiomes zoomed(grid, zoom_seed);
    alignas(32) u16 ids[4096];
    for (u32 si = 0; si < sections; ++si) {
        if (palettes) palettes->set(zoomed.first_of(si));
        if (!zoomed.section(si, biome[si], ids)) continue;
        const world::BiomeSection made = world::pack_biomes(ids, biome[si], [&](usize n) { return arena.alloc(n); });
        if (palettes) palettes->set(biome[si]);
        if (made.bits == 0) continue;  // (another was near, and nowhere the nearest)
        if (!several) several = world::biome_row_in(arena, sections);
        several[si] = made;
        if (palettes) made.each([&](u32 id) { palettes->set(id); });
    }
}

u16 climate_biome(i32 leaf) { return wg::kClimate[leaf].first; }

std::vector<u16> asked_to_begin(std::span<const wg::SpawnParameter> parameters, const Bounds& bounds) {
    std::vector<u16> all;
    for (const wg::SpawnParameter& p : parameters) all.push_back(p.node);
    std::vector<u16> each = all;
    std::ranges::sort(each);
    each.erase(std::ranges::unique(each).begin(), each.end());
    return std::ranges::all_of(each, [&](u16 node) { return bounds.steady_by_value(node); }) ? each : all;
}

void spawn_origin(Sampler& sampler, const wg::Preset& preset, i32& x, i32& z) {
    sampler.reset();
    x = z = 0;
    if (preset.spawn.points == 0) return;
    // getSpawnPositionAndFitness: how far the climate at a block is from the nearest of the
    // points asked for, and - counting two thousand times less - how far the block is from 0, 0.
    // (Points may have a function in common, and a pack's may be a hundred thousand: each function is asked once a place - as
    // long as for none of them it matters what was asked before.)
    const std::span<const u16> counts =
        std::span(wg::kSpawnPoints.begin(), wg::kSpawnPoints.end()).subspan(preset.spawn.first, preset.spawn.points);
    const std::span<const wg::SpawnParameter> parameters =
        std::span(wg::kSpawnParameters.begin(), wg::kSpawnParameters.end())
            .subspan(preset.spawn.parameter, std::accumulate(counts.begin(), counts.end(), usize{0}));
    const std::vector<u16> functions = asked_to_begin(parameters, sampler.noises().bounds());
    std::vector<u32> which;                        // of each parameter: its function's place among those
    for (usize i = 0; i < parameters.size(); ++i)  // (all of them as they stand there, or each once, in order)
        which.push_back(static_cast<u32>(i < functions.size() && functions[i] == parameters[i].node
                                             ? i
                                             : std::ranges::lower_bound(functions, parameters[i].node) - functions.begin()));
    std::vector<i64> values(functions.size());
    const auto fitness = [&](i32 block_x, i32 block_z) {
        const i32 qx = (block_x >> 2) << 2, qz = (block_z >> 2) << 2;
        for (usize i = 0; i < functions.size(); ++i) values[i] = quantize_coord(sampler.value(functions[i], qx, 0, qz));
        i64 least = std::numeric_limits<i64>::max();
        const wg::SpawnParameter* p = parameters.data();
        const u32* its = which.data();
        for (const u32 count : counts) {
            i64 of_point = 0;
            for (u32 i = count; i != 0; --i, ++p) {
                // Climate.Parameter.distance
                const i64 value = values[*its++];
                const i64 above = java_sub(value, p->max), below = java_sub(p->min, value);
                const i64 d = above > 0 ? above : std::max<i64>(below, 0);
                of_point = java_add(of_point, java_mul(d, d));
            }
            least = std::min(least, of_point);
        }
        const i64 from_origin = static_cast<i64>(block_x) * block_x + static_cast<i64>(block_z) * block_z;
        return java_add(java_mul(least, i64{2048} * 2048), from_origin);
    };
    i32 best_x = 0, best_z = 0;
    i64 best = fitness(0, 0);
    // radialSearch: rings around the best so far, wide ones first.
    const auto search = [&](float max_radius, float increment) {
        float angle = 0.0f, radius = increment;
        const i32 origin_x = best_x, origin_z = best_z;
        while (radius <= max_radius) {
            // (Math.sin and Math.cos: the angles are the same for every world, and the JVM was asked about each.)
            const i32 at_x = origin_x + static_cast<i32>(jmath::sin(static_cast<double>(angle)) * static_cast<double>(radius));
            const i32 at_z = origin_z + static_cast<i32>(jmath::cos(static_cast<double>(angle)) * static_cast<double>(radius));
            const i64 f = fitness(at_x, at_z);
            if (f < best) {
                best = f;
                best_x = at_x;
                best_z = at_z;
            }
            angle += increment / radius;
            if (static_cast<double>(angle) > 6.283185307179586) {
                angle = 0.0f;
                radius += increment;
            }
        }
    };
    search(2048.0f, 512.0f);
    search(512.0f, 32.0f);
    x = best_x;
    z = best_z;
}

void fill_biomes(Sampler& sampler, const Generation& of, i32 chunk_x, i32 chunk_z, i32 min_y, u32 sections, u16* out,
                 u8* tied_cells) {
    const wg::Preset& preset = of.preset;
    if (preset.biome_source != wg::BiomeSource::kMultiNoise) {
        // (BiomeSource.createResolverForChunk: the resolver every cell asks by itself.)
        for (u32 s = 0; s < sections; ++s)
            for (i32 x = 0; x < 4; ++x)
                for (i32 y = 0; y < 4; ++y)
                    for (i32 z = 0; z < 4; ++z) {
                        const u32 cell = s * 64 + static_cast<u32>(y << 4 | z << 2 | x);
                        out[cell] = place_biome(sampler, preset, chunk_x * 4 + x, (min_y >> 2) + static_cast<i32>(s) * 4 + y,
                                                chunk_z * 4 + z);
                        if (tied_cells) tied_cells[cell] = 0;
                    }
        return;
    }
    const Volume v{4, static_cast<i32>(sections) * 4, 4, chunk_x * 16, min_y, chunk_z * 16, 4, 4, 4};
    Scratch& scratch = sampler.scratch();
    const Scratch::Mark mark = scratch.mark();
    const ColumnsClimate climate(sampler, preset, v);
    const ClimateIndex& index = of.climate();
    bool by_column = climate.flat && climate.measures && index.of_columns();
    ClimateIndex::Near near[16];
    for (u32 column = 0; column < 16 && by_column; ++column) by_column = index.near(climate.target(column, 0), near[column]);
    // ChunkAccess.fillBiomesFromNoise, LevelChunkSection.fillBiomesFromNoise: every cell asks the
    // tree, beginning where the cell before it ended.
    i32 last = kNoLeaf;
    for (u32 s = 0; s < sections; ++s) {
        for (i32 x = 0; x < 4; ++x) {
            for (i32 y = 0; y < 4; ++y) {
                for (i32 z = 0; z < 4; ++z) {
                    const u32 column = static_cast<u32>(x + z * 4), cell = s * 64 + static_cast<u32>(y << 4 | z << 2 | x);
                    const ClimateTarget t = climate.target(column, static_cast<i32>(s) * 4 + y);
                    bool is_tied = false;
                    if (by_column) {
                        last = index.pick(near[column], t.v[4], last, &is_tied);
                    } else {
                        last = climate_search(of, t, last);
                        is_tied = tied(preset.climate_root, t, last, distance(wg::kClimate[last], t));
                    }
                    out[cell] = climate_biome(last);
                    if (tied_cells) tied_cells[cell] = is_tied;
                }
            }
        }
    }
    scratch.release(mark);
}

}  // namespace worldgen

namespace world {

u32 block_of_cell(i64 zoom_seed, i32 qx, i32 qy, i32 qz) {
    // (A cell is moved about its third block each way: from there outwards.)
    static constexpr auto kOrder = [] {
        std::array<u8, 64> out{};
        u32 n = 0;
        for (i32 d2 = 0; n < 64; ++d2)
            for (i32 i = 0; i < 64; ++i) {
                const i32 x = (i & 3) - 2, z = (i >> 2 & 3) - 2, y = (i >> 4) - 2;
                if (x * x + y * y + z * z == d2) out[n++] = static_cast<u8>(i);
            }
        return out;
    }();
    for (const u8 i : kOrder) {
        const worldgen::QuartCell is = worldgen::zoom_cell(zoom_seed, qx * 4 + (i & 3), qy * 4 + (i >> 4), qz * 4 + (i >> 2 & 3));
        if (is.x == qx && is.y == qy && is.z == qz) return i;
    }
    return kOrder[0];
}

void blocks_of_cells(const u16* cells, i32 min_y, i64 zoom_seed, const CellsAround* kept, worldgen::BiomeGrid* around, i32 beyond,
                     Chunk& c, ChunkArena& arena) {
    using worldgen::BiomeGrid;
    constexpr i32 kW = BiomeGrid::kWidth;
    static_assert(kW == CellsAround::kWidth);
    std::unique_ptr<BiomeGrid> held;
    if (!around) held = std::make_unique_for_overwrite<BiomeGrid>();
    BiomeGrid& grid = around ? *around : *held;
    grid.qx0 = c.x * 4 - 1, grid.qy0 = min_y >> 2, grid.qz0 = c.z * 4 - 1;
    grid.height = c.sections_count * 4;
    for (i32 x = 0; x < kW; ++x)
        for (i32 z = 0; z < kW; ++z) {
            const i32 qx = std::clamp(x - 1, 0, 3), qz = std::clamp(z - 1, 0, 3);
            const bool own = qx == x - 1 && qz == z - 1;
            u16* const column = &grid.cells[(x * kW + z) * grid.height];
            if (!own && kept && (kept->known >> (x * kW + z) & 1))
                std::memcpy(column, &kept->cells[usize(x * kW + z) * grid.height], 2 * usize(grid.height));
            else if (!own && around)
                continue;
            else if (!own && beyond >= 0)
                std::fill_n(column, grid.height, static_cast<u16>(beyond));
            else
                for (i32 y = 0; y < grid.height; ++y) column[y] = cells[y * 16 + qz * 4 + qx];
        }
    worldgen::upscale_biomes(grid, zoom_seed, c.sections_count, arena, &c.biome_of(0), c.biomes);
}

}  // namespace world
