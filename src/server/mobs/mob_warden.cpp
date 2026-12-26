// SPDX-License-Identifier: GPL-3.0-or-later
// The warden (net.minecraft.world.entity.monster.warden.Warden, WardenAi, 26.3): a monster with a Brain that sees nobody. It
// hears what is done within sixteen blocks of it, sniffs for who is about, notices whom it bumps into and who hurts it, and is
// the angrier at each for it (warden_anger.hpp); at whom it is angry enough it roars, then goes for them, and strikes - or, where
// it can not reach them, shrieks through whatever is between. Left alone for a minute it digs itself in again. Its brain's rows
// are tools/mcgen/mobs/warden.py's; what is its class's own is here, each function named for the method it follows:
//   Warden.canTargetEntity, increaseAngerAt, getEntityAngryAt, playListeningSound, setAttackTarget
//   AngerManagement.tick            what it asks of a level: who has that UUID, and whether that one is a suspect still
//   Warden.VibrationUser            what it makes of what it hears (how that comes to it: server/vibrations.cpp)
//   WardenEntitySensor              the nearest it may be after, a player before anybody else
//   Emerging, Digging, ForceUnmount it comes up, and goes
//   TryToSniff, Sniffing            it smells whoever is within six blocks
//   SetRoarTarget, Roar             it is angry, and lets that be known
//   SonicBoom                       it shrieks at one it is after: no wall, no armor and no shield is any use
//   Warden.tick, customServerAiStep, finalizeSpawn, hurtServer, doHurtTarget, doPush, its size, its sounds, its tag
// Who makes one: a sculk shrieker (server/blocks/sculk_shriekers.cpp), an egg, a command.
//
// What is NOT here:
//   * its heart, its tendrils, the dust it digs up: its client's (CLIENT_ANGER_LEVEL and its pose are what that goes by).
#include <cmath>

#include "server/mobs/behaviors.hpp"
#include "server/mobs/class_hooks.hpp"

#include "ai/control.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;
namespace pose = proto::gen::pose;
using gen::sound::kEntityWardenAgitated;

namespace {

constexpr u32 kNone = entity::kNone;

// Warden
constexpr i32 kDefaultAnger = 35, kProjectileAnger = 10, kHurtAnger = kAngryFrom + 20;  // DEFAULT_ANGER, ..., ON_HURT_ANGER_BOOST
constexpr i64 kVibrationCooldown = 40;                                                  // VIBRATION_COOLDOWN_TICKS
constexpr i64 kRecentProjectile = 100;                                                  // RECENT_PROJECTILE_TICK_THRESHOLD
constexpr double kProjectileWithin = 30.0;                                              // PROJECTILE_ANGER_DISTANCE
constexpr i64 kTouchCooldown = 20;                                                      // TOUCH_COOLDOWN_TICKS
constexpr i64 kBoomAfterTarget = 200;                                                   // TIME_TO_USE_MELEE_UNTIL_SONIC_BOOM
constexpr i64 kDarknessEvery = 120;                                                     // DARKNESS_INTERVAL
constexpr double kDarknessRadius = 20.0;                                                // DARKNESS_RADIUS
constexpr u64 kAngerEvery = 20;                                                         // ANGERMANAGEMENT_TICK_DELAY
constexpr float kDisablesFor = 5.0f;                                                    // getSecondsToDisableBlocking
constexpr u8 kEventAttack = 4, kEventTendrils = 61, kEventBoom = 62;                    // handleEntityEvent
// WardenAi
constexpr i64 kDigCooldown = 1200;                  // DIGGING_COOLDOWN
constexpr i64 kDisturbedFor = 100;                  // DISTURBANCE_LOCATION_EXPIRY_TIME
constexpr i64 kEmergeTicks = 134;                   // EMERGE_DURATION, "Mth.ceil(133.59999f)"
constexpr i64 kRoarTicks = 84;                      // ROAR_DURATION
constexpr i64 kSilentRoar = 25;                     // Roar.TICKS_BEFORE_PLAYING_ROAR_SOUND
constexpr i32 kRoarAnger = 20;                      // Roar.ROAR_ANGER_INCREASE
constexpr double kSmellsXz = 6.0, kSmellsY = 20.0;  // Sniffing.ANGER_FROM_SNIFFING_MAX_DISTANCE_XZ, _Y
// SonicBoom
constexpr double kBoomXz = 15.0, kBoomY = 20.0;    // DISTANCE_XZ, DISTANCE_Y
constexpr i64 kBoomTicks = 60, kBoomCharges = 34;  // DURATION, TICKS_BEFORE_PLAYING_SOUND
constexpr i64 kBoomCooldown = 40;                  // COOLDOWN
constexpr float kBoomDamage = 10.0f;
constexpr double kBoomAway = 2.5, kBoomUp = 0.5;  // KNOCKBACK_HORIZONTAL, KNOCKBACK_VERTICAL

// Entity.closerThan(entity, distance), and (entity, distanceXZ, distanceY)
bool closer_than(const entity::Store& e, u32 row, u32 other, double distance) {
    const double dx = e.x[other] - e.x[row], dy = e.y[other] - e.y[row], dz = e.z[other] - e.z[row];
    return dx * dx + dy * dy + dz * dz < distance * distance;
}
bool closer_than(const entity::Store& e, u32 row, u32 other, double xz, double y) {
    const double dx = e.x[other] - e.x[row], dy = e.y[other] - e.y[row], dz = e.z[other] - e.z[row];
    return dx * dx + dz * dz < xz * xz && dy * dy < y * y;
}

}  // namespace

