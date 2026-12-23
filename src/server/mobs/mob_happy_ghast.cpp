// SPDX-License-Identifier: GPL-3.0-or-later
// The happy ghast (docs/conventions/mob-ai.md, "A class's hooks"): a ghastling, which has a Brain and follows whoever holds a
// snowball, whoever is grown and friendly, or a player - and, grown, goals: it drifts about near something, not far from where it
// was left, comes for a snowball or a harness, wears one and carries four of those who sit on it, whom the first of them flies.
// It stays where it is for as long as somebody stands on it, who stands there as on a block; and four leads may hang from it.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   HappyGhast (setServerStillTimeout, adultGhastSetup, babyGhastSetup, tick, aiStep, customServerAiStep, checkRestriction,
//     continuousHeal, scanPlayerAboveGhast, mobInteract, tickRidden, addPassenger, removePassenger, canBeCollidedWith,
//     notifyLeashHolder, onElasticLeashPull ...), its HappyGhastFloatGoal, HappyGhastLookControl, HappyGhastBodyRotationControl
//   TemptGoal.ForNonPathfinders; Entity.isInClouds; HappyGhastAi, which is a table (tools/mcgen/mobs/ghasts.py) over the
//     behaviours and sensors there are, with AnimalPanic, FollowTemptation and BabyFollowAdult as it has them, and
//     AdultSensorAnyType
// What it has of a ghast's - RandomFloatAroundGoal, GhastMoveControl, faceMovementDirection - is server/mobs/ghasts.hpp's.
// And elsewhere: how it flies (gen_physics.FLIES), where each sits on it and gets off (gen_riding), who steers it
// (Game::controlling_passenger), what it may wear (Game::can_use_slot; put on and shorn: put_on_others.cpp, pickup.cpp), what of
// a lead it is asked (gen_leashes, server/entities/leashes.cpp), how large it is, its sounds (gen_damage), the ghastling out of a
// dried ghast (server/blocks/statues.cpp).
//
// The client's alone: getRiddenInput and getRiddenSpeed - whose it is flown by moves it (riding.md, "Who steers") -, where the
// leads hang from it (getQuadLeashHolderOffsets, getLeashOffset).
#include "ai/control.hpp"
#include "phys/physics.hpp"
#include "server/mobs/ghasts.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_LEASHES_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;
namespace equip = item::equip;
namespace flag = entity::flag;
namespace tables = proto::gen::mobs::ghasts;
using Code = ClassCode<Ghasts>;

namespace {

constexpr u32 kNone = entity::kNone;

constexpr i32 kStillTimeout = 10;                     // MAX_STILL_TIMEOUT
constexpr i32 kStillGrace = 60;                       // STILL_TIMEOUT_ON_LOAD_GRACE_PERIOD
constexpr i32 kLeashHolderTime = 5;                   // notifyLeashHolder
constexpr i32 kSmallRadius = 32, kLargeRadius = 64;   // SMALL_RESTRICTION_RADIUS, LARGE_RESTRICTION_RADIUS
constexpr i32 kRadiusBuffer = 16;                     // RESTRICTION_RADIUS_BUFFER
constexpr i32 kFastHealing = 20, kSlowHealing = 600;  // FAST_HEALING_TICKS, SLOW_HEALING_TICKS
constexpr float kCloudHeight = 4.0f;                  // Entity.isInClouds: "cloudTop = cloudBottom + 4.0f"
constexpr float kTurnSpeed = 0.08f;                   // tickRidden: "turnSpeed"
constexpr mobs::FlyControl kYoungFlies{180, true};    // babyGhastSetup: "new FlyingMoveControl(this, 180, true)"
constexpr float kYoungPathLength = 48.0f;             // BabyFlyingPathNavigation: "setRequiredPathLength(48.0f)"
constexpr i32 kAmbientWhileRidden = 6;                // getAmbientSoundInterval

struct TemptedState {  // TemptGoal, of one that nothing scares: where the player stood is nobody's to ask
    u64 player;        // the player it follows (an entity handle)
    i32 calm_down;     // calmDown: selector ticks until it may be tempted again
};

bool one_of(std::span<const unsigned short> all, u32 id) {
    for (const unsigned short one : all)
        if (one == id) return true;
    return false;
}

BlockPos block_at(const Game::MobTick& t) { return {floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)}; }

}  // namespace

