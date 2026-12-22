// SPDX-License-Identifier: GPL-3.0-or-later
// The armadillo (net.minecraft.world.entity.animal.armadillo.Armadillo, ArmadilloAi, 26.3): the first animal
// that thinks with a Brain. Its brain's rows are generated (gen_brains.BRAINS) and most of their kinds are every
// animal's (server/mobs/behaviors_core.cpp); what is its class's own is here, each function named for the method it
// follows:
//   Armadillo.switchToState, rollUp, rollOut, canStayRolledUp, isScaredBy   its four states, and what scares it
//   MobSensor (SensorType.ARMADILLO_SCARE_DETECTED)                         danger, remembered for eighty ticks
//   ArmadilloAi.ArmadilloBallUp, ArmadilloPanic, the MoveToTargetSink and the one-shot of its core activity
//   Armadillo.customServerAiStep                                            updateActivity, and the scute it sheds
//   Armadillo.hurtServer, actuallyHurt, mobInteract (a brush), tick's tail, and its tag
//
// What is NOT here:
//   * anything that rides: canStayRolledUp does not ask;
//   * Armadillo.shouldHideInShell: a client's (its model's).
#include <cmath>

#include "server/mobs/behaviors.hpp"

#include "server/items/loot.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace gp = proto::gen::physics;
namespace it = proto::gen::item;

namespace {

// Armadillo.ArmadilloState, by its id: what it shows (ARMADILLO_STATE) and what its tag names.
constexpr u8 kIdle = 0, kRolling = 1, kScared = 2, kUnrolling = 3;
constexpr std::string_view kStateNames[] = {"idle", "rolling", "scared", "unrolling"};
constexpr i32 kRollingTicks = 10, kUnrollingTicks = 30, kScaredTicks = 50;  // animationDuration()

}  // namespace

// Entity.playSound(sound, volume, pitch): where it is, by its kind's source - unless it is silent.
void Game::mob_play_sound(u32 row, u32 sound, float volume, float pitch) {
    const entity::Cold* cold = ents_.cold(row);
    if (cold && (cold->bits & entity::cold::kSilent)) return;
    play_sound(sound, gp::kEntity[ents_.type[row]].sound_source, ents_.x[row], ents_.y[row], ents_.z[row], volume, pitch);
}

// Armadillo.switchToState: "entityData.set(ARMADILLO_STATE, state)" - and of a state that is another
// (onSyncedDataUpdated) "inStateTicks = 0".
void Game::set_armadillo_state(u32 row, u32 state) {
    if (ents_.state(row) == state) return;
    ents_.set_state(row, static_cast<u8>(state), ed::armadillo::kArmadilloState);
    const u32 slot = ents_.slot[row];
    if (ai::Mind* m = mind_of(slot)) own<ArmadilloOwn>(*m, mobs::kClassArmadillo).in_state_ticks = 0;
    wake(slot);
}

// Armadillo.canStayRolledUp: "!isPanicking() && !isInLiquid() && !isLeashed() && !isPassenger() && !isVehicle()"
bool Game::armadillo_can_stay_rolled_up(u32 row) const {
    const phys::Body& body = movers_[ents_.slot[row]].body;
    return !panicking(row) && !body.in_water && !(!body.first_tick && body.lava_height > 0) && !leashed(row) &&
           !ents_.mounted(row);
}

// Armadillo.rollUp: it stops where it is (Mob.stopInPlace), its love is over, and it begins to roll.
void Game::armadillo_roll_up(u32 row) {
    if (ents_.state(row) != kIdle) return;
    if (ai::Mind* m = mind_of(ents_.slot[row])) {
        ai::nav_stop(m->nav, path_pool_);
        m->steer.xxa = 0.0f, m->steer.yya = 0.0f, m->steer.zza = 0.0f, m->steer.speed = 0.0f;  // setXxa, setYya, setSpeed
    }
    ents_.vx[row] = 0.0, ents_.vy[row] = 0.0, ents_.vz[row] = 0.0;
    still_turning(ents_.slot[row]);
    reset_love(row);
    game_event_of(events::kEntityAction, row);
    make_sound(row, gen::sound::kEntityArmadilloRoll);
    set_armadillo_state(row, kRolling);
}

// Armadillo.rollOut
void Game::armadillo_roll_out(u32 row) {
    if (ents_.state(row) == kIdle) return;
    game_event_of(events::kEntityAction, row);
    make_sound(row, gen::sound::kEntityArmadilloUnrollFinish);
    set_armadillo_state(row, kIdle);
}

