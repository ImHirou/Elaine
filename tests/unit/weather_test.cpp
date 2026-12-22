// SPDX-License-Identifier: GPL-3.0-or-later
// The weather: one tick of its cycle, how the sky follows it, what rain takes from the sky's
// light - and the packet that tells a client, field by field. The numbers are worked out by hand
// from the 26.3 jar (ServerLevel.advanceWeatherCycle, Level.isRaining, WeatherAttributes), not
// by the code under test.
#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <vector>

#include "proto/packets.hpp"
#include "server/clock.hpp"
#include "server/weather.hpp"

using namespace server;
using namespace proto;

namespace {

// What the cycle asks of the random source, in order, each answered with the least it may be.
struct Draws {
    std::vector<WeatherSpan> asked;
    i32 operator()(WeatherSpan span) {
        asked.push_back(span);
        return span.min;
    }
};
bool same(WeatherSpan a, WeatherSpan b) { return a.min == b.min && a.max == b.max; }

}  // namespace

TEST(Weather, ANewWorldDrawsItsWaits) {
    // Both timers at zero and nothing on: the thunder's wait is drawn, then the rain's.
    Weather w;
    Draws draw;
    advance_weather(w, draw);
    ASSERT_EQ(draw.asked.size(), 2u);
    EXPECT_TRUE(same(draw.asked[0], {12000, 180000}) && same(draw.asked[1], {12000, 180000}));
    EXPECT_EQ(w, (Weather{0, 12000, 12000, false, false}));
    // Then they count down, and nothing is drawn.
    advance_weather(w, draw);
    EXPECT_EQ(w, (Weather{0, 11999, 11999, false, false}));
    EXPECT_EQ(draw.asked.size(), 2u);
}

TEST(Weather, ATimerThatRunsOutTurnsItsStateOver) {
    // One tick left of the wait for rain: it rains, with the timer at zero - and the tick after
    // draws how long for. The thunder goes its own way.
    Weather w{0, 1, 500, false, false};
    Draws draw;
    advance_weather(w, draw);
    EXPECT_EQ(w, (Weather{0, 0, 499, true, false}));
    EXPECT_TRUE(draw.asked.empty());
    advance_weather(w, draw);
    ASSERT_EQ(draw.asked.size(), 1u);
    EXPECT_TRUE(same(draw.asked[0], {12000, 24000}));  // RAIN_DURATION
    EXPECT_EQ(w, (Weather{0, 12000, 498, true, false}));
    // And the end of the rain, and of a thunder: off, then the wait is drawn.
    w = {0, 1, 1, true, true};
    advance_weather(w, draw);
    EXPECT_EQ(w, (Weather{0, 0, 0, false, false}));
    w = {0, 7, 0, true, true};
    draw.asked.clear();
    advance_weather(w, draw);
    ASSERT_EQ(draw.asked.size(), 1u);
    EXPECT_TRUE(same(draw.asked[0], {3600, 15600}));  // THUNDER_DURATION
    EXPECT_EQ(w, (Weather{0, 6, 3600, true, true}));
}

TEST(Weather, AClearSpellHoldsBothOff) {
    // While it counts down nothing is on and nothing is drawn; a timer stands at one tick - at
    // zero for what the spell put out - so that the cycle begins anew behind it.
    Weather w{2, 900, 900, true, false};
    Draws draw;
    advance_weather(w, draw);
    EXPECT_EQ(w, (Weather{1, 0, 1, false, false}));
    advance_weather(w, draw);
    EXPECT_EQ(w, (Weather{0, 1, 1, false, false}));
    EXPECT_TRUE(draw.asked.empty());
    // The spell is over: both timers run out and turn over - it rains and thunders, as vanilla's does.
    advance_weather(w, draw);
    EXPECT_EQ(w, (Weather{0, 0, 0, true, true}));
}

TEST(Weather, TheSkyFollowsAHundredthATick) {
    // Float sums of 0.01f: "it rains" from the twentieth step (0.20000002), thunder - in full
    // rain - from the ninety-first; the hundredth step is 0.99999934, the next is 1.
    float level = 0.0f;
    for (int step = 1; step <= 101; ++step) {
        level = weather_level(level, true);
        EXPECT_EQ(is_raining(level), step >= 20) << step;
        EXPECT_EQ(is_thundering(1.0f, level), step >= 91) << step;
        if (step == 1) {
            EXPECT_EQ(level, 0.01f);
        }
        if (step == 100) {
            EXPECT_EQ(std::bit_cast<u32>(level), std::bit_cast<u32>(0.99999934f));
        }
    }
    EXPECT_EQ(level, 1.0f);
    EXPECT_EQ(weather_level(level, true), 1.0f);
    // Down again: it rains for eighty steps more, and the hundred-and-first is none.
    for (int step = 1; step <= 101; ++step) {
        level = weather_level(level, false);
        EXPECT_EQ(is_raining(level), step <= 80) << step;
        if (step == 100) {
            EXPECT_GT(level, 0.0f);
        }
    }
    EXPECT_EQ(level, 0.0f);
    EXPECT_EQ(weather_level(level, false), 0.0f);
    // Thunder counts for as much as there is rain.
    EXPECT_FALSE(is_thundering(0.5f, 1.0f));
    EXPECT_TRUE(is_thundering(0.95f, 0.95f) == (static_cast<double>(0.95f * 0.95f) > 0.9));
    EXPECT_TRUE(is_thundering(1.0f, 0.91f));
}

