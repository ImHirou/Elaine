// SPDX-License-Identifier: GPL-3.0-or-later
// Mob effects: MobEffectInstance's arithmetic (entity/effects.hpp) held to what the class does -
// the cases are read off MobEffectInstance.update, tickDownDuration and downgradeToHiddenEffect of
// the 26.3 jar - and the table by slot.
#include <gtest/gtest.h>

#include <limits>

#include "entity/effects.hpp"

using entity::Active;
using entity::Effect;
namespace fx = entity::fx;

namespace {

constexpr u8 kShown = Effect::kVisible | Effect::kShowIcon;
Effect speed(i32 duration, u8 amplifier, u8 flags = kShown) { return {duration, static_cast<u8>(fx::kSpeed), amplifier, flags}; }

}  // namespace

// "if (takeOver.amplifier > amplifier) { if (takeOver.isShorterDurationThan(this)) hiddenEffect = copy of this, with what
// lay under it; amplifier, duration = takeOver's; changed }".
TEST(Effects, AStrongerOneTakesOver) {
    Active a{speed(600, 0), {}};
    EXPECT_TRUE(a.update(speed(100, 2)));  // shorter: what it was lies under it
    EXPECT_EQ(a.now, speed(100, 2));
    ASSERT_EQ(a.hidden.size(), 1u);
    EXPECT_EQ(a.hidden[0], speed(600, 0));
    EXPECT_TRUE(a.update(speed(50, 3)));  // and again: a chain, the strongest on top
    EXPECT_EQ(a.now, speed(50, 3));
    ASSERT_EQ(a.hidden.size(), 2u);
    EXPECT_EQ(a.hidden[0], speed(100, 2));
    EXPECT_EQ(a.hidden[1], speed(600, 0));

    Active b{speed(600, 0), {}};
    EXPECT_TRUE(b.update(speed(1200, 1)));  // stronger and longer: nothing is left of the old one
    EXPECT_EQ(b.now, speed(1200, 1));
    EXPECT_TRUE(b.hidden.empty());
    EXPECT_TRUE(b.update(speed(Effect::kInfinite, 2)));  // one that lasts for ever is shorter than nothing
    EXPECT_TRUE(b.hidden.empty());
    EXPECT_TRUE(b.update(speed(10, 3)));  // ...and anything is shorter than it
    ASSERT_EQ(b.hidden.size(), 1u);
    EXPECT_EQ(b.hidden[0], speed(Effect::kInfinite, 2));
}

// "else if (isShorterDurationThan(takeOver)) { same amplifier: duration = takeOver's, changed; else under it: hiddenEffect =
// copy of takeOver (and nothing changed), or hiddenEffect.update(takeOver) }".
TEST(Effects, AWeakerOrEqualOne) {
    Active a{speed(600, 1), {}};
    EXPECT_FALSE(a.update(speed(600, 1))) << "the same";
    EXPECT_FALSE(a.update(speed(300, 1))) << "shorter";
    EXPECT_FALSE(a.update(speed(300, 0))) << "weaker and shorter";
    EXPECT_TRUE(a.hidden.empty());
    EXPECT_TRUE(a.update(speed(900, 1))) << "as strong, and longer";
    EXPECT_EQ(a.now, speed(900, 1));
    EXPECT_FALSE(a.update(speed(2000, 0))) << "weaker and longer: it lies under it, and nothing is another";
    EXPECT_EQ(a.now, speed(900, 1));
    ASSERT_EQ(a.hidden.size(), 1u);
    EXPECT_EQ(a.hidden[0], speed(2000, 0));
    EXPECT_FALSE(a.update(speed(3000, 0))) << "the one under it is given, and its answer not read";
    ASSERT_EQ(a.hidden.size(), 1u);
    EXPECT_EQ(a.hidden[0], speed(3000, 0));
    EXPECT_FALSE(a.update(speed(Effect::kInfinite, 0)));
    EXPECT_EQ(a.hidden[0], speed(Effect::kInfinite, 0));
    EXPECT_FALSE(a.update(speed(100, 0))) << "an infinite one is never the shorter";
    EXPECT_EQ(a.now, speed(900, 1));
}

