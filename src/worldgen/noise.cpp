// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/noise.hpp"
#include "worldgen/bounds.hpp"

#include <immintrin.h>

#include <algorithm>
#include <bit>
#include <string>

namespace worldgen {

namespace wg = proto::gen::worldgen;

namespace {

// GradientNoise.GRADIENT: sixteen directions, each with one component that is nothing.
constexpr float kGradient[16][3] = {{1, 1, 0},  {-1, 1, 0},  {1, -1, 0}, {-1, -1, 0}, {1, 0, 1},  {-1, 0, 1},
                                    {1, 0, -1}, {-1, 0, -1}, {0, 1, 1},  {0, -1, 1},  {0, 1, -1}, {0, -1, -1},
                                    {1, 1, 0},  {0, -1, 1},  {-1, 1, 0}, {0, -1, -1}};

// GradientNoise.wrap: a coordinate beyond 2^24 comes back into the noise's 2^25 (ROUND_OFF).
ALWAYS_INLINE double wrap(double x) {
    constexpr double kHalf = 0x1.fffffffffffffp+23;  // Math.nextDown(1.6777216E7)
    if (!(x < -kHalf) && !(x >= kHalf)) return x;
    return x - std::floor(x / 3.3554432E7 + 0.5) * 3.3554432E7;
}

// GradientNoise.permute
ALWAYS_INLINE i32 permute(const u8* perms, i32 x) { return perms[x & 255]; }

// GradientNoise.gradDot -> Gradient.dot(float, float, float): (gx * x + gy * y) + gz * z
ALWAYS_INLINE float grad_dot(i32 hash, float x, float y, float z) {
    const float* g = kGradient[hash & 15];
    return (g[0] * x + g[1] * y) + g[2] * z;
}

// PerlinNoise.sampleAndLerp: the eight corners of the cell, each its gradient's dot with the way
// to the point. `original_ry` is what the y weight is made of (a smeared noise moves `ry`).
ALWAYS_INLINE float sample_and_lerp(const u8* perms, i32 x, i32 y, i32 z, float rx, float ry, float rz, float original_ry) {
    const i32 x0 = permute(perms, x), x1 = permute(perms, x + 1);
    const i32 xy00 = permute(perms, x0 + y), xy01 = permute(perms, x0 + y + 1);
    const i32 xy10 = permute(perms, x1 + y), xy11 = permute(perms, x1 + y + 1);
    const float d000 = grad_dot(permute(perms, xy00 + z), rx, ry, rz);
    const float d100 = grad_dot(permute(perms, xy10 + z), rx - 1.0f, ry, rz);
    const float d010 = grad_dot(permute(perms, xy01 + z), rx, ry - 1.0f, rz);
    const float d110 = grad_dot(permute(perms, xy11 + z), rx - 1.0f, ry - 1.0f, rz);
    const float d001 = grad_dot(permute(perms, xy00 + z + 1), rx, ry, rz - 1.0f);
    const float d101 = grad_dot(permute(perms, xy10 + z + 1), rx - 1.0f, ry, rz - 1.0f);
    const float d011 = grad_dot(permute(perms, xy01 + z + 1), rx, ry - 1.0f, rz - 1.0f);
    const float d111 = grad_dot(permute(perms, xy11 + z + 1), rx - 1.0f, ry - 1.0f, rz - 1.0f);
    return lerp3(smoothstep(rx), smoothstep(original_ry), smoothstep(rz), d000, d100, d010, d110, d001, d101, d011, d111);
}

// SmearedPerlinNoise.computeFudgeY: how far down a point is pulled, so that a noise that is
// stretched along y comes in steps (the terrain's layers).
ALWAYS_INLINE double compute_fudge_y(double fudge_y_scale, double original_y, double relative_y) {
    const double limit = (!(original_y < 0.0) && !(original_y >= relative_y)) ? original_y : relative_y;
    return static_cast<double>(floor_int(limit / fudge_y_scale + 1.0000000116860974E-7)) * fudge_y_scale;
}

// ---- the same, eight at a time -------------------------------------------------------------------
//
// Every lane goes through the operations of the one that is alone, in their order: the same bits. (The one liberty: a
// gradient's dot product is a sum of three of which one is nothing, and vanilla adds them up in two orders - which can
// differ in the sign of a nought and in nothing else.)

// wrap() of each. (Its condition is whether the floor here is nought: x / 2^25 + 0.5 lies in [0, 1) for exactly the numbers
// it leaves alone, with the rounding of the sum; and x less nothing is x.)
ALWAYS_INLINE __m256d wrap4(__m256d x) {
    const __m256d turns =
        _mm256_floor_pd(_mm256_add_pd(_mm256_mul_pd(x, _mm256_set1_pd(1.0 / 3.3554432E7)), _mm256_set1_pd(0.5)));
    return _mm256_sub_pd(x, _mm256_mul_pd(turns, _mm256_set1_pd(3.3554432E7)));
}
ALWAYS_INLINE __m256 smoothstep8(__m256 x) {
    const __m256 inner = _mm256_sub_ps(_mm256_mul_ps(x, _mm256_set1_ps(6.0f)), _mm256_set1_ps(15.0f));
    return _mm256_mul_ps(_mm256_mul_ps(_mm256_mul_ps(x, x), x), _mm256_add_ps(_mm256_mul_ps(x, inner), _mm256_set1_ps(10.0f)));
}
ALWAYS_INLINE __m256 lerp8(__m256 alpha, __m256 p0, __m256 p1) {
    return _mm256_add_ps(p0, _mm256_mul_ps(alpha, _mm256_sub_ps(p1, p0)));
}
ALWAYS_INLINE __m256 join(__m128 low, __m128 high) { return _mm256_insertf128_ps(_mm256_castps128_ps256(low), high, 1); }
ALWAYS_INLINE __m256i join(__m128i low, __m128i high) { return _mm256_inserti128_si256(_mm256_castsi128_si256(low), high, 1); }

// kGradient by component.
struct GradientAxes {
    alignas(32) float x[16];
    alignas(32) float y[16];
    alignas(32) float z[16];
};
constexpr GradientAxes kAxes = [] {
    GradientAxes a{};
    for (u32 i = 0; i < 16; ++i) a.x[i] = kGradient[i][0], a.y[i] = kGradient[i][1], a.z[i] = kGradient[i][2];
    return a;
}();

// The gradients of a cell's eight corners, four bits each (Perlin::corners): from the bottom up those of d000, d001, d100,
// d101, d010, d011, d110, d111 - z first, then x, then y.
ALWAYS_INLINE u32 cell_corners(const Perlin& p, u32 x0, u32 x1, i32 fy, i32 fz) {
    const u32 a = load_le<u16>(p.perms + ((x0 + static_cast<u32>(fy)) & 255));  // x0: at fy, and at fy + 1 above it
    const u32 b = load_le<u16>(p.perms + ((x1 + static_cast<u32>(fy)) & 255));  // x1
    const u32 z = static_cast<u32>(fz);
    return static_cast<u32>(p.corners[((a & 255) + z) & 255]) | static_cast<u32>(p.corners[((b & 255) + z) & 255]) << 8 |
           static_cast<u32>(p.corners[((a >> 8) + z) & 255]) << 16 | static_cast<u32>(p.corners[((b >> 8) + z) & 255]) << 24;
}
constexpr u32 kD000 = 0, kD001 = 1, kD100 = 2, kD101 = 3, kD010 = 4, kD011 = 5, kD110 = 6, kD111 = 7;

// One of sixteen floats for each lane: by the four bits from `4 * kCorner` up of what the lane has in `cells`.
template <u32 kCorner>
ALWAYS_INLINE __m256 pick(__m256 low, __m256 high, __m256i cells) {
    const __m256i index = _mm256_srli_epi32(cells, 4 * kCorner);       // (a permutation reads three bits of it...)
    const __m256i upper = _mm256_slli_epi32(cells, 28 - 4 * kCorner);  // (...and a blend the topmost)
    return _mm256_blendv_ps(_mm256_permutevar8x32_ps(low, index), _mm256_permutevar8x32_ps(high, index),
                            _mm256_castsi256_ps(upper));
}

// What a layer makes of the heights of a column's points - the same for every column there is. A cell of the noise is
// high, as a rule, and the points of a column few blocks apart: mostly eight points in a row are in one.
struct Heights {
    static constexpr i32 kMost = Columns::kHeights;
    alignas(32) float alpha[kMost];  // the weight of the cell's upper corners
    alignas(32) float up[kMost];     // how far over its lower ones the point is taken to lie (a smeared noise's: pulled down)
    alignas(32) float down[kMost];   // ...and over its upper ones: one less
    alignas(32) i32 cell[kMost];     // which cell it is in, counted from the one the first of its eight is in
    i32 floor[kMost];                // the cells there are, from the first point's on: each one's height
    u8 first[kMost / 8], last[kMost / 8];  // of every eight points, the cells the first and the last are in
};

// (Of the vectors of eight `from` .. `to` - 1, where not all of a column is wanted of any.)
template <bool kSmeared>
void find_heights(const Perlin& p, i32 min_y, i32 step_y, i32 count, double y_scale, Heights& h, i32 from = 0, i32 to = 8) {
    alignas(32) i32 fy[Heights::kMost];
    const __m256d scale = _mm256_set1_pd(y_scale), offset = _mm256_set1_pd(p.offset_y);
    const __m256d fudge = _mm256_set1_pd(p.fudge_y_scale);
    const __m128i step = _mm_set1_epi32(step_y);
    const i32 begin = from * 8, lanes = std::min((count + 7) & ~7, to * 8);
    __m128i block = _mm_add_epi32(_mm_set1_epi32(min_y + begin * step_y), _mm_mullo_epi32(step, _mm_setr_epi32(0, 1, 2, 3)));
    for (i32 i = begin; i < lanes; i += 4) {
        const __m256d original = _mm256_mul_pd(_mm256_cvtepi32_pd(block), scale);
        block = _mm_add_epi32(block, _mm_slli_epi32(step, 2));
        const __m256d y = _mm256_add_pd(wrap4(original), offset);
        const __m256d floor = _mm256_floor_pd(y);
        const __m256d r = _mm256_sub_pd(y, floor);
        _mm_store_si128(reinterpret_cast<__m128i*>(fy + i), _mm256_cvttpd_epi32(floor));
        const __m128 plain = _mm256_cvtpd_ps(r);
        __m128 up = plain;
        if constexpr (kSmeared) {
            // compute_fudge_y
            const __m256d below =
                _mm256_and_pd(_mm256_cmp_pd(original, _mm256_setzero_pd(), _CMP_GE_OQ), _mm256_cmp_pd(original, r, _CMP_LT_OQ));
            const __m256d limit = _mm256_blendv_pd(r, original, below);
            const __m256d steps =
                _mm256_floor_pd(_mm256_add_pd(_mm256_div_pd(limit, fudge), _mm256_set1_pd(1.0000000116860974E-7)));
            up = _mm256_cvtpd_ps(_mm256_sub_pd(r, _mm256_mul_pd(steps, fudge)));
        }
        _mm_store_ps(h.up + i, up);
        _mm_store_ps(h.alpha + i, plain);
    }
    for (i32 i = begin; i < lanes; i += 8) {
        _mm256_store_ps(h.down + i, _mm256_sub_ps(_mm256_load_ps(h.up + i), _mm256_set1_ps(1.0f)));
        _mm256_store_ps(h.alpha + i, smoothstep8(_mm256_load_ps(h.alpha + i)));
    }
    i32 cells = 0;
    for (i32 g = from; g < lanes / 8; ++g) {
        i32 i = g * 8;
        const i32 end = std::min(i + 8, count);
        if (cells == 0 || h.floor[cells - 1] != fy[i]) h.floor[cells++] = fy[i];
        const i32 first = cells - 1;
        for (; i < end; ++i) {
            if (h.floor[cells - 1] != fy[i]) h.floor[cells++] = fy[i];
            h.cell[i] = cells - 1 - first;
        }
        for (; i < g * 8 + 8; ++i) h.cell[i] = cells - 1 - first;  // (points beyond the column's end: anything)
        h.first[g] = static_cast<u8>(first);
        h.last[g] = static_cast<u8>(cells - 1);
    }
}

// PerlinNoise.addToVolume and SmearedPerlinNoise.addToVolume. `kPacked`: a Volume's buffer, whose columns lie one right behind
// the other - all of it is wanted, and nothing beside it is touched; else Columns'.
template <bool kPacked>
void add_columns(const Perlin& p, float* buffer, const Columns& c, double xz_scale, const Heights& h, float amplitude) {
    const __m256 gxl = _mm256_load_ps(kAxes.x), gxh = _mm256_load_ps(kAxes.x + 8);
    const __m256 gyl = _mm256_load_ps(kAxes.y), gyh = _mm256_load_ps(kAxes.y + 8);
    const __m256 gzl = _mm256_load_ps(kAxes.z), gzh = _mm256_load_ps(kAxes.z + 8);
    const __m256 weight = _mm256_set1_ps(amplitude);
    const i32 groups = (c.size_y + 7) >> 3;
    const u64 all = c.size_y == 64 ? ~u64{0} : (u64{1} << c.size_y) - 1;
    __m256i tail = _mm256_setzero_si256();
    if (kPacked && (c.size_y & 7))
        tail = _mm256_cmpgt_epi32(_mm256_set1_epi32(c.size_y & 7), _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7));
    // (What a column's x says is said once for all the rows, for so many columns of a row at a time.)
    constexpr i32 kRow = 32;
    struct Along {
        u32 x0, x1;  // the permutation's numbers of the cell's two sides
        float r, alpha;
    } along[kRow];
    for (i32 begin = 0; begin < c.size_x; begin += kRow) {
        const i32 end = std::min(c.size_x, begin + kRow);
        for (i32 ix = begin; ix < end; ++ix) {
            const double x = wrap(static_cast<double>(c.min_x + ix * c.step_x) * xz_scale) + p.offset_x;
            const i32 fx = floor_int(x);
            const float rx = static_cast<float>(x - static_cast<double>(fx));
            const u32 sides = load_le<u16>(p.perms + (fx & 255));
            along[ix - begin] = {sides & 255, sides >> 8, rx, smoothstep(rx)};
        }
        for (i32 iz = 0; iz < c.size_z; ++iz) {
            const double z = wrap(static_cast<double>(c.min_z + iz * c.step_z) * xz_scale) + p.offset_z;
            const i32 fz = floor_int(z);
            const float rz = static_cast<float>(z - static_cast<double>(fz));
            const __m256 alpha_z = _mm256_set1_ps(smoothstep(rz));
            const __m256 near_z = _mm256_set1_ps(rz), far_z = _mm256_set1_ps(rz - 1.0f);
            const __m256 z0l = _mm256_mul_ps(gzl, near_z), z0h = _mm256_mul_ps(gzh, near_z);
            const __m256 z1l = _mm256_mul_ps(gzl, far_z), z1h = _mm256_mul_ps(gzh, far_z);
            for (i32 ix = begin; ix < end; ++ix) {
                const usize column = static_cast<usize>(ix) + static_cast<usize>(iz) * static_cast<usize>(c.size_x);
                const u64 need = kPacked ? all : c.need[column];
                if (need == 0) continue;
                float* const out = buffer + column * c.stride;
                const Along& a = along[ix - begin];
                const i32 g0 = std::countr_zero(need) >> 3, g1 = (63 - std::countl_zero(need)) >> 3;
                u32 corners[Heights::kMost + 8];
                for (i32 k = h.first[g0]; k <= h.last[g1]; ++k) corners[k] = cell_corners(p, a.x0, a.x1, h.floor[k], fz);

                // Gradient.dotXz of each of the sixteen, from each of a cell's four sides.
                const __m256 alpha_x = _mm256_set1_ps(a.alpha);
                const __m256 near_x = _mm256_set1_ps(a.r), far_x = _mm256_set1_ps(a.r - 1.0f);
                const __m256 x0l = _mm256_mul_ps(gxl, near_x), x0h = _mm256_mul_ps(gxh, near_x);
                const __m256 x1l = _mm256_mul_ps(gxl, far_x), x1h = _mm256_mul_ps(gxh, far_x);
                alignas(32) float side[4][16];  // (x0, z0), (x0, z1), (x1, z0), (x1, z1): as the corners come
                _mm256_store_ps(side[0], _mm256_add_ps(x0l, z0l));
                _mm256_store_ps(side[0] + 8, _mm256_add_ps(x0h, z0h));
                _mm256_store_ps(side[1], _mm256_add_ps(x0l, z1l));
                _mm256_store_ps(side[1] + 8, _mm256_add_ps(x0h, z1h));
                _mm256_store_ps(side[2], _mm256_add_ps(x1l, z0l));
                _mm256_store_ps(side[2] + 8, _mm256_add_ps(x1h, z0h));
                _mm256_store_ps(side[3], _mm256_add_ps(x1l, z1l));
                _mm256_store_ps(side[3] + 8, _mm256_add_ps(x1h, z1h));

                alignas(32) float xz[8], gy[8];  // of the cell that eight points were last in all
                i32 held = -1;
                for (i32 g = g0; g <= g1; ++g) {
                    if (!(need >> (8 * g) & 255)) continue;
                    const __m256 up = _mm256_load_ps(h.up + 8 * g), down = _mm256_load_ps(h.down + 8 * g);
                    const __m256 alpha_y = _mm256_load_ps(h.alpha + 8 * g);
                    __m256 low, high;  // lerp2 of the four corners at z0, and at z1
                    if (h.first[g] == h.last[g]) {
                        if (held != h.first[g]) {
                            held = h.first[g];
                            const u32 cell = corners[held];
                            for (u32 i = 0; i < 8; ++i) {
                                const u32 gradient = cell >> (4 * i) & 15;
                                xz[i] = side[i & 3][gradient];
                                gy[i] = kAxes.y[gradient];
                            }
                        }
                        const auto corner = [&](u32 i, __m256 y) {
                            return _mm256_add_ps(_mm256_broadcast_ss(xz + i), _mm256_mul_ps(_mm256_broadcast_ss(gy + i), y));
                        };
                        low = lerp8(alpha_y, lerp8(alpha_x, corner(kD000, up), corner(kD100, up)),
                                    lerp8(alpha_x, corner(kD010, down), corner(kD110, down)));
                        high = lerp8(alpha_y, lerp8(alpha_x, corner(kD001, up), corner(kD101, up)),
                                     lerp8(alpha_x, corner(kD011, down), corner(kD111, down)));
                    } else {
                        const __m256i cells = _mm256_permutevar8x32_epi32(
                            _mm256_loadu_si256(reinterpret_cast<const __m256i*>(corners + h.first[g])),
                            _mm256_load_si256(reinterpret_cast<const __m256i*>(h.cell + 8 * g)));
                        const auto corner = [&]<u32 kCorner>(__m256 y) {
                            const float* const from = side[kCorner & 3];
                            return _mm256_add_ps(pick<kCorner>(_mm256_load_ps(from), _mm256_load_ps(from + 8), cells),
                                                 _mm256_mul_ps(pick<kCorner>(gyl, gyh, cells), y));
                        };
                        low = lerp8(
                            alpha_y, lerp8(alpha_x, corner.template operator()<kD000>(up), corner.template operator()<kD100>(up)),
                            lerp8(alpha_x, corner.template operator()<kD010>(down), corner.template operator()<kD110>(down)));
                        high = lerp8(
                            alpha_y, lerp8(alpha_x, corner.template operator()<kD001>(up), corner.template operator()<kD101>(up)),
                            lerp8(alpha_x, corner.template operator()<kD011>(down), corner.template operator()<kD111>(down)));
                    }
                    const __m256 value = _mm256_mul_ps(weight, lerp8(alpha_z, low, high));
                    if (kPacked && g == groups - 1 && (c.size_y & 7)) {
                        _mm256_maskstore_ps(out + 8 * g, tail, _mm256_add_ps(_mm256_maskload_ps(out + 8 * g, tail), value));
                    } else {
                        _mm256_storeu_ps(out + 8 * g, _mm256_add_ps(_mm256_loadu_ps(out + 8 * g), value));
                    }
                }
            }
        }
    }
}

}  // namespace

