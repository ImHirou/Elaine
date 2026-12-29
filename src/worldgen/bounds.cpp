// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/bounds.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <utility>

#include "worldgen/functions.hpp"
#include "worldgen/jmath.hpp"
#include "worldgen/noise.hpp"
#include "worldgen/upscale.hpp"

namespace worldgen {

namespace wg = proto::gen::worldgen;
using wg::Node;
using wg::Op;

namespace {

constexpr float kEndless = std::numeric_limits<float>::infinity();
constexpr Bound kAnything{-kEndless, kEndless, true};

// A layer of Perlin's noise is a mean of what its cell's eight corners say, and a corner no more than the two longer of its three
// ways to the point: 1.036354 at the most, in the middle of a cell's edge or near it. A smeared noise's point is moved along y
// after the mean was weighed: 1.535276. (Found by going through a cell; a little more, for the rounding of the sums.)
constexpr double kMostOfPerlin = 1.04, kMostOfSmeared = 1.54;

// A place is within thirty million blocks, a frequency no more than 2^63: with a scale beyond this a place may have no end.
constexpr double kMostScale = 1e270;

Bound joined(const Bound& a, const Bound& b) { return {std::min(a.least, b.least), std::max(a.most, b.most), a.nan || b.nan}; }
// For what is several operations on the way, each of which rounds: by a part of the number, or next to nothing by the least there
// is.
Bound with_room(const Bound& a) {
    if (a.endless()) return {-kEndless, kEndless, a.nan};
    const float size = std::fabs(a.least) + std::fabs(a.most), room = size == 0.0f ? 0.0f : size * 1e-5f + 1e-43f;
    return {a.least - room, a.most + room, a.nan};
}
Bound sum(const Bound& a, const Bound& b) {
    const bool lost = (a.most == kEndless && b.least == -kEndless) || (a.least == -kEndless && b.most == kEndless);
    const float least = a.least + b.least, most = a.most + b.most;
    return {least != least ? -kEndless : least, most != most ? kEndless : most, a.nan || b.nan || lost};
}
Bound turned(const Bound& a) { return {-a.most, -a.least, a.nan}; }
Bound product(const Bound& a, const Bound& b) {
    const bool lost = (a.may_be(0.0f) && b.endless()) || (b.may_be(0.0f) && a.endless());
    float least = kEndless, most = -kEndless;
    for (const float x : {a.least, a.most})
        for (const float y : {b.least, b.most}) {
            const float v = x * y;
            least = std::min(least, v != v ? 0.0f : v), most = std::max(most, v != v ? 0.0f : v);
        }
    return {least, most, a.nan || b.nan || lost};
}
Bound quotient(const Bound& a, const Bound& b) {
    if (b.may_be(0.0f)) return {-kEndless, kEndless, a.nan || b.nan || a.may_be(0.0f) || (a.endless() && b.endless())};
    float least = kEndless, most = -kEndless;
    for (const float x : {a.least, a.most})
        for (const float y : {b.least, b.most}) {
            const float v = x / y;
            least = std::min(least, v != v ? 0.0f : v), most = std::max(most, v != v ? 0.0f : v);
        }
    return {least, most, a.nan || b.nan || (a.endless() && b.endless())};
}
template <class F>
Bound monotonic(const Bound& a, F&& f) {
    const float x = f(a.least), y = f(a.most);
    if (x != x || y != y) return kAnything;
    return {std::min(x, y), std::max(x, y), a.nan};
}
// `alpha` from the one to the other: between them where it is between nothing and one - and the one or the other, where it is
// known to be that -, else as far beyond as it says. (At one it is the other as it stands, and not what is reckoned there, which
// has lost the last places of the smaller of the two.)
Bound mixed(const Bound& alpha, const Bound& first, const Bound& second) {
    if (alpha.least == 0.0f && alpha.most == 0.0f && !alpha.nan) return first;
    if (alpha.least == 1.0f && alpha.most == 1.0f && !alpha.nan) return second;
    const Bound across = sum(second, turned(first));
    Bound its = sum(first, product(alpha, across));
    if (alpha.least >= 0.0f && alpha.most <= 1.0f && !its.nan) its = joined(first, second);
    if (alpha.may_be(1.0f)) its = joined(its, second);
    return with_room(its);
}

bool power_of_two(double v) {
    int exponent;
    return v == 0.0 || (std::frexp(v, &exponent) == 0.5 && std::abs(exponent) < 200);  // (and nothing comes to its end)
}

}  // namespace

bool Bound::endless() const { return least == -kEndless || most == kEndless; }

Bound bound_of(const Node& n, const Bound& a, const Bound& b, const Bound& c) {
    const Bound f0{n.f0, n.f0, n.f0 != n.f0};
    switch (n.op) {
        case Op::kConstant: return f0;
        case Op::kGradient:
        case Op::kGradientRepeat:
        case Op::kGradientMirror: {
            // (It goes one way between two places: clamped to them, or beginning anew behind them. How far a place lies from the
            // one it begins at is an int, as Java has it: of two that are further apart than that it may be any.)
            const auto at = [&](i64 relative) { return n.f0 + static_cast<float>(relative) * n.f1; };
            i64 from = 0, to = n.i1;
            if (n.op == Op::kGradient) from = i64{n.i1} - n.i0, to = i64{n.i2} - n.i0;
            if (from < INT32_MIN || to > INT32_MAX) from = INT32_MIN, to = INT32_MAX;
            const float x = at(from), y = at(to);
            return {std::min(x, y), std::max(x, y), false};
        }
        case Op::kDistanceToPoint: return {0.0f, 1e20f, false};  // (of three ints, the square of each)
        case Op::kEndIslands: return {-0.84375f, 0.5625f, false};
        case Op::kAdd: return sum(a, b);
        case Op::kSub: return sum(a, turned(b));
        case Op::kMul: return product(a, b);
        case Op::kDiv: return quotient(a, b);
        // (Over a volume the left one stays where the right one is no number: "if (rightValue < left)".)
        case Op::kMin: return {std::min(a.least, b.least), b.nan ? a.most : std::min(a.most, b.most), a.nan || b.nan};
        case Op::kMax: return {b.nan ? a.least : std::max(a.least, b.least), std::max(a.most, b.most), a.nan || b.nan};
        case Op::kConstAdd: return sum(a, f0);
        case Op::kConstMul: return product(a, f0);
        case Op::kConstMin: return {std::min(a.least, n.f0), std::min(a.most, n.f0), a.nan || f0.nan};
        case Op::kConstMax: return {std::max(a.least, n.f0), std::max(a.most, n.f0), a.nan || f0.nan};
        case Op::kConstSub: return sum(f0, turned(a));
        case Op::kConstDiv: return quotient(f0, a);
        case Op::kReciprocal: return quotient({1.0f, 1.0f, false}, a);
        case Op::kNegate: return turned(a);
        case Op::kAbs: {
            const float x = std::fabs(a.least), y = std::fabs(a.most);
            return {a.may_be(0.0f) ? 0.0f : std::min(x, y), std::max(x, y), a.nan};
        }
        case Op::kSquare: {
            const float x = a.least * a.least, y = a.most * a.most;
            return {a.may_be(0.0f) ? 0.0f : std::min(x, y), std::max(x, y), a.nan};
        }
        case Op::kCube: return monotonic(a, [](float v) { return (v * v) * v; });
        case Op::kSqueeze: {
            const auto squeezed = [](float v) {
                const float x = std::clamp(v, -1.0f, 1.0f);
                return x / 2.0f - (x * x) * x / 24.0f;
            };
            const Bound its = monotonic(a, squeezed);
            return {its.least - 1e-6f, its.most + 1e-6f, its.nan};
        }
        case Op::kLeakyRelu: return monotonic(a, [&](float v) { return v > 0.0f ? v : v * n.f0; });
        case Op::kClamp: return monotonic(a, [&](float v) { return std::min(std::max(v, n.f0), n.f1); });
        case Op::kSqrt: {
            Bound its = monotonic({std::max(a.least, 0.0f), std::max(a.most, 0.0f), a.nan}, [](float v) { return std::sqrt(v); });
            its.nan |= a.least < 0.0f;
            return its;
        }
        case Op::kLog: {
            Bound its = with_room(monotonic({std::max(a.least, 0.0f), std::max(a.most, 0.0f), a.nan},
                                            [](float v) { return jmath::logf(static_cast<double>(v)); }));
            its.nan |= a.least < 0.0f;
            return its;
        }
        case Op::kSign:
            return {a.least > 0.0f    ? 1.0f
                    : a.least == 0.0f ? 0.0f
                                      : -1.0f,
                    a.most > 0.0f    ? 1.0f
                    : a.most == 0.0f ? 0.0f
                                     : -1.0f,
                    a.nan};
        case Op::kRound: return monotonic(a, [&](float v) { return round_to_integer(v, n.axis); });
        case Op::kRoundTo: {
            // No further from the number than the multiple is wide - where that is one that can be divided by.
            const float wide = std::max(std::fabs(b.least), std::fabs(b.most));
            const bool tiny = b.least < 1e-20f && b.most > -1e-20f, far = a.least < -1e15f || a.most > 1e15f;
            if (a.nan || !b.plain() || tiny || far) return kAnything;
            // (Math.round and Mth.floor stop at the last int: of a number that is more multiples than that comes less.)
            const float narrow = std::min(std::fabs(b.least), std::fabs(b.most));
            const bool stops = std::max(std::fabs(a.least), std::fabs(a.most)) / narrow > 2e9f;
            const Bound its{a.least - wide, a.most + wide, false};
            return with_room(stops ? joined(its, {0.0f, 0.0f, false}) : its);
        }
        case Op::kPowConstExponent:
        case Op::kPowConstBase: {
            // (Of a number that is no less than nought it goes one way as the other grows.)
            const bool by = n.op == Op::kPowConstBase;
            if (by ? !(n.d0 > 0.0) : a.least < 0.0f || (n.d0 < 0.0 && a.may_be(0.0f))) return kAnything;
            // (Whose last bit is nobody's promise: hence some room.)
            return with_room(monotonic(a, [&](float v) {
                const double x = static_cast<double>(v);
                return by ? jmath::powf(n.d0, x) : jmath::powf(x, n.d0);
            }));
        }
        case Op::kRangeChoice: return joined(b, c);
        case Op::kRangeChoiceConst: return {std::min(n.f2, n.f3), std::max(n.f2, n.f3), false};
        case Op::kLerp: return mixed(a, b, c);
        case Op::kLerpConstFirst: return mixed(a, f0, b);
        case Op::kLerpConstSecond: return mixed(a, b, f0);
        case Op::kUpscale: {
            // (Weights that come to one, and none below nought but a cubic's, of which two are, an eighth together at the most:
            // so far beyond the least and the most it goes, along each axis. What lies between two corners may run over where
            // neither does. And of a number and itself comes that number but for the last place, or nought of nought.)
            if (a.least == a.most && a.least == 0.0f && !a.nan) return a;
            Bound its = a;
            for (u32 axis = 0; axis < 3; ++axis)
                if (upscale_of(n.list, axis) == Upscale::kCubic) {
                    const float over = (its.most - its.least) * 0.125f + (std::fabs(its.least) + std::fabs(its.most)) * 1e-6f;
                    its.least -= over, its.most += over;
                }
            its = with_room(its);
            its.nan |= its.endless();
            return its;
        }
        case Op::kCache:
        case Op::kBlendDensity:
        case Op::kUpscaleNearest:
        case Op::kDomainWarp:
        case Op::kDomainWarpFlat:
        case Op::kDomainWarpConst:
        case Op::kSliceX:
        case Op::kSliceY:
        case Op::kSliceZ:
        case Op::kSliceXz: return a;
        case Op::kContextBound:
            if (n.i0 == wg::kContextBeardifier) return {-1e6f, 1e6f, false};  // (a few pieces' shares of one or two each)
            return a;
        case Op::kFindTopSurface: {
            // (From the last step below the upper bound down - or from anywhere, where that is no number or beyond an int:
            // Sampler::top_of.)
            const float lower = static_cast<float>(n.i0);
            constexpr float kInt = 2.1e9f;
            if (!b.plain() || b.least < -kInt || b.most > kInt) return {lower, 2147483648.0f, false};
            return {lower, std::max(lower, b.most + 1.0f + std::fabs(b.most) * 1e-5f), false};
        }
        default: return kAnything;  // (kPow; and what Bounds knows)
    }
}

// CubicSpline.Multipoint.sample: between two points a mean of what they say and no more than a quarter of what their slopes add;
// beyond the first and the last a straight line, as far as the coordinate goes.
Bound Bounds::of_curve(u32 row, const Node& n) const {
    const wg::Spline& curve = program_.splines[row];
    const Bound input = all_[program_.coordinates[static_cast<u32>(n.i0) + curve.coordinate]];
    if (!input.plain()) return kAnything;
    const wg::SplinePoint* const points = &program_.points[curve.first_point];
    const auto value = [&](u32 i) {
        return points[i].spline < 0 ? Bound{points[i].value, points[i].value, false}
                                    : of_curve(static_cast<u32>(points[i].spline), n);
    };
    Bound its{kEndless, -kEndless, false}, before{};
    for (u32 i = 0; i < curve.points; ++i) {
        const Bound here = value(i);
        const float slope = points[i].derivative, location = points[i].location;
        // (Reckoned in numbers of twice the length: which says nothing of what runs over on the way.)
        constexpr float kSteep = 1e30f;
        if (!(std::fabs(slope) < kSteep && std::fabs(location) < kSteep / std::max(1.0f, std::fabs(slope))) ||
            !(std::fabs(here.least) < kSteep && std::fabs(here.most) < kSteep))
            return kAnything;
        const auto line = [&](float to) {
            const Bound way{slope * (to - location), slope * (to - location), false};
            its = joined(its, sum(here, way));
        };
        its = joined(its, here);
        if (i == 0 && input.least < location && slope != 0.0f) line(input.least);
        if (i + 1u == curve.points && input.most > location && slope != 0.0f) line(input.most);
        if (i != 0) {
            const wg::SplinePoint& last = points[i - 1];
            const float across = location - last.location;
            if (!(across < kEndless)) return kAnything;
            // (Nobody has looked whether they are in order, and a pack's may have two at one place. The search for where a number
            // lies ends between a point that it is not below and one that it is: never between two of which the second is no
            // further than the first.)
            if (across <= 0.0f) {
                before = here;
                continue;
            }
            // CubicSpline.Multipoint.sample between two of them. What it comes to grows with either's value, whatever the place
            // between: so the most of it is that of the most of both, and the least that of the least.
            const double d1 = static_cast<double>(last.derivative) * static_cast<double>(across),
                         d2 = static_cast<double>(slope) * static_cast<double>(across);
            const auto end = [&](double y1, double y2, bool most) {
                const double a = d1 - (y2 - y1), b = -d2 + (y2 - y1);
                const auto at = [&](double t) { return y1 + t * (y2 - y1) + t * (1.0 - t) * (a + t * (b - a)); };
                // (Where its slope is nought: 3 (a - b) t^2 + 2 (b - 2 a) t + a + y2 - y1.)
                double out = most ? std::max(y1, y2) : std::min(y1, y2);
                const double p = 3.0 * (a - b), q = 2.0 * (b - 2.0 * a), r = a + y2 - y1;
                const auto look = [&](double t) {
                    if (t > 0.0 && t < 1.0) out = most ? std::max(out, at(t)) : std::min(out, at(t));
                };
                if (const double under = q * q - 4.0 * p * r; p != 0.0 && under >= 0.0)
                    look((-q + std::sqrt(under)) / (2.0 * p)), look((-q - std::sqrt(under)) / (2.0 * p));
                if (q != 0.0) look(-r / q);  // (of a line, or all but one)
                return static_cast<float>(out);
            };
            const auto value_of = [](float v) { return static_cast<double>(v); };
            its = joined(its, {end(value_of(before.least), value_of(here.least), false),
                               end(value_of(before.most), value_of(here.most), true), here.nan || before.nan});
        }
        before = here;
    }
    if (its.nan || its.endless()) return kAnything;
    return with_room(its);
}

Program Program::in_place() {
    const auto all = [](const auto& rows) { return std::span(rows.begin(), rows.end()); };
    return {all(wg::kNodes), all(wg::kSelect), all(wg::kSplineCoordinates), all(wg::kSplines), all(wg::kSplinePoints)};
}

float Bounds::most_of(std::span<const float> amplitudes, bool smeared) {
    double most = 0.0;
    for (const float a : amplitudes) most += std::fabs(static_cast<double>(a)) * (smeared ? kMostOfSmeared : kMostOfPerlin);
    return static_cast<float>(most);
}

Bounds::Bounds(const Program& program, std::vector<float> noise_most, std::vector<float> blended_most)
    : program_(program), noise_most_(std::move(noise_most)), blended_most_(std::move(blended_most)) {
    work_out();
}

Bounds::Bounds(const Noises& noises) : program_(Program::in_place()) {
    std::vector<float> amplitudes;
    const auto of = [&](const Noise& n) {
        amplitudes.clear();
        for (u32 i = 0; i < n.count; ++i) amplitudes.push_back(n.layers[i].amplitude);
        return most_of(amplitudes, n.smeared);
    };
    for (u32 i = 0; i < noises.count(); ++i) noise_most_.push_back(of(noises[i]));
    for (u32 i = 0; i < 3 * noises.sets(); ++i) blended_most_.push_back(of(noises.sampled(wg::kBlendedNoise + i)));
    work_out();
}

void Bounds::work_out() {
    // (A node comes behind those it reads.)
    const u32 count = static_cast<u32>(program_.nodes.size());
    all_.reserve(count);
    same_.resize(count), steady_.resize(count), level_.resize(count), layered_.resize(count);
    for (u32 i = 0; i < count; ++i) {
        const Node& n = program_.nodes[i];
        const auto of = [&](u16 part) { return part < i ? all_[part] : kAnything; };
        const auto noise = [&](float by, bool lost) {
            const float most = noise_most(n.noise) * by;
            return most == kEndless ? kAnything : Bound{-most, most, lost};
        };
        const bool far = !(std::fabs(n.d0) < kMostScale) || !(std::fabs(n.d1) < kMostScale);
        switch (n.op) {
            case Op::kNoise: all_.push_back(noise(1.0f, far)); break;
            case Op::kShiftB: all_.push_back(noise(4.0f, false)); break;
            case Op::kShiftedXzNoise: all_.push_back(noise(1.0f, far || !of(n.a).plain() || !of(n.b).plain())); break;
            case Op::kShiftedXyzNoise:
                all_.push_back(noise(1.0f, far || !of(n.a).plain() || !of(n.b).plain() || !of(n.c).plain()));
                break;
            case Op::kSpline: all_.push_back(of_curve(n.list, n)); break;
            case Op::kIntervalSelect: {
                Bound its = of(program_.select[n.list]);
                for (u32 k = 1; k < n.count; ++k) its = joined(its, of(program_.select[n.list + k]));
                all_.push_back(its);
                break;
            }
            default: all_.push_back(bound_of(n, of(n.a), of(n.b), of(n.c)));
        }
    }
    find_beyond();
    for (u32 i = 0; i < count; ++i) {
        layered_[i] = find_layered(i), same_[i] = find_same(i);
        steady_[i] = find_steady(i), level_[i] = find_level(i);
    }
}

// A cache knows the last single place it was asked about by a number of 64 bits, of which the height has twelve and either way 26
// (BlockPos.asLong): asked at y 4096 it says what it has for y 0. No block of a world lies so far out; a slice may, and a search
// for a surface from above. A cache under one of those is nobody's to count on, whoever else asks it.
void Bounds::find_beyond() {
    const u32 count = static_cast<u32>(program_.nodes.size());
    beyond_.assign(count, false);
    constexpr i32 kFar = 1 << 25, kLow = -2048, kHigh = 2047;
    const auto along = [](i32 at) { return at >= -kFar && at < kFar; };
    const auto up = [](i32 at) { return at >= kLow && at <= kHigh; };
    std::vector<u32> open;
    for (u32 i = 0; i < count; ++i) {
        const Node& n = program_.nodes[i];
        bool within = true;
        switch (n.op) {
            case Op::kSliceX:
            case Op::kSliceZ: within = along(n.i0); break;
            case Op::kSliceXz: within = along(n.i0) && along(n.i1); break;
            case Op::kSliceY: within = up(n.i0); break;
            case Op::kFindTopSurface:
                within = up(n.i0) && all_[n.b].plain() && all_[n.b].most <= static_cast<float>(kHigh);
                break;
            // (Those further off than a cell is large - an upscale's - are not: it is no more than 64.)
            case Op::kDomainWarp:
            case Op::kDomainWarpFlat:
            case Op::kDomainWarpConst: {
                const auto near = [](const Bound& by, float most) { return by.plain() && by.least >= -most && by.most <= most; };
                constexpr float kNear = 1 << 20, kNearUp = 1024;
                const auto of = [](i32 by) { return Bound{static_cast<float>(by), static_cast<float>(by), false}; };
                if (n.op == Op::kDomainWarpConst)
                    within = near(of(n.i0), kNear) && near(of(n.i1), kNearUp) && near(of(n.i2), kNear);
                else if (n.op == Op::kDomainWarpFlat)
                    within = near(all_[n.b], kNear) && near(all_[n.c], kNear);
                else
                    within = near(all_[n.b], kNear) && near(all_[n.c], kNearUp) && near(all_[n.list], kNear);
                break;
            }
            default: break;
        }
        if (!within) open.push_back(n.a);
    }
    while (!open.empty()) {
        const u32 node = open.back();
        open.pop_back();
        if (beyond_[node]) continue;
        beyond_[node] = true;
        each_part(program_, node, [&](u32 part) { open.push_back(part); });
    }
}

bool Bounds::find_level(u32 node) const {
    const Node& n = program_.nodes[node];
    switch (n.op) {
        case Op::kSliceY:
        case Op::kEndIslands:
        case Op::kShiftB: return true;
        case Op::kGradient:
        case Op::kGradientRepeat:
        case Op::kGradientMirror: return n.axis != 1;
        case Op::kDistanceToPoint: return false;
        case Op::kNoise: return n.d1 == 0.0;
        case Op::kShiftedXzNoise:
        case Op::kShiftedXyzNoise:
            if (n.d1 != 0.0) return false;
            break;
        case Op::kContextBound:
            if (n.i0 == wg::kContextBeardifier) return false;
            break;
        case Op::kUpscale:  // (up a cell of several blocks the weights of one number and itself round in ways of their own)
            if (n.i1 != 1 && upscale_of(n.list, 1) != Upscale::kNearest) return false;
            break;
        default: break;
    }
    bool level = true;
    each_part(program_, node, [&](u32 part) { level = level && level_[part]; });
    return level;
}

// Whether a layer of it is not what the same layer is in a volume of several: an upscale goes along z in steps where all that is
// asked for lies on the floors of its cells, and by weights where not (PolymorphicUpscaler.fillCellZy).
bool Bounds::find_layered(u32 node) const {
    const Node& n = program_.nodes[node];
    if (n.op == Op::kSliceY || n.op == Op::kSliceXz) return n.op == Op::kSliceXz && layered_[n.a];
    const Upscale up = upscale_of(n.list, 1);
    if (n.op == Op::kUpscale && n.i1 != 1 && up != Upscale::kNearest && exact_on_corner(up) &&
        upscale_of(n.list, 2) == Upscale::kLinear)
        return true;
    bool layered = false;
    each_part(program_, node, [&](u32 part) { layered = layered || layered_[part]; });
    return layered;
}

u8 Bounds::find_steady(u32 node) const {
    const Node& n = program_.nodes[node];
    u8 steady = kVolume | kValue | kAlone;
    each_part(program_, node, [&](u32 part) { steady &= steady_[part]; });
    // (A quick way may give a nought its other sign. That is no matter, but where something is divided by it.)
    const auto divides = [&](u32 by) { return !all_[by].may_be(0.0f) && !all_[by].nan; };
    switch (n.op) {
        case Op::kReciprocal:
        case Op::kConstDiv: return divides(n.a) ? steady : 0;
        case Op::kDiv: return divides(n.b) ? steady : 0;
        case Op::kPow: return divides(n.a) || (all_[n.b].least >= 0.0f && !all_[n.b].nan) ? steady : 0;
        case Op::kPowConstExponent: return divides(n.a) || n.d0 >= 0.0 ? steady : 0;
        case Op::kCache:
            if (beyond_[node]) return 0;
            return static_cast<u8>((steady & (kVolume | kAlone)) | (same_[n.a] ? kValue | kAlone : 0));
        case Op::kUpscale:
            // (Where a volume ends on a corner the cell behind it is not looked at, whose corners would else have come in with a
            // weight of nought: the same, but where one of them is no number or has no end. And whoever asks for a layer of it by
            // itself is to know what that may be: `layered`.)
            if (!all_[n.a].plain() || !all_[node].plain()) return 0;
            return (steady_[n.a] & (kVolume | kValue)) == (kVolume | kValue) ? steady
                                                                             : steady & kVolume;  // (a value: of the corners)
        case Op::kFindTopSurface:  // (which goes down a column by value, over a volume too)
            return static_cast<u8>((steady_[n.a] & kValue ? steady_[n.b] & kVolume : 0) |
                                   (steady & kValue ? kValue | kAlone : 0));
        case Op::kUpscaleNearest:  // (of as many layers as there are cells in what is asked for)
            if (layered_[n.a]) return 0;
            [[fallthrough]];
        case Op::kDomainWarpConst:
        case Op::kSliceX:
        case Op::kSliceY:
        case Op::kSliceZ:
        case Op::kSliceXz:  // (another block than the one that is asked about)
            return static_cast<u8>((steady & (kVolume | kValue)) | (steady & kValue ? kAlone : 0));
        case Op::kDomainWarp:
        case Op::kDomainWarpFlat:  // (over a volume by value or over a box, whichever is the less)
            return static_cast<u8>((steady & kVolume && steady_[n.a] & kValue && same_[n.a] ? kVolume : 0) |
                                   (steady & kValue ? kValue | kAlone : 0));
        default: return steady;
    }
}

bool Bounds::find_same(u32 node) const {
    const Node& n = program_.nodes[node];
    const auto a = [&] { return same_[n.a]; };
    const auto b = [&] { return same_[n.b]; };
    const auto c = [&] { return same_[n.c]; };
    // (What divides may not be a nought: the two ways may give it another sign, and what comes of it another end.)
    const auto divides = [&](u32 by) { return !all_[by].may_be(0.0f) && !all_[by].nan; };
    switch (n.op) {
        case Op::kConstant:
        case Op::kGradient:
        case Op::kGradientRepeat:
        case Op::kGradientMirror:
        case Op::kDistanceToPoint:
        case Op::kEndIslands:
        case Op::kShiftB: return true;
        case Op::kNoise: return n.noise < wg::kBlendedNoise && power_of_two(n.d0) && power_of_two(n.d1);
        case Op::kShiftedXzNoise: return a() && b();  // (sampled at points in both ways)
        case Op::kShiftedXyzNoise: return a() && b() && c();
        case Op::kSpline:
            for (u32 i = 0; i < n.count; ++i)
                if (!same_[program_.coordinates[static_cast<u32>(n.i0) + i]]) return false;
            return true;
        case Op::kIntervalSelect:
            for (u32 k = 0; k < n.count; ++k)
                if (!same_[program_.select[n.list + k]]) return false;
            return a();
        case Op::kMul: return a() && b() && all_[n.b].plain();
        case Op::kDiv: return a() && b() && divides(n.b);
        case Op::kMin: return a() && b() && !all_[n.b].nan && all_[n.b].least >= n.f0;
        case Op::kMax: return a() && b() && !all_[n.b].nan && all_[n.b].most <= n.f0;
        case Op::kPow: return a() && b() && divides(n.a);
        case Op::kPowConstExponent: return a() && (n.d0 > 0.0 || divides(n.a));
        case Op::kConstDiv:
        case Op::kReciprocal: return a() && divides(n.a);
        case Op::kAdd:
        case Op::kSub:
        case Op::kRoundTo:
        case Op::kLerpConstFirst:
        case Op::kLerpConstSecond:
        case Op::kFindTopSurface: return a() && b();
        case Op::kRangeChoice:
        case Op::kDomainWarpFlat:
        case Op::kLerp: return a() && b() && c();
        case Op::kContextBound: return n.i0 != wg::kContextBeardifier && a();
        case Op::kUpscale: return false;
        case Op::kDomainWarp: return a() && b() && c() && same_[n.list];
        case Op::kConstAdd:
        case Op::kConstMul:
        case Op::kConstMin:
        case Op::kConstMax:
        case Op::kConstSub:
        case Op::kAbs:
        case Op::kCube:
        case Op::kNegate:
        case Op::kSquare:
        case Op::kSqueeze:
        case Op::kLeakyRelu:
        case Op::kClamp:
        case Op::kSqrt:
        case Op::kLog:
        case Op::kSign:
        case Op::kRound:
        case Op::kPowConstBase:
        case Op::kRangeChoiceConst:
        case Op::kUpscaleNearest:
        case Op::kDomainWarpConst:
        case Op::kSliceX:
        case Op::kSliceY:
        case Op::kSliceZ:
        case Op::kSliceXz:
        case Op::kBlendDensity: return a();
        case Op::kCache: return a() && !beyond_[node];
    }
    return false;
}

}  // namespace worldgen
