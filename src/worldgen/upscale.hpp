// SPDX-License-Identifier: GPL-3.0-or-later
// How a function that is sampled on the corners of cells fills what lies between them (net.minecraft.world.level.levelgen
// .densityfunction.op.upscale of the 26.4 jar: UpscaleFunction, Upscaler, PolymorphicUpscaler): by an axis' mode and the size
// of its cells, a weighted sum of the samples before and behind a place. Along x first, then z, then y.
#pragma once

#include <string_view>

#include "phys/mth.hpp"
#include "worldgen/mth.hpp"

namespace worldgen {

// UpscaleFunction.Mode. (What a kUpscale node has of its three axes is in its `list`: x | y << 3 | z << 6.)
enum class Upscale : u8 { kNearest, kLinear, kCosine, kCubic, kBSpline };
inline constexpr std::string_view kUpscaleNames[] = {"nearest_neighbor", "interpolate_linear", "interpolate_cosine",
                                                     "interpolate_cubic", "b_spline_cubic"};
inline constexpr i32 kMostUpscaled = 64;  // blocks of a cell, along an axis

ALWAYS_INLINE Upscale upscale_of(u16 list, u32 axis) { return static_cast<Upscale>(list >> (3 * axis) & 7); }
ALWAYS_INLINE i32 samples_before(Upscale mode) { return mode >= Upscale::kCubic ? 1 : 0; }
ALWAYS_INLINE i32 sample_count(Upscale mode) { return mode == Upscale::kNearest ? 1 : mode < Upscale::kCubic ? 2 : 4; }
// Whether a place that is a corner has the sample taken there, whatever lies about it.
ALWAYS_INLINE bool exact_on_corner(Upscale mode) { return mode != Upscale::kBSpline; }

// Upscaler.Coefficients: what the samples weigh (sample_count of them).
struct UpscaleWeights {
    float of[4];
};
inline UpscaleWeights upscale_weights(Upscale mode, float alpha) {
    const float square = alpha * alpha, cube = square * alpha;
    switch (mode) {
        case Upscale::kNearest: return {{1.0f, 0.0f, 0.0f, 0.0f}};
        case Upscale::kCosine:  // Ease.inOutSine
            alpha = -(phys::mth_cos(static_cast<double>(3.1415927f * alpha)) - 1.0f) / 2.0f;
            [[fallthrough]];
        case Upscale::kLinear: return {{1.0f - alpha, alpha, 0.0f, 0.0f}};
        case Upscale::kCubic:
            return {{-0.5f * cube + square - 0.5f * alpha, 1.5f * cube - 2.5f * square + 1.0f,
                     -1.5f * cube + 2.0f * square + 0.5f * alpha, 0.5f * cube - 0.5f * square}};
        case Upscale::kBSpline: {
            const float rest = 1.0f - alpha;
            return {{rest * rest * rest / 6.0f, (3.0f * cube - 6.0f * square + 4.0f) / 6.0f,
                     (-3.0f * cube + 3.0f * square + 3.0f * alpha + 1.0f) / 6.0f, cube / 6.0f}};
        }
    }
    return {};
}

// ...for each block of a cell (computeTable).
struct UpscaleTable {
    UpscaleWeights at[kMostUpscaled];

    UpscaleTable(Upscale mode, i32 cell) {
        for (i32 i = 0; i < cell; ++i) at[i] = upscale_weights(mode, static_cast<float>(i) / static_cast<float>(cell));
    }
};

// Upscaler.Coefficients.multiply: samples that lie `apart` floats from one another.
ALWAYS_INLINE float upscaled(const UpscaleWeights& w, i32 count, const float* samples, u32 apart) {
    if (count == 1) return samples[0];
    float sum = w.of[0] * samples[0] + w.of[1] * samples[apart];
    if (count == 4) sum = (sum + w.of[2] * samples[2 * apart]) + w.of[3] * samples[3 * apart];
    return sum;
}

// UpscaleFunction.Axis.planUpsample: how one axis of a volume is filled - which corners are sampled, and where the cells between
// them lie in what is asked for. False: the blocks that are asked for lie across the cells (a fallback fills every one).
struct UpscalePlan {
    Upscale mode;
    bool aligned;  // it asks for corners alone: `mode` is kNearest then, of cells of one
    i32 samples, min_block, step;
    i32 cells, min_out, cell;  // the cells; where the first begins, and how large each is: both in places of the volume

    bool make(Upscale how, i32 size, i32 min, i32 count, i32 apart) {
        if (count == 1) apart = size;
        const i32 max = min + (count - 1) * apart;
        const bool from = floor_mod(min, size) == 0, to = floor_mod(max, size) == 0, exact = exact_on_corner(how);
        if (apart % size == 0 && from && exact) {
            *this = {Upscale::kNearest, true, count, min, apart, count, 0, 1};
            return true;
        }
        if (size % apart != 0) return false;
        const i32 first = floor_div(min, size), last = floor_div(max, size), after = sample_count(how) - 1 - samples_before(how);
        const i32 first_sample = first - samples_before(how), last_sample = last + std::max(after - (exact && to ? 1 : 0), 0);
        const i32 before = first * size - min;
        i32 out = before, large = size;
        if (apart != 1 && count != 1) {
            if (before % apart != 0) return false;
            out = before / apart, large = size / apart;
        }
        *this = {how, false, last_sample - first_sample + 1, first_sample * size, size, last - first + 1, out, large};
        return true;
    }
};

}  // namespace worldgen
