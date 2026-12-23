// SPDX-License-Identifier: GPL-3.0-or-later
// The ghast (docs/conventions/mob-ai.md, "A class's hooks"): it drifts about the nether from one place to another, is after
// whoever is about as high up as it is, opens its mouth at that one and shoots a fireball, which kills it where a player sends it
// back.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Ghast (faceMovementDirection, setCharging, isReflectedFireball, isInvulnerableTo, hurtServer, add / readAdditionalSaveData),
//     Ghast.RandomFloatAroundGoal, GhastMoveControl - a happy ghast's as well (server/mobs/ghasts.hpp) -, GhastLookGoal,
//     GhastShootFireballGoal
//   LargeFireball(level, mob, direction, explosionPower)
// and elsewhere: travelFlying (gen_physics.FLIES, phys), what is in the way of a push (phys::way_is_free), what its fireball does
// and how a blow turns it back (server/entities/wind_charges.cpp), checkGhastSpawnRules (spawn_rules.cpp), that nobody is after
// one (LivingEntity.canAttack: Game::can_attack), what it holds by a lead (gen_leashes), its sounds (gen_damage).
#include <cmath>

#include "phys/mth.hpp"
#include "phys/physics.hpp"
#include "server/mobs/ghasts.hpp"
#include "server/save/tag_values.hpp"

#include "ai/control.hpp"

#include PROTO_GEN_DAMAGE_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace cold = entity::cold;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace flag = entity::flag;
namespace shot = entity::shot;
using Code = ClassCode<Ghasts>;

namespace {

constexpr u32 kNone = entity::kNone;

// LevelEvent.SOUND_GHAST_WARNING, SOUND_GHAST_FIREBALL
constexpr u32 kLevelEventWarning = 1015, kLevelEventFireball = 1016;
constexpr u32 kFloatTries = 64;                         // RandomFloatAroundGoal.MAX_ATTEMPTS
constexpr float kFloatReach = 16.0f;                    // ...and how far from it a place is drawn
constexpr double kFarthest = 3600.0;                    // ...and, squared, how far one may be before it wants another
constexpr double kSightSqr = 4096.0;                    // "maxDist = 64.0", of whom it looks at and shoots at
constexpr float kReflected = 1000.0f;                   // Ghast.hurtServer, of a fireball sent back
constexpr i32 kWarns = 10, kShoots = 20, kRests = -40;  // GhastShootFireballGoal.chargeTime
constexpr double kMouth = 4.0;                          // ...and how far before it its fireball begins

struct ShootState {   // GhastShootFireballGoal
    i32 charge_time;  // chargeTime
};

// Vec3.normalize: nothing, of what is under 1.0E-5F long.
void normalize(double v[3]) {
    const double length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (length < 9.999999747378752E-6) {
        v[0] = v[1] = v[2] = 0.0;
        return;
    }
    v[0] = v[0] / length, v[1] = v[1] / length, v[2] = v[2] / length;
}

BlockPos block_of(const double p[3]) { return {floor_int(p[0]), floor_int(p[1]), floor_int(p[2])}; }

// RandomFloatAroundGoal.isGoodTarget: anywhere, or in the air with something less than `near` blocks from it, straight along
// one of the axes.
bool good_target(const world::Dimension& w, const double p[3], i32 near) {
    if (near <= 0) return true;
    const BlockPos at = block_of(p);
    if (!world::is_air(w.block(at.x, at.y, at.z))) return false;
    for (u32 face = 0; face < 6; ++face)
        for (i32 i = 1; i < near; ++i)
            if (!world::is_air(
                    w.block(at.x + world::kStepX[face] * i, at.y + world::kStepY[face] * i, at.z + world::kStepZ[face] * i)))
                return true;
    return false;
}

}  // namespace

// ---------------------------------------------------------------------------- what a happy ghast has of it

