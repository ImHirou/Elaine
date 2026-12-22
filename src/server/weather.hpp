// SPDX-License-Identifier: GPL-3.0-or-later
// The weather of a world: what is kept of it (WeatherData), and one tick of its cycle
// (ServerLevel.advanceWeatherCycle), as pure functions. Who is told, and what follows from
// rain, is the game's (server/weather.cpp). Read from the 26.3 jar.
#pragma once

#include <cmath>

#include "base/types.hpp"

namespace server {

// WeatherData: how long the sky stays clear whatever the cycle would do (`/weather clear`), how
// long until rain and thunder each turn over, and whether each is on. All of it is saved.
struct Weather {
    i32 clear_time = 0;
    i32 rain_time = 0;
    i32 thunder_time = 0;
    bool raining = false;
    bool thundering = false;

    bool operator==(const Weather&) const = default;
};

// ServerLevel's four distributions (UniformInt.of: both ends are drawn), in ticks.
struct WeatherSpan {
    i32 min, max;
};
constexpr WeatherSpan kRainDelay{12000, 180000};
constexpr WeatherSpan kRainDuration{12000, 24000};
constexpr WeatherSpan kThunderDelay{12000, 180000};
constexpr WeatherSpan kThunderDuration{3600, 15600};

// One tick of the cycle, while the game rule advance_weather holds. `draw(span)` is
// UniformInt.sample. A clear spell counts down and holds both off, their timers at one tick (zero
// for the one that was on), so that the cycle draws anew when the spell is over; otherwise a timer
// that reaches zero turns its state over, and one that stands at zero is drawn - the length of
// what is on, or the wait for what is off.
template <class Draw>
void advance_weather(Weather& w, Draw&& draw) {
    if (w.clear_time > 0) {
        --w.clear_time;
        w.thunder_time = w.thundering ? 0 : 1;
        w.rain_time = w.raining ? 0 : 1;
        w.thundering = false;
        w.raining = false;
        return;
    }
    if (w.thunder_time > 0) {
        if (--w.thunder_time == 0) w.thundering = !w.thundering;
    } else {
        w.thunder_time = draw(w.thundering ? kThunderDuration : kThunderDelay);
    }
    if (w.rain_time > 0) {
        if (--w.rain_time == 0) w.raining = !w.raining;
    } else {
        w.rain_time = draw(w.raining ? kRainDuration : kRainDelay);
    }
}

// Level.rainLevel / thunderLevel after a tick: a hundredth towards what the weather is, within
// [0, 1] - a float sum, as a client is sent it.
constexpr float weather_level(float level, bool on) {
    const float next = on ? level + 0.01f : level - 0.01f;
    return next < 0.0f ? 0.0f : next > 1.0f ? 1.0f : next;
}

// Level.isRaining / isThundering (in a dimension that can have weather): thunder counts for as
// much as there is rain (getThunderLevel is the product).
constexpr bool is_raining(float rain_level) { return static_cast<double>(rain_level) > 0.2; }
constexpr bool is_thundering(float rain_level, float thunder_level) {
    return static_cast<double>(thunder_level * rain_level) > 0.9;
}

// ServerLevel.tickThunder: "random.nextInt(100000) == 0", of a chunk in a tick; ServerLevel.tickChunk: "random.nextInt(48) == 0",
// random_tick_speed times a chunk and tick.
constexpr u32 kStrikesOneIn = 100000, kSettlesOneIn = 48;

// Such a chance is drawn for every chunk there is, in every tick, and hits once in a long while. Here it is drawn by the hit: how
// many draws of nextInt(one_in) come out as another number before the next that is nought, of one `drawn` evenly from [0, 1).
// That k go by has the chance (1 - 1/one_in)^k, which is turned about: each chunk is hit as often as if it had drawn for itself,
// and a tick in which nothing is hit asks one number whether it is reached.
inline u64 draws_before_hit(double drawn, u32 one_in) {
    return static_cast<u64>(std::floor(std::log1p(-drawn) / std::log1p(-1.0 / static_cast<double>(one_in))));
}

}  // namespace server
