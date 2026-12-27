// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/density.hpp"

#include <cstdlib>
#include <limits>

#include "worldgen/beard.hpp"
#include "worldgen/bounds.hpp"
#include "worldgen/functions.hpp"
#include "worldgen/jmath.hpp"

namespace worldgen {

namespace wg = proto::gen::worldgen;
using wg::Node;
using wg::Op;

namespace {

constexpr u32 kFew = 8;  // coordinates of one spline function (the overworld's have four at most),
                         // or samplers of one interval select (five): of more there is a list
constexpr i32 kFound = std::numeric_limits<i32>::min();  // (of a column whose surface is found)

// BlockPos.asLong: 26 bits of x, 26 of z, 12 of y - a cache's key for one value.
ALWAYS_INLINE i64 block_key(i32 x, i32 y, i32 z) {
    return static_cast<i64>((static_cast<u64>(static_cast<u32>(x) & 0x3FFFFFFu) << 38) |
                            (static_cast<u64>(static_cast<u32>(z) & 0x3FFFFFFu) << 12) | (static_cast<u32>(y) & 0xFFFu));
}

// GradientFunction.ClampedSampler.compute, and what the other two do beyond the ends.
ALWAYS_INLINE float gradient(const Node& n, i32 coordinate) {
    if (LIKELY(n.op == Op::kGradient)) {
        const i32 relative = java_sub(std::min(std::max(coordinate, n.i1), n.i2), n.i0);
        return n.f0 + static_cast<float>(relative) * n.f1;
    }
    // (Whole numbers of 64 bits, for the least int by -1; what comes of it is an int's again.)
    const i64 relative = java_sub(coordinate, n.i0), range = n.i1;
    i64 tile = relative / range;
    if (relative % range != 0 && (relative ^ range) < 0) --tile;
    const i64 local = relative - tile * range;
    const bool turned = n.op == Op::kGradientMirror && (tile & 1);
    return n.f0 + static_cast<float>(static_cast<i32>(turned ? range - local : local)) * n.f1;
}

ALWAYS_INLINE float cube(float x) { return (x * x) * x; }  // Mth.cube
// UnaryFunction.SqueezeSampler.apply
ALWAYS_INLINE float squeeze(float x) {
    const float c = clamp(x, -1.0f, 1.0f);
    return c / 2.0f - cube(c) / 24.0f;
}
// UnaryFunction.LeakyReLUSampler.apply (half_negative, quarter_negative)
ALWAYS_INLINE float leaky(float x, float factor) { return x > 0.0f ? x : x * factor; }

// IntervalSelectFunction.Sampler.selectSamplerIndex: the first threshold the input is below.
ALWAYS_INLINE u32 select_index(const Node& n, float input) {
    for (u32 i = 0; i + 1 < n.count; ++i)
        if (input < wg::kSelectThresholds[n.list + i]) return i;
    return n.count - 1u;
}

// EndIslandFunction.getHeightValue: how high the end's outer islands stand at a place, counted in
// eighths of a chunk - the nearest of the islands that the noise puts, one here and one there, on
// the chunks further than 64 from the middle. (The sum of squares is a long's in vanilla: the
// chunks are longs there.)
float end_island_height(const Simplex& noise, i32 section_x, i32 section_z) {
    const i32 chunk_x = section_x / 2, chunk_z = section_z / 2;
    const i32 sub_x = section_x % 2, sub_z = section_z % 2;
    float height = -100.0f;
    for (i32 xo = -12; xo <= 12; ++xo) {
        for (i32 zo = -12; zo <= 12; ++zo) {
            const i64 total_x = static_cast<i64>(chunk_x + xo), total_z = static_cast<i64>(chunk_z + zo);
            if (total_x * total_x + total_z * total_z <= 4096) continue;
            if (!(noise.get(static_cast<double>(total_x), static_cast<double>(total_z)) < -0.9f)) continue;
            const float size =
                std::fmod(std::fabs(static_cast<float>(total_x)) * 3439.0f + std::fabs(static_cast<float>(total_z)) * 147.0f,
                          13.0f) +
                9.0f;
            const float xd = static_cast<float>(sub_x - xo * 2), zd = static_cast<float>(sub_z - zo * 2);
            const float here = 100.0f - static_cast<float>(std::sqrt(static_cast<double>(xd * xd + zd * zd))) * size;
            height = java_max(height, clamp(here, -100.0f, 80.0f));
        }
    }
    return height;
}

// RoundFunction.Sampler.apply
ALWAYS_INLINE float round_to(const Node& n, float input, float multiple) {
    return multiple == 0.0f ? input : round_to_integer(input / multiple, n.axis) * multiple;
}

// PowFunction's samplers, of a float where the other side is a constant.
ALWAYS_INLINE float power(float base, float exponent) {
    return jmath::powf(static_cast<double>(base), static_cast<double>(exponent));
}

// DistanceMetric.compute, of the way from a block to the point.
ALWAYS_INLINE float distance(const Node& n, i32 x, i32 y, i32 z) {
    const float dx = static_cast<float>(java_sub(n.i0, x)), dy = static_cast<float>(java_sub(n.i1, y)),
                dz = static_cast<float>(java_sub(n.i2, z));
    switch (n.axis) {
        case Function::kEuclidean: return static_cast<float>(std::sqrt(static_cast<double>((dx * dx + dy * dy) + dz * dz)));
        case Function::kEuclideanSquared: return (dx * dx + dy * dy) + dz * dz;
        case Function::kManhattan: return (std::fabs(dx) + std::fabs(dy)) + std::fabs(dz);
        default: return std::max(std::max(std::fabs(dx), std::fabs(dy)), std::fabs(dz));
    }
}

// CubicSpline.Multipoint.linearExtend
ALWAYS_INLINE float linear_extend(float input, const wg::SplinePoint& p, float value) {
    return p.derivative == 0.0f ? value : value + p.derivative * (input - p.location);
}

}  // namespace

bool uniform_in_y(u32 node) { return wg::kNodes[node].op == Op::kSliceY || wg::kNodes[node].op == Op::kConstant; }

float* Scratch::take(u32 floats) {
    if (blocks_.empty() || floats > blocks_[block_].size - used_) {
        if (!blocks_.empty()) ++block_;
        // (Nobody holds anything of a block behind the last that something is taken of.)
        if (block_ == blocks_.size()) blocks_.push_back({nullptr, 0});
        Block& next = blocks_[block_];
        if (next.size < floats || !next.floats) next.size = std::max(floats, kBlock), next.floats.reset(new float[next.size]);
        used_ = 0;
    }
    float* p = blocks_[block_].floats.get() + used_;
    used_ += floats;
    return p;
}

Sampler::Sampler(const Noises& noises, bool caches)
    : noises_(noises), caches_(caches), cell_count_(noises.caches()), cells_(std::make_unique<Cell[]>(cell_count_)) {
    reset();
}

Sampler::~Sampler() {
    for (u32 i = 0; i < cell_count_; ++i) std::free(cells_[i].buffer);
}

void Sampler::reset() {
    beard_ = nullptr;
    for (u32 i = 0; i < cell_count_; ++i) {
        Cell& c = cells_[i];
        c.filled = false;
        c.key = 0;
        c.value = std::numeric_limits<float>::quiet_NaN();
    }
}

const Noise& Sampler::noise(u32 id) const { return noises_.sampled(id); }

// SamplerContext.sampleValueCached: the value it gave for this very block last, else what the
// volume it holds says of the block if the block is one of its points, else the function itself.
float Sampler::cached_value(u32 cell, u32 input, i32 x, i32 y, i32 z) {
    if (!caches_) return value(input, x, y, z);
    Cell& c = cells_[cell];
    const i64 key = block_key(x, y, z);
    if (c.key == key && !std::isnan(c.value)) return c.value;
    if (c.filled) {
        const i32 index = c.volume.index_of_block(x, y, z);
        if (index != -1) return c.buffer[index];
    }
    const float v = value(input, x, y, z);
    c.key = key;
    c.value = v;
    return v;
}

// SamplerContext.sampleVolumeCached: the volume it holds if that is the one asked for.
void Sampler::cached_volume(u32 cell, u32 input, float* out, const Volume& v) {
    if (!caches_) return volume(input, out, v);
    Cell& c = cells_[cell];
    const u32 size = v.size();
    if (!c.filled || !(v == c.volume)) {
        c.volume = v;
        if (c.capacity < size) {
            std::free(c.buffer);
            c.buffer = static_cast<float*>(std::malloc(size * sizeof(float)));
            c.capacity = size;
        }
        c.filled = true;
        volume(input, c.buffer, v);
    }
    std::memcpy(out, c.buffer, size * sizeof(float));
}

// SplineFunction.PointSplineInput: a coordinate is sampled when a spline first asks for it.
struct Sampler::PointInput {
    Sampler& s;
    const u16* samplers;
    i32 x, y, z;
    float* cached;
    // (Vanilla knows by a NaN that one has not been asked for, and asks again for one that is none, as often as a curve has it.
    // Which comes to the same again, but where it matters what was asked before.)
    u64* asked;

