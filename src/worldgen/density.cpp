// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/density.hpp"

#include <cstdlib>
#include <limits>

#include "worldgen/beard.hpp"
#include "worldgen/bounds.hpp"
#include "worldgen/functions.hpp"
#include "worldgen/jmath.hpp"
#include "worldgen/upscale.hpp"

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
    if (std::isnan(input)) return std::numeric_limits<float>::quiet_NaN();
    const i32 last = sp.points - 1;
    if (!(input > points[0].location)) return linear_extend(input, points[0], height(points[0]));
    if (!(input < points[last].location)) return linear_extend(input, points[last], height(points[last]));
    i32 start = 0;
    while (start + 2 <= last && input >= points[start + 1].location) ++start;
    const wg::SplinePoint& p1 = points[start];
    const wg::SplinePoint& p2 = points[start + 1];
    const float y1 = height(p1);
    const float y2 = height(p2);
    const float dx = p2.location - p1.location, dy = y2 - y1;
    const float t = (input - p1.location) / dx;
    const float a = p1.derivative * dx - dy;
    const float b = -p2.derivative * dx + dy;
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
        case Op::kUpscale: return upscaled_value(n, x, y, z);
        case Op::kUpscaleNearest:
            return value(n.a, floor_div(x, n.i0) * n.i0, floor_div(y, n.i1) * n.i1, floor_div(z, n.i2) * n.i2);
        case Op::kDomainWarp: {
            const i32 dx = java_int(static_cast<double>(value(n.b, x, y, z)));
            const i32 dy = java_int(static_cast<double>(value(n.c, x, y, z)));
            const i32 dz = java_int(static_cast<double>(value(n.list, x, y, z)));
            return value(n.a, java_add(x, dx), java_add(y, dy), java_add(z, dz));
        }
        case Op::kDomainWarpFlat: {
            const i32 dx = java_int(static_cast<double>(value(n.b, x, y, z)));
            const i32 dz = java_int(static_cast<double>(value(n.c, x, y, z)));
            return value(n.a, java_add(x, dx), 0, java_add(z, dz));
        }
        case Op::kDomainWarpConst: return value(n.a, java_add(x, n.i0), java_add(y, n.i1), java_add(z, n.i2));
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

// UpscaleFunction.Sampler.sampleValue: on a corner of the cells the input itself, elsewhere the samples around, each axis by its
// weights (PolymorphicUpscaler.upscaleValue) - which up a column is not how a volume has it.
float Sampler::upscaled_value(const Node& n, i32 x, i32 y, i32 z) {
    const Upscale mx = upscale_of(n.list, 0), my = upscale_of(n.list, 1), mz = upscale_of(n.list, 2);
    const i32 in_x = floor_mod(x, n.i0), in_y = floor_mod(y, n.i1), in_z = floor_mod(z, n.i2);
    if (in_x == 0 && exact_on_corner(mx) && in_y == 0 && exact_on_corner(my) && in_z == 0 && exact_on_corner(mz))
        return value(n.a, x, y, z);
    const i32 nx = sample_count(mx), ny = sample_count(my), nz = sample_count(mz);
    const Volume v{nx,
                   ny,
                   nz,
                   x - in_x - samples_before(mx) * n.i0,
                   y - in_y - samples_before(my) * n.i1,
                   z - in_z - samples_before(mz) * n.i2,
                   n.i0,
                   n.i1,
                   n.i2};
    const Scratch::Mark mark = scratch_.mark();
    float* const in = scratch_.take(64);
    volume(n.a, in, v);
    const auto weights = [](Upscale mode, i32 at, i32 cell) {
        return upscale_weights(mode, static_cast<float>(at) / static_cast<float>(cell));
    };
    const UpscaleWeights wx = weights(mx, in_x, n.i0), wy = weights(my, in_y, n.i1), wz = weights(mz, in_z, n.i2);
    float along_z[4], along_y[4];
    for (i32 iy = 0; iy < ny; ++iy) {
        for (i32 iz = 0; iz < nz; ++iz) along_z[iz] = upscaled(wx, nx, in + v.index(0, iy, iz), static_cast<u32>(ny));
        along_y[iy] = upscaled(wz, nz, along_z, 1);
    }
    scratch_.release(mark);
    return upscaled(wy, ny, along_y, 1);
}

