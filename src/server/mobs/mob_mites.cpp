// SPDX-License-Identifier: GPL-3.0-or-later
// The endermite and the silverfish (net.minecraft.world.entity.monster.Endermite, Silverfish, 26.3): what is their
// classes' own beside their goals (gen_mobs.PORTED_MOBS has the goals; ClimbOnTopOfPowderSnowGoal is goals_idle.cpp's),
// each function named for the method it follows:
//   Endermite.tick, Silverfish.tick    its body is turned the way it is, before the rest of its tick
//   Endermite.aiStep                   it lives two minutes unless something keeps it (`Lifetime`)
//   Silverfish.hurtServer              a hurt with somebody behind it, or of a kind that always does, wakes its friends
//   Silverfish.getWalkTargetValue      a host of an infested block below is worth ten (Game::walk_target_value)
//   Silverfish$SilverfishWakeUpFriendsGoal    ...a second later, what is infested about it breaks, and lets them out
//   Silverfish$SilverfishMergeWithStoneGoal   with nothing to do, it goes into a stone beside it - or strolls
//   InfestedBlock.infestedStateByHost, hostStateByInfested
// What is NOT here: the particles of the portal about an endermite (a client's).
#include "server/mobs/goals.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_SPAWNING_HPP

namespace server {

using namespace proto;
namespace cold = entity::cold;
namespace dmg = proto::gen::damage;
namespace sp = proto::gen::spawning;

namespace {

// Mob.spawnAnim: "level().broadcastEntityEvent(this, EntityEvent.POOF)".
constexpr u8 kPoof = 20;

// The fields of a MergeWithStoneGoal: RandomStrollGoal's, then its own.
struct MergeState {
    double wanted[3];    // wantedX, wantedY, wantedZ
    bool force_trigger;  // forceTrigger (nothing triggers it)
    bool do_merge;       // doMerge
    u8 direction;        // selectedDirection
};

// "BlockPos.containing(mob.getX(), mob.getY() + 0.5, mob.getZ()).relative(selectedDirection)"
BlockPos merge_place(const ai::Self& self, u32 direction) {
    return {floor_int(self.x) + world::kStepX[direction], floor_int(self.y + 0.5) + world::kStepY[direction],
            floor_int(self.z) + world::kStepZ[direction]};
}

}  // namespace

// Endermite.tick, Silverfish.tick: "yBodyRot = getYRot(); super.tick()" - whatever turned its body in the last tick, it
// begins this one the way it is turned. (Their setYBodyRot, which turns it the way its body is, is called by nothing
// that sets the body of either: Entity.load, of its own yaw.)
void Game::mite_tick(u32 row, ai::Mind& m) { m.body_yaw = ents_.yaw[row]; }

// Endermite.aiStep, behind Monster's: "if (!isPersistenceRequired()) life = life + 1; if (life >= 2400) discard()" -
// counted where it ticks (a chunk that does not tick keeps it as it was, as vanilla does), and one that a tag says
// is older than that goes in its first tick, kept or not. (Its life is an int: what a tag says may be near the end
// of one, and wraps as Java's does.)
void Game::endermite_ages(u32 slot, u32 row, ai::Mind& m) {
    EndermiteOwn& o = own<EndermiteOwn>(m, mobs::kClassEndermite);
    const entity::Cold* c = ents_.cold(row);
    if (!(c && (c->bits & cold::kPersistent))) o.life = java_add(o.life, 1);
    if (o.life >= 2400) remove_entity(slot);
}

// ---------------------------------------------------------------------------- InfestedBlock

// infestedStateByHost, hostStateByInfested: the other block of the pair, with this one's properties (copyProperty: the
// two have the same - mcgen looks - so a state is as far from the first of the one as of the other).
world::BlockState Game::infested_by_host(world::BlockState host) {
    const u32 block = world::block_of(host);
    for (const sp::Infested& pair : sp::kInfested)
        if (pair.host == block)
            return static_cast<world::BlockState>(world::block_info(pair.infested).first_state + host -
                                                  world::block_info(block).first_state);
    return world::kAir;
}

world::BlockState Game::host_by_infested(world::BlockState infested) {
    const u32 block = world::block_of(infested);
    for (const sp::Infested& pair : sp::kInfested)
        if (pair.infested == block)
            return static_cast<world::BlockState>(world::block_info(pair.host).first_state + infested -
                                                  world::block_info(block).first_state);
    return world::kAir;
}

// ---------------------------------------------------------------------------- the silverfish

// Silverfish.hurtServer: "if ((source.getEntity() != null || source.is(ALWAYS_TRIGGERS_SILVERFISH)) && friendsGoal !=
// null) friendsGoal.notifyHurt()" - of what it is not invulnerable to - and then LivingEntity's. notifyHurt: "if
// (lookForFriends == 0) lookForFriends = adjustedTickDelay(20)", ten of its selector's ticks (the goal does not ask for
// every tick).
bool Game::silverfish_hurt(u32 row, const entity::DamageSource& source, float damage) {
    if (invulnerable_to_base(row, source) || immune_to(row, source)) return false;  // isInvulnerableTo
    if (source.cause != entity::kNoEntity || source.is(dmg::kTagAlwaysTriggersSilverfish)) {
        if (ai::Mind* m = mind_of(ents_.slot[row])) {
            SilverfishOwn& o = own<SilverfishOwn>(*m, mobs::kClassSilverfish);
            if (o.look_for_friends == 0) o.look_for_friends = ai::reduced_tick_delay(20);
        }
    }
    return hurt_living(row, source, damage);
}

// SilverfishWakeUpFriendsGoal: it runs while it looks for friends.
bool Goals::wake_friends_can_use(T& t, const Row&, void*) {
    return own<SilverfishOwn>(t.mind, mobs::kClassSilverfish).look_for_friends > 0;
}

// ...and when that is over, what is infested within ten blocks of it and five up or down breaks (Level.destroyBlock,
// with what it drops: a silverfish comes out of each), from where it is outwards - nearest first along each axis, up
// before down - and one time in two that is all of it ("if (random.nextBoolean()) break").
void Goals::wake_friends_tick(T& t, const Row&, void*) {
    SilverfishOwn& o = own<SilverfishOwn>(t.mind, mobs::kClassSilverfish);
    if (--o.look_for_friends > 0) return;
    t.g.wake_friends(t);
}

void Game::wake_friends(MobTick& t) {
    const BlockPos base{floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)};  // blockPosition
    // ("yOff = (yOff <= 0 ? 1 : 0) - yOff": 0, 1, -1, 2, -2, ...)
    const auto next = [](i32 off) { return (off <= 0 ? 1 : 0) - off; };
    for (i32 dy = 0; dy <= 5 && dy >= -5; dy = next(dy)) {
        for (i32 dx = 0; dx <= 10 && dx >= -10; dx = next(dx)) {
            for (i32 dz = 0; dz <= 10 && dz >= -10; dz = next(dz)) {
                const BlockPos pos{base.x + dx, base.y + dy, base.z + dz};
                const world::BlockState host = host_by_infested(world_.block(pos.x, pos.y, pos.z));
                if (host == world::kAir) continue;  // instanceof InfestedBlock
                // "if (getGameRules().get(MOB_GRIEFING)) level.destroyBlock(testPos, true, silverfish); else
                // level.setBlockAndUpdate(testPos, hostStateByInfested(...))" - and what comes out of it is an entity: rows move.
                if (LIKELY(mob_griefing_))
                    break_block(pos, true, kUpdateLimit, t.row);
                else
                    set_block(pos, host);
                t.row = ents_.by_slot(t.slot);
                if (random() >> 63) return;  // random.nextBoolean()
            }
        }
    }
}

