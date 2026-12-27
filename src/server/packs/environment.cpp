// SPDX-License-Identifier: GPL-3.0-or-later
// Read from the 26.3 jar: EnvironmentAttributeSystem (ValueSampler, bakeLayerSampler), EnvironmentAttributes, WeatherAttributes,
// AttributeTrackSampler, KeyframeTrackSampler, EasingType, Ease, LerpFunction, the modifiers
// (net.minecraft.world.attribute.modifier) and what of ARGB they call - in floats, each expression as it is written there, for a
// client works out the same.
#include "server/packs/environment.hpp"

#include <algorithm>
#include <bit>
#include <cfloat>
#include <cmath>
#include <iterator>
#include <utility>

#include "phys/mth.hpp"
#include "proto/entity_codec.hpp"
#include "worldgen/mth.hpp"

#include PROTO_GEN_BIOMES_HPP
#include PROTO_GEN_BLOCK_INFO_HPP
#include PROTO_GEN_MOBS_HPP

namespace server::packs {

namespace env = proto::gen::environment;
namespace attribute = env::attribute;
namespace bed = proto::gen::bed_rule;
using Kind = env::Kind;
using Op = AttributeOp;
using phys::mth_cos;
using phys::mth_sin;
using worldgen::java_max;
using worldgen::java_min;

namespace {

constexpr u32 kAttributes = static_cast<u32>(std::size(env::kAttributes));

float square(float x) { return x * x; }
float cube(float x) { return x * x * x; }
double power(double base, double exponent) { return std::pow(base, exponent); }

// Mth.lerp
float lerp(float alpha, float from, float to) { return from + alpha * (to - from); }
i32 lerp_int(float alpha, i32 from, i32 to) {
    return java_add(from, proto::java_int(std::floor(static_cast<double>(alpha * static_cast<float>(java_sub(to, from))))));
}

}  // namespace

// ---------------------------------------------------------------------------- eases

namespace {

// net.minecraft.util.Ease. (Constants that javac has folded are written out as it folded them.)
float in_back(float x) { return square(x) * ((2.70158f * x) - 1.70158f); }
float out_back(float x) { return (1.0f + (2.70158f * cube(x - 1.0f))) + (1.70158f * square(x - 1.0f)); }
float in_out_back(float x) {
    if (x < 0.5f) return (((4.0f * x) * x) * ((7.189819f * x) - 2.5949094f)) / 2.0f;
    const float dt = (2.0f * x) - 2.0f;
    return (((dt * dt) * ((3.5949094f * dt) + 2.5949094f)) + 2.0f) / 2.0f;
}
float out_bounce(float x) {
    if (x < 0.36363637f) return 7.5625f * square(x);
    if (x < 0.72727275f) return (7.5625f * square(x - 0.54545456f)) + 0.75f;
    if (static_cast<double>(x) < 0.9090909090909091) return (7.5625f * square(x - 0.8181818f)) + 0.9375f;
    return (7.5625f * square(x - 0.95454544f)) + 0.984375f;
}
float in_bounce(float x) { return 1.0f - out_bounce(1.0f - x); }
float in_out_bounce(float x) {
    if (x < 0.5f) return (1.0f - out_bounce(1.0f - (2.0f * x))) / 2.0f;
    return (1.0f + out_bounce((2.0f * x) - 1.0f)) / 2.0f;
}
float in_circ(float x) { return static_cast<float>(-std::sqrt(static_cast<double>(1.0f - (x * x)))) + 1.0f; }
float out_circ(float x) { return static_cast<float>(std::sqrt(static_cast<double>(1.0f - square(x - 1.0f)))); }
float in_out_circ(float x) {
    const double d = static_cast<double>(x);
    if (x < 0.5f) return static_cast<float>((1.0 - std::sqrt(1.0 - power(2.0 * d, 2.0))) / 2.0);
    return static_cast<float>((std::sqrt(1.0 - power((-2.0 * d) + 2.0, 2.0)) + 1.0) / 2.0);
}
float in_out_power(float x, double exponent) {  // (the second half of four of them)
    return static_cast<float>(1.0 - (power((-2.0 * static_cast<double>(x)) + 2.0, exponent) / 2.0));
}
float in_cubic(float x) { return cube(x); }
float out_cubic(float x) { return 1.0f - cube(1.0f - x); }
float in_out_cubic(float x) { return x < 0.5f ? 4.0f * cube(x) : in_out_power(x, 3.0); }
float in_quad(float x) { return x * x; }
float out_quad(float x) { return 1.0f - square(1.0f - x); }
float in_out_quad(float x) { return x < 0.5f ? 2.0f * square(x) : in_out_power(x, 2.0); }
float in_quart(float x) { return square(square(x)); }
float out_quart(float x) { return 1.0f - square(square(1.0f - x)); }
float in_out_quart(float x) { return x < 0.5f ? 8.0f * square(square(x)) : in_out_power(x, 4.0); }
float in_quint(float x) { return square(square(x)) * x; }
float out_quint(float x) { return 1.0f - static_cast<float>(power(1.0 - static_cast<double>(x), 5.0)); }
float in_out_quint(float x) {
    if (static_cast<double>(x) < 0.5) return ((((16.0f * x) * x) * x) * x) * x;
    return in_out_power(x, 5.0);
}
float in_elastic(float x) {
    if (x == 0.0f || x == 1.0f) return x == 0.0f ? 0.0f : 1.0f;
    const double d = static_cast<double>(x);
    return static_cast<float>(-power(2.0, (10.0 * d) - 10.0) * std::sin(((d * 10.0) - 10.75) * 2.094395160675049));
}
float out_elastic(float x) {
    if (x == 0.0f || x == 1.0f) return x == 0.0f ? 0.0f : 1.0f;
    const double d = static_cast<double>(x);
    return static_cast<float>((power(2.0, -10.0 * d) * std::sin(((d * 10.0) - 0.75) * 2.094395160675049)) + 1.0);
}
float in_out_elastic(float x) {
    if (x == 0.0f || x == 1.0f) return x == 0.0f ? 0.0f : 1.0f;
    const double d = static_cast<double>(x), sin = std::sin(((20.0 * d) - 11.125) * 1.3962634801864624);
    if (x < 0.5f) return static_cast<float>(-(power(2.0, (20.0 * d) - 10.0) * sin) / 2.0);
    return static_cast<float>(((power(2.0, (-20.0 * d) + 10.0) * sin) / 2.0) + 1.0);
}
float in_expo(float x) { return x == 0.0f ? 0.0f : static_cast<float>(power(2.0, (10.0 * static_cast<double>(x)) - 10.0)); }
float out_expo(float x) { return x == 1.0f ? 1.0f : 1.0f - static_cast<float>(power(2.0, -10.0 * static_cast<double>(x))); }
float in_out_expo(float x) {
    const double d = static_cast<double>(x);
    if (x < 0.5f) return x == 0.0f ? 0.0f : static_cast<float>(power(2.0, (20.0 * d) - 10.0) / 2.0);
    return x == 1.0f ? 1.0f : static_cast<float>((2.0 - power(2.0, (-20.0 * d) + 10.0)) / 2.0);
}
float in_sine(float x) { return 1.0f - mth_cos(static_cast<double>(x * 1.5707964f)); }
float out_sine(float x) { return mth_sin(static_cast<double>(x * 1.5707964f)); }
float in_out_sine(float x) { return -(mth_cos(static_cast<double>(3.1415927f * x)) - 1.0f) / 2.0f; }
float constant(float) { return 0.0f; }
float linear(float x) { return x; }

constexpr struct {
    std::string_view name;
    float (*of)(float);
} kEases[] = {{"constant", constant},
              {"linear", linear},
              {"in_back", in_back},
              {"in_bounce", in_bounce},
              {"in_circ", in_circ},
              {"in_cubic", in_cubic},
              {"in_elastic", in_elastic},
              {"in_expo", in_expo},
              {"in_quad", in_quad},
              {"in_quart", in_quart},
              {"in_quint", in_quint},
              {"in_sine", in_sine},
              {"in_out_back", in_out_back},
              {"in_out_bounce", in_out_bounce},
              {"in_out_circ", in_out_circ},
              {"in_out_cubic", in_out_cubic},
              {"in_out_elastic", in_out_elastic},
              {"in_out_expo", in_out_expo},
              {"in_out_quad", in_out_quad},
              {"in_out_quart", in_out_quart},
              {"in_out_quint", in_out_quint},
              {"in_out_sine", in_out_sine},
              {"out_back", out_back},
              {"out_bounce", out_bounce},
              {"out_circ", out_circ},
              {"out_cubic", out_cubic},
              {"out_elastic", out_elastic},
              {"out_expo", out_expo},
              {"out_quad", out_quad},
              {"out_quart", out_quart},
              {"out_quint", out_quint},
              {"out_sine", out_sine}};
static_assert(std::size(kEases) == 32);

}  // namespace

float Ease::of(float x) const { return kind == kBezier ? cubic_bezier(bezier, x) : kEases[kind].of(x); }

bool ease_named(std::string_view name, Ease& out) {
    const auto at = std::ranges::find(kEases, name, [](const auto& e) { return e.name; });
    if (at == std::end(kEases)) return false;
    out.kind = static_cast<u8>(at - std::begin(kEases));
    return true;
}

// ---------------------------------------------------------------------------- values

namespace {

bool is_colour(Kind kind) { return kind == Kind::kRgbColor || kind == Kind::kArgbColor; }
bool is_number(Kind kind) { return kind == Kind::kFloat || kind == Kind::kAngleDegrees; }
// ARGB.vector3fFromRGB24, vector4fFromARGB32
void colour_of(u32 argb, float (&out)[4]) {
    for (u32 c = 0; c < 3; ++c) out[c] = static_cast<float>(argb >> (16 - 8 * c) & 255) / 255.0f;
    out[3] = static_cast<float>(argb >> 24) / 255.0f;
}
const std::vector<AttributeThing::Particle>& particles_of(const std::shared_ptr<const AttributeThing>& thing) {
    static const std::vector<AttributeThing::Particle> kNone;
    return thing ? thing->particles : kNone;
}

void apply_colour(const AttributeWord& word, bool alpha, float (&c)[4]) {
    const float (&by)[4] = word.colour;
    switch (word.op) {
        case Op::kAlphaBlend: {  // ARGB.alphaBlend
            const float source = by[3];
            if (!alpha) {
                if (source == 0.0f) return;
                for (u32 i = 0; i < 3; ++i) c[i] = lerp(source, c[i], by[i]);  // "destination.lerp(sourceRgb, sourceAlpha, ...)"
                return;
            }
            if (source == 1.0f) return void(std::ranges::copy(by, c));
            if (source == 0.0f) return;
            const float result = source + (c[3] * (1.0f - source));
            for (u32 i = 0; i < 3; ++i) c[i] = ((by[i] * source) + (c[i] * (result - source))) / result;
            c[3] = result;
            return;
        }
        case Op::kAdd:
            for (u32 i = 0; i < 3; ++i) c[i] = java_min(c[i] + by[i], 1.0f);
            return;
        case Op::kSubtract:
            for (u32 i = 0; i < 3; ++i) c[i] = java_max(c[i] - by[i], 0.0f);
            return;
        case Op::kMultiply:  // (Of two of which one is white it is the other: the same.)
            for (u32 i = 0; i < (alpha ? 4u : 3u); ++i) c[i] = c[i] * by[i];
            return;
        case Op::kBlendToGray: {
            const float gray = ((c[0] * 0.3f) + (c[1] * 0.59f)) + (c[2] * 0.11f);
            const float scaled = gray * word.number, to = scaled < 0.0f ? 0.0f : scaled > 1.0f ? 1.0f : scaled;  // scaleRGB
            for (u32 i = 0; i < 3; ++i) c[i] = lerp(word.alpha, c[i], to);
            return;
        }
        default: std::ranges::copy(by, c);
    }
}

// MobSpawnSettingsModifier.Overlay: a category that the second names is the second's, and so is what a type costs.
std::shared_ptr<const MobSpawns> overlaid(const std::shared_ptr<const MobSpawns>& first,
                                          const std::shared_ptr<const MobSpawns>& second) {
    if (!first) return second;
    if (!second) return first;
    auto out = std::make_shared<MobSpawns>(*first);
    for (usize c = 0; c < std::size(out->of); ++c)
        if (second->named[c]) out->named[c] = true, out->of[c] = second->of[c];
    for (const MobSpawns::Cost& cost : second->costs) {
        const auto at = std::ranges::find(out->costs, cost.type, &MobSpawns::Cost::type);
        if (at != out->costs.end())
            *at = cost;
        else
            out->costs.push_back(cost);
    }
    return out;
}

// AttributeType.keyframeLerp and AttributeModifier.argumentKeyframeLerp: what stands between two keyframes.
void between(Kind kind, float alpha, const AttributeWord& from, const AttributeWord& to, AttributeWord& out) {
    // LerpFunction.ofStep(1): of what is no quantity, and of all that is done to a boolean
    out = alpha >= 1.0f ? to : from;
    if (is_number(kind)) {
        out.number = lerp(alpha, from.number, to.number), out.alpha = lerp(alpha, from.alpha, to.alpha);
    } else if (kind == Kind::kInteger) {
        out.whole = lerp_int(alpha, from.whole, to.whole);
    } else if (is_colour(kind)) {
        for (u32 i = 0; i < 4; ++i) out.colour[i] = lerp(alpha, from.colour[i], to.colour[i]);
        out.number = lerp(alpha, from.number, to.number), out.alpha = lerp(alpha, from.alpha, to.alpha);
    } else if (kind == Kind::kAmbientParticles) {  // ofListCrossFade
        if (alpha == 0.0f || alpha == 1.0f) return void(out = alpha == 0.0f ? from : to);
        auto all = std::make_shared<AttributeThing>();
        for (AttributeThing::Particle p : particles_of(from.thing))
            p.probability = p.probability * (1.0f - alpha), all->particles.push_back(std::move(p));
        for (AttributeThing::Particle p : particles_of(to.thing))
            p.probability = p.probability * alpha, all->particles.push_back(std::move(p));
        out.thing = std::move(all);
    }
}

// AttributeRange.sanitize: a number that is none goes through it. (The table has the greatest float where there is no end.)
void into_range(const env::Attribute& of, float& number) {
    if (number < of.least && of.least != -FLT_MAX) number = of.least;
    if (number > of.most && of.most != FLT_MAX) number = of.most;
}

}  // namespace

void apply(const AttributeWord& word, AttributeValue& subject) {
    const Kind kind = env::kAttributes[word.attribute].kind;
    if (is_number(kind)) {
        float& its = subject.number;
        switch (word.op) {
            case Op::kAlphaBlend: its = lerp(word.alpha, its, word.number); return;
            case Op::kAdd: its = its + word.number; return;
            case Op::kSubtract: its = its - word.number; return;
            case Op::kMultiply: its = its * word.number; return;
            case Op::kMinimum: its = java_min(its, word.number); return;
            case Op::kMaximum: its = java_max(its, word.number); return;
            default: its = word.number; return;
        }
    }
    if (is_colour(kind)) return apply_colour(word, kind == Kind::kArgbColor, subject.colour);
    switch (kind) {
        case Kind::kBoolean: subject.whole = word.of_flag(subject.whole != 0); return;
        case Kind::kInteger: {
            i32& its = subject.whole;
            switch (word.op) {
                case Op::kAdd: its = java_add(its, word.whole); return;
                case Op::kSubtract: its = java_sub(its, word.whole); return;
                case Op::kMultiply: its = java_mul(its, word.whole); return;
                case Op::kMinimum: its = std::min(its, word.whole); return;
                case Op::kMaximum: its = std::max(its, word.whole); return;
                default: its = word.whole; return;
            }
        }
        case Kind::kMobSpawnSettings:
            subject.spawns = word.op == Op::kOverlay ? overlaid(subject.spawns, word.spawns) : word.spawns;
            return;
        case Kind::kAmbientParticles:
            if (word.op == Op::kAppend) {
                const std::vector<AttributeThing::Particle>&more = particles_of(word.thing), &there = particles_of(subject.thing);
                if (more.empty()) return;
                // (What the subject alone holds was made here, of the first that was appended: it grows where it is, for a level
                // may have hundreds of tracks that append. All others hold what is somebody's: a file's, a tick's.)
                if (!there.empty() && subject.thing.use_count() == 1) {
                    auto& all = const_cast<AttributeThing&>(*subject.thing).particles;
                    all.insert(all.end(), more.begin(), more.end());
                    return;
                }
                if (!there.empty()) {
                    auto all = std::make_shared<AttributeThing>();
                    all->particles = there;
                    all->particles.insert(all->particles.end(), more.begin(), more.end());
                    return void(subject.thing = std::move(all));
                }
            }
            subject.thing = word.thing;
            return;
        default: subject.whole = word.whole, subject.thing = word.thing;
    }
}

AttributeValue value_of(const AttributeWord& word) {
    AttributeValue out;
    out.number = word.number, out.whole = word.whole, out.spawns = word.spawns, out.thing = word.thing;
    std::ranges::copy(word.colour, out.colour);
    return out;
}

bool same_value(u32 attribute, const AttributeValue& a, const AttributeValue& b) {
    const Kind kind = env::kAttributes[attribute].kind;
    // Float.equals, Float.floatToIntBits: one that is no number is like any other that is none
    const auto same = [](float x, float y) {
        return std::bit_cast<u32>(x) == std::bit_cast<u32>(y) || (std::isnan(x) && std::isnan(y));
    };
    if (is_number(kind)) return same(a.number, b.number);
    if (is_colour(kind)) {
        bool all = kind == Kind::kRgbColor || same(a.colour[3], b.colour[3]);
        for (u32 i = 0; i < 3; ++i) all = all && same(a.colour[i], b.colour[i]);
        return all;
    }
    if (kind == Kind::kMobSpawnSettings) return false;
    static const AttributeThing kNothing;
    return a.whole == b.whole && (a.thing ? *a.thing : kNothing) == (b.thing ? *b.thing : kNothing);
}

AttributeValue default_value(u32 attribute) {
    const env::Attribute& of = env::kAttributes[attribute];
    AttributeValue out;
    out.number = of.number;
    if (is_colour(of.kind))
        colour_of(static_cast<u32>(of.whole), out.colour);
    else
        out.whole = of.whole;
    // What each of the others is, as its codec writes it. (MobSpawnSettings.EMPTY, BackgroundMusic.EMPTY, AmbientSounds.EMPTY, an
    // empty list; ParticleTypes.DRIPPING_DRIPSTONE_WATER; and what the two rules of beds say to who may not sleep:
    // Component.translatable("block.minecraft.bed.no_sleep").)
    const auto one = [](std::string_view key, std::string_view text) {  // {<key>: "<text>"}
        std::vector<u8> said{nbt::kCompound, nbt::kString, 0, static_cast<u8>(key.size())};
        said.insert(said.end(), key.begin(), key.end());
        said.push_back(0), said.push_back(static_cast<u8>(text.size()));
        said.insert(said.end(), text.begin(), text.end());
        said.push_back(nbt::kEnd);
        return said;
    };
    std::vector<u8> said;
    switch (of.kind) {
        case Kind::kBedRule: said = one("translate", "block.minecraft.bed.no_sleep"); break;
        case Kind::kParticle: said = one("type", "minecraft:dripping_dripstone_water"); break;
        case Kind::kBackgroundMusic:
        case Kind::kAmbientSounds: said = {nbt::kCompound, nbt::kEnd}; break;
        default: return out;
    }
    auto thing = std::make_shared<AttributeThing>();
    thing->said = std::move(said);
    out.thing = std::move(thing);
    return out;
}

AttributeValue static_value(const Environment& of, u32 type, u32 attribute, u32 biome) {
    AttributeValue out = default_value(attribute);
    if (type < of.types.size())
        if (const AttributeWord* const word = of.types[type].attributes.find(attribute)) apply(*word, out);
    if (biome < of.biomes.size())
        if (const AttributeWord* const word = of.biomes[biome].find(attribute)) apply(*word, out);
    into_range(env::kAttributes[attribute], out.number);
    return out;
}

u64 weight_of(const AttributeWord& word) {
    u64 out = 0;
    if (word.thing) {
        out += word.thing->said.size() / 64;
        for (const AttributeThing::Particle& p : word.thing->particles) out += 1 + p.said.size() / 64;
    }
    if (word.spawns) {
        for (const auto& list : word.spawns->of) out += list.size();
        out += word.spawns->costs.size();
    }
    return out;
}

// ---------------------------------------------------------------------------- the weather

namespace {

// WeatherAttributes.RAIN and THUNDER.
struct WeatherWords {
    std::vector<AttributeWord> rain, thunder;
};
const WeatherWords& weather_words() {
    static const WeatherWords& words = *new WeatherWords([] {
        // ARGB.colorFromFloat, color(float, int): "as8BitChannel(v)", which is Mth.floor(v * 255)
        const auto channel = [](float v) { return static_cast<u32>(std::floor(v * 255.0f)); };
        constexpr u32 kNight = 0x7a7aff;  // Timelines.NIGHT_SKY_LIGHT_COLOR
        const auto all = [&](float sky, float factor, float cloud, float cloud_factor, float red, float blue, float light) {
            std::vector<AttributeWord> out;
            const auto word = [&](u32 of, Op op) -> AttributeWord& {
                AttributeWord& w = out.emplace_back();
                w.attribute = of, w.op = op;
                return w;
            };
            const u32 dim = 255u << 24 | channel(red) << 16 | channel(red) << 8 | channel(blue);
            AttributeWord& of_sky = word(attribute::kVisualSkyColor, Op::kBlendToGray);
            of_sky.number = sky, of_sky.alpha = factor;
            colour_of(dim, word(attribute::kVisualFogColor, Op::kMultiply).colour);
            AttributeWord& of_clouds = word(attribute::kVisualCloudColor, Op::kBlendToGray);
            of_clouds.number = cloud, of_clouds.alpha = cloud_factor;
            AttributeWord& level = word(attribute::kGameplaySkyLightLevel, Op::kAlphaBlend);
            level.number = 4.0f, level.alpha = light;
            colour_of(channel(light) << 24 | kNight, word(attribute::kVisualSkyLightColor, Op::kAlphaBlend).colour);
            AttributeWord& of_light = word(attribute::kVisualSkyLightFactor, Op::kAlphaBlend);
            of_light.number = 0.24f, of_light.alpha = light;
            word(attribute::kVisualStarBrightness, Op::kOverride).number = 0.0f;
            colour_of(dim, word(attribute::kVisualSunriseSunsetColor, Op::kMultiply).colour);
            word(attribute::kGameplayBeesStayInHive, Op::kOverride).whole = 1;
            return out;
        };
        return WeatherWords{all(0.6f, 0.75f, 0.24f, 0.5f, 0.5f, 0.6f, 0.3125f),
                            all(0.24f, 0.94f, 0.095f, 0.94f, 0.25f, 0.3f, 0.52734375f)};
    }());
    return words;
}

// WeatherAttributes.addLayer, and AttributeType.stateChangeLerp: of what is no quantity a step at nought.
void apply_weather(u32 attribute, float rain_level, float thunder_level, AttributeValue& its) {
    const auto by = [&](const std::vector<AttributeWord>& words, float level) {
        const auto word = std::ranges::find(words, attribute, &AttributeWord::attribute);
        if (word == words.end() || !(level > 0.0f)) return;
        AttributeValue with = its;
        apply(*word, with);
        const Kind kind = env::kAttributes[attribute].kind;
        if (is_number(kind)) {
            its.number = lerp(level, its.number, with.number);
        } else if (is_colour(kind)) {
            for (u32 i = 0; i < 4; ++i) its.colour[i] = lerp(level, its.colour[i], with.colour[i]);
        } else {
            its = with;
        }
    };
    const float thunder = thunder_level * rain_level, rain = rain_level - thunder;  // Level.getThunderLevel: the product
    by(weather_words().rain, rain), by(weather_words().thunder, thunder);
}

}  // namespace

// ---------------------------------------------------------------------------- a level's

// AttributeTrackSampler over a KeyframeTrackSampler.
struct Surroundings::Track {
    const AttributeTrack* track;
    u32 clock;
    i32 period;  // 0: none
    bool sampled = false;
    u32 sampled_at = 0;
    AttributeWord argument{};
    u32 held = 0;  // of what is no quantity: which keyframe's it is