    float coordinate(u32 index) {
        if (LIKELY(asked[index >> 6] >> (index & 63) & 1) &&
            (LIKELY(!std::isnan(cached[index])) || s.noises().bounds().steady_by_value(samplers[index])))
            return cached[index];
        asked[index >> 6] |= u64{1} << (index & 63);
        return cached[index] = s.value(samplers[index], x, y, z);
    }
};

// SplineFunction.BufferSplineInput: ...over the whole volume, when the first point asks.
struct Sampler::BufferInput {
    Sampler& s;
    const u16* samplers;
    const Volume& v;
    float** buffers;
    u32 index;

    float coordinate(u32 at) {
        if (!buffers[at]) {
            buffers[at] = s.scratch_.take(v.size());
            s.volume(samplers[at], buffers[at], v);
        }
        return buffers[at][index];
    }
};

// CubicSpline.Multipoint.sample
template <class Input>
float Sampler::spline(u32 at, Input& in) {
    const wg::Spline& sp = wg::kSplines[at];
    const wg::SplinePoint* points = &wg::kSplinePoints[sp.first_point];
    const auto height = [&](const wg::SplinePoint& p) { return p.spline < 0 ? p.value : spline(static_cast<u32>(p.spline), in); };
    const float input = in.coordinate(sp.coordinate);
    // findIntervalStart: Mth.binarySearch for the first location beyond the input, less one.
    i32 from = 0;
    for (i32 len = sp.points; len > 0;) {
        const i32 half = len / 2, middle = from + half;
        if (input < points[middle].location) {
            len = half;
        } else {
            from = middle + 1;
            len -= half + 1;
        }
    }
    const i32 start = from - 1, last = sp.points - 1;
    if (start < 0) return linear_extend(input, points[0], height(points[0]));
    if (start == last) return linear_extend(input, points[last], height(points[last]));
    const wg::SplinePoint& p1 = points[start];
    const wg::SplinePoint& p2 = points[start + 1];
    const float x1 = p1.location, x2 = p2.location;
    const float t = (input - x1) / (x2 - x1);
    const float d1 = p1.derivative, d2 = p2.derivative;
    const float y1 = height(p1);
    const float y2 = height(p2);
    const float a = d1 * (x2 - x1) - (y2 - y1);
    const float b = -d2 * (x2 - x1) + (y2 - y1);
    return lerp(t, y1, y2) + (t * (1.0f - t)) * lerp(t, a, b);
}

namespace {
// Where one begins to look for a surface: the last step that is not above the bound - as an int has it, if it is one.
ALWAYS_INLINE i32 top_of(const Node& n, float upper_bound) {
    return java_mul(java_int(std::floor(static_cast<double>(upper_bound / static_cast<float>(n.i1)))), n.i1);
}
}  // namespace

// FindTopSurfaceFunction.Sampler.findSurfaceFrom: down from the upper bound in steps of a cell,
// the first place the density is above nothing.
i32 Sampler::find_surface_from(const Node& n, i32 x, i32 z, float upper_bound) {
    const i64 lower = n.i0, cell = n.i1, top = top_of(n, upper_bound);
    const i64 last = std::max(lower, top - (kMostProbes - 1) * cell);
    if (top > lower)
        for (i64 y = top; y >= last; y -= cell)
            if (value(n.a, x, static_cast<i32>(y), z) > 0.0f) return static_cast<i32>(y);
    return n.i0;
}

float Sampler::value(u32 id, i32 x, i32 y, i32 z) {
    const Node& n = wg::kNodes[id];
    switch (n.op) {
        case Op::kConstant: return n.f0;
        case Op::kAdd: {
            const float l = value(n.a, x, y, z);
            return l + value(n.b, x, y, z);
        }
        case Op::kSub: {
            const float l = value(n.a, x, y, z);
            return l - value(n.b, x, y, z);
        }
        case Op::kMul: {  // (a product with nothing is nothing, and its other half is not asked)
            const float l = value(n.a, x, y, z);
            if (l == 0.0f) return 0.0f;
            return l * value(n.b, x, y, z);
        }
        case Op::kDiv: {
            const float l = value(n.a, x, y, z);
            if (l == 0.0f) return 0.0f;
            return l / value(n.b, x, y, z);
        }
        case Op::kMin: {  // (`f0`: what vanilla takes for the least the right side can be. It can be less: over a volume it is.)
            const float l = value(n.a, x, y, z);
            if (l <= n.f0) return l;
            return java_min(l, value(n.b, x, y, z));
        }
        case Op::kMax: {
            const float l = value(n.a, x, y, z);
            if (l >= n.f0) return l;
            return java_max(l, value(n.b, x, y, z));
        }
        case Op::kConstAdd: return value(n.a, x, y, z) + n.f0;
        case Op::kConstMul: return value(n.a, x, y, z) * n.f0;
        case Op::kConstMin: return java_min(value(n.a, x, y, z), n.f0);
        case Op::kConstMax: return java_max(value(n.a, x, y, z), n.f0);
        case Op::kConstSub: return n.f0 - value(n.a, x, y, z);
        case Op::kConstDiv: return n.f0 / value(n.a, x, y, z);
        case Op::kAbs: return std::fabs(value(n.a, x, y, z));
        case Op::kCube: return cube(value(n.a, x, y, z));
        case Op::kNegate: return -value(n.a, x, y, z);
        case Op::kSquare: {
            const float v = value(n.a, x, y, z);
            return v * v;
        }
        case Op::kSqueeze: return squeeze(value(n.a, x, y, z));
        case Op::kLeakyRelu: return leaky(value(n.a, x, y, z), n.f0);
        case Op::kSqrt: return std::sqrt(value(n.a, x, y, z));
        case Op::kReciprocal: return 1.0f / value(n.a, x, y, z);
        case Op::kLog: return jmath::logf(static_cast<double>(value(n.a, x, y, z)));
        case Op::kSign: return java_signum(value(n.a, x, y, z));
        case Op::kRound: return round_to_integer(value(n.a, x, y, z), n.axis);
        case Op::kRoundTo: {
            const float input = value(n.a, x, y, z);
            return round_to(n, input, value(n.b, x, y, z));
        }
        case Op::kPow: {
            const float base = value(n.a, x, y, z);
            return power(base, value(n.b, x, y, z));
        }
        case Op::kPowConstBase: return jmath::powf(n.d0, static_cast<double>(value(n.a, x, y, z)));
        case Op::kPowConstExponent: return jmath::powf(static_cast<double>(value(n.a, x, y, z)), n.d0);
        case Op::kClamp: return clamp(value(n.a, x, y, z), n.f0, n.f1);
        case Op::kRangeChoice: {
            const float in = value(n.a, x, y, z);
            return (in >= n.f0 && in < n.f1) ? value(n.b, x, y, z) : value(n.c, x, y, z);
        }
        case Op::kRangeChoiceConst: {
            const float in = value(n.a, x, y, z);
            return (in >= n.f0 && in < n.f1) ? n.f2 : n.f3;
        }
        case Op::kIntervalSelect: {
            const float in = value(n.a, x, y, z);
            return value(wg::kSelect[n.list + select_index(n, in)], x, y, z);
        }
        case Op::kLerp: {
            const float alpha = value(n.a, x, y, z);
            if (alpha == 0.0f) return value(n.b, x, y, z);
            if (alpha == 1.0f) return value(n.c, x, y, z);
            const float first = value(n.b, x, y, z);
            return lerp(alpha, first, value(n.c, x, y, z));
        }
        case Op::kLerpConstFirst: {
            const float alpha = value(n.a, x, y, z);
            if (alpha == 0.0f) return n.f0;
            if (alpha == 1.0f) return value(n.b, x, y, z);
            return lerp(alpha, n.f0, value(n.b, x, y, z));
        }
        case Op::kLerpConstSecond: {
            const float alpha = value(n.a, x, y, z);
            if (alpha == 0.0f) return value(n.b, x, y, z);
            if (alpha == 1.0f) return n.f0;
            return lerp(alpha, value(n.b, x, y, z), n.f0);
        }
        case Op::kSliceX: return value(n.a, n.i0, y, z);
        case Op::kSliceY: return value(n.a, x, n.i0, z);
        case Op::kSliceZ: return value(n.a, x, y, n.i0);
        case Op::kSliceXz: return value(n.a, n.i0, y, n.i1);
        case Op::kGradient:
        case Op::kGradientRepeat:
        case Op::kGradientMirror: return gradient(n, n.axis == 0 ? x : n.axis == 1 ? y : z);
        case Op::kDistanceToPoint: return distance(n, x, y, z);
        // EndIslandFunction.Sampler.sampleValue (y is not asked)
        case Op::kEndIslands: return (end_island_height(noises_.end_islands(), x / 8, z / 8) - 8.0f) / 128.0f;
        case Op::kNoise:
            return noise(n.noise).get(static_cast<double>(x) * n.d0, static_cast<double>(y) * n.d1,
                                      static_cast<double>(z) * n.d0);
        case Op::kShiftedXzNoise: {
            const double nx = static_cast<double>(x) * n.d0 + static_cast<double>(value(n.a, x, y, z));
            const double ny = static_cast<double>(y) * n.d1;
            const double nz = static_cast<double>(z) * n.d0 + static_cast<double>(value(n.b, x, y, z));
            return noise(n.noise).get(nx, ny, nz);
        }
        case Op::kShiftedXyzNoise: {
            const double nx = static_cast<double>(x) * n.d0 + static_cast<double>(value(n.a, x, y, z));
            const double ny = static_cast<double>(y) * n.d1 + static_cast<double>(value(n.c, x, y, z));
            const double nz = static_cast<double>(z) * n.d0 + static_cast<double>(value(n.b, x, y, z));
            return noise(n.noise).get(nx, ny, nz);
        }
        case Op::kShiftB: return noise(n.noise).get(static_cast<double>(z) * 0.25, static_cast<double>(x) * 0.25, 0.0) * 4.0f;
        case Op::kInterpolated: {
            // On a corner of a cell it is its input; elsewhere the eight corners around, mixed
            // three ways (which is not how a volume mixes them).
            const i32 xz = n.i0, ys = n.i1;
            const i32 cx = floor_mod(x, xz), cy = floor_mod(y, ys), cz = floor_mod(z, xz);
            if (cx == 0 && cy == 0 && cz == 0) return value(n.a, x, y, z);
            const Volume v{2, 2, 2, x - cx, y - cy, z - cz, xz, ys, xz};
            const Scratch::Mark mark = scratch_.mark();
            float* b = scratch_.take(8);
            volume(n.a, b, v);
            const float out = lerp3(
                static_cast<float>(cx) / static_cast<float>(xz), static_cast<float>(cy) / static_cast<float>(ys),
                static_cast<float>(cz) / static_cast<float>(xz), b[v.index(0, 0, 0)], b[v.index(1, 0, 0)], b[v.index(0, 1, 0)],
                b[v.index(1, 1, 0)], b[v.index(0, 0, 1)], b[v.index(1, 0, 1)], b[v.index(0, 1, 1)], b[v.index(1, 1, 1)]);
            scratch_.release(mark);
            return out;
        }
        case Op::kSpline: {
            const Scratch::Mark mark = scratch_.mark();
            float few[kFew];
            u64 few_asked = 0;
            std::vector<u64> many_asked(n.count <= 64 ? 0 : (n.count + 63) / 64);
            PointInput in{*this,
                          &wg::kSplineCoordinates[n.i0],
                          x,
                          y,
                          z,
                          n.count <= kFew ? few : scratch_.take(n.count),
                          n.count <= 64 ? &few_asked : many_asked.data()};
            const float out = spline(n.list, in);
            scratch_.release(mark);
            return out;
        }
        case Op::kFindTopSurface: return static_cast<float>(find_surface_from(n, x, z, value(n.b, x, y, z)));
        case Op::kBlendDensity: return value(n.a, x, y, z);  // (no chunk of an older world to blend with)
        case Op::kContextBound:
            if (n.i0 == wg::kContextBeardifier && beard_) return beard_->value(x, y, z);
            return value(n.a, x, y, z);  // (nothing bound: the sampler it falls back to)
        case Op::kCache: return cached_value(static_cast<u32>(n.i0), n.a, x, y, z);
    }
    return 0.0f;
}

// InterpolatedFunction.Sampler.sampleWithBlockStep: the input at the corners of the cells the
// volume lies in, and every block between them - along z, along x, then up a column in equal
// steps, each the one before plus the step.
void Sampler::interpolate_blocks(const Node& n, float* out, const Volume& v) {
    const i32 xz = n.i0, ys = n.i1;
    const float xz_inv = n.f0, y_inv = n.f1;
    const i32 max_x = v.min_x + v.size_x * v.step_x - 1, max_y = v.min_y + v.size_y * v.step_y - 1,
              max_z = v.min_z + v.size_z * v.step_z - 1;
    const i32 min_cx = floor_div(v.min_x, xz), min_cy = floor_div(v.min_y, ys), min_cz = floor_div(v.min_z, xz);
    const i32 count_x = floor_div(max_x, xz) - min_cx + 1, count_y = floor_div(max_y, ys) - min_cy + 1;
    const i32 count_z = floor_div(max_z, xz) - min_cz + 1;
    // One more row of corners behind the last cell, unless the volume ends on a corner.
    const Volume cells{floor_mod(max_x, xz) == 0 ? count_x : count_x + 1,
                       floor_mod(max_y, ys) == 0 ? count_y : count_y + 1,
                       floor_mod(max_z, xz) == 0 ? count_z : count_z + 1,
                       min_cx * xz,
                       min_cy * ys,
                       min_cz * xz,
                       xz,
                       ys,
                       xz};
    const Scratch::Mark mark = scratch_.mark();
    float* corner = scratch_.take(cells.size());
    volume(n.a, corner, cells);
    for (i32 cz = 0; cz < count_z; ++cz) {
        const i32 nz = std::min(cz + 1, cells.size_z - 1);
        for (i32 cx = 0; cx < count_x; ++cx) {
            const i32 nx = std::min(cx + 1, cells.size_x - 1);
            float v000 = corner[cells.index(cx, 0, cz)], v100 = corner[cells.index(nx, 0, cz)];
            float v001 = corner[cells.index(cx, 0, nz)], v101 = corner[cells.index(nx, 0, nz)];
            for (i32 cy = 0; cy < count_y; ++cy) {
                const i32 ny = std::min(cy + 1, cells.size_y - 1);
                const float v010 = corner[cells.index(cx, ny, cz)], v110 = corner[cells.index(nx, ny, cz)];
                const float v011 = corner[cells.index(cx, ny, nz)], v111 = corner[cells.index(nx, ny, nz)];
                // fillCell: the part of this cell that lies in the volume.
                const i32 ox = cells.block_x(cx) - v.min_x, oy = cells.block_y(cy) - v.min_y, oz = cells.block_z(cz) - v.min_z;
                const i32 x0 = std::max(0, -ox), y0 = std::max(0, -oy), z0 = std::max(0, -oz);
                const i32 x1 = std::min(xz, v.size_x - ox) - 1, y1 = std::min(ys, v.size_y - oy) - 1,
                          z1 = std::min(xz, v.size_z - oz) - 1;
                for (i32 z = z0; z <= z1; ++z) {
                    const float alpha_z = static_cast<float>(z) * xz_inv;
                    const float v00 = lerp(alpha_z, v000, v001), v01 = lerp(alpha_z, v010, v011);
                    const float v10 = lerp(alpha_z, v100, v101), v11 = lerp(alpha_z, v110, v111);
                    for (i32 x = x0; x <= x1; ++x) {
                        const float alpha_x = static_cast<float>(x) * xz_inv;
                        const float low = lerp(alpha_x, v00, v10), high = lerp(alpha_x, v01, v11);
                        const float step = (high - low) * y_inv;
                        float value = low + step * static_cast<float>(y0);
                        u32 index = v.index(ox + x, oy + y0, oz + z);
                        for (i32 y = y0; y <= y1; ++y) {
                            out[index++] = value;
                            value = value + step;
                        }
                    }
                }
                v000 = v010;
                v100 = v110;
                v001 = v011;
                v101 = v111;
            }
        }
    }
    scratch_.release(mark);
}

namespace {

// A noise sampled where two others say: one value at a time, at the points they shift to. `out`: by how much along x, and then
// the noise. (By itself: what it keeps would else lie in the frame of every function that is made of others, one within the
// other.)
[[gnu::noinline]] void sample_shifted(const Noise& noise, const Node& n, float* out, const float* shift_z, const Volume& v) {
    const u32 size = v.size();
    constexpr u32 kAtOnce = 64;
    double nx[kAtOnce], ny[kAtOnce], nz[kAtOnce];
    u32 index = 0, held = 0;
    for (i32 z = 0; z < v.size_z; ++z) {
        const double base_z = static_cast<double>(v.block_z(z)) * n.d0;
        for (i32 x = 0; x < v.size_x; ++x) {
            const double base_x = static_cast<double>(v.block_x(x)) * n.d0;
            for (i32 y = 0; y < v.size_y; ++y, ++index) {
                nx[held] = base_x + static_cast<double>(out[index]);
                ny[held] = static_cast<double>(v.block_y(y)) * n.d1;
                nz[held] = base_z + static_cast<double>(shift_z[index]);
                if (++held < kAtOnce && index + 1 < size) continue;
                noise.get_points(out + index + 1 - held, nx, ny, nz, held);
                held = 0;
            }
        }
    }
}

}  // namespace

void apply(const Node& n, float* out, const float* b, u32 count) {
    // (Its numbers by themselves: `out` cannot lie over those, so a loop is one of vectors.)
    const float f0 = n.f0, f1 = n.f1;
    switch (n.op) {
        case Op::kAdd:
            for (u32 i = 0; i < count; ++i) out[i] = out[i] + b[i];
            break;
        case Op::kSub:
            for (u32 i = 0; i < count; ++i) out[i] = out[i] + -b[i];
            break;
        case Op::kMul:
            for (u32 i = 0; i < count; ++i) out[i] = out[i] * b[i];
            break;
        case Op::kDiv:
            for (u32 i = 0; i < count; ++i) out[i] = out[i] / b[i];
            break;
        case Op::kMin:
            for (u32 i = 0; i < count; ++i)
                if (b[i] < out[i]) out[i] = b[i];
            break;
        case Op::kMax:
            for (u32 i = 0; i < count; ++i)
                if (b[i] > out[i]) out[i] = b[i];
            break;
        case Op::kConstAdd:
            for (u32 i = 0; i < count; ++i) out[i] = out[i] + f0;
            break;
        case Op::kConstMul:
            for (u32 i = 0; i < count; ++i) out[i] = out[i] * f0;
            break;
        case Op::kConstMin:
            for (u32 i = 0; i < count; ++i)
                if (f0 < out[i]) out[i] = f0;
            break;
        case Op::kConstMax:
            for (u32 i = 0; i < count; ++i)
                if (f0 > out[i]) out[i] = f0;
            break;
        case Op::kConstSub:
            for (u32 i = 0; i < count; ++i) out[i] = f0 - out[i];
            break;
        case Op::kConstDiv:
            for (u32 i = 0; i < count; ++i) out[i] = f0 / out[i];
            break;
        case Op::kAbs:
            for (u32 i = 0; i < count; ++i) out[i] = std::fabs(out[i]);
            break;
        case Op::kCube:
            for (u32 i = 0; i < count; ++i) out[i] = cube(out[i]);
            break;
        case Op::kNegate:
            for (u32 i = 0; i < count; ++i) out[i] = -out[i];
            break;
        case Op::kSquare:
            for (u32 i = 0; i < count; ++i) out[i] = out[i] * out[i];
            break;
        case Op::kSqueeze:
            for (u32 i = 0; i < count; ++i) out[i] = squeeze(out[i]);
            break;
        case Op::kLeakyRelu:
            for (u32 i = 0; i < count; ++i) out[i] = leaky(out[i], f0);
            break;
        case Op::kSqrt:
            for (u32 i = 0; i < count; ++i) out[i] = std::sqrt(out[i]);
            break;
        case Op::kReciprocal:
            for (u32 i = 0; i < count; ++i) out[i] = 1.0f / out[i];
            break;
        case Op::kLog:
            for (u32 i = 0; i < count; ++i) out[i] = jmath::logf(static_cast<double>(out[i]));
            break;
        case Op::kSign:
            for (u32 i = 0; i < count; ++i) out[i] = java_signum(out[i]);
            break;
        case Op::kRound:
            for (u32 i = 0; i < count; ++i) out[i] = round_to_integer(out[i], n.axis);
            break;
        case Op::kPowConstBase:
            for (u32 i = 0; i < count; ++i) out[i] = jmath::powf(n.d0, static_cast<double>(out[i]));
            break;
        case Op::kPowConstExponent:
            for (u32 i = 0; i < count; ++i) out[i] = jmath::powf(static_cast<double>(out[i]), n.d0);
            break;
        case Op::kClamp:
            for (u32 i = 0; i < count; ++i) out[i] = clamp(out[i], f0, f1);
            break;
        case Op::kRangeChoiceConst: {
            const float within = n.f2, without = n.f3;
            for (u32 i = 0; i < count; ++i) out[i] = (out[i] >= f0 && out[i] < f1) ? within : without;
            break;
        }
        case Op::kRoundTo:
            for (u32 i = 0; i < count; ++i) out[i] = round_to(n, out[i], b[i]);
            break;
        case Op::kPow:
            for (u32 i = 0; i < count; ++i) out[i] = power(out[i], b[i]);
            break;
        default: DCHECK(false);
    }
}

void Sampler::volume(u32 id, float* out, const Volume& v) {
    const Node& n = wg::kNodes[id];
    const u32 size = v.size();
    const Scratch::Mark mark = scratch_.mark();
    switch (n.op) {
        case Op::kConstant: std::fill_n(out, size, n.f0); break;
        case Op::kAdd:
        case Op::kSub:
        case Op::kMul:
        case Op::kDiv:
        case Op::kMin:
        case Op::kMax:
        case Op::kRoundTo:
        case Op::kPow: {
            volume(n.a, out, v);
            float* second = scratch_.take(size);
            volume(n.b, second, v);
            apply(n, out, second, size);
            break;
        }
        case Op::kConstAdd:
        case Op::kConstMul:
        case Op::kConstMin:
        case Op::kConstMax:
        case Op::kConstSub:
        case Op::kConstDiv:
        case Op::kAbs:
        case Op::kCube:
        case Op::kNegate:
        case Op::kSquare:
        case Op::kSqueeze:
        case Op::kLeakyRelu:
        case Op::kSqrt:
        case Op::kReciprocal:
        case Op::kLog:
        case Op::kSign:
        case Op::kRound:
        case Op::kPowConstBase:
        case Op::kPowConstExponent:
        case Op::kClamp:
        case Op::kRangeChoiceConst:
            volume(n.a, out, v);
            apply(n, out, nullptr, size);
            break;
        case Op::kRangeChoice: {  // (all three over the whole volume, in this order)
            volume(n.b, out, v);
            float* in = scratch_.take(size);
            volume(n.a, in, v);
            float* other = scratch_.take(size);
            volume(n.c, other, v);
            for (u32 i = 0; i < size; ++i)
                if (!(in[i] >= n.f0 && in[i] < n.f1)) out[i] = other[i];
            break;
        }
        case Op::kIntervalSelect: {
            volume(n.a, out, v);
            float* few[kFew];
            std::vector<float*> many(n.count <= kFew ? 0 : n.count);
            float** const buffers = n.count <= kFew ? few : many.data();
            for (u32 k = 0; k < n.count; ++k) {
                buffers[k] = scratch_.take(size);
                volume(wg::kSelect[n.list + k], buffers[k], v);
            }
            for (u32 i = 0; i < size; ++i) out[i] = buffers[select_index(n, out[i])][i];
            break;
        }
        case Op::kLerp: {
            volume(n.a, out, v);
            float* first = scratch_.take(size);
            volume(n.b, first, v);
            float* second = scratch_.take(size);
            volume(n.c, second, v);
            for (u32 i = 0; i < size; ++i) {
                const float alpha = out[i];
                out[i] = alpha == 0.0f ? first[i] : alpha == 1.0f ? second[i] : lerp(alpha, first[i], second[i]);
            }
            break;
        }
        case Op::kLerpConstFirst: {
            volume(n.a, out, v);
            float* second = scratch_.take(size);
            volume(n.b, second, v);
            for (u32 i = 0; i < size; ++i) {
                const float alpha = out[i];
                out[i] = alpha == 0.0f ? n.f0 : alpha == 1.0f ? second[i] : lerp(alpha, n.f0, second[i]);
            }
            break;
        }
        case Op::kLerpConstSecond: {
            volume(n.a, out, v);
            float* first = scratch_.take(size);
            volume(n.b, first, v);
            for (u32 i = 0; i < size; ++i) {
                const float alpha = out[i];
                out[i] = alpha == 0.0f ? first[i] : alpha == 1.0f ? n.f0 : lerp(alpha, first[i], n.f0);
            }
            break;
        }
        case Op::kSliceX:
        case Op::kSliceZ: {
            // A function that does not depend on x, or on z: one sheet of it, for every one there is.
            const bool of_x = n.op == Op::kSliceX;
            if (of_x ? v.size_x == 1 && v.min_x == n.i0 : v.size_z == 1 && v.min_z == n.i0) {
                volume(n.a, out, v);
                break;
            }
            Volume sheet = v;
            (of_x ? sheet.size_x : sheet.size_z) = 1;
            (of_x ? sheet.min_x : sheet.min_z) = n.i0;
            float* in = scratch_.take(sheet.size());
            volume(n.a, in, sheet);
            for (i32 z = 0; z < v.size_z; ++z)
                for (i32 x = 0; x < v.size_x; ++x)
                    std::copy_n(in + (of_x ? sheet.index(0, 0, z) : sheet.index(x, 0, 0)), v.size_y, out + v.index(x, 0, z));
            break;
        }
        case Op::kSliceY: {
            // A function that does not depend on y: one layer of it, at `i0`, for every y. (One layer is one layer, however far
            // apart the volume's are: with the distance said the same way always, a cache knows the layer it has. But where a
            // function is not the same number however it is asked - what a pack's may be -, a layer that is worked out anew
            // may be another than the one that is known, and vanilla's say by their distance which they are.)
            const i32 step_y = noises_.bounds().same_either_way(n.a) ? 1 : v.step_y;
            const Volume layer{v.size_x, 1, v.size_z, v.min_x, n.i0, v.min_z, v.step_x, step_y, v.step_z};
            if (v.size_y == 1 && v.min_y == n.i0) {
                volume(n.a, out, layer);
                break;
            }
            float* in = scratch_.take(layer.size());
            volume(n.a, in, layer);
            for (i32 z = 0; z < v.size_z; ++z)
                for (i32 x = 0; x < v.size_x; ++x) std::fill_n(out + v.index(x, 0, z), v.size_y, in[layer.index(x, 0, z)]);
            break;
        }
        case Op::kSliceXz: {
            if (v.size_x == 1 && v.size_z == 1 && v.min_x == n.i0 && v.min_z == n.i1) {
                volume(n.a, out, v);
                break;
            }
            const Volume column{1, v.size_y, 1, n.i0, v.min_y, n.i1, v.step_x, v.step_y, v.step_z};
            float* in = scratch_.take(column.size());
            volume(n.a, in, column);
            for (i32 y = 0; y < v.size_y; ++y) {
                const float value = in[column.index(0, y, 0)];
                u32 index = v.index(0, y, 0);
                for (i32 k = 0; k < v.size_z * v.size_x; ++k, index += static_cast<u32>(v.size_y)) out[index] = value;
            }
            break;
        }
        case Op::kDistanceToPoint: {
            u32 index = 0;
            for (i32 z = 0; z < v.size_z; ++z)
                for (i32 x = 0; x < v.size_x; ++x)
                    for (i32 y = 0; y < v.size_y; ++y) out[index++] = value(id, v.block_x(x), v.block_y(y), v.block_z(z));
            break;
        }
        case Op::kEndIslands:
            // One value a column, at y 0, for all of it.
            for (i32 z = 0; z < v.size_z; ++z)
                for (i32 x = 0; x < v.size_x; ++x)
                    std::fill_n(out + v.index(x, 0, z), v.size_y, value(id, v.block_x(x), 0, v.block_z(z)));
            break;
        case Op::kGradient:
        case Op::kGradientRepeat:
        case Op::kGradientMirror:
            if (n.axis == 0) {
                for (i32 x = 0; x < v.size_x; ++x) {
                    const float value = gradient(n, v.block_x(x));
                    for (i32 z = 0; z < v.size_z; ++z) std::fill_n(out + v.index(x, 0, z), v.size_y, value);
                }
            } else if (n.axis == 1) {
                for (i32 y = 0; y < v.size_y; ++y) {
                    const float value = gradient(n, v.block_y(y));
                    for (i32 z = 0; z < v.size_z; ++z)
                        for (i32 x = 0; x < v.size_x; ++x) out[v.index(x, y, z)] = value;
                }
            } else {
                for (i32 z = 0; z < v.size_z; ++z)
                    std::fill_n(out + v.index(0, 0, z), v.size_x * v.size_y, gradient(n, v.block_z(z)));
            }
            break;
        case Op::kNoise:
            std::fill_n(out, size, 0.0f);
            noise(n.noise).add_to_volume(out, v, n.d0, n.d1, 1.0f);
            break;
        case Op::kShiftedXzNoise: {
            volume(n.a, out, v);
            float* shift_z = scratch_.take(size);
            volume(n.b, shift_z, v);
            sample_shifted(noise(n.noise), n, out, shift_z, v);
            break;
        }
        case Op::kShiftedXyzNoise: {
            volume(n.a, out, v);
            float* shift_y = scratch_.take(size);
            volume(n.c, shift_y, v);
            float* shift_z = scratch_.take(size);
            volume(n.b, shift_z, v);
            const Noise& noise_ = noise(n.noise);
            u32 index = 0;
            for (i32 z = 0; z < v.size_z; ++z)
                for (i32 x = 0; x < v.size_x; ++x)
                    for (i32 y = 0; y < v.size_y; ++y, ++index)
                        out[index] = noise_.get(static_cast<double>(v.block_x(x)) * n.d0 + static_cast<double>(out[index]),
                                                static_cast<double>(v.block_y(y)) * n.d1 + static_cast<double>(shift_y[index]),
                                                static_cast<double>(v.block_z(z)) * n.d0 + static_cast<double>(shift_z[index]));
            break;
        }
        case Op::kShiftB: {
            // shift_b is its noise at (z, x, 0): a layer of it, with x and z changed about.
            const Volume turned{v.size_z, v.size_x, 1, v.min_z, v.min_x, 0, v.step_z, v.step_x, 1};
            float* in = scratch_.take(turned.size());
            std::fill_n(in, turned.size(), 0.0f);
            noise(n.noise).add_to_volume(in, turned, 0.25, 0.25, 4.0f);
            for (i32 z = 0; z < v.size_z; ++z)
                for (i32 x = 0; x < v.size_x; ++x) std::fill_n(out + v.index(x, 0, z), v.size_y, in[turned.index(z, x, 0)]);
            break;
        }
        case Op::kInterpolated: {
            const i32 xz = n.i0, ys = n.i1;
            // A volume of nothing but corners of cells is the input itself.
            if ((v.step_x == xz || v.size_x == 1) && (v.step_y == ys || v.size_y == 1) && (v.step_z == xz || v.size_z == 1) &&
                floor_mod(v.min_x, xz) == 0 && floor_mod(v.min_y, ys) == 0 && floor_mod(v.min_z, xz) == 0) {
                volume(n.a, out, v);
                break;
            }
            if (v.step_x == 1 && v.step_y == 1 && v.step_z == 1) {
                interpolate_blocks(n, out, v);
                break;
            }
            // sampleWithNonBlockStep: every block of the box, and of those the ones that were asked for.
            const Volume blocks{
                v.size_x * v.step_x, v.size_y * v.step_y, v.size_z * v.step_z, v.min_x, v.min_y, v.min_z, 1, 1, 1};
            float* all = scratch_.take(blocks.size());
            interpolate_blocks(n, all, blocks);
            for (i32 z = 0; z < v.size_z; ++z)
                for (i32 x = 0; x < v.size_x; ++x)
                    for (i32 y = 0; y < v.size_y; ++y)
                        out[v.index(x, y, z)] = all[blocks.index(x * v.step_x, y * v.step_y, z * v.step_z)];
            break;
        }
        case Op::kSpline: {
            float* few[kFew] = {};
            std::vector<float*> many(n.count <= kFew ? 0 : n.count);
            BufferInput in{*this, &wg::kSplineCoordinates[n.i0], v, n.count <= kFew ? few : many.data(), 0};
            for (u32 i = 0; i < size; ++i) {
                in.index = i;
                out[i] = spline(n.list, in);
            }
            break;
        }
        case Op::kFindTopSurface: {
            DCHECK(v.size_y == 1);
            volume(n.b, out, v);
            const i64 lower = n.i0, cell = n.i1;
            i64 top = lower;
            for (u32 i = 0; i < size; ++i) top = std::max<i64>(top, top_of(n, out[i]));
            if (!noises_.bounds().same_either_way(n.a) || top - lower >= kMostProbes * cell) {
                u32 index = 0;
                for (i32 z = 0; z < v.size_z; ++z)
                    for (i32 x = 0; x < v.size_x; ++x, ++index)
                        out[index] = static_cast<float>(find_surface_from(n, v.block_x(x), v.block_z(z), out[index]));
                break;
            }
            // Vanilla goes down each column a value at a time (find_surface_from). Of a density whose values are a volume's, the
            // columns are sampled as one - down from the highest place any of them begins at, some way at a time.
            constexpr i32 kAtOnce = 8;
            i32* const from = reinterpret_cast<i32*>(scratch_.take(size));
            u32 left = 0;
            for (u32 i = 0; i < size; ++i) {
                const i32 begin = top_of(n, out[i]);
                from[i] = begin <= lower ? kFound : begin;
                left += from[i] != kFound;
                out[i] = static_cast<float>(lower);
            }
            float* const density = scratch_.take(size * kAtOnce);
            for (i64 high = top; left != 0 && high >= lower;) {
                const i32 levels = static_cast<i32>(std::min((high - lower) / cell + 1, i64{kAtOnce}));
                const i64 low = high - (levels - 1) * cell;
                const Volume part{v.size_x, levels, v.size_z, v.min_x, static_cast<i32>(low), v.min_z, v.step_x, n.i1, v.step_z};
                volume(n.a, density, part);
                for (u32 i = 0; i < size; ++i) {
                    if (from[i] < low) continue;  // (found, or it begins further down)
                    for (i64 y = std::min(i64{from[i]}, high); y >= low; y -= cell)
                        if (density[i * static_cast<u32>(levels) + static_cast<u32>((y - low) / cell)] > 0.0f) {
                            out[i] = static_cast<float>(y);
                            from[i] = kFound;
                            --left;
                            break;
                        }
                }
                high = low - cell;
            }
            break;
        }
        case Op::kBlendDensity: volume(n.a, out, v); break;
        case Op::kContextBound:
            if (n.i0 == wg::kContextBeardifier && beard_)
                beard_->volume(out, v);
            else
                volume(n.a, out, v);
            break;
        case Op::kCache: cached_volume(static_cast<u32>(n.i0), n.a, out, v); break;
    }
    scratch_.release(mark);
}

}  // namespace worldgen
