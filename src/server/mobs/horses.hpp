// SPDX-License-Identifier: GPL-3.0-or-later
// A horse and its kin - horse, donkey, mule, skeleton horse, zombie horse, llama, trader llama (AbstractHorse) -: what they are
// born with, as pure functions of their draws, and what a tag says of one that is nobody else's to read
// (addAdditionalSaveData). What it shows is in its Cold (its flags, its coat, its chest), what its class keeps beside its goals
// behind its mind (HorseOwn, server/mobs/goals.hpp), what it carries its Hold. server/mobs/mob_horse.cpp;
// docs/conventions/riding.md.
#pragma once

#include <algorithm>
#include <cmath>

#include "base/types.hpp"
#include "server/entities/vehicles.hpp"

namespace server {

namespace horses {

// AbstractHorse.generateMaxHealth, generateSpeed, generateJumpStrength: health of two dice, the other two of three draws each,
// so that most of them are middling. `next_int(bound)`, `next_double()`: RandomSource's.
template <class NextInt>
float generate_max_health(NextInt&& next_int) {
    const float eight = static_cast<float>(next_int(8)), nine = static_cast<float>(next_int(9));
    return 15.0f + eight + nine;
}
template <class NextDouble>
double generate_speed(NextDouble&& next_double) {
    double v = 0.44999998807907104;
    for (int i = 0; i < 3; ++i) v = v + next_double() * 0.3;
    return v * 0.25;
}
template <class NextDouble>
double generate_jump_strength(NextDouble&& next_double) {
    double v = 0.4000000059604645;
    for (int i = 0; i < 3; ++i) v = v + next_double() * 0.2;
    return v;
}
// ZombieHorse.generateZombieHorseJumpStrength, generateZombieHorseSpeed.
template <class NextDouble>
double generate_zombie_jump_strength(NextDouble&& next_double) {
    double v = 0.5;
    for (int i = 0; i < 3; ++i) v = v + next_double() * 0.06666666666666667;
    return v;
}
template <class NextDouble>
double generate_zombie_speed(NextDouble&& next_double) {
    double v = 9.0;
    for (int i = 0; i < 3; ++i) v = v + next_double() * 1.0;
    return v / 42.15999984741211;
}
// MIN_HEALTH .. MAX_MOVEMENT_SPEED: what the three give of the least and of the most every draw can be (a double "1.0"), as
// floats
// - what a foal is held to (setOffspringAttributes: "(double) MIN_HEALTH").
struct Range {
    double min, max;
};
inline Range health_range() {
    return {static_cast<double>(generate_max_health([](i32) { return 0; })),
            static_cast<double>(generate_max_health([](i32 bound) { return bound - 1; }))};
}
inline Range jump_range() {
    return {static_cast<double>(static_cast<float>(generate_jump_strength([] { return 0.0; }))),
            static_cast<double>(static_cast<float>(generate_jump_strength([] { return 1.0; })))};
}
inline Range speed_range() {
    return {static_cast<double>(static_cast<float>(generate_speed([] { return 0.0; }))),
            static_cast<double>(static_cast<float>(generate_speed([] { return 1.0; })))};
}

// AbstractHorse.createOffspringAttribute(parentAValue, parentBValue, attributeRangeMin, attributeRangeMax, random): about the
// middle of the two, as far from it as they are apart and three tenths of the range more - and what would be out of the
// range is as far inside it.
template <class NextDouble>
double offspring_attribute(double a, double b, Range range, NextDouble&& next_double) {
    a = std::min(std::max(a, range.min), range.max);  // (Math.clamp: "Math.min(Math.max(value, min), max)")
    b = std::min(std::max(b, range.min), range.max);
    const double margin = 0.15 * (range.max - range.min);
    const double wide = std::fabs(a - b) + margin * 2.0;
    const double average = (a + b) / 2.0;
    double drawn = next_double();
    drawn = drawn + next_double();
    drawn = drawn + next_double();
    const double quality = drawn / 3.0 - 0.5;
    const double value = average + wide * quality;
    if (value > range.max) return range.max - (value - range.max);
    if (value < range.min) return range.min + (range.min - value);
    return value;
}

// AbstractHorse.tick, how far up on its hind legs one is (standAnim): two fifths of the rest of the way a tick, and down again.
inline float next_stand_anim(float anim, bool stands) {
    if (stands) {
        anim = anim + ((1.0f - anim) * 0.4f + 0.05f);
        return anim > 1.0f ? 1.0f : anim;
    }
    anim = anim + ((0.8f * anim * anim * anim - anim) * 0.6f - 0.05f);
    return anim < 0.0f ? 0.0f : anim;
}

// Horse.setVariantAndMarkings: "variant.getId() & 255 | markings.getId() << 8 & 65280"
constexpr i32 coat_of(i32 variant, i32 markings) { return (variant & 255) | ((markings << 8) & 65280); }
// Horse.getVariant, getMarkings: "Variant.byId(getTypeVariant() & 255)", "Markings.byId((getTypeVariant() & 65280) >> 8)" -
// ids that are none of the seven, or of the five, go round (ByIdMap.OutOfBoundsStrategy.WRAP).
inline constexpr i32 kVariants = 7, kMarkings = 5;
constexpr i32 variant_of(i32 coat) { return (coat & 255) % kVariants; }
constexpr i32 markings_of(i32 coat) { return ((coat & 65280) >> 8) % kMarkings; }

// Llama.Variant: creamy, white, brown, gray - and an id that is none of them is the nearest that is (CLAMP).
inline constexpr i32 kLlamaVariants = 4;
constexpr i32 llama_variant_of(i32 id) { return std::min(std::max(id, 0), kLlamaVariants - 1); }
// Llama.setStrength: "Math.max(1, Math.min(5, strength))" - how many columns of three its chest has.
constexpr i32 strength_of(i32 v) { return std::max(1, std::min(5, v)); }
// Llama.setRandomStrength: three at the most, but for one in twenty-five.
template <class NextInt, class NextFloat>
i32 random_strength(NextInt&& next_int, NextFloat&& next_float) {
    const i32 most = next_float() < 0.04f ? 5 : 3;
    return strength_of(1 + next_int(most));
}
// Llama.getBreedOffspring: as much as the stronger of the two at the most - and one more, of three in a hundred.
template <class NextInt, class NextFloat>
i32 offspring_strength(i32 a, i32 b, NextInt&& next_int, NextFloat&& next_float) {
    i32 v = next_int(std::max(a, b)) + 1;
    if (next_float() < 0.03f) v += 1;
    return strength_of(v);
}

inline constexpr i32 kTrapTicks = 18000;         // SkeletonHorse.TRAP_MAX_LIFE: a quarter of an hour
inline constexpr i32 kTraderLlamaStays = 47999;  // TraderLlama.DEFAULT_DESPAWN_DELAY

}  // namespace horses

struct HorseTag {
    HoldTag hold;  // `Items`, of one that has a chest
    Uuid owner{};  // `Owner`
    bool has_owner = false;
    bool unread = false;  // ...and a stack among them is one this server does not read
    bool trap = false;    // SkeletonHorse: `SkeletonTrap`, `SkeletonTrapTime`
    i32 trap_time = 0;
    i32 despawn_delay = horses::kTraderLlamaStays;  // TraderLlama: `DespawnDelay`
};

}  // namespace server