float Perlin::get(double _x, double _y, double _z) const {
    const double x = wrap(_x) + offset_x, y = wrap(_y) + offset_y, z = wrap(_z) + offset_z;
    const i32 fx = floor_int(x), fy = floor_int(y), fz = floor_int(z);
    const float rx = static_cast<float>(x - static_cast<double>(fx));
    const float ry = static_cast<float>(y - static_cast<double>(fy));
    const float rz = static_cast<float>(z - static_cast<double>(fz));
    return sample_and_lerp(perms, fx, fy, fz, rx, ry, rz, ry);
}

float Perlin::get_smeared(double _x, double _y, double _z) const {
    const double x = wrap(_x) + offset_x, y = wrap(_y) + offset_y, z = wrap(_z) + offset_z;
    const i32 fx = floor_int(x), fy = floor_int(y), fz = floor_int(z);
    const float rx = static_cast<float>(x - static_cast<double>(fx));
    const double ry = y - static_cast<double>(fy);
    const float rz = static_cast<float>(z - static_cast<double>(fz));
    const float fudged = static_cast<float>(ry - compute_fudge_y(fudge_y_scale, _y, ry));
    return sample_and_lerp(perms, fx, fy, fz, rx, fudged, rz, static_cast<float>(ry));
}

void Perlin::add_points(float* sums, const double* px, const double* py, const double* pz, double frequency,
                        float amplitude) const {
    const __m256d by = _mm256_set1_pd(frequency);
    alignas(32) i32 fx[8], fy[8], fz[8];
    const auto along = [&](const double* at, double offset, i32* floor) {
        const __m256d a = _mm256_add_pd(wrap4(_mm256_mul_pd(_mm256_loadu_pd(at), by)), _mm256_set1_pd(offset));
        const __m256d b = _mm256_add_pd(wrap4(_mm256_mul_pd(_mm256_loadu_pd(at + 4), by)), _mm256_set1_pd(offset));
        const __m256d floor_a = _mm256_floor_pd(a), floor_b = _mm256_floor_pd(b);
        _mm256_store_si256(reinterpret_cast<__m256i*>(floor), join(_mm256_cvttpd_epi32(floor_a), _mm256_cvttpd_epi32(floor_b)));
        return join(_mm256_cvtpd_ps(_mm256_sub_pd(a, floor_a)), _mm256_cvtpd_ps(_mm256_sub_pd(b, floor_b)));
    };
    const __m256 x0 = along(px, offset_x, fx), y0 = along(py, offset_y, fy), z0 = along(pz, offset_z, fz);
    const __m256 one = _mm256_set1_ps(1.0f);
    const __m256 x1 = _mm256_sub_ps(x0, one), y1 = _mm256_sub_ps(y0, one), z1 = _mm256_sub_ps(z0, one);
    alignas(32) u32 cell[8];
    for (u32 i = 0; i < 8; ++i) {
        const u32 sides = load_le<u16>(perms + (fx[i] & 255));
        cell[i] = cell_corners(*this, sides & 255, sides >> 8, fy[i], fz[i]);
    }
    const __m256i cells = _mm256_load_si256(reinterpret_cast<const __m256i*>(cell));
    const auto corner = [&]<u32 kCorner>() {
        const __m256 gx = pick<kCorner>(_mm256_load_ps(kAxes.x), _mm256_load_ps(kAxes.x + 8), cells);
        const __m256 gy = pick<kCorner>(_mm256_load_ps(kAxes.y), _mm256_load_ps(kAxes.y + 8), cells);
        const __m256 gz = pick<kCorner>(_mm256_load_ps(kAxes.z), _mm256_load_ps(kAxes.z + 8), cells);
        return _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(gx, kCorner & 2 ? x1 : x0), _mm256_mul_ps(gy, kCorner & 4 ? y1 : y0)),
                             _mm256_mul_ps(gz, kCorner & 1 ? z1 : z0));
    };
    const __m256 alpha_x = smoothstep8(x0), alpha_y = smoothstep8(y0);
    const __m256 low = lerp8(alpha_y, lerp8(alpha_x, corner.operator()<kD000>(), corner.operator()<kD100>()),
                             lerp8(alpha_x, corner.operator()<kD010>(), corner.operator()<kD110>()));
    const __m256 high = lerp8(alpha_y, lerp8(alpha_x, corner.operator()<kD001>(), corner.operator()<kD101>()),
                              lerp8(alpha_x, corner.operator()<kD011>(), corner.operator()<kD111>()));
    const __m256 value = _mm256_mul_ps(_mm256_set1_ps(amplitude), lerp8(smoothstep8(z0), low, high));
    _mm256_storeu_ps(sums, _mm256_add_ps(_mm256_loadu_ps(sums), value));
}

