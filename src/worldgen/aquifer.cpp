// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/aquifer.hpp"

#include <immintrin.h>

#include <limits>

#include "world/block.hpp"
#include "worldgen/terrain.hpp"

namespace worldgen {

namespace wg = proto::gen::worldgen;

namespace {

constexpr u16 kWater = wg::jar::kPresets[wg::preset::kOverworld].default_fluid;
constexpr i32 kWayBelowMinY = -32512;  // DimensionType.WAY_BELOW_MIN_Y: a level no block is under

// The grid of aquifer cells: 16 x 12 x 16 blocks, sampled from (-5, +1, -5) of a block.
constexpr i32 grid_xz(i32 block) { return block >> 4; }
constexpr i32 from_grid_xz(i32 grid, i32 offset) { return (grid << 4) + offset; }
constexpr i32 grid_y(i32 block) { return floor_div(block, 12); }
constexpr i32 from_grid_y(i32 grid, i32 offset) { return grid * 12 + offset; }

// So many blocks over the highest level around there is nothing but air (Aquifer::looked_at).
constexpr i32 kDryOver = 5;

// Aquifer.NoiseBasedAquifer.similarity: 1 where two points are equally far, 0 once the squares
// of their distances differ by 25.
constexpr double similarity(i32 distance1, i32 distance2) { return 1.0 - static_cast<double>(distance2 - distance1) / 25.0; }
constexpr double kFlowingUpdateSimilarity = similarity(10 * 10, 12 * 12);

// SURFACE_SAMPLING_OFFSETS_IN_CHUNKS: where around a point the surface is looked at, the point's
// own column first.
constexpr i32 kSurfaceOffsets[13][2] = {{0, 0},  {-2, -1}, {-1, -1}, {0, -1}, {1, -1}, {-3, 0}, {-2, 0},
                                        {-1, 0}, {1, 0},   {-2, 1},  {-1, 1}, {0, 1},  {1, 1}};

// Mth.clampedMap, Mth.map, of doubles
double inverse_lerp(double value, double min, double max) { return (value - min) / (max - min); }
double clamped_map(double value, double from_min, double from_max, double to_min, double to_max) {
    const double factor = inverse_lerp(value, from_min, from_max);
    return factor < 0.0 ? to_min : factor > 1.0 ? to_max : lerp(factor, to_min, to_max);
}
double map(double value, double from_min, double from_max, double to_min, double to_max) {
    return lerp(inverse_lerp(value, from_min, from_max), to_min, to_max);
}

}  // namespace

void AquiferCells::begin(const NoiseWorld& world, const Volume& volume) {
    if (!world.preset().aquifers) return;
    const i32 max_x = volume.min_x + volume.size_x * volume.step_x - 1, max_y = volume.min_y + volume.size_y * volume.step_y - 1;
    const i32 max_z = volume.min_z + volume.size_z * volume.step_z - 1;
    min_gx_ = grid_xz(volume.min_x - 5);
    const i32 max_gx = grid_xz(max_x - 5) + 1;
    size_gx_ = max_gx - min_gx_ + 1;
    min_gy_ = grid_y(volume.min_y + 1) - 1;
    size_gy_ = grid_y(max_y + 1) + 1 - min_gy_ + 1;
    min_gz_ = grid_xz(volume.min_z - 5);
    const i32 max_gz = grid_xz(max_z - 5) + 1;
    size_gz_ = max_gz - min_gz_ + 1;
    cells_.assign(static_cast<usize>(size_gx_ * size_gy_ * size_gz_), Cell{0, 0, 0, {0, 0}, false, false});
    // The surface is asked for at a point of a cell - in the ten blocks from its corner - and up to three chunks west, one
    // east, one north and south of it.
    surface_cx_ = min_gx_ - 3;
    surface_cz_ = min_gz_ - 1;
    surface_w_ = max_gx + 1 - surface_cx_ + 1;
    surface_h_ = max_gz + 1 - surface_cz_ + 1;
    surface_.resize(static_cast<usize>(surface_w_ * surface_h_) * 16);
    surface_known_.assign(static_cast<usize>(surface_w_ * surface_h_), 0);
    for (Around& a : around_) a.known = false;
}

Aquifer::Aquifer(Sampler& sampler, const NoiseWorld& world, const Volume& volume, AquiferCells& cells)
    : sampler_(sampler),
      cells_(cells),
      of_(world.preset().aquifer),
      random_(world.random(wg::random_name::kAquifer)),
      sea_level_(world.sea_level()),
      lava_below_(std::min(kLavaLevel, world.sea_level())),
      sea_(world.default_fluid()),
      lava_(wg::kLava),
      sea_is_water_(world::block_of(sea_) == world::block_of(kWater)),
      sea_is_lava_(world::block_of(sea_) == world::block_of(lava_)),
      plain_(!world.quick()) {
    lava_top_ = sea_is_lava_ ? std::max(lava_below_, sea_level_) : lava_below_;
    if (!world.preset().aquifers) {
        // Aquifer.createDisabled: every open place is above what a cell would be asked for.
        skip_above_y_ = vanilla_skips_above_ = std::numeric_limits<i32>::min();
        return;
    }
    // Above the highest surface - over the columns of the cells around the volume - there is nothing but what the sea is: no
    // cell is asked there.
    const i32 max_surface = max_surface_level(around(volume));
    skip_above_y_ = vanilla_skips_above_ = java_sub(java_add(java_mul(grid_y(java_add(max_surface, 8 + 12)) + 1, 12), 11), 1);
    if (UNLIKELY(plain_)) return;
    // That is some twenty blocks over it, by vanilla's reckoning. But no cell there holds water higher than the sea or the
    // surface over it, nor lava higher than the lowest of it stands under any sea (compute_fluid: a level is global_fluid's, or
    // no higher than the lowest surface around), and five blocks over the highest of the levels around there is nothing but air,
    // whoever is asked (looked_at).
    skip_above_y_ = std::min(skip_above_y_, std::max({sea_level_, kLavaLevel, max_surface}) + kDryOver - 1);
}

Volume Aquifer::around(const Volume& volume) {
    const auto along = [](i32 size, i32 min, i32 step, i32& count, i32& from) {
        const i32 first = from_grid_xz(grid_xz(min - 5), 0), last = from_grid_xz(grid_xz(min + size * step - 1 - 5) + 1, 9);
        from = first & ~3, count = (last >> 2) - (first >> 2) + 1;
    };
    Volume out{0, 1, 0, 0, 0, 0, 4, 1, 4};
    along(volume.size_x, volume.min_x, volume.step_x, out.size_x, out.min_x);
    along(volume.size_z, volume.min_z, volume.step_z, out.size_z, out.min_z);
    return out;
}

// The surface over the sixteen quart columns of a chunk.
void Aquifer::find_surface(i32 cx, i32 cz) {
    AquiferCells& c = cells_;
    const usize at = static_cast<usize>((cz - c.surface_cz_) * c.surface_w_ + (cx - c.surface_cx_));
    const Volume v{4, 1, 4, cx * 16, 0, cz * 16, 4, 1, 4};
    float buffer[16];
    sampler_.volume(of_.surface_level, buffer, v);
    for (u32 i = 0; i < 16; ++i) c.surface_[at * 16 + i] = java_floor(buffer[i]);
    c.surface_known_[at] = 0xFFFF;
}

// surfaceLevel: of a quart column.
i32 Aquifer::surface_level(i32 x, i32 z) {
    const i32 cx = x >> 4, cz = z >> 4;
    const i32 dx = cx - cells_.surface_cx_, dz = cz - cells_.surface_cz_;
    DCHECK(dx >= 0 && dz >= 0 && dx < cells_.surface_w_ && dz < cells_.surface_h_);
    const usize at = static_cast<usize>(dz * cells_.surface_w_ + dx);
    const u32 column = static_cast<u32>((z >> 2 & 3) * 4 + (x >> 2 & 3));
    if (UNLIKELY(!(cells_.surface_known_[at] >> column & 1))) {
        if (plain_) {
            cells_.surface_[at * 16 + column] = java_floor(sampler_.value(of_.surface_level, x & ~3, 0, z & ~3));
            cells_.surface_known_[at] |= static_cast<u16>(1u << column);
        } else {
            find_surface(cx, cz);
        }
    }
    return cells_.surface_[at * 16 + column];
}

// maxSurfaceLevel
i32 Aquifer::max_surface_level(const Volume& v) {
    if (UNLIKELY(plain_)) {
        // (All of them as one volume: the first that the chunk's context is asked for.)
        Scratch& scratch = sampler_.scratch();
        const Scratch::Mark mark = scratch.mark();
        float* const levels = scratch.take(v.size());
        sampler_.volume(of_.surface_level, levels, v);
        for (i32 z = 0; z < v.size_z; ++z)
            for (i32 x = 0; x < v.size_x; ++x) {
                const i32 bx = v.block_x(x), bz = v.block_z(z);
                const usize at =
                    static_cast<usize>(((bz >> 4) - cells_.surface_cz_) * cells_.surface_w_ + (bx >> 4) - cells_.surface_cx_);
                const u32 column = static_cast<u32>((bz >> 2 & 3) * 4 + (bx >> 2 & 3));
                cells_.surface_[at * 16 + column] = java_floor(levels[v.index(x, 0, z)]);
                cells_.surface_known_[at] |= static_cast<u16>(1u << column);
            }
        scratch.release(mark);
    }
    i32 max_y = std::numeric_limits<i32>::min();
    for (i32 z = 0; z < v.size_z; ++z)
        for (i32 x = 0; x < v.size_x; ++x) max_y = std::max(max_y, surface_level(v.block_x(x), v.block_z(z)));
    return max_y;
}

Aquifer::Cell& Aquifer::placed(u32 at, i32 gx, i32 gy, i32 gz) {
    Cell& c = cells_.cells_[at];
    if (!c.placed) {
        WorldRandom r = random_.at(gx, gy, gz);
        c.x = from_grid_xz(gx, r.next_int(10));
        c.y = from_grid_y(gy, r.next_int(9));
        c.z = from_grid_xz(gz, r.next_int(10));
        c.placed = true;
    }
    return c;
}

Aquifer::Around& Aquifer::around(i32 gx, i32 gy, i32 gz) {
    Around& a = cells_.around_[(gx & 1) | (gz & 1) << 1 | (gy & 3) << 2];
    if (LIKELY(a.known && a.gx == gx && a.gy == gy && a.gz == gz)) return a;
    a.gx = gx, a.gy = gy, a.gz = gz;
    a.known = true;
    a.asked = 0;
    u32 k = 0;
    for (i32 x1 = 0; x1 <= 1; ++x1)
        for (i32 y1 = -1; y1 <= 1; ++y1)
            for (i32 z1 = 0; z1 <= 1; ++z1, ++k) {
                a.cell[k] = cells_.index(gx + x1, gy + y1, gz + z1);
                const Cell& c = placed(a.cell[k], gx + x1, gy + y1, gz + z1);
                a.x[k] = static_cast<i16>(c.x - from_grid_xz(gx, 0));
                a.y[k] = static_cast<i16>(c.y - from_grid_y(gy, 0));
                a.z[k] = static_cast<i16>(c.z - from_grid_xz(gz, 0));
            }
    for (; k < 16; ++k) a.x[k] = a.y[k] = a.z[k] = 0;
    return a;
}

namespace {

// The points around a block by how far they are, the nearest first. Of two that are equally far the one that was looked at
// later comes before the other ("if (dist1 >= newDist)"): a point's number stands under its distance, turned about.
class ByDistance {
  public:
    // How far is less than 4096 squared blocks (20 along x and z, 22 along y): with four bits more, sixteen.
    ByDistance(__m256i x, __m256i y, __m256i z) {
        const __m256i d =
            _mm256_add_epi16(_mm256_add_epi16(_mm256_mullo_epi16(x, x), _mm256_mullo_epi16(y, y)), _mm256_mullo_epi16(z, z));
        const __m256i number = _mm256_setr_epi16(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, -1, -1, -1, -1);
        left_ = _mm256_or_si256(_mm256_slli_epi16(d, 4), number);
    }
    // The next: its number, and its distance.
    ALWAYS_INLINE u32 next(i32& distance) {
        const __m128i half = _mm_min_epu16(_mm256_castsi256_si128(left_), _mm256_extracti128_si256(left_, 1));
        const u32 least = static_cast<u32>(_mm_cvtsi128_si32(_mm_minpos_epu16(half))) & 0xFFFF;
        left_ = _mm256_or_si256(left_, _mm256_cmpeq_epi16(left_, _mm256_set1_epi16(static_cast<i16>(least))));
        distance = static_cast<i32>(least >> 4);
        return 15 - (least & 15);
    }