bool Code::young(const Game& g, u32 row) { return Behaviors::is_baby(g, row); }
HappyGhastOwn& Code::happy(const Game& g, u32 row) {
    return own<HappyGhastOwn>(*g.mind_of(g.ents_.slot[row]), mobs::kClassHappyGhast);
}

// ---------------------------------------------------------------------------- it stays where it is, and who stands on it

// isOnStillTimeout; staysStill, what others are shown of it, is the same by whoever wrote it last (syncStayStillFlag).
bool Code::stays_still(const Game& g, u32 row) { return g.ents_.shown(row, ed::happy_ghast::kStaysStill) != 0; }

// setServerStillTimeout, the one way it is written: one that comes to stay says at once to whoever sees it where that is - what
// its tracker knows it told them of is as it was.
void Code::set_still(Game& g, u32 row, i32 timeout) {
    HappyGhastOwn& o = happy(g, row);
    const bool begins = o.still_timeout <= 0 && timeout > 0;
    if (begins) {
        const entity::Store& e = g.ents_;
        g.scratch_.clear();
        write_packet(g.scratch_, g.s_.compression_threshold,
                     cb::EntityPositionSync{e.net_id(row), 0, e.x[row], e.y[row], e.z[row], e.yaw[row], e.pitch[row],
                                            (e.flags[row] & flag::kOnGround) != 0});
        g.tracker_.broadcast(row, {g.scratch_.data, g.scratch_.len}, g.out_.data());
    }
    o.still_timeout = timeout;
    g.ents_.set_shown(row, ed::happy_ghast::kStaysStill, timeout > 0);
    among_walls(g, row);
    // (One that carries somebody is among the walls already, and was one to nobody but its kind: what lies in it hears of it
    // now.)
    if (begins) g.wake_at_wall(row);
}

// canBeCollidedWith(other): of a grown one that lives, anybody while it stays where it is - and another happy ghast while it
// carries somebody. (To a client a player over it is on it before that.)
bool Code::solid(const Game& g, u32 row, u32 other) {
    if (young(g, row)) return false;
    if (g.is_vehicle(row) && other != kNone && g.ents_.type[other] == entity_type::kHappyGhast) return true;
    return stays_still(g, row);
}

// ...so it is one of those a move asks for (Game::be_wall) while either is so.
void Code::among_walls(Game& g, u32 row) { g.be_wall(row, !young(g, row) && (stays_still(g, row) || g.is_vehicle(row))); }

// scanPlayerAboveGhast: a player, or what a player sits on, is over it - a block to each side of it too, up to half its height -,
// but not of another happy ghast. (Asked of the young, too.)
bool Code::somebody_above(Game& g, u32 row) {
    const entity::Store& e = g.ents_;
    const auto near = g.players_near(floor_int(e.x[row]) >> 4, floor_int(e.z[row]) >> 4);
    if (LIKELY(near.players.empty())) return false;
    const world::Aabb box = g.box_of(row);
    const double low = box.max[1] - 9.999999747378752E-6, high = box.max[1] + (box.max[1] - box.min[1]) / 2.0;
    for (const u32 pi : near.players) {
        if (g.players_[pi].spectator() || (e.flags[pi] & flag::kGone)) continue;
        const u32 on = LIKELY(!e.mounted(pi)) ? pi : e.by_slot(e.riding.root(e.slot[pi]));  // getRootVehicle
        if (e.type[on] == entity_type::kHappyGhast) continue;
        // AABB.contains: of its lower ends, and not of its upper ones
        if (e.x[on] >= box.min[0] - 1.0 && e.x[on] < box.max[0] + 1.0 && e.y[on] >= low && e.y[on] < high &&
            e.z[on] >= box.min[2] - 1.0 && e.z[on] < box.max[2] + 1.0)
            return true;
    }
    return false;
}