void Perlin::add_to_columns(float* buffer, const Columns& c, u64 wanted, double xz_scale, double y_scale, float amplitude,
                            bool smeared) const {
    DCHECK(c.size_y > 0 && c.size_y <= Columns::kHeights && c.stride % 8 == 0 && c.stride >= static_cast<u32>(c.size_y));
    const i32 from = std::countr_zero(wanted) >> 3, to = ((63 - std::countl_zero(wanted)) >> 3) + 1;
    Heights h;
    if (smeared)
        find_heights<true>(*this, c.min_y, c.step_y, c.size_y, y_scale, h, from, to);
    else
        find_heights<false>(*this, c.min_y, c.step_y, c.size_y, y_scale, h, from, to);
    add_columns<false>(*this, buffer, c, xz_scale, h, amplitude);
}

namespace {

void add_volume(const Perlin& p, float* buffer, const Volume& v, double xz_scale, double y_scale, float amplitude, bool smeared) {
    if (v.size_y < 4 && !smeared) {
        // Few heights, and many places as a rule (a function of x and z alone): eight points of a layer at a time.
        const i32 across = v.size_x * v.size_z;
        for (i32 iy = 0; iy < v.size_y; ++iy) {
            alignas(32) double x[8], y[8], z[8];
            std::fill_n(y, 8, static_cast<double>(v.block_y(iy)) * y_scale);
            for (i32 begin = 0; begin < across; begin += 8) {
                const i32 n = std::min(8, across - begin);
                float sums[8] = {};
                for (i32 i = 0; i < 8; ++i) {
                    const i32 at = begin + std::min(i, n - 1);
                    x[i] = static_cast<double>(v.block_x(at % v.size_x)) * xz_scale;
                    z[i] = static_cast<double>(v.block_z(at / v.size_x)) * xz_scale;
                    sums[i] = buffer[at * v.size_y + iy];
                }
                p.add_points(sums, x, y, z, 1.0, amplitude);
                for (i32 i = 0; i < n; ++i) buffer[(begin + i) * v.size_y + iy] = sums[i];
            }
        }
        return;
    }
    Heights h;
    for (i32 begin = 0; begin < v.size_y; begin += Columns::kHeights) {
        const Columns part{v.size_x,         std::min(v.size_y - begin, Columns::kHeights),
                           v.size_z,         v.min_x,
                           v.block_y(begin), v.min_z,
                           v.step_x,         v.step_y,
                           v.step_z,         static_cast<u32>(v.size_y),
                           nullptr};
        if (smeared)
            find_heights<true>(p, part.min_y, part.step_y, part.size_y, y_scale, h);
        else
            find_heights<false>(p, part.min_y, part.step_y, part.size_y, y_scale, h);
        add_columns<true>(p, buffer + begin, part, xz_scale, h, amplitude);
    }
}

}  // namespace