// Armadillo.isScaredBy(entity): within seven blocks of its box, and two up and down - whatever is undead, whoever
// hurt it last, and a player who sprints (or rides).
bool Game::armadillo_scared_by(u32 row, u32 who) {
    world::Aabb box = box_of(row);
    box.min[0] -= 7.0, box.min[1] -= 2.0, box.min[2] -= 7.0, box.max[0] += 7.0, box.max[1] += 2.0, box.max[2] += 7.0;
    if (!world::intersects(box, box_of(who))) return false;
    if (dmg::kEntity[ents_.type[who]].flags & dmg::kUndead) return true;
    if (last_hurt_by_mob(row) == who) return true;
    if (who >= players_.size() || players_[who].spectator()) return false;
    return ((ents_.shared_flags[who] >> entity::shared_flag::kSprinting) & 1) != 0 || is_passenger(who);
}

// MobSensor.doTick, as SensorType.ARMADILLO_SCARE_DETECTED makes it (every five ticks; Armadillo::isScaredBy,
// Armadillo::canStayRolledUp, DANGER_DETECTED_RECENTLY, 80): one that could not stay rolled up forgets the danger;
// else, with any of the living about it that scares it, there was danger - for eighty ticks from now.
void Behaviors::sense_armadillo_scare(T& t) {
    Game& g = t.g;
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    if (!g.armadillo_can_stay_rolled_up(t.row)) return ai::erase_memory(b, d, mobs::kMemoryDangerDetectedRecently);
    const ai::Memory* near = ai::memory_of(b, d, mobs::kMemoryNearestLivingEntities);
    if (!near) return;
    const ai::EntityList& list = near->v.list;
    for (u32 i = 0; i < list.count; ++i) {
        const u32 who = g.ents_.resolve(list.items[i]);
        if (who == entity::kNone || !g.armadillo_scared_by(t.row, who)) continue;
        ai::set_flag(b, d, mobs::kMemoryDangerDetectedRecently, true, 80);
        return;
    }
}

// ---------------------------------------------------------------------------- ArmadilloAi's own behaviours

// ArmadilloAi.ArmadilloPanic.start: "armadillo.rollOut(); super.start(...)"
void Behaviors::armadillo_panic_start(T& t, const Row& row, void* state) {
    t.g.armadillo_roll_out(t.row);
    panic_start(t, row, state);
}

// ArmadilloAi's MoveToTargetSink: one that hides does not set out.
bool Behaviors::armadillo_move_can_start(T& t, const Row& row, void* state) {
    if (t.g.ents_.state(t.row) != kIdle) return false;
    return move_sink_can_start(t, row, state);
}

// ArmadilloBallUp.checkExtraStartConditions: "body.onGround() && !body.isInLiquid()"
bool Behaviors::ball_up_can_start(T& t, const Row&, void*) { return t.self.on_ground && !t.self.in_water && !t.self.in_lava; }

void Behaviors::ball_up_start(T& t, const Row&, void*) { t.g.armadillo_roll_up(t.row); }

// canStillUse: "body.getState().isThreatened()" - every state but the idle one.
bool Behaviors::ball_up_can_still_use(T& t, const Row&, void*) { return t.g.ents_.state(t.row) != kIdle; }

// tick: rolled for longer than its rolling takes, it is scared - and lands. Scared, it peeks now and then while
// the danger is fresh - by a timer that is drawn again whenever the danger comes or goes - and begins to unroll
// when the danger has less than thirty ticks left; unrolling, it is scared again by danger that has more.
// (What is left of a memory that is not there is forever: Brain.getTimeUntilExpiry.)
void Behaviors::ball_up_tick(T& t, const Row&, void* state) {
    BallUpState& s = *static_cast<BallUpState*>(state);
    Game& g = t.g;
    if (s.next_peek > 0) --s.next_peek;
    const ArmadilloOwn& own_state = own<ArmadilloOwn>(t.mind, mobs::kClassArmadillo);
    const u32 now = g.ents_.state(t.row);
    if (now == kRolling && own_state.in_state_ticks > kRollingTicks) {  // shouldSwitchToScaredState
        g.set_armadillo_state(t.row, kScared);
        if (t.self.on_ground) g.mob_play_sound(t.row, gen::sound::kEntityArmadilloLand, 1.0f, 1.0f);
        return;
    }
    const i64 danger = ai::time_until_expiry(*t.brain, *t.def, mobs::kMemoryDangerDetectedRecently);
    const bool around = danger > 75;
    // pickNextPeekTimer: "SCARED.animationDuration() + body.getRandom().nextIntBetweenInclusive(100, 400)"
    const auto pick = [&] { return kScaredTicks + static_cast<i32>(t.next_int(301)) + 100; };
    if (around != s.danger_was_around) s.next_peek = pick();
    s.danger_was_around = around;
    if (now == kScared) {
        if (s.next_peek == 0 && t.self.on_ground && around) {
            g.entity_event(t.row, 64);
            s.next_peek = pick();
        }
        if (danger < kUnrollingTicks) {
            g.mob_play_sound(t.row, gen::sound::kEntityArmadilloUnrollStart, 1.0f, 1.0f);
            g.set_armadillo_state(t.row, kUnrolling);
        }
    } else if (now == kUnrolling && danger > kUnrollingTicks) {
        g.set_armadillo_state(t.row, kScared);
    }
}