// UpscaleFunction.Sampler.sampleVolume
void Sampler::upscaled_volume(const Node& n, float* out, const Volume& v) {
    const Upscale mx = upscale_of(n.list, 0), my = upscale_of(n.list, 1), mz = upscale_of(n.list, 2);
    UpscalePlan x, y, z;
    if (!x.make(mx, n.i0, v.min_x, v.size_x, v.step_x) || !y.make(my, n.i1, v.min_y, v.size_y, v.step_y) ||
        !z.make(mz, n.i2, v.min_z, v.size_z, v.step_z)) {
        // sampleAndUpscaleFallback: every block of the box, and of those the ones that were asked for.
        const Volume blocks{(v.size_x - 1) * v.step_x + 1,
                            (v.size_y - 1) * v.step_y + 1,
                            (v.size_z - 1) * v.step_z + 1,
                            v.min_x,
                            v.min_y,
                            v.min_z,
                            1,
                            1,
                            1};
        const Scratch::Mark mark = scratch_.mark();
        float* const all = scratch_.take(blocks.size());
        upscaled_volume(n, all, blocks);
        for (i32 iz = 0; iz < v.size_z; ++iz)
            for (i32 ix = 0; ix < v.size_x; ++ix)
                for (i32 iy = 0; iy < v.size_y; ++iy)
                    out[v.index(ix, iy, iz)] = all[blocks.index(ix * v.step_x, iy * v.step_y, iz * v.step_z)];
        scratch_.release(mark);
        return;
    }
    if (x.aligned && y.aligned && z.aligned) return volume(n.a, out, v);  // (nothing but corners)
    const Volume cells{x.samples, y.samples, z.samples, x.min_block, y.min_block, z.min_block, x.step, y.step, z.step};
    const Scratch::Mark mark = scratch_.mark();
    float* const corner = scratch_.take(cells.size());
    volume(n.a, corner, cells);

    // PolymorphicUpscaler.doUpscale. (A sample that would lie behind the last is the last.)
    const UpscaleTable wx(x.mode, x.cell), wy(y.mode, y.cell), wz(z.mode, z.cell);
    const i32 nx = sample_count(x.mode), ny = sample_count(y.mode), nz = sample_count(z.mode);
    const float y_inv = 1.0f / static_cast<float>(y.cell), z_inv = 1.0f / static_cast<float>(z.cell);
    // Which blocks of a cell are asked for (fillCell): from .. to of them.
    struct Part {
        i32 from, to;
    };
    const auto part = [](const UpscalePlan& p, i32 out_at, i32 size) {
        return p.cell == 1 ? Part{0, 0} : Part{std::max(0, -out_at), std::min(p.cell, size - out_at) - 1};
    };
    for (i32 cz = 0; cz < z.cells; ++cz) {
        const i32 oz = z.min_out + cz * z.cell;
        const Part in_z = part(z, oz, v.size_z);
        for (i32 cx = 0; cx < x.cells; ++cx) {
            const i32 ox = x.min_out + cx * x.cell;
            const Part in_x = part(x, ox, v.size_x);
            for (i32 cy = 0; cy < y.cells; ++cy) {
                const i32 oy = y.min_out + cy * y.cell;
                const Part in_y = part(y, oy, v.size_y);
                float samples[64];  // by (z * ny + y) * nx + x
                for (i32 iz = 0; iz < nz; ++iz)
                    for (i32 iy = 0; iy < ny; ++iy)
                        for (i32 ix = 0; ix < nx; ++ix)
                            samples[(iz * ny + iy) * nx + ix] =
                                corner[cells.index(std::min(cx + ix, x.samples - 1), std::min(cy + iy, y.samples - 1),
                                                   std::min(cz + iz, z.samples - 1))];
                for (i32 bx = in_x.from; bx <= in_x.to; ++bx) {
                    float sheet[16];  // by y * nz + z
                    for (i32 iy = 0; iy < ny; ++iy)
                        for (i32 iz = 0; iz < nz; ++iz)
                            sheet[iy * nz + iz] = upscaled(wx.at[bx], nx, &samples[(iz * ny + iy) * nx], 1);
                    for (i32 bz = in_z.from; bz <= in_z.to; ++bz) {
                        float column[4];
                        if (z.mode == Upscale::kLinear && y.mode == Upscale::kNearest)  // (fillCellZy: this one in steps)
                            column[0] = sheet[0] + (sheet[1] - sheet[0]) * z_inv * static_cast<float>(bz);
                        else
                            for (i32 iy = 0; iy < ny; ++iy) column[iy] = upscaled(wz.at[bz], nz, &sheet[iy * nz], 1);
                        float* const to = out + v.index(ox + bx, 0, oz + bz) + oy;  // (a cell may begin below the volume)
                        if (y.mode == Upscale::kNearest) {
                            for (i32 by = in_y.from; by <= in_y.to; ++by) to[by] = column[0];
                        } else if (y.mode == Upscale::kLinear) {
                            const float step = (column[1] - column[0]) * y_inv;
                            for (i32 by = in_y.from; by <= in_y.to; ++by) to[by] = column[0] + step * static_cast<float>(by);
                        } else {
                            for (i32 by = in_y.from; by <= in_y.to; ++by) to[by] = upscaled(wy.at[by], ny, column, 1);
                        }
                    }
                }
            }
        }
    }
    scratch_.release(mark);
}