// ---------------------------------------------------------------------------- young, and grown

// "this.navigation = ...": another one from now on, of which nothing is left of the one before it.
void Code::new_navigation(Game& g, ai::Mind& m, u8 kind) {
    ai::nav_stop(m.nav, g.path_pool_);
    m.nav = {};
    ai::nav_init(m.nav, g.ents_.attrs.base(m.slot, attr::kFollowRange));
    m.nav.kind = kind;
    m.steer.floats = false;
    g.list_walker(m);
}

// ageBoundaryReached: babyGhastSetup, or adultGhastSetup - other controls, another way to go, and a Brain in the place of its
// goals, or goals in that of its Brain. (AgeableMob's own part of it comes behind: Game::age_changed. As one is made it is grown,
// with what adultGhastSetup gives it.)
void Code::aged(Game& g, u32 row, bool was_baby) {
    const u32 slot = g.ents_.slot[row];
    ai::Mind& m = *g.mind_of(slot);
    HappyGhastOwn& o = happy(g, row);
    m.move_op = ai::kMoveWait, m.look_cooldown = 0;  // "new ...MoveControl(...)", "new ...LookControl(...)"
    o.float_duration = 0;
    T t = g.tick_of(slot, row, m, g.kind_of(slot, row));
    if (was_baby) {
        new_navigation(g, m, mobs::kNavGround);
        g.remove_goals(t);
        g.register_goals(m);
        g.still_brain(t);
    } else {
        new_navigation(g, m, mobs::kNavGhastling);
        ai::nav_set_can_float(m);
        ai::nav_set_required_length(m.nav, kYoungPathLength, static_cast<float>(g.ents_.attrs.value(slot, attr::kFollowRange)));
        set_still(g, row, 0);
        g.remove_goals(t);
    }
    among_walls(g, row);
}

// ---------------------------------------------------------------------------- its tick

// aiStep, ahead of super's: "setRequiresPrecisePosition(isOnStillTimeout())" - with every update it is said where it is, and not
// how far it went.
bool Code::before(Game& g, u32, u32& row, ai::Mind&) {
    u16& flags = g.ents_.flags[row];
    flags = static_cast<u16>(stays_still(g, row) ? flags | flag::kPrecise : flags & ~flag::kPrecise);
    return true;
}

// customServerAiStep: "if (isBaby()) { getBrain().tick(level, this); HappyGhastAi.updateActivity(this); } checkRestriction()"
bool Code::brain_ticks(const Game& g, u32 row) { return young(g, row); }
void Code::step(T& t) {
    if (young(t.g, t.row)) ai::set_active_to_first_valid(*t.brain, *t.def, {t.def->type->update, t.def->type->update_count});
    restrict_it(t);
}

// checkRestriction: one that nobody leads and nobody rides keeps to where it is when it first asks - 64 blocks about it, and one
// that is young or wears something 32 - for as long as it is not sixteen blocks further off than that, and has not become the
// other.
void Code::restrict_it(T& t) {
    Game& g = t.g;
    if (g.leashed(t.row) || g.is_vehicle(t.row)) return;
    const i32 radius = young(g, t.row) || !g.equipment(t.row, equip::kBody).empty() ? kSmallRadius : kLargeRadius;
    const BlockPos at = block_at(t);
    if (const entity::Home* home = g.ents_.homes.find(t.slot)) {
        // Vec3i.closerThan: "distSqr(pos) < Mth.square(distance)"
        const double x = static_cast<double>(home->at[0]) - static_cast<double>(at.x);
        const double y = static_cast<double>(home->at[1]) - static_cast<double>(at.y);
        const double z = static_cast<double>(home->at[2]) - static_cast<double>(at.z);
        const double far = static_cast<double>(radius + kRadiusBuffer);
        if (x * x + y * y + z * z < far * far && home->radius == radius) return;
    }
    g.set_home(t.slot, at, radius);
}