// stop: "if (!body.canStayRolledUp()) body.rollOut()"
void Behaviors::ball_up_stop(T& t, const Row&, void*) {
    if (!t.g.armadillo_can_stay_rolled_up(t.row)) t.g.armadillo_roll_out(t.row);
}

// The one-shot of its core activity (ArmadilloAi.ARMADILLO_ROLLING_OUT), with no danger remembered: "if
// (body.isScared()) { body.rollOut(); return true; } return false".
bool Behaviors::roll_out_trigger(T& t, const Row&, void*) {
    if (t.g.ents_.state(t.row) == kIdle) return false;
    t.g.armadillo_roll_out(t.row);
    return true;
}

// ---------------------------------------------------------------------------- its step, its hurts, a brush

// Armadillo's constructor: "getNavigation().setCanFloat(true); scuteTime = pickNextScuteDropTime()".
void Game::armadillo_made(ai::Mind& m) {
    m.nav.can_float = true;
    m.steer.floats = true;
    own<ArmadilloOwn>(m, mobs::kClassArmadillo).scute_time = static_cast<i32>(random_int(6000)) + 6000;
}

// customServerAiStep, behind "getBrain().tick(level, this)": ArmadilloAi.updateActivity - PANIC while danger is
// remembered, else IDLE - and "if (isAlive() && --scuteTime <= 0 && shouldDropLoot(level))" it sheds a scute and
// draws when the next comes. (A young one sheds none, and its count goes on down: the tick it is grown, it sheds.)
void Game::armadillo_step(MobTick& t) {
    ai::set_active_to_first_valid(*t.brain, *t.def, {t.def->type->update, t.def->type->update_count});
    ArmadilloOwn& a = own<ArmadilloOwn>(t.mind, mobs::kClassArmadillo);
    if ((a.scute_time = java_sub(a.scute_time, 1)) > 0) return;
    if (Behaviors::is_baby(*this, t.row)) return;  // shouldDropLoot: "!isBaby() && mob_drops" (the rule as it is made)
    const u32 slot = t.slot;
    const double x = t.self.x, y = t.self.y, z = t.self.z;
    loot::Drop drops[loot::kMaxDrops];
    const u32 n = mob_loot(t.row, gen::loot::kArmadilloShed, nullptr, drops);
    bool any = false;
    for (u32 i = 0; i < n; ++i) {
        if (drops[i].count <= 0) continue;
        any = true;
        const ItemStack stack = loot::stack_of(drops[i]);  // "this::spawnAtLocation"
        spawn_item(stack.with_count(static_cast<u32>(drops[i].count)), x, y, z, 10);
    }
    if (UNLIKELY((t.row = ents_.by_slot(slot)) == kNone)) return;
    // "playSound(SoundEvents.ARMADILLO_SCUTE_DROP, 1.0f, (random.nextFloat() - random.nextFloat()) * 0.2f + 1.0f)"
    if (any) {
        const float pitch = (random_float() - random_float()) * 0.2f + 1.0f;
        mob_play_sound(t.row, gen::sound::kEntityArmadilloScuteDrop, 1.0f, pitch);
        game_event_of(events::kEntityPlace, t.row);
    }
    a.scute_time = static_cast<i32>(random_int(6000)) + 6000;
}

// Armadillo.tick, behind LivingEntity's: one that hides keeps its head where its body is - its body does not turn
// (its BodyRotationControl.clientTick does nothing), and "clampHeadRotationToBody()" with a getMaxHeadYRot of
// nought - and "++inStateTicks". True: its body's rotation is done.
bool Game::armadillo_tail(u32 row, ai::Mind& m, ai::Self& self) {
    const bool scared = ents_.state(row) != kIdle;
    if (scared) {
        const float delta = ai::wrap_degrees(m.body_yaw - self.head_yaw);
        self.head_yaw = self.head_yaw + delta - ai::clamp_f(delta, -0.0f, 0.0f);
    }
    ++own<ArmadilloOwn>(m, mobs::kClassArmadillo).in_state_ticks;
    return scared;
}

