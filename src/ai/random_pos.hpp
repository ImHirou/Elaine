// SPDX-License-Identifier: GPL-3.0-or-later
// A place to go: net.minecraft.world.entity.ai.util of 26.3 - RandomPos, DefaultRandomPos, LandRandomPos, what flies
// asks (AirAndWaterRandomPos, AirRandomPos, HoverRandomPos), GoalUtils - as pure functions with their draws handed in. Ten tries,
// and of the places that will do the one its mob likes best (PathfinderMob.getWalkTargetValue: an animal's is grass, else the
// light).
//
// A draw is made in the form vanilla makes it and as often: every try draws three (x, y, z), whatever
// becomes of the place.
#pragma once

#include "ai/mind.hpp"
#include "ai/random.hpp"

namespace ai {

// What a place is asked with: the blocks, the mob, its generator, and what a place is worth to it.
struct PosAsk {
    const world::Dimension& blocks;
    const Self& self;
    const Nav& nav;
    Random random;
    float (*value)(void* ctx, proto::BlockPos pos);  // PathfinderMob.getWalkTargetValue(pos)
    void* ctx;
};

// DefaultRandomPos.getPos(mob, horizontalDist, verticalDist): a place within that reach that is in the world,
// has a floor to stand on (PathNavigation.isStableDestination) and costs the mob nothing to be in. `out`: the
// middle of the bottom of the block. False: none of ten will do.
bool default_random_pos(const PosAsk& ask, i32 horizontal, i32 vertical, double out[3]);
// DefaultRandomPos.getPosAway(mob, horizontalDist, verticalDist, avoidPos): likewise, of places that lie away from
// `from` - within a quarter turn of the way from it to the mob.
bool default_random_pos_away(const PosAsk& ask, i32 horizontal, i32 vertical, const double from[3], double out[3]);
// DefaultRandomPos.getPosTowards(mob, horizontalDist, verticalDist, towardsPos, maxXzRadiansFromDir): likewise, of
// places that lie towards `towards` - within `radians` of the way from the mob to it.
bool default_random_pos_towards(const PosAsk& ask, i32 horizontal, i32 vertical, const double towards[3], double radians,
                                double out[3]);
// BehaviorUtils.getRandomSwimmablePos(body, horizontalDist, verticalDist): DefaultRandomPos.getPos - and ten times more at the
// most, for as long as it finds a place and what is there is nothing to swim in.
bool random_swimmable_pos(const PosAsk& ask, i32 horizontal, i32 vertical, double out[3]);
// LandRandomPos.getPos(mob, horizontalDist, verticalDist): likewise, but a place inside solid blocks is the
// first cell over them, and none in water.
bool land_random_pos(const PosAsk& ask, i32 horizontal, i32 vertical, double out[3]);
// LandRandomPos.getPosAway(mob, horizontalDist, verticalDist, avoidPos): likewise, of places that lie away from `from` -
// within a quarter turn of the way from it to the mob, or, of a mob that stands right in it, of a way that is drawn.
bool land_random_pos_away(const PosAsk& ask, i32 horizontal, i32 vertical, const double from[3], double out[3]);
// LandRandomPos.getPosAway(mob, minHorizontalDist, maxHorizontalDist, verticalDist, avoidPos): ...and no nearer to the mob than
// `least`. (Of a `most` below nought there is none, which costs its draws all the same.)
bool land_random_pos_away(const PosAsk& ask, double least, double most, i32 vertical, const double from[3], double out[3]);

// LandRandomPos.getPosTowards(mob, horizontalDist, verticalDist, towardsPos): likewise, of places that lie towards `towards` -
// within a quarter turn of the way from the mob to it.
bool land_random_pos_towards(const PosAsk& ask, i32 horizontal, i32 vertical, const double towards[3], double out[3]);

// ---- of what flies. The way (dir_x, dir_z) is a direction, not a place, and `radians` how far from it a place may lie.

// AirAndWaterRandomPos.getPos(mob, horizontalDist, verticalDist, flyingHeight, xDir, zDir, maxXzRadiansDifference): a place in
// the air or in water, `flying_height` higher than drawn - out of what is solid it is the first cell over it - that costs the mob
// nothing to be in. (Whether there is anything to stand on is not asked.)
bool air_and_water_random_pos(const PosAsk& ask, i32 horizontal, i32 vertical, i32 flying_height, double dir_x, double dir_z,
                              double radians, double out[3]);
// AirRandomPos.getPosTowards(mob, horizontalDist, verticalDist, flyingHeight, towardsPos, maxXzRadiansFromDir): likewise, of
// places that lie towards `towards`, and none in water.
bool air_random_pos_towards(const PosAsk& ask, i32 horizontal, i32 vertical, i32 flying_height, const double towards[3],
                            double radians, double out[3]);
// HoverRandomPos.getPos(mob, horizontalDist, verticalDist, xDir, zDir, maxXzRadiansDifference, hoverMaxHeight, hoverMinHeight):
// over a place that is one to stop at (of a FlyingPathNavigation: the block there is one to stand on), by so many blocks over
// what is solid - as many as are drawn between the two, or as there is room for.
bool hover_random_pos(const PosAsk& ask, i32 horizontal, i32 vertical, double dir_x, double dir_z, float radians, i32 hover_max,
                      i32 hover_min, double out[3]);

}  // namespace ai
