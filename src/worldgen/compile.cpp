// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/compile.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <type_traits>
#include <utility>

#include "worldgen/mth.hpp"
#include "worldgen/upscale.hpp"

namespace worldgen {

namespace wg = proto::gen::worldgen;
using wg::Node;
using wg::Op;

namespace {

constexpr u32 kMostRows = 0xFFFF;  // (a row is a u16 wherever another names it)

// What stands in a row, for whoever asks whether there is one like it.
template <class... T>
std::string bytes_of(const T&... all) {
    std::string out;
    (out.append(reinterpret_cast<const char*>(&all), sizeof all), ...);
    return out;
}

template <class T, usize N>
std::vector<T> own(const T (&rows)[N]) {
    return {std::begin(rows), std::end(rows)};
}

float cube(float x) { return (x * x) * x; }                               // Mth.cube
float leaky(float x, float factor) { return x > 0.0f ? x : x * factor; }  // UnaryFunction.LeakyReLUSampler.apply
float squeeze(float x) {                                                  // UnaryFunction.SqueezeSampler.apply
    const float c = clamp(x, -1.0f, 1.0f);
    return c / 2.0f - cube(c) / 24.0f;
}

}  // namespace

ProgramRows ProgramRows::of_the_jar() {
    return {
        own(wg::jar::kNodes),   own(wg::jar::kSelect),       own(wg::jar::kSelectThresholds), own(wg::jar::kSplineCoordinates),
        own(wg::jar::kSplines), own(wg::jar::kSplinePoints), own(wg::jar::kBlendedLayers)};
}

u32 Compiler::no(std::string what) {
    if (!failed_) why_ = std::move(what);
    failed_ = true;
    return kNone;
}

u32 Compiler::sampler(u32 function, std::string& why) {
    if (!functions_.ends(function, why)) return kNone;
    failed_ = false;
    const u32 made = node(slice(rewrite(function), kAllAxes));
    if (failed_) return why = why_, kNone;
    return made;
}

// ---------------------------------------------------------------------------- rewriting

// Every function that one is made of in the place of what `rule` makes of it (DensityFunction.rewriteChildren).
template <class Rule>
u32 Compiler::rebuilt(u32 f, Rule&& rule) {
    Function its = functions_[f];
    for (u32* const part : {&its.a, &its.b, &its.c})
        if (*part != kNone) *part = rule(*part);
    if (its.list != kNone && its.kind == Function::kIntervalSelect) {
        Choice choice = functions_.choice(its.list);
        for (u32& part : choice.functions) part = rule(part);
        its.list = functions_.add(std::move(choice));
    }
    if (its.kind == Function::kDomainWarp) its.list = rule(its.list);
    if (its.list != kNone && its.kind == Function::kSpline) its.list = rebuilt_curve(its.list, rule);
    return functions_.add(its);
}
template <class Rule>
u32 Compiler::rebuilt_curve(u32 curve, Rule&& rule) {
    Curve its = functions_.curve(curve);
    its.coordinate = rule(its.coordinate);
    for (Curve::Point& p : its.points)
        if (p.curve != kNone) p.curve = rebuilt_curve(p.curve, rule);
    return functions_.add(std::move(its));
}

// DensityFunctionCompiler$1.rewrite: "function = INLINE_REFERENCE.rewrite(function); if (function instanceof CacheFunction cache)
// return reuseOrPrepareCache(cache); return function.rewriteChildren(this)".
u32 Compiler::rewrite(u32 f) {
    if (failed_) return f;
    if (const auto at = rewritten_.find(f); at != rewritten_.end()) return at->second;
    u32 its = f;
    if (functions_[its].kind == Function::kReference) {
        its = functions_.defined(static_cast<u32>(functions_[its].i0));
        if (its == kNone) return no("Unbound value"), f;
    }
    const u32 made = functions_[its].kind == Function::kCache ? prepare(functions_[its].a)
                                                              : rebuilt(its, [&](u32 part) { return rewrite(part); });
    return rewritten_[f] = made;
}

// The key is what the cache was written over, ahead of any rewriting: a function that is named, and the same one written out,
// are two caches.
u32 Compiler::prepare(u32 input) {
    if (const auto at = prepared_of_.find(input); at != prepared_of_.end()) return at->second;
    // (Its number is taken before what is in it takes any.)
    const usize id = prepared_.size();
    prepared_.push_back({Interval::none(), 0, 0});
    const u32 made = slice(rewrite(input), kAllAxes), sampled = node(made);
    if (failed_) return input;
    Node n{};
    n.op = Op::kCache, n.i0 = static_cast<i32>(id), n.a = static_cast<u16>(sampled);
    prepared_[id] = {range(made), axes(made), put(n)};
    Function f;
    f.kind = Function::kPrepared, f.i0 = static_cast<i32>(id);
    return prepared_of_[input] = functions_.add(f);
}

u32 Compiler::slice(u32 f, u8 parent) {
    const Function::Kind kind = functions_[f].kind;
    if (failed_ || kind == Function::kConstant) return f;  // shouldSkip
    const u64 key = u64{f} << 3 | parent;
    if (const auto at = sliced_.find(key); at != sliced_.end()) return at->second;
    const u8 its = axes(f);
    u32 made = rebuilt(f, [&](u32 part) { return slice(part, its); });
    if (its != parent) {
        // removeAxes: those that are not asked for any more, but for the ones it is a slice along already.
        u8 removed = static_cast<u8>(parent & ~its);
        for (u32 at = made; functions_[at].kind == Function::kSlice; at = functions_[at].a)
            removed = static_cast<u8>(removed & ~(1u << functions_[at].which));
        for (const u8 axis : {u8{0}, u8{2}, u8{1}})  // x, then z, then y
            if (removed >> axis & 1) {
                Function s;
                s.kind = Function::kSlice, s.which = axis, s.a = made;
                made = functions_.add(s);
            }
    }
    return sliced_[key] = made;
}

u8 Compiler::axes(u32 f) {
    if (const auto at = axes_.find(f); at != axes_.end()) return at->second;
    const Function n = functions_[f];
    u8 its = 0;
    functions_.each_part(n, [&](u32 part) { its |= axes(part); });
    switch (n.kind) {
        case Function::kReference: its = axes(functions_.defined(static_cast<u32>(n.i0))); break;
        case Function::kBlendAlpha:
        case Function::kBlendOffset:
        case Function::kEndOuterIslands:
        case Function::kShiftA:
        case Function::kShiftB: its = kX | kZ; break;
        case Function::kBeardifier:
        case Function::kDistanceToPoint:
        case Function::kShift:
        case Function::kOldBlendedNoise: its = kAllAxes; break;
        case Function::kNoise:
            if (n.d0 != 0.0) its |= kX | kZ;
            if (n.d1 != 0.0) its |= kY;
            break;
        case Function::kGradient: its = static_cast<u8>(1u << n.which); break;
        case Function::kSlice: its = static_cast<u8>(its & ~(1u << n.which)); break;
        case Function::kFindTopSurface: its = static_cast<u8>(its & ~kY); break;
        case Function::kPrepared: its = prepared_[static_cast<usize>(n.i0)].axes; break;
        default: break;
    }
    return axes_[f] = its;
}

// ---------------------------------------------------------------------------- ranges

Interval Compiler::range(u32 f) {
    if (const auto at = ranges_.find(f); at != ranges_.end()) return at->second;
    const Interval its = worked_out(functions_[f]);
    if (failed_) return Interval::none();
    return ranges_[f] = its;
}

Interval Compiler::worked_out(const Function& of) {
    const Function n = of;  // (a row may move while others are added)
    Intervals i;
    const auto two = [&](u32 a, u32 b, auto&& f) {
        const Interval first = range(a), second = range(b);
        return f(first, second);
    };
    const auto of_noise = [&] {
        return n.i0 >= 0 && static_cast<u32>(n.i0) < noises_.size() ? noises_[static_cast<u32>(n.i0)] : Interval::none();
    };
    Interval its = Interval::none();
    switch (n.kind) {
        case Function::kConstant: its = i.of_exact(n.f0); break;
        case Function::kReference: return range(functions_.defined(static_cast<u32>(n.i0)));
        case Function::kBlendAlpha: its = i.of(0.0f, 1.0f); break;
        case Function::kBlendOffset:
        case Function::kBeardifier: its = Interval::infinite(); break;
        case Function::kNoise: its = of_noise(); break;
        case Function::kEndOuterIslands: its = i.of(-0.84375f, 0.5625f); break;
        case Function::kDistanceToPoint: its = i.of(0.0f, std::numeric_limits<float>::infinity()); break;
        case Function::kGradient: its = i.encapsulating(n.f0, n.f1); break;
        case Function::kShiftA:
        case Function::kShiftB:
        case Function::kShift: its = i.mul(of_noise(), i.of_exact(4.0f)); break;
        case Function::kUnary: {
            const Interval a = range(n.a);
            switch (n.which) {
                case Function::kAbs: its = i.abs(a); break;
                case Function::kSquare: its = i.square(a); break;
                case Function::kCube: its = i.map_monotonic(a, cube); break;
                case Function::kSqrt: its = i.pow(a, i.of_exact(0.5f)); break;
                case Function::kHalfNegative: its = i.map_monotonic(a, [](float v) { return leaky(v, 0.5f); }); break;
                case Function::kQuarterNegative: its = i.map_monotonic(a, [](float v) { return leaky(v, 0.25f); }); break;
                case Function::kReciprocal: its = i.reciprocal(a); break;
                case Function::kNegate: its = i.sub(i.of_exact(0.0f), a); break;
                case Function::kSqueeze: its = i.map_monotonic(a, squeeze); break;
                case Function::kLog: its = i.log(a); break;
                default: its = i.sign(a); break;
            }
            break;
        }
        case Function::kRound:
            its = two(n.a, n.b, [&](Interval a, Interval multiple) {
                return i.mul(i.map_monotonic(i.div(a, multiple), [&](float v) { return round_to_integer(v, n.which); }),
                             multiple);
            });
            break;
        case Function::kBinary:
            its = two(n.a, n.b, [&](Interval a, Interval b) {
                switch (n.which) {
                    case Function::kAdd: return i.add(a, b);
                    case Function::kSub: return i.sub(a, b);
                    case Function::kMul: return i.mul(a, b);
                    case Function::kDiv: return i.div(a, b);
                    case Function::kMin: return i.min(a, b);
                    default: return i.max(a, b);
                }
            });
            break;
        case Function::kPow: its = two(n.a, n.b, [&](Interval a, Interval b) { return i.pow(a, b); }); break;
        case Function::kSpline: its = n.list == kNone ? i.of_exact(n.f0) : range_of(functions_.curve(n.list)); break;
        case Function::kLerp: {
            const Interval alpha = range(n.a), first = range(n.b), second = range(n.c);
            its = i.lerp(alpha, first, second);
            break;
        }
        case Function::kClamp: its = i.clamp(range(n.a), n.f0, n.f1); break;
        case Function::kRangeChoice: {
            const Interval all[2] = {range(n.b), range(n.c)};
            its = i.encapsulating(all);
            break;
        }
        case Function::kIntervalSelect: {
            std::vector<Interval> all;
            for (const u32 part : Choice(functions_.choice(n.list)).functions) all.push_back(range(part));
            its = i.encapsulating(all);
            break;
        }
        case Function::kCache:
        case Function::kBlendDensity:
        case Function::kDomainWarp:
        case Function::kSlice: return range(n.a);
        case Function::kUpscale: {
            its = range(n.a);
            const i32 cells[3] = {n.i0, n.i1, n.i2};
            for (const u32 axis : {2u, 0u, 1u}) its = upscaled(i, its, upscale_of(static_cast<u16>(n.list), axis), cells[axis]);
            break;
        }
        case Function::kFindTopSurface: {
            const float lower = static_cast<float>(n.i0);
            its = i.of(lower, java_max(lower, range(n.b).max));
            break;
        }
        case Function::kOldBlendedNoise: its = range_of(functions_.blended(n.list)); break;
        case Function::kPrepared: return prepared_[static_cast<usize>(n.i0)].range;
    }
    if (!i.threw.empty()) no(i.threw);
    return its;
}

// UpscaleFunction.Axis.modifyRange: of what the samples weigh at each block of a cell, all together.
Interval Compiler::upscaled(Intervals& i, Interval input, Upscale mode, i32 cell) {
    std::vector<Interval> all;
    for (i32 at = 0; at < cell; ++at) {
        const UpscaleWeights w = upscale_weights(mode, static_cast<float>(at) / static_cast<float>(cell));
        Interval sum = i.of_exact(0.0f);
        for (i32 k = 0; k < sample_count(mode); ++k) sum = i.add(sum, i.mul(i.of_exact(w.of[k]), input));
        all.push_back(sum);
    }
    return i.encapsulating(all);
}

// CubicSpline.Multipoint.range
Interval Compiler::range_of(const Curve& of) {
    const Curve curve = of;
    Intervals i;
    const usize last = curve.points.size() - 1;
    float least = std::numeric_limits<float>::infinity(), most = -least;
    const Interval input = range(curve.coordinate);
    if (input.is_none()) return input;
    std::vector<Interval> values;
    for (const Curve::Point& p : curve.points)
        values.push_back(p.curve == kNone ? i.of_exact(p.value) : range_of(functions_.curve(p.curve)));
    const auto beyond = [&](float at, usize point) {
        const Curve::Point& p = curve.points[point];
        const auto extended = [&](float value) {  // linearExtend
            return p.derivative == 0.0f ? value : value + p.derivative * (at - p.location);
        };
        const float a = extended(values[point].min), b = extended(values[point].max);
        least = java_min(least, java_min(a, b));
        most = java_max(most, java_max(a, b));
    };
    if (input.min < curve.points[0].location) beyond(input.min, 0);
    if (input.max > curve.points[last].location) beyond(input.max, last);
    for (const Interval& v : values) least = java_min(least, v.min), most = java_max(most, v.max);
    for (usize at = 0; at < last; ++at) {
        const float across = curve.points[at + 1].location - curve.points[at].location;
        const float d1 = curve.points[at].derivative, d2 = curve.points[at + 1].derivative;
        if (d1 == 0.0f && d2 == 0.0f) continue;
        const Interval v1 = values[at], v2 = values[at + 1];
        const float p1 = d1 * across, p2 = d2 * across;
        const float least_mix = java_min(v1.min, v2.min), most_mix = java_max(v1.max, v2.max);
        const float least_a = p1 - v2.max + v1.min, most_a = p1 - v2.min + v1.max;
        const float least_b = -p2 + v2.min - v1.max, most_b = -p2 + v2.max - v1.min;
        least = java_min(least, least_mix + 0.25f * java_min(least_a, least_b));
        most = java_max(most, most_mix + 0.25f * java_max(most_a, most_b));
    }
    const Interval its = i.of(least, most);
    if (!i.threw.empty()) no(i.threw);
    return its;
}

namespace {

// BlendedNoise's own numbers.
constexpr double kBaseScale = 684.412, kLimitFactor = 0.9999847412109375, kMainFactor = 12.75;

// createFbm and computeFbmRange: the layers of one of the three stacks, from the highest octave down - `each(factor, its share)`.
template <class F>
void each_layer(i32 octaves, double value_factor, F&& each) {
    double factor = 1.0;
    value_factor /= std::ldexp(1.0, octaves) - 1.0;
    for (i32 i = 0; i < octaves; ++i) {
        each(factor, static_cast<float>(value_factor));
        factor /= 2.0;
        value_factor *= 2.0;
    }
}

}  // namespace

Interval Compiler::range_of(const BlendedNoise& noise) {
    Intervals i;
    Interval its = i.of_exact(0.0f);
    const double smear = kBaseScale * noise.y_scale * noise.smear_scale_multiplier;
    each_layer(static_cast<i32>(wg::kBlendedMinLimit), kLimitFactor, [&](double factor, float amplitude) {
        // SmearedPerlinNoise.range
        const Interval layer = i.of_symmetric(static_cast<float>(std::fabs(smear * factor) + 2.0));
        its = i.add(its, i.mul(layer, i.of_exact(amplitude)));
    });
    return its;
}

// ---------------------------------------------------------------------------- samplers

u32 Compiler::put(const Node& n) {
    const auto [at, is_new] = by_node_.try_emplace(
        bytes_of(n.op, n.axis, n.a, n.b, n.c, n.noise, n.list, n.count, n.i0, n.i1, n.i2, n.f0, n.f1, n.f2, n.f3, n.d0, n.d1),
        static_cast<u32>(out_.nodes.size()));
    if (!is_new) return at->second;
    if (out_.nodes.size() == kMostRows) return no("The density functions come to more than 65535 parts");
    out_.nodes.push_back(n);
    return at->second;
}

u32 Compiler::node(u32 f) {
    if (failed_) return 0;
    if (const auto at = nodes_.find(f); at != nodes_.end()) return at->second;
    const u32 made = made_of(functions_[f]);
    if (failed_) return 0;
    return nodes_[f] = made;
}

u32 Compiler::noise(i32 which) {
    // "getOrCreateNoise(parameters.unwrapKey().orElseThrow())"
    if (which == Function::kUnnamed)
        return no("No value present: a noise that is written out where a density function names one has no name to be made by");
    if (static_cast<u32>(which) == wg::noise::kNetherTemperature || static_cast<u32>(which) == wg::noise::kNetherVegetation)
        nether_noises_ = true;
    return static_cast<u32>(which);
}

u32 Compiler::blended(u32 which) {
    const auto at = std::find(sets_.begin(), sets_.end(), which);
    if (at != sets_.end()) return static_cast<u32>(at - sets_.begin());
    if (sets_.size() == (0x10000 - wg::kBlendedNoise) / 3) return no("There are more than a thousand kinds of old_blended_noise");
    const BlendedNoise& n = functions_.blended(which);
    // createFbmSet
    const double limit = kBaseScale * n.y_scale * n.smear_scale_multiplier, main = limit / n.y_factor;
    const auto stack = [&](u32 octaves, double smear, double value_factor) {
        each_layer(static_cast<i32>(octaves), value_factor,
                   [&](double factor, float amplitude) { out_.blended.push_back({factor, amplitude, smear * factor}); });
    };
    stack(wg::kBlendedMinLimit, limit, kLimitFactor);
    stack(wg::kBlendedMaxLimit, limit, kLimitFactor);
    stack(wg::kBlendedMain, main, kMainFactor);
    sets_.push_back(which);
    return static_cast<u32>(sets_.size() - 1);
}

u32 Compiler::made_of(const Function& of) {
    const Function n = of;
    Node out{};
    const auto is_constant = [&](u32 part, float& v) {
        const Function& its = functions_[part];
        v = its.f0;
        return its.kind == Function::kConstant;
    };
    const auto with = [](u32 part) { return static_cast<u16>(part); };
    // One row of a function of one other, or of two.
    const auto one = [&](Op op, u32 a, float f0 = 0.0f, float f1 = 0.0f) {
        Node its{};
        its.op = op, its.a = with(a), its.f0 = f0, its.f1 = f1;
        return put(its);
    };
    const auto two = [&](Op op, u32 a, u32 b, float f0 = 0.0f) {
        Node its{};
        its.op = op, its.a = with(a), its.b = with(b), its.f0 = f0;
        return put(its);
    };
    const auto bound = [&](i32 key, float otherwise) {  // ContextBoundSampler, with a constant to fall back on
        Node its{};
        its.op = Op::kConstant, its.f0 = otherwise;
        const u32 fallback = put(its);
        its = {};
        its.op = Op::kContextBound, its.i0 = key, its.a = with(fallback);
        return put(its);
    };
    const auto of_noise = [&](u32 which, double xz, double y) {
        Node its{};
        its.op = Op::kNoise, its.noise = with(which), its.d0 = xz, its.d1 = y;
        return put(its);
    };
    float value = 0.0f, other = 0.0f;
    switch (n.kind) {
        case Function::kConstant: out.op = Op::kConstant, out.f0 = n.f0; return put(out);
        case Function::kReference: return node(functions_.defined(static_cast<u32>(n.i0)));
        case Function::kPrepared: return prepared_[static_cast<usize>(n.i0)].node;
        case Function::kCache: return no("Cannot compile cache before it has been deduplicated");  // (none is left by then)
        case Function::kBlendAlpha: return bound(wg::kContextBlenderAlpha, 1.0f);
        case Function::kBlendOffset: return bound(wg::kContextBlenderOffset, 0.0f);
        case Function::kBeardifier: return bound(wg::kContextBeardifier, 0.0f);
        case Function::kNoise: {
            const u32 which = noise(n.i0);
            const u32 zero = functions_.constant(0.0f);  // DensityFunctions.zero()
            if (n.a == zero && n.b == zero && n.c == zero) return of_noise(which, n.d0, n.d1);
            out.op = n.b == zero ? Op::kShiftedXzNoise : Op::kShiftedXyzNoise;
            out.noise = with(which), out.d0 = n.d0, out.d1 = n.d1;
            out.a = with(node(n.a)), out.b = with(node(n.c));  // (x and z, as in the other; y behind them)
            if (n.b != zero) out.c = with(node(n.b));
            return put(out);
        }
        case Function::kShiftA: return one(Op::kConstMul, of_noise(noise(n.i0), 0.25, 0.0), 4.0f);
        case Function::kShift: return one(Op::kConstMul, of_noise(noise(n.i0), 0.25, 0.25), 4.0f);
        case Function::kShiftB: out.op = Op::kShiftB, out.noise = with(noise(n.i0)); return put(out);
        case Function::kEndOuterIslands: out.op = Op::kEndIslands; return put(out);
        case Function::kDistanceToPoint:
            out.op = Op::kDistanceToPoint, out.axis = n.which;
            out.i0 = n.i0, out.i1 = n.i1, out.i2 = n.i2;
            return put(out);
        case Function::kGradient: {
            const auto end = [&](i32 at, u32 from) {  // VerticalAnchor.resolveY
                switch (from) {
                    case Function::kAboveBottom: return java_add(heights_.min_y, at);
                    case Function::kBelowTop: return java_sub(heights_.min_y + heights_.height - 1, at);
                    case Function::kSeaLevel: return java_add(heights_.sea_level, at);
                    default: return at;
                }
            };
            const i32 from = end(n.i0, n.anchors & 15);
            i32 to = end(n.i1, n.anchors >> 4);
            if (from == to) to = java_add(from, 1);
            const i32 across = java_sub(to, from);
            out.axis = n.which, out.i0 = from;
            out.f0 = n.f0, out.f1 = (n.f1 - n.f0) / static_cast<float>(across);
            if (n.i2 == Function::kClampToEdge) {
                out.op = Op::kGradient;
                out.i1 = std::min(from, to), out.i2 = std::max(from, to);
            } else {
                out.op = n.i2 == Function::kRepeat ? Op::kGradientRepeat : Op::kGradientMirror;
                out.i1 = across;
            }
            return put(out);
        }
        case Function::kUnary: {
            const u32 a = node(n.a);
            switch (n.which) {
                case Function::kAbs: return one(Op::kAbs, a);
                case Function::kSquare: return one(Op::kSquare, a);
                case Function::kCube: return one(Op::kCube, a);
                case Function::kSqrt: return one(Op::kSqrt, a);
                case Function::kHalfNegative: return one(Op::kLeakyRelu, a, 0.5f);
                case Function::kQuarterNegative: return one(Op::kLeakyRelu, a, 0.25f);
                case Function::kReciprocal: return one(Op::kReciprocal, a);
                case Function::kNegate: return one(Op::kNegate, a);
                case Function::kSqueeze: return one(Op::kSqueeze, a);
                case Function::kLog: return one(Op::kLog, a);
                default: return one(Op::kSign, a);
            }
        }
        case Function::kRound: {
            out.axis = n.which, out.a = with(node(n.a));
            out.op = is_constant(n.b, value) && value == 1.0f ? Op::kRound : Op::kRoundTo;
            if (out.op == Op::kRoundTo) out.b = with(node(n.b));
            return put(out);
        }
        case Function::kBinary: {
            const u32 a = node(n.a), b = node(n.b);
            const bool left = is_constant(n.a, value), right = is_constant(n.b, other);
            switch (n.which) {
                case Function::kAdd:
                    if (left) return one(Op::kConstAdd, b, value);
                    if (right) return one(Op::kConstAdd, a, other);
                    return two(Op::kAdd, a, b);
                case Function::kSub:
                    if (left) return one(Op::kConstSub, b, value);
                    if (right) return one(Op::kConstAdd, a, -other);
                    return two(Op::kSub, a, b);
                case Function::kMul:
                    if (left) return one(Op::kConstMul, b, value);
                    if (right) return one(Op::kConstMul, a, other);
                    return two(Op::kMul, a, b);
                case Function::kDiv:
                    if (left) return one(Op::kConstDiv, b, value);
                    if (right) return one(Op::kConstMul, a, 1.0f / other);
                    return two(Op::kDiv, a, b);
                case Function::kMin: {
                    const Interval of_a = range(n.a), of_b = range(n.b);
                    if (of_a.max < of_b.min) return a;  // ("two non-overlapping inputs")
                    if (of_b.max < of_a.min) return b;
                    if (left) return one(Op::kConstMin, b, value);
                    if (right) return one(Op::kConstMin, a, other);
                    return two(Op::kMin, a, b, of_b.min);
                }
                default: {
                    const Interval of_a = range(n.a), of_b = range(n.b);
                    if (of_a.min > of_b.max) return a;
                    if (of_b.min > of_a.max) return b;
                    if (left) return one(Op::kConstMax, b, value);
                    if (right) return one(Op::kConstMax, a, other);
                    return two(Op::kMax, a, b, of_b.max);
                }
            }
        }
        case Function::kPow: {
            const u32 base = node(n.a), exponent = node(n.b);
            if (is_constant(n.a, value)) {
                out.op = Op::kPowConstBase, out.a = with(exponent), out.d0 = static_cast<double>(value);
                return put(out);
            }
            if (!is_constant(n.b, value)) return two(Op::kPow, base, exponent);
            // compileConstExponent
            const float by = std::fabs(value);
            u32 special;
            if (by == 0.5f)
                special = one(Op::kSqrt, base);
            else if (by == 1.0f)
                special = base;
            else if (by == 2.0f)
                special = one(Op::kSquare, base);
            else if (by == 3.0f)
                special = one(Op::kCube, base);
            else {
                out.op = Op::kPowConstExponent, out.a = with(base), out.d0 = static_cast<double>(value);
                return put(out);
            }
            return value < 0.0f ? one(Op::kReciprocal, special) : special;
        }
        case Function::kSpline: return spline(n);
        case Function::kLerp: {
            const u32 alpha = node(n.a), first = node(n.b), second = node(n.c);
            if (is_constant(n.b, value)) return two(Op::kLerpConstFirst, alpha, second, value);
            if (is_constant(n.c, value)) return two(Op::kLerpConstSecond, alpha, first, value);
            out.op = Op::kLerp, out.a = with(alpha), out.b = with(first), out.c = with(second);
            return put(out);
        }
        case Function::kClamp: {
            // (An end that the input does not come to, by vanilla's reckoning, is left out.)
            const Interval its = range(n.a);
            const u32 a = node(n.a);
            if (failed_) return 0;
            const bool low = !(n.f0 <= its.min), high = !(n.f1 >= its.max);
            if (!low && !high) return a;
            if (!high) return one(Op::kConstMax, a, n.f0);
            if (!low) return one(Op::kConstMin, a, n.f1);
            return one(Op::kClamp, a, n.f0, n.f1);
        }
        case Function::kRangeChoice: {
            out.a = with(node(n.a)), out.f0 = n.f0, out.f1 = n.f1;
            if (is_constant(n.b, value) && is_constant(n.c, other)) {
                out.op = Op::kRangeChoiceConst, out.f2 = value, out.f3 = other;
                return put(out);
            }
            out.op = Op::kRangeChoice, out.b = with(node(n.b)), out.c = with(node(n.c));
            return put(out);
        }
        case Function::kIntervalSelect: {
            // (One threshold is a sampler of its own in vanilla, which asks and answers as the others do.)
            const Choice choice = functions_.choice(n.list);
            out.op = Op::kIntervalSelect, out.a = with(node(n.a));
            std::vector<u16> samplers;
            for (const u32 part : choice.functions) samplers.push_back(with(node(part)));
            if (failed_) return 0;
            if (samplers.size() > kMostRows || out_.select.size() + samplers.size() > kMostRows)
                return no("The density functions choose between more than 65535 others");
            out.list = static_cast<u16>(out_.select.size()), out.count = static_cast<u16>(samplers.size());
            out_.select.insert(out_.select.end(), samplers.begin(), samplers.end());
            out_.thresholds.insert(out_.thresholds.end(), choice.thresholds.begin(), choice.thresholds.end());
            out_.thresholds.push_back(0.0f);  // (one a sampler: the last has none)
            return put(out);
        }
        case Function::kBlendDensity: return one(Op::kBlendDensity, node(n.a));
        case Function::kUpscale:
            out.a = with(node(n.a)), out.i0 = n.i0, out.i1 = n.i1, out.i2 = n.i2;
            // (Three nearest neighbours are a sampler of their own, UpscaleFunction.NearestNeighborSampler.)
            out.op = n.list == 0 ? Op::kUpscaleNearest : Op::kUpscale, out.list = static_cast<u16>(n.list);
            return put(out);
        case Function::kDomainWarp: {
            const u32 input = node(n.a);
            float z = 0.0f;
            if (is_constant(n.b, value) && is_constant(n.c, other) && is_constant(n.list, z)) {
                out.op = Op::kDomainWarpConst, out.a = with(input);
                out.i0 = java_int(static_cast<double>(value)), out.i1 = java_int(static_cast<double>(other));
                out.i2 = java_int(static_cast<double>(z));
                return put(out);
            }
            const u32 x = node(n.b), along_z = node(n.list);
            out.a = with(input), out.b = with(x);
            if (!(axes(n.a) & kY)) {
                out.op = Op::kDomainWarpFlat, out.c = with(along_z);
                return put(out);
            }
            out.op = Op::kDomainWarp, out.c = with(node(n.c)), out.list = with(along_z);
            return put(out);
        }
        case Function::kSlice: {
            const Function& inner = functions_[n.a];
            if (inner.kind == Function::kSlice && n.which != 1 && inner.which != 1 && n.which != inner.which) {
                // SliceFunction.XzSampler: a slice along x of one along z, or the other way round.
                const Function& x = n.which == 0 ? n : inner;
                const Function& z = n.which == 0 ? inner : n;
                out.op = Op::kSliceXz, out.i0 = x.i0, out.i1 = z.i0;
                out.a = with(node(inner.a));
                return put(out);
            }
            out.op = n.which == 0 ? Op::kSliceX : n.which == 1 ? Op::kSliceY : Op::kSliceZ;
            out.i0 = n.i0, out.a = with(node(n.a));
            return put(out);
        }
        case Function::kFindTopSurface: {
            out.op = Op::kFindTopSurface, out.a = with(node(n.a)), out.b = with(node(n.b)), out.i0 = n.i0, out.i1 = n.i1;
            const u32 found = put(out);
            out = {};
            out.op = Op::kSliceY, out.a = with(found);  // "new SliceFunction.YSampler(sampler, 0)"
            return put(out);
        }
        case Function::kOldBlendedNoise: {
            const BlendedNoise its = functions_.blended(n.list);
            const u32 set = blended(n.list);
            if (failed_) return 0;
            const u32 min_limit = wg::kBlendedNoise + 3 * set;
            const double xz = kBaseScale * its.xz_scale, y = kBaseScale * its.y_scale;
            const u32 min = of_noise(min_limit, xz, y), max = of_noise(min_limit + 1, xz, y);
            const u32 main = of_noise(min_limit + 2, xz / its.xz_factor, y / its.y_factor);
            out.op = Op::kLerp, out.a = with(one(Op::kClamp, one(Op::kConstAdd, main, 0.5f), 0.0f, 1.0f));
            out.b = with(min), out.c = with(max);
            return put(out);
        }
    }
    return no("It is of no type that is compiled");
}

// SplineFunction.Sampler: a curve over so many coordinates, each of which is a function that is asked once.
u32 Compiler::spline(const Function& of) {
    Node out{};
    if (of.list == kNone) {
        out.op = Op::kConstant, out.f0 = of.f0;  // (one number for every place: BoundedFloatFunction.constant)
        return put(out);
    }
    std::vector<u32> functions;
    const u32 top = spline_row(of.list, functions);
    std::vector<u16> nodes;
    for (const u32 f : functions) {
        nodes.push_back(static_cast<u16>(node(f)));
        range(f);  // ("new SamplerCoordinate(sampler, index, function.range())": which may end in an exception)
    }
    if (failed_) return 0;
    if (nodes.size() > kMostRows || out_.coordinates.size() + nodes.size() > kMostRows || top > kMostRows)
        return no("The density functions have more than 65535 splines, or coordinates of them");
    out.op = Op::kSpline, out.list = static_cast<u16>(top), out.count = static_cast<u16>(nodes.size());
    out.i0 = static_cast<i32>(out_.coordinates.size());
    out_.coordinates.insert(out_.coordinates.end(), nodes.begin(), nodes.end());
    return put(out);
}

u32 Compiler::spline_row(u32 curve, std::vector<u32>& functions) {
    const Curve its = functions_.curve(curve);
    // "coordinates.computeIfAbsent(coordinate.function(), ...)": numbered as they are first met.
    const auto at = std::find(functions.begin(), functions.end(), its.coordinate);
    const usize coordinate = static_cast<usize>(at - functions.begin());
    if (at == functions.end()) functions.push_back(its.coordinate);
    std::vector<wg::SplinePoint> points;
    std::string key = bytes_of(coordinate);
    for (const Curve::Point& p : its.points) {
        wg::SplinePoint point{p.location, p.derivative, p.value, -1};
        if (p.curve != kNone) {
            const u32 inner = spline_row(p.curve, functions);
            if (failed_) return 0;
            point.value = 0.0f, point.spline = static_cast<i32>(inner);
        }
        key += bytes_of(point.location, point.derivative, point.value, point.spline);
        points.push_back(point);
    }
    if (coordinate > kMostRows || points.size() > kMostRows || out_.splines.size() >= kMostRows)
        return no("A spline is too large");
    const auto [row, is_new] = by_spline_.try_emplace(std::move(key), static_cast<u32>(out_.splines.size()));
    if (!is_new) return row->second;
    using First = decltype(wg::Spline::first_point);
    if (out_.points.size() > std::numeric_limits<First>::max()) return no("The splines have more points than there is room for");
    out_.splines.push_back(
        {static_cast<u16>(coordinate), static_cast<First>(out_.points.size()), static_cast<u16>(points.size())});
    out_.points.insert(out_.points.end(), points.begin(), points.end());
    return row->second;
}

}  // namespace worldgen