// SilverfishMergeWithStoneGoal.canUse: not of one that is after somebody or on its way. One time in five of its
// selector's ("getGameRules().get(MOB_GRIEFING) && nextInt(reducedTickDelay(10)) == 0") it looks at a side of itself it draws
// (Direction.getRandom: "VALUES[nextInt(6)]") - a host there is where it goes. Else it is a RandomStrollGoal of speed
// one and an interval of ten ("super(silverfish, 1, 10)").
bool Goals::merge_can_use(T& t, const Row&, void* state) {
    MergeState& s = *static_cast<MergeState*>(state);
    if (t.g.target_of(t.row, t.mind) != entity::kNone) return false;
    if (!t.way().nav.done()) return false;
    if (t.g.mob_griefing_ && t.next_int(static_cast<u32>(ai::reduced_tick_delay(10))) == 0) {
        s.direction = static_cast<u8>(t.next_int(6));
        const BlockPos pos = merge_place(t.self, s.direction);
        if (Game::infested_by_host(t.g.world_.block(pos.x, pos.y, pos.z)) != world::kAir) {
            s.do_merge = true;
            return true;
        }
    }
    s.do_merge = false;
    // RandomStrollGoal.canUse: not of a mob that somebody steers, nor of one no player has been near for a hundred ticks,
    // one time in five, a place DefaultRandomPos finds within ten blocks and seven up or down.
    if (UNLIKELY(steered(t))) return false;
    if (!s.force_trigger) {
        if (t.mind.no_action_time >= 100) return false;
        if (t.next_int(static_cast<u32>(ai::reduced_tick_delay(10))) != 0) return false;
    }
    if (!ai::default_random_pos(pos_ask(t), 10, 7, s.wanted)) return false;
    s.force_trigger = false;
    return true;
}

bool Goals::merge_can_continue(T& t, const Row&, void* state) {
    return !static_cast<const MergeState*>(state)->do_merge && !t.way().nav.done() && !steered(t);
}

// start: where it strolls - or into the stone, if that is a host still: "level.setBlockAndUpdate(pos,
// InfestedBlock.infestedStateByHost(blockState)); mob.spawnAnim(); mob.discard()". (It is discarded behind the rest of
// its tick, which a vanilla one goes on with too - its other goals tick: mob_after.)
void Goals::merge_start(T& t, const Row&, void* state) {
    const MergeState& s = *static_cast<const MergeState*>(state);
    if (!s.do_merge) {
        ai::nav_move_to(t.way(), t.goer(), t.env, s.wanted[0], s.wanted[1], s.wanted[2], 1, 1.0);
        return;
    }
    Game& g = t.g;
    const BlockPos pos = merge_place(t.self, s.direction);
    const world::BlockState infested = Game::infested_by_host(g.world_.block(pos.x, pos.y, pos.z));
    if (infested == world::kAir) return;
    g.set_block(pos, infested);
    if ((t.row = g.ents_.by_slot(t.slot)) == entity::kNone) return;
    g.entity_event(t.row, kPoof);
    own<SilverfishOwn>(t.mind, mobs::kClassSilverfish).merged = true;
}

const u16 Goals::kMergeState = sizeof(MergeState);

}  // namespace server