struct Warden;
template <>
struct ClassCode<Warden> {
    using T = Game::MobTick;
    using Row = mobs::BehaviorRow;

    // ---- its memory, in a thought and out of one
    static WardenOwn& own_of(ai::Mind& m) { return own<WardenOwn>(m, mobs::kClassWarden); }
    static const WardenOwn& own_of(const ai::Mind& m) { return own_of(const_cast<ai::Mind&>(m)); }
    static const ai::Memory* memory(const ai::Mind& m, u32 which) {
        const ai::Brain& b = *brain_of(m);
        return ai::memory_of(b, brain_def(b.def), which);
    }
    static bool has(const ai::Mind& m, u32 which) { return memory(m, which) != nullptr; }
    static void forget(ai::Mind& m, u32 which) {
        ai::Brain& b = *brain_of(m);
        ai::erase_memory(b, brain_def(b.def), which);
    }
    static ai::Memory* remember(ai::Mind& m, u32 which, i64 ticks = ai::kNeverExpires) {
        ai::Brain& b = *brain_of(m);
        return ai::set_memory(b, brain_def(b.def), which, ticks);
    }
    static void remember_entity(ai::Mind& m, u32 which, u64 whom) {
        if (ai::Memory* slot = remember(m, which)) slot->v.entity = whom;
    }
    // Whom a memory is of, where that one is still in the level. kNone: nobody.
    static u32 remembered(const Game& g, const ai::Mind& m, u32 which) {
        const ai::Memory* it = memory(m, which);
        return it ? g.ents_.resolve(it->v.entity) : kNone;
    }

    // ---- what it is at, and what is heard of it
    static u8 pose_of(const Game& g, u32 row) { return g.ents_.pose[row]; }
    static bool digs_or_emerges(const Game& g, u32 row) {  // isDiggingOrEmerging
        return pose_of(g, row) == pose::kDigging || pose_of(g, row) == pose::kEmerging;
    }
    static void stands_up(T& t, u8 from) {  // "if (body.hasPose(from)) body.setPose(Pose.STANDING)"
        if (pose_of(t.g, t.row) == from) Behaviors::set_pose(t, pose::kStanding);
    }
    // LivingEntity.getVoicePitch, of one that is no baby
    static float voice(Game& g) {
        const float up = g.random_float();
        return (up - g.random_float()) * 0.2f + 1.0f;
    }
    // getActiveAnger: at whom it is after, or, after nobody, at whom it is angriest at; getAngerLevel.
    static i32 active_anger(const Game& g, u32 row, const ai::Mind& m) { return own_of(m).anger.active(target(g, row, m)); }
    static AngerLevel level_of(const Game& g, u32 row, const ai::Mind& m) { return anger_level(active_anger(g, row, m)); }
    static void show_anger(Game& g, u32 row, const ai::Mind& m) {  // syncClientAngerLevel
        g.ents_.set_shown(row, ed::warden::kClientAngerLevel, active_anger(g, row, m));
    }
    static void listening_sound(Game& g, u32 row, const ai::Mind& m) {  // playListeningSound
        if (pose_of(g, row) == pose::kRoaring) return;
        const u32 sound = level_of(g, row, m) == AngerLevel::kCalm ? gen::sound::kEntityWardenListening
                                                                   : gen::sound::kEntityWardenListeningAngry;
        g.mob_play_sound(row, sound, 10.0f, voice(g));
    }

    // ---- at whom it is angry

