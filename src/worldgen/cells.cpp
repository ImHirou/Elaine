// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/cells.hpp"
#include "worldgen/upscale.hpp"

#include <immintrin.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>

namespace worldgen {

namespace wg = proto::gen::worldgen;
using wg::Node;
using wg::Op;

namespace {

ALWAYS_INLINE __m256 load(const float* p) { return _mm256_loadu_ps(p); }
ALWAYS_INLINE void store(float* p, __m256 v) { _mm256_storeu_ps(p, v); }
ALWAYS_INLINE __m256 all(float v) { return _mm256_set1_ps(v); }
ALWAYS_INLINE __m256 absolute(__m256 v) { return _mm256_andnot_ps(_mm256_set1_ps(-0.0f), v); }
ALWAYS_INLINE __m256 negated(__m256 v) { return _mm256_xor_ps(_mm256_set1_ps(-0.0f), v); }

// What sampleVolume does to a number for the functions of one other, eight at a time. (Mth.clamp's `value < min ? min :
// Math.min(value, max)`, and `if (other < value) value = other`: a minimum of two numbers whose order is that of _mm256_min_ps.)
ALWAYS_INLINE __m256 clamped(__m256 v, __m256 min, __m256 max) { return _mm256_min_ps(max, _mm256_max_ps(min, v)); }
ALWAYS_INLINE __m256 unary(const Op op, __m256 v, float f0, float f1) {
    switch (op) {
        case Op::kConstAdd: return _mm256_add_ps(v, all(f0));
        case Op::kConstMul: return _mm256_mul_ps(v, all(f0));
        case Op::kConstMin: return _mm256_min_ps(all(f0), v);
        case Op::kConstMax: return _mm256_max_ps(all(f0), v);
        case Op::kConstSub: return _mm256_sub_ps(all(f0), v);
        case Op::kConstDiv: return _mm256_div_ps(all(f0), v);
        case Op::kAbs: return absolute(v);
        case Op::kNegate: return negated(v);
        case Op::kSquare: return _mm256_mul_ps(v, v);
        case Op::kCube: return _mm256_mul_ps(_mm256_mul_ps(v, v), v);
        case Op::kLeakyRelu:
            return _mm256_blendv_ps(_mm256_mul_ps(v, all(f0)), v, _mm256_cmp_ps(v, _mm256_setzero_ps(), _CMP_GT_OQ));
        case Op::kClamp: return clamped(v, all(f0), all(f1));
        case Op::kSqueeze: {
            const __m256 c = clamped(v, all(-1.0f), all(1.0f));
            const __m256 cube = _mm256_mul_ps(_mm256_mul_ps(c, c), c);
            return _mm256_sub_ps(_mm256_div_ps(c, all(2.0f)), _mm256_div_ps(cube, all(24.0f)));
        }
        default: return v;
    }
}
// Those of them.
constexpr bool is_quick(Op op) {
    switch (op) {
        case Op::kConstAdd:
        case Op::kConstMul:
        case Op::kConstMin:
        case Op::kConstMax:
        case Op::kConstSub:
        case Op::kConstDiv:
        case Op::kAbs:
        case Op::kNegate:
        case Op::kSquare:
        case Op::kCube:
        case Op::kLeakyRelu:
        case Op::kClamp:
        case Op::kSqueeze: return true;
        default: return false;
    }
}
// ...and those there is no such way for: what `apply` does to one number after the other.
constexpr bool is_other(Op op) {
    switch (op) {
        case Op::kSqrt:
        case Op::kReciprocal:
        case Op::kLog:
        case Op::kSign:
        case Op::kRound:
        case Op::kPowConstBase:
        case Op::kPowConstExponent: return true;
        default: return false;
    }
}

// What a number can be, eight at a time: the least and the most.
struct Span {
    __m256 least, most;
};
// A number further from nothing than this is not worked with here: a product of two such has no end.
constexpr float kFar = 1e30f, kWild = 1e29f, kTiny = 1e-30f;
constexpr float kEndless = std::numeric_limits<float>::infinity();
ALWAYS_INLINE Span anything() { return {all(-kFar), all(kFar)}; }
// (A bound without an end would make the next product no number, where it is nought times that.)
ALWAYS_INLINE Span not_endless(const Span& a) { return {_mm256_max_ps(a.least, all(-kFar)), _mm256_min_ps(a.most, all(kFar))}; }
ALWAYS_INLINE Span either(const Span& a, const Span& b) {
    return {_mm256_min_ps(a.least, b.least), _mm256_max_ps(a.most, b.most)};
}
ALWAYS_INLINE Span chosen(const Span& no, const Span& yes, __m256 mask) {
    return {_mm256_blendv_ps(no.least, yes.least, mask), _mm256_blendv_ps(no.most, yes.most, mask)};
}
ALWAYS_INLINE Span product(const Span& a, const Span& b) {
    const __m256 p = _mm256_mul_ps(a.least, b.least), q = _mm256_mul_ps(a.least, b.most);
    const __m256 r = _mm256_mul_ps(a.most, b.least), s = _mm256_mul_ps(a.most, b.most);
    return not_endless(
        {_mm256_min_ps(_mm256_min_ps(p, q), _mm256_min_ps(r, s)), _mm256_max_ps(_mm256_max_ps(p, q), _mm256_max_ps(r, s))});
}
// (For what is several operations on the way, each of which rounds: by a part of the number - or, next to nothing, by the least
// there is, of which no part is less. What is one number throughout stays that, if it is nought: there is nothing between it and
// itself.)
ALWAYS_INLINE Span with_room(const Span& a) {
    const __m256 part = _mm256_mul_ps(_mm256_add_ps(absolute(a.least), absolute(a.most)), all(1e-5f));
    const __m256 room = _mm256_add_ps(part, _mm256_and_ps(_mm256_cmp_ps(a.least, a.most, _CMP_NEQ_UQ), all(1e-43f)));
    return {_mm256_sub_ps(a.least, room), _mm256_add_ps(a.most, room)};
}
// Whether it lies in [from, to) for certain, or may.
ALWAYS_INLINE __m256 surely_within(const Span& a, __m256 from, __m256 to) {
    return _mm256_and_ps(_mm256_cmp_ps(a.least, from, _CMP_GE_OQ), _mm256_cmp_ps(a.most, to, _CMP_LT_OQ));
}
ALWAYS_INLINE __m256 maybe_within(const Span& a, __m256 from, __m256 to) {
    return _mm256_and_ps(_mm256_cmp_ps(a.most, from, _CMP_GE_OQ), _mm256_cmp_ps(a.least, to, _CMP_LT_OQ));
}
ALWAYS_INLINE __m256 is_only(const Span& a, float v) {
    return _mm256_and_ps(_mm256_cmp_ps(a.least, all(v), _CMP_EQ_OQ), _mm256_cmp_ps(a.most, all(v), _CMP_EQ_OQ));
}

// What a function can come to, from what those it is made of can. Rounding keeps the order of what it rounds, so where an
// operation on numbers in their bounds is one that keeps their order (or turns it about), the operation on the bounds bounds
// it, exactly; what is several operations in one gets a little room.
constexpr bool has_span(Op op) { return is_quick(op) && op != Op::kConstDiv; }
ALWAYS_INLINE Span span_of(const Op op, const Span& a, float f0, float f1) {
    switch (op) {
        case Op::kConstAdd: return {_mm256_add_ps(a.least, all(f0)), _mm256_add_ps(a.most, all(f0))};
        case Op::kConstSub: return {_mm256_sub_ps(all(f0), a.most), _mm256_sub_ps(all(f0), a.least)};
        case Op::kConstMul: return product(a, {all(f0), all(f0)});
        case Op::kNegate: return {negated(a.most), negated(a.least)};
        case Op::kAbs:
            return {_mm256_max_ps(_mm256_setzero_ps(), _mm256_max_ps(a.least, negated(a.most))),
                    _mm256_max_ps(a.most, negated(a.least))};
        case Op::kSquare: {
            const __m256 least = _mm256_max_ps(_mm256_setzero_ps(), _mm256_max_ps(a.least, negated(a.most)));
            const __m256 most = _mm256_max_ps(a.most, negated(a.least));
            return not_endless({_mm256_mul_ps(least, least), _mm256_mul_ps(most, most)});
        }
        case Op::kConstMin:
        case Op::kConstMax:
        case Op::kClamp:
        case Op::kLeakyRelu:  // (`f0` is a half or a quarter: it keeps the order)
            return {unary(op, a.least, f0, f1), unary(op, a.most, f0, f1)};
        case Op::kCube: return not_endless({unary(op, a.least, f0, f1), unary(op, a.most, f0, f1)});
        case Op::kSqueeze:
            return {_mm256_sub_ps(unary(op, a.least, f0, f1), all(1e-6f)), _mm256_add_ps(unary(op, a.most, f0, f1), all(1e-6f))};
        default: return anything();
    }
}
// ...of two others, or three.
constexpr bool has_span_of_more(Op op) {
    switch (op) {
        case Op::kAdd:
        case Op::kSub:
        case Op::kMul:
        case Op::kMin:
        case Op::kMax:
        case Op::kRangeChoice:
        case Op::kLerp:
        case Op::kLerpConstFirst:
        case Op::kLerpConstSecond: return true;
        default: return false;
    }
}
ALWAYS_INLINE Span span_of(const Op op, float f0, float f1, const Span& a, const Span& b, const Span& c) {
    switch (op) {
        case Op::kAdd: return {_mm256_add_ps(a.least, b.least), _mm256_add_ps(a.most, b.most)};
        case Op::kSub: return {_mm256_sub_ps(a.least, b.most), _mm256_sub_ps(a.most, b.least)};
        case Op::kMul: return product(a, b);
        case Op::kMin: return {_mm256_min_ps(a.least, b.least), _mm256_min_ps(a.most, b.most)};
        case Op::kMax: return {_mm256_max_ps(a.least, b.least), _mm256_max_ps(a.most, b.most)};
        case Op::kRangeChoice: {
            const __m256 from = all(f0), to = all(f1);
            const Span open = either(b, c), one = chosen(open, b, surely_within(a, from, to));
            const __m256 never = _mm256_cmp_ps(maybe_within(a, from, to), _mm256_setzero_ps(), _CMP_EQ_OQ);
            return chosen(one, c, never);
        }
        case Op::kLerp:
        case Op::kLerpConstFirst:
        case Op::kLerpConstSecond: {
            // `a` is how far from the one to the other: between them, where it is between nothing and one - and the one or the
            // other, where it is known to be that: most of what the terrain slides out by at the top of the world and at the
            // bottom -; else as far beyond as it says.
            const Span f{all(f0), all(f0)};
            const Span first = op == Op::kLerpConstFirst ? f : b;
            const Span second = op == Op::kLerp ? c : op == Op::kLerpConstFirst ? b : f;
            const Span way = product(a, {_mm256_sub_ps(second.least, first.most), _mm256_sub_ps(second.most, first.least)});
            const Span beyond{_mm256_add_ps(first.least, way.least), _mm256_add_ps(first.most, way.most)};
            // (At one it is the other as it stands: `beyond` has lost the last places of the smaller of the two.)
            const __m256 between = _mm256_and_ps(_mm256_cmp_ps(a.least, _mm256_setzero_ps(), _CMP_GE_OQ),
                                                 _mm256_cmp_ps(a.most, all(1.0f), _CMP_LE_OQ));
            const __m256 at_one =
                _mm256_and_ps(_mm256_cmp_ps(a.least, all(1.0f), _CMP_LE_OQ), _mm256_cmp_ps(a.most, all(1.0f), _CMP_GE_OQ));
            const Span some = with_room(chosen(chosen(beyond, either(beyond, second), at_one), either(first, second), between));
            return chosen(chosen(some, first, is_only(a, 0.0f)), second, is_only(a, 1.0f));
        }
        default: return anything();
    }
}
// ...and of whatever else there is, one after the other. What may be no number then, or have no end, may be anything.
Span span_by_one(const Node& n, const Span& a, const Span& b) {
    alignas(32) float a0[8], a1[8], b0[8], b1[8], least[8], most[8];
    _mm256_store_ps(a0, a.least), _mm256_store_ps(a1, a.most), _mm256_store_ps(b0, b.least), _mm256_store_ps(b1, b.most);
    for (u32 i = 0; i < 8; ++i) {
        const Bound its = bound_of(n, {a0[i], a1[i], false}, {b0[i], b1[i], false}, {});
        const bool wild = its.nan || !(its.least >= -kWild && its.most <= kWild);
        least[i] = wild ? -kEndless : its.least, most[i] = wild ? kEndless : its.most;
    }
    return {_mm256_load_ps(least), _mm256_load_ps(most)};
}
// `loop(f)` with the operation chosen once, outside of the loop.
template <class F>
ALWAYS_INLINE void with_unary(Op op, float f0, float f1, F&& loop) {
    switch (op) {
#define UNARY(name) \
    case Op::name: loop([=](__m256 v) { return unary(Op::name, v, f0, f1); }); break
        UNARY(kConstAdd);
        UNARY(kConstMul);
        UNARY(kConstMin);
        UNARY(kConstMax);
        UNARY(kConstSub);
        UNARY(kConstDiv);
        UNARY(kAbs);
        UNARY(kNegate);
        UNARY(kSquare);
        UNARY(kCube);
        UNARY(kLeakyRelu);
        UNARY(kClamp);
        UNARY(kSqueeze);
#undef UNARY
        default: DCHECK(false);
    }
}

// ...and what that comes to.
template <class F>
ALWAYS_INLINE void with_span(Op op, float f0, float f1, F&& loop) {
    switch (op) {
#define SPAN(name) \
    case Op::name: loop([=](const Span& a) { return span_of(Op::name, a, f0, f1); }); break
        SPAN(kConstAdd);
        SPAN(kConstMul);
        SPAN(kConstMin);
        SPAN(kConstMax);
        SPAN(kConstSub);
        SPAN(kAbs);
        SPAN(kNegate);
        SPAN(kSquare);
        SPAN(kCube);
        SPAN(kLeakyRelu);
        SPAN(kClamp);
        SPAN(kSqueeze);
#undef SPAN
        default: DCHECK(false);
    }
}

// ...and of those of more.
template <class F>
ALWAYS_INLINE void with_span_of_more(Op op, float f0, float f1, F&& loop) {
    switch (op) {
#define SPAN(name) \
    case Op::name: loop([=](const Span& a, const Span& b, const Span& c) { return span_of(Op::name, f0, f1, a, b, c); }); break
        SPAN(kAdd);
        SPAN(kSub);
        SPAN(kMul);
        SPAN(kMin);
        SPAN(kMax);
        SPAN(kRangeChoice);
        SPAN(kLerp);
        SPAN(kLerpConstFirst);
        SPAN(kLerpConstSecond);
#undef SPAN
        default: DCHECK(false);
    }
}
// Which of a column's vectors of eight a mask has something in: a bit a vector.
ALWAYS_INLINE u32 vectors_of(u64 mask) {
    mask |= mask >> 4;
    mask |= mask >> 2;
    mask |= mask >> 1;
    return static_cast<u32>(((mask & 0x0101010101010101ull) * 0x0102040810204080ull) >> 56);
}
// ...and those vectors whole.
ALWAYS_INLINE u64 whole_vectors(u64 mask) {
    mask |= mask >> 4;
    mask |= mask >> 2;
    mask |= mask >> 1;
    return (mask & 0x0101010101010101ull) * 0xFF;
}
constexpr u64 low_bits(i32 count) { return count >= 64 ? ~u64{0} : (u64{1} << count) - 1; }

// Whether a function is upscaled the way that is gone here: along straight lines, in cells as deep as they are wide.
bool by_lines(const Node& n) {
    const auto line = [&](u32 axis) { return upscale_of(n.list, axis) == Upscale::kLinear; };
    return n.i0 == n.i2 && line(0) && line(1) && line(2);
}
// Whether a function says the same at every height, by its own operation; and whether it says the same wherever its height is.
bool is_flat(const Node& n) {
    const bool gradient = n.op == Op::kGradient || n.op == Op::kGradientRepeat || n.op == Op::kGradientMirror;
    return n.op == Op::kSliceY || n.op == Op::kEndIslands || n.op == Op::kShiftB || (gradient && n.axis != 1);
}
bool is_height(const Node& n) {
    const bool gradient = n.op == Op::kGradient || n.op == Op::kGradientRepeat || n.op == Op::kGradientMirror;
    return n.op == Op::kSliceXz || (gradient && n.axis == 1);
}
// How many layers of noise a function asks for itself.
u32 layers_of(const Node& n) {
    if (n.op != Op::kNoise && n.op != Op::kShiftB && n.op != Op::kShiftedXzNoise && n.op != Op::kShiftedXyzNoise) return 0;
    return n.noise >= wg::kBlendedNoise ? wg::kBlendedMinLimit + wg::kBlendedMaxLimit + wg::kBlendedMain
                                        : u32{wg::kNoises[n.noise].layers};
}

}  // namespace

// ---------------------------------------------------------------------------- plans

bool CellPlans::at_corners(Op op) {
    if (is_quick(op) || is_other(op)) return true;
    switch (op) {
        case Op::kConstant:
        case Op::kNoise:
        case Op::kGradient:
        case Op::kGradientRepeat:
        case Op::kGradientMirror:
        case Op::kSliceY:
        case Op::kSliceXz:
        case Op::kEndIslands:
        case Op::kShiftB:
        case Op::kBlendDensity:
        case Op::kContextBound:
        case Op::kCache:
        case Op::kAdd:
        case Op::kSub:
        case Op::kMul:
        case Op::kDiv:
        case Op::kMin:
        case Op::kMax:
        case Op::kPow:
        case Op::kRoundTo:
        case Op::kRangeChoice:
        case Op::kRangeChoiceConst:
        case Op::kIntervalSelect:
        case Op::kLerp:
        case Op::kLerpConstFirst:
        case Op::kLerpConstSecond: return true;
        default: return false;
    }
}

CellPlans::CellPlans(const wg::Preset& preset, const Noises& noises)
    : noises_(noises), min_y_(preset.min_y), height_(preset.height) {
    if (height_ <= 0) {
        why = "there is no noise in its dimension";
        return;
    }
    const Bounds& bounds = noises.bounds();
    const Program program = Program::in_place();
    const u32 nodes = std::size(wg::kNodes);
    least_.resize(nodes), most_.resize(nodes);
    tame_.resize(nodes), noisy_.resize(nodes), bent_.resize(nodes);
    step_of_.assign(nodes, kNone), flat_of_.assign(nodes, kNone);
    height_of_[0].assign(nodes, 0), height_of_[1].assign(nodes, 0), floors_.resize(nodes), walk_.resize(nodes),
        layers_.resize(nodes);
    for (u32 i = 0; i < nodes; ++i) {
        const Node& n = wg::kNodes[i];
        const Bound& its = bounds[i];
        // (Nor is a number next to nothing worked with, whose last place is no small part of it.)
        const float size = std::max(std::fabs(its.least), std::fabs(its.most));
        const bool wild = its.nan || !(size <= kWild) || (size < kTiny && size != 0.0f);
        least_[i] = wild ? -kEndless : its.least, most_[i] = wild ? kEndless : its.most;
        // (A node stands behind those it reads.)
        const bool own =
            n.op == Op::kMin || n.op == Op::kMax || std::fabs(n.f0) < kWild;  // (of those two it is a figure of vanilla's)
        bool tame = own, noisy = n.op == Op::kNoise || !at_corners(n.op), bent = false;
        // (An upscale is what its cells make of it wherever it is sampled from - but of one layer alone, Bounds::layered: at the
        // corners of others it is sampled from a floor of its own on, and more than one layer of it.)
        i64 floors = n.op == Op::kUpscale && bounds.layered(i) ? n.i1 : 1;
        u64 walk = 1, noises_in = layers_of(n);
        each_part(program, i, [&](u32 part) {
            if (part >= i) return;
            walk += walk_[part], noises_in += layers_[part];
            tame &= least_[part] != -kEndless;
            noisy |= noisy_[part];
            bent |= bent_[part];
            floors = std::min(std::lcm(floors, i64{floors_[part]}), i64{1} << 20);
        });
        tame_[i] = tame, noisy_[i] = noisy && !is_flat(n) && !is_height(n);
        bent_[i] = bent || (n.op == Op::kContextBound && n.i0 == wg::kContextBeardifier);
        floors_[i] = static_cast<i32>(floors);
        walk_[i] = is_flat(n) || is_height(n) ? 1 : static_cast<u32>(std::min(walk, u64{1} << 30));
        layers_[i] = static_cast<u32>(std::min(noises_in, u64{1} << 30));
    }

    // The cells: as small as the smallest of the interpolated functions', of those that a cell here can be of. A larger one's
    // hold some of these each. (Any other is sampled block by block.)
    std::vector<bool> seen(nodes);
    find_cells(preset.final_density, seen);
    for (u32 i = 0; i < preset.veins; ++i) {
        find_cells(wg::kOreVeins[preset.first_vein + i].density, seen);
        find_cells(wg::kOreVeins[preset.first_vein + i].richness, seen);
    }
    if (cell_xz == 0) cell_xz = 4, cell_y = 8;
    cell_xz_inv = 1.0f / static_cast<float>(cell_xz), cell_y_inv = 1.0f / static_cast<float>(cell_y);
    DCHECK(height_ % 16 == 0 && 16 % cell_y == 0);  // (NoiseSettings.guardY)
    cells = height_ / cell_y;

    density = step_of(preset.final_density);
    for (u32 i = 0; i < preset.veins && why.empty(); ++i) {
        const wg::OreVein& v = wg::kOreVeins[preset.first_vein + i];
        const u16 of = step_of(v.density), rich = step_of(v.richness);
        veins.push_back({of, rich});
    }
    heights.resize(heights.size() + 8);  // (a vector is read at a time)
    whole = why.empty();
}

// Which cells the interpolated functions of a function have, as far as no other cells lie over them.
void CellPlans::find_cells(u32 node, std::vector<bool>& seen) {
    if (seen[node]) return;
    seen[node] = true;
    const Node& n = wg::kNodes[node];
    if (n.op == Op::kUpscale) {
        if (!by_lines(n) || (n.i0 != 4 && n.i0 != 8) || (n.i1 != 4 && n.i1 != 8) || least_[node] == most_[node]) return;
        cell_xz = cell_xz == 0 ? n.i0 : std::min(cell_xz, n.i0), cell_y = cell_y == 0 ? n.i1 : std::min(cell_y, n.i1);
    } else if (!is_flat(n) && !is_height(n)) {
        each_part(Program::in_place(), node, [&](u32 part) { find_cells(part, seen); });
    }
}

// Whether what is sampled from the floor of a piece of a column up is what it is from the bottom of the noise.
bool CellPlans::rests_on_floors(i32 floors) const {
    for (i32 slab = 1; slab < slabs(); ++slab)
        if (floor_mod(min_y_ + slab * kSlab * cell_y, floors) != 0) return false;
    return true;
}

// How many cells a function takes by themselves in the time that a whole piece of a chunk's cells takes: with a few layers of
// noise hardly more than a dozen, for most of a cell is then what a question costs, and with two hundred of them half of all
// there are.
u32 CellPlans::enough_of(u32 node) const {
    // (Nanoseconds, about: of a question, of a layer of noise at a place, and of a block that is mixed from the corners around
    // it.)
    constexpr double kAsked = 1500, kLayer = 2.5, kMixed = 0.7;
    const Node& n = wg::kNodes[node];
    const auto takes = [&](i32 wide, i32 high) {
        const auto corners = [](i32 blocks, i32 cell) { return static_cast<double>((blocks + cell - 1) / cell + 1); };
        const double blocks = static_cast<double>(wide) * wide * high, noise = kLayer * layers_[node] + 1;
        if (n.op != Op::kUpscale) return kAsked + blocks * noise;
        return kAsked + corners(wide, n.i0) * corners(wide, n.i2) * corners(high, n.i1) * noise + blocks * kMixed;
    };
    return static_cast<u32>(takes(16, std::min(cells, kSlab) * cell_y) / takes(cell_xz, cell_y)) + 1;
}

// The values of a function of the height: `count` of them, so many blocks apart. Where they stand in `heights`.
u32 CellPlans::height_table(u32 node, i32 count, i32 apart) {
    const u32 first = static_cast<u32>(heights.size());
    heights.resize(heights.size() + static_cast<usize>(count));
    Sampler sampler(noises_);
    sampler.volume(node, &heights[first], Volume{1, count, 1, 0, min_y_, 0, 1, apart, 1});
    return first;
}

u16 CellPlans::leaf(CellStep::Leaf kind, u32 node, u32 which) {
    CellStep s;
    s.op = wg::kNodes[node].op;
    s.leaf = kind;
    s.node = static_cast<u16>(node);
    s.which = which;
    s.f0 = wg::kNodes[node].f0;
    s.least = least_[node], s.most = most_[node];
    s.by_make = s.least == -kEndless;
    steps.push_back(s);
    return step_of_[node] = static_cast<u16>(steps.size() - 1);
}

u16 CellPlans::step_of(u32 node) {
    if (step_of_[node] != kNone || !why.empty()) return step_of_[node];
    using Leaf = CellStep::Leaf;
    const Node& n = wg::kNodes[node];
    if (steps.size() >= kMostSteps) return why = "its density has too many steps", kNone;
    if (n.op == Op::kCache || n.op == Op::kBlendDensity) return step_of_[node] = step_of(n.a);
    if (n.op == Op::kContextBound)
        return n.i0 == wg::kContextBeardifier ? leaf(Leaf::kBeard, node, 0) : (step_of_[node] = step_of(n.a));
    // (What can be one number alone is that number, however many functions it is made of: packs carry noughts along that an older
    // version of the game had a use for, interpolated between cells.)
    if (least_[node] == most_[node]) {
        const u16 at = leaf(Leaf::kConstant, node, 0);
        steps[at].f0 = least_[node];
        return at;
    }
    if (n.op == Op::kConstant) return leaf(Leaf::kConstant, node, 0);
    if (is_flat(n)) {
        layers.push_back(static_cast<u16>(node));
        return leaf(Leaf::kFlat, node, static_cast<u32>(layers.size() - 1));
    }
    if (is_height(n) && !bent_[node]) {
        const u32 table = height_table(node, height_, 1);
        for (const bool most : {false, true})
            for (i32 cell = 0; cell < cells; ++cell) {
                const auto from = heights.begin() + table + cell * cell_y;
                heights.push_back(most ? *std::max_element(from, from + cell_y) : *std::min_element(from, from + cell_y));
            }
        return leaf(Leaf::kHeight, node, table);
    }
    if (n.op == Op::kUpscale && by_lines(n) && (n.i0 == cell_xz || n.i0 == 2 * cell_xz) &&
        (n.i1 == cell_y || n.i1 == 2 * cell_y) && n.i0 <= 8 && n.i1 <= 8) {
        const Size size{static_cast<u8>(n.i0 / cell_xz), static_cast<u8>(n.i1 / cell_y)};
        std::vector<bool> seen(std::size(wg::kNodes));
        find_flats(n.a, seen, size.high);
        sizes.push_back(size);
        if (bent_[node]) bent_inputs.push_back(static_cast<u16>(input.size()));
        input.push_back(static_cast<u16>(node));
        looks_.push_back(64 + 4 * static_cast<u32>(std::count(seen.begin(), seen.end(), true)));
        return leaf(Leaf::kInput, node, static_cast<u32>(input.size() - 1));
    }
    // (A slice through what structures add is of the height alone, and of the chunk.)
    if (!at_corners(n.op) || n.op == Op::kNoise || is_height(n)) {
        if (!rests_on_floors(floors_[node])) return why = "its cells lie across one another", kNone;
        sampled.push_back({static_cast<u16>(node), floors_[node], enough_of(node)});
        return leaf(Leaf::kSampled, node, static_cast<u32>(sampled.size() - 1));
    }
    CellStep s;
    s.op = n.op;
    s.node = static_cast<u16>(node);
    s.by_make = !tame_[node];
    s.f0 = n.f0, s.f1 = n.f1, s.f2 = n.f2, s.f3 = n.f3;
    s.least = least_[node], s.most = most_[node];
    s.a = step_of(n.a);
    if (n.op == Op::kIntervalSelect) {
        std::vector<u16> its;
        for (u32 k = 0; k < n.count; ++k) its.push_back(step_of(wg::kSelect[n.list + k]));
        s.c = static_cast<u16>(choices.size());
        s.count = static_cast<u8>(its.size());
        if (its.size() > 255 || choices.size() + its.size() > kNone) return why = "its density has too many steps", kNone;
        choices.insert(choices.end(), its.begin(), its.end());
    } else if (!is_quick(n.op) && !is_other(n.op) && n.op != Op::kRangeChoiceConst) {
        s.b = step_of(n.b);
        if (n.op == Op::kRangeChoice || n.op == Op::kLerp) s.c = step_of(n.c);
    }
    if (!why.empty()) return kNone;
    steps.push_back(s);
    return step_of_[node] = static_cast<u16>(steps.size() - 1);
}

// What an interpolated function reads that does not depend on the height, or on nothing else; and whether what there is no way
// for at corners can be sampled there.
void CellPlans::find_flats(u32 node, std::vector<bool>& seen, u32 high) {
    if (seen[node]) return;
    seen[node] = true;
    const Node& n = wg::kNodes[node];
    if (bent_[node] && (is_flat(n) || is_height(n))) return void(why = "a structure bends what a square of chunks shares");
    if (is_flat(n)) {
        if (flat_of_[node] == kNone) flat_of_[node] = static_cast<u16>(flat.size()), flat.push_back(static_cast<u16>(node));
        return;
    }
    if (is_height(n)) {
        // (By corners, one more than there are cells. As it is asked for piece by piece: with room for a vector behind it.)
        if (u32& at = height_of_[high - 1][node]; at == 0) {
            const i32 y = static_cast<i32>(high) * cell_y;
            at = height_table(node, height_ / y + 1, y) + 1, heights.resize(heights.size() + 8);
        }
        return;
    }
    if (!at_corners(n.op)) {
        if (!rests_on_floors(floors_[node])) why = "its cells lie across one another";
        return;
    }
    each_part(Program::in_place(), node, [&](u32 part) { find_flats(part, seen, high); });
}

// ---------------------------------------------------------------------------- corners

// The columns of corners an input is worked out for at once: a chunk's.
struct CornerGrid::Batch {
    i32 columns;
    const u32* places;  // of each, its place in the square (for what does not depend on the height)
    Columns at;
    u32 high;  // the input's cells, in the plan's
};

void CornerGrid::begin(const CellPlans& plans, Sampler& sampler, i32 floor, i32 min_y, i32 cells, i32 chunk_x, i32 chunk_z,
                       i32 chunks) {
    DCHECK(plans.whole && chunks >= 1 && chunks <= kMostChunks && cells > 0 && cells < Columns::kHeights);
    plans_ = &plans;
    sampler_ = &sampler;
    min_y_ = min_y;
    from_ = (min_y - floor) / plans.cell_y;
    chunk_x_ = chunk_x;
    chunk_z_ = chunk_z;
    bent_ = false;
    around_ = 16 / plans.cell_xz + 1;
    side_ = chunks * (around_ - 1) + 1;
    corners_ = cells + 1;
    stride_ = static_cast<u32>(corners_ + 7) & ~7u;
    const usize columns = static_cast<usize>(side_) * static_cast<usize>(side_);
    if (values_.size() < plans.input.size()) values_.resize(plans.input.size()), have_.resize(plans.input.size());
    for (usize i = 0; i < plans.input.size(); ++i) {
        // (Made as large as a square ever is, the first time: a thread's from then on. With room for the vector behind the last.)
        values_[i].resize(std::max(values_[i].size(), usize{kMostSide} * kMostSide * stride_ + 8));
        have_[i].assign(columns, 0);
    }
    const u32 caches = sampler.noises().caches();
    if (memory_.size() < caches) memory_.resize(caches), remembered_.resize(caches);
    const Volume layer{side_, 1, side_, chunk_x * 16, 0, chunk_z * 16, plans.cell_xz, 1, plans.cell_xz};
    if (flat_.size() < plans.flat.size()) flat_.resize(plans.flat.size());
    for (usize i = 0; i < plans.flat.size(); ++i) {
        flat_[i].resize(usize{kMostSide} * kMostSide);
        sampler.volume(plans.flat[i], flat_[i].data(), layer);
    }
}

// The corners around an input's cells of a chunk, `places` filled in.
CornerGrid::Batch CornerGrid::batch(u32 input, i32 chunk_x, i32 chunk_z, u32* places) const {
    const CellPlans::Size size = plans_->sizes[input];
    const i32 across = around(input), xz = plans_->cell_xz * size.wide;
    for (i32 z = 0; z < across; ++z)
        for (i32 x = 0; x < across; ++x) places[x + z * across] = place(chunk_x, chunk_z, x * size.wide, z * size.wide);
    return {across * across,
            places,
            {across, corners(input), across, chunk_x * 16, min_y_, chunk_z * 16, xz, plans_->cell_y * size.high, xz, stride_,
             nullptr},
            size.high};
}

void CornerGrid::begin_chunk(Sampler& sampler, i32 chunk_x, i32 chunk_z, bool bent) {
    sampler_ = &sampler;
    if (LIKELY(plans_->bent_inputs.empty())) return;
    if (bent_) forget_bent(bent_x_, bent_z_);
    bent_ = bent, bent_x_ = chunk_x, bent_z_ = chunk_z;
    if (bent_) forget_bent(chunk_x, chunk_z);
}

void CornerGrid::forget_bent(i32 chunk_x, i32 chunk_z) {
    for (const u16 input : plans_->bent_inputs)
        for (i32 z = 0; z < around_; ++z)
            for (i32 x = 0; x < around_; ++x) have_[input][place(chunk_x, chunk_z, x, z)] = 0;
}

void CornerGrid::forget(u32 input) {
    looks_ = plans_->looks(input);
    for (std::vector<u64>& have : remembered_) have.clear();
}

void CornerGrid::want(u32 input, i32 chunk_x, i32 chunk_z, const u64* need) {
    // A noise is computed for eight corners at a time, so eight are what is asked for.
    u64 missing[kMostAround * kMostAround];
    u32 places[kMostAround * kMostAround];
    Batch b = batch(input, chunk_x, chunk_z, places);
    const u64 whole = low_bits(b.at.size_y);
    u64 any = 0;
    for (i32 c = 0; c < b.columns; ++c) any |= missing[c] = whole_vectors(need[c]) & whole & ~have_[input][places[c]];
    if (any == 0) return;
    forget(input);
    const Scratch::Mark mark = scratch_.mark();
    float* got = scratch_.take(static_cast<u32>(b.columns) * stride_);
    eval(wg::kNodes[plans_->input[input]].a, missing, got, b);
    for (i32 c = 0; c < b.columns; ++c) {
        float* to = &values_[input][usize{places[c]} * stride_];
        const float* from = got + static_cast<usize>(c) * stride_;
        for (u32 v = vectors_of(missing[c]); v; v &= v - 1) {
            const u32 at = static_cast<u32>(std::countr_zero(v)) * 8;
            store(to + at, load(from + at));
        }
        have_[input][places[c]] |= missing[c];
    }
    scratch_.release(mark);
}

void CornerGrid::limits(u32 input, i32 chunk_x, i32 chunk_z, const u64* need, float* least, float* most) {
    u32 places[kMostAround * kMostAround];
    Batch b = batch(input, chunk_x, chunk_z, places);
    forget(input);
    const Scratch::Mark mark = scratch_.mark();
    limit(wg::kNodes[plans_->input[input]].a, need, least, most, b);
    scratch_.release(mark);
}

namespace {

// Every vector of eight a mask has something in: `f(where in the buffer, column, which of the column)`.
template <class F>
ALWAYS_INLINE void each_vector(const u64* need, i32 columns, u32 stride, F&& f) {
    for (i32 c = 0; c < columns; ++c)
        for (u32 v = vectors_of(need[c]); v; v &= v - 1) {
            const u32 which = static_cast<u32>(std::countr_zero(v));
            f(static_cast<usize>(c) * stride + which * 8, c, which);
        }
}
ALWAYS_INLINE u64 lanes(__m256 mask, u32 which) {
    return static_cast<u64>(static_cast<u32>(_mm256_movemask_ps(mask))) << (8 * which);
}
// ...and the other way.
ALWAYS_INLINE __m256 taken(u64 mask, u32 which) {
    const __m256i bits = _mm256_setr_epi32(1, 2, 4, 8, 16, 32, 64, 128);
    const __m256i mine = _mm256_set1_epi32(static_cast<i32>(mask >> (8 * which) & 255));
    return _mm256_castsi256_ps(_mm256_cmpeq_epi32(_mm256_and_si256(mine, bits), bits));
}

}  // namespace

// What there is no other way for: a volume of the corners, as vanilla has it, from the lowest that is asked for to the highest.
// (All of the piece, where something in it is interpolated in cells of its own: a layer alone it would say otherwise.)
void CornerGrid::sample(u32 node, const u64* need, float* out, const Batch& b) {
    u64 some = 0;
    for (i32 c = 0; c < b.columns; ++c) some |= need[c];
    if (some == 0) return;
    const bool anywhere = plans_->floors(node) == 1;
    const i32 low = anywhere ? std::countr_zero(some) : 0,
              high = anywhere ? std::min(63 - std::countl_zero(some), b.at.size_y - 1) : b.at.size_y - 1, around = b.at.size_x;
    const Volume v{around,     high - low + 1, around,      b.at.min_x, min_y_ + low * b.at.step_y,
                   b.at.min_z, b.at.step_x,    b.at.step_y, b.at.step_z};
    const Scratch::Mark mark = scratch_.mark();
    float* const got = scratch_.take(v.size());
    sampler_->volume(node, got, v);
    for (i32 c = 0; c < b.columns; ++c)
        std::copy_n(got + v.index(c % around, 0, c / around), v.size_y, out + static_cast<usize>(c) * stride_ + low);
    scratch_.release(mark);
}

// Sampler::volume over the corners that are wanted: out[column * stride + corner], right where `need` says and anything else
// beside it. What a branch is taken by is found first, and each branch is computed for those that take it.
void CornerGrid::eval(u32 node, const u64* need, float* out, Batch& b) {
    const Node& n = wg::kNodes[node];
    constexpr i32 kMost = kMostAround * kMostAround;
    const u32 stride = stride_;
    const auto each = [&](auto&& f) { each_vector(need, b.columns, stride, f); };
    const auto some = [&](const u64* mask) {
        u64 any = 0;
        for (i32 c = 0; c < b.columns; ++c) any |= mask[c];
        return any != 0;
    };
    if (is_quick(n.op)) {
        eval(n.a, need, out, b);
        with_unary(n.op, n.f0, n.f1, [&](auto&& f) { each([&](usize at, i32, u32) { store(out + at, f(load(out + at))); }); });
        return;
    }
    if (is_flat(n)) {
        const std::vector<float>& flat = flat_[plans_->flat_of(node)];
        return each([&](usize at, i32 c, u32) { store(out + at, all(flat[b.places[c]])); });
    }
    if (is_height(n)) {
        const float* const column = plans_->corner_heights(node, b.high) + from_ / static_cast<i32>(b.high);
        return each([&](usize at, i32, u32 which) { store(out + at, load(column + which * 8)); });
    }
    const Scratch::Mark mark = scratch_.mark();
    const auto buffer = [&] { return scratch_.take(static_cast<u32>(b.columns) * stride); };
    switch (n.op) {
        case Op::kConstant: each([&](usize at, i32, u32) { store(out + at, all(n.f0)); }); break;
        case Op::kContextBound:
            if (n.i0 == wg::kContextBeardifier && bent_)
                sample(node, need, out, b);
            else
                eval(n.a, need, out, b);
            break;
        case Op::kBlendDensity: eval(n.a, need, out, b); break;
        case Op::kNoise: {
            each([&](usize at, i32, u32) { store(out + at, _mm256_setzero_ps()); });
            Columns columns = b.at;
            columns.need = need;
            sampler_->noises().sampled(n.noise).add_to_columns(out, columns, n.d0, n.d1, 1.0f);
            break;
        }
        case Op::kCache: {
            // What more than one part of the function reads: computed for the corners that ask, as they do.
            std::vector<u64>& have = remembered_[static_cast<u32>(n.i0)];
            std::vector<float>& held = memory_[static_cast<u32>(n.i0)];
            if (have.empty()) {
                have.assign(static_cast<usize>(b.columns), 0);
                held.resize(std::max(held.size(), usize{kMost} * stride));
            }
            // (Eight at a time, as noise is computed: whoever asks next asks for the others of them.)
            u64 missing[kMost];
            for (i32 c = 0; c < b.columns; ++c)
                missing[c] = whole_vectors(need[c] & ~have[static_cast<usize>(c)]) & low_bits(b.at.size_y);
            if (some(missing)) {
                float* got = buffer();
                eval(n.a, missing, got, b);
                each_vector(missing, b.columns, stride, [&](usize at, i32 c, u32 which) {
                    store(&held[at], _mm256_blendv_ps(load(&held[at]), load(got + at), taken(missing[c], which)));
                });
                for (i32 c = 0; c < b.columns; ++c) have[static_cast<usize>(c)] |= missing[c];
            }
            each([&](usize at, i32, u32) { store(out + at, load(&held[at])); });
            break;
        }
        case Op::kAdd:
        case Op::kSub:
        case Op::kMul:
        case Op::kDiv: {
            eval(n.a, need, out, b);
            float* r = buffer();
            eval(n.b, need, r, b);
            const auto combine = [&](auto&& f) {
                each([&](usize at, i32, u32) { store(out + at, f(load(out + at), load(r + at))); });
            };
            if (n.op == Op::kAdd) combine([](__m256 x, __m256 y) { return _mm256_add_ps(x, y); });
            if (n.op == Op::kSub) combine([](__m256 x, __m256 y) { return _mm256_sub_ps(x, y); });
            if (n.op == Op::kMul) combine([](__m256 x, __m256 y) { return _mm256_mul_ps(x, y); });
            if (n.op == Op::kDiv) combine([](__m256 x, __m256 y) { return _mm256_div_ps(x, y); });
            break;
        }
        case Op::kSqrt:
        case Op::kReciprocal:
        case Op::kLog:
        case Op::kSign:
        case Op::kRound:
        case Op::kPowConstBase:
        case Op::kPowConstExponent:
        case Op::kRangeChoiceConst:
            eval(n.a, need, out, b);
            each([&](usize at, i32, u32) { apply(n, out + at, nullptr, 8); });
            break;
        case Op::kPow:
        case Op::kRoundTo: {
            eval(n.a, need, out, b);
            float* r = buffer();
            eval(n.b, need, r, b);
            each([&](usize at, i32, u32) { apply(n, out + at, r + at, 8); });
            break;
        }
        case Op::kMin:
        case Op::kMax: {
            // Where the left side is no more than the least the right one can be - of a max, no less than the most -, it is the
            // answer. (What the right one *can* be: `f0` is vanilla's own figure for it, and no bound. It is six deviations of
            // a noise (NormalNoise.range), and the one of the caves' entrances can go beyond that by half. Vanilla stops at it
            // where it asks for one value; over a volume BinaryFunction.MinSampler asks both sides everywhere.)
            const bool min = n.op == Op::kMin;
            const __m256 bound = all(min ? plans_->least(n.b) : plans_->most(n.b));
            const auto open = [&](__m256 left) {
                return min ? _mm256_cmp_ps(left, bound, _CMP_GT_OQ) : _mm256_cmp_ps(left, bound, _CMP_LT_OQ);
            };
            eval(n.a, need, out, b);
            u64 second[kMost] = {};
            each([&](usize at, i32 c, u32 which) { second[c] |= lanes(open(load(out + at)), which); });
            for (i32 c = 0; c < b.columns; ++c) second[c] &= need[c];
            if (!some(second)) break;
            float* r = buffer();
            eval(n.b, second, r, b);
            each_vector(second, b.columns, stride, [&](usize at, i32, u32) {
                // (Where the right side was not asked for it may be anything: the left one is kept.)
                const __m256 left = load(out + at), right = load(r + at);
                store(out + at,
                      _mm256_blendv_ps(left, min ? _mm256_min_ps(right, left) : _mm256_max_ps(right, left), open(left)));
            });
            break;
        }
        case Op::kRangeChoice: {
            float* in = buffer();
            const auto within = [&](__m256 v) {
                return _mm256_and_ps(_mm256_cmp_ps(v, all(n.f0), _CMP_GE_OQ), _mm256_cmp_ps(v, all(n.f1), _CMP_LT_OQ));
            };
            u64 inside[kMost] = {}, outside[kMost] = {};
            if (plans_->noisy(n.a)) {
                // Where what it can be says that it goes the other way, the noises in it are not asked: under the ground.
                const Scratch::Mark inner = scratch_.mark();
                float *least = buffer(), *most = buffer();
                limit(n.a, need, least, most, b);
                each([&](usize at, i32 c, u32 which) {
                    const __m256 may = maybe_within({load(least + at), load(most + at)}, all(n.f0), all(n.f1));
                    outside[c] |= (~lanes(may, which) & u64{0xFF} << (8 * which)) & need[c];
                });
                scratch_.release(inner);
            }
            u64 open[kMost];
            for (i32 c = 0; c < b.columns; ++c) open[c] = need[c] & ~outside[c];
            if (some(open)) {
                eval(n.a, open, in, b);
                each_vector(open, b.columns, stride,
                            [&](usize at, i32 c, u32 which) { inside[c] |= lanes(within(load(in + at)), which) & open[c]; });
                for (i32 c = 0; c < b.columns; ++c) outside[c] |= open[c] & ~inside[c];
            }
            if (some(inside)) eval(n.b, inside, out, b);
            if (some(outside)) {
                float* other = buffer();
                eval(n.c, outside, other, b);
                each_vector(outside, b.columns, stride, [&](usize at, i32 c, u32 which) {
                    store(out + at, _mm256_blendv_ps(load(out + at), load(other + at), taken(outside[c], which)));
                });
            }
            break;
        }
        case Op::kIntervalSelect: {
            float* in = buffer();
            eval(n.a, need, in, b);
            u64 left[kMost];
            std::copy_n(need, b.columns, left);
            for (u32 k = 0; k < n.count; ++k) {
                // selectSamplerIndex: the first threshold the input is below; the last sampler has none.
                u64 mine[kMost] = {};
                const bool last = k + 1u == n.count;
                const __m256 threshold = all(last ? 0.0f : wg::kSelectThresholds[n.list + k]);
                if (last)
                    std::copy_n(left, b.columns, mine);
                else
                    each_vector(left, b.columns, stride, [&](usize at, i32 c, u32 which) {
                        mine[c] |= lanes(_mm256_cmp_ps(load(in + at), threshold, _CMP_LT_OQ), which);
                    });
                for (i32 c = 0; c < b.columns; ++c) mine[c] &= left[c];
                if (!some(mine)) continue;
                const Scratch::Mark inner = scratch_.mark();
                float* got = buffer();
                eval(wg::kSelect[n.list + k], mine, got, b);
                each_vector(mine, b.columns, stride, [&](usize at, i32 c, u32 which) {
                    store(out + at, _mm256_blendv_ps(load(out + at), load(got + at), taken(mine[c], which)));
                });
                scratch_.release(inner);
                for (i32 c = 0; c < b.columns; ++c) left[c] &= ~mine[c];
            }
            break;
        }
        case Op::kLerp:
        case Op::kLerpConstFirst:
        case Op::kLerpConstSecond: {
            // alpha == 0 is the first, alpha == 1 the second, and neither is asked for the other.
            const bool from_constant = n.op == Op::kLerpConstFirst, to_constant = n.op == Op::kLerpConstSecond;
            float* alpha = buffer();
            eval(n.a, need, alpha, b);
            u64 first[kMost] = {}, second[kMost] = {};
            each([&](usize at, i32 c, u32 which) {
                const __m256 v = load(alpha + at);
                first[c] |= lanes(_mm256_cmp_ps(v, all(1.0f), _CMP_NEQ_UQ), which);
                second[c] |= lanes(_mm256_cmp_ps(v, _mm256_setzero_ps(), _CMP_NEQ_UQ), which);
            });
            for (i32 c = 0; c < b.columns; ++c) first[c] &= need[c], second[c] &= need[c];
            float *p0 = nullptr, *p1 = nullptr;
            if (!from_constant && some(first)) eval(n.b, first, p0 = buffer(), b);
            if (!to_constant && some(second)) eval(from_constant ? n.b : n.c, second, p1 = buffer(), b);
            each([&](usize at, i32 c, u32 which) {
                const bool a0 = first[c] >> (8 * which) & 255, a1 = second[c] >> (8 * which) & 255;
                const __m256 v = load(alpha + at);
                const __m256 from = from_constant ? all(n.f0) : a0 ? load(p0 + at) : _mm256_setzero_ps();
                const __m256 to = to_constant ? all(n.f0) : a1 ? load(p1 + at) : _mm256_setzero_ps();
                __m256 mixed = _mm256_add_ps(from, _mm256_mul_ps(v, _mm256_sub_ps(to, from)));
                mixed = _mm256_blendv_ps(mixed, from, _mm256_cmp_ps(v, _mm256_setzero_ps(), _CMP_EQ_OQ));
                mixed = _mm256_blendv_ps(mixed, to, _mm256_cmp_ps(v, all(1.0f), _CMP_EQ_OQ));
                store(out + at, mixed);
            });
            break;
        }
        default: sample(node, need, out, b);
    }
    scratch_.release(mark);
}

// What `eval` can come to at the corners that are wanted, whatever the noises in it say. What there is no noise in is what it
// is. Of what stands second - the right side of a min or a max, the way a choice goes outside of its range - it is not
// followed how it changes from place to place, only what it can be anywhere: those are the caves, of which nothing is
// certain without asking.
void CornerGrid::limit(u32 node, const u64* need, float* least, float* most, Batch& b) {
    const Node& n = wg::kNodes[node];
    const u32 stride = stride_;
    const auto each = [&](auto&& f) {
        each_vector(need, b.columns, stride, [&](usize at, i32, u32) {
            const Span span = f(at);
            store(least + at, span.least), store(most + at, span.most);
        });
    };
    const auto wide = [&](u32 of) { return Span{all(plans_->least(of)), all(plans_->most(of))}; };
    // What a choice goes by is looked into ahead of being worked out, and so is what the choices within it go by: hundreds of
    // them, each within the next, would come to the square of that. Where it has been enough of it, what it can be anywhere has
    // to do.
    const u32 looks = plans_->noisy(node) ? 1 : plans_->walk(node);
    if (UNLIKELY(looks > looks_)) return each([&](usize) { return wide(node); });
    looks_ -= looks;
    if (!plans_->noisy(node)) {
        eval(node, need, least, b);
        if (LIKELY(plans_->least(node) != -kEndless))
            return each([&](usize at) {
                const __m256 v = load(least + at);
                return Span{v, v};
            });
        // (Which may be no number: then it may be anything.)
        return each([&](usize at) {
            const __m256 v = load(least + at), none = _mm256_cmp_ps(v, v, _CMP_UNORD_Q);
            return Span{_mm256_blendv_ps(v, all(-kEndless), none), _mm256_blendv_ps(v, all(kEndless), none)};
        });
    }
    const auto first = [&](usize at) { return Span{load(least + at), load(most + at)}; };
    // (What structures add has no noise in it: it is worked out, above.)
    if (n.op == Op::kCache || n.op == Op::kBlendDensity || n.op == Op::kContextBound) return limit(n.a, need, least, most, b);
    if (!plans_->tame(node)) return each([&](usize) { return wide(node); });
    if (has_span(n.op)) {
        limit(n.a, need, least, most, b);
        return with_span(n.op, n.f0, n.f1, [&](auto&& f) { each([&](usize at) { return f(first(at)); }); });
    }
    if (!has_span_of_more(n.op)) return each([&](usize) { return wide(node); });
    limit(n.a, need, least, most, b);
    if (n.op == Op::kMin || n.op == Op::kMax) {
        const Span second = wide(n.b);
        return with_span_of_more(n.op, n.f0, n.f1,
                                 [&](auto&& f) { each([&](usize at) { return f(first(at), second, second); }); });
    }
    const Scratch::Mark mark = scratch_.mark();
    const auto buffer = [&] { return scratch_.take(static_cast<u32>(b.columns) * stride); };
    float *least_b = buffer(), *most_b = buffer(), *least_c = nullptr, *most_c = nullptr;
    limit(n.b, need, least_b, most_b, b);
    if (n.op == Op::kLerp) limit(n.c, need, least_c = buffer(), most_c = buffer(), b);
    const Span outside = n.op == Op::kRangeChoice ? wide(n.c) : anything();
    with_span_of_more(n.op, n.f0, n.f1, [&](auto&& f) {
        each([&](usize at) {
            const Span third = least_c ? Span{load(least_c + at), load(most_c + at)} : outside;
            return f(first(at), Span{load(least_b + at), load(most_b + at)}, third);
        });
    });
    scratch_.release(mark);
}

// ---------------------------------------------------------------------------- a chunk's cells

void ChunkCells::begin(const CellPlans& plans, CornerGrid& grid, Sampler& sampler, i32 floor, i32 chunk_x, i32 chunk_z,
                       const CellBeard* beard) {
    plans_ = &plans;
    grid_ = &grid;
    sampler_ = &sampler;
    beard_ = beard;
    floor_ = floor, chunk_x_ = chunk_x, chunk_z_ = chunk_z;
    across_ = 16 / plans.cell_xz;
    columns_ = across_ * across_;
    cells_ = grid.corners() - 1;
    blocks_ = plans.cell_xz * plans.cell_xz * plans.cell_y;
    const usize steps = plans.steps.size();
    if (known_.size() < steps) {
        bounds_.resize(steps * kMostColumns), known_.resize(steps), second_.resize(steps), third_.resize(steps);
        blocks_of_.resize(steps);
    }
    // (Of the chunk before, a step may have had its answer from another branch: nothing of that is to be believed.)
    cell_of_.assign(steps, 0), told_.assign(std::max(told_.size(), steps), Told{});
    forget();
    layers_.resize(std::max(layers_.size(), plans.layers.size()));
    for (Layer& l : layers_) l.known = false;
    wholes_.resize(std::max(wholes_.size(), plans.sampled.size()));
    for (Whole& w : wholes_) w.known = false, w.asked = 0;
}

void ChunkCells::forget() { std::fill(known_.begin(), known_.end(), Cells{}); }

void ChunkCells::bounds(u32 step, const u64* need, Bounds* out) {
    bound(step, need);
    for (i32 c = 0; c < columns_; ++c)
        if (need[c]) out[c] = bounds_[usize{step} * kMostColumns + static_cast<usize>(c)];
}

void ChunkCells::sides(u32 step, const u64* need, i32 below_from, Bounds* out) {
    const Bounds* const its = &bounds_[usize{step} * kMostColumns];
    forget();
    by_limits_ = true;
    bound(step, need);
    by_limits_ = false;
    forget();  // (what is known is what the corners can be: what they are is another question)
    const u64 may_be_below = below_from >= cells_ ? 0 : ~u64{0} << std::max(below_from, 0);
    const __m256 plain = all(kPlain);
    u64 open[kMostColumns] = {}, any = 0;
    for (i32 c = 0; c < columns_; ++c) {
        if (need[c] == 0) continue;
        out[c] = its[c];
        u64 above = 0, below = 0;
        for (i32 i = 0; i < cells_; i += 8) {
            above |= lanes(_mm256_cmp_ps(load(out[c].least + i), plain, _CMP_GT_OQ), static_cast<u32>(i) / 8);
            below |= lanes(_mm256_cmp_ps(load(out[c].most + i), negated(plain), _CMP_LT_OQ), static_cast<u32>(i) / 8);
        }
        any |= open[c] = need[c] & ~(above | (below & may_be_below));
    }
    if (!any) return;
    bound(step, open);
    for (i32 c = 0; c < columns_; ++c)
        for (u32 v = vectors_of(open[c]); v; v &= v - 1) {
            const u32 which = static_cast<u32>(std::countr_zero(v)), at = which * 8;
            const __m256 mine = taken(open[c], which);
            store(out[c].least + at, _mm256_blendv_ps(load(out[c].least + at), load(its[c].least + at), mine));
            store(out[c].most + at, _mm256_blendv_ps(load(out[c].most + at), load(its[c].most + at), mine));
        }
}

const ChunkCells::Layer& ChunkCells::layer(u32 which) {
    Layer& l = layers_[which];
    if (l.known) return l;
    l.known = true;
    sampler_->volume(plans_->layers[which], l.v, Volume{16, 1, 16, chunk_x_ * 16, 0, chunk_z_ * 16});
    const i32 xz = plans_->cell_xz;
    for (i32 c = 0; c < columns_; ++c) {
        float least = kEndless, most = -kEndless;
        bool none = false;
        for (i32 z = 0; z < xz; ++z)
            for (i32 x = 0; x < xz; ++x) {
                const float v = l.v[(c / across_ * xz + z) << 4 | (c % across_ * xz + x)];
                none |= v != v;
                least = std::min(least, v), most = std::max(most, v);
            }
        l.least[c] = none ? -kEndless : least, l.most[c] = none ? kEndless : most;
    }
    return l;
}

// The corners around some cells: those of an input's own cells that they lie in.
void ChunkCells::corners_of(u32 input, const u64* cells, u64* corners) const {
    const CellPlans::Size size = plans_->sizes[input];
    const i32 around = grid_->around(input);
    std::fill_n(corners, around * around, u64{0});
    for (i32 cz = 0; cz < across_; ++cz)
        for (i32 cx = 0; cx < across_; ++cx) {
            const i32 x = cx / size.wide, z = cz / size.wide;
            u64 mine = cells[cx + cz * across_];
            if (UNLIKELY(size.high == 2)) mine = _pext_u64(mine | mine >> 1, 0x5555555555555555ull);
            const u64 both = mine | mine << 1;
            for (const i32 to : {x + z * around, x + 1 + z * around, x + (z + 1) * around, x + 1 + (z + 1) * around})
                corners[to] |= both;
        }
}

namespace {

// Eight cells' bounds, from the i-th on. `kept`: those that are known already, which stay as they are.
ALWAYS_INLINE void write(ChunkCells::Bounds& to, i32 i, const Span& span, u64 missing, u64 kept) {
    if (LIKELY(!(kept >> i & 255))) {
        store(to.least + i, span.least);
        store(to.most + i, span.most);
        return;
    }
    const __m256 mine = taken(missing, static_cast<u32>(i) / 8);
    store(to.least + i, _mm256_blendv_ps(load(to.least + i), span.least, mine));
    store(to.most + i, _mm256_blendv_ps(load(to.most + i), span.most, mine));
}

}  // namespace

// Bounds of an interpolated function: from what its corners are, or what they can be. (By itself: what it keeps would else lie in
// the frame of every step that reads others, one within the other.)
[[gnu::noinline]] void ChunkCells::bound_input(u32 input, const u64* missing, const u64* kept, Bounds* out) {
    constexpr i32 kMost = CornerGrid::kMostAround * CornerGrid::kMostAround;
    const CellPlans::Size size = plans_->sizes[input];
    const i32 around = grid_->around(input);
    u64 corners[kMost];
    corners_of(input, missing, corners);
    float can_be_least[kMost * Columns::kHeights + 8], can_be_most[kMost * Columns::kHeights + 8];
    if (by_limits_)
        grid_->limits(input, chunk_x_, chunk_z_, corners, can_be_least, can_be_most);
    else
        grid_->want(input, chunk_x_, chunk_z_, corners);
    const auto column = [&](const float* limits, i32 x, i32 z) {
        return by_limits_ ? limits + static_cast<usize>(x + z * around) * grid_->stride()
                          : grid_->column(input, chunk_x_, chunk_z_, x, z);
    };
    // The least and the most of the eight corners - and what rounding on the way between them can add, which is a few
    // units in the last place: twice `(1 - alpha) * p0 + alpha * p1`, then so many steps on top.
    for (i32 c = 0; c < columns_; ++c)
        for (u32 v = vectors_of(missing[c]); v; v &= v - 1) {
            const i32 i = std::countr_zero(v) * 8, x = c % across_ / size.wide, z = c / across_ / size.wide;
            // Of the column of an input's cells eight of the plan's from the i-th on lie in: what is at the foot of each, or its
            // head.
            const auto of = [&](const float* corner) {
                if (LIKELY(size.high == 1)) return load(corner + i);
                return _mm256_permutevar8x32_ps(load(corner + i / 2), _mm256_setr_epi32(0, 0, 1, 1, 2, 2, 3, 3));
            };
            __m256 least = all(1e30f), most = all(-1e30f);
            for (const i32 to : {0, 1, 2, 3}) {
                const float *low = column(can_be_least, x + (to & 1), z + (to >> 1)),
                            *high = column(can_be_most, x + (to & 1), z + (to >> 1));
                // (A column has a corner more than it has cells.)
                least = _mm256_min_ps(least, _mm256_min_ps(of(low), of(low + 1)));
                most = _mm256_max_ps(most, _mm256_max_ps(of(high), of(high + 1)));
            }
            write(out[c], i, with_room({least, most}), missing[c], kept[c]);
        }
}

// Bounds of a step from those of the steps it reads (span_of), for a column of cells at a time.
void ChunkCells::bound(u32 at, const u64* need) {
    const Step& s = plans_->steps[at];
    u64 missing[kMostColumns], kept[kMostColumns], any = 0, any_kept = 0;
    for (i32 c = 0; c < columns_; ++c) {
        any_kept |= kept[c] = known_[at].of[c];
        any |= missing[c] = need[c] & ~kept[c];
    }
    if (any == 0) return;
    for (i32 c = 0; c < columns_; ++c) known_[at].of[c] |= missing[c];
    const bool fresh = any_kept == 0;  // (as nearly always: it is asked for once)
    Bounds* const out = &bounds_[usize{at} * kMostColumns];
    const auto over = [&](auto&& f) {
        for (i32 c = 0; c < columns_; ++c)
            for (u32 v = vectors_of(missing[c]); v; v &= v - 1) f(c, std::countr_zero(v) * 8);
    };
    const auto put = [&](i32 c, i32 i, const Span& span) {
        if (fresh)
            store(out[c].least + i, span.least), store(out[c].most + i, span.most);
        else
            write(out[c], i, span, missing[c], kept[c]);
    };
    const auto of = [&](u32 step, i32 c, i32 i) {
        const Bounds& b = bounds_[usize{step} * kMostColumns + static_cast<usize>(c)];
        return Span{load(b.least + i), load(b.most + i)};
    };
    // (Which of its branches have a say in what cells: for those that are worked out here.)
    const auto say = [&](Cells& where, const u64* cells) {
        for (i32 c = 0; c < columns_; ++c) where.of[c] = (where.of[c] & ~missing[c]) | cells[c];
    };
    const Span wide{all(s.least), all(s.most)};
    if (s.by_make) {
        say(second_[at], missing), say(third_[at], missing);
        return over([&](i32 c, i32 i) { put(c, i, wide); });
    }
    const __m256 f0 = all(s.f0), f1 = all(s.f1);
    using Leaf = CellStep::Leaf;
    switch (s.leaf) {
        case Leaf::kNone: break;
        case Leaf::kConstant:
        case Leaf::kSampled: return over([&](i32 c, i32 i) { put(c, i, wide); });
        case Leaf::kHeight: {
            const float* const least = &plans_->heights[usize{s.which} + static_cast<usize>(plans_->cells * plans_->cell_y)] +
                                       (grid_->min_y() - floor_) / plans_->cell_y;
            return over([&](i32 c, i32 i) { put(c, i, {load(least + i), load(least + plans_->cells + i)}); });
        }
        case Leaf::kFlat: {
            const Layer& l = layer(s.which);
            return over([&](i32 c, i32 i) { put(c, i, {all(l.least[c]), all(l.most[c])}); });
        }
        case Leaf::kBeard:
            for (i32 c = 0; c < columns_; ++c)
                for (u64 left = missing[c]; left; left &= left - 1) {
                    const i32 cell = std::countr_zero(left), xz = plans_->cell_xz;
                    const float* const from = added_to(c, cell);
                    float least = 0.0f, most = 0.0f;
                    if (from) {
                        // (Of blocks side by side in a row, so many rows to a layer.)
                        __m256 low = all(kEndless), high = all(-kEndless);
                        for (i32 y = 0; y < plans_->cell_y; ++y)
                            for (i32 z = 0; z < xz; ++z) {
                                const float* const row = from + (y << 8 | z << 4);
                                const __m256 v = xz == 8 ? load(row) : _mm256_broadcast_ps(reinterpret_cast<const __m128*>(row));
                                low = _mm256_min_ps(low, v), high = _mm256_max_ps(high, v);
                            }
                        alignas(32) float lows[8], highs[8];
                        _mm256_store_ps(lows, low), _mm256_store_ps(highs, high);
                        least = *std::min_element(lows, lows + 8), most = *std::max_element(highs, highs + 8);
                    }
                    out[c].least[cell] = least, out[c].most[cell] = most;
                }
            return;
        case Leaf::kInput: return bound_input(s.which, missing, kept, out);
    }
    bound(s.a, missing);
    if (has_span(s.op))
        return with_span(s.op, s.f0, s.f1, [&](auto&& f) { over([&](i32 c, i32 i) { put(c, i, f(of(s.a, c, i))); }); });
    const Node& n = wg::kNodes[s.node];
    if (is_quick(s.op) || is_other(s.op)) return over([&](i32 c, i32 i) { put(c, i, span_by_one(n, of(s.a, c, i), {f0, f0})); });
    switch (s.op) {
        case Op::kRangeChoiceConst:
            over([&](i32 c, i32 i) {
                const Span in = of(s.a, c, i), first{all(s.f2), all(s.f2)}, other{all(s.f3), all(s.f3)};
                put(c, i, span_of(Op::kRangeChoice, s.f0, s.f1, in, first, other));
            });
            break;
        case Op::kMin:
        case Op::kMax: {
            // Where the left side is no more than the least the right one can be anywhere, it is the answer. (Which is what
            // it can be, and not what vanilla takes for that: CornerGrid::eval.)
            const bool min = s.op == Op::kMin;
            const Step& right = plans_->steps[s.b];
            const __m256 bound_of_it = all(min ? right.least : right.most);
            u64 second[kMostColumns] = {};
            over([&](i32 c, i32 i) {
                const Span left = of(s.a, c, i);
                put(c, i, left);
                second[c] |= lanes(
                    min ? _mm256_cmp_ps(left.most, bound_of_it, _CMP_GT_OQ) : _mm256_cmp_ps(left.least, bound_of_it, _CMP_LT_OQ),
                    static_cast<u32>(i) / 8);
            });
            for (i32 c = 0; c < columns_; ++c) second[c] &= missing[c];
            say(second_[at], second);
            bound(s.b, second);
            const Bounds* const other = &bounds_[usize{s.b} * kMostColumns];
            for (i32 c = 0; c < columns_; ++c)
                for (u64 m = second[c]; m; m &= m - 1) {
                    const i32 i = std::countr_zero(m);
                    float &least = out[c].least[i], &most = out[c].most[i];
                    least = min ? std::min(least, other[c].least[i]) : std::max(least, other[c].least[i]);
                    most = min ? std::min(most, other[c].most[i]) : std::max(most, other[c].most[i]);
                }
            break;
        }
        case Op::kRangeChoice: {
            u64 second[kMostColumns] = {}, third[kMostColumns] = {};
            over([&](i32 c, i32 i) {
                const Span in = of(s.a, c, i);
                const u32 which = static_cast<u32>(i) / 8;
                second[c] |= lanes(maybe_within(in, f0, f1), which);
                third[c] |=
                    lanes(_mm256_or_ps(_mm256_cmp_ps(in.least, f0, _CMP_LT_OQ), _mm256_cmp_ps(in.most, f1, _CMP_GE_OQ)), which);
            });
            for (i32 c = 0; c < columns_; ++c) second[c] &= missing[c], third[c] &= missing[c];
            say(second_[at], second), say(third_[at], third);
            bound(s.b, second), bound(s.c, third);
            const Bounds *const inside = &bounds_[usize{s.b} * kMostColumns], *const outside =
                                                                                  &bounds_[usize{s.c} * kMostColumns];
            for (i32 c = 0; c < columns_; ++c)
                for (u64 m = missing[c]; m; m &= m - 1) {
                    const i32 i = std::countr_zero(m);
                    const bool in = second[c] >> i & 1, other = third[c] >> i & 1;
                    const Bounds &first = in ? inside[c] : outside[c], &last = other ? outside[c] : inside[c];
                    out[c].least[i] = std::min(first.least[i], last.least[i]);
                    out[c].most[i] = std::max(first.most[i], last.most[i]);
                }
            break;
        }
        case Op::kIntervalSelect: {
            for (i32 c = 0; c < columns_; ++c)
                for (u64 m = missing[c]; m; m &= m - 1)
                    out[c].least[std::countr_zero(m)] = kEndless, out[c].most[std::countr_zero(m)] = -kEndless;
            for (u32 k = 0; k < s.count; ++k) {
                const __m256 from = all(k == 0 ? -kEndless : wg::kSelectThresholds[n.list + k - 1]);
                const __m256 to = all(k + 1u == s.count ? kEndless : wg::kSelectThresholds[n.list + k]);
                u64 mine[kMostColumns] = {};
                over([&](i32 c, i32 i) {
                    const Span in = of(s.a, c, i);
                    // (Where the last threshold it is below stands before another that is less, too: that is one of them.)
                    mine[c] |=
                        lanes(_mm256_and_ps(_mm256_cmp_ps(in.most, from, _CMP_GE_OQ), _mm256_cmp_ps(in.least, to, _CMP_LE_OQ)),
                              static_cast<u32>(i) / 8);
                });
                for (i32 c = 0; c < columns_; ++c) mine[c] &= missing[c];
                const u32 choice = plans_->choices[s.c + k];
                bound(choice, mine);
                const Bounds* const its = &bounds_[usize{choice} * kMostColumns];
                for (i32 c = 0; c < columns_; ++c)
                    for (u64 m = mine[c]; m; m &= m - 1) {
                        const i32 i = std::countr_zero(m);
                        out[c].least[i] = std::min(out[c].least[i], its[c].least[i]);
                        out[c].most[i] = std::max(out[c].most[i], its[c].most[i]);
                    }
            }
            break;
        }
        case Op::kAdd:
        case Op::kSub:
        case Op::kMul:
        case Op::kLerp:
        case Op::kLerpConstFirst:
        case Op::kLerpConstSecond: {
            bound(s.b, missing);
            if (s.op == Op::kLerp) bound(s.c, missing);
            with_span_of_more(s.op, s.f0, s.f1, [&](auto&& f) {
                over([&](i32 c, i32 i) { put(c, i, f(of(s.a, c, i), of(s.b, c, i), s.op == Op::kLerp ? of(s.c, c, i) : wide)); });
            });
            break;
        }
        default: bound(s.b, missing); over([&](i32 c, i32 i) { put(c, i, span_by_one(n, of(s.a, c, i), of(s.b, c, i))); });
    }
}

const float* ChunkCells::work_out(u32 at, i32 column, i32 cell) {
    const u32 mark = static_cast<u32>(column * kMostCells + cell) + 1;
    const Step& s = plans_->steps[at];
    const i32 blocks = blocks_, xz = plans_->cell_xz, layer_blocks = xz * xz;
    float* const out = blocks_of_[at].v;
    const auto done = [&] {
        cell_of_[at] = mark, told_[at] = {mark, at};
        return static_cast<const float*>(out);
    };
    // Its answer is another step's, throughout.
    const auto as = [&](u32 step) {
        const float* const its = values(step, column, cell);
        told_[at] = {mark, told_[step].by};
        return its;
    };
    // (Four vectors at a time: a cell has sixty-four blocks at the least.)
    const auto each = [&](auto&& f) {
        for (i32 i = 0; i < blocks; i += 32) {
            store(out + i, f(i)), store(out + i + 8, f(i + 8));
            store(out + i + 16, f(i + 16)), store(out + i + 24, f(i + 24));
        }
    };
    using Leaf = CellStep::Leaf;
    switch (s.leaf) {
        case Leaf::kNone: break;
        case Leaf::kConstant: each([&](i32) { return all(s.f0); }); return done();
        case Leaf::kHeight: {
            const float* const table =
                &plans_->heights[usize{s.which} + static_cast<usize>(grid_->min_y() - floor_ + cell * plans_->cell_y)];
            for (i32 y = 0; y < plans_->cell_y; ++y) std::fill_n(out + y * layer_blocks, layer_blocks, table[y]);
            return done();
        }
        case Leaf::kFlat: {
            const float* const from = layer(s.which).v + ((column / across_ * xz) << 4 | column % across_ * xz);
            for (i32 y = 0; y < plans_->cell_y; ++y)
                for (i32 z = 0; z < xz; ++z) std::copy_n(from + (z << 4), xz, out + (y * xz + z) * xz);
            return done();
        }
        case Leaf::kInput: {
            // (The corners are there where its bounds were worked out from them.)
            if (s.by_make || !(known_[at].of[column] >> cell & 1)) {
                u64 need[kMostColumns] = {}, corners[CornerGrid::kMostAround * CornerGrid::kMostAround];
                need[column] = u64{1} << cell;
                corners_of(s.which, need, corners);
                grid_->want(s.which, chunk_x_, chunk_z_, corners);
            }
            interpolate(s.which, column, cell, out);
            return done();
        }
        case Leaf::kBeard: {
            const float* const from = added_to(column, cell);
            if (!from) {
                each([](i32) { return _mm256_setzero_ps(); });
                return done();
            }
            for (i32 y = 0; y < plans_->cell_y; ++y)
                for (i32 z = 0; z < xz; ++z) std::copy_n(from + (y << 8 | z << 4), xz, out + (y * xz + z) * xz);
            return done();
        }
        case Leaf::kSampled: sample(s, column, cell, out); return done();
    }
    // Whether its second branch has a say there, or its third. (A cell that nobody has asked the bounds of may take any.)
    const auto taken_by = [&](const std::vector<Cells>& which) {
        return !(known_[at].of[column] >> cell & 1) || (which[at].of[column] >> cell & 1);
    };
    switch (s.op) {
        case Op::kMin:
        case Op::kMax: {
            if (!taken_by(second_)) return as(s.a);
            const float* const a = values(s.a, column, cell);
            const float* const b = values(s.b, column, cell);
            if (s.op == Op::kMin)
                each([&](i32 i) { return _mm256_min_ps(load(b + i), load(a + i)); });
            else
                each([&](i32 i) { return _mm256_max_ps(load(b + i), load(a + i)); });
            return done();
        }
        case Op::kRangeChoice: {
            if (!taken_by(third_)) return as(s.b);
            if (!taken_by(second_)) return as(s.c);
            const float *const in = values(s.a, column, cell), *const b = values(s.b, column, cell),
                               *const c = values(s.c, column, cell);
            each([&](i32 i) {
                const __m256 v = load(in + i);
                const __m256 inside =
                    _mm256_and_ps(_mm256_cmp_ps(v, all(s.f0), _CMP_GE_OQ), _mm256_cmp_ps(v, all(s.f1), _CMP_LT_OQ));
                return _mm256_blendv_ps(load(c + i), load(b + i), inside);
            });
            return done();
        }
        case Op::kRangeChoiceConst: {
            const float* const in = values(s.a, column, cell);
            each([&](i32 i) {
                const __m256 v = load(in + i);
                const __m256 inside =
                    _mm256_and_ps(_mm256_cmp_ps(v, all(s.f0), _CMP_GE_OQ), _mm256_cmp_ps(v, all(s.f1), _CMP_LT_OQ));
                return _mm256_blendv_ps(all(s.f3), all(s.f2), inside);
            });
            return done();
        }
        case Op::kIntervalSelect: select(s, column, cell, out); return done();
        case Op::kLerp:
        case Op::kLerpConstFirst:
        case Op::kLerpConstSecond: {
            const float* const alpha = values(s.a, column, cell);
            const float* const first = s.op == Op::kLerpConstFirst ? nullptr : values(s.b, column, cell);
            const float* const last =
                s.op == Op::kLerpConstSecond ? nullptr : values(s.op == Op::kLerp ? s.c : s.b, column, cell);
            each([&](i32 i) {
                const __m256 v = load(alpha + i), from = first ? load(first + i) : all(s.f0),
                             to = last ? load(last + i) : all(s.f0);
                __m256 mixed = _mm256_add_ps(from, _mm256_mul_ps(v, _mm256_sub_ps(to, from)));
                mixed = _mm256_blendv_ps(mixed, from, _mm256_cmp_ps(v, _mm256_setzero_ps(), _CMP_EQ_OQ));
                return _mm256_blendv_ps(mixed, to, _mm256_cmp_ps(v, all(1.0f), _CMP_EQ_OQ));
            });
            return done();
        }
        case Op::kAdd: {
            // (Where no structure reaches it adds nothing.)
            if (plans_->steps[s.b].leaf == Leaf::kBeard && !added_to(column, cell)) return as(s.a);
            const float *const a = values(s.a, column, cell), *const b = values(s.b, column, cell);
            each([&](i32 i) { return _mm256_add_ps(load(a + i), load(b + i)); });
            return done();
        }
        case Op::kSub:
        case Op::kMul:
        case Op::kDiv: {
            const float *const a = values(s.a, column, cell), *const b = values(s.b, column, cell);
            if (s.op == Op::kSub) each([&](i32 i) { return _mm256_sub_ps(load(a + i), load(b + i)); });
            if (s.op == Op::kMul) each([&](i32 i) { return _mm256_mul_ps(load(a + i), load(b + i)); });
            if (s.op == Op::kDiv) each([&](i32 i) { return _mm256_div_ps(load(a + i), load(b + i)); });
            return done();
        }
        default: break;
    }
    const float* const a = values(s.a, column, cell);
    if (is_quick(s.op)) {
        with_unary(s.op, s.f0, s.f1, [&](auto&& f) { each([&](i32 i) { return f(load(a + i)); }); });
        return done();
    }
    const float* const b = is_other(s.op) ? nullptr : values(s.b, column, cell);
    std::copy_n(a, blocks, out);
    apply(wg::kNodes[s.node], out, b, static_cast<u32>(blocks));
    return done();
}

// IntervalSelectFunction: each block has what the first of the functions says whose threshold its input is below.
[[gnu::noinline]] void ChunkCells::select(const Step& s, i32 column, i32 cell, float* out) {
    const Node& n = wg::kNodes[s.node];
    const float* const in = values(s.a, column, cell);
    u8 which[kMostBlocks];
    u64 taken_by[4] = {};
    for (i32 i = 0; i < blocks_; ++i) {
        u32 k = 0;
        while (k + 1u < s.count && !(in[i] < wg::kSelectThresholds[n.list + k])) ++k;
        which[i] = static_cast<u8>(k);
        taken_by[k >> 6] |= u64{1} << (k & 63);
    }
    for (u32 k = 0; k < s.count; ++k) {
        if (!(taken_by[k >> 6] >> (k & 63) & 1)) continue;
        const float* const from = values(plans_->choices[s.c + k], column, cell);
        for (i32 i = 0; i < blocks_; ++i)
            if (which[i] == k) out[i] = from[i];
    }
}

// A function there is no other way for: its volume over the cell - or, once enough of them have asked, over all of them, which is
// what vanilla does.
void ChunkCells::sample(const Step& s, i32 column, i32 cell, float* out) {
    const CellPlans::Sampled& its = plans_->sampled[s.which];
    const i32 xz = plans_->cell_xz, ys = plans_->cell_y, x0 = column % across_ * xz, z0 = column / across_ * xz;
    constexpr i32 kFarFloors = 64;
    Whole& whole = wholes_[s.which];
    Volume v;
    const float* from;
    i32 up;
    Scratch& scratch = sampler_->scratch();
    const Scratch::Mark mark = scratch.mark();
    if (whole.known || its.floors > kFarFloors || ++whole.asked > its.enough) {
        v = {16, cells_ * ys, 16, chunk_x_ * 16, grid_->min_y(), chunk_z_ * 16};
        if (!whole.known) {
            whole.values.resize(v.size());
            sampler_->volume(its.node, whole.values.data(), v);
            whole.known = true;
        }
        from = whole.values.data() + v.index(x0, 0, z0), up = cell * ys;
    } else {
        // (From the floor of the cells that lie within it.)
        const i32 y = grid_->min_y() + cell * ys, low = std::max(floor_div(y, its.floors) * its.floors, grid_->min_y());
        v = {xz, y + ys - low, xz, chunk_x_ * 16 + x0, low, chunk_z_ * 16 + z0};
        float* const values = scratch.take(v.size());
        sampler_->volume(its.node, values, v);
        from = values, up = y - low;
    }
    for (i32 y = 0; y < ys; ++y)
        for (i32 z = 0; z < xz; ++z)
            for (i32 x = 0; x < xz; ++x) *out++ = from[v.index(x, up + y, z)];
    scratch.release(mark);
}

// PolymorphicUpscaler.fillCell, of three lines: from the eight corners along x, along z, by what they weigh, and up each column
// so many steps from its foot. (A cell of the plan's may be a part of the input's: then it is that part of what fills it.)
void ChunkCells::interpolate(u32 input, i32 column, i32 cell, float* out) const {
    const CellPlans::Size size = plans_->sizes[input];
    const i32 xz = plans_->cell_xz, ys = plans_->cell_y, wide = size.wide, high = size.high;
    const i32 cx = column % across_, cz = column / across_, x = cx / wide, z = cz / wide, y = cell / high;
    const float* p00 = grid_->column(input, chunk_x_, chunk_z_, x, z) + y;
    const float* p10 = grid_->column(input, chunk_x_, chunk_z_, x + 1, z) + y;
    const float* p01 = grid_->column(input, chunk_x_, chunk_z_, x, z + 1) + y;
    const float* p11 = grid_->column(input, chunk_x_, chunk_z_, x + 1, z + 1) + y;
    const i32 layer = xz * xz;
    // Where in its own cell this one begins; and what a block is of that.
    const __m256i in_x = _mm256_set1_epi32(cx % wide * xz), in_z = _mm256_set1_epi32(cz % wide * xz);
    const i32 under = cell % high * ys;
    const __m256 xz_inv = all(plans_->cell_xz_inv / static_cast<float>(wide)),
                 y_inv = all(plans_->cell_y_inv / static_cast<float>(high));
    // Eight blocks of a layer at a time: two rows of four, or one of eight.
    for (i32 strip = 0; strip < layer; strip += 8) {
        const __m256i lane = _mm256_add_epi32(_mm256_set1_epi32(strip), _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7));
        const __m256i shift = _mm256_set1_epi32(xz == 4 ? 2 : 3);
        const __m256i at_x = _mm256_add_epi32(_mm256_and_si256(lane, _mm256_set1_epi32(xz - 1)), in_x);
        const __m256i at_z = _mm256_add_epi32(_mm256_srlv_epi32(lane, shift), in_z);
        const __m256 alpha_x = _mm256_mul_ps(_mm256_cvtepi32_ps(at_x), xz_inv),
                     alpha_z = _mm256_mul_ps(_mm256_cvtepi32_ps(at_z), xz_inv);
        const __m256 rest_x = _mm256_sub_ps(all(1.0f), alpha_x), rest_z = _mm256_sub_ps(all(1.0f), alpha_z);
        const auto mix = [](__m256 rest, __m256 alpha, __m256 a, __m256 b) {
            return _mm256_add_ps(_mm256_mul_ps(rest, a), _mm256_mul_ps(alpha, b));
        };
        const auto level = [&](i32 up) {
            return mix(rest_z, alpha_z, mix(rest_x, alpha_x, all(p00[up]), all(p10[up])),
                       mix(rest_x, alpha_x, all(p01[up]), all(p11[up])));
        };
        const __m256 foot = level(0), head = level(1);
        const __m256 step = _mm256_mul_ps(_mm256_sub_ps(head, foot), y_inv);
        float* to = out + strip;
        for (i32 i = 0; i < ys; ++i, to += layer)
            store(to, _mm256_add_ps(foot, _mm256_mul_ps(step, all(static_cast<float>(under + i)))));
    }
}

}  // namespace worldgen
