// SPDX-License-Identifier: GPL-3.0-or-later
// A guardian and an elder guardian (docs/conventions/mob-ai.md, "A class's hooks"): what keeps a monument, swims in a way of its
// own, looks at whom it is after until its beam burns them, and pricks whoever hits it while it hangs still. The elder tires the
// arms of everybody about it, once a minute, and has a home.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Guardian (aiStep, getWalkTargetValue, hurtServer, getAmbientSound, isMoving), Guardian.GuardianAttackGoal,
//     GuardianAttackSelector, GuardianMoveControl
//   ElderGuardian (its constructor, customServerAiStep), MobEffectUtil.addEffectToPlayersAround
// and elsewhere: travelInWater (gen_physics.WATER_TRAVEL, phys), its goals that others have too (goals_idle.cpp,
// goals_target.cpp; the rows are tools/mcgen/mobs/guardians.py's), checkGuardianSpawnRules and checkSpawnObstruction
// (spawn_rules.cpp), getHurtSound and getDeathSound (gen_damage).
//
// What its client does by itself, and nobody is told: its tail, its spikes, its bubbles, the beam, and the sound of its flop.
#include "ai/control.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/guardians.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace cold = entity::cold;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace flag = entity::flag;
namespace fx = proto::gen::effect;

namespace {

constexpr u32 kNone = entity::kNone;

// ElderGuardian: EFFECT_INTERVAL, EFFECT_DISPLAY_LIMIT, EFFECT_DURATION, EFFECT_AMPLIFIER, EFFECT_RADIUS; "setHomeTo(.., 16)"
constexpr i32 kEffectInterval = 1200, kEffectDisplayLimit = 1200, kEffectDuration = 6000;
constexpr u8 kEffectAmplifier = 2;
constexpr double kEffectRadius = 50.0;
constexpr i32 kHomeRadius = 16;

// The field of a GuardianAttackGoal.
struct GuardianAttackState {
    i32 attack_time;  // attackTime: from ten below nought up; at nought the beam is there
};

}  // namespace

