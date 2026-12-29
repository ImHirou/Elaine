// SPDX-License-Identifier: GPL-3.0-or-later
// The goals of a mob that wants a block (net.minecraft.world.entity.ai.goal, 26.3), each read from the jar:
//   MoveToBlockGoal                   now and then it looks for one about it, goes to it, and stays a while
//   RemoveBlockGoal                   ...jumps on it, and it is gone (Zombie$ZombieAttackTurtleEggGoal alone is one)
//   Strider$StriderGoToLavaGoal       ...a strider that is in no lava: to some, and that is where it stays
//
// What a class of MoveToBlockGoal says of itself is a BlockGoal (goals.hpp): which block - as a question of the state
// alone, `wanted`, and of what is about it, `fits`: the two are isValidTarget -, how far it looks, how near is there, how
// often it asks for its way anew (shouldRecalculatePath) and whether it goes into the block or on it (getMoveToTarget).
// It keeps a MoveToBlockState first in its own, and its canUse, canContinueToUse, start and tick end in the four here
// (RemoveBlockGoal's canUse is its own, of next_start_tick and find_nearest_block). A cat's two are its family's
// (mob_felines.cpp).
//
// The search is a box of blocks - of a zombie's 47 x 47 x 7, fifteen thousand - and vanilla asks each of them, once in
// a hundred to two hundred looks of the selector. It is the nearest by rings, and draws nothing: so the palettes of the
// sections it reaches into are asked first whether they hold such a block at all, and nearly always that is the answer.
#include "server/mobs/goals.hpp"

#include "world/block.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;

namespace {

constexpr i32 kGiveUpTicks = 1200;        // GIVE_UP_TICKS: it was on its way for that long
constexpr i32 kStayTicks = 1200;          // STAY_TICKS
constexpr i32 kIntervalTicks = 200;       // INTERVAL_TICKS
constexpr i32 kWaitAfterBlockFound = 20;  // RemoveBlockGoal.WAIT_AFTER_BLOCK_FOUND

// The chunks a search reaches into, a side: of a range of 33 (65 blocks) or less.
constexpr i32 kColumns = 5;
constexpr i32 kMostRange = 33;

struct RemoveBlockState {
    MoveToBlockState move;
    i32 ticks_since_reached;  // ticksSinceReachedGoal
};

// Whether a section may hold what is wanted: its palette names it (a slot nothing uses any more too: then it is
// looked for, and not found). One without a palette is looked through.
bool may_hold(const world::Section& s, bool (*wanted)(world::BlockState)) {
    if (s.uniform()) return wanted(s.single);
    if (s.bits == world::Section::kDirectBits) return true;
    for (u32 i = 0; i < s.palette_len; ++i)
        if (s.palette[i] != world::Section::kNoState && wanted(s.palette[i])) return true;
    return false;
}

}  // namespace

// isValidTarget(level, pos). (Of a chunk that is not there - "level.getChunk(x, z, ChunkStatus.FULL, false)" - nothing
// is asked, and none is loaded for it.)
bool Goals::block_goal_valid(T& t, const BlockGoal& goal, BlockPos pos) {
    const world::Dimension& w = t.g.world_;
    if (!w.find(pos.x >> 4, pos.z >> 4)) return false;
    return goal.wanted(w.block(pos.x, pos.y, pos.z)) && (!goal.fits || goal.fits(t, pos));
}

// MoveToBlockGoal.nextStartTick(mob): "reducedTickDelay(200 + mob.getRandom().nextInt(200))"
i32 Goals::next_start_tick(T& t) {
    return ai::reduced_tick_delay(kIntervalTicks + static_cast<i32>(t.next_int(static_cast<u32>(kIntervalTicks))));
}