void Perlin::add_to_volume(float* buffer, const Volume& v, double xz_scale, double y_scale, float amplitude) const {
    add_volume(*this, buffer, v, xz_scale, y_scale, amplitude, false);
}

void Perlin::add_to_volume_smeared(float* buffer, const Volume& v, double xz_scale, double y_scale, float amplitude) const {
    add_volume(*this, buffer, v, xz_scale, y_scale, amplitude, true);
}

float Simplex::get(double xin, double yin) const {
    // (No offsets: these noises are made with them thrown away.)
    static const double kSqrt3 = std::sqrt(3.0);
    static const double kF2 = 0.5 * (kSqrt3 - 1.0), kG2 = (3.0 - kSqrt3) / 6.0;
    const double s = (xin + yin) * kF2;
    const i32 i = floor_int(xin + s), j = floor_int(yin + s);
    const double t = static_cast<double>(i + j) * kG2;
    const double x0 = xin - (static_cast<double>(i) - t), y0 = yin - (static_cast<double>(j) - t);
    const i32 i1 = x0 > y0 ? 1 : 0, j1 = x0 > y0 ? 0 : 1;
    const double x1 = x0 - static_cast<double>(i1) + kG2, y1 = y0 - static_cast<double>(j1) + kG2;
    const double x2 = x0 - 1.0 + 2.0 * kG2, y2 = y0 - 1.0 + 2.0 * kG2;
    const i32 ii = i & 255, jj = j & 255;
    // getCornerNoise3D(index, x, y, 0, 0.5): a corner's share, which falls off to nothing at 0.5.
    const auto corner = [](i32 index, double x, double y) {
        const double z = 0.0;
        double share = 0.5 - x * x - y * y - z * z;
        if (share < 0.0) return 0.0;
        share = share * share;
        const float* g = kGradient[index];
        return share * share * (static_cast<double>(g[0]) * x + static_cast<double>(g[1]) * y + static_cast<double>(g[2]) * z);
    };
    const double n0 = corner(permute(perms, ii + permute(perms, jj)) % 12, x0, y0);
    const double n1 = corner(permute(perms, ii + i1 + permute(perms, jj + j1)) % 12, x1, y1);
    const double n2 = corner(permute(perms, ii + 1 + permute(perms, jj + 1)) % 12, x2, y2);
    return static_cast<float>(70.0 * (n0 + n1 + n2));
}

