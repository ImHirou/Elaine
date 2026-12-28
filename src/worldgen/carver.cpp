// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/carver.hpp"

#include <immintrin.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>

#include "phys/mth.hpp"
#include "world/block.hpp"
#include "worldgen/biomes.hpp"
#include "worldgen/material.hpp"
#include "worldgen/samples.hpp"

namespace worldgen {

namespace wg = proto::gen::worldgen;
namespace sf = wg::surface;
using phys::mth_cos;
using phys::mth_sin;

namespace {

// (Every draw is a statement of its own here: Java evaluates an expression left to right, C++
// in whatever order it likes.)

// FloatProvider.sample: ConstantFloat, UniformFloat (Mth.randomBetween), ClampedNormalFloat, TrapezoidFloat.
template <class Random>
float sample(const wg::FloatProvider& p, Random& r) {
    switch (p.kind) {
        case wg::FloatKind::kConstant: return p.a;
        case wg::FloatKind::kUniform: return r.next_float() * (p.b - p.a) + p.a;
        case wg::FloatKind::kClampedNormal:  // Mth.normal, then Mth.clamp: all of it in float
            return clamp(p.a + static_cast<float>(r.next_gaussian()) * p.b, p.c, p.d);
        case wg::FloatKind::kTrapezoid: {
            const float range = p.b - p.a;
            const float plateau_start = (range - p.c) / 2.0f;
            const float plateau_end = range - plateau_start;
            const float first = r.next_float();
            const float second = r.next_float();
            return p.a + first * plateau_end + second * plateau_start;
        }
    }
    return 0.0f;
}

// `(a - b) * c` of three draws, as the tunnels turn by.
template <class Random>
float turn(Random& r) {
    const float a = r.next_float();
    const float b = r.next_float();
    const float c = r.next_float();
    return (a - b) * c;
}

// The random that the carvers a chunk hears of share, and whether one of them has asked it for a gaussian.
struct CarverRandom : WorldgenRandom<LegacyRandom> {
    bool asked = false;

    CarverRandom() : WorldgenRandom(LegacyRandom(0)) {}
    double next_gaussian() {
        asked = true;
        return WorldgenRandom::next_gaussian();
    }
};

bool alike(const Gaussian& a, const Gaussian& b) {
    return a.have == b.have && (!a.have || std::bit_cast<u64>(a.next) == std::bit_cast<u64>(b.next));
}

}  // namespace

// Follows what begins in a chunk, and writes down where it digs.
class CarverArea::Recorder {
  public:
    Recorder(CarverArea& area, const wg::Preset& preset) : a_(area), preset_(preset) {}

    // WorldCarver.canReach, of the chunk of the square that is the nearest: whether a tunnel with so many steps left can still
    // come to any. (The nearest along x, and the nearest along z: what vanilla computes of a chunk grows with either.)
    bool reaches_any(double x, double z, i32 step, i32 total, float thickness) const {
        double least_x = std::numeric_limits<double>::infinity(), least_z = least_x;
        for (i32 i = 0; i < a_.chunks_; ++i) {
            const double xd = x - static_cast<double>((a_.chunk_x_ + i) * 16 + 8),
                         zd = z - static_cast<double>((a_.chunk_z_ + i) * 16 + 8);
            least_x = std::min(least_x, xd * xd);
            least_z = std::min(least_z, zd * zd);
        }
        return reaches(least_x, least_z, step, total, thickness);
    }