// findNearestBlock: the levels from `level_start` on, "y = y > 0 ? -y : 1 - y" - from nought: its own feet's block below, then
// one up, one down, ... (from another, not all of these: a cat's kLie, mob_felines.cpp) -, in each the rings from the middle
// outwards, and in a ring nearest its axes first. (Mob.isWithinHome is asked of each: who is on a lead has a home.) `levels`:
// verticalSearchRange.
bool Goals::find_nearest_block(T& t, i32 levels, MoveToBlockState& s, const BlockGoal& goal) {
    const world::Dimension& w = t.g.world_;
    const BlockPos mob{floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)};  // blockPosition
    const i32 reach = std::min(goal.range, kMostRange) - 1;
    const i32 cx0 = (mob.x - reach) >> 4, cz0 = (mob.z - reach) >> 4;
    const i32 cx1 = (mob.x + reach) >> 4, cz1 = (mob.z + reach) >> 4;
    // The sections that may hold one, by chunk, from the lowest it reaches - of those there are.
    const i32 low = std::max(mob.y - 1 - std::max(levels, -goal.level_start), w.min_y());
    const i32 high = std::min(mob.y - 1 + levels, w.max_y());
    if (low > high) return false;
    const u32 s0 = static_cast<u32>(low - w.min_y()) >> 4, s1 = static_cast<u32>(high - w.min_y()) >> 4;
    DCHECK(s1 - s0 < 32);
    const i32 lowest = w.min_y() + static_cast<i32>(s0) * 16;
    const world::Chunk* chunks[kColumns][kColumns];
    u32 holds[kColumns][kColumns], any = 0;
    for (i32 cz = cz0; cz <= cz1; ++cz) {
        for (i32 cx = cx0; cx <= cx1; ++cx) {
            const world::Chunk* c = chunks[cz - cz0][cx - cx0] = w.find(cx, cz);
            u32 mask = 0;
            for (u32 section = s0; c && section <= s1; ++section)
                if (may_hold(c->sections[section], goal.wanted)) mask |= 1u << (section - s0);
            holds[cz - cz0][cx - cx0] = mask;
            any |= mask;
        }
    }
    if (LIKELY(any == 0)) return false;
    const auto next = [](i32 off) { return off > 0 ? -off : 1 - off; };  // 0, 1, -1, 2, -2, ...
    for (i32 level = goal.level_start; level <= levels; level = next(level)) {
        const i32 y = mob.y + level - 1;
        if (y < low || y > high) continue;
        const u32 section = static_cast<u32>(y - lowest) >> 4;
        if (!(any >> section & 1)) continue;
        for (i32 r = 0; r <= reach; ++r) {
            for (i32 dx = 0; dx <= r; dx = next(dx)) {
                for (i32 dz = dx < r && dx > -r ? r : 0; dz <= r; dz = next(dz)) {
                    const BlockPos pos{mob.x + dx, y, mob.z + dz};
                    const i32 column = (pos.x >> 4) - cx0, line = (pos.z >> 4) - cz0;
                    if (!(holds[line][column] >> section & 1)) continue;
                    if (!goal.wanted(chunks[line][column]->sections[s0 + section].get(
                            static_cast<u32>(pos.x & 15), static_cast<u32>(y & 15), static_cast<u32>(pos.z & 15))))
                        continue;
                    if (!t.self.within_home(pos)) continue;  // "mob.isWithinHome(pos) && isValidTarget(level, pos)"
                    if (goal.fits && !goal.fits(t, pos)) continue;
                    s.at = pos;
                    return true;
                }
            }
        }
    }
    return false;
}

// MoveToBlockGoal.canUse: "if (nextStartTick > 0) { --nextStartTick; return false; } nextStartTick = nextStartTick(mob);
// return findNearestBlock()" - whether it finds one or not, it looks again a hundred to two hundred looks later, or as many as
// its class says (CatLieOnBlockGoal.nextStartTick).
bool Goals::move_to_block_can_use(T& t, i32 levels, MoveToBlockState& s, const BlockGoal& goal) {
    if (s.next_start > 0) {
        --s.next_start;
        return false;
    }
    s.next_start = goal.wait != 0 ? goal.wait : next_start_tick(t);
    return find_nearest_block(t, levels, s, goal);
}

// canContinueToUse: until it has stood there for as long as it stays, was on its way for a minute, or it is no such
// block any more.
bool Goals::move_to_block_can_continue(T& t, const MoveToBlockState& s, const BlockGoal& goal) {
    return s.try_ticks >= -s.max_stay && s.try_ticks <= kGiveUpTicks && block_goal_valid(t, goal, s.at);
}

// start: "maxStayTicks = nextInt(nextInt(1200) + 1200) + 1200"
void Goals::move_to_block_start(T& t, double speed, MoveToBlockState& s) {
    ai::nav_move_to(t.way(), t.goer(), t.env, s.at.x + 0.5, static_cast<double>(s.at.y + 1), s.at.z + 0.5, 1, speed);
    s.try_ticks = 0;
    const u32 most = t.next_int(static_cast<u32>(kStayTicks)) + static_cast<u32>(kStayTicks);
    s.max_stay = static_cast<i32>(t.next_int(most)) + kStayTicks;
}