    // canTargetEntity: whoever lives, in this level, and plays by the rules - no armor stand, no warden, nobody that nothing
    // hurts or that is dead already. (isAlliedTo is asked last: it follows whose pet somebody is, and nearly nobody's is a
    // warden's.)
    static bool can_target(const Game& g, u32 row, u32 who) {
        if (who == kNone || !g.living(who) || g.in_level(who) == kNone) return false;
        if (who < g.players_.size() && (g.players_[who].spectator() || g.players_[who].instabuild())) return false;
        const u32 type = g.ents_.type[who];
        if (type == entity_type::kArmorStand || type == entity_type::kWarden) return false;
        const entity::Cold* c = g.ents_.cold(who);
        if (UNLIKELY(c != nullptr) && ((c->bits & entity::cold::kInvulnerable) || g.safe_for(who) > 0)) return false;
        if (g.dead_or_dying(who) || const_cast<Game&>(g).allied(row, who)) return false;
        return g.box_in_border(g.box_of(who));  // "level().getWorldBorder().isWithinBounds(livingEntity.getBoundingBox())"
    }
    // The life of a player that a suspect is about (WardenAnger::Suspect::life): the tick it came back in from the last one.
    static u64 life_of(const Game& g, u32 who) { return who < g.players_.size() ? g.players_[who].back_tick : 0; }
    // canTargetEntity, of one that may be gone. It asks isDeadOrDying(), and not isRemoved(): who has left the game, or this
    // level - with its chunk or through a portal, or for it is another mob now -, is one it may be after all the same, until
    // AngerManagement.tick looks (but a player in another dimension: there its ServerPlayer is). Known is that of whom it is
    // after or roars at alone, for it sees them in every tick, and to die takes twenty.
    static bool may_be_after(const Game& g, u32 row, const ai::Mind& m, u64 whom, u64 life) {
        const u32 who = g.ents_.resolve(whom);
        if (LIKELY(who != kNone)) return can_target(g, row, who) && life_of(g, who) == life;
        const WardenOwn& o = own_of(m);
        return whom == o.seen.who && !o.seen_dies && !(o.seen.player && g.others_.who(o.seen.id));
    }
    // getTarget: "asValidTarget(getMemory(ATTACK_TARGET).orElse(null))", which is nobody where it may not be after that one. 0:
    // nobody.
    static u64 target(const Game& g, u32 row, const ai::Mind& m) {
        const ai::Memory* it = memory(m, mobs::kMemoryAttackTarget);
        return it && may_be_after(g, row, m, it->v.entity, own_of(m).seen.life) ? it->v.entity : 0;
    }
    // Who that is and where, for when they are gone.
    static void see(const Game& g, ai::Mind& m, u32 who) {
        WardenOwn& o = own_of(m);
        o.seen = {g.ents_.handle(who), g.ents_.uuid[who], life_of(g, who), 0, who < g.players_.size()};
        see_again(g, m, who);
    }
    static void see_again(const Game& g, ai::Mind& m, u32 who) {
        WardenOwn& o = own_of(m);
        const BlockPos at = block_position(g.ents_, who);
        o.seen_at[0] = at.x, o.seen_at[1] = at.y, o.seen_at[2] = at.z;
        // (Creeper.explodeCreeper: "this.dead = true; level.explode(..); .. this.discard()", in one tick. A player that has died
        // and is back is another ServerPlayer.)
        o.seen_dies = g.dead_or_dying(who) || g.ents_.type[who] == entity_type::kCreeper || life_of(g, who) != o.seen.life;
    }
    // AngerManagement.getActiveEntity: the first of its suspects - whom it is angriest at - that it may be after. 0: there is
    // none.
    static u64 active_entity(const Game& g, u32 row, const ai::Mind& m) {
        const WardenAnger& anger = own_of(m).anger;
        for (u32 i = 0; i < anger.here; ++i)
            if (may_be_after(g, row, m, anger.list[i].who, anger.list[i].life)) return anger.list[i].who;
        return 0;
    }
    // getEntityAngryAt: that one, if it is angry.
    static u64 angry_at(const Game& g, u32 row, const ai::Mind& m) {
        return level_of(g, row, m) == AngerLevel::kAngry ? active_entity(g, row, m) : 0;
    }
    // WardenAi.setDigCooldown: another minute until it digs itself in - unless it is about to.
    static void dig_later(ai::Mind& m) {
        if (has(m, mobs::kMemoryDigCooldown)) remember(m, mobs::kMemoryDigCooldown, kDigCooldown);
    }
    // increaseAngerAt(entity, amount, playSound). One that is after no player lets that one be for a player it is angry at.
    static void increase_anger(Game& g, u32 row, ai::Mind& m, u32 who, i32 by = kDefaultAnger, bool heard = true) {
        if (g.no_ai(row) || !can_target(g, row, who)) return;
        dig_later(m);
        const bool player = who < g.players_.size();
        const bool switches = !(target(g, row, m) != 0 && own_of(m).seen.player);  // "!(getTarget() instanceof Player)"
        const i32 now = own_of(m).anger.increase(g.ents_.handle(who), g.ents_.uuid[who], player, life_of(g, who), by);
        if (player && switches && anger_level(now) == AngerLevel::kAngry) forget(m, mobs::kMemoryAttackTarget);
        if (heard) listening_sound(g, row, m);
    }
    // WardenAi.setDisturbanceLocation: something was there. It goes and looks - unless it is angry, or after somebody.
    static void disturb(Game& g, u32 row, ai::Mind& m, BlockPos at) {
        if (!g.in_border(at) || angry_at(g, row, m) != 0 || has(m, mobs::kMemoryAttackTarget)) return;
        dig_later(m);
        remember(m, mobs::kMemorySniffCooldown, kDisturbedFor);
        if (ai::Memory* look = remember(m, mobs::kMemoryLookTarget, kDisturbedFor))
            look->v.tracker = Behaviors::block_tracker(at);
        if (ai::Memory* place = remember(m, mobs::kMemoryDisturbanceLocation, kDisturbedFor)) place->v.pos = at;
        forget(m, mobs::kMemoryWalkTarget);
    }
    // setAttackTarget, of one it has seen (`see`)
    static void attack_target(ai::Mind& m, u64 whom) {
        forget(m, mobs::kMemoryRoarTarget);
        remember_entity(m, mobs::kMemoryAttackTarget, whom);
        forget(m, mobs::kMemoryCantReachWalkTargetSince);
        remember(m, mobs::kMemorySonicBoomCooldown, kBoomAfterTarget);
    }

    // AngerManagement.tick. Of who is gone it is known where they went only so far: a player that is on the server and not here
    // is in another dimension - its ServerPlayer goes on, in a level that is not this one, and is no suspect -, one that is not
    // has left, and may come back. Whatever else is gone is taken for unloaded, or in another dimension: what dies lies there for
    // twenty ticks, and in one of those this looks. (So of what vanishes some other way - for the mob it became, for nobody is
    // near it -, and of what died and went in the very tick of a look, the tag names the UUID until the anger has run out, which
    // vanilla's does not.)
    static void anger_tick(Game& g, u32 row, ai::Mind& m) {
        using Suspect = WardenAnger::Suspect;
        using Found = WardenAnger::Found;
        const Suspect& seen = own_of(m).seen;
        own_of(m).anger.tick(
            [&](Suspect& s) {
                const u32 who = g.entity_with(s.id);
                if (who == kNone) return false;
                s.who = g.ents_.handle(who), s.player = who < g.players_.size(), s.life = life_of(g, who);
                return true;
            },
            [&](const Suspect& s) {
                const u32 who = g.ents_.resolve(s.who);
                if (UNLIKELY(who == kNone))
                    return (s.who == seen.who ? !may_be_after(g, row, m, s.who, s.life) : s.player && g.others_.who(s.id))
                               ? Found::kInvalid
                               : Found::kAway;
                return can_target(g, row, who) && life_of(g, who) == s.life ? Found::kValid : Found::kInvalid;
            });
        show_anger(g, row, m);
    }

