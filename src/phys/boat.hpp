// SPDX-License-Identifier: GPL-3.0-or-later
// How a boat that nobody rows moves - a raft too, with a chest or without: AbstractBoat's own part of a tick (26.4).
//
//   AbstractBoat.getStatus, isUnderwater, checkInWater, getGroundFriction   ->  boat_status()
//   AbstractBoat.floatBoat, getWaterLevelAbove                              ->  boat_float()
//
// The rest of it is what anything does (phys/physics.hpp: the base tick, the move, the blocks' effects), and boat_tick() is all
// of that in vanilla's order, of one with nobody in it or near it: what the recordings of a vanilla server are replayed by
// (tests/unit/boat_test.cpp). The game puts its own between the parts (Game::tick_boat, server/entities/boats.cpp). Pure, like
// the rest of src/phys: the expressions are vanilla's as they stand, floats where it has floats.
#pragma once

#include "phys/physics.hpp"

namespace phys {

// AbstractBoat.Status; kNone: null, of one that has had no tick.
enum class BoatStatus : u8 { kNone, kInWater, kUnderWater, kUnderFlowingWater, kOnLand, kInAir };

// What AbstractBoat keeps of how it moves, from tick to tick.
struct BoatWay {
    BoatStatus status = BoatStatus::kNone, before = BoatStatus::kNone;  // status, oldStatus
    float land_friction = 0;                                            // landFriction: of what it lies on
    double water_level = 0;                                             // waterLevel: how high the water stands that it is in
    double last_yd = 0;  // lastYd: how fast it went up or down when its last move was over (checkFallDamage writes it)

    bool under_water() const {  // isUnderWater
        return status == BoatStatus::kUnderWater || status == BoatStatus::kUnderFlowingWater;
    }
};

// getStatus: what it is in, or on, where it is - and with it how high the water stands, or how smooth the ground is.
BoatStatus boat_status(const World& w, const double pos[3], BoatWay& way);
// getGroundFriction: the mean of the friction of the blocks it lies on; no number where it lies on none. (A lily pad is none.)
float boat_ground_friction(const World& w, const double pos[3]);
// getWaterLevelAbove: how high the water stands that its top is in, looked for as far up as its last fall took it.
float boat_water_above(const World& w, const double pos[3], double last_yd);
// floatBoat: what water, ground and air make of its velocity - and one that came out of the air into water is put on top of it.
void boat_float(World& w, Motion& m, Body& b, BoatWay& way);
// "floatBoat(); move(MoverType.SELF, getDeltaMovement())", of one that is the server's to move.
void boat_move(World& w, Motion& m, Body& b, BoatWay& way);
// "applyEffectsFromBlocks()", of a boat - `old_pos`: where its tick began. Of one that is `rowed` nobody here counts how far it
// falls ("isLocalInstanceAuthoritative()"); else that ends on the ground and hurts nobody (Kind::boat), and "lastYd =
// getDeltaMovement().y" is what the move and the blocks have left of its velocity: AbstractBoat.checkFallDamage. `sits`: "if
// (isPassenger()) return" behind that - no ground ends its fall.
void boat_effects(World& w, Motion& m, Body& b, BoatWay& way, const double old_pos[3], bool rowed, bool sits);
// ...and the second look, straight from there to here, which counts no fall: "applyEffectsFromBlocks(List.of(new
// Movement(oldPosition(), position())), false)".
void boat_effects_again(World& w, Motion& m, Body& b, const double old_pos[3]);

// AbstractBoat.tick with nobody about: getStatus, Entity.baseTick, floatBoat, the move, and what the blocks do to it, twice.
Fate boat_tick(World& w, Motion& m, Body& b, BoatWay& way);

// ...and what of it is no way it goes. The turn of a rider's head and body: calculatePassengerBodyYRot's `body` is given.
// clampRotation, of a rider that is no mob: how far it may look from where the boat does - 105 degrees to either side.
float boat_clamp_rider(float rider_yaw, float body_yaw);
// Mob.clampHeadRotationToBody: its head, no further from its body than `limit` (getMaxHeadYRot).
float clamp_head_to_body(float head_yaw, float body_yaw, float limit);
// A stroke of a paddle that is held for so long (paddlePositions, before this tick is added to it): is it heard in this tick?
bool paddle_is_heard(float position);
inline constexpr float kPaddleSpeed = 0.3926991f;  // PADDLE_SPEED

}  // namespace phys
