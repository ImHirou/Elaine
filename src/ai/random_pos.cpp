// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/random_pos.hpp"

#include <cmath>
#include <limits>

#include "ai/navigation.hpp"
#include "phys/mth.hpp"
#include "world/block.hpp"

namespace ai {

namespace {

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }

// RandomPos.generateRandomPosTowardDirection: "if (mob.hasHome() && xzDist > 1.0)" the way that was drawn is bent towards the
// home, by half of `most` at the most and two draws; then
// "BlockPos.containing(xt + mob.getX(), direction.getY() + mob.getY(), zt + mob.getZ())".
ALWAYS_INLINE proto::BlockPos toward_direction(const PosAsk& ask, double most, i32 dx, i32 dy, i32 dz) {
    double xt = static_cast<double>(dx), zt = static_cast<double>(dz);
    if (UNLIKELY(ask.self.home_radius != -1) && most > 1.0) {
        const double x = ask.random.next_double(ask.random.rng) * most / 2.0;
        xt = ask.self.x > static_cast<double>(ask.self.home_position[0]) ? xt - x : xt + x;
        const double z = ask.random.next_double(ask.random.rng) * most / 2.0;
        zt = ask.self.z > static_cast<double>(ask.self.home_position[2]) ? zt - z : zt + z;
    }
    return {floor_i(xt + ask.self.x), floor_i(static_cast<double>(dy) + ask.self.y), floor_i(zt + ask.self.z)};
}
// RandomPos.generateRandomDirection, then that.
proto::BlockPos random_place(const PosAsk& ask, i32 horizontal, i32 vertical) {
    const u32 h = static_cast<u32>(2 * horizontal + 1), v = static_cast<u32>(2 * vertical + 1);
    const i32 xt = static_cast<i32>(ask.random.int_below(h)) - horizontal;
    const i32 yt = static_cast<i32>(ask.random.int_below(v)) - vertical;
    const i32 zt = static_cast<i32>(ask.random.int_below(h)) - horizontal;
    return toward_direction(ask, static_cast<double>(horizontal), xt, yt, zt);
}
// GoalUtils.isOutsideLimits: Level.isOutsideBuildHeight.
ALWAYS_INLINE bool outside_limits(const world::Dimension& blocks, i32 y) {
    return y < blocks.min_y() || y >= blocks.min_y() + static_cast<i32>(blocks.sections()) * 16;
}
// GoalUtils.hasMalus: "mob.getPathfindingMalus(WalkNodeEvaluator.getPathTypeStatic(mob, pos)) != 0"
ALWAYS_INLINE bool has_malus(const PosAsk& ask, proto::BlockPos p) {
    const PathType type = cell_type(ask.blocks, p.x, p.y, p.z);
    if (UNLIKELY(ask.nav.water_free) && type == path::kWater) return false;
    return ask.self.malus[type] != 0.0f;
}

// "!GoalUtils.isNotStable(mob.getNavigation(), pos)"
ALWAYS_INLINE bool stable(const PosAsk& ask, proto::BlockPos p) {
    return nav_stable_destination(ask.nav, ask.blocks, p, ask.self.y);
}

// RandomPos.generateRandomPos: ten tries, the best of what they give - the first of two as good.
template <class Try>
bool best_of_ten(const PosAsk& ask, double out[3], Try&& attempt) {
    double best = -std::numeric_limits<double>::infinity();
    bool found = false;
    proto::BlockPos at{};
    for (u32 i = 0; i < 10; ++i) {
        proto::BlockPos p;
        if (!attempt(p)) continue;
        const double value = static_cast<double>(ask.value(ask.ctx, p));
        if (value > best) best = value, at = p, found = true;
    }
    if (!found) return false;
    out[0] = static_cast<double>(at.x) + 0.5, out[1] = static_cast<double>(at.y), out[2] = static_cast<double>(at.z) + 0.5;
    return true;
}

}  // namespace

