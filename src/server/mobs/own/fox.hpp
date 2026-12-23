// SPDX-License-Identifier: GPL-3.0-or-later
// What a fox keeps behind its mind (docs/conventions/mob-ai.md, "A class's hooks"), and what of its rules asks no game: the code
// that uses it is server/mobs/mob_fox.cpp. What it shows - its flags, its colour, whom it trusts - is the entity's
// (Store::shown).
#pragma once

#include <cmath>

#include "server/mobs/goals.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace server {

struct FoxOwn {
    i32 since_eaten;  // ticksSinceEaten
    i32 sleep_in;    // SleepGoal.countdown: the looks until it may lie down - drawn as the goal is made, and each time it is done
    i32 shelter_in;  // SeekShelterGoal.interval: the looks until it asks again whether it stands in the sun
    float crouch;    // crouchAmount: how low it is, a fifth a tick, up to five
    u8 hunts;        // which goals setTargetGoals has added (fox::Hunts): the first time it was asked
};
MOBS_OWN(Fox, FoxOwn)

namespace fox {

// DATA_FLAGS_ID (FLAG_*)
enum Flag : u32 {
    kSits = 1,
    kCrouches = 4,
    kInterested = 8,
    kPounces = 16,
    kSleeps = 32,
    kFaceplanted = 64,
    kDefends = 128,
};
// Fox.clearStates: all of them but one.
constexpr u32 kStates = kInterested | kCrouches | kSits | kSleeps | kDefends | kFaceplanted;

// Fox.Variant, by its id; and FoxOwn::hunts, of one that hunts as a fox of that colour does (the colour of a row's `f[0]`).
enum Variant : u32 { kRed, kSnow };
enum Hunts : u8 { kNothing, kAsRed, kAsSnow };

constexpr float kLowest = 5.0f;    // MAX_CROUCH_AMOUNT: it is fully crouched
constexpr i32 kEatsAfter = 600;    // MIN_TICKS_BEFORE_EAT
constexpr i32 kChewsAfter = 560;   // "ticksSinceEaten > 560"
constexpr i32 kNapWait = 140 / 2;  // SleepGoal.WAIT_TIME_BEFORE_SLEEP: reducedTickDelay(140)

// Fox.populateDefaultEquipmentSlots: what it comes with in its mouth, one in five - an item, or 0. `r`: next_float(),
// next_bool().
template <class R>
u32 mouthful(R&& r) {
    namespace it = proto::gen::item;
    if (r.next_float() >= 0.2f) return 0;
    const float odds = r.next_float();
    if (odds < 0.05f) return it::kEmerald;
    if (odds < 0.2f) return it::kEgg;
    if (odds < 0.4f) return r.next_bool() ? it::kRabbitFoot : it::kRabbitHide;
    if (odds < 0.6f) return it::kWheat;
    return odds < 0.8f ? it::kLeather : it::kFeather;
}

// Fox.isPathClear: along the way to whom it would pounce on - (xd, zd) from it - at each of six places, the first of which is
// where it stands, the three blocks over its feet are none that stop it. `open(x, up, z)`: so far from where it is. (Straight
// along an axis the slope is nought, or no number; what is no number is a place all the same: Mth.floor's.)
template <class Open>
bool path_clear(double xd, double zd, Open&& open) {
    const double slope = zd / xd;
    for (i32 i = 0; i < 6; ++i) {
        const double part = static_cast<double>(static_cast<float>(i) / 6.0f);
        const double z = slope == 0.0 ? 0.0 : zd * part;
        const double x = slope == 0.0 ? xd * part : z / slope;
        for (i32 up = 1; up < 4; ++up)
            if (!open(x, up, z)) return false;
    }
    return true;
}

// FoxPounceGoal.tick: how it is pitched in the air, by the way it goes - steeper than that while it goes up and would jump.
// False: it hardly moves, and stays as it was.
inline bool pounce_pitch(const double vel[3], bool jumping, float& pitch) {
    const double ahead = std::sqrt(vel[0] * vel[0] + vel[2] * vel[2]);
    const double up = vel[1] * static_cast<double>(jumping && vel[1] > 0.0 ? 6.5f : 1.0f);
    const double length = std::sqrt(ahead * ahead + up * up);
    if (!(length > 9.999999747378752E-6)) return false;
    const double sign = -up > 0.0 ? 1.0 : -up < 0.0 ? -1.0 : -up;  // Math.signum
    pitch = static_cast<float>(sign * std::acos(ahead / length) * 57.2957763671875);
    return true;
}

}  // namespace fox

}  // namespace server