    // A tunnel, from here on: what it digs, then those that go on from where it splits.
    u32 begin(const Shape& shape, i32 total, float thickness) {
        const u32 tunnel = static_cast<u32>(a_.tunnels_.size());
        const u32 first = static_cast<u32>(a_.digs_.size());
        a_.tunnels_.push_back({first, 0, 0, total, thickness, shape, kNowhere});
        return tunnel;
    }
    // How far what a tunnel digs goes: to the west and to the north, turned about, and to the east and to the south.
    struct Way {
        __m256d most = _mm256_set1_pd(-std::numeric_limits<double>::infinity());
    };
    void dig(u32 tunnel, Way& way, double x, double y, double z, double horizontal_radius, double vertical_radius, i32 step) {
        a_.digs_.push_back({x, y, z, horizontal_radius, vertical_radius, step});
        ++a_.tunnels_[tunnel].count;
        const __m128d middle = _mm_setr_pd(x, z);
        const __m256d sides = _mm256_set_m128d(middle, _mm_xor_pd(middle, _mm_set1_pd(-0.0)));
        way.most = _mm256_max_pd(way.most, _mm256_add_pd(sides, _mm256_set1_pd(horizontal_radius)));
    }
    // ...till here. What comes nowhere near the square is forgotten.
    void end(u32 tunnel, const Way& way) {
        if (Tunnel& t = a_.tunnels_[tunnel]; t.count != 0) {
            // (As carveEllipsoid has it: the columns it goes through - or more, of one that is wider than the world.)
            alignas(32) double most[4];
            _mm256_store_pd(most, way.most);
            const auto block = [](double v) { return static_cast<i32>(std::clamp(std::floor(v), -1e9, 1e9)); };
            t.reach = {block(-most[0]) - 1, block(-most[1]) - 1, block(most[2]), block(most[3])};
        }
        for (u32 i = tunnel + 1; i < a_.tunnels_.size(); i = a_.tunnels_[i].next)
            a_.tunnels_[tunnel].reach.take_in(a_.tunnels_[i].reach);
        const i32 x0 = a_.chunk_x_ * 16, z0 = a_.chunk_z_ * 16, size = a_.chunks_ * 16;
        if (a_.tunnels_[tunnel].reach.meets(x0, z0, size)) {
            a_.tunnels_[tunnel].next = static_cast<u32>(a_.tunnels_.size());
        } else {
            a_.digs_.resize(a_.tunnels_[tunnel].first);
            a_.tunnels_.resize(tunnel);
        }
    }

    // CaveWorldCarver.createTunnel
    void cave_tunnel(i64 seed, double x, double y, double z, double horizontal_multiplier, double vertical_multiplier,
                     float thickness, float horizontal_rotation, float vertical_rotation, i32 step, i32 dist, double y_scale,
                     const Shape& shape) {
        const u32 tunnel = begin(shape, dist, thickness);
        Way way;
        LegacyRandom r(seed);  // (RandomSource.createThreadLocalInstance: the same numbers)
        const i32 split = r.next_int(dist / 2) + dist / 4;
        const bool steep = r.next_int(6) == 0;
        float y_rota = 0.0f, x_rota = 0.0f;
        for (i32 current = step; current < dist; ++current) {
            const double horizontal_radius =
                1.5 + static_cast<double>(
                          mth_sin(static_cast<double>(3.1415927f * static_cast<float>(current) / static_cast<float>(dist))) *
                          thickness);
            const double vertical_radius = horizontal_radius * y_scale;
            const float cos_x = mth_cos(static_cast<double>(vertical_rotation));
            x += static_cast<double>(mth_cos(static_cast<double>(horizontal_rotation)) * cos_x);
            y += static_cast<double>(mth_sin(static_cast<double>(vertical_rotation)));
            z += static_cast<double>(mth_sin(static_cast<double>(horizontal_rotation)) * cos_x);
            vertical_rotation *= steep ? 0.92f : 0.7f;
            vertical_rotation += x_rota * 0.1f;
            horizontal_rotation += y_rota * 0.1f;
            x_rota *= 0.9f;
            y_rota *= 0.75f;
            x_rota += turn(r) * 2.0f;
            y_rota += turn(r) * 4.0f;
            if (current == split && thickness > 1.0f) {
                // Two tunnels go on from here, to the left and to the right.
                const i64 left = r.next_long();
                const float left_thickness = r.next_float() * 0.5f + 0.5f;
                cave_tunnel(left, x, y, z, horizontal_multiplier, vertical_multiplier, left_thickness,
                            horizontal_rotation - 1.5707964f, vertical_rotation / 3.0f, current, dist, 1.0, shape);
                const i64 right = r.next_long();
                const float right_thickness = r.next_float() * 0.5f + 0.5f;
                cave_tunnel(right, x, y, z, horizontal_multiplier, vertical_multiplier, right_thickness,
                            horizontal_rotation + 1.5707964f, vertical_rotation / 3.0f, current, dist, 1.0, shape);
                break;
            }
            if (r.next_int(4) == 0) continue;
            if (!reaches_any(x, z, current, dist, thickness)) break;
            dig(tunnel, way, x, y, z, horizontal_radius * horizontal_multiplier, vertical_radius * vertical_multiplier, current);
        }
        end(tunnel, way);
    }