struct Guardians;
template <>
struct ClassCode<Guardians> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    static bool elder(const ai::Mind& m) { return is_a(m, mobs::kClassElderGuardian); }
    static i32 attack_duration(const ai::Mind& m) { return elder(m) ? 60 : 80; }  // getAttackDuration
    static bool moving(const Game& g, u32 row) { return g.ents_.shown(row, ed::guardian::kIdMoving) != 0; }
    static void set_moving(Game& g, u32 row, bool on) { g.ents_.set_shown(row, ed::guardian::kIdMoving, on); }
    // setActiveAttackTarget: whom its beam goes to, by the id of the entity; 0: nobody.
    static void set_beam(Game& g, u32 row, i32 id) { g.ents_.set_shown(row, ed::guardian::kIdAttackTarget, id); }
    static bool beam_on(const Game& g, u32 row) {
        return g.ents_.shown(row, ed::guardian::kIdAttackTarget) != 0;
    }  // hasActiveAttackTarget
    // "this.randomStrollGoal.trigger()": its next look finds somewhere to go, without a draw.
    static void trigger_stroll(ai::Mind& m) {
        static_cast<StrollState*>(goal_state(m, mobs::kGoalRandomStroll))->force_trigger = true;
    }
    // "tickCount + getId()", which Java counts round past the last int.
    static i32 id_count(const T& t) {
        return static_cast<i32>(static_cast<u32>(t.g.tick_count_in_turn(t.slot)) + static_cast<u32>(t.g.ents_.net_id(t.row)));
    }
    static double distance_sqr(const T& t, u32 to) {
        const double dx = t.self.x - t.g.ents_.x[to], dy = t.self.y - t.g.ents_.y[to], dz = t.self.z - t.g.ents_.z[to];
        return dx * dx + dy * dy + dz * dz;
    }

    // ------------------------------------------------------------------------ its tick

    // Guardian.aiStep, ahead of Monster's: in water it has all its air; on the ground out of it it is thrown half a block a tick
    // up and any way, turned as chance has it ("setDeltaMovement(getDeltaMovement().add((random.nextFloat() * 2 - 1) * 0.4f, 0.5,
    // ...)); setYRot(random.nextFloat() * 360); setOnGround(false); needsSync = true"); and while its beam is on somebody its
    // body is turned where its head is.
    static void acts(Game& g, u32 row, phys::Motion& m, phys::Body& b) {
        if (UNLIKELY(!g.alive(row))) return;
        if (LIKELY(b.in_water)) {
            g.ents_.set_air(row, 300);
        } else if (b.on_ground) {
            const float x = (g.random_float() * 2.0f - 1.0f) * 0.4f;
            const float z = (g.random_float() * 2.0f - 1.0f) * 0.4f;
            m.vel[0] = m.vel[0] + static_cast<double>(x);
            m.vel[1] = m.vel[1] + 0.5;
            m.vel[2] = m.vel[2] + static_cast<double>(z);
            g.ents_.yaw[row] = g.random_float() * 360.0f;
            b.on_ground = false;
            g.ents_.flags[row] |= flag::kNeedsSync;
        }
        if (UNLIKELY(beam_on(g, row))) g.ents_.yaw[row] = g.ents_.head_yaw[row];
    }

    // (One whose beam is on somebody does not rest: `acts` turns it with every tick.)
    static bool after(Game& g, u32, u32 row, ai::Mind&) { return beam_on(g, row); }

    // GuardianMoveControl.tick, and setMoving: guardians.hpp.
    static void move_control(T& t) {
        Game& g = t.g;
        double vel[3] = {g.ents_.vx[t.row], g.ents_.vy[t.row], g.ents_.vz[t.row]};
        set_moving(g, t.row, guardians::move_control(t.mind, t.self, t.way().nav, id_count(t), vel));
        g.ents_.vx[t.row] = vel[0], g.ents_.vy[t.row] = vel[1], g.ents_.vz[t.row] = vel[2];
    }

    // travelInWater: "if (!isMoving() && getTarget() == null)" it sinks (getTarget: Game::swims_on).
    static void swims(const Game& g, u32 row, const ai::Mind&, phys::Body& b) { b.keeps_up |= moving(g, row); }

    // ElderGuardian.customServerAiStep: once a minute the arms of everybody about it tire; and where it finds itself without a
    // home that is where it is.
    static void step(T& t) {
        Game& g = t.g;
        if (UNLIKELY(id_count(t) % kEffectInterval == 0)) tire(t);
        if (UNLIKELY(g.ents_.homes.find(t.slot) == nullptr)) {
            entity::Home& home = g.ents_.homes.make(t.slot);
            home.at[0] = floor_int(t.self.x), home.at[1] = floor_int(t.self.y), home.at[2] = floor_int(t.self.z);
            home.radius = kHomeRadius;
        }
    }

    // MobEffectUtil.addEffectToPlayersAround(level, this, position(), 50.0, new MobEffectInstance(MINING_FATIGUE, 6000, 2),
    // 1200): of who is in survival or on an adventure, nearer than that and none of its own side, whoever has none of it, or
    // less, or not a minute of it - and each is told, for what it sees and hears of it (GUARDIAN_ELDER_EFFECT: with the sound,
    // unless the elder is silent).
    static void tire(T& t) {
        Game& g = t.g;
        const cb::GameEvent told{cb::GameEvent::kGuardianElderEffect, g.silent(t.row) ? 0.0f : 1.0f};
        for (u32 pi = 0; pi < g.players_.size(); ++pi) {
            const GameType mode = g.players_[pi].mode;  // gameMode.isSurvival()
            if ((mode != GameType::kSurvival && mode != GameType::kAdventure) || (g.ents_.flags[pi] & flag::kGone)) continue;
            if (!(distance_sqr(t, pi) < kEffectRadius * kEffectRadius) || g.allied(t.row, pi)) continue;
            if (const entity::Active* has = g.ents_.effects.get(g.ents_.slot[pi], fx::kMiningFatigue);
                has && has->now.amplifier >= kEffectAmplifier && !has->now.ends_within(kEffectDisplayLimit - 1))
                continue;
            g.add_effect(pi, entity::Effect{kEffectDuration, static_cast<u8>(fx::kMiningFatigue), kEffectAmplifier}, t.slot);
            g.send(pi, told);
        }
    }

    // ------------------------------------------------------------------------ what it is

    // ElderGuardian's constructor: "setPersistenceRequired()". (A tag that does not say so takes it away again: Mob's reader.)
    static void elder_made(Game& g, ai::Mind& m) {
        g.ents_.make_cold(g.ents_.by_slot(m.slot)).bits |= static_cast<u16>(cold::kPersistent);
    }

    // getAmbientSound: "isInWater() ? GUARDIAN_AMBIENT : GUARDIAN_AMBIENT_LAND" - the second is the type's row.
    static u32 ambient(Game& g, u32 row, const ai::Mind& m, u32 sound) {
        if (!g.movers_[g.ents_.slot[row]].body.in_water) return sound;
        return elder(m) ? gen::sound::kEntityElderGuardianAmbient : gen::sound::kEntityGuardianAmbient;
    }

    // Guardian.getWalkTargetValue: water is ten, and the light there on top; anything else what it is to a Monster.
    static float walk_value(const T& t, BlockPos pos) {
        if (world::holds_water(t.g.world_.block(pos.x, pos.y, pos.z))) return 10.0f + (t.g.light_magic(pos) - 0.5f);
        return t.g.walk_target_value(t.type.walk_value, pos);
    }

    // Guardian.hurtServer: whoever hits it with their own hands while it is not moving is pricked - "if (!isMoving() &&
    // !source.is(AVOIDS_GUARDIAN_THORNS) && !source.is(THORNS) && source.getDirectEntity() instanceof LivingEntity cause)
    // cause.hurtServer(level, damageSources().thorns(this), 2.0f)" -, whatever then comes of the hit; and it wants to be
    // elsewhere.
    static bool hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
        const entity::Handle self = g.ents_.handle(row);
        if (!moving(g, row) && !source.is(dmg::kTagAvoidsGuardianThorns) && source.type != dmg::kThorns &&
            source.direct != entity::kNoEntity) {
            if (const u32 by = g.ents_.by_slot(source.direct); by != kNone && g.living(by)) {
                entity::DamageSource thorns;
                thorns.type = dmg::kThorns;
                thorns.cause = thorns.direct = g.ents_.slot[row];
                g.hurt(by, thorns, 2.0f);
                if (UNLIKELY((row = g.ents_.resolve(self)) == kNone)) return false;
            }
        }
        if (ai::Mind* m = g.mind_of(g.ents_.slot[row])) trigger_stroll(*m);
        return g.hurt_living(row, source, damage);
    }

    // ------------------------------------------------------------------------ whom it is after, and its beam

    // GuardianAttackSelector.test: of a player, a squid, an axolotl (the row's types) one that is more than three blocks off.
    static bool prey(const T& t, u32 who) { return distance_sqr(t, who) > 9.0; }

    // "getTarget() != null && getTarget().isAlive()"
    static bool attack_can_use(T& t, const Row&, void*) { return t.g.target_of(t.row, t.mind) != kNone; }

    // "super.canContinueToUse() && (elder || getTarget() != null && distanceToSqr(getTarget()) > 9.0)": who gets that near a
    // guardian is let go of; an elder's beam stays on them.
    static bool attack_can_continue(T& t, const Row&, void*) {
        const u32 target = t.g.target_of(t.row, t.mind);
        return target != kNone && (elder(t.mind) || distance_sqr(t, target) > 9.0);
    }

    // "getLookControl().setLookAt(target, 90.0f, 90.0f)": its eyes.
    static void look_at(T& t, u32 target) {
        const Game& g = t.g;
        ai::set_look_at(t.mind, g.ents_.x[target], g.ents_.y[target] + static_cast<double>(g.size_of(target).eyes),
                        g.ents_.z[target], 90.0f, 90.0f);
    }

    static void attack_start(T& t, const Row&, void* state) {
        static_cast<GuardianAttackState*>(state)->attack_time = -10;
        ai::nav_stop(t.way().nav, t.env.pool);
        if (const u32 target = t.g.target_of(t.row, t.mind); target != kNone) look_at(t, target);
        t.g.ents_.flags[t.row] |= flag::kNeedsSync;
    }

    static void attack_stop(T& t, const Row&, void*) {
        set_beam(t.g, t.row, 0);
        t.g.set_target(t.row, t.mind, kNone);
        trigger_stroll(t.mind);
    }

    // GuardianAttackGoal.tick: it stays where it is and looks at them; ten ticks on its beam is on them, and heard (event 21);
    // four seconds later - an elder's three - it burns: by magic, one, two more on hard and two more of an elder, and a blow like
    // any mob's right behind that. Then, and where it no longer sees them, it is after nobody.
    static void attack_tick(T& t, const Row&, void* state) {
        GuardianAttackState& s = *static_cast<GuardianAttackState*>(state);
        Game& g = t.g;
        const u32 target = g.target_of(t.row, t.mind);
        if (target == kNone) return;
        ai::nav_stop(t.way().nav, t.env.pool);
        look_at(t, target);
        // (LivingEntity.hasLineOfSight, not its Sensing's: which its target's goal asked in this same tick, of the same two
        // places.)
        if (!g.sees(t, target)) {
            g.set_target(t.row, t.mind, kNone);
            return;
        }
        ++s.attack_time;
        if (s.attack_time == 0) {
            set_beam(g, t.row, g.ents_.net_id(target));
            if (!g.silent(t.row)) g.entity_event(t.row, 21);
        } else if (s.attack_time >= attack_duration(t.mind)) {
            float magic = 1.0f;
            if (g.difficulty_ == Difficulty::kHard) magic += 2.0f;
            if (elder(t.mind)) magic += 2.0f;
            const entity::Handle victim = g.ents_.handle(target);
            entity::DamageSource source;  // "damageSources().indirectMagic(guardian, guardian)"
            source.type = dmg::kIndirectMagic;
            source.cause = source.direct = t.slot;
            g.hurt(target, source, magic);
            // (A hit makes and removes entities: both rows again.)
            if (UNLIKELY((t.row = g.ents_.by_slot(t.slot)) == kNone)) return;
            if (const u32 still = g.ents_.resolve(victim); still != kNone) g.mob_attack(t, still);  // doHurtTarget
            if (UNLIKELY(t.row == kNone)) return;
            g.set_target(t.row, t.mind, kNone);
        }
    }
};

using Code = ClassCode<Guardians>;

bool kSelectFnGuardianPrey(const Game::MobTick& t, u32 who) { return Code::prey(t, who); }

constinit const GoalOps kGoalOpsGuardianAttack = {.can_use = Code::attack_can_use,
                                                  .can_continue = Code::attack_can_continue,
                                                  .start = Code::attack_start,
                                                  .stop = Code::attack_stop,
                                                  .tick = Code::attack_tick,
                                                  .state_size = sizeof(GuardianAttackState)};

constinit const ClassHooks kHooksGuardian = {.acts = Code::acts,
                                             .move_control = Code::move_control,
                                             .after = Code::after,
                                             .swims = Code::swims,
                                             .ambient = Code::ambient,
                                             .hurt = Code::hurt,
                                             .walk_value = Code::walk_value};

constinit const ClassHooks kHooksElderGuardian = {.step = Code::step, .made = Code::elder_made};

}  // namespace server