    void sample(i64 total);
    void step(i64 total, u32 now) {
        if (sampled && sampled_at == now) return;
        sample(total), sampled = true, sampled_at = now;
    }
};

// KeyframeTrackSampler.sample. (The segments - bakeSegments - are not kept: from the last keyframe a period back to the first,
// from each to the next, and from the last to the first a period on.)
void Surroundings::Track::sample(i64 total) {
    const std::vector<AttributeTrack::Keyframe>& keys = track->keyframes;
    const usize n = keys.size();
    held = 0;
    if (n == 1) return void(argument = keys[0].argument);
    const i64 at = period ? ((total % period) + period) % period : total;  // Math.floorMod
    // getSegmentAt: the first segment that ends behind `at`, or the last there is.
    const auto next =
        std::ranges::upper_bound(keys, at, {}, [](const AttributeTrack::Keyframe& k) { return static_cast<i64>(k.ticks); });
    usize to = static_cast<usize>(next - keys.begin()), from;
    i32 from_ticks, to_ticks;
    if (to == 0 && !period) to = 1;
    if (to == n && !period) to = n - 1;
    if (to == 0) {
        from = n - 1;
        from_ticks = java_sub(keys[from].ticks, period), to_ticks = keys[to].ticks;
    } else if (to == n) {
        from = n - 1, to = 0;
        from_ticks = keys[from].ticks, to_ticks = java_add(keys[to].ticks, period);
    } else {
        from = to - 1;
        from_ticks = keys[from].ticks, to_ticks = keys[to].ticks;
    }
    float alpha = 1.0f;
    if (at <= from_ticks)
        to = from;
    else if (at < to_ticks)
        alpha = track->ease.of(static_cast<float>(at - from_ticks) / static_cast<float>(java_sub(to_ticks, from_ticks)));
    held = static_cast<u32>(alpha >= 1.0f ? to : from);
    if (at <= from_ticks || at >= to_ticks) return void(argument = keys[to].argument);
    between(env::kAttributes[track->attribute].kind, alpha, keys[from].argument, keys[to].argument, argument);
}

Surroundings::Surroundings(std::shared_ptr<const Environment> of, u32 type, const Level& level, std::span<const u32> more)
    : environment_(std::move(of)), type_(type), level_(level), of_(kAttributes) {
    const Environment& all = *environment_;
    for (u32 a = 0; a < kAttributes; ++a) of_[a].base = default_value(a);
    if (type < all.types.size())
        for (const AttributeWord& word : all.types[type].attributes.all) apply(word, of_[word.attribute].base);
    for (const AttributeMap& biome : all.biomes)
        for (const AttributeWord& word : biome.all) of_[word.attribute].by_biome = true;
    const auto run = [&](std::span<const u32> timelines) {
        for (const u32 t : timelines) {
            if (t >= all.timelines.size()) continue;
            const TimelineTracks& timeline = all.timelines[t];
            for (const AttributeTrack& track : timeline.tracks)
                of_[track.attribute].tracks.push_back({.track = &track, .clock = timeline.clock, .period = timeline.period});
        }
    };
    if (type < all.types.size()) run(all.types[type].timelines);
    for (Attribute& a : of_) a.behind = static_cast<u32>(a.tracks.size());
    if (level_.rain)
        for (const AttributeWord& word : weather_words().rain) of_[word.attribute].by_weather = true;  // (THUNDER has the same)
    run(more);
    for (Attribute& a : of_)
        for (const Track& t : a.tracks) a.cost += 1 + 4 * t.track->heaviest;  // (faded from two to one, and appended)
}
Surroundings::~Surroundings() = default;

void Surroundings::work_out(u32 attribute, u32 biome, AttributeValue& out) {
    Attribute& a = of_[attribute];
    out = a.base;
    if (a.by_biome && biome < environment_->biomes.size())
        if (const AttributeWord* const word = environment_->biomes[biome].find(attribute)) apply(*word, out);
    const auto weather = [&] {
        if (a.by_weather) apply_weather(attribute, *level_.rain, *level_.thunder, out);
    };
    for (u32 t = 0; t < a.tracks.size(); ++t) {
        if (t == a.behind) weather();
        Track& track = a.tracks[t];
        track.step(level_.clocks[track.clock].total_ticks, now_);
        apply(track.argument, out);
    }
    if (a.behind == a.tracks.size()) weather();
    into_range(env::kAttributes[attribute], out.number);
}

const AttributeValue& Surroundings::at(u32 attribute, u32 biome) {
    Attribute& a = of_[attribute];
    if (a.by_biome) return work_out(attribute, biome, scratch_), scratch_;
    if (!a.cached || a.cached_at != now_) work_out(attribute, biome, a.now), a.cached = true, a.cached_at = now_;
    return a.now;
}

u64 Surroundings::cost(u32 attribute, u32 biome) const {
    const Attribute& a = of_[attribute];
    u64 out = 1 + a.cost;
    if (type_ < environment_->types.size())
        if (const AttributeWord* const word = environment_->types[type_].attributes.find(attribute)) out += 2 * weight_of(*word);
    if (a.by_biome && biome < environment_->biomes.size())
        if (const AttributeWord* const word = environment_->biomes[biome].find(attribute)) out += 2 * weight_of(*word);
    return out;
}

u32 Surroundings::spawn_rows_as_made() const {
    return type_ < environment_->types.size() ? environment_->types[type_].spawn_rows : 0;
}
u32 Surroundings::spawn_rows() {
    const u32 first = spawn_rows_as_made();
    if (!first) return 0;
    // (As lay_spawns has them, read/timelines.cpp: the first track's go round fastest.)
    Attribute& a = of_[attribute::kGameplayNaturalMobSpawns];
    u32 which = 0, of_one = 1;
    for (u32 t = 0; t < a.behind; ++t) {
        Track& track = a.tracks[t];
        track.step(level_.clocks[track.clock].total_ticks, now_);
        which += track.held * of_one, of_one *= static_cast<u32>(track.track->keyframes.size());
    }
    const u32 biomes = static_cast<u32>(environment_->biomes.size());
    return first + (a.behind ? 1 + which : 0) * biomes;
}

AttributeValue Surroundings::value(u32 attribute, u32 biome) { return at(attribute, biome); }
float Surroundings::number(u32 attribute, u32 biome) { return at(attribute, biome).number; }
i32 Surroundings::whole(u32 attribute, u32 biome) { return at(attribute, biome).whole; }

}  // namespace server::packs