TEST(Weather, RainTakesFromTheSkysLight) {
    // Noon, level 15. Rain blends it towards 4 by 0.3125: 15 - 0.3125 * 11 = 11.5625, three
    // levels down; thunder by 0.52734375: 9.19921875, five down. Each counts for as much as there
    // is of it: of thunder the product, of rain what is left without it.
    const auto darken = [](i64 t, float rain, float thunder) {
        return sky_darken(proto::reg::dimension_type::kOverworld, t, rain, thunder);
    };
    EXPECT_EQ(darken(6000, 0.0f, 0.0f), 0);
    EXPECT_EQ(darken(6000, 1.0f, 0.0f), 3);
    EXPECT_EQ(darken(6000, 1.0f, 1.0f), 5);
    EXPECT_EQ(darken(6000, 0.5f, 0.0f), 1);  // 15 - 0.5 * 3.4375 = 13.28125
    EXPECT_EQ(darken(6000, 0.0f, 1.0f), 0);  // thunder without rain is none
    // Half of each: the rain's half first (13.28125), then half of the thunder's blend of that
    // (13.28125 - 0.52734375 * 9.28125 = 8.38684...): 10.83404..., four down.
    EXPECT_EQ(darken(6000, 1.0f, 0.5f), 4);
    // The middle of the night is at 4 already, and stays there.
    EXPECT_EQ(darken(18000, 1.0f, 0.0f), 11);
    EXPECT_EQ(darken(18000, 1.0f, 1.0f), 11);
    // "When dark" (a bed, at 4 or more): a thunderstorm at noon is.
    EXPECT_GE(darken(6000, 1.0f, 1.0f), 4);
    EXPECT_LT(darken(6000, 1.0f, 0.0f), 4);
}

TEST(Weather, AStrikeIsDrawnByTheHit) {
    // How many draws of nextInt(48) come out as another number before one is nought: none with a chance of 1/48, so of what is
    // drawn evenly from [0, 1) as much as that; k of them with (47/48)^k / 48.
    EXPECT_EQ(draws_before_hit(0.0, 48), 0u);
    EXPECT_EQ(draws_before_hit(1.0 / 48 - 1e-9, 48), 0u);
    EXPECT_EQ(draws_before_hit(1.0 / 48 + 1e-9, 48), 1u);
    const double q = 47.0 / 48;
    EXPECT_EQ(draws_before_hit(1.0 - q * q - 1e-9, 48), 1u);
    EXPECT_EQ(draws_before_hit(1.0 - q * q + 1e-9, 48), 2u);
    // The most a double in [0, 1) says is a number, and so are the odds of a strike.
    EXPECT_LT(draws_before_hit(std::nextafter(1.0, 0.0), 48), 1800u);
    EXPECT_LT(draws_before_hit(std::nextafter(1.0, 0.0), 100000), 3700000u);
    EXPECT_EQ(draws_before_hit(1.0 / 100000 - 1e-12, 100000), 0u);
    EXPECT_EQ(draws_before_hit(1.0 / 100000 + 1e-12, 100000), 1u);
    // Every value of `drawn` counts for as much, so the mean over an even comb of them is the mean of the law: 47 draws in vain,
    // 99999 - and half are over by ln 2 of it.
    double sum = 0;
    constexpr u32 kTeeth = 1 << 20;
    for (u32 i = 0; i < kTeeth; ++i) sum += static_cast<double>(draws_before_hit((i + 0.5) / kTeeth, 48));
    EXPECT_NEAR(sum / kTeeth, 47.0, 0.01);
    EXPECT_NEAR(static_cast<double>(draws_before_hit(0.5, 100000)), 69314.0, 1.0);
}

TEST(WeatherPackets, GameEvent) {
    // ClientboundGameEventPacket: the type as a byte, a float.
    u8 buf[8];
    const cb::GameEvent rain{cb::GameEvent::kRainLevelChange, 0.25f};
    ASSERT_EQ(rain.bound(), 5u);
    ASSERT_EQ(rain.encode(buf) - buf, 5);
    const u8 expected[] = {7, 0x3E, 0x80, 0x00, 0x00};
    EXPECT_TRUE(std::equal(expected, expected + 5, buf));
    EXPECT_EQ(cb::GameEvent::kStartRaining, 1);
    EXPECT_EQ(cb::GameEvent::kStopRaining, 2);
    EXPECT_EQ(cb::GameEvent::kThunderLevelChange, 8);
}