    // CaveWorldCarver.carve
    template <class Random>
    void carve_cave(const wg::Carver& c, Random& r, i32 source_x, i32 source_z) {
        constexpr i32 kMaxDistance = (4 * 2 - 1) << 4;  // (getRange() * 2 - 1 chunks)
        const i32 count = drawn(ft::kInts[c.count], r);
        for (i32 cave = 0; cave < count; ++cave) {
            const double x = static_cast<double>(source_x * 16 + r.next_int(16));
            const double y = static_cast<double>(drawn(ft::kHeights[c.y], r, preset_));
            const double z = static_cast<double>(source_z * 16 + r.next_int(16));
            const double horizontal_multiplier = static_cast<double>(sample(c.horizontal_radius_multiplier, r));
            const double vertical_multiplier = static_cast<double>(sample(c.vertical_radius_multiplier, r));
            const double start_vertical_multiplier = static_cast<double>(sample(c.start_vertical_radius_multiplier, r));
            const Shape shape{static_cast<double>(sample(c.floor_level, r)), kNoWidths};
            i32 tunnels = 1;
            if (r.next_int(4) == 0) {
                // createRoom
                const double y_scale = static_cast<double>(sample(c.room_vertical_radius_multiplier, r));
                const float thickness = 1.0f + r.next_float() * 6.0f;
                const double horizontal_radius = 1.5 + static_cast<double>(mth_sin(1.5707963705062866) * thickness);
                // (Dug wherever it is: a tunnel of one step, with as many to go as reach anything.)
                const u32 room = begin(shape, 1 << 24, thickness);
                Way way;
                dig(room, way, x + 1.0, y, z, horizontal_radius, horizontal_radius * y_scale, 0);
                end(room, way);
                tunnels += r.next_int(4);
            }
            for (i32 i = 0; i < tunnels; ++i) {
                const float horizontal_rotation = r.next_float() * 6.2831855f;
                const float vertical_rotation = (r.next_float() - 0.5f) / 4.0f;
                float thickness = sample(c.thickness, r);
                if (c.weird_thickness_bias && r.next_int(10) == 0) {
                    const float a = r.next_float();
                    const float b = r.next_float();
                    thickness *= a * b * 3.0f + 1.0f;
                }
                const i32 distance = kMaxDistance - r.next_int(kMaxDistance / 4);
                const i64 seed = r.next_long();
                cave_tunnel(seed, x, y, z, horizontal_multiplier, vertical_multiplier, thickness, horizontal_rotation,
                            vertical_rotation, 0, distance, start_vertical_multiplier, shape);
            }
        }
    }

    // CanyonWorldCarver.doCarve
    void canyon(const wg::Carver& c, i64 seed, double x, double y, double z, float thickness, float horizontal_rotation,
                float vertical_rotation, i32 step, i32 distance, double y_scale) {
        LegacyRandom r(seed);
        // initWidthFactors: how wide the canyon is at each height - the same for a few blocks, then another.
        // (One a block of the world's noise: "new float[context.getGenDepth()]". The mask begins a block above its bottom.)
        const i32 depth = a_.max_y_ + 7 - a_.min_y_ + 2;
        const u32 widths = static_cast<u32>(a_.widths_.size());
        float factor = 1.0f;
        for (i32 i = 0; i < depth; ++i) {
            if (i == 0 || r.next_int(c.width_smoothness) == 0) {
                const float a = r.next_float();
                const float b = r.next_float();
                factor = 1.0f + a * b;
            }
            a_.widths_.push_back(static_cast<double>(factor * factor));
        }
        const u32 tunnel = begin({0.0, widths}, distance, thickness);
        Way way;
        float y_rota = 0.0f, x_rota = 0.0f;
        for (i32 current = step; current < distance; ++current) {
            double horizontal_radius =
                1.5 + static_cast<double>(
                          mth_sin(static_cast<double>(static_cast<float>(current) * 3.1415927f / static_cast<float>(distance))) *
                          thickness);
            double vertical_radius = horizontal_radius * y_scale;
            horizontal_radius = horizontal_radius * static_cast<double>(sample(c.horizontal_radius_factor, r));
            {
                // updateVerticalRadius
                const float multiplier =
                    1.0f - std::fabs(0.5f - static_cast<float>(current) / static_cast<float>(distance)) * 2.0f;
                const float by = c.vertical_radius_default_factor + c.vertical_radius_center_factor * multiplier;
                const float chance = r.next_float() * (1.0f - 0.75f) + 0.75f;  // Mth.randomBetween(random, 0.75f, 1.0f)
                vertical_radius = static_cast<double>(by) * vertical_radius * static_cast<double>(chance);
            }
            const float xc = mth_cos(static_cast<double>(vertical_rotation));
            const float xs = mth_sin(static_cast<double>(vertical_rotation));
            x += static_cast<double>(mth_cos(static_cast<double>(horizontal_rotation)) * xc);
            y += static_cast<double>(xs);
            z += static_cast<double>(mth_sin(static_cast<double>(horizontal_rotation)) * xc);
            vertical_rotation *= 0.7f;
            vertical_rotation += x_rota * 0.05f;
            horizontal_rotation += y_rota * 0.05f;
            x_rota *= 0.8f;
            y_rota *= 0.5f;
            x_rota += turn(r) * 2.0f;
            y_rota += turn(r) * 4.0f;
            if (r.next_int(4) == 0) continue;
            if (!reaches_any(x, z, current, distance, thickness)) break;
            dig(tunnel, way, x, y, z, horizontal_radius, vertical_radius, current);
        }
        end(tunnel, way);
        if (a_.tunnels_.size() == tunnel) a_.widths_.resize(widths);
    }

