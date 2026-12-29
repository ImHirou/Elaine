// SPDX-License-Identifier: GPL-3.0-or-later
// What a fishing hook has beside its row and its Shot (FishingHook, 26.3), and the two parts of its tick that are a matter of
// counting and of draws: what bites and when (catchingFish), and whether it floats in open water (calculateOpenWater). Both ask
// what they are handed for what they see, draw and tell, so that they run in a test without a game. The rest is
// server/entities/fishing.cpp's; how a hook flies and floats is phys::hook_*.
#pragma once

#include <algorithm>

#include "base/types.hpp"
#include "phys/mth.hpp"
#include "proto/entity_codec.hpp"
#include "world/block.hpp"
#include "worldgen/random.hpp"

namespace server {

struct FishingHook {
    enum class State : u8 { kFlying, kHookedInEntity, kBobbing };  // FishHookState
    State state = State::kFlying;                                  // currentState
    bool open_water = true;                                        // openWater: what it catches may be treasure
    bool in_item = false;                                          // "hookedIn instanceof ItemEntity"
    u32 part = ~0u;                                                // ...which part of a dragon that is, if it is one
    u64 hooked = 0;          // hookedIn, as an entity::Handle: whom it is in, or has just hit; 0: nobody
    i32 life = 0;            // how many ticks it has been on the ground in a row
    i32 out_of_water = 0;    // outOfWaterTime
    i32 nibble = 0;          // for so many ticks more something is on it
    i32 until_lured = 0;     // timeUntilLured: until something comes
    i32 until_hooked = 0;    // timeUntilHooked: ...and until that bites
    float fish_angle = 0;    // fishAngle: which way it comes from, in degrees
    i32 luck = 0, lure = 0;  // what the rod it was cast with gives it (lureSpeed: ticks)
    // synchronizedRandom: what its clients draw as well - by the tick, while something bites it in the water, and from there on
    // by what that left ("RandomSource.create(0)").
    worldgen::LegacyRandom together{0};
};

// FishingHook.OpenWaterType, of a block about it.
enum class OpenWater : u8 { kAbove, kInside, kInvalid };
OpenWater open_water_of(world::BlockState s);  // getOpenWaterTypeForBlock

// FishingHook.calculateOpenWater: of the four layers from one under the hook to two over it, five blocks by five, each is all
// water or all air - water below, air above, and at least the lowest is water. `at(dx, dy, dz)`: what is there.
template <class At>
bool in_open_water(At&& at) {
    OpenWater previous = OpenWater::kInvalid;
    for (i32 y = -1; y <= 2; ++y) {
        const OpenWater layer = at(-2, y, -2);
        if (layer == OpenWater::kInvalid) return false;
        for (i32 z = -2; z <= 2; ++z)
            for (i32 x = -2; x <= 2; ++x)
                if (at(x, y, z) != layer) return false;  // (getOpenWaterTypeForArea: of two kinds, INVALID)
        if (layer == OpenWater::kAbove && previous == OpenWater::kInvalid) return false;
        if (layer == OpenWater::kInside && previous == OpenWater::kAbove) return false;
        previous = layer;
    }
    return true;
}

// FishingHook.catchingFish, a tick of a hook that is in water, at `pos`. `level` has
//   next_float(), next_double(), next_int(bound)     the hook's RandomSource
//   rains(), sees_sky()                              Level.isRainingAt and canSeeSky of the block over the hook's
//   is_water(x, y, z)                                "getFluidState(BlockPos.containing(x, y, z)).is(Fluids.WATER)"
//   bubble / wake / splash(x, y, z, count, xd, yd, zd, speed)
//                                                    sendParticles of BUBBLE, FISHING and SPLASH
//   heard(pitch)                                     FISHING_BOBBER_SPLASH, a quarter as loud as can be
//   bites(bool)                                      DATA_BITING is set
template <class Level>
void catch_fish(FishingHook& h, const double pos[3], Level& level) {
    constexpr float kRadians = 0.017453292f;
    // Mth.nextInt(random, min, max), Mth.nextFloat(random, min, max)
    const auto between = [&](i32 lo, i32 hi) { return static_cast<i32>(level.next_int(static_cast<u32>(hi - lo + 1))) + lo; };
    const auto within = [&](float lo, float hi) { return level.next_float() * (hi - lo) + lo; };
    const double surface = static_cast<double>(static_cast<float>(proto::floor_int(pos[1])) + 1.0f);
    i32 speed = 1;
    if (level.next_float() < 0.25f && level.rains()) ++speed;
    if (level.next_float() < 0.5f && !level.sees_sky()) --speed;
    if (h.nibble > 0) {
        if (--h.nibble <= 0) {
            h.until_lured = 0, h.until_hooked = 0;
            level.bites(false);
        }
        return;
    }
    if (h.until_hooked > 0) {
        h.until_hooked -= speed;
        if (h.until_hooked > 0) {
            // What comes leaves a wake: towards the hook, a tenth of a block for each tick that is left, from a way that wanders.
            const double drawn = level.next_double();
            h.fish_angle = h.fish_angle + static_cast<float>(0.0 + 9.188 * (drawn - level.next_double()));
            const double angle = static_cast<double>(h.fish_angle * kRadians);
            const float sin = phys::mth_sin(angle), cos = phys::mth_cos(angle);
            const double x = pos[0] + static_cast<double>(sin * static_cast<float>(h.until_hooked) * 0.1f);
            const double z = pos[2] + static_cast<double>(cos * static_cast<float>(h.until_hooked) * 0.1f);
            if (!level.is_water(x, surface - 1.0, z)) return;
            if (level.next_float() < 0.15f)
                level.bubble(x, surface - 0.10000000149011612, z, 1, static_cast<double>(sin), 0.1, static_cast<double>(cos),
                             0.0);
            const float px = sin * 0.04f, pz = cos * 0.04f;
            level.wake(x, surface, z, 0, static_cast<double>(pz), 0.01, static_cast<double>(-px), 1.0);
            level.wake(x, surface, z, 0, static_cast<double>(-pz), 0.01, static_cast<double>(px), 1.0);
            return;
        }
        // It bites: for one to two seconds.
        const float up = level.next_float();
        level.heard(1.0f + (up - level.next_float()) * 0.4f);
        constexpr float kWidth = 0.25f;  // getBbWidth()
        constexpr i32 kCount = static_cast<i32>(1.0f + kWidth * 20.0f);
        constexpr double kWide = static_cast<double>(kWidth);
        level.bubble(pos[0], pos[1] + 0.5, pos[2], kCount, kWide, 0.0, kWide, 0.20000000298023224);
        level.wake(pos[0], pos[1] + 0.5, pos[2], kCount, kWide, 0.0, kWide, 0.20000000298023224);
        h.nibble = between(20, 40);
        level.bites(true);
        return;
    }
    if (h.until_lured > 0) {
        h.until_lured -= speed;
        // The nearer that is, the more often something splashes, two and a half to six blocks off.
        float chance = 0.15f;
        if (h.until_lured < 20)
            chance = chance + static_cast<float>(20 - h.until_lured) * 0.05f;
        else if (h.until_lured < 40)
            chance = chance + static_cast<float>(40 - h.until_lured) * 0.02f;
        else if (h.until_lured < 60)
            chance = chance + static_cast<float>(60 - h.until_lured) * 0.01f;
        if (level.next_float() < chance) {
            const double angle = static_cast<double>(within(0.0f, 360.0f) * kRadians);
            const float dist = within(25.0f, 60.0f);
            const double x = pos[0] + static_cast<double>(phys::mth_sin(angle) * dist) * 0.1;
            const double z = pos[2] + static_cast<double>(phys::mth_cos(angle) * dist) * 0.1;
            if (level.is_water(x, surface - 1.0, z))
                level.splash(x, surface, z, 2 + static_cast<i32>(level.next_int(2)), 0.10000000149011612, 0.0,
                             0.10000000149011612, 0.0);
        }
        if (h.until_lured <= 0) {
            h.fish_angle = within(0.0f, 360.0f);
            h.until_hooked = between(20, 80);
        }
        return;
    }
    // Nothing is on its way: it is drawn when something will be - and with a lure that may be no time at all, and is drawn again
    // in the next tick. (By a command a rod may have so much of it that nothing ever comes: from the sixth level on.)
    h.until_lured = between(100, 600) - h.lure;
}

}  // namespace server