float Noise::get(double x, double y, double z) const {
    float value = 0.0f;
    for (u32 i = 0; i < count; ++i) {
        const Layer& l = layers[i];
        const double f = l.frequency;
        value = value + l.amplitude * (smeared ? l.noise.get_smeared(x * f, y * f, z * f) : l.noise.get(x * f, y * f, z * f));
    }
    return value;
}

float Noise::get(double x, double z) const {
    float value = 0.0f;
    for (u32 i = 0; i < count; ++i) {
        const Layer& l = layers[i];
        const double f = l.frequency;
        // PerlinNoise.get(x, y): this.get(wrap(x), 0, wrap(y)) - which wraps once more, and changes nothing.
        const double wx = wrap(x * f), wz = wrap(z * f);
        value = value + l.amplitude * (smeared ? l.noise.get_smeared(wx, 0.0, wz) : l.noise.get(wx, 0.0, wz));
    }
    return value;
}

void Noise::get_points(float* out, const double* x, const double* y, const double* z, u32 n) const {
    DCHECK(!smeared);
    alignas(32) double px[8], py[8], pz[8];
    for (u32 begin = 0; begin < n; begin += 8) {
        alignas(32) float sums[8] = {};
        const double *ax = x + begin, *ay = y + begin, *az = z + begin;
        const u32 left = std::min(8u, n - begin);
        if (left < 8) {  // (the last ones: with the first of them for whoever is missing)
            for (u32 i = 0; i < 8; ++i) {
                const u32 at = i < left ? i : 0;
                px[i] = ax[at], py[i] = ay[at], pz[i] = az[at];
            }
            ax = px, ay = py, az = pz;
        }
        for (u32 i = 0; i < count; ++i) layers[i].noise.add_points(sums, ax, ay, az, layers[i].frequency, layers[i].amplitude);
        std::copy_n(sums, left, out + begin);
    }
}

