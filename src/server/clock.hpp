// SPDX-License-Identifier: GPL-3.0-or-later
// World clocks: the time of a world, as 26.x keeps it. There is no "day time" any more - the
// server has clocks (minecraft:world_clock: the overworld's, the end's, a data pack's), each a count of ticks
// that runs at its own rate or stands still, and timelines (minecraft:timeline) that read a
// clock: `day` turns the overworld's clock into the day of 24000 ticks - where the sun is, how
// much light the sky gives - and names moments of it (time markers: day, noon, night, midnight).
// `/time` is about clocks.
//
// A port of ServerClockManager.ServerClockInstance, ClockTimeMarker, KeyframeTrackSampler and the
// one environment attribute a server computes from them (gameplay/sky_light_level, for
// Level.skyDarken) - pure functions over a clock's state, with vanilla's expressions as they are
// written: what a client is told of a clock it goes on computing by itself, and must agree.
#pragma once

#include <string_view>

#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "proto/registries.hpp"
#include "server/weather.hpp"

namespace server {

// How many clocks there are (minecraft:world_clock: the jar's two, and what data packs bring), and may be: each runs with every
// tick in every dimension, and whoever joins is told of all.
inline u32 clock_count() { return proto::gen::reg::world_clock::count(); }
inline constexpr u32 kMostClocks = 256;

// ServerClockInstance (ClockState, as it is saved).
struct Clock {
    i64 total_ticks = 0;
    float partial_tick = 0;
    float rate = 1;
    bool paused = false;

    void tick();  // one server tick of a clock that runs
};

// What every clock of a world is at, the world's own count of ticks (Level.getGameTime), and its
// weather - which counts ticks down as they do.
struct WorldTime {
    i64 game_time = 0;
    Clock clocks[kMostClocks];  // clock_count() of them
    Weather weather;
};

std::string_view clock_name(u32 clock);        // "minecraft:overworld"
u32 find_clock(std::string_view name);         // ~0u: there is none
std::string_view timeline_name(u32 timeline);  // "minecraft:day"
u32 find_timeline(std::string_view name);
u32 timeline_clock(u32 timeline);
u32 timeline_count();
// Timeline.getCurrentTicks / getPeriodCount: where in its period a timeline is, and how many
// periods have passed.
i64 timeline_ticks(u32 timeline, i64 total_ticks);
i32 timeline_repetitions(u32 timeline, i64 total_ticks);

// The time markers of a clock.
struct MarkerRef {
    std::string_view name;
    bool show_in_commands;
};
u32 marker_count();
bool marker_of_clock(u32 index, u32 clock, MarkerRef& out);

// ServerClockManager.moveToTimeMarker: on to the next time this marker comes round.
enum class Move : u8 { kNoMarker, kNotMoved, kMoved };
Move move_to_marker(Clock& c, u32 clock, std::string_view marker);

// ServerClockManager.isAtTimeMarker: does it come round just now?
bool at_marker(const Clock& c, u32 clock, std::string_view marker);

// The clock a dimension's `/time` means (DimensionType.defaultClock); ~0u: none.
u32 default_clock(u32 dimension_type);

// EasingType.CubicBezier.apply: the curve's y where its x is `x`, by the controls x1, y1, x2, y2 (`x1`, `x2` within [0, 1]).
float cubic_bezier(const float (&controls)[4], float x);

// What a dimension of this type (reg::dimension_type) has of the overworld's clock is what its timelines read off
// it: the day runs in the overworld alone (dimension::Type::has_day). In the nether and the end none of
// these three changes with the hour.
//
// Level.updateSkyBrightness: how many levels the sky's light is down by at this time of the overworld's
// clock, under this much rain and thunder (Level.rainLevel, thunderLevel: none but where there is weather).
// In the overworld under a clear sky 0 by day and 11 in the middle of the night; a noon of full rain is 3,
// of a thunderstorm 5. In the end always 0, in the nether always 11.
i32 sky_darken(u32 dimension_type, i64 overworld_ticks, float rain_level = 0.0f, float thunder_level = 0.0f);
// EnvironmentAttributes.SUN_ANGLE, in degrees: 0 at noon, on round the day (a daylight detector reads the hour
// off it) - and always where there is no day.
float sun_angle(u32 dimension_type, i64 overworld_ticks);
// EnvironmentAttributes.TURTLE_EGG_HATCH_CHANCE: how likely a random tick is to crack a turtle's egg at this time
// of the overworld's clock - certain for a while before dawn, rare by day, and rare always where there is no day.
float turtle_egg_hatch_chance(u32 dimension_type, i64 overworld_ticks);

}  // namespace server
