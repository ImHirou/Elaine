// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/beard.hpp"

#include <immintrin.h>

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

// What a piece adds to a block that is so far from its box along x and along z.
ALWAYS_INLINE float Beard::rigid_part(const Rigid& rigid, i32 dx, i32 y, i32 dz) {
    const Box& box = rigid.box;
    const i32 ground_y = box.y0 + rigid.ground_delta;
    const i32 to_ground = y - ground_y;
    switch (rigid.adjustment) {
        case kNone: break;
        case kBury: return bury(static_cast<float>(dx), static_cast<float>(to_ground) / 2.0f, static_cast<float>(dz));
        case kBeardThin: return beard(dx, to_ground, dz, to_ground) * 0.8f;
        case kBeardBox: return beard(dx, std::max(0, std::max(ground_y - y, y - box.y1)), dz, to_ground) * 0.8f;
        case kEncapsulate: {
            const i32 dy = std::max(0, std::max(box.y0 - y, y - box.y1));
            return bury(static_cast<float>(dx) / 2.0f, static_cast<float>(dy) / 2.0f, static_cast<float>(dz) / 2.0f) * 0.8f;
        }
    }
    return 0.0f;
}

ALWAYS_INLINE float Beard::junction_part(const Junction& junction, i32 x, i32 y, i32 z) {
    const i32 dx = x - junction.x, dy = y - junction.ground_y, dz = z - junction.z;
    return beard(dx, dy, dz, dy) * 0.4f;
}

float Beard::unchecked(i32 x, i32 y, i32 z) const {
    float value = 0.0f;
    for (const Rigid& rigid : rigids_) {
        const Box& box = rigid.box;
        value = value + rigid_part(rigid, std::max(0, std::max(box.x0 - x, x - box.x1)), y,
                                   std::max(0, std::max(box.z0 - z, z - box.z1)));
    }
    for (const Junction& junction : junctions_) value = value + junction_part(junction, x, y, z);
    return value;
}

void Beard::parts(const Box& box, std::vector<Part>& out) const {
    out.clear();
    if (!any_) return;
    const auto take = [&](const Box& reach, usize index, bool junction) {
        if (reach.intersects(box)) out.push_back({reach, static_cast<u32>(index), junction});
    };
    // How far each adds anything: `bury` within six blocks - of half the way, where the way is halved -, `beard` as far as its
    // kernel goes, which is from twelve before to eleven behind.
    for (usize i = 0; i < rigids_.size(); ++i) {
        const Rigid& rigid = rigids_[i];
        const Box& b = rigid.box;
        const i32 ground_y = b.y0 + rigid.ground_delta;
        switch (rigid.adjustment) {
            case kNone: break;
            case kBury: take({b.x0 - 5, ground_y - 11, b.z0 - 5, b.x1 + 5, ground_y + 11, b.z1 + 5}, i, false); break;
            case kBeardThin: take({b.x0 - 11, ground_y - 12, b.z0 - 11, b.x1 + 11, ground_y + 11, b.z1 + 11}, i, false); break;
            case kBeardBox:
                take({b.x0 - 11, ground_y - 11, b.z0 - 11, b.x1 + 11, std::max(b.y1, ground_y) + 11, b.z1 + 11}, i, false);
                break;
            case kEncapsulate: take(b.inflated(11), i, false); break;
        }
    }
    for (usize i = 0; i < junctions_.size(); ++i) {
        const Junction& j = junctions_[i];
        take({j.x - 12, j.ground_y - 12, j.z - 12, j.x + 11, j.ground_y + 11, j.z + 11}, i, true);
    }
}

namespace {

// What a piece on thin ground and what a joint add, by how far a block is from them: the same for each there is, and most
// of what a village is made of. A row of blocks along x lies in one row here, with noughts beyond its ends.
struct BeardTables {
    static constexpr i32 kPad = 16;
    alignas(32) float thin[kKernelRadius][kKernelSize][16];                     // by dz (0 ..), dy + 12, dx (0 .. 11)
    alignas(32) float joint[kKernelSize][kKernelSize][kKernelSize + 2 * kPad];  // by dz + 12, dy + 12, dx + 12 + kPad

