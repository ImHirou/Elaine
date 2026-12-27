// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/clock.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

#include PROTO_GEN_DIMENSION_TYPES_HPP
#include PROTO_GEN_TIMELINES_HPP

namespace server {

namespace dim = proto::gen::dimension;
namespace reg = proto::gen::reg;
namespace tl = proto::gen::timeline;

namespace {

constexpr float kTurtleEggHatchDefault = 0.002f;  // EnvironmentAttributes.TURTLE_EGG_HATCH_CHANCE: its default
constexpr float kSkyLightMost = 15.0f;            // EnvironmentAttributes.SKY_LIGHT_LEVEL: the top of its range

// Mth.floor(float)
i32 mth_floor(float v) {
    const i32 i = static_cast<i32>(v);
    return v < static_cast<float>(i) ? i - 1 : i;
}

// ClockTimeMarker.occursAt / resolveTimeToMoveTo (durationToNext).
bool occurs_at(const tl::Marker& m, i64 total_ticks) {
    return m.period == 0 ? m.ticks == total_ticks : m.ticks == total_ticks % m.period;
}
i64 time_to_move_to(const tl::Marker& m, i64 total_ticks) {
    if (m.period == 0) return m.ticks;
    const i64 duration = m.ticks - total_ticks % m.period;
    return total_ticks + (duration > 0 ? duration : m.period + duration);
}

// EasingType.CubicBezier.apply: the curve's y where its x is `x` - by Newton's method, four steps of at most a
// quarter each, then by halving - in floats, as written.
struct Bezier {
    float xa, xb, xc, ya, yb, yc;  // CubicCurve of x and of y: curveFromControls
    explicit Bezier(const float c[4])
        : xa(((3.0f * c[0]) - (3.0f * c[2])) + 1.0f),
          xb((-6.0f * c[0]) + (3.0f * c[2])),
          xc(3.0f * c[0]),
          ya(((3.0f * c[1]) - (3.0f * c[3])) + 1.0f),
          yb((-6.0f * c[1]) + (3.0f * c[3])),
          yc(3.0f * c[1]) {}
    static float curve(float a, float b, float c, float t) { return ((((a * t) + b) * t) + c) * t; }
    float apply(float x) const {
        float t = x;
        bool solved = false;
        for (int i = 0; i < 4; ++i) {
            const float error = curve(xa, xb, xc, t) - x;
            if (std::fabs(error) < 1.0e-5f) {
                solved = true;
                break;
            }
            const float gradient = ((((3.0f * xa) * t) + (2.0f * xb)) * t) + xc;
            if (gradient < 1.0e-5f) break;
            t = t - std::clamp(error / gradient, -0.25f, 0.25f);
        }
        if (!solved) {  // solveTBisect
            float t0 = 0.0f, t1 = 1.0f;
            // (Vanilla has no end to it where halving comes to nothing any more, which is nowhere: a curve between controls
            // within [0, 1] is no steeper than its floats are fine.)
            for (int i = 0; t0 < t1 && i < 64; ++i) {
                const float error = curve(xa, xb, xc, t) - x;
                if (std::fabs(error) < 1.0e-5f) break;
                if (error < 0.0f)
                    t0 = t;
                else
                    t1 = t;
                t = (t1 + t0) / 2.0f;
            }
        }
        return curve(ya, yb, yc, t);
    }
};

// KeyframeTrackSampler.sample for a track that repeats: the keyframes, one segment from the
// last (a period back) to the first and one from the last to the first a period on
// (bakeSegments); linear in between (EasingType.LINEAR, Mth.lerp) - or eased - in floats, as written.
float sample(const tl::Keyframe* keys, u32 n, i32 period, i64 ticks, const Bezier* ease = nullptr) {
    const i64 at = ((ticks % period) + period) % period;  // Math.floorMod
    // getSegmentAt: the first segment that ends after `at`, the last one if none does.
    i32 from_ticks = keys[n - 1].ticks - period, to_ticks = keys[0].ticks;
    float from = keys[n - 1].value, to = keys[0].value;
    for (u32 i = 0; at >= to_ticks && i < n; ++i) {
        from_ticks = keys[i].ticks;
        from = keys[i].value;
        const bool last = i + 1 == n;
        to_ticks = last ? keys[0].ticks + period : keys[i + 1].ticks;
        to = last ? keys[0].value : keys[i + 1].value;
    }
    if (at <= from_ticks) return from;
    if (at >= to_ticks) return to;
    float alpha = static_cast<float>(at - from_ticks) / static_cast<float>(to_ticks - from_ticks);
    if (ease) alpha = ease->apply(alpha);
    return from + alpha * (to - from);
}

}  // namespace

float cubic_bezier(const float (&controls)[4], float x) { return Bezier(controls).apply(x); }

void Clock::tick() {
    if (paused) return;
    partial_tick = partial_tick + rate;
    const i32 full = mth_floor(partial_tick);
    partial_tick = partial_tick - static_cast<float>(full);
    total_ticks = total_ticks + full;
}

std::string_view clock_name(u32 clock) { return reg::world_clock::names()[clock]; }
u32 find_clock(std::string_view name) { return reg::find(reg::registries[reg::world_clock::kRegistry], name); }
std::string_view timeline_name(u32 timeline) { return reg::timeline::names()[timeline]; }
u32 find_timeline(std::string_view name) { return reg::find(reg::registries[reg::timeline::kRegistry], name); }
u32 timeline_clock(u32 timeline) { return tl::kTimelines[timeline].clock; }
u32 timeline_count() { return reg::timeline::count(); }

i64 timeline_ticks(u32 timeline, i64 total_ticks) {
    const i32 period = tl::kTimelines[timeline].period;
    return period ? total_ticks % period : total_ticks;
}

i32 timeline_repetitions(u32 timeline, i64 total_ticks) {
    const i32 period = tl::kTimelines[timeline].period;
    return period ? static_cast<i32>(total_ticks / period) : 0;
}

u32 marker_count() { return static_cast<u32>(std::size(tl::kMarkers)); }

bool marker_of_clock(u32 index, u32 clock, MarkerRef& out) {
    const tl::Marker& m = tl::kMarkers[index];
    if (m.clock != clock) return false;
    out = {m.name, m.show_in_commands};
    return true;
}

namespace {

// (They are in the order of their names, and of one name in that of the clocks: a clock has each once.)
const tl::Marker* marker_named(u32 clock, std::string_view name) {
    const auto at =
        std::lower_bound(tl::kMarkers.begin(), tl::kMarkers.end(), name,
                         [clock](const tl::Marker& m, std::string_view n) { return m.name != n ? m.name < n : m.clock < clock; });
    return at != tl::kMarkers.end() && at->name == name && at->clock == clock ? &*at : nullptr;
}

}  // namespace

Move move_to_marker(Clock& c, u32 clock, std::string_view marker) {
    const tl::Marker* const m = marker_named(clock, marker);
    if (!m) return Move::kNoMarker;
    if (occurs_at(*m, c.total_ticks)) return Move::kNotMoved;
    c.total_ticks = time_to_move_to(*m, c.total_ticks);
    c.partial_tick = 0;
    return Move::kMoved;
}

bool at_marker(const Clock& c, u32 clock, std::string_view marker) {
    const tl::Marker* const m = marker_named(clock, marker);
    return m && occurs_at(*m, c.total_ticks);
}

u32 default_clock(u32 dimension_type) {
    const int clock = tl::kDefaultClock[dimension_type];
    return clock == tl::kNoClock ? ~0u : static_cast<u32>(clock);
}

// EnvironmentAttributeSystem.getDimensionValue(SKY_LIGHT_LEVEL): the attribute's default or what the dimension
// type says instead, through the layers the dimension has for it (addDynamicLayers: the timelines, then the
// weather) - the day's track, which multiplies, where the day runs, then WeatherAttributes' layer where there
// is weather - and into the attribute's range (sanitizeValue); then (int)(15.0f - value).
//
// The weather's layer: rain and thunder each blend the value towards 4 (FloatModifier.ALPHA_BLEND
// with FloatWithAlpha(4, 0.3125) and (4, 0.52734375)), and the blend counts for as much as there
// is of each (AttributeType.stateChangeLerp, Mth.lerp) - of thunder getThunderLevel(1), which is
// the product, of rain what is left of it without that.
i32 sky_darken(u32 dimension_type, i64 overworld_ticks, float rain_level, float thunder_level) {
    static_assert(tl::jar::kTimelines[tl::kSkyLightTimeline].clock == reg::world_clock::kOverworld);
    const dim::Type& type = dim::kTypes[dimension_type];
    float level = type.sky_light_level;
    if (type.has_day)
        level = level * sample(tl::kSkyLight, static_cast<u32>(std::size(tl::kSkyLight)),
                               tl::jar::kTimelines[tl::kSkyLightTimeline].period, overworld_ticks);
    const auto lerp = [](float alpha, float from, float to) { return from + alpha * (to - from); };
    const float thunder = thunder_level * rain_level, rain = rain_level - thunder;
    if (rain > 0.0f) level = lerp(rain, level, lerp(0.3125f, level, 4.0f));
    if (thunder > 0.0f) level = lerp(thunder, level, lerp(0.52734375f, level, 4.0f));
    if (level < 0.0f) level = 0.0f;
    if (level > kSkyLightMost) level = kSkyLightMost;
    return static_cast<i32>(15.0f - level);
}

// EnvironmentAttributeSystem.getValue(SUN_ANGLE, pos): the day's track, which sets it (no biome and no weather
// has a word about it), in degrees; without a day the attribute's default.
float sun_angle(u32 dimension_type, i64 overworld_ticks) {
    if (!dim::kTypes[dimension_type].has_day) return 0.0f;
    static const Bezier ease(tl::kSunAngleBezier);
    return sample(tl::kSunAngle, static_cast<u32>(std::size(tl::kSunAngle)), tl::jar::kTimelines[tl::kSkyLightTimeline].period,
                  overworld_ticks, &ease);
}

// EnvironmentAttributeSystem.getValue(TURTLE_EGG_HATCH_CHANCE, pos): the attribute's default, or what the
// day's track holds just now if that is more (FloatModifier.MAXIMUM; EasingType.CONSTANT: from a keyframe to
// the next the value is the keyframe's).
float turtle_egg_hatch_chance(u32 dimension_type, i64 overworld_ticks) {
    if (!dim::kTypes[dimension_type].has_day) return kTurtleEggHatchDefault;
    const i32 period = tl::jar::kTimelines[tl::kSkyLightTimeline].period;
    const i64 at = ((overworld_ticks % period) + period) % period;
    const u32 n = static_cast<u32>(std::size(tl::kTurtleEggHatchChance));
    float value = tl::kTurtleEggHatchChance[n - 1].value;  // (before the first keyframe: the last one's, a period back)
    for (u32 i = 0; i < n && at >= tl::kTurtleEggHatchChance[i].ticks; ++i) value = tl::kTurtleEggHatchChance[i].value;
    return std::max(kTurtleEggHatchDefault, value);
}

}  // namespace server