    // ---- what it hears (VibrationUser)

    static MobEar* ear(ai::Mind& m) { return &own_of(m).ear; }
    static bool can_hear(Game& g, u32 row, ai::Mind& m, const Told& what) {
        if (g.no_ai(row) || g.dead_or_dying(row) || has(m, mobs::kMemoryVibrationCooldown) || digs_or_emerges(g, row))
            return false;
        if (what.gone || !g.in_border(what.at)) return false;  // (gone: "!canTargetEntity(livingEntity)", of who is dead)
        return what.who == kNone || !g.living(what.who) || can_target(g, row, what.who);
    }
    // onReceiveVibration: it is angrier at who did it; of a shot at whose it was - a little for the first, and for the next as at
    // anybody, for by then it knows where that one stands. (Who has left since is nobody here; vanilla's VibrationInfo has them
    // still.)
    static void heard(Game& g, u32 row, ai::Mind& m, const Heard& what) {
        if (g.dead_or_dying(row)) return;
        remember(m, mobs::kMemoryVibrationCooldown, kVibrationCooldown);
        g.entity_event(row, kEventTendrils);
        g.mob_play_sound(row, gen::sound::kEntityWardenTendrilClicks, 5.0f, voice(g));
        BlockPos suspicious = what.at;
        if (what.owner != kNone) {
            if (closer_than(g.ents_, row, what.owner, kProjectileWithin)) {
                if (has(m, mobs::kMemoryRecentProjectile)) {
                    if (can_target(g, row, what.owner)) suspicious = block_position(g.ents_, what.owner);
                    increase_anger(g, row, m, what.owner);
                } else {
                    increase_anger(g, row, m, what.owner, kProjectileAnger);
                }
            }
            remember(m, mobs::kMemoryRecentProjectile, kRecentProjectile);
        } else {
            increase_anger(g, row, m, what.who);
        }
        if (level_of(g, row, m) == AngerLevel::kAngry) return;
        const u64 active = active_entity(g, row, m);
        if (what.owner != kNone || active == 0 || (what.who != kNone && active == g.ents_.handle(what.who)))
            disturb(g, row, m, suspicious);
    }

    // ---- its tick

    // tick, ahead of "super.": what is on its way to it comes; and one that has a name, or was given to stay, never digs itself
    // in.
    static bool before(Game& g, u32 slot, u32& row, ai::Mind& m) {
        if (!g.tick_mob_ear(slot, row, m)) return false;
        if (g.persistent(row)) dig_later(m);
        return true;
    }
    // customServerAiStep: "if ((tickCount + getId()) % 120 == 0) applyDarknessAround(level, position(), this, 20)"
    static void darken(T& t) {
        const i64 turn = static_cast<i64>(t.g.tick_count_in_turn(t.slot)) + t.g.ents_.net_id(t.row);
        if (turn % kDarknessEvery == 0) t.g.apply_darkness_around(t.self.x, t.self.y, t.self.z, kDarknessRadius, t.row);
    }
    static void step(T& t) {
        darken(t);
        if (t.g.tick_count_in_turn(t.slot) % kAngerEvery == 0) anger_tick(t.g, t.row, t.mind);
        ai::set_active_to_first_valid(*t.brain, *t.def,
                                      {t.def->type->update, t.def->type->update_count});  // WardenAi.updateActivity
    }

    // ---- WardenEntitySensor

    // doTick: NearestLivingEntitySensor's - and of those the nearest player it may be after, or else the nearest that is none.
    static void sense(T& t) {
        Behaviors::sense_living(t);
        const Game& g = t.g;
        u64 found = 0;
        if (const ai::Memory* near = memory(t.mind, mobs::kMemoryNearestLivingEntities))
            for (u32 i = 0; i < near->v.list.count; ++i) {
                const u32 who = g.ents_.resolve(near->v.list.items[i]);
                if (who == kNone || (found && who >= g.players_.size()) || !can_target(g, t.row, who)) continue;
                found = near->v.list.items[i];
                if (who < g.players_.size()) break;
            }
        if (found)
            remember_entity(t.mind, mobs::kMemoryNearestAttackable, found);
        else
            forget(t.mind, mobs::kMemoryNearestAttackable);
    }

    // ---- it comes up, and goes

    static bool goes_on(T&, const Row&, void*) { return true; }  // "canStillUse(..) { return true; }"

    static void emerging_start(T& t, const Row&, void*) {
        Behaviors::set_pose(t, pose::kEmerging);
        t.g.mob_play_sound(t.row, gen::sound::kEntityWardenEmerge, 5.0f, 1.0f);
    }
    static void emerging_stop(T& t, const Row&, void*) { stands_up(t, pose::kEmerging); }

    // It comes up, and that has an end; and where nobody is it goes down again within a minute, unless it is to stay: but that is
    // its mind's to do.
    static bool under_way(const Game& g, u32 row, const ai::Mind&) {
        return digs_or_emerges(g, row) || (g.has_.think && !g.persistent(row));
    }
    // (By its own ticks: its brain has it begin with the second, and has it stand in the one behind its hundred and thirty-four.
    // None begins to dig without being asked.)
    static void goes_on(T& t) {
        if (static_cast<i64>(t.g.tick_count_in_turn(t.slot)) >= kEmergeTicks + 3) stands_up(t, pose_of(t.g, t.row));
    }