// DomainWarpFunction.Sampler and FlatXzSampler: another place for each block. What they come to is sampled as one box of blocks,
// where that is no more than sixteen times what is asked for (shouldSampleNaively), else one by one.
void Sampler::warped_volume(const Node& n, float* out, const Volume& v) {
    const bool flat = n.op == Op::kDomainWarpFlat;
    const u32 size = v.size(), axes = flat ? 2 : 3;
    const Scratch::Mark mark = scratch_.mark();
    i32* const at[3] = {reinterpret_cast<i32*>(scratch_.take(size)), reinterpret_cast<i32*>(scratch_.take(size)),
                        flat ? nullptr : reinterpret_cast<i32*>(scratch_.take(size))};
    i32 least[3] = {INT32_MAX, INT32_MAX, flat ? 0 : INT32_MAX}, most[3] = {INT32_MIN, INT32_MIN, flat ? 0 : INT32_MIN};
    const u32 by[3] = {n.b, flat ? n.c : n.list, n.c};  // x, z, y
    // (In vanilla's order: x, then y, then z.)
    for (const u32 axis : {0u, 2u, 1u}) {
        if (axis >= axes) continue;
        volume(by[axis], out, v);
        for (i32 iz = 0; iz < v.size_z; ++iz)
            for (i32 ix = 0; ix < v.size_x; ++ix)
                for (i32 iy = 0; iy < v.size_y; ++iy) {
                    const u32 i = v.index(ix, iy, iz);
                    const i32 from = axis == 0 ? v.block_x(ix) : axis == 1 ? v.block_z(iz) : v.block_y(iy);
                    const i32 to = java_add(from, java_int(static_cast<double>(out[i])));
                    at[axis][i] = to;
                    least[axis] = std::min(least[axis], to), most[axis] = std::max(most[axis], to);
                }
    }
    // (The sides of the box are an int's in vanilla, and what runs over an int on the way there is no box.)
    const i32 wide = java_add(java_sub(most[0], least[0]), 1), deep = java_add(java_sub(most[1], least[1]), 1),
              high = java_add(java_sub(most[2], least[2]), 1);
    i64 count = 0;
    const bool counted =
        !__builtin_mul_overflow(i64{wide}, i64{high}, &count) && !__builtin_mul_overflow(count, i64{deep}, &count);
    if (!counted || count > INT32_MAX || count > i64{size} * 16 || wide <= 0 || deep <= 0 || high <= 0) {
        for (i32 ix = 0; ix < v.size_x; ++ix)
            for (i32 iz = 0; iz < v.size_z; ++iz)
                for (i32 iy = 0; iy < v.size_y; ++iy) {
                    const u32 i = v.index(ix, iy, iz);
                    out[i] = value(n.a, at[0][i], flat ? 0 : at[2][i], at[1][i]);
                }
    } else {
        const Volume box{wide, high, deep, least[0], flat ? 0 : least[2], least[1], 1, 1, 1};
        float* const in = scratch_.take(box.size());
        volume(n.a, in, box);
        for (u32 i = 0; i < size; ++i)
            out[i] = in[box.index(at[0][i] - least[0], flat ? 0 : at[2][i] - least[2], at[1][i] - least[1])];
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
        case Op::kRangeChoice: {
            // (The side of the first place over the whole volume, and the other once a place has it.)
            float* const in = scratch_.take(size);
            volume(n.a, in, v);
            const auto within = [&](float at) { return at >= n.f0 && at < n.f1; };
            const bool first = within(in[0]);
            volume(first ? n.b : n.c, out, v);
            bool all = true;
            for (u32 i = 1; i < size; ++i) all &= within(in[i]) == first;
            if (all) break;
            float* const other = scratch_.take(size);
            volume(first ? n.c : n.b, other, v);
            for (u32 i = 0; i < size; ++i)
                if (within(in[i]) != first) out[i] = other[i];
            break;
        }
        case Op::kIntervalSelect: {
            // (Each over the whole volume, once a place has it: in the order they are come upon.)
            float* const in = scratch_.take(size);
            volume(n.a, in, v);
            float* few[kFew] = {};
            std::vector<float*> many(n.count <= kFew ? 0 : n.count);
            float** const buffers = n.count <= kFew ? few : many.data();
            for (i32 x = 0; x < v.size_x; ++x)
                for (i32 z = 0; z < v.size_z; ++z)
                    for (u32 i = v.index(x, 0, z), end = i + static_cast<u32>(v.size_y); i < end; ++i) {
                        const u32 which = select_index(n, in[i]);
                        if (UNLIKELY(!buffers[which])) {
                            buffers[which] = scratch_.take(size);
                            volume(wg::kSelect[n.list + which], buffers[which], v);
                        }
                        out[i] = buffers[which][i];
                    }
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
        case Op::kUpscale: upscaled_volume(n, out, v); break;
        case Op::kUpscaleNearest: {
            // NearestNeighborSampler: the sample of the cell each place lies in.
            const auto fits = [](i32 count, i32 apart, i32 min, i32 cell) {  // DensityVolume.fitsOnGrid
                return (count == 1 || apart % cell == 0) && floor_mod(min, cell) == 0;
            };
            if (fits(v.size_x, v.step_x, v.min_x, n.i0) && fits(v.size_y, v.step_y, v.min_y, n.i1) &&
                fits(v.size_z, v.step_z, v.min_z, n.i2)) {
                volume(n.a, out, v);
                break;
            }
            const i32 x0 = floor_div(v.min_x, n.i0), y0 = floor_div(v.min_y, n.i1), z0 = floor_div(v.min_z, n.i2);
            const Volume cells{floor_div(v.block_x(v.size_x - 1), n.i0) - x0 + 1,
                               floor_div(v.block_y(v.size_y - 1), n.i1) - y0 + 1,
                               floor_div(v.block_z(v.size_z - 1), n.i2) - z0 + 1,
                               x0 * n.i0,
                               y0 * n.i1,
                               z0 * n.i2,
                               n.i0,
                               n.i1,
                               n.i2};
            float* const in = scratch_.take(cells.size());
            volume(n.a, in, cells);
            for (i32 z = 0; z < v.size_z; ++z)
                for (i32 x = 0; x < v.size_x; ++x) {
                    const float* const from =
                        in + cells.index(floor_div(v.block_x(x), n.i0) - x0, 0, floor_div(v.block_z(z), n.i2) - z0);
                    float* const to = out + v.index(x, 0, z);
                    for (i32 y = 0; y < v.size_y; ++y) to[y] = from[floor_div(v.block_y(y), n.i1) - y0];
                }
            break;
        }
        case Op::kDomainWarp:
        case Op::kDomainWarpFlat: warped_volume(n, out, v); break;
        case Op::kDomainWarpConst:
            volume(n.a, out,
                   Volume{v.size_x, v.size_y, v.size_z, java_add(v.min_x, n.i0), java_add(v.min_y, n.i1), java_add(v.min_z, n.i2),
                          v.step_x, v.step_y, v.step_z});
            break;
        case Op::kSpline: {
            float* few[kFew] = {};
            std::vector<float*> many(n.count <= kFew ? 0 : n.count);
            BufferInput in{*this, &wg::kSplineCoordinates[n.i0], v, n.count <= kFew ? few : many.data(), 0};
            // (In vanilla's order of places, for a coordinate is sampled once the first of them asks for it.)
            for (i32 x = 0; x < v.size_x; ++x)
                for (i32 z = 0; z < v.size_z; ++z)
                    for (u32 i = v.index(x, 0, z), end = i + static_cast<u32>(v.size_y); i < end; ++i) {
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
                for (i32 x = 0; x < v.size_x; ++x)
                    for (i32 z = 0; z < v.size_z; ++z) {
                        float& at = out[v.index(x, 0, z)];
                        at = static_cast<float>(find_surface_from(n, v.block_x(x), v.block_z(z), at));
                    }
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
