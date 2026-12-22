// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/cells.hpp"

#include <immintrin.h>

#include <algorithm>
#include <bit>
#include <cstring>

namespace worldgen {

namespace wg = proto::gen::worldgen;
using wg::Node;
using wg::Op;

namespace {

// GradientFunction.ClampedSampler.compute
ALWAYS_INLINE float gradient(const Node& n, i32 coordinate) {
    const i32 relative = std::min(std::max(coordinate, n.i1), n.i2) - n.i0;
    return n.f0 + static_cast<float>(relative) * n.f1;
}

ALWAYS_INLINE __m256 load(const float* p) { return _mm256_loadu_ps(p); }
ALWAYS_INLINE void store(float* p, __m256 v) { _mm256_storeu_ps(p, v); }
ALWAYS_INLINE __m256 all(float v) { return _mm256_set1_ps(v); }
ALWAYS_INLINE __m256 absolute(__m256 v) { return _mm256_andnot_ps(_mm256_set1_ps(-0.0f), v); }
ALWAYS_INLINE __m256 negated(__m256 v) { return _mm256_xor_ps(_mm256_set1_ps(-0.0f), v); }

// What sampleVolume does to a number for the functions of one other, eight at a time. (Mth.clamp's `value < min ? min :
// Math.min(value, max)`, and `if (other < value) value = other`: a minimum of two numbers whose order is that of _mm256_min_ps.)
ALWAYS_INLINE __m256 clamped(__m256 v, __m256 min, __m256 max) { return _mm256_min_ps(_mm256_max_ps(min, v), max); }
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
constexpr bool is_unary(Op op) {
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
// `v[i] = op(v[i])` for a whole number of vectors: the operation is chosen once, outside of the loop.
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

// Whether a function that is sampled at corners is made of what CornerGrid::eval has a way for.
bool at_corners(u32 node) {
    const Node& n = wg::kNodes[node];
    if (is_unary(n.op)) return at_corners(n.a);
    switch (n.op) {
        case Op::kConstant:
        case Op::kNoise: return true;
        case Op::kGradient: return n.axis == 1;
        case Op::kSliceY: return true;  // (a function of x and z, sampled as such)
        case Op::kBlendDensity: return at_corners(n.a);
        case Op::kCache: return n.i0 >= 0 && static_cast<u32>(n.i0) < wg::kCacheCells && at_corners(n.a);
        case Op::kAdd:
        case Op::kSub:
        case Op::kMul:
        case Op::kDiv:
        case Op::kMin:
        case Op::kMax:
        case Op::kLerpConstFirst: return at_corners(n.a) && at_corners(n.b);
        case Op::kRangeChoice:
        case Op::kLerp: return at_corners(n.a) && at_corners(n.b) && at_corners(n.c);
        case Op::kIntervalSelect:
            for (u32 k = 0; k < n.count; ++k)
                if (!at_corners(wg::kSelect[n.list + k])) return false;
            return at_corners(n.a);
        default: return false;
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

bool has_ore_veins(u32 rule) {
    const wg::MaterialRule& r = wg::kMaterialRules[rule];
    if (r.op == wg::RuleOp::kOreVein) return true;
    if (r.op == wg::RuleOp::kCondition) return has_ore_veins(r.b);
    if (r.op == wg::RuleOp::kSequence)
        for (u32 i = 0; i < r.b; ++i)
            if (has_ore_veins(wg::kRuleChildren[r.a + i])) return true;
    return false;
}

}  // namespace

// ---------------------------------------------------------------------------- plans

CellPlans::CellPlans(const wg::Preset& preset, const Noises& noises)
    : noises_(noises), min_y_(preset.min_y), height_(preset.height) {
    const Node& final = wg::kNodes[preset.final_density];
    const Node& bound = wg::kNodes[final.b];
    if (final.op != Op::kAdd || bound.op != Op::kContextBound || bound.i0 != wg::kContextBeardifier) return;
    if (!plan(density, final.a)) return;
    if (has_ore_veins(preset.material_root)) {
        static_assert(std::size(wg::kOreVeins) == kVeins);
        for (u32 i = 0; i < kVeins; ++i)
            if (!plan(vein[i], wg::kOreVeins[i].density) || !plan(richness[i], wg::kOreVeins[i].richness)) return;
        veins = true;
    }
    if (cell_xz != 4 && cell_xz != 8) return;
    if (cell_y != 4 && cell_y != 8) return;
    if (height_ % (8 * cell_y) != 0 || height_ / cell_y >= Columns::kHeights) return;  // (a column of cells is whole vectors)
    if (cell_xz * cell_xz * cell_y > ChunkCells::kMostBlocks) return;
    whole = true;
}

bool CellPlans::plan(CellPlan& out, u32 node) {
    u8 root = 0;
    out.whole = add(out, node, root);
    return out.whole;
}

bool CellPlans::add(CellPlan& out, u32 node, u8& step) {
    const Node& n = wg::kNodes[node];
    if (n.op == Op::kCache || n.op == Op::kBlendDensity) return add(out, n.a, step);
    CellPlan::Step s;
    s.op = n.op;
    s.f0 = n.f0, s.f1 = n.f1, s.f2 = n.f2, s.f3 = n.f3;
    if (n.op == Op::kInterpolated) {
        if (cell_xz == 0) cell_xz = n.i0, cell_y = n.i1, cell_xz_inv = n.f0, cell_y_inv = n.f1;
        if (n.i0 != cell_xz || n.i1 != cell_y || !at_corners(n.a)) return false;
        u32 at = 0;
        while (at < inputs && input[at] != node) ++at;
        if (at == inputs) {
            if (inputs == kMostInputs) return false;
            input[inputs++] = static_cast<u16>(node);
            if (!find_flats(n.a)) return false;
        }
        s.input = static_cast<u8>(at);
    } else if ((n.op == Op::kGradient && n.axis == 1) || n.op == Op::kSliceXz) {
        // A function of the height alone: its values, and of every cell the least and the most of them.
        s.op = Op::kGradient;
        s.table = static_cast<u16>(out.tables.size());
        if (cell_y == 0) return false;  // (the final density comes first, and an interpolated function first in it)
        std::vector<float> values(static_cast<usize>(height_));
        Sampler sampler(noises_);
        sampler.volume(node, values.data(), Volume{1, height_, 1, 0, min_y_, 0});
        out.tables.insert(out.tables.end(), values.begin(), values.end());
        for (const bool most : {false, true})
            for (i32 cell = 0; cell * cell_y < height_; ++cell) {
                const auto from = values.begin() + cell * cell_y;
                out.tables.push_back(most ? *std::max_element(from, from + cell_y) : *std::min_element(from, from + cell_y));
            }
    } else if (is_unary(n.op) || n.op == Op::kRangeChoiceConst) {
        if (!add(out, n.a, s.a)) return false;
    } else if (n.op == Op::kAdd || n.op == Op::kSub || n.op == Op::kMin || n.op == Op::kMax) {
        if (!add(out, n.a, s.a) || !add(out, n.b, s.b)) return false;
    } else if (n.op == Op::kRangeChoice) {
        if (!add(out, n.a, s.a) || !add(out, n.b, s.b) || !add(out, n.c, s.c)) return false;
    } else if (n.op != Op::kConstant) {
        return false;
    }
    if (out.steps.size() == CellPlan::kMostSteps) return false;
    step = static_cast<u8>(out.steps.size());
    out.steps.push_back(s);
    return true;
}

bool CellPlans::find_flats(u32 node) {
    const Node& n = wg::kNodes[node];
    if (n.op == Op::kSliceY) {
        if (std::find(flat, flat + flats, node) != flat + flats) return true;
        if (flats == kMostFlats) return false;
        flat[flats++] = static_cast<u16>(node);
        return true;
    }
    if (n.op == Op::kConstant || n.op == Op::kNoise || n.op == Op::kGradient) return true;
    if (!find_flats(n.a)) return false;
    if (n.op == Op::kIntervalSelect) {
        for (u32 k = 0; k < n.count; ++k)
            if (!find_flats(wg::kSelect[n.list + k])) return false;
        return true;
    }
    if (is_unary(n.op) || n.op == Op::kBlendDensity || n.op == Op::kCache) return true;
    if (!find_flats(n.b)) return false;
    return (n.op != Op::kRangeChoice && n.op != Op::kLerp) || find_flats(n.c);
}

// ---------------------------------------------------------------------------- corners

// The columns of corners an input is worked out for at once: a chunk's.
struct CornerGrid::Batch {
    i32 columns;
    const u32* places;  // of each, its place in the square (for what does not depend on the height)
    Columns at;
};

void CornerGrid::begin(const CellPlans& plans, const Noises& noises, Sampler& flat, i32 min_y, i32 height, i32 chunk_x,
                       i32 chunk_z, i32 chunks) {
    DCHECK(plans.whole && chunks >= 1 && chunks <= kMostChunks);
    plans_ = &plans;
    noises_ = &noises;
    min_y_ = min_y;
    chunk_x_ = chunk_x;
    chunk_z_ = chunk_z;
    around_ = 16 / plans.cell_xz + 1;
    side_ = chunks * (around_ - 1) + 1;
    corners_ = height / plans.cell_y + 1;
    stride_ = static_cast<u32>(corners_ + 7) & ~7u;
    const usize columns = static_cast<usize>(side_) * static_cast<usize>(side_);
    for (u32 i = 0; i < plans.inputs; ++i) {
        // (Made as large as a square ever is, the first time: a thread's from then on.)
        values_[i].resize(std::max(values_[i].size(), usize{kMostSide} * kMostSide * stride_));
        have_[i].assign(columns, 0);
    }
    const Volume layer{side_, 1, side_, chunk_x * 16, 0, chunk_z * 16, plans.cell_xz, 1, plans.cell_xz};
    for (u32 i = 0; i < plans.flats; ++i) {
        flat_[i].resize(usize{kMostSide} * kMostSide);
        flat.volume(plans.flat[i], flat_[i].data(), layer);
    }
}

void CornerGrid::want(u32 input, i32 chunk_x, i32 chunk_z, const u64* need) {
    // A noise is computed for eight corners at a time, so eight are what is asked for.
    const u64 whole = (u64{1} << corners_) - 1;
    u64 missing[kMostAround * kMostAround];
    u32 places[kMostAround * kMostAround];
    u64 any = 0;
    for (i32 z = 0; z < around_; ++z)
        for (i32 x = 0; x < around_; ++x) {
            const i32 c = x + z * around_;
            places[c] = place(chunk_x, chunk_z, x, z);
            any |= missing[c] = whole_vectors(need[c]) & whole & ~have_[input][places[c]];
        }
    if (any == 0) return;
    Batch b{around_ * around_,
            places,
            {around_, corners_, around_, chunk_x * 16, min_y_, chunk_z * 16, plans_->cell_xz, plans_->cell_y, plans_->cell_xz,
             stride_, nullptr}};
    for (std::vector<u64>& have : remembered_) have.clear();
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

}  // namespace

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
    if (is_unary(n.op)) {
        eval(n.a, need, out, b);
        with_unary(n.op, n.f0, n.f1, [&](auto&& f) { each([&](usize at, i32, u32) { store(out + at, f(load(out + at))); }); });
        return;
    }
    const Scratch::Mark mark = scratch_.mark();
    const auto buffer = [&] { return scratch_.take(static_cast<u32>(b.columns) * stride); };
    switch (n.op) {
        case Op::kConstant: each([&](usize at, i32, u32) { store(out + at, all(n.f0)); }); break;
        case Op::kGradient: {
            alignas(32) float column[Columns::kHeights];
            for (i32 i = 0; i < corners_; ++i) column[i] = gradient(n, min_y_ + i * plans_->cell_y);
            for (u32 i = static_cast<u32>(corners_); i < stride; ++i) column[i] = 0.0f;
            each([&](usize at, i32, u32 which) { store(out + at, load(column + which * 8)); });
            break;
        }
        case Op::kSliceY: {
            u32 which = 0;
            while (plans_->flat[which] != node) ++which;
            each([&](usize at, i32 c, u32) { store(out + at, all(flat_[which][b.places[c]])); });
            break;
        }
        case Op::kBlendDensity: eval(n.a, need, out, b); break;
        case Op::kNoise: {
            each([&](usize at, i32, u32) { store(out + at, _mm256_setzero_ps()); });
            Columns columns = b.at;
            columns.need = need;
            noises_->sampled(n.noise).add_to_columns(out, columns, n.d0, n.d1, 1.0f);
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
            u64 missing[kMost];
            for (i32 c = 0; c < b.columns; ++c) missing[c] = need[c] & ~have[static_cast<usize>(c)];
            if (some(missing)) {
                float* got = buffer();
                eval(n.a, missing, got, b);
                each_vector(missing, b.columns, stride, [&](usize at, i32 c, u32 which) {
                    const u32 fresh = static_cast<u32>(missing[c] >> (8 * which)) & 255;
                    const __m256i bits = _mm256_setr_epi32(1, 2, 4, 8, 16, 32, 64, 128);
                    const __m256i take =
                        _mm256_cmpeq_epi32(_mm256_and_si256(_mm256_set1_epi32(static_cast<i32>(fresh)), bits), bits);
                    store(&held[at], _mm256_blendv_ps(load(&held[at]), load(got + at), _mm256_castsi256_ps(take)));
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
        case Op::kMin:
        case Op::kMax: {
            // `f0`: the least the right side can be, or the most. Where the left side is there or beyond, it is the answer.
            const bool min = n.op == Op::kMin;
            eval(n.a, need, out, b);
            u64 second[kMost] = {};
            each([&](usize at, i32 c, u32 which) {
                const __m256 left = load(out + at);
                second[c] |=
                    lanes(min ? _mm256_cmp_ps(left, all(n.f0), _CMP_GT_OQ) : _mm256_cmp_ps(left, all(n.f0), _CMP_LT_OQ), which);
            });
            for (i32 c = 0; c < b.columns; ++c) second[c] &= need[c];
            if (!some(second)) break;
            float* r = buffer();
            eval(n.b, second, r, b);
            each_vector(second, b.columns, stride, [&](usize at, i32, u32) {
                // (Where the right side was not asked for it may be anything: the left one is kept.)
                const __m256 left = load(out + at), right = load(r + at);
                const __m256 asked =
                    min ? _mm256_cmp_ps(left, all(n.f0), _CMP_GT_OQ) : _mm256_cmp_ps(left, all(n.f0), _CMP_LT_OQ);
                store(out + at, _mm256_blendv_ps(left, min ? _mm256_min_ps(right, left) : _mm256_max_ps(right, left), asked));
            });
            break;
        }
        case Op::kRangeChoice: {
            float* in = buffer();
            eval(n.a, need, in, b);
            u64 inside[kMost] = {}, outside[kMost];
            const auto within = [&](__m256 v) {
                return _mm256_and_ps(_mm256_cmp_ps(v, all(n.f0), _CMP_GE_OQ), _mm256_cmp_ps(v, all(n.f1), _CMP_LT_OQ));
            };
            each([&](usize at, i32 c, u32 which) { inside[c] |= lanes(within(load(in + at)), which); });
            for (i32 c = 0; c < b.columns; ++c) {
                outside[c] = need[c] & ~inside[c];
                inside[c] &= need[c];
            }
            if (some(inside)) eval(n.b, inside, out, b);
            if (some(outside)) {
                float* other = buffer();
                eval(n.c, outside, other, b);
                each_vector(outside, b.columns, stride, [&](usize at, i32, u32) {
                    store(out + at, _mm256_blendv_ps(load(other + at), load(out + at), within(load(in + at))));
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
                u64 taken[kMost] = {};
                const bool last = k + 1u == n.count;
                const __m256 threshold = all(last ? 0.0f : wg::kSelectThresholds[n.list + k]);
                if (last)
                    std::copy_n(left, b.columns, taken);
                else
                    each_vector(left, b.columns, stride, [&](usize at, i32 c, u32 which) {
                        taken[c] |= lanes(_mm256_cmp_ps(load(in + at), threshold, _CMP_LT_OQ), which);
                    });
                for (i32 c = 0; c < b.columns; ++c) taken[c] &= left[c];
                if (!some(taken)) continue;
                const Scratch::Mark inner = scratch_.mark();
                float* got = buffer();
                eval(wg::kSelect[n.list + k], taken, got, b);
                each_vector(taken, b.columns, stride, [&](usize at, i32 c, u32 which) {
                    const u32 mine = static_cast<u32>(taken[c] >> (8 * which)) & 255;
                    const __m256i bits = _mm256_setr_epi32(1, 2, 4, 8, 16, 32, 64, 128);
                    const __m256i take =
                        _mm256_cmpeq_epi32(_mm256_and_si256(_mm256_set1_epi32(static_cast<i32>(mine)), bits), bits);
                    store(out + at, _mm256_blendv_ps(load(out + at), load(got + at), _mm256_castsi256_ps(take)));
                });
                scratch_.release(inner);
                for (i32 c = 0; c < b.columns; ++c) left[c] &= ~taken[c];
            }
            break;
        }
        case Op::kLerp:
        case Op::kLerpConstFirst: {
            // alpha == 0 is the first, alpha == 1 the second, and neither is asked for the other.
            const bool constant = n.op == Op::kLerpConstFirst;
            const u32 first_node = n.b, second_node = constant ? n.b : n.c;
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
            if (!constant && some(first)) eval(first_node, first, p0 = buffer(), b);
            if (some(second)) eval(second_node, second, p1 = buffer(), b);
            each([&](usize at, i32 c, u32 which) {
                const bool a0 = first[c] >> (8 * which) & 255, a1 = second[c] >> (8 * which) & 255;
                const __m256 v = load(alpha + at);
                const __m256 from = constant ? all(n.f0) : a0 ? load(p0 + at) : _mm256_setzero_ps();
                const __m256 to = a1 ? load(p1 + at) : _mm256_setzero_ps();
                __m256 mixed = _mm256_add_ps(from, _mm256_mul_ps(v, _mm256_sub_ps(to, from)));
                mixed = _mm256_blendv_ps(mixed, from, _mm256_cmp_ps(v, _mm256_setzero_ps(), _CMP_EQ_OQ));
                mixed = _mm256_blendv_ps(mixed, to, _mm256_cmp_ps(v, all(1.0f), _CMP_EQ_OQ));
                store(out + at, mixed);
            });
            break;
        }
        default: DCHECK(false);
    }
    scratch_.release(mark);
}

// ---------------------------------------------------------------------------- a chunk's cells

ChunkCells::ChunkCells(const CellPlans& plans, CornerGrid& grid, i32 chunk_x, i32 chunk_z)
    : plans_(plans),
      grid_(grid),
      chunk_x_(chunk_x),
      chunk_z_(chunk_z),
      across_(16 / plans.cell_xz),
      columns_(across_ * across_),
      cells_(grid.corners() - 1),
      blocks_(plans.cell_xz * plans.cell_xz * plans.cell_y) {}

void ChunkCells::bounds(const CellPlan& plan, const u64* need, Bounds* out) {
    bound(plan, static_cast<u32>(plan.steps.size()) - 1, need, out);
}

// Bounds of a step from those of the steps it reads, for a column of cells at a time. Rounding keeps the order of what it
// rounds, so where an operation on numbers in their bounds is one that keeps their order (or turns it about), the operation on
// the bounds bounds it, exactly; the two that are several operations in one get a little room.
void ChunkCells::bound(const CellPlan& plan, u32 step, const u64* need, Bounds* out) {
    const CellPlan::Step& s = plan.steps[step];
    const i32 cells = cells_;
    const auto over = [&](auto&& f) {
        for (i32 c = 0; c < columns_; ++c) {
            if (need[c] == 0) continue;
            for (i32 i = 0; i < cells; i += 8) f(c, i);
        }
    };
    const auto each = [&](auto&& f) {  // of a function of one other, whose bounds are in `out`
        bound(plan, s.a, need, out);
        over([&](i32 c, i32 i) {
            __m256 least = load(out[c].least + i), most = load(out[c].most + i);
            f(least, most);
            store(out[c].least + i, least);
            store(out[c].most + i, most);
        });
    };
    const __m256 f0 = all(s.f0), f1 = all(s.f1);
    switch (s.op) {
        case Op::kInterpolated: {
            const i32 around = grid_.around();
            u64 corners[CornerGrid::kMostAround * CornerGrid::kMostAround] = {};
            for (i32 z = 0; z < across_; ++z)
                for (i32 x = 0; x < across_; ++x) {
                    const u64 mine = need[x + z * across_], both = mine | mine << 1;
                    for (const i32 at : {x + z * around, x + 1 + z * around, x + (z + 1) * around, x + 1 + (z + 1) * around})
                        corners[at] |= both;
                }
            grid_.want(s.input, chunk_x_, chunk_z_, corners);
            // The least and the most of the eight corners - and what rounding on the way between them can add, which is a few
            // units in the last place: three times `p0 + alpha * (p1 - p0)`, then a step added up to seven times.
            over([&](i32 c, i32 i) {
                const i32 x = c % across_, z = c / across_;
                const float* p00 = grid_.column(s.input, chunk_x_, chunk_z_, x, z) + i;
                const float* p10 = grid_.column(s.input, chunk_x_, chunk_z_, x + 1, z) + i;
                const float* p01 = grid_.column(s.input, chunk_x_, chunk_z_, x, z + 1) + i;
                const float* p11 = grid_.column(s.input, chunk_x_, chunk_z_, x + 1, z + 1) + i;
                __m256 least = all(1e30f), most = all(-1e30f);
                for (const i32 up : {0, 1})
                    for (const float* p : {p00, p10, p01, p11}) {
                        // (A column has a corner more than it has cells.)
                        const __m256 v = up == 0 ? load(p) : load(p + 1);
                        least = _mm256_min_ps(least, v);
                        most = _mm256_max_ps(most, v);
                    }
                const __m256 room = _mm256_mul_ps(_mm256_add_ps(absolute(least), absolute(most)), all(1e-5f));
                store(out[c].least + i, _mm256_sub_ps(least, room));
                store(out[c].most + i, _mm256_add_ps(most, room));
            });
            break;
        }
        case Op::kConstant: over([&](i32 c, i32 i) { store(out[c].least + i, f0), store(out[c].most + i, f0); }); break;
        case Op::kGradient: {
            const float* least = &plan.tables[usize{s.table} + static_cast<usize>(cells * plans_.cell_y)];
            for (i32 c = 0; c < columns_; ++c) {
                if (need[c] == 0) continue;
                std::copy_n(least, cells, out[c].least);
                std::copy_n(least + cells, cells, out[c].most);
            }
            break;
        }
        case Op::kConstAdd:
            each([&](__m256& least, __m256& most) { least = _mm256_add_ps(least, f0), most = _mm256_add_ps(most, f0); });
            break;
        case Op::kConstSub:
            each([&](__m256& least, __m256& most) {
                const __m256 was = least;
                least = _mm256_sub_ps(f0, most);
                most = _mm256_sub_ps(f0, was);
            });
            break;
        case Op::kConstMul:
            each([&](__m256& least, __m256& most) {
                const __m256 a = _mm256_mul_ps(least, f0), b = _mm256_mul_ps(most, f0);
                least = _mm256_min_ps(a, b);
                most = _mm256_max_ps(a, b);
            });
            break;
        case Op::kNegate:
            each([&](__m256& least, __m256& most) {
                const __m256 was = least;
                least = negated(most);
                most = negated(was);
            });
            break;
        case Op::kAbs:
            each([&](__m256& least, __m256& most) {
                const __m256 low = _mm256_max_ps(_mm256_setzero_ps(), _mm256_max_ps(least, negated(most)));
                most = _mm256_max_ps(most, negated(least));
                least = low;
            });
            break;
        case Op::kConstMin:
        case Op::kConstMax:
        case Op::kClamp:
        case Op::kLeakyRelu:  // (`f0` is a half or a quarter: it keeps the order)
            each([&](__m256& least, __m256& most) {
                least = unary(s.op, least, s.f0, s.f1);
                most = unary(s.op, most, s.f0, s.f1);
            });
            break;
        case Op::kSqueeze:
            each([&](__m256& least, __m256& most) {
                least = _mm256_sub_ps(unary(Op::kSqueeze, least, 0, 0), all(1e-6f));
                most = _mm256_add_ps(unary(Op::kSqueeze, most, 0, 0), all(1e-6f));
            });
            break;
        case Op::kRangeChoiceConst:
            each([&](__m256& least, __m256& most) {
                const __m256 may = _mm256_and_ps(_mm256_cmp_ps(most, f0, _CMP_GE_OQ), _mm256_cmp_ps(least, f1, _CMP_LT_OQ));
                const __m256 must = _mm256_and_ps(_mm256_cmp_ps(least, f0, _CMP_GE_OQ), _mm256_cmp_ps(most, f1, _CMP_LT_OQ));
                const __m256 in = all(s.f2), other = all(s.f3);
                least = _mm256_blendv_ps(_mm256_blendv_ps(other, _mm256_min_ps(in, other), may), in, must);
                most = _mm256_blendv_ps(_mm256_blendv_ps(other, _mm256_max_ps(in, other), may), in, must);
            });
            break;
        case Op::kAdd:
        case Op::kSub: {
            bound(plan, s.a, need, out);
            Bounds right[kMostColumns];
            bound(plan, s.b, need, right);
            const bool add = s.op == Op::kAdd;
            over([&](i32 c, i32 i) {
                const __m256 least = load(right[c].least + i), most = load(right[c].most + i);
                store(out[c].least + i, _mm256_add_ps(load(out[c].least + i), add ? least : negated(most)));
                store(out[c].most + i, _mm256_add_ps(load(out[c].most + i), add ? most : negated(least)));
            });
            break;
        }
        case Op::kMin:
        case Op::kMax: {
            // (CornerGrid::eval's: beyond `f0` the left side is the answer.)
            const bool min = s.op == Op::kMin;
            bound(plan, s.a, need, out);
            u64* second = branches_[step].second;
            for (i32 c = 0; c < columns_; ++c) second[c] = 0;
            over([&](i32 c, i32 i) {
                second[c] |= lanes(min ? _mm256_cmp_ps(load(out[c].most + i), f0, _CMP_GT_OQ)
                                       : _mm256_cmp_ps(load(out[c].least + i), f0, _CMP_LT_OQ),
                                   static_cast<u32>(i) / 8);
            });
            u64 any = 0;
            for (i32 c = 0; c < columns_; ++c) any |= second[c] &= need[c];
            if (any == 0) break;
            Bounds right[kMostColumns];
            bound(plan, s.b, second, right);
            for (i32 c = 0; c < columns_; ++c)
                for (u64 m = second[c]; m; m &= m - 1) {
                    const i32 i = std::countr_zero(m);
                    float &least = out[c].least[i], &most = out[c].most[i];
                    least = min ? std::min(least, right[c].least[i]) : std::max(least, right[c].least[i]);
                    most = min ? std::min(most, right[c].most[i]) : std::max(most, right[c].most[i]);
                }
            break;
        }
        case Op::kRangeChoice: {
            Bounds in[kMostColumns];
            bound(plan, s.a, need, in);
            u64 *second = branches_[step].second, *third = branches_[step].third;
            for (i32 c = 0; c < columns_; ++c) second[c] = third[c] = 0;
            over([&](i32 c, i32 i) {
                const __m256 least = load(in[c].least + i), most = load(in[c].most + i);
                const u32 which = static_cast<u32>(i) / 8;
                second[c] |=
                    lanes(_mm256_and_ps(_mm256_cmp_ps(most, f0, _CMP_GE_OQ), _mm256_cmp_ps(least, f1, _CMP_LT_OQ)), which);
                third[c] |= lanes(_mm256_or_ps(_mm256_cmp_ps(least, f0, _CMP_LT_OQ), _mm256_cmp_ps(most, f1, _CMP_GE_OQ)), which);
            });
            u64 any_second = 0, any_third = 0;
            for (i32 c = 0; c < columns_; ++c) any_second |= second[c] &= need[c], any_third |= third[c] &= need[c];
            if (any_second) bound(plan, s.b, second, out);
            if (!any_third) break;
            Bounds other[kMostColumns];
            bound(plan, s.c, third, other);
            for (i32 c = 0; c < columns_; ++c)
                for (u64 m = third[c]; m; m &= m - 1) {
                    const i32 i = std::countr_zero(m);
                    const bool both = second[c] >> i & 1;
                    out[c].least[i] = both ? std::min(out[c].least[i], other[c].least[i]) : other[c].least[i];
                    out[c].most[i] = both ? std::max(out[c].most[i], other[c].most[i]) : other[c].most[i];
                }
            break;
        }
        default: DCHECK(false);
    }
}

void ChunkCells::values(const CellPlan& plan, i32 column, i32 cell, float* out) const {
    value(plan, static_cast<u32>(plan.steps.size()) - 1, column, cell, out);
}

void ChunkCells::value(const CellPlan& plan, u32 step, i32 column, i32 cell, float* out) const {
    const CellPlan::Step& s = plan.steps[step];
    const i32 blocks = blocks_;
    if (is_unary(s.op)) {
        value(plan, s.a, column, cell, out);
        with_unary(s.op, s.f0, s.f1, [&](auto&& f) {
            for (i32 i = 0; i < blocks; i += 8) store(out + i, f(load(out + i)));
        });
        return;
    }
    alignas(32) float right[kMostBlocks];
    switch (s.op) {
        case Op::kInterpolated: interpolate(s.input, column, cell, out); break;
        case Op::kConstant:
            for (i32 i = 0; i < blocks; i += 8) store(out + i, all(s.f0));
            break;
        case Op::kGradient: {
            const float* table = &plan.tables[usize{s.table} + static_cast<usize>(cell * plans_.cell_y)];
            const i32 layer = blocks / plans_.cell_y;
            for (i32 y = 0; y < plans_.cell_y; ++y) std::fill_n(out + y * layer, layer, table[y]);
            break;
        }
        case Op::kRangeChoiceConst:
            value(plan, s.a, column, cell, out);
            for (i32 i = 0; i < blocks; i += 8) {
                const __m256 v = load(out + i);
                const __m256 inside =
                    _mm256_and_ps(_mm256_cmp_ps(v, all(s.f0), _CMP_GE_OQ), _mm256_cmp_ps(v, all(s.f1), _CMP_LT_OQ));
                store(out + i, _mm256_blendv_ps(all(s.f3), all(s.f2), inside));
            }
            break;
        case Op::kAdd:
        case Op::kSub:
            value(plan, s.a, column, cell, out);
            value(plan, s.b, column, cell, right);
            for (i32 i = 0; i < blocks; i += 8) {
                const __m256 a = load(out + i), b = load(right + i);
                store(out + i, s.op == Op::kAdd ? _mm256_add_ps(a, b) : _mm256_sub_ps(a, b));
            }
            break;
        case Op::kMin:
        case Op::kMax:
            value(plan, s.a, column, cell, out);
            if (!(branches_[step].second[column] >> cell & 1)) break;
            value(plan, s.b, column, cell, right);
            for (i32 i = 0; i < blocks; i += 8) {
                const __m256 a = load(out + i), b = load(right + i);
                store(out + i, s.op == Op::kMin ? _mm256_min_ps(b, a) : _mm256_max_ps(b, a));
            }
            break;
        case Op::kRangeChoice: {
            const bool second = branches_[step].second[column] >> cell & 1, third = branches_[step].third[column] >> cell & 1;
            if (!third) return value(plan, s.b, column, cell, out);
            if (!second) return value(plan, s.c, column, cell, out);
            alignas(32) float in[kMostBlocks];
            value(plan, s.a, column, cell, in);
            value(plan, s.b, column, cell, out);
            value(plan, s.c, column, cell, right);
            for (i32 i = 0; i < blocks; i += 8) {
                const __m256 v = load(in + i);
                const __m256 inside =
                    _mm256_and_ps(_mm256_cmp_ps(v, all(s.f0), _CMP_GE_OQ), _mm256_cmp_ps(v, all(s.f1), _CMP_LT_OQ));
                store(out + i, _mm256_blendv_ps(load(right + i), load(out + i), inside));
            }
            break;
        }
        default: DCHECK(false);
    }
}

// InterpolatedFunction.Sampler.fillCell: from the eight corners along z, along x, and up each column in equal steps, each
// the one before plus the step.
void ChunkCells::interpolate(u32 input, i32 column, i32 cell, float* out) const {
    const i32 xz = plans_.cell_xz, x = column % across_, z = column / across_;
    const float* p00 = grid_.column(input, chunk_x_, chunk_z_, x, z) + cell;
    const float* p10 = grid_.column(input, chunk_x_, chunk_z_, x + 1, z) + cell;
    const float* p01 = grid_.column(input, chunk_x_, chunk_z_, x, z + 1) + cell;
    const float* p11 = grid_.column(input, chunk_x_, chunk_z_, x + 1, z + 1) + cell;
    const i32 layer = xz * xz;
    // Eight blocks of a layer at a time: two rows of four, or one of eight.
    for (i32 strip = 0; strip < layer; strip += 8) {
        const __m256i lane = _mm256_add_epi32(_mm256_set1_epi32(strip), _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7));
        const __m256i shift = _mm256_set1_epi32(xz == 4 ? 2 : 3);
        const __m256 alpha_x =
            _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_and_si256(lane, _mm256_set1_epi32(xz - 1))), all(plans_.cell_xz_inv));
        const __m256 alpha_z = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_srlv_epi32(lane, shift)), all(plans_.cell_xz_inv));
        const auto mix = [](__m256 alpha, __m256 a, __m256 b) {
            return _mm256_add_ps(a, _mm256_mul_ps(alpha, _mm256_sub_ps(b, a)));
        };
        const auto level = [&](i32 up) {
            return mix(alpha_x, mix(alpha_z, all(p00[up]), all(p01[up])), mix(alpha_z, all(p10[up]), all(p11[up])));
        };
        const __m256 low = level(0), high = level(1);
        const __m256 step = _mm256_mul_ps(_mm256_sub_ps(high, low), all(plans_.cell_y_inv));
        __m256 v = low;
        for (i32 y = 0; y < plans_.cell_y; ++y) {
            store(out + y * layer + strip, v);
            v = _mm256_add_ps(v, step);
        }
    }
}

}  // namespace worldgen