// FlyingMoveControl's, of a young one; GhastMoveControl's, of a grown one: careful, and - for as long as it stays where it is -
// with nothing left of whatever moved it (Mob.stopInPlace).
void Code::move_control(T& t) {
    Game& g = t.g;
    ai::Mind& m = t.mind;
    if (young(g, t.row)) return g.fly(t, kYoungFlies);
    if (stays_still(g, t.row)) {
        m.move_op = ai::kMoveWait;
        ai::nav_stop(t.way().nav, g.path_pool_);
        m.steer.xxa = m.steer.yya = m.steer.zza = 0.0f;  // (Mob.setSpeed: "super.setSpeed(speed); setZza(speed)")
        m.steer.speed = 0.0f;
        g.ents_.vx[t.row] = g.ents_.vy[t.row] = g.ents_.vz[t.row] = 0.0;
        g.still_turning(t.slot);
        return;
    }
    push_on(t, {true, t.self.in_water, t.self.in_lava, tables::kAvoids},
            own<HappyGhastOwn>(m, mobs::kClassHappyGhast).float_duration);
}

namespace ghasts {
float squared_up(float yaw) {
    float off = std::fmod(yaw, 90.0f);
    if (off >= 45.0f) off = off - 90.0f;
    if (off < -45.0f) off = off + 90.0f;
    return yaw - off;
}
}  // namespace ghasts

// HappyGhastLookControl.tick: squared up while it stays where it is; else it looks with all of it, at whom it looks at - or the
// way it goes. (A young one's is LookControl's.)
void Code::look_control(T& t) {
    ai::Mind& m = t.mind;
    if (young(t.g, t.row)) return ai::look_control(m, t.self, false, &t.way().nav);
    if (stays_still(t.g, t.row)) {
        t.self.yaw = ghasts::squared_up(t.self.yaw);
        t.self.head_yaw = t.self.yaw;
        return;
    }
    if (m.look_cooldown > 0) {
        --m.look_cooldown;
        t.self.yaw = ghasts::facing(m.look[0] - t.self.x, m.look[2] - t.self.z);
        t.self.head_yaw = m.body_yaw = t.self.yaw;
        return;
    }
    face_movement(t);
}

// HappyGhastBodyRotationControl.clientTick: "if (isVehicle()) { yHeadRot = getYRot(); yBodyRot = yHeadRot; } super.clientTick()"
bool Code::turn_body(Game& g, u32 row, ai::Mind& m, ai::Self& self, double, double) {
    if (g.is_vehicle(row)) self.head_yaw = m.body_yaw = self.yaw;
    return false;
}

// Entity.isInClouds: some of it is, where the dimension has clouds - which no weather and no hour of the day takes away.
bool Code::in_clouds(const Game& g, u32 row) {
    const tables::Clouds& clouds = tables::kClouds[g.dim_.type];
    if (!clouds.any) return false;
    const double y = g.ents_.y[row];
    return y + static_cast<double>(g.size_of(row).height) >= static_cast<double>(clouds.bottom) &&
           !(y > static_cast<double>(clouds.bottom + kCloudHeight));
}

// continuousHeal: a point of health every second in the clouds, in the rain and in the snow, and else every half minute.
void Code::heals(Game& g, u32 row) {
    if (LIKELY(g.max_health(row) == g.health(row))) return;
    const i32 age = g.tick_count(row);
    static_assert(kSlowHealing % kFastHealing == 0);
    // ("isAlive() && deathTime == 0": a tag may say that one that lives has been dying for a while.)
    if (age % kFastHealing != 0 || g.dead_or_dying(row) || g.vitals_of(row).death_time != 0) return;
    const auto fast = [&] {
        return in_clouds(g, row) ||
               g.falls_in({floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])}) != kNone;
    };
    if (age % kSlowHealing == 0 || fast()) g.heal(row, 1.0f);
}