// tick: it is there while it is within acceptedDistance of the middle of the cell above the block - or of the block
// (Vec3i.closerToCenterThan) -, and else goes on, and asks for its way anew every forty ticks, or as often as it says.
void Goals::move_to_block_tick(T& t, double speed, MoveToBlockState& s, const BlockGoal& goal) {
    const double x = s.at.x + 0.5, z = s.at.z + 0.5, y = static_cast<double>(goal.itself ? s.at.y : s.at.y + 1);
    const double dx = x - t.self.x, dy = y + 0.5 - t.self.y, dz = z - t.self.z;
    s.reached = dx * dx + dy * dy + dz * dz < goal.accepted * goal.accepted;
    if (s.reached) {
        --s.try_ticks;
        return;
    }
    if (++s.try_ticks % goal.recalculate == 0) ai::nav_move_to(t.way(), t.goer(), t.env, x, y, z, 1, speed);
}

// ---------------------------------------------------------------------------- Zombie$ZombieAttackTurtleEggGoal

namespace {

bool turtle_egg(world::BlockState s) { return world::block_info_of(s).kind == proto::gen::block_kind::kTurtleEgg; }

// RemoveBlockGoal(Blocks.TURTLE_EGG, zombie, 1.0, 3): "super(mob, speedModifier, 24, verticalSearchRange)", and its
// isValidTarget - a block of eggs with nothing in the two cells above it. (Speed and levels are the row's.)
constexpr BlockGoal kEggs{turtle_egg, Goals::open_above, 24, 0, 1.14};
static_assert(kEggs.range <= kMostRange);

}  // namespace

const u16 Goals::kTrampleState = sizeof(RemoveBlockState);

bool Goals::open_above(T& t, BlockPos pos) {
    const world::Dimension& w = t.g.world_;
    return world::is_air(w.block(pos.x, pos.y + 1, pos.z)) && world::is_air(w.block(pos.x, pos.y + 2, pos.z));
}

// RemoveBlockGoal.canUse: what it finds it is after at once, and looks again ten of its looks after it is done; what it
// does not find it waits for as MoveToBlockGoal does. Nothing of it without the game rule mob_griefing.
bool Goals::trample_can_use(T& t, const Row& row, void* state) {
    if (!t.g.mob_griefing_) return false;
    MoveToBlockState& s = static_cast<RemoveBlockState*>(state)->move;
    if (s.next_start > 0) {
        --s.next_start;
        return false;
    }
    const bool found = find_nearest_block(t, row.n, s, kEggs);
    s.next_start = found ? ai::reduced_tick_delay(kWaitAfterBlockFound) : next_start_tick(t);
    return found;
}

bool Goals::trample_can_continue(T& t, const Row&, void* state) {
    return move_to_block_can_continue(t, static_cast<RemoveBlockState*>(state)->move, kEggs);
}

void Goals::trample_start(T& t, const Row& row, void* state) {
    RemoveBlockState& s = *static_cast<RemoveBlockState*>(state);
    move_to_block_start(t, row.speed, s.move);
    s.ticks_since_reached = 0;
}

// stop: "removerMob.fallDistance = 1.0": what it comes down from is no fall. (It comes down on something with its next
// move, also where it stood still: one that rests is woken for it.)
void Goals::trample_stop(T& t, const Row&, void*) {
    t.g.movers_[t.slot].body.fall_distance = 1.0;
    t.g.wake(t.slot);
}