namespace ghasts {

float facing(double x, double z) { return -static_cast<float>(phys::mth_atan2(x, z)) * 57.295776f; }

void float_target(const world::Dimension& w, const ai::Self& self, i32 near, ai::Random random, double out[3]) {
    // chooseRandomPosition: "center.x() + (double) ((random.nextFloat() * 2.0f - 1.0f) * 16.0f)", and so y and z behind it
    const double centre[3] = {self.x, self.y, self.z};
    const auto draw = [&] {
        for (u32 a = 0; a < 3; ++a)
            out[a] = centre[a] + static_cast<double>((random.next_float(random.rng) * 2.0f - 1.0f) * kFloatReach);
    };
    bool drawn = false;  // chooseRandomPositionWithRestriction: null, of what is not within its home
    for (u32 i = 0; i < kFloatTries; ++i) {
        draw();
        drawn = self.within_home(out);
        if (drawn && good_target(w, out, near)) return;
    }
    if (!drawn) draw();
    const BlockPos at = block_of(out);
    const world::Chunk* c = w.find(at.x >> 4, at.z >> 4);
    // Level.getHeight(MOTION_BLOCKING, x, z): the first free block of the column - the lowest there is, of a chunk that is not
    // here.
    const i32 height =
        w.min_y() +
        (c ? static_cast<i32>(c->motion_blocking.get(static_cast<u32>(at.x & 15) + static_cast<u32>(at.z & 15) * 16)) : 0);
    if (height < at.y && height > w.min_y()) out[1] = self.y - std::fabs(self.y - out[1]);
}

void push_on(ai::Mind& m, const ai::Self& self, const phys::World& w, const phys::Kind& body, const phys::StraightWay& how,
             double flying_speed, ai::Random random, i32& duration, double vel[3]) {
    if (m.move_op != ai::kMoveTo || duration-- > 0) return;
    duration = duration + (static_cast<i32>(random.int_below(5)) + 2);
    const double from[3] = {self.x, self.y, self.z};
    double way[3] = {m.wanted[0] - self.x, m.wanted[1] - self.y, m.wanted[2] - self.z};
    // (Its goal wants another place than one that is further away than this, and says so when it next looks: until then it
    // stays, where vanilla looks at every block between - of one that was put a thousand blocks from where it was.)
    if (!(way[0] * way[0] + way[1] * way[1] + way[2] * way[2] <= kFarthest) || !phys::way_is_free(w, body, from, way, how)) {
        m.move_op = ai::kMoveWait;
        return;
    }
    // "getDeltaMovement().add(travel.normalize().scale(getAttributeValue(Attributes.FLYING_SPEED) * 5.0 / 3.0))"
    normalize(way);
    const double push = flying_speed * 5.0 / 3.0;
    for (u32 a = 0; a < 3; ++a) vel[a] = vel[a] + way[a] * push;
}

}  // namespace ghasts

void Code::push_on(T& t, const phys::StraightWay& how, i32& duration) {
    if (t.mind.move_op != ai::kMoveTo) return;
    Game& g = t.g;
    double vel[3] = {g.ents_.vx[t.row], g.ents_.vy[t.row], g.ents_.vz[t.row]};
    const phys::World w{g.world_, g.phys_scratch_};
    ghasts::push_on(t.mind, t.self, w, g.kind_of(t.slot, t.row), how, g.ents_.attrs.value(t.slot, attr::kFlyingSpeed), t.random(),
                    duration, vel);
    g.ents_.vx[t.row] = vel[0], g.ents_.vy[t.row] = vel[1], g.ents_.vz[t.row] = vel[2];
}

// Ghast.faceMovementDirection: to whom it is after, if that one is within 64 blocks (else it stays as it is turned) - or, after
// nobody, the way it goes. Its body with it.
void Code::face_movement(T& t) {
    const Game& g = t.g;
    double x = g.ents_.vx[t.row], z = g.ents_.vz[t.row];
    if (const u32 target = g.target_of(t.row, t.mind); target != kNone) {
        const double y = g.ents_.y[target] - t.self.y;
        x = g.ents_.x[target] - t.self.x, z = g.ents_.z[target] - t.self.z;
        if (!(x * x + y * y + z * z < kSightSqr)) return;
    }
    t.self.yaw = ghasts::facing(x, z);
    t.mind.body_yaw = t.self.yaw;
}

// RandomFloatAroundGoal.canUse: it goes nowhere, is there, or is too far from there. (canContinueToUse is never: it only says
// where to, and its move control does the rest.)
bool Code::float_around_can_use(T& t, const Row&, void*) {
    const ai::Mind& way = t.way();                // getMoveControl
    if (way.move_op != ai::kMoveTo) return true;  // "!hasWanted()"
    const double x = way.wanted[0] - t.self.x, y = way.wanted[1] - t.self.y, z = way.wanted[2] - t.self.z;
    const double far = x * x + y * y + z * z;
    return far < 1.0 || far > kFarthest;
}