// aiStep and tick, behind super's. (All of it is done of one that rests as well: it wakes for none of it.)
bool Code::after(Game& g, u32, u32 row, ai::Mind&) {
    heals(g, row);
    HappyGhastOwn& o = happy(g, row);
    if (UNLIKELY(o.leash_holder_time > 0)) --o.leash_holder_time;
    g.ents_.set_shown(row, ed::happy_ghast::kIsLeashHolder, o.leash_holder_time > 0);
    if (UNLIKELY(o.still_timeout > 0)) {
        if (g.tick_count(row) > kStillGrace) --o.still_timeout;
        set_still(g, row, o.still_timeout);
    }
    if (UNLIKELY(somebody_above(g, row))) set_still(g, row, kStillTimeout);
    return false;
}

// ---------------------------------------------------------------------------- what is heard of it, and where it likes to be

u32 Code::ambient(Game& g, u32 row, const ai::Mind&, u32 sound) {
    return young(g, row) ? gen::sound::kEntityGhastlingAmbient : sound;
}
u32 Code::hurt_sound(const Game& g, u32 row, const entity::DamageSource&, bool death, u32 sound) {
    if (!young(g, row)) return sound;
    return death ? gen::sound::kEntityGhastlingDeath : gen::sound::kEntityGhastlingHurt;
}
float Code::volume(const Game& g, u32 row, float volume) { return young(g, row) ? 1.0f : volume; }
i32 Code::ambient_interval(const Game& g, u32 row, i32 interval) {
    return g.is_vehicle(row) ? interval * kAmbientWhileRidden : interval;
}

// getWalkTargetValue: in the air alone, and best of all with a block of air under it and none under that.
float Code::walk_value(const T& t, BlockPos pos) {
    const world::Dimension& w = t.g.world_;
    const auto empty = [&](i32 y) { return world::is_air(w.block(pos.x, y, pos.z)); };
    if (!empty(pos.y)) return 0.0f;
    return empty(pos.y - 1) && !empty(pos.y - 2) ? 10.0f : 5.0f;
}

// ---------------------------------------------------------------------------- its tag

void Code::happy_loaded(Game& g, u32 row, ai::Mind&, const nbt::Tag& tag) { set_still(g, row, int_or(tag, "still_timeout", 0)); }
void Code::happy_write(const Game&, u32, const ai::Mind& m, nbt::Writer& w, bool all) {
    const i32 still = own<HappyGhastOwn>(m, mobs::kClassHappyGhast).still_timeout;
    if (all || still != 0) w.put_int("still_timeout", still);
}

// ---------------------------------------------------------------------------- a hand on it, and who sits on it

// mobInteract, of a grown one: what the item in the hand does to it, then a harness it wears is got on by. (A young one's is
// Animal's, and so is what is left.)
bool Code::interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
    if (young(g, row)) return false;
    const u32 slot = g.ents_.slot[row];
    if (!g.equipment(pi, hand == 0 ? equip::kMainhand : equip::kOffhand).empty()) {
        used = g.equip_on_target(pi, row, hand);  // "itemStack.interactLivingEntity(player, this, hand)": a harness is put on it
        if (used != Game::Used::kPass && used != Game::Used::kFail) return true;
        if ((row = g.ents_.by_slot(slot)) == kNone) return false;
    }
    if (!g.wears_rightly(row, equip::kBody) || g.players_[pi].shift) return false;
    g.start_riding(pi, row);  // doPlayerRide
    used = Game::Used::kSuccess;
    return true;
}