    static bool unmount_can_start(T& t, const Row&, void*) { return t.g.is_passenger(t.row); }
    static void unmount_start(T& t, const Row&, void*) {  // "body.unRide()"
        Game& g = t.g;
        g.eject_passengers(t.row);
        if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
        g.stop_riding(t.row);
        if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
        t.self.x = g.ents_.x[t.row], t.self.y = g.ents_.y[t.row], t.self.z = g.ents_.z[t.row];
        t.self.who.bottom = t.self.y, t.self.rides = false;
    }

    static bool digging_can_start(T& t, const Row&, void*) { return t.self.on_ground || t.self.in_water || t.self.in_lava; }
    static void digging_start(T& t, const Row& row, void* state) {
        if (t.self.on_ground) {
            Behaviors::set_pose(t, pose::kDigging);
            t.g.mob_play_sound(t.row, gen::sound::kEntityWardenDig, 5.0f, 1.0f);
            return;
        }
        t.g.mob_play_sound(t.row, kEntityWardenAgitated, 5.0f, 1.0f);
        digging_stop(t, row, state);
    }
    // stop: "body.remove(Entity.RemovalReason.DISCARDED)" - in the middle of its brain's tick. The rest of that step is still
    // done by who is gone, of which one thing is seen by others: darken.
    static void digging_stop(T& t, const Row&, void*) {
        darken(t);
        t.g.remove_entity(t.slot);
        t.row = kNone;
    }

    // ---- it sniffs

    // TryToSniff: with somebody about, nothing it is after and nothing that it goes to look at, one time in five to ten seconds.
    static bool sniff_trigger(T& t, const Row&, void*) {
        remember(t.mind, mobs::kMemoryIsSniffing);
        remember(t.mind, mobs::kMemorySniffCooldown, 100 + static_cast<i64>(t.next_int(101)));  // "UniformInt.of(100, 200)"
        forget(t.mind, mobs::kMemoryWalkTarget);
        Behaviors::set_pose(t, pose::kSniffing);
        return true;
    }
    static void sniffing_start(T& t, const Row&, void*) { t.g.mob_play_sound(t.row, gen::sound::kEntityWardenSniff, 5.0f, 1.0f); }
    static void sniffing_stop(T& t, const Row&, void*) {
        stands_up(t, pose::kSniffing);
        forget(t.mind, mobs::kMemoryIsSniffing);
        Game& g = t.g;
        const u32 who = remembered(g, t.mind, mobs::kMemoryNearestAttackable);
        if (!can_target(g, t.row, who)) return;
        if (closer_than(g.ents_, t.row, who, kSmellsXz, kSmellsY)) increase_anger(g, t.row, t.mind, who);
        if (!has(t.mind, mobs::kMemoryDisturbanceLocation)) disturb(g, t.row, t.mind, block_position(g.ents_, who));
    }

    // ---- it roars, and looks at whoever it is about to be after

    static bool roar_target_trigger(T& t, const Row&, void*) {  // SetRoarTarget.create(Warden::getEntityAngryAt)
        const u64 whom = angry_at(t.g, t.row, t.mind);
        if (LIKELY(whom == 0)) return false;
        remember_entity(t.mind, mobs::kMemoryRoarTarget, whom);
        if (const u32 who = t.g.ents_.resolve(whom); LIKELY(who != kNone))
            see(t.g, t.mind, who);  // (else it was the last it saw)
        forget(t.mind, mobs::kMemoryCantReachWalkTargetSince);
        return true;
    }
    static void roar_start(T& t, const Row&, void*) {
        remember(t.mind, mobs::kMemoryRoarSoundDelay, kSilentRoar);
        forget(t.mind, mobs::kMemoryWalkTarget);
        Behaviors::set_pose(t, pose::kRoaring);
        const WardenAnger::Suspect& whom = own_of(t.mind).seen;  // (its ROAR_TARGET)
        const u32 who = t.g.ents_.resolve(whom.who);
        // BehaviorUtils.lookAtEntity. (Who is gone it looks at where they were: SetWardenLookTarget.)
        if (LIKELY(who != kNone)) Behaviors::set_look_target(t, Behaviors::entity_tracker(t.g, who, true));
        if (!may_be_after(t.g, t.row, t.mind, whom.who, whom.life)) return;
        if (LIKELY(who != kNone)) return increase_anger(t.g, t.row, t.mind, who, kRoarAnger, false);
        dig_later(t.mind);
        own_of(t.mind).anger.increase(whom.who, whom.id, whom.player, whom.life, kRoarAnger);
    }
    static void roar_tick(T& t, const Row&, void*) {
        if (has(t.mind, mobs::kMemoryRoarSoundDelay) || has(t.mind, mobs::kMemoryRoarSoundCooldown)) return;
        remember(t.mind, mobs::kMemoryRoarSoundCooldown, kRoarTicks - kSilentRoar);
        t.g.mob_play_sound(t.row, gen::sound::kEntityWardenRoar, 3.0f, 1.0f);
    }
    static void roar_stop(T& t, const Row&, void*) {
        stands_up(t, pose::kRoaring);
        if (const ai::Memory* whom = memory(t.mind, mobs::kMemoryRoarTarget)) attack_target(t.mind, whom->v.entity);
        forget(t.mind, mobs::kMemoryRoarTarget);
    }
    // SetWardenLookTarget: where the one it roars at is - or was last, if that one is gone -, or where something was.
    static bool look_target_trigger(T& t, const Row&, void*) {
        BlockPos at;
        if (has(t.mind, mobs::kMemoryRoarTarget)) {
            if (const u32 who = remembered(t.g, t.mind, mobs::kMemoryRoarTarget); LIKELY(who != kNone))
                see_again(t.g, t.mind, who);
            const i32(&seen)[3] = own_of(t.mind).seen_at;
            at = {seen[0], seen[1], seen[2]};
        } else if (const ai::Memory* place = memory(t.mind, mobs::kMemoryDisturbanceLocation)) {
            at = place->v.pos;
        } else {
            return false;
        }
        Behaviors::set_look_target(t, Behaviors::block_tracker(at));
        return true;
    }