void Noise::add_to_columns(float* buffer, const Columns& c, double xz_scale, double y_scale, float amplitude) const {
    u64 wanted = 0;
    for (i32 i = 0; i < c.size_x * c.size_z; ++i) wanted |= c.need[i];
    if (wanted == 0) return;
    for (u32 i = 0; i < count; ++i) {
        const Layer& l = layers[i];
        l.noise.add_to_columns(buffer, c, wanted, xz_scale * l.frequency, y_scale * l.frequency, amplitude * l.amplitude,
                               smeared);
    }
}

void Noise::add_to_volume(float* buffer, const Volume& v, double xz_scale, double y_scale, float amplitude) const {
    for (u32 i = 0; i < count; ++i) {
        const Layer& l = layers[i];
        const double f = l.frequency;
        if (smeared)
            l.noise.add_to_volume_smeared(buffer, v, xz_scale * f, y_scale * f, amplitude * l.amplitude);
        else
            l.noise.add_to_volume(buffer, v, xz_scale * f, y_scale * f, amplitude * l.amplitude);
    }
}

namespace {

// "octave_<n>": NormalNoise.OctaveInfo.seed - the name a layer's source is made by.
std::string octave_name(i32 octave) { return "octave_" + std::to_string(octave); }

// NormalNoise.create's sources for one noise, of either kind: the two factories forked from the
// noise's own source, and a layer's source from one of them by the octave's name.
template <class Source, class LayerSource>
void seed_layers(Source source, std::span<const wg::NoiseLayer> rows, Layer* layers, LayerSource&& of_layer) {
    const auto first = source.fork_positional(), second = source.fork_positional();
    for (usize i = 0; i < rows.size(); ++i) {
        const wg::NoiseLayer& made = rows[i];
        auto r = of_layer(made.second ? second : first, made.octave);
        layers[i].noise.seed(r);
    }
}

// LegacyFbmInitializer.createForLegacyNetherBiome, twice from one source (NormalNoise
// .createForLegacyNetherBiome): the octave at nought is drawn first, whether it is used or not,
// then the ones below it from the highest down - an octave that is not used costs 262 draws
// (skipOctave) - and what the layers are stacked in is the other order, the lowest first.
void seed_legacy_nether(LegacyRandom& source, const wg::Noise& n, Layer* layers) {
    const i32 zero = -n.base_octave, octaves = n.octave_count, each = n.layers / 2;
    for (u32 stack = 0; stack < 2; ++stack) {
        // The layer of octave index `i` in this stack, if the noise has one.
        const auto layer_of = [&](i32 i) -> Layer* {
            for (i32 k = 0; k < each; ++k) {
                const wg::NoiseLayer& made =
                    wg::kNoiseLayers[n.first_layer + stack * static_cast<u32>(each) + static_cast<u32>(k)];
                if (made.octave == n.base_octave + i) return &layers[stack * static_cast<u32>(each) + static_cast<u32>(k)];
            }
            return nullptr;
        };
        Perlin at_zero;
        at_zero.seed(source);
        if (Layer* l = zero < octaves ? layer_of(zero) : nullptr) l->noise = at_zero;
        for (i32 i = zero - 1; i >= 0; --i) {
            Layer* l = i < octaves ? layer_of(i) : nullptr;
            if (l)
                l->noise.seed(source);
            else
                source.consume_count(262);
        }
    }
}

}  // namespace