bool default_random_pos(const PosAsk& ask, i32 horizontal, i32 vertical, double out[3]) {
    const bool restrict = ask.self.restricted(static_cast<double>(horizontal));
    return best_of_ten(ask, out, [&](proto::BlockPos& p) {
        p = random_place(ask, horizontal, vertical);
        return !outside_limits(ask.blocks, p.y) && !(restrict && !ask.self.within_home(p)) && stable(ask, p) &&
               !has_malus(ask, p);
    });
}

namespace {

// One place about a direction (dir_x, dir_z), as it is drawn: RandomPos.generateRandomDirectionWithinRadians(random,
// minHorizontalDist, maxHorizontalDist, verticalDist, 0, dir.x, dir.z, radians) - an angle about the direction, a distance drawn
// so that places are spread evenly, and none that falls outside the square (no draw of a height for it: false) - and
// "BlockPos.containing(xt, yt, zt)", then RandomPos.generateRandomPosTowardDirection.
// `flying_height` is how much higher than drawn.
ALWAYS_INLINE bool place_in_direction(const PosAsk& ask, double least, double most, i32 vertical, double dir_x, double dir_z,
                                      double radians, proto::BlockPos& p, i32 flying_height = 0) {
    const double center = phys::mth_atan2(dir_z, dir_x) - 1.5707963705062866;
    const double angle = center + static_cast<double>(2.0f * ask.random.next_float(ask.random.rng) - 1.0f) * radians;
    const double dist = (least + std::sqrt(ask.random.next_double(ask.random.rng)) * (most - least)) * 1.4142135381698608;
    const double xt = -dist * std::sin(angle), zt = dist * std::cos(angle);  // Math.sin, Math.cos: HotSpot's own
    if (std::fabs(xt) > most || std::fabs(zt) > most) return false;
    const i32 yt = static_cast<i32>(ask.random.int_below(static_cast<u32>(2 * vertical + 1))) - vertical + flying_height;
    p = toward_direction(ask, most, floor_i(xt), yt, floor_i(zt));
    return true;
}
ALWAYS_INLINE bool place_in_direction(const PosAsk& ask, i32 horizontal, i32 vertical, double dir_x, double dir_z, double radians,
                                      proto::BlockPos& p, i32 flying_height = 0) {
    return place_in_direction(ask, 0.0, static_cast<double>(horizontal), vertical, dir_x, dir_z, radians, p, flying_height);
}
// A place within a quarter turn - or `radians` - of a direction: DefaultRandomPos.getPosAway's and getPosTowards'
// lambda, ten times.
bool random_pos_in_direction(const PosAsk& ask, i32 horizontal, i32 vertical, double dir_x, double dir_z, double radians,
                             double out[3]) {
    const bool restrict = ask.self.restricted(static_cast<double>(horizontal));
    return best_of_ten(ask, out, [&](proto::BlockPos& p) {
        return place_in_direction(ask, horizontal, vertical, dir_x, dir_z, radians, p) && !outside_limits(ask.blocks, p.y) &&
               !(restrict && !ask.self.within_home(p)) && stable(ask, p) && !has_malus(ask, p);
    });
}
ALWAYS_INLINE i32 max_y(const world::Dimension& blocks) { return blocks.min_y() + static_cast<i32>(blocks.sections()) * 16 - 1; }
ALWAYS_INLINE bool solid_at(const PosAsk& ask, proto::BlockPos p) { return world::is_solid(ask.blocks.block(p.x, p.y, p.z)); }
// RandomPos.moveUpOutOfSolid(pos, level.getMaxY(), GoalUtils::isSolid)
void move_up_out_of_solid(const PosAsk& ask, proto::BlockPos& p) {
    if (!solid_at(ask, p)) return;
    const i32 top = max_y(ask.blocks);
    do {
        ++p.y;
    } while (p.y <= top && solid_at(ask, p));
}
// RandomPos.moveUpToAboveSolid(pos, aboveSolidAmount, level.getMaxY(), GoalUtils::isSolid): out of what is solid, and `amount`
// cells on, or as far as the next solid one lets it; a place that is not in anything solid stays where it is.
void move_up_to_above_solid(const PosAsk& ask, i32 amount, proto::BlockPos& p) {
    if (!solid_at(ask, p)) return;
    move_up_out_of_solid(ask, p);
    const i32 top = max_y(ask.blocks), first_free = p.y;
    while (p.y <= top && p.y - first_free < amount) {
        ++p.y;
        if (solid_at(ask, p)) {
            --p.y;
            break;
        }
    }
}
// LandRandomPos.generateRandomPosTowardDirection's refusals of a place that was drawn: outside the world, too far from its
// home, none to stop at.
ALWAYS_INLINE bool refused(const PosAsk& ask, bool restrict, proto::BlockPos p) {
    return outside_limits(ask.blocks, p.y) || (restrict && !ask.self.within_home(p)) || !stable(ask, p);
}
ALWAYS_INLINE bool in_water(const PosAsk& ask, proto::BlockPos p) {  // GoalUtils.isWater
    return world::holds_water(ask.blocks.block(p.x, p.y, p.z));
}
// LandRandomPos' two steps behind a place that was drawn: those, then movePosUpOutOfSolid - and none in water, nor where the
// mob would rather not be.
bool on_land(const PosAsk& ask, bool restrict, proto::BlockPos& p) {
    if (refused(ask, restrict, p)) return false;
    move_up_out_of_solid(ask, p);
    return !in_water(ask, p) && !has_malus(ask, p);
}
// AirAndWaterRandomPos.generateRandomPos
bool in_the_air(const PosAsk& ask, i32 horizontal, i32 vertical, i32 flying_height, double dir_x, double dir_z, double radians,
                bool restrict, proto::BlockPos& p) {
    if (!place_in_direction(ask, horizontal, vertical, dir_x, dir_z, radians, p, flying_height)) return false;
    if (outside_limits(ask.blocks, p.y) || (restrict && !ask.self.within_home(p))) return false;
    move_up_out_of_solid(ask, p);
    return !has_malus(ask, p);
}

}  // namespace