    BeardTables() {
        for (i32 dz = 0; dz < kKernelRadius; ++dz)
            for (i32 dy = -kKernelRadius; dy < kKernelRadius; ++dy)
                for (i32 dx = 0; dx < 16; ++dx) thin[dz][dy + kKernelRadius][dx] = beard(dx, dy, dz, dy) * 0.8f;
        for (i32 dz = -kKernelRadius; dz < kKernelRadius; ++dz)
            for (i32 dy = -kKernelRadius; dy < kKernelRadius; ++dy)
                for (i32 at = 0; at < kKernelSize + 2 * kPad; ++at)
                    joint[dz + kKernelRadius][dy + kKernelRadius][at] = beard(at - kPad - kKernelRadius, dy, dz, dy) * 0.4f;
    }
};

}  // namespace

void Beard::add_parts(const std::vector<Part>& parts, i32 x0, i32 y0, i32 z0, i32 size_y, float* sums) const {
    static const BeardTables tables;
    const auto add = [](float* to, __m256 what) { _mm256_store_ps(to, _mm256_add_ps(_mm256_load_ps(to), what)); };
    for (const Part& part : parts) {
        const i32 from_y = std::max(part.reach.y0, y0), to_y = std::min(part.reach.y1, y0 + size_y - 1);
        const i32 from_z = std::max(part.reach.z0, z0), to_z = std::min(part.reach.z1, z0 + 15);
        const auto row = [&](i32 y, i32 z) { return &sums[(y - y0) << 8 | (z - z0) << 4]; };
        if (part.junction) {
            const Junction& j = junctions_[part.index];
            const i32 at = std::clamp(x0 - j.x + kKernelRadius + BeardTables::kPad, 0, kKernelSize + BeardTables::kPad);
            for (i32 y = from_y; y <= to_y; ++y)
                for (i32 z = from_z; z <= to_z; ++z) {
                    const float* const of = tables.joint[z - j.z + kKernelRadius][y - j.ground_y + kKernelRadius] + at;
                    add(row(y, z), _mm256_loadu_ps(of));
                    add(row(y, z) + 8, _mm256_loadu_ps(of + 8));
                }
            continue;
        }
        const Rigid& rigid = rigids_[part.index];
        const Box& box = rigid.box;
        // How far from the box each block of a row is, along x: 12 and more is as far as nothing is added from.
        alignas(32) i32 away[16];
        for (i32 x = 0; x < 16; ++x) away[x] = std::min(15, std::max(0, std::max(box.x0 - (x0 + x), x0 + x - box.x1)));
        const __m256i near = _mm256_load_si256(reinterpret_cast<const __m256i*>(away));
        const __m256i far = _mm256_load_si256(reinterpret_cast<const __m256i*>(away + 8));
        const auto add_row = [&](float* to, const float* of) {
            const __m256 low = _mm256_load_ps(of), high = _mm256_load_ps(of + 8);
            const auto pick = [&](__m256i at) {
                return _mm256_blendv_ps(_mm256_permutevar8x32_ps(low, at), _mm256_permutevar8x32_ps(high, at),
                                        _mm256_castsi256_ps(_mm256_slli_epi32(at, 28)));
            };
            add(to, pick(near));
            add(to + 8, pick(far));
        };
        const i32 ground_y = box.y0 + rigid.ground_delta;
        for (i32 z = from_z; z <= to_z; ++z) {
            const i32 dz = std::max(0, std::max(box.z0 - z, z - box.z1));
            for (i32 y = from_y; y <= to_y; ++y) {
                if (rigid.adjustment == kBeardThin) {
                    add_row(row(y, z), tables.thin[dz][y - ground_y + kKernelRadius]);
                    continue;
                }
                alignas(32) float of[16] = {};
                for (i32 dx = 0; dx < kKernelRadius; ++dx) of[dx] = rigid_part(rigid, dx, y, dz);
                add_row(row(y, z), of);
            }
        }
    }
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
