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
    a = std::min(std::max(a, range.min), range.max);  // (Mth.clamp: "Math.min(Math.max(value, min), max)")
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

}  // namespace horses

struct HorseTag {
    HoldTag hold;
    Uuid owner{};  // `Owner`
    bool has_owner = false;
};

}  // namespace server