// "if ((!takeOver.ambient && ambient) || changed) { ambient = takeOver.ambient; changed = true }; visible and showIcon
// are takeOver's wherever they differ, and that is a change".
TEST(Effects, HowItIsShownIsTheNewOnes) {
    Active a{speed(600, 0, kShown | Effect::kAmbient), {}};
    EXPECT_TRUE(a.update(speed(100, 0))) << "not ambient any more";
    EXPECT_EQ(a.now, speed(600, 0));
    EXPECT_FALSE(a.update(speed(100, 0, kShown | Effect::kAmbient))) << "an ambient one does not make ambient what is not";
    EXPECT_EQ(a.now, speed(600, 0));
    EXPECT_TRUE(a.update(speed(900, 0, kShown | Effect::kAmbient))) << "...unless it takes over";
    EXPECT_EQ(a.now, speed(900, 0, kShown | Effect::kAmbient));
    EXPECT_TRUE(a.update(speed(1, 0, Effect::kAmbient))) << "no particles, no icon";
    EXPECT_EQ(a.now, speed(900, 0, Effect::kAmbient));
    EXPECT_TRUE(a.update(speed(1, 0, Effect::kAmbient | Effect::kShowIcon)));
    EXPECT_EQ(a.now, speed(900, 0, Effect::kAmbient | Effect::kShowIcon));
}

// tickDownDuration and downgradeToHiddenEffect: all of the chain a tick less, and at its end what lay under it.
TEST(Effects, TicksDownToWhatLiesUnderIt) {
    Active a{speed(600, 0), {}};
    ASSERT_TRUE(a.update(speed(2, 2)));
    a.tick_down();
    EXPECT_EQ(a.now.duration, 1);
    EXPECT_EQ(a.hidden[0].duration, 599);
    EXPECT_FALSE(a.downgrade());
    a.tick_down();
    EXPECT_EQ(a.now.duration, 0);
    EXPECT_TRUE(a.downgrade());
    EXPECT_EQ(a.now, speed(598, 0));
    EXPECT_TRUE(a.hidden.empty());
    EXPECT_TRUE(a.now.remaining());

    // "duration = mapDuration(d -> d - 1)", of one that a tag gave the least int there is: Java's goes round.
    Active least{speed(600, 1), {speed(INT32_MIN, 0)}};
    least.tick_down();
    EXPECT_EQ(least.hidden[0].duration, INT32_MAX);

    Active forever{speed(Effect::kInfinite, 0), {}};
    forever.tick_down();
    EXPECT_EQ(forever.now.duration, Effect::kInfinite);
    // (What lies under it counts too, from any int a tag gave it: Java's wraps.)
    Active odd{speed(10, 0), {speed(std::numeric_limits<i32>::min(), 1)}};
    odd.tick_down();
    EXPECT_EQ(odd.now.duration, 9);
    EXPECT_EQ(odd.hidden[0].duration, std::numeric_limits<i32>::max());
    Active over{speed(0, 0), {}};
    over.tick_down();
    EXPECT_EQ(over.now.duration, 0) << "mapDuration leaves nought be";
    EXPECT_FALSE(over.now.remaining());
    EXPECT_FALSE(over.downgrade());
}

// What moves an entity is asked before the tick of its effects as a rule, and so as that will leave them; and as they are where
// they have had it (a player that uses something: Game::tick_player_body).
TEST(Effects, WhatMovesItIsAskedAheadOfTheirTickOrBehindIt) {
    const auto levitation = [](i32 duration, u8 amplifier) {
        return Effect{duration, static_cast<u8>(fx::kLevitation), amplifier, kShown};
    };
    const Active last{levitation(1, 2), {}}, over_another{levitation(1, 2), {levitation(50, 0)}};
    EXPECT_EQ(entity::moving_after_tick(std::span<const Active>(&last, 1)).levitation, 0);
    EXPECT_EQ(entity::moving_after_tick(std::span<const Active>(&last, 1), true).levitation, 3);
    EXPECT_EQ(entity::moving_after_tick(std::span<const Active>(&over_another, 1)).levitation, 1);
    EXPECT_EQ(entity::moving_after_tick(std::span<const Active>(&over_another, 1), true).levitation, 3);
}