    // CanyonWorldCarver.carve
    template <class Random>
    void carve_canyon(const wg::Carver& c, Random& r, i32 source_x, i32 source_z) {
        constexpr i32 kMaxDistance = (4 * 2 - 1) * 16;
        const double x = static_cast<double>(source_x * 16 + r.next_int(16));
        const i32 y = drawn(ft::kHeights[c.y], r, preset_);
        const double z = static_cast<double>(source_z * 16 + r.next_int(16));
        const float horizontal_rotation = r.next_float() * 6.2831855f;
        const float vertical_rotation = sample(c.vertical_rotation, r);
        const double y_scale = static_cast<double>(sample(c.y_scale, r));
        const float thickness = sample(c.thickness, r);
        const i32 distance = java_int(static_cast<double>(static_cast<float>(kMaxDistance) * sample(c.distance_factor, r)));
        const i64 seed = r.next_long();
        canyon(c, seed, x, static_cast<double>(y), z, thickness, horizontal_rotation, vertical_rotation, 0, distance, y_scale);
    }

  private:
    CarverArea& a_;
    const wg::Preset& preset_;
};

std::span<const u16> CarverArea::carvers_at(const NoiseWorld& world, Sampler& uncached, i32 chunk_x, i32 chunk_z) {
    const Generation& of = world.generation();
    if (LIKELY(of.carvers_alike)) return of.carvers;
    if (sources_of_ != world.number()) {
        sources_.assign(usize{kSources} * kSources, Source{});
        sources_of_ = world.number();
    }
    Source& s = sources_[static_cast<usize>((chunk_x & (kSources - 1)) + (chunk_z & (kSources - 1)) * kSources)];
    if (s.biome < 0 || s.x != chunk_x || s.z != chunk_z) {
        i32 last = kNoLeaf;
        s = {chunk_x, chunk_z, biome_by_value(uncached, of, (chunk_x * 16) >> 2, 0, (chunk_z * 16) >> 2, last)};
    }
    return carvers_of(static_cast<u32>(s.biome));
}

u32 CarverArea::asking(i32 source_x, i32 source_z) const {
    static_assert(kMostChunks == 4);
    // Of a side, those within kReach.
    const auto along = [&](i32 first, i32 source) -> u32 {
        const i32 from = std::max(source - kReach - first, 0), to = std::min(source + kReach - first, chunks_ - 1);
        return to < from ? 0 : ((2u << (to - from)) - 1) << from;
    };
    return _pdep_u32(along(chunk_z_, source_z), 0x1111) * along(chunk_x_, source_x);
}

void CarverArea::begin(const NoiseWorld& world, Sampler& uncached, i32 chunk_x, i32 chunk_z, i32 chunks) {
    DCHECK(chunks <= kMostChunks);
    chunk_x_ = chunk_x;
    chunk_z_ = chunk_z;
    chunks_ = chunks;
    // (As CarvingMask::begin has them.)
    min_y_ = world.min_y() + 1;
    max_y_ = world.min_y() + world.gen_depth() - 1 - 7;
    digs_.clear();
    tunnels_.clear();
    widths_.clear();
    Recorder record(*this, world.preset());
    const i64 seed = world.seed();
    // Vanilla makes this random for each chunk anew, and what is left of a pair of gaussians outlives the seeds that are set (see
    // WorldgenRandom): what a carver draws hangs on which of those before it this chunk has heard of. The seed is the same for
    // all. (None of the jar's carvers asks. As long as none has, nobody has a number left.)
    CarverRandom random;
    Gaussian left_over[kMostChunks * kMostChunks];
    bool any_left = false;
    for (i32 source_x = chunk_x - kReach; source_x < chunk_x + chunks + kReach; ++source_x)
        for (i32 source_z = chunk_z - kReach; source_z < chunk_z + chunks + kReach; ++source_z) {
            const std::span<const u16> carvers = carvers_at(world, uncached, source_x, source_z);
            for (u32 index = 0; index < carvers.size(); ++index) {
                const wg::Carver& c = wg::kCarvers[carvers[index]];
                random.set_large_feature_seed(static_cast<i64>(static_cast<u64>(seed) + index), source_x, source_z);
                if (!(random.next_float() <= c.probability)) continue;  // isStartChunk
                // (A chunk asks the chunks within eight of it: not all of the square's ask this one.)
                const LegacyRandom begun = random.inner;
                for (u32 waiting = asking(source_x, source_z), same; waiting != 0; waiting &= ~same) {
                    same = waiting;
                    if (UNLIKELY(any_left)) {
                        // Those that come with the same number, or with none.
                        const Gaussian& its = left_over[std::countr_zero(waiting)];
                        for (u32 rest = waiting & (waiting - 1); rest != 0; rest &= rest - 1)
                            if (!alike(left_over[std::countr_zero(rest)], its)) same &= ~(rest & -rest);
                        random.inner = begun, random.gaussian = its, random.asked = false;
                    }
                    const u32 from = static_cast<u32>(tunnels_.size());
                    if (c.canyon)
                        record.carve_canyon(c, random, source_x, source_z);
                    else
                        record.carve_cave(c, random, source_x, source_z);
                    if (LIKELY(!random.asked)) {
                        same = waiting;  // (whatever they came with)
                    } else {
                        any_left = true;
                        for (u32 rest = same; rest != 0; rest &= rest - 1) left_over[std::countr_zero(rest)] = random.gaussian;
                    }
                    for (u32 i = from; i < tunnels_.size(); ++i) tunnels_[i].chunks = same;
                }
            }
        }
}

namespace {

// WorldCarver.carveEllipsoid: the blocks of the chunk inside an ellipsoid, but for those `skip` says no to - the floor of a
// cave, the walls of a canyon. A column of them at a time: `inside(xd * xd, zd * zd, at)` is asked about four heights at once.
template <class Inside>
ALWAYS_INLINE void carve_columns(CarvingMask& mask, i32 chunk_min_x, i32 chunk_min_z, double x, double z,
                                 double horizontal_radius, i32 min_y, i32 max_y, Inside&& inside) {
    // (Java's ints: of a radius beyond them there is nothing left inside.)
    const i32 min_x = std::max(java_sub(java_sub(java_floor(x - horizontal_radius), chunk_min_x), 1), 0);
    const i32 max_x = std::min(java_sub(java_floor(x + horizontal_radius), chunk_min_x), 15);
    const i32 min_z = std::max(java_sub(java_sub(java_floor(z - horizontal_radius), chunk_min_z), 1), 0);
    const i32 max_z = std::min(java_sub(java_floor(z + horizontal_radius), chunk_min_z), 15);
    const i32 count = max_y - min_y;  // the heights min_y + 1 .. max_y
    if (count <= 0) return;
    for (i32 xi = min_x; xi <= max_x; ++xi) {
        const double xd = (static_cast<double>(chunk_min_x + xi) + 0.5 - x) / horizontal_radius;
        for (i32 zi = min_z; zi <= max_z; ++zi) {
            const double zd = (static_cast<double>(chunk_min_z + zi) + 0.5 - z) / horizontal_radius;
            if (xd * xd + zd * zd >= 1.0) continue;
            for (i32 begin = 0; begin < count; begin += 64) {
                const i32 end = std::min(begin + 64, count);
                u64 bits = 0;
                for (i32 i = begin; i < end; i += 4) bits |= static_cast<u64>(inside(xd * xd, zd * zd, i)) << (i - begin);
                if (end - begin < 64) bits &= (u64{1} << (end - begin)) - 1;
                if (bits) mask.carve_run(xi, min_y + 1 + begin, zi, bits);
            }
        }
    }
}

}  // namespace

void CarverArea::mark(i32 chunk_x, i32 chunk_z, CarvingMask& mask) const {
    const i32 min_x = chunk_x * 16, min_z = chunk_z * 16;
    DCHECK(chunk_x >= chunk_x_ && chunk_x < chunk_x_ + chunks_ && chunk_z >= chunk_z_ && chunk_z < chunk_z_ + chunks_);
    const u32 mine = 1u << ((chunk_x - chunk_x_) + (chunk_z - chunk_z_) * kMostChunks);
    const double center_x = static_cast<double>(min_x + 8), center_z = static_cast<double>(min_z + 8);
    constexpr i32 kMost = static_cast<i32>(world::kMostSections) * 16;
    alignas(32) double squares[kMost], floors[kMost];
    for (u32 i = 0; i < tunnels_.size();) {
        const Tunnel& t = tunnels_[i];
        if (!t.reach.meets(min_x, min_z, 16) || !(t.chunks & mine)) {
            i = t.next;
            continue;
        }
        bool reaches_it = true;
        for (u32 d = t.first; d < t.first + t.count; ++d) {
            const Dig& g = digs_[d];
            const double xd = g.x - center_x, zd = g.z - center_z;
            if (!reaches(xd * xd, zd * zd, g.step, t.total, t.thickness)) {
                reaches_it = false;
                break;
            }
            const double max_delta = 16.0 + g.horizontal_radius * 2.0;
            if (std::fabs(xd) > max_delta || !(std::fabs(zd) <= max_delta)) continue;
            if (java_floor(g.x + g.horizontal_radius) < min_x || java_floor(g.x - g.horizontal_radius) > min_x + 16 ||
                java_floor(g.z + g.horizontal_radius) < min_z || java_floor(g.z - g.horizontal_radius) > min_z + 16)
                continue;
            const i32 min_y = std::max(java_sub(java_floor(g.y - g.vertical_radius), 1), mask.min_y);
            const i32 max_y = std::min(java_add(java_floor(g.y + g.vertical_radius), 1), mask.max_y);
            const __m256d one = _mm256_set1_pd(1.0);
            if (t.shape.widths == kNoWidths) {
                // CaveWorldCarver.shouldSkip: under the cave's floor, or outside the ellipsoid.
                for (i32 k = 0; k < max_y - min_y; ++k) {
                    const double yd = (static_cast<double>(min_y + 1 + k) - 0.5 - g.y) / g.vertical_radius;
                    // (Under the floor: as far outside as can be.)
                    squares[k] = yd <= t.shape.floor_level ? 4.0 : yd * yd;
                }
                carve_columns(mask, min_x, min_z, g.x, g.z, g.horizontal_radius, min_y, max_y, [&](double xx, double zz, i32 at) {
                    const __m256d sum =
                        _mm256_add_pd(_mm256_add_pd(_mm256_set1_pd(xx), _mm256_load_pd(squares + at)), _mm256_set1_pd(zz));
                    return static_cast<u32>(_mm256_movemask_pd(_mm256_cmp_pd(sum, one, _CMP_NGE_UQ)));
                });
            } else {
                // CanyonWorldCarver.shouldSkip
                const double* const widths = &widths_[t.shape.widths] + (min_y + 1 - (mask.min_y - 1) - 1);
                for (i32 k = 0; k < max_y - min_y; ++k) {
                    const double yd = (static_cast<double>(min_y + 1 + k) - 0.5 - g.y) / g.vertical_radius;
                    squares[k] = yd * yd / 6.0;
                    floors[k] = widths[k];
                }
                carve_columns(mask, min_x, min_z, g.x, g.z, g.horizontal_radius, min_y, max_y, [&](double xx, double zz, i32 at) {
                    const __m256d sum = _mm256_add_pd(_mm256_mul_pd(_mm256_set1_pd(xx + zz), _mm256_load_pd(floors + at)),
                                                      _mm256_load_pd(squares + at));
                    return static_cast<u32>(_mm256_movemask_pd(_mm256_cmp_pd(sum, one, _CMP_NGE_UQ)));
                });
            }
        }
        i = reaches_it ? i + 1 : t.next;
    }
}

namespace {

// The first bit at or after `from` that is set (or clear); `bits` when there is none.
i32 next_bit(const CarvingMask& m, i32 from, bool set) {
    while (from < m.bits) {
        const u32 word = static_cast<u32>(from) >> 6, bit = static_cast<u32>(from) & 63;
        const u64 rest = (set ? m.words[word] : ~m.words[word]) >> bit;
        if (rest) return std::min(from + std::countr_zero(rest), m.bits);
        from = static_cast<i32>((word + 1) << 6);
    }
    return m.bits;
}

bool has_fluid(u16 state) { return world::flags_of(state) & world::state::kHasFluid; }

}  // namespace

void CarvingMask::begin(const NoiseWorld& world) {
    min_y = world.min_y() + 1;
    max_y = world.min_y() + world.gen_depth() - 1 - 7;
    column = max_y - min_y + 1;
    bits = 256 * column;
    std::memset(words, 0, (static_cast<usize>(bits) + 63) / 64 * sizeof(u64));
}

bool CarvingMask::empty() const {
    for (i32 i = 0; i < (bits + 63) / 64; ++i)
        if (words[i]) return false;
    return true;
}

namespace {

// IntProvider.maxInclusive
i32 most_of(const ft::Int& p) {
    switch (p.op) {
        case ft::IntOp::kConstant: return p.a;
        case ft::IntOp::kWeightedList: {
            i32 most = 0;
            for (i32 i = p.a; i < p.a + p.b; ++i) most = std::max(most, most_of(ft::kInts[ft::kIntEntries[i].value]));
            return most;
        }
        default: return p.b;
    }
}

// Whether anything that a carver begins with may ask its random for a gaussian. (How wide a canyon is at each step is drawn from
// the canyon's own.)
bool asks_gaussians(const ft::Int& p) {
    switch (p.op) {
        case ft::IntOp::kClampedNormal: return true;
        case ft::IntOp::kClamped: return asks_gaussians(ft::kInts[p.c]);
        case ft::IntOp::kWeightedList:
            for (i32 i = p.a; i < p.a + p.b; ++i)
                if (asks_gaussians(ft::kInts[ft::kIntEntries[i].value])) return true;
            return false;
        default: return false;
    }
}
bool asks_gaussians(const wg::Carver& c) {
    for (const wg::FloatProvider* const p :
         {&c.thickness, &c.room_vertical_radius_multiplier, &c.horizontal_radius_multiplier, &c.vertical_radius_multiplier,
          &c.start_vertical_radius_multiplier, &c.floor_level, &c.vertical_rotation, &c.distance_factor, &c.y_scale})
        if (p->kind == wg::FloatKind::kClampedNormal) return true;
    return !c.canyon && asks_gaussians(ft::kInts[c.count]);
}

}  // namespace

CarverArea::Digging CarverArea::digging(u32 biome, const wg::Preset& preset) {
    // The greatest number that is drawn, and how far from nothing any may be.
    const auto top = [](const wg::FloatProvider& p) {
        return static_cast<double>(p.kind == wg::FloatKind::kClampedNormal ? p.d
                                   : p.kind == wg::FloatKind::kConstant    ? p.a
                                                                           : p.b);
    };
    const auto most = [&](const wg::FloatProvider& p) {
        return std::max(std::fabs(static_cast<double>(p.kind == wg::FloatKind::kClampedNormal ? p.c : p.a)), std::fabs(top(p)));
    };
    // The chunks around whose carvers one asks, and those that a square of sixteen asks together.
    constexpr double kLong = (4 * 2 - 1) * 16, kAround = (2 * kReach + 1) * (2 * kReach + 1);
    constexpr double kOfASquare = (2 * kReach + 4) * (2 * kReach + 4);
    const double height = std::max(preset.gen_depth, 16);
    double ns = 0, kept = 0;
    for (const u16 row : carvers_of(biome)) {
        const wg::Carver& c = wg::kCarvers[row];
        // How many begin in a chunk: as if in one of those around all began that may, however seldom that is.
        const double begin = !(c.probability > 0.0f) ? 0.0
                                                     : (static_cast<double>(c.probability) + 1.0 / kAround) *
                                                           (c.canyon ? 1.0 : std::max(most_of(ft::kInts[c.count]), 0));
        // How many ways each is followed for a square (CarverArea::begin): at the most one for every chunk that asks for it.
        const double ways = asks_gaussians(c) ? 16 * kAround / kOfASquare : 1.0;
        // So many ellipsoids of a size for each: those that come upon a chunk - the more, the wider they are, and at the most
        // those of all chunks around -, and of each the part of the chunk's columns that lies in it.
        const auto dig = [&](double ellipsoids, double radius, double upright) {
            const double wide = 1.0 + radius / 8.0, wider = 4.0 + radius / 8.0, across = 2.0 * radius + 2.0;
            const double columns = std::min(across * across, 256.0), high = std::min(2.0 * upright + 2.0, height);
            ns += begin * ellipsoids * std::min(wide * wide, kAround) * (30.0 + 0.3 * columns * high);
            kept += ways * begin * ellipsoids * std::min(wider * wider, kOfASquare) * sizeof(Dig);
        };
        double steps;
        if (c.canyon) {
            steps = kLong * std::max(top(c.distance_factor), 0.0);
            const double radius = 1.5 + most(c.thickness),
                         upright = std::fabs(static_cast<double>(c.vertical_radius_default_factor)) +
                                   std::fabs(static_cast<double>(c.vertical_radius_center_factor));
            dig(0.75 * steps, radius * most(c.horizontal_radius_factor), radius * most(c.y_scale) * upright);
            kept += ways * begin * kOfASquare * height * sizeof(double);  // (how wide it is, by height)
        } else {
            // (One in four begins with a room, and with up to three tunnels more; and a tunnel splits in two narrow ones.)
            steps = 1.4 * 1.5 * kLong;
            const double radius = 1.5 + most(c.thickness) * (c.weird_thickness_bias ? 4.0 : 1.0);
            const double wide = most(c.horizontal_radius_multiplier), high = most(c.vertical_radius_multiplier);
            dig(0.25, 8.5, 8.5 * most(c.room_vertical_radius_multiplier));
            dig(1.4 * 0.75 * kLong / 2, radius * wide, radius * most(c.start_vertical_radius_multiplier) * high);
            dig(1.4 * 0.75 * kLong, 2.5 * wide, 2.5 * high);
        }
        ns += kOfASquare / 16 * (40.0 + ways * begin * steps * 25.0);
        kept += ways * begin * kOfASquare * 1.4 * 3 * sizeof(Tunnel);
    }
    return {static_cast<u64>(std::min(ns, 1e18)), static_cast<u64>(std::min(kept, 1e18))};
}

void mark_carved(const NoiseWorld& world, Sampler& uncached, i32 chunk_x, i32 chunk_z, CarvingMask& mask) {
    thread_local CarverArea area;
    area.begin(world, uncached, chunk_x, chunk_z, 1);
    mask.begin(world);
    area.mark(chunk_x, chunk_z, mask);
}

void apply_carving_mask(const NoiseWorld& world, NoiseChunk& chunk, CarverBiomes& biomes, const CarvingMask& mask,
                        Terrain& terrain) {
    Aquifer& aquifer = chunk.aquifer();
    const i32 min_x = terrain.chunk_x * 16, min_z = terrain.chunk_z * 16;
    // Over the noise there is air, where a pack's settings begin under their dimension and are dug as high as they are long.
    // Vanilla's aquifer has no cells there: up to where it is asked for none it ends in an ArrayIndexOutOfBoundsException, and
    // the server with it. Here such a block stays what it is.
    const i32 noise_top = world.min_y() + world.height() - 1;
    // CarvingMask.visit: every run of marked blocks, a column's part of it at a time, each from its
    // top down.
    for (i32 start = next_bit(mask, 0, true); start < mask.bits;) {
        const i32 end = next_bit(mask, start, false) - 1;
        for (i32 column = start / mask.column; column <= end / mask.column; ++column) {
            const i32 x = column >> 4 & 15, z = column & 15, base = column * mask.column;
            const i32 bottom = std::max(start - base, 0) + mask.min_y;
            const i32 top = std::min(end - base, mask.column - 1) + mask.min_y;
            bool has_grass = false;
            i32 air_from = 0, cell_floor = INT32_MAX;
            for (i32 y = std::min(top, terrain.max_y()); y >= bottom; --y) {
                if (UNLIKELY(y > noise_top) && y <= aquifer.vanilla_skips_above()) continue;
                if (y < cell_floor) {
                    air_from = aquifer.air_from(min_x + x, y, min_z + z);
                    cell_floor = Aquifer::cell_floor(y);
                }
                const u16 old = terrain.block(x, y, z);
                if (wg::kHeightmaps[old] & wg::kUncarvable) continue;
                const u32 block = world::block_of(old);
                if (block == world::block_of(sf::kGrassBlock) || block == world::block_of(sf::kMycelium)) has_grass = true;
                u16 state = world::kAir;
                if (y < air_from) {
                    const u32 substance = aquifer.compute_substance(min_x + x, y, min_z + z, 0.0);
                    if (substance == Aquifer::kSolid) continue;
                    state = static_cast<u16>(substance);
                }
                terrain.set_block(x, y, z, state);
                if (state != world::kAir && aquifer.should_schedule_fluid_update() && has_fluid(state))
                    terrain.mark_post_process(x, y, z);
                if (!has_grass) continue;
                // The dirt that was under the grass is the top of its column now.
                if (world::block_of(terrain.block_or_air(x, y - 1, z)) != world::block_of(sf::kDirt)) continue;
                u16 top_state;
                if (!top_material(world, chunk, biomes, terrain, min_x + x, y - 1, min_z + z, has_fluid(state), top_state))
                    continue;
                terrain.set_block(x, y - 1, z, top_state);
                if (has_fluid(top_state)) terrain.mark_post_process(x, y - 1, z);
            }
        }
        start = next_bit(mask, end + 1, true);
    }
}

}  // namespace worldgen