bool random_swimmable_pos(const PosAsk& ask, i32 horizontal, i32 vertical, double out[3]) {
    bool found = default_random_pos(ask, horizontal, vertical, out);
    // "while (targetPos != null && !level.getBlockState(BlockPos.containing(targetPos)).isPathfindable(WATER) && count++ < 10)"
    for (i32 count = 0; found && count < 10; ++count) {
        if (path::kState[ask.blocks.block(floor_i(out[0]), floor_i(out[1]), floor_i(out[2]))] & path::kByWater) break;
        found = default_random_pos(ask, horizontal, vertical, out);
    }
    return found;
}

bool default_random_pos_away(const PosAsk& ask, i32 horizontal, i32 vertical, const double from[3], double out[3]) {
    // "mob.position().subtract(avoidPos)", and a quarter turn either way
    return random_pos_in_direction(ask, horizontal, vertical, ask.self.x - from[0], ask.self.z - from[2], 1.5707963705062866,
                                   out);
}

bool default_random_pos_towards(const PosAsk& ask, i32 horizontal, i32 vertical, const double towards[3], double radians,
                                double out[3]) {
    // "towardsPos.subtract(mob.getX(), mob.getY(), mob.getZ())"
    return random_pos_in_direction(ask, horizontal, vertical, towards[0] - ask.self.x, towards[2] - ask.self.z, radians, out);
}

bool land_random_pos(const PosAsk& ask, i32 horizontal, i32 vertical, double out[3]) {
    const bool restrict = ask.self.restricted(static_cast<double>(horizontal));
    return best_of_ten(ask, out, [&](proto::BlockPos& p) {
        p = random_place(ask, horizontal, vertical);
        return on_land(ask, restrict, p);
    });
}

