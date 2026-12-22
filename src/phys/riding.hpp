// SPDX-License-Identifier: GPL-3.0-or-later
// Where who rides sits, and which way who gets off goes: the arithmetic of EntityAttachments, Entity.
// getCollisionHorizontalEscapeVector and DismountHelper (26.3), in vanilla's own expressions. Pure: the points are the
// generator's (gen_riding.py), what is about is the game's to ask (server/riding.cpp). docs/conventions/riding.md.
#pragma once

#include "base/types.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_RIDING_HPP

namespace phys {

namespace gr = proto::gen::riding;

// Vec3.yRot(-yRot * (pi / 180)): a point as it stands on something that is turned so.
void turned(const double point[3], float yaw, double out[3]);

// EntityAttachments.getClamped(PASSENGER, index, yRot), of dimensions that are scaled by `scale` (LivingEntity.getScale): from
// the vehicle's place.
void passenger_point(const gr::Seats& seats, i32 index, float scale, float yaw, double out[3]);
// EntityAttachments.getAverage(PASSENGER): the middle of them all, as it is not turned.
void mean_point(const gr::Seats& seats, double out[3]);
// ...and get(VEHICLE, 0, yRot) of who sits: what is taken off that.
void vehicle_point(const gr::Seats& seats, float scale, float yaw, double out[3]);

// Camel.getPassengerAttachmentPoint: `index` its place, `on` how many sit there, `animal`: who sits is one. `height`: of the
// camel in its pose, `sits`: it lies, or is on its way down; `pose_time`: how many ticks ago that began (it is a way of
// forty or fifty-two), `scale`: getScale() * getAgeScale().
struct CamelBack {
    i32 index = 0;
    u32 on = 1;
    bool animal = false, baby = false, sits = false, in_transition = false;
    float height = 0, scale = 1;
    i64 pose_time = 0;
};
void camel_point(const CamelBack& back, float yaw, double out[3]);

// Entity.getCollisionHorizontalEscapeVector: how far beside something `collider` wide something `colliding` wide stands clear
// of it, that way.
void escape_vector(double collider, double colliding, float direction_degrees, double out[3]);

// DismountHelper.offsetsForDirection: the eight blocks about it, in the order they are tried in - to its right first. `forward`:
// a horizontal Direction.
void dismount_offsets(u32 forward, i32 out[8][2]);

}  // namespace phys