// tickRidden: it turns to where its first rider looks by eight hundredths of the way a tick, all of it at once, and is pitched
// half as far. (getRiddenRotation)
void Code::ridden(Game& g, u32 row, u32 driver) {
    const float yaw = g.ents_.yaw[row];
    g.turn_ridden(row, yaw + ai::wrap_degrees(g.ents_.yaw[driver] - yaw) * kTurnSpeed, g.ents_.pitch[driver] * 0.5f);
}

// addPassenger, behind super's: the first to sit on it is heard to put its goggles down, and it is free to go - but not at once,
// where somebody else stands on it.
void Code::boarded(Game& g, u32 row, u32) {
    if (g.passenger_count(row) == 1) g.mob_play_sound(row, gen::sound::kEntityHappyGhastHarnessGogglesDown, 1.0f, 1.0f);
    if (!somebody_above(g, row))
        set_still(g, row, 0);
    else if (happy(g, row).still_timeout > kStillTimeout)
        set_still(g, row, kStillTimeout);
    among_walls(g, row);
}

// removePassenger, behind super's: it stays for half a second; and where the last of them has left it, that is where it is at
// home.
void Code::got_off(Game& g, u32 row, u32) {
    set_still(g, row, kStillTimeout);
    if (g.is_vehicle(row)) return;
    g.clear_home(g.ents_.slot[row]);
    g.mob_play_sound(row, gen::sound::kEntityHappyGhastHarnessGogglesUp, 1.0f, 1.0f);
}

// notifyLeashHolder: it leads something that four leads hold - and is shown as one that does for as long as it is told so.
void Code::leads(Game& g, u32 row, u32 led) {
    if (gen::leashes::kRows[g.ents_.type[led]].flags & gen::leashes::kQuad) happy(g, row).leash_holder_time = kLeashHolderTime;
}

// onElasticLeashPull: "getMoveControl().setWait()" - of what it steers, where it sits on something that it does.
void Code::pulled(Game& g, u32 row, ai::Mind& m) {
    const u32 on = LIKELY(!g.ents_.mounted(row)) ? kNone : g.controlled_vehicle(row);
    ai::Mind* const its = on != kNone ? g.mind_of(g.ents_.slot[on]) : nullptr;
    (its ? *its : m).move_op = ai::kMoveWait;
}

// ---------------------------------------------------------------------------- the goals of a grown one

// HappyGhastFloatGoal: FloatGoal, but while it stays where it is.
bool Code::happy_float_can_use(T& t, const Row& row, void* state) {
    return !stays_still(t.g, t.row) && Goals::float_can_use(t, row, state);
}
constinit const GoalOps kGoalOpsHappyGhastFloat = {
    .can_use = Code::happy_float_can_use, .tick = Goals::float_tick, .made = Goals::float_made};

// TemptGoal.ForNonPathfinders, made to follow at 1.0 whoever holds what it likes and to stop seven blocks from them; nothing
// scares it, so canContinueToUse is canUse. What it likes is its row's (#happy_ghast_tempt_items) - and of one that has its
// harness on, what it eats.
bool Code::tempt_can_use(T& t, const Row& row, void* state) {
    TemptedState& s = *static_cast<TemptedState*>(state);
    if (s.calm_down > 0) {
        --s.calm_down;
        return false;
    }
    Game& g = t.g;
    Game::Targeting how;
    how.range = g.ents_.attrs.value(t.slot, attr::kTemptRange);
    how.line_of_sight = false;
    const bool harnessed = g.wears_rightly(t.row, equip::kBody);
    const std::span<const unsigned short> items = harnessed ? std::span{mobs::kItems + t.type.food, t.type.food_count}
                                                            : std::span{mobs::kItems + row.items, row.item_count};
    const u32 found = g.nearest_player(t, how, t.self.x, t.self.y, t.self.z, [&](u32 pi) {
        for (const u32 hand : {equip::kMainhand, equip::kOffhand})
            if (const ItemStack& held = g.equipment(pi, hand); !held.empty() && one_of(items, held.item())) return true;
        return false;
    });
    s.player = found == kNone ? 0 : g.ents_.handle(found);
    return found != kNone;
}