namespace {
// LandRandomPos.getPosInDirection
bool land_random_pos_in_direction(const PosAsk& ask, double least, double most, i32 vertical, double dir_x, double dir_z,
                                  double out[3]) {
    const bool restrict = ask.self.restricted(most);
    return best_of_ten(ask, out, [&](proto::BlockPos& p) {
        return place_in_direction(ask, least, most, vertical, dir_x, dir_z, 1.5707963705062866, p) && on_land(ask, restrict, p);
    });
}
}  // namespace

bool land_random_pos_towards(const PosAsk& ask, i32 horizontal, i32 vertical, const double towards[3], double out[3]) {
    // "towardsPos.subtract(mob.getX(), mob.getY(), mob.getZ())"
    return land_random_pos_in_direction(ask, 0.0, static_cast<double>(horizontal), vertical, towards[0] - ask.self.x,
                                        towards[2] - ask.self.z, out);
}

bool land_random_pos_away(const PosAsk& ask, i32 horizontal, i32 vertical, const double from[3], double out[3]) {
    return land_random_pos_away(ask, 0.0, static_cast<double>(horizontal), vertical, from, out);
}

bool land_random_pos_away(const PosAsk& ask, double least, double most, i32 vertical, const double from[3], double out[3]) {
    // "dirAway = mob.position().subtract(avoidPos); if (dirAway.length() == 0.0) dirAway = new Vec3(nextDouble() - 0.5,
    // 0.0, nextDouble() - 0.5)"
    double dir_x = ask.self.x - from[0], dir_z = ask.self.z - from[2];
    const double dir_y = ask.self.y - from[1];
    if (std::sqrt(dir_x * dir_x + dir_y * dir_y + dir_z * dir_z) == 0.0) {
        dir_x = ask.random.next_double(ask.random.rng) - 0.5;
        dir_z = ask.random.next_double(ask.random.rng) - 0.5;
    }
    return land_random_pos_in_direction(ask, least, most, vertical, dir_x, dir_z, out);
}

bool air_and_water_random_pos(const PosAsk& ask, i32 horizontal, i32 vertical, i32 flying_height, double dir_x, double dir_z,
                              double radians, double out[3]) {
    const bool restrict = ask.self.restricted(static_cast<double>(horizontal));
    return best_of_ten(ask, out, [&](proto::BlockPos& p) {
        return in_the_air(ask, horizontal, vertical, flying_height, dir_x, dir_z, radians, restrict, p);
    });
}

bool air_random_pos_towards(const PosAsk& ask, i32 horizontal, i32 vertical, i32 flying_height, const double towards[3],
                            double radians, double out[3]) {
    // "towardsPos.subtract(mob.getX(), mob.getY(), mob.getZ())"
    const double dir_x = towards[0] - ask.self.x, dir_z = towards[2] - ask.self.z;
    const bool restrict = ask.self.restricted(static_cast<double>(horizontal));
    return best_of_ten(ask, out, [&](proto::BlockPos& p) {
        return in_the_air(ask, horizontal, vertical, flying_height, dir_x, dir_z, radians, restrict, p) && !in_water(ask, p);
    });
}

bool hover_random_pos(const PosAsk& ask, i32 horizontal, i32 vertical, double dir_x, double dir_z, float radians, i32 hover_max,
                      i32 hover_min, double out[3]) {
    const bool restrict = ask.self.restricted(static_cast<double>(horizontal));
    return best_of_ten(ask, out, [&](proto::BlockPos& p) {
        if (!place_in_direction(ask, horizontal, vertical, dir_x, dir_z, static_cast<double>(radians), p) ||
            refused(ask, restrict, p))
            return false;
        // (Drawn whether the place is in anything solid or not.)
        const i32 over = static_cast<i32>(ask.random.int_below(static_cast<u32>(hover_max - hover_min + 1))) + hover_min;
        move_up_to_above_solid(ask, over, p);
        return !in_water(ask, p) && !has_malus(ask, p);
    });
}

}  // namespace ai
