// SPDX-License-Identifier: GPL-3.0-or-later
// The goals of what swims (net.minecraft.world.entity.ai.goal, 26.3), each read from the jar:
//   TryFindLiquidGoal       on the ground and out of water, it makes for the first water about it
//   BreathAirGoal           with little air left it goes up for more, and nothing interrupts it
//   FollowFlockLeaderGoal   it swims behind another of its kind
//   AbstractFish.FishSwimGoal   a RandomSwimmingGoal (goals_idle.cpp) that a fish which follows another does not begin
#include <cmath>

#include "server/mobs/goals.hpp"

#include "ai/control.hpp"

namespace server {

using namespace proto;

namespace {

ALWAYS_INLINE BlockPos block_at(const ai::Self& self) { return {floor_int(self.x), floor_int(self.y), floor_int(self.z)}; }

}  // namespace

// AbstractFish.FishSwimGoal.canUse: "fish.canRandomSwim() && super.canUse()".
bool Goals::fish_swim_can_use(T& t, const Row& row, void* state) { return random_swim_can_use(t, row, state); }

// ---------------------------------------------------------------------------- TryFindLiquidGoal

// "mob.onGround() && !level.getFluidState(mob.blockPosition()).is(fluidTag)": the tag it is given, #dolphin_tries_to_find, is
// water that stands. (It is asked the same for as long as it goes on, and does nothing more.)
bool Goals::find_liquid_can_use(T& t, const Row&, void*) {
    if (!t.self.on_ground) return false;
    const BlockPos at = block_at(t.self);
    return !world::holds_water_source(t.env.blocks.block(at.x, at.y, at.z));
}

// Of the blocks within two of it, and none above it, the first that holds such water - x first, then y from below, then z: there
// it wants to go. Straight to its move control: it has no path there.
void Goals::find_liquid_start(T& t, const Row&, void*) {
    const i32 x0 = floor_int(t.self.x - 2.0), y0 = floor_int(t.self.y - 2.0), z0 = floor_int(t.self.z - 2.0);
    const i32 x1 = floor_int(t.self.x + 2.0), y1 = floor_int(t.self.y), z1 = floor_int(t.self.z + 2.0);
    for (i32 z = z0; z <= z1; ++z)
        for (i32 y = y0; y <= y1; ++y)
            for (i32 x = x0; x <= x1; ++x)
                if (world::holds_water_source(t.env.blocks.block(x, y, z)))
                    return ai::set_wanted_position(t.way(), static_cast<double>(x), static_cast<double>(y),
                                                   static_cast<double>(z), 1.0);
}

// ---------------------------------------------------------------------------- BreathAirGoal

namespace {

// givesAir: "(level.getFluidState(pos).isEmpty() || state.is(Blocks.BUBBLE_COLUMN)) && state.isPathfindable(LAND)"
bool gives_air(const world::Dimension& w, i32 x, i32 y, i32 z) {
    const world::BlockState s = w.block(x, y, z);
    if (world::fluid_of(s) && world::block_of(s) != world::block_of(static_cast<world::BlockState>(gen::block::kBubbleColumn)))
        return false;
    return ai::pathfindable_land(s);
}

// findAirPosition: of its own column and the four beside it - north, east, south, west -, each from where it is to eight blocks
// up, the first cell that gives air; with none, eight blocks up. It goes to the cell over that.
void find_air(Game::MobTick& t) {
    const BlockPos at = block_at(t.self);
    constexpr i32 kColumns[5][2] = {{0, 0}, {0, -1}, {1, 0}, {0, 1}, {-1, 0}};  // BlockPos.neighborColumn
    BlockPos to{floor_int(t.self.x), floor_int(t.self.y + 8.0), floor_int(t.self.z)};
    bool found = false;
    for (u32 c = 0; c < 5 && !found; ++c)
        for (i32 up = 0; up <= 8 && !found; ++up)
            if (gives_air(t.env.blocks, at.x + kColumns[c][0], at.y + up, at.z + kColumns[c][1]))
                to = {at.x + kColumns[c][0], at.y + up, at.z + kColumns[c][1]}, found = true;
    ai::nav_move_to(t.way(), t.goer(), t.env, static_cast<double>(to.x), static_cast<double>(to.y + 1), static_cast<double>(to.z),
                    1, 1.0);
}

}  // namespace

bool Goals::breath_air_can_use(T& t, const Row&, void*) { return t.g.ents_.air(t.row) < 140; }

void Goals::breath_air_start(T& t, const Row&, void*) {
    ai::nav_stop(t.way().nav, t.env.pool);
    find_air(t);
}

void Goals::breath_air_tick(T& t, const Row&, void*) {
    find_air(t);
    t.g.stroke(t, 0.02f);
}

// ---------------------------------------------------------------------------- FollowFlockLeaderGoal

namespace {

struct FollowFlockState {
    i32 time_to_recalc;  // timeToRecalcPath
    i32 next_start;      // nextStartTick
};

}  // namespace
const u16 Goals::kFollowFlockState = sizeof(FollowFlockState);

// (Of an AbstractSchoolingFish alone, and none of those thinks yet: what it does comes with them.)
bool Goals::follow_flock_can_use(T&, const Row&, void*) { return false; }
bool Goals::follow_flock_can_continue(T&, const Row&, void*) { return false; }
void Goals::follow_flock_start(T&, const Row&, void* state) { static_cast<FollowFlockState*>(state)->time_to_recalc = 0; }
void Goals::follow_flock_stop(T&, const Row&, void*) {}
void Goals::follow_flock_tick(T&, const Row&, void*) {}

}  // namespace server