// withScaledDuration: "Math.max(Mth.floor(duration * scale), 1)", of what has a duration to scale.
TEST(Effects, ScaledDuration) {
    EXPECT_EQ(speed(3600, 0).scaled(0.25f).duration, 900);
    EXPECT_EQ(speed(450, 0).scaled(0.125f).duration, 56);
    EXPECT_EQ(speed(1, 0).scaled(0.125f).duration, 1);
    EXPECT_EQ(speed(0, 0).scaled(0.125f).duration, 0);
    EXPECT_EQ(speed(Effect::kInfinite, 0).scaled(0.25f).duration, Effect::kInfinite);
    // The most ticks there are, as a float, are one more, and a stack's potion_duration_scale is any float: Mth.floor's cast
    // stops at an int's ends, and makes nought of what is no number.
    constexpr i32 kMost = std::numeric_limits<i32>::max();
    EXPECT_EQ(speed(kMost, 0).scaled(1.0f).duration, kMost);
    EXPECT_EQ(speed(100, 0).scaled(1e30f).duration, kMost);
    EXPECT_EQ(speed(100, 0).scaled(-1e30f).duration, 1);
    EXPECT_EQ(speed(100, 0).scaled(std::numeric_limits<float>::quiet_NaN()).duration, 1);
    EXPECT_TRUE(speed(20, 0).ends_within(20));
    EXPECT_FALSE(speed(21, 0).ends_within(20));
    EXPECT_FALSE(speed(Effect::kInfinite, 0).ends_within(1 << 30));
}

// The table: which effects a slot has, in the order they came; what they show.
TEST(Effects, BySlot) {
    entity::Effects e;
    EXPECT_FALSE(e.any(7));
    EXPECT_EQ(e.amplifier(7, fx::kSpeed), -1);
    e.put(7, speed(100, 3));
    e.put(7, {50, static_cast<u8>(fx::kGlowing), 0, 0});  // no particles
    e.put(7, {50, static_cast<u8>(fx::kRaidOmen), 0, kShown | Effect::kAmbient});
    EXPECT_TRUE(e.has(7, fx::kSpeed) && e.has(7, fx::kGlowing) && !e.has(7, fx::kPoison) && !e.has(8, fx::kSpeed));
    EXPECT_EQ(e.amplifier(7, fx::kSpeed), 3);
    ASSERT_EQ(e.list(7).size(), 3u);
    EXPECT_EQ(e.list(7)[1].now.effect, fx::kGlowing);

    // One particle a visible effect: the coloured one in the effect's colour, another as it is.
    EXPECT_TRUE(e.update_particles(7, false));
    ASSERT_EQ(e.particles(7).size(), 2u);
    EXPECT_EQ(e.particles(7)[0], (entity::EffectParticle{fx::kColouredParticle, 0xFF000000u | fx::kInfo[fx::kSpeed].colour}));
    EXPECT_EQ(e.particles(7)[1].type, fx::kInfo[fx::kRaidOmen].particle);
    EXPECT_TRUE(e.update_particles(7, false)) << "a coloured particle is told again whenever the effects are looked at";
    Active gone;
    EXPECT_TRUE(e.take(7, fx::kSpeed, gone));
    EXPECT_FALSE(e.take(7, fx::kSpeed, gone));
    EXPECT_EQ(gone.now, speed(100, 3));
    EXPECT_TRUE(e.update_particles(7, false));
    EXPECT_FALSE(e.update_particles(7, false)) << "...one that is itself wherever it is, is not";
    EXPECT_TRUE(e.update_particles(7, true)) << "a spectator shows none";
    EXPECT_TRUE(e.particles(7).empty());
    EXPECT_FALSE(e.update_particles(7, true));

    std::vector<Active> all;
    e.take_all(7, all);
    EXPECT_EQ(all.size(), 2u);
    EXPECT_FALSE(e.any(7));
    e.drop_if_empty(7);
    EXPECT_TRUE(e.list(7).empty());
    // An ambient effect's swirl is nearly not there.
    EXPECT_EQ(entity::particle_of(speed(1, 0, kShown | Effect::kAmbient)).argb >> 24, fx::kAmbientAlpha);
}