    // ---- it fights

    static bool dig_cooldown_trigger(T& t, const Row&, void*) {  // DIG_COOLDOWN_SETTER
        dig_later(t.mind);
        return true;
    }
    // StopAttackingIfTargetInvalid, as WardenAi makes it: whom it may not be after - by its class, for it has a canAttack of its
    // own -, who is gone ("isAlive()") and at whom it is not angry any more it lets be, and of the first it is not angry at all
    // from then on (onTargetInvalid). Who is gone and may come back is none of those: it is as angry as it was, and with its next
    // tick it roars at them, where they were (may_be_after).
    static bool lets_be_trigger(T& t, const Row&, void*) {
        const u64 whom = memory(t.mind, mobs::kMemoryAttackTarget)->v.entity;
        const u32 who = t.g.ents_.resolve(whom);
        const bool may = may_be_after(t.g, t.row, t.mind, whom, own_of(t.mind).seen.life);
        if (LIKELY(may && who != kNone && level_of(t.g, t.row, t.mind) == AngerLevel::kAngry)) {
            see_again(t.g, t.mind, who);
            return true;
        }
        if (!may) own_of(t.mind).anger.clear(whom);
        dig_later(t.mind);
        forget(t.mind, mobs::kMemoryAttackTarget);
        return true;
    }
    // SetEntityLookTarget.create(entity -> isTarget(warden, entity), (float) getAttributeValue(FOLLOW_RANGE)): whom it is after,
    // where it sees that one - as far as it followed when its brain was made.
    static bool look_at_target_trigger(T& t, const Row&, void*) {
        Game& g = t.g;
        const u32 after = remembered(g, t.mind, mobs::kMemoryAttackTarget);
        const double far = static_cast<double>(own_of(t.mind).looks_within * own_of(t.mind).looks_within);
        const u32 target = Behaviors::visible_closest(t, [&](u32 who) {
            const double dx = g.ents_.x[who] - t.self.x, dy = g.ents_.y[who] - t.self.y, dz = g.ents_.z[who] - t.self.z;
            return who == after && dx * dx + dy * dy + dz * dz <= far && !(g.is_passenger(who) && g.vehicle_of(who) == t.row);
        });
        if (target == kNone) return false;
        Behaviors::set_look_target(t, Behaviors::entity_tracker(g, target, true));
        return true;
    }

    // SonicBoom
    static bool boom_can_start(T& t, const Row&, void*) {
        const u32 who = remembered(t.g, t.mind, mobs::kMemoryAttackTarget);
        return who != kNone && closer_than(t.g.ents_, t.row, who, kBoomXz, kBoomY);
    }
    static void boom_start(T& t, const Row&, void*) {
        if (ai::Memory* cooling = remember(t.mind, mobs::kMemoryAttackCoolingDown, kBoomTicks)) cooling->v.flag = true;
        remember(t.mind, mobs::kMemorySonicBoomSoundDelay, kBoomCharges);
        t.g.entity_event(t.row, kEventBoom);
        t.g.mob_play_sound(t.row, gen::sound::kEntityWardenSonicCharge, 3.0f, 1.0f);
    }
    static void boom_tick(T& t, const Row&, void*) {
        Game& g = t.g;
        const u32 who = remembered(g, t.mind, mobs::kMemoryAttackTarget);
        if (who != kNone) ai::set_look_at(t.mind, t.self, g.ents_.x[who], g.ents_.y[who], g.ents_.z[who]);
        if (has(t.mind, mobs::kMemorySonicBoomSoundDelay) || has(t.mind, mobs::kMemorySonicBoomSoundCooldown)) return;
        remember(t.mind, mobs::kMemorySonicBoomSoundCooldown, kBoomTicks - kBoomCharges);
        if (can_target(g, t.row, who) && closer_than(g.ents_, t.row, who, kBoomXz, kBoomY)) shriek(t, who);
    }
    // ...out of its chest at their eyes, whatever is between: a ring for each block of the way and some behind them - and it does
    // not ask what they wear or hold up (the tags of its damage), and throws them the way it went.
    static void shriek(T& t, u32 who) {
        Game& g = t.g;
        const double from[3] = {t.self.x, t.self.y + mobs::warden::kChest, t.self.z};
        const double way[3] = {g.ents_.x[who] - from[0], g.ents_.y[who] + static_cast<double>(g.size_of(who).eyes) - from[1],
                               g.ents_.z[who] - from[2]};
        const double length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
        const bool nowhere = length < 9.999999747378752E-6;  // Vec3.normalize
        const double to[3] = {nowhere ? 0.0 : way[0] / length, nowhere ? 0.0 : way[1] / length, nowhere ? 0.0 : way[2] / length};
        const i32 rings = floor_int(length) + 7;  // (no more than forty: it is within fifteen blocks and twenty up)
        for (i32 i = 1; i < rings; ++i)
            g.send_particles(gen::particle::kSonicBoom, from[0] + to[0] * i, from[1] + to[1] * i, from[2] + to[2] * i, 1, 0.0,
                             0.0, 0.0, 0.0);
        g.mob_play_sound(t.row, gen::sound::kEntityWardenSonicBoom, 3.0f, 1.0f);
        entity::DamageSource boom = entity::damage_of(dmg::kSonicBoom);
        boom.cause = boom.direct = t.slot;
        const u32 its = g.ents_.slot[who];
        const bool hurt = g.hurt(who, boom, kBoomDamage);
        t.row = g.ents_.by_slot(t.slot);
        who = g.ents_.by_slot(its);
        if (!hurt || who == kNone) return;
        const double held = 1.0 - g.ents_.attrs.value(its, attr::kKnockbackResistance);
        const double up = kBoomUp * held, away = kBoomAway * held;
        g.push(who, to[0] * away, to[1] * up, to[2] * away);
    }
    static void boom_stop(T& t, const Row&, void*) { remember(t.mind, mobs::kMemorySonicBoomCooldown, kBoomCooldown); }