void Code::float_around_start(T& t, const Row& row, void*) {
    ai::Mind& way = t.way();
    // (A happy ghast that stays where it is asks for another place in every one of its selector's ticks, and its move control
    // has it want none in the same one: high in the air that would be six thousand blocks looked at each time, for nothing.)
    if (UNLIKELY(t.g.ents_.type[t.row] == gen::entity_type::kHappyGhast) && &way == &t.mind && stays_still(t.g, t.row)) return;
    double to[3];
    ghasts::float_target(t.g.world_, t.self, row.n, t.random(), to);
    ai::set_wanted_position(way, to[0], to[1], to[2], 1.0);
}

constinit const GoalOps kGoalOpsRandomFloatAround = {
    .can_use = Code::float_around_can_use,
    .can_continue = [](Game::MobTick&, const mobs::GoalRow&, void*) { return false; },
    .start = Code::float_around_start};

// GhastLookGoal: canUse is always, and it is asked for every tick.
constinit const GoalOps kGoalOpsGhastLook = {
    .can_use = [](Game::MobTick&, const mobs::GoalRow&, void*) { return true; },
    .tick = [](Game::MobTick& t, const mobs::GoalRow&, void*) { Code::face_movement(t); }};

// ---------------------------------------------------------------------------- the ghast

void Code::made(Game&, ai::Mind& m) { own<GhastOwn>(m, mobs::kClassGhast).explosion_power = 1; }  // DEFAULT_EXPLOSION_POWER

void Code::loaded(Game&, u32, ai::Mind& m, const nbt::Tag& tag) {
    own<GhastOwn>(m, mobs::kClassGhast).explosion_power = static_cast<i8>(byte_or(tag, "ExplosionPower", 1));
}
void Code::write(const Game&, u32, const ai::Mind& m, nbt::Writer& w, bool all) {
    const i8 power = own<GhastOwn>(m, mobs::kClassGhast).explosion_power;
    if (all || power != 1) w.put_byte("ExplosionPower", power);
}

// GhastMoveControl.tick: a ghast's is not careful - it goes into lava, water and fire -, and nothing stops it.
void Code::ghast_move_control(T& t) { push_on(t, {}, own<GhastOwn>(t.mind, mobs::kClassGhast).float_duration); }

// Its NearestAttackableTargetGoal's selector: "Math.abs(target.getY() - getY()) <= 4.0".
bool Code::about_as_high(const T& t, u32 who) { return std::fabs(t.g.ents_.y[who] - t.self.y) <= 4.0; }
bool kSelectFnAboutAsHigh(const Game::MobTick& t, u32 who) { return Code::about_as_high(t, who); }

// GhastShootFireballGoal: as long as it is after somebody.
bool Code::shoot_can_use(T& t, const Row&, void*) { return t.g.target_of(t.row, t.mind) != kNone; }
void Code::shoot_start(T&, const Row&, void* state) { static_cast<ShootState*>(state)->charge_time = 0; }
void Code::shoot_stop(T& t, const Row&, void*) { t.g.ents_.set_shown(t.row, ed::ghast::kIsCharging, 0); }  // setCharging(false)

// ...tick: of one within 64 blocks, in sight, it takes a second to shoot at - it is heard to begin half way, and its mouth is
// open from there on - and two more before it begins again; out of sight, what it had of that second goes back.
void Code::shoot_tick(T& t, const Row&, void* state) {
    i32& charge = static_cast<ShootState*>(state)->charge_time;
    Game& g = t.g;
    const u32 target = g.target_of(t.row, t.mind);
    if (target == kNone) return;
    const double x = g.ents_.x[target] - t.self.x, y = g.ents_.y[target] - t.self.y, z = g.ents_.z[target] - t.self.z;
    if (x * x + y * y + z * z < kSightSqr && g.sees(t, target)) {
        ++charge;
        if (charge == kWarns && !g.silent(t.row))
            g.level_event(kLevelEventWarning, {floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)}, 0);
        if (charge == kShoots) {
            shoot(t, target);
            charge = kRests;
        }
    } else if (charge > 0) {
        --charge;
    }
    g.ents_.set_shown(t.row, ed::ghast::kIsCharging, charge > kWarns);
}

