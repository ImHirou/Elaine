// SPDX-License-Identifier: GPL-3.0-or-later
// A mob at a door (docs/conventions/mob-ai.md): the goal that breaks one down, and who has it.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   DoorInteractGoal (canUse, isOpen), BreakDoorGoal (canUse, canContinueToUse, start, stop, tick, getDoorBreakTime),
//   DoorBlock.isWoodenDoor, Zombie.setCanBreakDoors,
//   LivingEntity.isSwinging.
//
// A mob whose navigation opens doors (ai::Nav::can_open_doors) is led through a shut one that a hand could open - a
// WALKABLE_DOOR, src/ai/walk_nodes.cpp - and stands against it; what gets it through is this goal. It takes no flag:
// whatever led the mob there - its attack - goes on beside it.
//
// What is NOT here:
//   * the rest of DoorInteractGoal - `passed`, by the way the mob came from: its own canContinueToUse asks that, and neither
//     BreakDoorGoal's, which is in its place, nor that of an OpenDoorGoal which is made not to shut the door - a raider's, the
//     only one there is;
//   * the game rule mob_griefing: as it is made, on - doors are broken.
#include "server/mobs/goals.hpp"

#include "world/shapes.hpp"

namespace server {

using namespace proto;
namespace cold = entity::cold;
namespace block_kind = proto::gen::block_kind;

namespace {

// What BreakDoorGoal.tick has heard and seen (LevelEvent): a blow on the door, the door giving way.
constexpr u32 kLevelEventZombieAttacksDoor = 1019, kLevelEventZombieBreaksDoor = 1021;

struct DoorState {  // DoorInteractGoal
    BlockPos door;  // doorPos: the upper half of the door in its way
    bool has_door;  // hasDoor
};
struct BreakDoorState : DoorState {
    i32 break_time;  // breakTime: the ticks it has been at it
    i32 shown;       // lastBreakProgress and one: the stage of the cracks that was last told; nought (-1) as a goal is made
};

// DoorBlock.isWoodenDoor: "block instanceof DoorBlock door && door.type().canOpenByHand()" - copper's too.
bool wooden_door(world::BlockState state) {
    const world::BlockInfo& info = world::block_info_of(state);
    return info.kind == block_kind::kDoor && (info.alt[2] & gen::kOpensByHand);
}

// DoorInteractGoal.canUse, of one that walks on the ground: it runs against something on its way, and a door is at one
// of the nodes of its path up to the one behind the next - "mob.distanceToSqr(doorPos.getX(), mob.getY(),
// doorPos.getZ()) <= 2.25": from the block's corner - or else where its head is. The half a block over the node is the
// one it is at.
bool door_in_the_way(const Game::MobTick& t, const world::Dimension& world, bool against_something, DoorState& s) {
    if (!against_something) return false;
    const ai::Path* path = t.way().nav.path;
    if (!path || path->done()) return false;
    for (u32 i = 0; i < std::min(path->next + 2, path->count); ++i) {
        const ai::PathNode& node = path->nodes()[i];
        s.door = {node.x, node.y + 1, node.z};
        const double dx = t.self.x - static_cast<double>(s.door.x), dz = t.self.z - static_cast<double>(s.door.z);
        if (dx * dx + dz * dz > 2.25) continue;
        s.has_door = wooden_door(world.block(s.door.x, s.door.y, s.door.z));
        if (s.has_door) return true;
    }
    s.door = {floor_int(t.self.x), floor_int(t.self.y) + 1, floor_int(t.self.z)};  // mob.blockPosition().above()
    s.has_door = wooden_door(world.block(s.door.x, s.door.y, s.door.z));
    return s.has_door;
}

// DoorInteractGoal.isOpen: of a door that is no longer one, no - and it has none from then on.
bool door_open(const world::Dimension& world, DoorState& s) {
    if (!s.has_door) return false;
    const world::BlockState state = world.block(s.door.x, s.door.y, s.door.z);
    const world::BlockInfo& info = world::block_info_of(state);
    if (info.kind != block_kind::kDoor) {
        s.has_door = false;
        return false;
    }
    return world::shapes::flag(state, info, gen::props::door::kOpenStride);
}

// "validDifficulties.test(level.getDifficulty())": the row's, a bit each (gen_mobs: `n`).
bool valid_difficulty(const mobs::GoalRow& row, Difficulty now) { return row.n >> static_cast<u32>(now) & 1; }

}  // namespace

const u16 Goals::kBreakDoorState = sizeof(BreakDoorState);

// "super.canUse() && gameRules.get(MOB_GRIEFING) && isValidDifficulty(difficulty) && !isOpen()"
bool Goals::break_door_can_use(T& t, const Row& row, void* state) {
    BreakDoorState& s = *static_cast<BreakDoorState*>(state);
    const Game& g = t.g;
    if (!door_in_the_way(t, g.world_, (g.ents_.flags[t.row] & entity::flag::kHorizontalCollision) != 0, s)) return false;
    return valid_difficulty(row, g.difficulty_) && !door_open(g.world_, s);
}

// "breakTime <= getDoorBreakTime() && !isOpen() && doorPos.closerToCenterThan(mob.position(), 2.0) &&
// isValidDifficulty(difficulty)" - a door that is gone is not open: with it broken the goal goes on for the one look
// at which its count is past the end.
bool Goals::break_door_can_continue(T& t, const Row& row, void* state) {
    BreakDoorState& s = *static_cast<BreakDoorState*>(state);
    const Game& g = t.g;
    if (s.break_time > static_cast<i32>(row.f[0]) || door_open(g.world_, s)) return false;
    const double dx = static_cast<double>(s.door.x) + 0.5 - t.self.x, dy = static_cast<double>(s.door.y) + 0.5 - t.self.y,
                 dz = static_cast<double>(s.door.z) + 0.5 - t.self.z;
    return dx * dx + dy * dy + dz * dz < 4.0 && valid_difficulty(row, g.difficulty_);
}

// (lastBreakProgress stays what it was: a second door's cracks are not told while they are at the stage the first one's
// were left at - vanilla's.)
void Goals::break_door_start(T&, const Row&, void* state) { static_cast<BreakDoorState*>(state)->break_time = 0; }

// "level.destroyBlockProgress(mob.getId(), doorPos, -1)": the cracks go.
void Goals::break_door_stop(T& t, const Row&, void* state) {
    t.g.destroy_block_progress(t.row, static_cast<const BreakDoorState*>(state)->door, cb::BlockDestruction::kNone);
}

// One tick in twenty it is heard to beat on the door, and swings its arm if it does not already; the cracks are told as
// they grow, a tenth of the time each; and with the last of its ticks the door is gone - the upper half is removed, and
// the lower one, which has lost it, breaks by itself and is dropped.
void Goals::break_door_tick(T& t, const Row& row, void* state) {
    BreakDoorState& s = *static_cast<BreakDoorState*>(state);
    Game& g = t.g;
    if (t.next_int(20) == 0) {
        g.level_event(kLevelEventZombieAttacksDoor, s.door, 0);
        // "mob.swingForAttack(mob.getUsedItemHand())": the main one, of a mob that uses nothing.
        if (!g.mob_swinging(t.row)) g.mob_swing(t.row);
    }
    ++s.break_time;
    const i32 progress = static_cast<i32>(static_cast<float>(s.break_time) / row.f[0] * 10.0f);
    if (progress != s.shown - 1) {
        g.destroy_block_progress(t.row, s.door, progress);
        s.shown = progress + 1;
    }
    if (s.break_time != static_cast<i32>(row.f[0]) || !valid_difficulty(row, g.difficulty_)) return;
    g.remove_block(s.door);
    g.level_event(kLevelEventZombieBreaksDoor, s.door, 0);
    // "levelEvent(2001, doorPos, Block.getId(level.getBlockState(doorPos)))": of what is there now - air.
    g.level_event(Game::kLevelEventDestroyBlock, s.door, static_cast<i32>(g.world_.block(s.door.x, s.door.y, s.door.z)));
    t.row = g.ents_.by_slot(t.slot);  // (what the lower half dropped is an entity: rows move)
}

// ---------------------------------------------------------------------------- a raider's (docs/conventions/raids.md)

const u16 Goals::kOpenDoorState = sizeof(DoorState);

// AbstractIllager.RaiderOpenDoorGoal: "super.canUse() && hasActiveRaid()" - an OpenDoorGoal that is made not to shut the door
// after it (closeDoor), which is why it does: its canContinueToUse is "closeDoor && ...", no, so it stops with the next look of
// its selector, and stop shuts the door. (Its tick counts down forgetTime and sees whether the mob is through: both for that
// canContinueToUse alone.)
bool Goals::raider_open_door_can_use(T& t, const Row&, void* state) {
    const Game& g = t.g;
    if (LIKELY(own<RaiderOwn>(t.mind, mobs::kClassRaider).raid == 0)) return false;  // (before the door: nobody sees which)
    return door_in_the_way(t, g.world_, (g.ents_.flags[t.row] & entity::flag::kHorizontalCollision) != 0,
                           *static_cast<DoorState*>(state)) &&
           g.has_active_raid(t.row);
}
bool Goals::open_door_can_continue(T&, const Row&, void*) { return false; }
void Goals::open_door_start(T& t, const Row&, void* state) {
    if (const DoorState& s = *static_cast<const DoorState*>(state); s.has_door) t.g.set_door_open(t.row, s.door, true);
}
void Goals::open_door_stop(T& t, const Row&, void* state) {
    if (const DoorState& s = *static_cast<const DoorState*>(state); s.has_door) t.g.set_door_open(t.row, s.door, false);
}

// Vindicator.VindicatorBreakDoorGoal: a BreakDoorGoal of one whose raid goes on - "hasActiveRaid() && random.nextInt(
// reducedTickDelay(10)) == 0 && super.canUse()" -, which is not idle while it is at it.
bool Goals::vindicator_break_door_can_use(T& t, const Row& row, void* state) {
    return UNLIKELY(t.g.has_active_raid(t.row)) && t.next_int(static_cast<u32>(ai::reduced_tick_delay(10))) == 0 &&
           break_door_can_use(t, row, state);
}
bool Goals::vindicator_break_door_can_continue(T& t, const Row& row, void* state) {
    return t.g.has_active_raid(t.row) && break_door_can_continue(t, row, state);
}
void Goals::vindicator_break_door_start(T& t, const Row& row, void* state) {
    break_door_start(t, row, state);
    t.mind.no_action_time = 0;
}

// LivingEntity.isSwinging: its SwingState has a swing - for as many of its ticks as that lasts, and one more: "if (ticks++ >
// currentSwing.durationTicks) currentSwing = null" (inventory_actions.cpp: Game::swing).
bool Game::mob_swinging(u32 row) const {
    const u32 slot = ents_.slot[row];
    if (slot >= arm_swings_.size()) return false;
    const ArmSwing& s = arm_swings_[slot];
    return s.who == ents_.handle(row) && static_cast<i64>(next_pass() - s.from) <= std::max<i64>(i64{s.len} + 1, 0);
}

// Zombie.setCanBreakDoors, of one that walks on the ground (every zombie that thinks): "if (canBreakDoors != this one) {
// canBreakDoors = ...; navigation.setCanOpenDoors(canBreakDoors); if (canBreakDoors) goalSelector.addGoal(1,
// breakDoorGoal); else goalSelector.removeGoal(breakDoorGoal); }". Whether it is so already is asked of the goal, not of
// the flag: a tag has set that by the time its class reads it (monster_loaded).
void Game::set_can_break_doors(u32 row, bool on) {
    const u32 slot = ents_.slot[row];
    ai::Mind* m = mind_of(slot);
    if (!m) return body_breaks_doors(row, on);
    if (!is_a(*m, mobs::kClassZombie)) return;
    if (on)
        ents_.make_cold(row).monster |= cold::kBreaksDoors;
    else if (ents_.monster(row, cold::kBreaksDoors))
        ents_.make_cold(row).monster &= static_cast<u16>(~cold::kBreaksDoors);
    const mobs::Mob& type = mobs::kMobs[mobs::kMobOf[m->type]];
    const u32 goal = type.goal_count - 1u;
    DCHECK(type.nav == mobs::kNavGround && type.late == 1 && mobs::kRows[type.goals + goal].kind == mobs::kGoalBreakDoor);
    if (on != ((m->absent >> goal & 1) != 0)) return;
    m->nav.can_open_doors = on;
    if (on) {
        m->absent &= ~(1u << goal);
        return;
    }
    // Taken from one that has it: a zombie that finalizeSpawn made a door breaker, and whose spawn egg's tag says that it is
    // none (load_over) - before its first thought, so that the goal runs of nobody yet (a tag is read by nobody that lives: no
    // `/data merge`); vanilla's method all the same.
    if (m->running[0] >> goal & 1) {
        MobTick t = tick_of(slot, row, *m, kind_of(slot, row));
        remove_goal(t, goal);
    }
    m->absent |= 1u << goal;
}

}  // namespace server