WorldPositional Noises::random_factory(std::string_view name, Seed128 hash) const {
    if (random_.legacy) {
        LegacyRandom source = random_.old.from_hash_of(name);
        return source.fork_positional();
    }
    XoroshiroRandom source = random_.xoroshiro.from_hash(hash);
    return source.fork_positional();
}

Noises::Noises(i64 seed, u32 preset_id) {
    const wg::Preset& preset = wg::kPresets[preset_id];
    // RandomState: "randomAlgorithm.newInstance(seed).forkPositional()"
    if (preset.legacy_random)
        random_ = LegacyRandom(seed).fork_positional();
    else
        random_ = XoroshiroRandom(seed).fork_positional();
    caches_ = preset.caches;
    constexpr u32 kBlended = wg::kBlendedMinLimit + wg::kBlendedMaxLimit + wg::kBlendedMain;
    const u32 registry = static_cast<u32>(std::size(wg::kNoises)), base = static_cast<u32>(std::size(wg::kNoiseLayers));
    layers_.resize(base + usize{preset.blended_sets} * kBlended);
    // Noises.instantiate -> NormalNoise.create: a source by the noise's name, two factories forked
    // from it, and each octave's two generators from the octave's name - one of either factory.
    noises_.resize(registry + kNetherTwo);
    const auto rows_of = [&](u32 first, u32 count) {
        const std::span<const wg::NoiseLayer> rows(&wg::kNoiseLayers[first], count);
        for (u32 i = 0; i < count; ++i) {
            Layer& l = layers_[first + i];
            l.noise.fudge_y_scale = 0.0;
            l.frequency = rows[i].frequency;
            l.amplitude = rows[i].amplitude;
        }
        return rows;
    };
    const auto create = [&](const wg::Noise& n, u32 first, u32 count) -> Noise {
        const std::span<const wg::NoiseLayer> rows = rows_of(first, count);
        Layer* const layers = layers_.data() + first;
        if (preset.legacy_random)
            seed_layers(random_.old.from_hash_of(n.name), rows, layers,
                        [](const LegacyPositional& factory, i32 octave) { return factory.from_hash_of(octave_name(octave)); });
        else
            seed_layers(random_.xoroshiro.from_hash({n.hash.lo, n.hash.hi}), rows, layers,
                        [](const XoroshiroPositional& factory, i32 octave) {
                            const u32 at = static_cast<u32>(octave - wg::kFirstOctave);
                            if (at >= std::size(wg::kOctaveHash)) return factory.from_hash_of(octave_name(octave));  // (a pack's)
                            return factory.from_hash({wg::kOctaveHash[at].lo, wg::kOctaveHash[at].hi});
                        });
        return {layers, count, false};
    };
    for (u32 id = 0; id < registry; ++id) {
        const wg::Noise& n = wg::kNoises[id];
        if (LIKELY(!n.legacy_nether)) {
            noises_[id] = create(n, n.first_layer, n.layers);
            continue;
        }
        // RandomState's CompileContext.createNoiseSampler: the nether's two, for a density function -
        // NormalNoise.createForLegacyNetherBiome, from the seed and the seed + 1, its amplitudes a bit away
        // from NormalNoise.create's. In a world whose functions do not ask for these two they are no noise at all.
        if (preset.nether_noises & 1) {
            rows_of(n.first_layer, n.layers);
            LegacyRandom source(static_cast<i64>(static_cast<u64>(seed) + (n.legacy_nether - 1u)));
            seed_legacy_nether(source, n, &layers_[n.first_layer]);
            noises_[id] = {&layers_[n.first_layer], n.layers, false};
        }
        if (preset.nether_noises & 2) noises_[registry + n.legacy_nether - 1u] = create(n, n.plain_layer, n.plain_layers);
    }
    // BlendedNoise.createFbmSet: one source, and every layer of the three stacks takes its turn at it -
    // the source of "minecraft:terrain", or in a legacy world one of the seed itself
    // (CompileContext.createRandom: "newLegacyInstance(0)"). Each set is made of the source from its beginning.
    const auto seed_blended = [&](auto terrain, u32 set) {
        const wg::BlendedLayer* const blended = &wg::kBlendedLayers[preset.blended_layers + set * kBlended];
        for (u32 i = 0; i < kBlended; ++i) {
            Layer& l = layers_[base + set * kBlended + i];
            l.noise.seed(terrain);
            l.noise.fudge_y_scale = blended[i].fudge_y_scale;
            l.frequency = blended[i].frequency;
            l.amplitude = blended[i].amplitude;
        }
    };
    for (u32 set = 0; set < preset.blended_sets; ++set) {
        if (preset.legacy_random)
            seed_blended(LegacyRandom(seed), set);
        else
            seed_blended(random_.xoroshiro.from_hash({wg::kBlendedHash.lo, wg::kBlendedHash.hi}), set);
        const Layer* const layers = &layers_[base + set * kBlended];
        blended_.push_back({layers, wg::kBlendedMinLimit, true});
        blended_.push_back({layers + wg::kBlendedMinLimit, wg::kBlendedMaxLimit, true});
        blended_.push_back({layers + wg::kBlendedMinLimit + wg::kBlendedMaxLimit, wg::kBlendedMain, true});
    }
    // EndIslandFunction.compileSampler: "context.createEndIslandRandom()" - a legacy source of the seed,
    // whatever the world's is - "consumeCount(17292)", "new SimplexNoise(islandRandom, true)".
    LegacyRandom islands(seed);
    islands.consume_count(17292);
    end_islands_.seed(islands);
    bounds_ = std::make_unique<const Bounds>(*this);
}

Noises::~Noises() = default;

}  // namespace worldgen