    // ---- its class

    // The constructor. (A mind is made with the mob, before anything of its tag is read: of FOLLOW_RANGE it has its type's.)
    static void made(Game& g, ai::Mind& m) {
        m.nav.can_float = m.steer.floats = true;  // "getNavigation().setCanFloat(true)"
        WardenOwn& o = own_of(m);
        o.anger.delay = static_cast<i32>(g.random_int(3));  // "Mth.randomBetweenInclusive(.., 0, 2)"
        o.looks_within = static_cast<float>(g.ents_.attrs.value(m.slot, attr::kFollowRange));
    }
    // finalizeSpawn. One that is called up (TRIGGERED: by a shrieker) comes up out of the ground.
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        const u32 row = g.ents_.by_slot(slot);
        ai::Mind& m = *g.mind_of(slot);
        remember(m, mobs::kMemoryDigCooldown, kDigCooldown);
        if (reason == SpawnReason::kTriggered) {
            g.ents_.make_cold(row);  // (which is where its size is asked for: `size`)
            g.ents_.set_pose(row, pose::kEmerging);
            remember(m, mobs::kMemoryIsEmerging, kEmergeTicks);
            g.mob_play_sound(row, kEntityWardenAgitated, 5.0f, 1.0f);
        }
        g.finalize_shared(slot, group, reason);
    }
    // getDefaultDimensions: while it digs, or comes up, "EntityDimensions.fixed(dimensions.width(), 1.0f)" - whose eyes are at
    // 0.85 of that.
    static PoseSize size(const Game& g, u32 row) {
        const entity_type::Info& info = entity_type::kInfo[entity_type::kWarden];
        if (UNLIKELY(digs_or_emerges(g, row))) return {info.width, 1.0f, 1.0f * 0.85f};
        return {info.width, info.height, info.eye_height};
    }
    // getAmbientSound: AngerLevel's; nothing while it roars, digs or comes up.
    static u32 ambient(Game& g, u32 row, const ai::Mind& m, u32) {
        if (pose_of(g, row) == pose::kRoaring || digs_or_emerges(g, row)) return mobs::kNoSound;
        switch (level_of(g, row, m)) {
            case AngerLevel::kAngry: return gen::sound::kEntityWardenAngry;
            case AngerLevel::kAgitated: return kEntityWardenAgitated;
            default: return gen::sound::kEntityWardenAmbient;
        }
    }
    static Answer can_attack(const Game& g, u32 row, u32 target) { return answer(can_target(g, row, target)); }
    static bool attack(T& t, u32 target) {  // doHurtTarget
        t.g.entity_event(t.row, kEventAttack);
        t.g.mob_play_sound(t.row, gen::sound::kEntityWardenAttackImpact, 10.0f, voice(t.g));
        remember(t.mind, mobs::kMemorySonicBoomCooldown, kBoomCooldown);
        return t.g.hurt_target(t, target);
    }
    static float disables_blocking(const Game&, u32) { return kDisablesFor; }
    static bool invulnerable(const Game& g, u32 row, const entity::DamageSource& source) {
        return digs_or_emerges(g, row) && !source.is(dmg::kTagBypassesInvulnerability);
    }
    static bool ignores_explosion(const Game& g, u32 row) { return digs_or_emerges(g, row); }
    // hurtServer: whether or not the blow did anything it is angry at who dealt it - and goes for them at once, if it is after
    // nobody and they hit it with what they hold, or stand near.
    static bool hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
        const u32 slot = g.ents_.slot[row];
        const bool was_hurt = g.hurt_living(row, source, damage);
        ai::Mind* m = (row = g.ents_.by_slot(slot)) == kNone ? nullptr : g.mind_of(slot);
        if (!m || g.no_ai(row) || digs_or_emerges(g, row)) return was_hurt;
        const u32 attacker = source.cause == entity::kNoEntity ? kNone : g.ents_.by_slot(source.cause);
        increase_anger(g, row, *m, attacker, kHurtAnger, false);
        if (attacker == kNone || !g.living(attacker) || has(*m, mobs::kMemoryAttackTarget)) return was_hurt;
        if (source.cause == source.direct || closer_than(g.ents_, row, attacker, 5.0))
            see(g, *m, attacker), attack_target(*m, g.ents_.handle(attacker));
        return was_hurt;
    }
    static Answer pushable(const Game& g, u32 row) { return digs_or_emerges(g, row) ? Answer::kNo : Answer::kSuper; }
    // doPush, ahead of "super.": once a second it notices whom it runs into.
    static bool push(Game& g, u32 row, u32 other) {
        ai::Mind& m = *g.mind_of(g.ents_.slot[row]);
        if (g.no_ai(row) || has(m, mobs::kMemoryTouchCooldown)) return true;
        remember(m, mobs::kMemoryTouchCooldown, kTouchCooldown);
        increase_anger(g, row, m, other);
        disturb(g, row, m, block_position(g.ents_, other));
        return true;
    }

    // ---- its tag

    // readAdditionalSaveData: `anger` {suspects: [{uuid, anger}]} - a list of which one entry is none is none at all
    // (lenientOptionalFieldOf) - and `listener`. (LivingEntity's has made its brain anew by then, if the tag has a Brain: with
    // the FOLLOW_RANGE the tag gave it.)
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
        WardenOwn& o = own_of(m);
        o.anger.forget_all();
        o.anger.delay = static_cast<i32>(g.random_int(3));
        if (const nbt::Tag suspects = tag.get("anger").get("suspects"); suspects.collection()) {
            const auto pair = [](nbt::Tag of, Uuid& id) {
                const nbt::Tag who = of.get("uuid"), much = of.get("anger");
                return who.size() == 4 && uuid_of(who, id) && much.numeric() &&
                       much.as_int() >= 0;  // ExtraCodecs.NON_NEGATIVE_INT
            };
            Uuid id;
            bool good = true;
            for (const nbt::Tag of : suspects.elements())
                if (!(good = of.type == nbt::kCompound && pair(of, id))) break;
            u32 left = WardenAnger::kOfTag;
            if (good)
                for (const nbt::Tag of : suspects.elements()) {
                    if (left-- == 0) break;  // (vanilla takes them all; nobody is angry at so many)
                    pair(of, id), o.anger.know(id, of.get("anger").as_int());
                }
        }
        show_anger(g, row, m);
        o.ear.heard = Game::read_listener(tag);
        if (tag.get("Brain").type == nbt::kCompound)
            o.looks_within = static_cast<float>(g.ents_.attrs.value(m.slot, attr::kFollowRange));
    }
    static void write(const Game&, u32, const ai::Mind& m, nbt::Writer& w, bool all) {
        const WardenOwn& o = own_of(m);
        if (all || o.anger.count != 0) {
            w.begin_compound("anger");
            if (o.anger.count != 0) {
                w.begin_list("suspects", nbt::kCompound, o.anger.count);
                for (u32 i = 0; i < o.anger.count; ++i) {
                    put_uuid(w, "uuid", o.anger.list[i].id);
                    w.put_int("anger", o.anger.list[i].anger);
                    w.end_compound();
                }
            }
            w.end_compound();
        }
        if (all || o.ear.heard.now.any() || o.ear.heard.next.any()) Game::write_listener(o.ear.heard, w);
    }
};

