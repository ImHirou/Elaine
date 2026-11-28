// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/beard.hpp"

#include <algorithm>
#include <cmath>

#include "proto/gen/current.hpp"
#include "worldgen/mth.hpp"

#include PROTO_GEN_WORLDGEN_BEARD_HPP

namespace worldgen {

namespace st = proto::gen::worldgen::structure;

namespace {

constexpr i32 kKernelRadius = 12, kKernelSize = 24;
static_assert(sizeof st::kBeardKernel == kKernelSize * kKernelSize * kKernelSize * sizeof(float));

// Mth.lengthSquared(float, float, float)
ALWAYS_INLINE float length_squared(float x, float y, float z) { return x * x + y * y + z * z; }

// Mth.fastInvSqrt(double)
ALWAYS_INLINE double fast_inv_sqrt(double x) {
    const double half = 0.5 * x;
    x = __builtin_bit_cast(double, 6910469410427058090LL - (__builtin_bit_cast(i64, x) >> 1));
    return x * (1.5 - half * x * x);
}

// Beardifier.getBuryContribution
ALWAYS_INLINE float bury(float dx, float dy, float dz) {
    const float distance_sq = length_squared(dx, dy, dz);
    if (!(distance_sq < 36.0f)) return 0.0f;
    return 1.0f - static_cast<float>(std::sqrt(static_cast<double>(distance_sq))) / 6.0f;  // (Mth.sqrt)
}

// Beardifier.getBeardContribution
ALWAYS_INLINE float beard(i32 dx, i32 dy, i32 dz, i32 y_to_ground) {
    const i32 xi = dx + kKernelRadius, yi = dy + kKernelRadius, zi = dz + kKernelRadius;
    if (static_cast<u32>(xi) >= static_cast<u32>(kKernelSize) || static_cast<u32>(yi) >= static_cast<u32>(kKernelSize) ||
        static_cast<u32>(zi) >= static_cast<u32>(kKernelSize))
        return 0.0f;
    const float dy_with_offset = static_cast<float>(y_to_ground) + 0.5f;
    const float distance_sq = length_squared(static_cast<float>(dx), dy_with_offset, static_cast<float>(dz));
    const float value = -dy_with_offset * static_cast<float>(fast_inv_sqrt(static_cast<double>(distance_sq / 2.0f))) / 2.0f;
    return value * load_le<float>(st::kBeardKernel + 4 * (zi * kKernelSize * kKernelSize + xi * kKernelSize + yi));
}

}  // namespace

const unsigned char* beard_kernel() { return st::kBeardKernel; }

void Beard::reach(const Box& box) {
    const Box wide = box.inflated(24);
    if (any_) {
        affected_.take_in(wide);
    } else {
        affected_ = wide;
        any_ = true;
    }
}

void Beard::add(const Box& box, Adjustment adjustment, i32 ground_delta) {
    rigids_.push_back({box, adjustment, ground_delta});
    reach(box);
}

void Beard::add_junction(i32 x, i32 ground_y, i32 z) {
    junctions_.push_back({x, ground_y, z});
    reach({x, ground_y, z, x, ground_y, z});
}

float Beard::unchecked(i32 x, i32 y, i32 z) const {
    float value = 0.0f;
    for (const Rigid& rigid : rigids_) {
        const Box& box = rigid.box;
        const i32 dx = std::max(0, std::max(box.x0 - x, x - box.x1));
        const i32 dz = std::max(0, std::max(box.z0 - z, z - box.z1));
        const i32 ground_y = box.y0 + rigid.ground_delta;
        const i32 to_ground = y - ground_y;
        i32 dy = 0;
        float part = 0.0f;
        switch (rigid.adjustment) {
            case kNone: break;
            case kBury:
                dy = to_ground;
                part = bury(static_cast<float>(dx), static_cast<float>(dy) / 2.0f, static_cast<float>(dz));
                break;
            case kBeardThin:
                dy = to_ground;
                part = beard(dx, dy, dz, to_ground) * 0.8f;
                break;
            case kBeardBox:
                dy = std::max(0, std::max(ground_y - y, y - box.y1));
                part = beard(dx, dy, dz, to_ground) * 0.8f;
                break;
            case kEncapsulate:
                dy = std::max(0, std::max(box.y0 - y, y - box.y1));
                part = bury(static_cast<float>(dx) / 2.0f, static_cast<float>(dy) / 2.0f, static_cast<float>(dz) / 2.0f) * 0.8f;
                break;
        }
        value = value + part;
    }
    for (const Junction& junction : junctions_) {
        const i32 dx = x - junction.x, dy = y - junction.ground_y, dz = z - junction.z;
        value = value + beard(dx, dy, dz, dy) * 0.4f;
    }
    return value;
}

float Beard::value(i32 x, i32 y, i32 z) const {
    if (!any_ || !affected_.contains(x, y, z)) return 0.0f;
    return unchecked(x, y, z);
}

void Beard::volume(float* out, const Volume& v) const {
    std::fill_n(out, v.size(), 0.0f);
    if (!any_) return;
    // DensityVolume.intersects: the volume's box is its points and what lies between them and the next.
    const Box of{v.min_x,
                 v.min_y,
                 v.min_z,
                 v.min_x + v.size_x * v.step_x - 1,
                 v.min_y + v.size_y * v.step_y - 1,
                 v.min_z + v.size_z * v.step_z - 1};
    if (!affected_.intersects(of)) return;
    const i32 min_x = floor_div(std::max(0, affected_.x0 - v.min_x), v.step_x);
    const i32 min_y = floor_div(std::max(0, affected_.y0 - v.min_y), v.step_y);
    const i32 min_z = floor_div(std::max(0, affected_.z0 - v.min_z), v.step_z);
    const i32 max_x = std::min(v.size_x - 1, floor_div(affected_.x1 - v.min_x, v.step_x));
    const i32 max_y = std::min(v.size_y - 1, floor_div(affected_.y1 - v.min_y, v.step_y));
    const i32 max_z = std::min(v.size_z - 1, floor_div(affected_.z1 - v.min_z, v.step_z));
    for (i32 z = min_z; z <= max_z; ++z) {
        const i32 block_z = v.block_z(z);
        for (i32 x = min_x; x <= max_x; ++x) {
            const i32 block_x = v.block_x(x);
            for (i32 y = min_y; y <= max_y; ++y) out[v.index(x, y, z)] = unchecked(block_x, v.block_y(y), block_z);
        }
    }
}

}  // namespace worldgen