// "new LargeFireball(level, ghast, direction.normalize(), getExplosionPower())", from four blocks before its head and half a
// block over its middle, to the middle of whom it is after: turned as the ghast is, its, moving that way at a tenth of a block a
// tick (AbstractHurtingProjectile.assignDirectionalMovement). Its item is the one it is made with, never set (setItem): whoever
// sees it is not told of it.
void Code::shoot(T& t, u32 target) {
    Game& g = t.g;
    double ahead[3];
    Goals::looks_along(t.self, ahead);                                          // getViewVector(1.0f): by its head, as it is
    const double middle = t.self.y + static_cast<double>(t.self.height) * 0.5;  // getY(0.5)
    const double x = t.self.x + ahead[0] * kMouth, z = t.self.z + ahead[2] * kMouth;
    double v[3] = {g.ents_.x[target] - x,
                   (g.ents_.y[target] + static_cast<double>(g.size_of(target).height) * 0.5) - (0.5 + middle),
                   g.ents_.z[target] - z};
    if (!g.silent(t.row)) g.level_event(kLevelEventFireball, {floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)}, 0);
    if (UNLIKELY(g.ents_.full())) return;
    normalize(v);
    normalize(v);
    for (double& a : v) a = a * 0.1;  // accelerationPower
    // Entity.setRot: "setYRot(yRot % 360.0f); setXRot(xRot % 360.0f)" - and setXRot holds it to a quarter turn.
    const float yaw = std::fmod(t.self.yaw, 360.0f), pitch = phys::clamp_pitch(std::fmod(t.self.pitch, 360.0f));
    const Uuid uuid{(g.random() & ~0xF000ull) | 0x4000ull, (g.random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const u32 slot = g.add_shot(gen::entity_type::kFireball, uuid, x, middle + 0.5, z, v, yaw, pitch,
                                Game::default_shot_item(Game::kShotLargeFireball), t.row);
    const u32 row = g.ents_.by_slot(slot);
    g.ents_.flags[row] |= flag::kNeedsSync;
    g.ents_.shot_flags[row] = static_cast<u8>(g.ents_.shot_flags[row] & ~shot::kItemSet);
    g.ents_.dirty[row] &= ~(1u << ed::fireball::kItemStack);
    g.shots_[slot].explosion_power = own<GhastOwn>(t.mind, mobs::kClassGhast).explosion_power;
    t.row = g.ents_.by_slot(t.slot);
}

constinit const GoalOps kGoalOpsGhastShootFireball = {.can_use = Code::shoot_can_use,
                                                      .start = Code::shoot_start,
                                                      .stop = Code::shoot_stop,
                                                      .tick = Code::shoot_tick,
                                                      .state_size = sizeof(ShootState)};

// Ghast.isReflectedFireball: what hit it - or burst beside it - is a LargeFireball, and a player is behind that.
bool Code::reflected_fireball(const Game& g, const entity::DamageSource& source) {
    if (LIKELY(source.direct == entity::kNoEntity || source.cause == entity::kNoEntity)) return false;
    const u32 direct = g.ents_.by_slot(source.direct), by = g.ents_.by_slot(source.cause);
    return direct != kNone && g.ents_.type[direct] == gen::entity_type::kFireball && by != kNone && by < g.players_.size();
}

// Ghast.isInvulnerableTo: "isInvulnerable() && !source.is(BYPASSES_INVULNERABILITY) || !isReflectedFireball(source) &&
// super.isInvulnerableTo(level, source)": no fire hurts it but that of a fireball sent back - and one that nothing hurts a
// creative player does not hurt either.
bool Code::vulnerable(const Game& g, u32, const entity::DamageSource& source) { return reflected_fireball(g, source); }
bool Code::invulnerable(const Game& g, u32 row, const entity::DamageSource& source) {
    const entity::Cold* c = g.ents_.cold(row);
    return c && ((c->bits & cold::kInvulnerable) || g.safe_for(row) > 0) && !source.is(dmg::kTagBypassesInvulnerability);
}

// Ghast.hurtServer: a fireball sent back is a thousand points, whatever it came with - and has hurt it, it is said, whatever came
// of them.
bool Code::hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
    const bool reflected = reflected_fireball(g, source);
    return g.hurt_living(row, source, reflected ? kReflected : damage) || reflected;
}

constinit const ClassHooks kHooksGhast = {.move_control = Code::ghast_move_control,
                                          .invulnerable = Code::invulnerable,
                                          .vulnerable = Code::vulnerable,
                                          .hurt = Code::hurt,
                                          .made = Code::made,
                                          .loaded = Code::loaded,
                                          .write = Code::write};

}  // namespace server