  private:
    __m256i left_;
};

}  // namespace

// Whether it is known what all twelve points hold. That takes the fluid of every one of them, where a block asks for that of
// two or three: they are not looked at before so many blocks have asked that it pays.
//
// Five blocks and more over the highest of their levels there is nothing but air: calculate_pressure gives less than -2 for any
// two of them there - `towards_middle` is how far the block's middle lies under the higher level -, and then no noise is added
// to it and no wall comes of it.
ALWAYS_INLINE bool Aquifer::looked_at(Around& a, u32 asks) {
    if (LIKELY(a.asked >= Around::kAsks)) return true;
    if (UNLIKELY(plain_)) return false;
    a.asked += asks;
    if (a.asked < Around::kAsks) return false;
    const FluidStatus& first = status(a.cell[0]);
    a.one = true;
    i32 highest = first.level;
    for (u32 k = 1; k < Around::kPoints; ++k) {
        const FluidStatus& s = status(a.cell[k]);
        a.one &= s == first;
        highest = std::max(highest, s.level);
    }
    a.dry_above = highest + kDryOver;
    return true;
}

u32 Aquifer::open_row(i32 x, i32 y, i32 z, i32 count) {
    if (y > skip_above_y_) return global_fluid(y).at(y);
    if (y < lava_top_) return lava_;  // (compute_substance: the global fluid is lava there)
    const i32 ay = grid_y(y + 1), az = grid_xz(z - 5), first = grid_xz(x - 5), last = grid_xz(x + count - 1 - 5);
    Around& a = around(first, ay, az);
    if (!looked_at(a, static_cast<u32>(count))) return kMixed;
    if (last != first) {
        Around& b = around(last, ay, az);
        if (!looked_at(b, static_cast<u32>(count))) return kMixed;
        if (y >= a.dry_above && y >= b.dry_above) return world::kAir;
        if (!b.one || !(status(b.cell[0]) == status(a.cell[0]))) return kMixed;
    } else if (y >= a.dry_above) {
        return world::kAir;
    }
    if (!a.one) return kMixed;
    const u16 fluid = status(a.cell[0]).at(y);
    return is_water(fluid) && y - 1 < lava_below_ ? kMixed : fluid;  // (over the lava it flows)
}

i32 Aquifer::cell_floor(i32 y) { return from_grid_y(grid_y(y + 1), -1); }

i32 Aquifer::air_from(i32 x, i32 y, i32 z) {
    // (Above the aquifers it is what the sea is.)
    if (y > skip_above_y_) return y >= sea_level_ ? std::max(skip_above_y_ + 1, sea_level_) : INT32_MAX;
    Around& a = around(grid_xz(x - 5), grid_y(y + 1), grid_xz(z - 5));
    return looked_at(a, 1) ? std::max(a.dry_above, lava_top_) : INT32_MAX;
}

u32 Aquifer::compute_substance(i32 x, i32 y, i32 z, double density) {
    if (density > 0.0) {
        should_schedule_ = false;
        return kSolid;
    }
    const FluidStatus global = global_fluid(y);
    if (y > skip_above_y_) {
        should_schedule_ = false;
        return global.at(y);
    }
    if (is_lava(global.at(y))) {
        should_schedule_ = false;
        return lava_;
    }
    const auto over_lava = [&](u16 fluid) { return is_water(fluid) && is_lava(global_fluid(y - 1).at(y - 1)); };
    // The four nearest of the twelve points around: two cells along x and z, three along y.
    const i32 ax = grid_xz(x - 5), ay = grid_y(y + 1), az = grid_xz(z - 5);
    Around& a = around(ax, ay, az);
    if (looked_at(a, 1)) {
        if (y >= a.dry_above) {
            should_schedule_ = false;  // (vanilla's may say otherwise, of air: whoever asks has a fluid to let flow)
            return world::kAir;
        }
        // Whichever is the nearest, it holds what the next one does: no wall stands between them, and nothing flows - but
        // what lies over the lava, where a second point is near.
        if (const u16 fluid = status(a.cell[0]).at(y); a.one && LIKELY(!over_lava(fluid))) {
            should_schedule_ = false;
            return fluid;
        }
    }
    const auto away = [](const i16* points, i32 from) {
        return _mm256_sub_epi16(_mm256_load_si256(reinterpret_cast<const __m256i*>(points)),
                                _mm256_set1_epi16(static_cast<i16>(from)));
    };
    ByDistance points(away(a.x, x - from_grid_xz(ax, 0)), away(a.y, y - from_grid_y(ay, 0)), away(a.z, z - from_grid_xz(az, 0)));
    i32 d1, d2, d3, d4;
    const u32 i1 = a.cell[points.next(d1)], i2 = a.cell[points.next(d2)];
    const FluidStatus s1 = status(i1);
    const double similarity12 = similarity(d1, d2);
    const u16 fluid = s1.at(y);
    if (similarity12 <= 0.0) {
        // One point is plainly the nearest: its fluid, which flows if the next one's differs.
        should_schedule_ = similarity12 >= kFlowingUpdateSimilarity && !(s1 == status(i2));
        return fluid;
    }
    if (over_lava(fluid)) {
        should_schedule_ = true;
        return fluid;
    }
    double barrier_noise = std::numeric_limits<double>::quiet_NaN();
    const FluidStatus s2 = status(i2);
    const double barrier12 = similarity12 * calculate_pressure(x, y, z, barrier_noise, s1, s2);
    if (density + barrier12 > 0.0) {
        should_schedule_ = false;
        return kSolid;
    }
    const FluidStatus s3 = status(a.cell[points.next(d3)]);
    const double similarity13 = similarity(d1, d3);
    if (similarity13 > 0.0) {
        const double barrier13 = (similarity12 * similarity13) * calculate_pressure(x, y, z, barrier_noise, s1, s3);
        if (density + barrier13 > 0.0) {
            should_schedule_ = false;
            return kSolid;
        }
    }
    const double similarity23 = similarity(d2, d3);
    if (similarity23 > 0.0) {
        const double barrier23 = (similarity12 * similarity23) * calculate_pressure(x, y, z, barrier_noise, s2, s3);
        if (density + barrier23 > 0.0) {
            should_schedule_ = false;
            return kSolid;
        }
    }
    const bool may_flow12 = !(s1 == s2);
    const bool may_flow23 = similarity23 >= kFlowingUpdateSimilarity && !(s2 == s3);
    const bool may_flow13 = similarity13 >= kFlowingUpdateSimilarity && !(s1 == s3);
    if (may_flow12 || may_flow23 || may_flow13) {
        should_schedule_ = true;
    } else {
        const u32 i4 = a.cell[points.next(d4)];
        should_schedule_ =
            similarity13 >= kFlowingUpdateSimilarity && similarity(d1, d4) >= kFlowingUpdateSimilarity && !(s1 == status(i4));
    }
    return fluid;
}

// getAquiferStatus: a cell's fluid, worked out once - at the cell's point.
const FluidStatus& Aquifer::status(u32 at) {
    Cell& c = cells_.cells_[at];
    if (!c.filled) {
        c.status = compute_fluid(c.x, c.y, c.z);
        c.filled = true;
    }
    return c.status;
}

FluidStatus Aquifer::compute_fluid(i32 x, i32 y, i32 z) {
    const FluidStatus global = global_fluid(y);
    i32 lowest_surface = INT32_MAX;
    const i32 top = y + 12, bottom = y - 12;
    bool center_under_global = false;
    for (const i32* offset : kSurfaceOffsets) {
        const i32 sx = x + (offset[0] << 4), sz = z + (offset[1] << 4);
        const i32 surface = surface_level(sx, sz);
        const i32 adjusted = java_add(surface, 8);
        const bool start = offset[0] == 0 && offset[1] == 0;
        if (start && bottom > adjusted) return global;  // a cell in the open air: the sea, if anything
        const bool pokes_above = top > adjusted;
        if (pokes_above || start) {
            const FluidStatus at_surface = global_fluid(adjusted);
            if (!world::is_air(at_surface.at(adjusted))) {
                if (start) center_under_global = true;
                if (pokes_above) return at_surface;
            }
        }
        lowest_surface = std::min(lowest_surface, surface);
    }
    const i32 level = compute_surface_level(x, y, z, global, lowest_surface, center_under_global);
    return {level, compute_fluid_type(x, y, z, global, level)};
}

i32 Aquifer::compute_surface_level(i32 x, i32 y, i32 z, const FluidStatus& global, i32 lowest_surface, bool center_under_global) {
    double partially, fully;
    if (static_cast<double>(sampler_.value(of_.exclusion, x, y, z)) > 0.0) {
        partially = -1.0;
        fully = -1.0;
    } else {
        const i32 below_surface = java_sub(java_add(lowest_surface, 8), y);
        const double factor = center_under_global ? clamped_map(static_cast<double>(below_surface), 0.0, 64.0, 1.0, 0.0) : 0.0;
        const double noise = clamp(static_cast<double>(sampler_.value(of_.floodedness, x, y, z)), -1.0, 1.0);
        const double fully_threshold = map(factor, 1.0, 0.0, -0.3, 0.8);
        const double partially_threshold = map(factor, 1.0, 0.0, -0.8, 0.4);
        partially = noise - partially_threshold;
        fully = noise - fully_threshold;
    }
    if (fully > 0.0) return global.level;
    if (partially > 0.0) return randomized_surface_level(x, y, z, lowest_surface);
    return kWayBelowMinY;
}

// computeRandomizedFluidSurfaceLevel: a level of its own, the same over 16 x 40 x 16 blocks.
i32 Aquifer::randomized_surface_level(i32 x, i32 y, i32 z, i32 lowest_surface) {
    const i32 cx = floor_div(x, 16), cy = floor_div(y, 40), cz = floor_div(z, 16);
    const i32 middle = cy * 40 + 20;
    const double spread = static_cast<double>(sampler_.value(of_.spread, cx, cy, cz) * 10.0f);
    const i32 quantized = java_mul(java_floor(spread / 3.0), 3);  // Mth.quantize(spread, 3)
    return std::min(lowest_surface, java_add(middle, quantized));
}

// computeFluidType: deep down, and where the noise says, a local level is of lava.
u16 Aquifer::compute_fluid_type(i32 x, i32 y, i32 z, const FluidStatus& global, i32 level) {
    if (level <= -10 && level != kWayBelowMinY && global.fluid != lava_) {
        const i32 cx = floor_div(x, 64), cy = floor_div(y, 40), cz = floor_div(z, 64);
        const double noise = static_cast<double>(sampler_.value(of_.lava, cx, cy, cz));
        if (std::fabs(noise) > 0.3) return lava_;
    }
    return global.fluid;
}

// calculatePressure: how much there is against a block between two cells being open - a wall
// where their levels differ, thickest between the levels.
double Aquifer::calculate_pressure(i32 x, i32 y, i32 z, double& barrier_noise, const FluidStatus& a, const FluidStatus& b) {
    const u16 type1 = a.at(y), type2 = b.at(y);
    if ((is_lava(type1) && is_water(type2)) || (is_water(type1) && is_lava(type2))) return 2.0;
    const i32 apart = java_sub(a.level, b.level), difference = apart < 0 ? java_sub(0, apart) : apart;
    if (difference == 0) return 0.0;
    const double average = 0.5 * static_cast<double>(java_add(a.level, b.level));
    const double above_average = static_cast<double>(y) + 0.5 - average;
    const double base = static_cast<double>(difference) / 2.0;
    const double towards_middle = base - std::fabs(above_average);
    double gradient;
    if (above_average > 0.0) {
        const double center = 0.0 + towards_middle;
        gradient = center > 0.0 ? center / 1.5 : center / 2.5;
    } else {
        const double center = 3.0 + towards_middle;
        gradient = center > 0.0 ? center / 3.0 : center / 10.0;
    }
    double noise;
    if (gradient < -2.0 || gradient > 2.0) {
        noise = 0.0;
    } else {
        // (one sample a block, whichever pair of cells asks first)
        if (std::isnan(barrier_noise)) barrier_noise = static_cast<double>(sampler_.value(of_.barrier, x, y, z));
        noise = barrier_noise;
    }
    return 2.0 * (noise + gradient);
}

}  // namespace worldgen