// Armadillo.hurtServer: one that hides takes "(damage - 1) / 2" of a hit.
float Game::armadillo_damage(u32 row, float damage) const { return ents_.state(row) != kIdle ? (damage - 1.0f) / 2.0f : damage; }

// Armadillo.actuallyHurt, behind LivingEntity's: hurt by something alive, there was danger - and it rolls up, if
// it could stay so; hurt by what it panics of (#panic_environmental_causes), it rolls out.
void Game::armadillo_hurt(u32 row, const DamageSource& source) {
    if (no_ai(row) || dead_or_dying(row)) return;
    ai::Mind* mind = mind_of(ents_.slot[row]);
    ai::Brain* b = mind ? brain_of(*mind) : nullptr;
    if (!b) return;
    const u32 by = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    if (by != kNone && living(by)) {
        ai::set_flag(*b, brain_def(b->def), mobs::kMemoryDangerDetectedRecently, true, 80);
        if (armadillo_can_stay_rolled_up(row)) armadillo_roll_up(row);
    } else if (source.is(dmg::kTagPanicEnvironmentalCauses)) {
        armadillo_roll_out(row);
    }
}

// Armadillo.brushOffScute, of a grown one: what the table of it gives lies where it stands, and it is heard. False: a young one.
bool Game::brush_off_scute(u32 row, const ItemStack& tool) {
    if (Behaviors::is_baby(*this, row)) return false;
    const u32 slot = ents_.slot[row];
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    loot::Drop drops[loot::kMaxDrops];
    const u32 n = mob_loot(row, gen::loot::kArmadilloBrush, &tool, drops);
    for (u32 i = 0; i < n; ++i) {
        if (drops[i].count <= 0) continue;
        const ItemStack stack = loot::stack_of(drops[i]);
        spawn_item(stack.with_count(static_cast<u32>(drops[i].count)), x, y, z, 10);
    }
    if ((row = ents_.by_slot(slot)) != kNone) mob_play_sound(row, gen::sound::kEntityArmadilloBrush, 1.0f, 1.0f);
    if (row != kNone) game_event_of(events::kEntityInteract, row);
    return true;
}

// DispenseItemBehavior.bootStrap's of a brush: the first grown one of those that stand in the block loses a scute. False: none.
bool Game::brush_armadillo(BlockPos at, const ItemStack& tool) {
    std::vector<u32> there;
    living_in_block(at, there);
    for (const u32 slot : there)
        if (const u32 row = ents_.by_slot(slot); row != kNone && ents_.type[row] == proto::gen::entity_type::kArmadillo)
            if (brush_off_scute(row, tool)) return true;
    return false;
}

// Armadillo.mobInteract, before Animal's: a brush takes a scute off a grown one and wears by sixteen; one that hides takes
// nothing from a hand. kPass: Animal's is asked.
Game::Used Game::armadillo_interact(u32 pi, u32 row, u32 hand, const ItemStack& held) {
    if (!held.empty() && held.item() == it::kBrush && brush_off_scute(row, held)) {
        hurt_and_break(pi, hand, 16);
        return Used::kSuccess;
    }
    return ents_.state(row) != kIdle ? Used::kFail : Used::kPass;
}

// ---------------------------------------------------------------------------- its tag

// Armadillo.addAdditionalSaveData: "state" (ArmadilloState.CODEC: its name), "scute_time". `all`: every key, as
// `/data get` shows them; else what a chunk's bytes need.
void Game::write_armadillo_tag(u32 row, nbt::Writer& w, bool all) const {
    const ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassArmadillo)) return;
    if (const u32 state = ents_.state(row); all || state != kIdle) w.put_string("state", kStateNames[state & 3]);
    w.put_int("scute_time", own<ArmadilloOwn>(*m, mobs::kClassArmadillo).scute_time);
}

// ...readAdditionalSaveData: the state by its name (kNoState: none of them - which reads as idle).
u32 Game::armadillo_state_named(std::string_view name) {
    for (u32 i = 0; i < std::size(kStateNames); ++i)
        if (kStateNames[i] == name) return i;
    return kIdle;
}

// ...once the entity is what the tag says: "switchToState(...)" - shown, and its count from nought - and the scute's time.
void Game::armadillo_loaded(u32 row, bool has_scute_time, i32 scute_time) {
    ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassArmadillo)) return;
    ArmadilloOwn& a = own<ArmadilloOwn>(*m, mobs::kClassArmadillo);
    if (ents_.state(row) != kIdle) {
        ents_.dirty[row] |= 1u << ed::armadillo::kArmadilloState;
        a.in_state_ticks = 0;
    }
    if (has_scute_time) a.scute_time = scute_time;
}

}  // namespace server