void Code::tempt_stop(T& t, const Row&, void* state) {
    TemptedState& s = *static_cast<TemptedState*>(state);
    s.player = 0;
    t.way().move_op = ai::kMoveWait;  // stopNavigation: "mob.getMoveControl().setWait()"
    s.calm_down = ai::reduced_tick_delay(100);
}

void Code::tempt_tick(T& t, const Row& row, void* state) {
    Game& g = t.g;
    const u32 player = g.ents_.resolve(static_cast<TemptedState*>(state)->player);
    if (player == kNone) return;  // (gone since the selector last asked: it asks again before the next tick)
    const double px = g.ents_.x[player], py = g.ents_.y[player], pz = g.ents_.z[player], eyes = g.eye_y(player);
    ai::set_look_at(t.mind, px, eyes, pz, static_cast<float>(t.self.max_head_y + 20), static_cast<float>(t.self.max_head_x));
    const double x = t.self.x - px, y = t.self.y - py, z = t.self.z - pz, stop = static_cast<double>(row.f[0]);
    if (x * x + y * y + z * z < stop * stop) {
        t.way().move_op = ai::kMoveWait;
        return;
    }
    // navigateTowards: "player.getEyePosition().subtract(mob.position()).scale(mob.getRandom().nextDouble()).add(mob.position())"
    const double part = t.next_double();
    ai::set_wanted_position(t.way(), (px - t.self.x) * part + t.self.x, (eyes - t.self.y) * part + t.self.y,
                            (pz - t.self.z) * part + t.self.z, row.speed);
}
constinit const GoalOps kGoalOpsTemptStraight = {
    .can_use = Code::tempt_can_use, .stop = Code::tempt_stop, .tick = Code::tempt_tick, .state_size = sizeof(TemptedState)};

// ---------------------------------------------------------------------------- a ghastling's Brain

// AdultSensorAnyType: the nearest it sees of #followable_friendly_mobs that is grown.
void Code::sense_followable(T& t) {
    if (!ai::has_memory(*t.brain, *t.def, mobs::kMemoryNearestVisibleLivingEntities)) return;
    const Game& g = t.g;
    const u32 adult = Behaviors::visible_closest(
        t, [&](u32 who) { return one_of(tables::kFollowable, g.ents_.type[who]) && !Behaviors::is_baby(g, who); });
    if (adult != kNone)
        ai::set_entity(*t.brain, *t.def, mobs::kMemoryNearestVisibleAdult, g.ents_.handle(adult));
    else
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryNearestVisibleAdult);
}
void kSensorFnNearestAdultAnyType(Game::MobTick& t) { Code::sense_followable(t); }

// AnimalPanic(speedMultiplier, flyHeight), its tick: where to is AirAndWaterRandomPos's, a quarter turn to either side of where
// it looks - and water first, where it burns.
void Code::panic_tick(T& t, const mobs::BehaviorRow& row, void*) {
    if (!t.way().nav.done()) return;
    const phys::Body& body = t.g.movers_[t.slot].body;
    if (body.fire_ticks > 0 && !body.fire_immune) {  // isOnFire
        const bool wide = static_cast<i32>(std::ceil(t.self.width)) == 2;
        if (BlockPos water; Goals::look_for_water(t, wide, water))
            return Behaviors::set_walk_target(t, Behaviors::block_tracker(water), row.f[0], 0);
    }
    double ahead[3], pos[3];
    Goals::looks_along(t.self, ahead);
    if (ai::air_and_water_random_pos(Goals::pos_ask(t), 5, 4, row.n[0], ahead[0], ahead[2], 1.5707963705062866, pos))
        Behaviors::set_walk_target(t, Behaviors::block_tracker({floor_int(pos[0]), floor_int(pos[1]), floor_int(pos[2])}),
                                   row.f[0], 0);
}
constinit const BehaviorOps kBehaviorOpsFlyingPanic = {.can_start = Behaviors::panic_can_start,
                                                       .start = Behaviors::panic_start,
                                                       .can_still_use = Behaviors::panic_can_still_use,
                                                       .tick = Code::panic_tick,
                                                       .stop = Behaviors::panic_stop};

