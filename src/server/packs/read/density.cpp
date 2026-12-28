// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/read/density.hpp"
#include "server/packs/read/noises.hpp"
#include "server/packs/read/rules.hpp"
#include "worldgen/upscale.hpp"

#include <yyjson.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <limits>
#include <utility>
#include <vector>

namespace server::packs {

using Its = worldgen::Function;  // (Function is a function of commands here)

namespace {

constexpr std::string_view kFolder = "worldgen/density_function";
constexpr float kMostNoiseValue = 1000000.0f;  // DensityFunctions.NOISE_VALUE_CODEC
constexpr float kEndless = std::numeric_limits<float>::infinity();
constexpr std::string_view kAxes[] = {"x", "y", "z"};
// What a function costs an Allowance: the work of reading it and of all that is made of it later, and its rows.
constexpr u64 kSteps = 200, kBytes = 400;

// The types that are none of Function's lists of names, each with what reads it.
enum class Type : u8 {
    kConstant,
    kBlendAlpha,
    kBlendOffset,
    kBeardifier,
    kNoise,
    kEndOuterIslands,
    kDistanceToPoint,
    kGradient,
    kShiftA,
    kShiftB,
    kShift,
    kPow,
    kSpline,
    kLerp,
    kClamp,
    kRangeChoice,
    kIntervalSelect,
    kCache,
    kBlendDensity,
    kUpscale,
    kDomainWarp,
    kSlice,
    kFindTopSurface,
    kOldBlendedNoise
};
constexpr std::string_view kTypes[] = {"constant",
                                       "blend_alpha",
                                       "blend_offset",
                                       "beardifier",
                                       "noise",
                                       "end_outer_islands",
                                       "distance_to_point",
                                       "gradient",
                                       "shift_a",
                                       "shift_b",
                                       "shift",
                                       "pow",
                                       "spline",
                                       "lerp",
                                       "clamp",
                                       "range_choice",
                                       "interval_select",
                                       "cache",
                                       "blend_density",
                                       "upscale",
                                       "domain_warp",
                                       "slice",
                                       "find_top_surface",
                                       "old_blended_noise"};

std::string shown(float v) {
    char text[32];
    std::snprintf(text, sizeof text, "%g", static_cast<double>(v));
    return text;
}

template <usize N>
bool among(const std::string_view (&names)[N], std::string_view name, u8& at) {
    const auto* const found = std::find(std::begin(names), std::end(names), name);
    at = static_cast<u8>(found - std::begin(names));
    return found != std::end(names);
}

}  // namespace

void FunctionReader::read_all() {
    const Numbers::Of& entries = r_.numbers.of(kFolder);
    r_.each(kFolder, [&](const Element& e, std::string& why) {
        // (A registry's element is DensityFunctions.DIRECT_CODEC's: a file that is the name of another is none. A number is one.)
        if (yyjson_is_str(e.json)) return why = "Not a JSON object: \"" + std::string(text_of(e.json)) + "\"", false;
        yyjson_val* const json = e.json;
        const u32 entry = entries.find(e.id);
        if (yyjson_is_num(json)) {
            const float v = static_cast<float>(yyjson_get_num(json));
            if (!(v >= -kMostNoiseValue && v <= kMostNoiseValue))
                return why = "Value outside of range [-1000000.0:1000000.0]", false;
            to_.define(entry, to_.constant(v));
            return true;
        }
        Record its(r_, json, nbt::Tag{}, why);
        const u32 f = its.good() ? written_out(its) : kNone;
        if (f != kNone) to_.define(entry, f);
        return f != kNone;
    });
}

u32 FunctionReader::named(Record& in, std::string_view name) {
    const u32 entry = r_.numbers.find(kFolder, name);
    if (entry == Numbers::kNone)
        return in.no("Failed to get element " + std::string(name) + " from registry minecraft:" + std::string(kFolder)), kNone;
    return to_.reference(entry);
}

u32 FunctionReader::function(Record& in, std::string_view key) {
    if (!in.good()) return kNone;
    yyjson_val* const its = in.look(key).json;
    if (!its) return in.no("No key " + std::string(key)), kNone;
    return function(in, its);
}

u32 FunctionReader::function(Record& in, yyjson_val* json) {
    if (!in.good()) return kNone;
    if (!r_.files.may().step(kSteps) || !r_.files.may().keep(kBytes)) return in.no(r_.files.may().why()), kNone;
    if (std::string name; Record::is_id(json, name)) return named(in, name);
    if (yyjson_is_num(json)) {
        const float v = static_cast<float>(yyjson_get_num(json));
        if (v >= -kMostNoiseValue && v <= kMostNoiseValue) return to_.constant(v);
        return in.no("Value " + std::to_string(yyjson_get_num(json)) + " outside of range [-1000000.0:1000000.0]"), kNone;
    }
    std::string why;
    Record its(r_, json, nbt::Tag{}, why);
    const u32 f = its.good() ? written_out(its) : kNone;
    if (f == kNone) in.no(std::move(why));
    return f;
}

u32 FunctionReader::noise(Record& its) {
    // NormalNoise.CODEC: an entry's name, or one that is written out - which has no name to be made by (Its::kUnnamed): the
    // compiler ends there, as vanilla's does.
    yyjson_val* const json = its.look("noise").json;
    if (!json) return its.no("No key noise"), kNone;
    if (std::string name; Record::is_id(json, name)) {
        const u32 entry = r_.numbers.find("worldgen/noise", name);
        if (entry == Numbers::kNone) its.no("Failed to get element " + name + " from registry minecraft:worldgen/noise");
        return entry;
    }
    std::string why;
    Record written(r_, json, nbt::Tag{}, why);
    if (worldgen::NoiseParameters unused; !read_noise_parameters(written, unused)) its.no(std::move(why));
    return static_cast<u32>(Its::kUnnamed);
}

// CubicSpline.codec: a number, or a curve over a coordinate. kNone, of a record that is good: `constant` it is.
u32 FunctionReader::curve(Record& in, yyjson_val* json, float& constant) {
    if (!in.good()) return kNone;
    if (!r_.files.may().step(kSteps) || !r_.files.may().keep(kBytes)) return in.no(r_.files.may().why()), kNone;
    if (yyjson_is_num(json)) return constant = static_cast<float>(yyjson_get_num(json)), kNone;  // Codec.FLOAT
    std::string why;
    Record its(r_, json, nbt::Tag{}, why);
    worldgen::Curve made{function(its, "coordinate"), {}};
    std::vector<Record::Both> points;
    if (its.good()) points = its.elements("points");
    if (its.good() && points.empty()) its.no("List must have contents");
    for (const Record::Both& at : points) {
        if (!its.good()) break;
        std::string wrong;
        Record point(r_, at.json, nbt::Tag{}, wrong);
        worldgen::Curve::Point p{};
        p.location = point.number("location", -kEndless, kEndless);
        yyjson_val* const value = point.good() ? point.look("value").json : nullptr;
        if (point.good() && !value) point.no("No key value");
        p.curve = value ? curve(point, value, p.value) : kNone;
        p.derivative = point.number("derivative", -kEndless, kEndless);
        if (!point.good()) its.no(std::move(wrong));
        made.points.push_back(p);
    }
    if (!its.good()) return in.no(std::move(why)), kNone;
    return to_.add(std::move(made));
}

// GradientFunction.Coordinate: a number, or a height counted from an end of the world or from its sea (VerticalAnchor), which
// `anchors` is told: four bits more.
i32 FunctionReader::end(Record& its, std::string_view key, u32& anchors) {
    anchors <<= 4;
    if (!its.good()) return 0;
    if (yyjson_val* const json = its.look(key).json; !json || !yyjson_is_obj(json)) return its.whole(key);
    const Anchor at = read_anchor(r_, its, key);
    static_assert(Its::kAbsolute == Anchor::kAbsolute + 1 && Its::kSeaLevel == Anchor::kSeaLevel + 1);
    anchors |= static_cast<u32>(at.from) + 1;
    return at.at;
}

u32 FunctionReader::written_out(Record& its) {
    std::string type = its.id("type");
    if (!its.good()) return kNone;
    Its f;
    const auto finish = [&] { return its.good() ? to_.add(f) : kNone; };
    const auto unknown = [&] {
        its.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:worldgen/density_function_type]: " + type);
        return kNone;
    };
    constexpr std::string_view kOurs = "minecraft:";
    if (!type.starts_with(kOurs)) return unknown();
    const std::string_view name = std::string_view(type).substr(kOurs.size());
    if (among(worldgen::kUnaryNames, name, f.which)) {
        f.kind = Its::kUnary, f.a = function(its, "input");
        return finish();
    }
    if (among(worldgen::kRoundNames, name, f.which)) {
        f.kind = Its::kRound, f.a = function(its, "input"), f.b = function_or(its, "multiple", to_.constant(1.0f));
        return finish();
    }
    if (among(worldgen::kBinaryNames, name, f.which)) {
        f.kind = Its::kBinary, f.a = function(its, "left"), f.b = function(its, "right");
        return finish();
    }
    f.which = 0;
    u8 at = 0;
    if (!among(kTypes, name, at)) return unknown();
    const auto value = [&](std::string_view key) { return its.number(key, -kMostNoiseValue, kMostNoiseValue); };
    const auto axis = [&] { return static_cast<u8>(its.one_of("axis", kAxes)); };
    switch (static_cast<Type>(at)) {
        case Type::kConstant: f.f0 = value("value"); break;
        case Type::kBlendAlpha: f.kind = Its::kBlendAlpha; break;
        case Type::kBlendOffset: f.kind = Its::kBlendOffset; break;
        case Type::kBeardifier: f.kind = Its::kBeardifier; break;
        case Type::kNoise: {
            f.kind = Its::kNoise, f.i0 = static_cast<i32>(noise(its));
            f.d0 = its.real("xz_scale"), f.d1 = its.real("y_scale");
            const u32 zero = to_.constant(0.0f);  // DensityFunctions.zero()
            f.a = function_or(its, "shift_x", zero), f.b = function_or(its, "shift_y", zero),
            f.c = function_or(its, "shift_z", zero);
            break;
        }
        case Type::kEndOuterIslands: f.kind = Its::kEndOuterIslands; break;
        case Type::kDistanceToPoint: {
            f.kind = Its::kDistanceToPoint;
            const std::vector<Record::Both> point = its.elements("point");  // Vec3i.CODEC
            if (its.good() && point.size() != 3) its.no("Input is not a list of 3 ints");
            i32* const to[] = {&f.i0, &f.i1, &f.i2};
            for (usize i = 0; its.good() && i < 3; ++i) {
                if (!yyjson_is_num(point[i].json))
                    its.no("Some elements are not ints");
                else
                    *to[i] = Record::int_of(point[i].json);
            }
            f.which = static_cast<u8>(its.one_of("metric", worldgen::kMetricNames));
            break;
        }
        case Type::kGradient:
            f.kind = Its::kGradient, f.which = axis();
            f.i2 = static_cast<i32>(its.one_of_or("tiling", worldgen::kTilingNames, Its::kClampToEdge));
            f.i0 = end(its, "from_coordinate", f.anchors), f.i1 = end(its, "to_coordinate", f.anchors);
            f.anchors = (f.anchors >> 4 & 15) | (f.anchors & 15) << 4;  // (`from` below `to`)
            f.f0 = value("from_value"), f.f1 = value("to_value");
            if (its.good() && f.i0 == f.i1 && (f.anchors & 15) == f.anchors >> 4)
                its.no("from_coordinate cannot be equal to to_coordinate");
            if (its.good() && f.which != 1 && f.anchors != 0)
                its.no("Cannot use vertical anchor for " + std::string(kAxes[f.which]) + " axis");
            break;
        case Type::kShiftA: f.kind = Its::kShiftA, f.i0 = static_cast<i32>(noise(its)); break;
        case Type::kShiftB: f.kind = Its::kShiftB, f.i0 = static_cast<i32>(noise(its)); break;
        case Type::kShift: f.kind = Its::kShift, f.i0 = static_cast<i32>(noise(its)); break;
        case Type::kPow: f.kind = Its::kPow, f.a = function(its, "base"), f.b = function(its, "exponent"); break;
        case Type::kSpline: {
            f.kind = Its::kSpline;
            yyjson_val* const spline = its.look("spline").json;
            if (!spline) return its.no("No key spline"), kNone;
            f.list = curve(its, spline, f.f0);
            break;
        }
        case Type::kLerp:
            f.kind = Its::kLerp, f.a = function(its, "alpha"), f.b = function(its, "first"), f.c = function(its, "second");
            break;
        case Type::kClamp:
            f.kind = Its::kClamp, f.a = function(its, "input"), f.f0 = value("min"), f.f1 = value("max");
            if (its.good() && !(f.f1 >= f.f0))
                its.no("min (" + shown(f.f0) + ") must be less than or equal to max (" + shown(f.f1) + ")");
            break;
        case Type::kRangeChoice:
            f.kind = Its::kRangeChoice, f.a = function(its, "input");
            f.f0 = value("min_inclusive"), f.f1 = value("max_exclusive");
            f.b = function(its, "when_in_range"), f.c = function(its, "when_out_of_range");
            break;
        case Type::kIntervalSelect: {
            f.kind = Its::kIntervalSelect, f.a = function(its, "input");
            worldgen::Choice choice;
            for (const Record::Both& one : its.good() ? its.elements("thresholds") : std::vector<Record::Both>()) {
                const float v = yyjson_is_num(one.json) ? static_cast<float>(yyjson_get_num(one.json)) : kEndless;
                if (!(v >= -kMostNoiseValue && v <= kMostNoiseValue))
                    its.no("A threshold is no number, or outside of range [-1000000.0:1000000.0]");
                choice.thresholds.push_back(v);
            }
            for (const Record::Both& one : its.good() ? its.elements("functions") : std::vector<Record::Both>())
                choice.functions.push_back(function(its, one.json));
            if (its.good() && choice.functions.size() < 2)
                its.no("List is too short: " + std::to_string(choice.functions.size()) + ", expected range [2-2147483647]");
            if (its.good() && choice.thresholds.size() != choice.functions.size() - 1)
                its.no("Expected " + std::to_string(choice.functions.size() - 1) + " thresholds for " +
                       std::to_string(choice.functions.size()) + " functions, but got " +
                       std::to_string(choice.thresholds.size()));
            // (Comparators.isInOrder over Float.compare: a nought with a sign comes before one without.)
            for (usize i = 1; its.good() && i < choice.thresholds.size(); ++i) {
                const float last = choice.thresholds[i - 1], here = choice.thresholds[i];
                if (last > here || (last == here && !std::signbit(last) && std::signbit(here)))
                    its.no("Thresholds must be in ascending order");
            }
            if (its.good()) f.list = to_.add(std::move(choice));
            break;
        }
        case Type::kCache: f.kind = Its::kCache, f.a = function(its, "input"); break;
        case Type::kBlendDensity: f.kind = Its::kBlendDensity, f.a = function(its, "input"); break;
        case Type::kUpscale: {
            f.kind = Its::kUpscale, f.a = function(its, "input"), f.list = 0;
            i32* const sizes[] = {&f.i0, &f.i1, &f.i2};
            for (u32 along = 0; its.good() && along < 3; ++along) {  // UpscaleFunction.Axis.CODEC
                yyjson_val* const json = its.look(kAxes[along]).json;
                if (!json) {
                    its.no("No key " + std::string(kAxes[along]));
                    break;
                }
                std::string why;
                Record axis_of(r_, json, nbt::Tag{}, why);
                f.list |= static_cast<u32>(axis_of.one_of("mode", worldgen::kUpscaleNames)) << (3 * along);
                *sizes[along] = axis_of.whole("cell_size", 1, worldgen::kMostUpscaled);
                if (!axis_of.good()) its.no(std::move(why));
            }
            break;
        }
        case Type::kDomainWarp: {
            const u32 zero = to_.constant(0.0f);  // DensityFunctions.zero()
            f.kind = Its::kDomainWarp, f.a = function(its, "input");
            f.b = function_or(its, "offset_x", zero), f.c = function_or(its, "offset_y", zero);
            f.list = function_or(its, "offset_z", zero);
            if (its.good() && f.b == zero && f.c == zero && f.list == zero)
                its.no("At least one of offset_x, offset_y, or offset_z must be specified");
            break;
        }
        case Type::kSlice:
            f.kind = Its::kSlice, f.which = axis(), f.i0 = its.whole("coordinate"), f.a = function(its, "input");
            break;
        case Type::kFindTopSurface:
            f.kind = Its::kFindTopSurface, f.a = function(its, "density"), f.b = function(its, "upper_bound");
            f.i0 = its.whole("lower_bound", -4064, 4062),
            f.i1 = its.whole("cell_height", 1);  // (DimensionType.MIN_Y * 2 .. MAX_Y * 2)
            break;
        case Type::kOldBlendedNoise: {
            f.kind = Its::kOldBlendedNoise;
            const auto within = [&](std::string_view key, double least, double most) {
                const double v = its.real(key);
                if (its.good() && !(v >= least && v <= most))
                    its.no("Value " + std::to_string(v) + " outside of range [" + std::to_string(least) + ":" +
                           std::to_string(most) + "] (" + std::string(key) + ")");
                return v;
            };
            worldgen::BlendedNoise n{};
            n.xz_scale = within("xz_scale", 0.001, 1000.0), n.y_scale = within("y_scale", 0.001, 1000.0);
            n.xz_factor = within("xz_factor", 0.001, 1000.0), n.y_factor = within("y_factor", 0.001, 1000.0);
            n.smear_scale_multiplier = within("smear_scale_multiplier", 1.0, 8.0);
            if (its.good()) f.list = to_.add(n);
            break;
        }
    }
    return finish();
}

}  // namespace server::packs