using Code = ClassCode<Warden>;

constinit const ClassHooks kHooksWarden = {.before = Code::before,
                                           .step = Code::step,
                                           .under_way = Code::under_way,
                                           .goes_on = Code::goes_on,
                                           .ambient = Code::ambient,
                                           .ear = Code::ear,
                                           .can_hear = Code::can_hear,
                                           .heard = Code::heard,
                                           .can_attack = Code::can_attack,
                                           .attack = Code::attack,
                                           .invulnerable = Code::invulnerable,
                                           .ignores_explosion = Code::ignores_explosion,
                                           .disables_blocking = Code::disables_blocking,
                                           .hurt = Code::hurt,
                                           .pushable = Code::pushable,
                                           .push = Code::push,
                                           .made = Code::made,
                                           .finalize = Code::finalize,
                                           .size = Code::size,
                                           .loaded = Code::loaded,
                                           .write = Code::write};

constinit const BehaviorOps kBehaviorOpsEmerging = {
    .start = Code::emerging_start, .can_still_use = Code::goes_on, .stop = Code::emerging_stop};
constinit const BehaviorOps kBehaviorOpsForceUnmount = {.can_start = Code::unmount_can_start, .start = Code::unmount_start};
// (Digging.canStillUse: "getRemovalReason() == null" - who is gone is asked nothing.)
constinit const BehaviorOps kBehaviorOpsDigging = {.can_start = Code::digging_can_start,
                                                   .start = Code::digging_start,
                                                   .can_still_use = Code::goes_on,
                                                   .stop = Code::digging_stop};
constinit const BehaviorOps kBehaviorOpsTryToSniff = {.can_start = Code::sniff_trigger};
constinit const BehaviorOps kBehaviorOpsSniffing = {
    .start = Code::sniffing_start, .can_still_use = Code::goes_on, .stop = Code::sniffing_stop};
constinit const BehaviorOps kBehaviorOpsSetRoarTarget = {.can_start = Code::roar_target_trigger};
constinit const BehaviorOps kBehaviorOpsRoar = {
    .start = Code::roar_start, .can_still_use = Code::goes_on, .tick = Code::roar_tick, .stop = Code::roar_stop};
constinit const BehaviorOps kBehaviorOpsSetWardenLookTarget = {.can_start = Code::look_target_trigger};
constinit const BehaviorOps kBehaviorOpsWardenDigCooldown = {.can_start = Code::dig_cooldown_trigger};
constinit const BehaviorOps kBehaviorOpsWardenLetsBe = {.can_start = Code::lets_be_trigger};
constinit const BehaviorOps kBehaviorOpsWardenLooksAtTarget = {.can_start = Code::look_at_target_trigger};
constinit const BehaviorOps kBehaviorOpsSonicBoom = {.can_start = Code::boom_can_start,
                                                     .start = Code::boom_start,
                                                     .can_still_use = Code::goes_on,
                                                     .tick = Code::boom_tick,
                                                     .stop = Code::boom_stop};

void kSensorFnWardenEntitySensor(Game::MobTick& t) { Code::sense(t); }

}  // namespace server