// tick: once it is there and the block is under or beside it, it hops on it - up one tick, down the next -, crumbs of
// egg fly, it is heard every sixth; and with the sixty-second of those ticks the block is gone, all the eggs of it at
// once and nothing dropped, in twenty puffs.
void Goals::trample_tick(T& t, const Row& row, void* state) {
    RemoveBlockState& s = *static_cast<RemoveBlockState*>(state);
    Game& g = t.g;
    move_to_block_tick(t, row.speed, s.move, kEggs);
    if (!s.move.reached) return;
    // getPosWithBlock(blockPosition): the cell it is in, then "below, west, east, north, south, below.below"
    static constexpr i32 kAbout[7][3] = {{0, 0, 0}, {0, -1, 0}, {-1, 0, 0}, {1, 0, 0}, {0, 0, -1}, {0, 0, 1}, {0, -2, 0}};
    const BlockPos mob{floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)};
    BlockPos eggs{};
    bool found = false;
    for (const auto& about : kAbout) {
        eggs = {mob.x + about[0], mob.y + about[1], mob.z + about[2]};
        if ((found = turtle_egg(g.world_.block(eggs.x, eggs.y, eggs.z)))) break;
    }
    if (!found) return;
    const double x = eggs.x + 0.5, y = static_cast<double>(eggs.y), z = eggs.z + 0.5;
    const i32 ticks = s.ticks_since_reached;
    if (ticks > 0) {
        g.ents_.vy[t.row] = 0.3;
        // "sendParticles(new ItemParticleOption(ITEM, Items.EGG), ..., 3, (nextFloat() - 0.5) * 0.08, ..., 0.15f)"
        double spread[3];
        for (double& v : spread) v = (static_cast<double>(t.next_float()) - 0.5) * 0.08;
        g.send_particles(gen::particle::kItem, x, y + 0.7, z, 3, spread[0], spread[1], spread[2], 0.15000000596046448,
                         gen::item::kEgg);
    }
    if (ticks % 2 == 0) {
        g.ents_.vy[t.row] = -0.3;
        if (ticks % 6 == 0 && !g.silent(t.row)) {  // playDestroyProgressSound(level, blockPos): where it goes, not where it hops
            const float pitch = 0.9f + t.next_float() * 0.2f;
            g.play_sound(gen::sound::kEntityZombieDestroyEgg, cb::Sound::kSourceHostile, s.move.at.x + 0.5, s.move.at.y + 0.5,
                         s.move.at.z + 0.5, 0.5f, pitch);
        }
    }
    if (ticks > 60) {
        const bool heard = !g.silent(t.row);
        g.remove_block(eggs);  // "level.removeBlock(eatPos, false)": no level event
        worldgen::Gaussian gaussian;
        for (u32 i = 0; i < 20; ++i) {
            double spread[3];
            for (double& v : spread) v = gaussian.draw(t) * 0.02;
            g.send_particles(gen::particle::kPoof, x, y, z, 1, spread[0], spread[1], spread[2], 0.15000000596046448);
        }
        if (heard) {  // playBreakSound
            const float pitch = 0.9f + t.next_float() * 0.2f;
            g.play_sound(gen::sound::kEntityTurtleEggBreak, cb::Sound::kSourceBlocks, x, y + 0.5, z, 0.7f, pitch);
        }
        // (What a block that changes sets off is no entity's: the row is the mob's still - asked again all the same.)
        t.row = g.ents_.by_slot(t.slot);
    }
    ++s.ticks_since_reached;
}

// ---------------------------------------------------------------------------- Strider$StriderGoToLavaGoal

namespace {

// "level.getBlockState(pos).is(Blocks.LAVA)": of any level (no other block holds lava).
bool lava(world::BlockState s) { return world::holds_lava(s); }

// "super(strider, speedModifier, 8, 2)"; "shouldRecalculatePath() { return tryTicks % 20 == 0; }", "getMoveToTarget() { return
// blockPos; }".
constexpr BlockGoal kLava{lava, Goals::under_the_open, 8, 0, 1.0, 20, true};

}  // namespace

// "level.getBlockState(pos.above()).isPathfindable(PathComputationType.LAND)": which lava over it is not.
bool Goals::under_the_open(T& t, BlockPos pos) { return ai::pathfindable_land(t.g.world_.block(pos.x, pos.y + 1, pos.z)); }

// "!strider.isInLava() && super.canUse()": in lava nothing is counted either.
bool Goals::to_lava_can_use(T& t, const Row& row, void* state) {
    return !t.self.in_lava && move_to_block_can_use(t, row.n, *static_cast<MoveToBlockState*>(state), kLava);
}

// "!strider.isInLava() && isValidTarget(strider.level(), blockPos)": it gives up for no time that passes.
bool Goals::to_lava_can_continue(T& t, const Row&, void* state) {
    return !t.self.in_lava && block_goal_valid(t, kLava, static_cast<MoveToBlockState*>(state)->at);
}

// (moveMobToBlock is MoveToBlockGoal's: to the cell above the block, where its tick goes to the block itself.)
void Goals::to_lava_start(T& t, const Row& row, void* state) {
    move_to_block_start(t, row.speed, *static_cast<MoveToBlockState*>(state));
}

void Goals::to_lava_tick(T& t, const Row& row, void* state) {
    move_to_block_tick(t, row.speed, *static_cast<MoveToBlockState*>(state), kLava);
}

}  // namespace server