// FollowTemptation(speedModifier, closeEnoughDistance, lookInTheEyes: true), its tick: it goes to where they look from.
void Code::follow_food_tick(T& t, const mobs::BehaviorRow& row, void*) {
    Game& g = t.g;
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryTemptingPlayer);
    const u32 player = m ? g.ents_.resolve(m->v.entity) : kNone;
    if (player == kNone) return;  // (gone since its sensor looked: that forgets them with its next turn)
    Behaviors::set_look_target(t, Behaviors::entity_tracker(g, player, true));
    const double x = t.self.x - g.ents_.x[player], y = t.self.y - g.ents_.y[player], z = t.self.z - g.ents_.z[player];
    const double close_enough = static_cast<double>(row.f[1]);
    if (x * x + y * y + z * z < close_enough * close_enough)
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryWalkTarget);
    else
        Behaviors::set_walk_target(t, Behaviors::entity_tracker(g, player, true, true), row.f[0], 2);
}
constinit const BehaviorOps kBehaviorOpsFollowTemptationByEyes = {
    .can_still_use = Behaviors::tempt_can_still_use, .tick = Code::follow_food_tick, .stop = Behaviors::tempt_stop};

// BabyFollowAdult.create(followRange, speedModifier, nearestVisibleType, targetEye: true), its trigger: whoever its memory names
// - a player, or a grown one -, further off than the near end of its range and no further than a block over the far one.
bool Code::follow_trigger(T& t, const mobs::BehaviorRow& row, void*) {
    Game& g = t.g;
    if (!young(g, t.row)) return false;
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, row.memory);
    const u32 who = m ? g.ents_.resolve(m->v.entity) : kNone;
    if (who == kNone) return false;
    const double x = t.self.x - g.ents_.x[who], y = t.self.y - g.ents_.y[who], z = t.self.z - g.ents_.z[who];
    const double distance = x * x + y * y + z * z;
    const double near = static_cast<double>(row.n[0]), far = static_cast<double>(row.n[1] + 1);
    if (!(distance < far * far) || distance < near * near) return false;
    Behaviors::set_look_target(t, Behaviors::entity_tracker(g, who, true, true));
    Behaviors::set_walk_target(t, Behaviors::entity_tracker(g, who, true, true), row.f[0], row.n[0] - 1);
    return true;
}
constinit const BehaviorOps kBehaviorOpsBabyFollowSomebody = {.can_start = Code::follow_trigger};

constinit const ClassHooks kHooksHappyGhast = {
    .before = Code::before,
    .step = Code::step,
    .brain_ticks = Code::brain_ticks,
    .move_control = Code::move_control,
    .look_control = Code::look_control,
    .turn_body = Code::turn_body,
    .after = Code::after,
    .ambient = Code::ambient,
    .hurt_sound = Code::hurt_sound,
    .volume = Code::volume,
    .ambient_interval = Code::ambient_interval,
    .walk_value = Code::walk_value,
    .solid = Code::solid,
    .aged = Code::aged,
    .may_love = [](const Game&, u32) { return false; },
    .loaded = Code::happy_loaded,
    .write = Code::happy_write,
    .interact = Code::interact,
    .dispenser_slot = [](const Game&, u32, u32 slot) { return answer(slot == equip::kBody); },
    .ridden = Code::ridden,
    .boarded = Code::boarded,
    .got_off = Code::got_off,
    .leads = Code::leads,
    .pulled = Code::pulled,
};

}  // namespace server
