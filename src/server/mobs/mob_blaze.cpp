// SPDX-License-Identifier: GPL-3.0-or-later
// The blaze (net.minecraft.world.entity.monster.Blaze, 26.3) and what it shoots (projectile.hurtingprojectile.SmallFireball,
// Fireball, AbstractHurtingProjectile): what is their classes' own beside the goals (gen_mobs.PORTED_MOBS has those)
// and the flight (phys::hurting_*), each function named for the method it follows:
//   Blaze.customServerAiStep            now and then it draws how far above whom it is after it keeps, and rises to that
//   Blaze.setCharged, isOnFire          a client shows a charged one burning; powder snow and a cauldron know it for that
//   Blaze$BlazeAttackGoal               near, it hits; farther, in sight, it burns for three seconds and shoots three
//                                       fireballs, a third of a second apart, then rests for five
//   SmallFireball(level, mob, direction), AbstractHurtingProjectile.tick
//   SmallFireball.onHitEntity           five seconds alight and five points; a hit that does nothing takes the fire back
//   SmallFireball.onHitBlock            a fire where it came from
// Its fall is cut at the head of its aiStep (gen_physics.FALL_KEPT_FIRST), and its light is its own (Game::brightness_of).
// What is NOT here: the smoke and the sound of a blaze that its client makes (Blaze.aiStep, on the client).
#include <cmath>

#include "server/mobs/goals.hpp"

#include "ai/control.hpp"
#include "phys/physics.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace attr = entity::attr;
namespace cold = entity::cold;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;
namespace flag = entity::flag;
namespace gp = proto::gen::physics;
namespace shot = entity::shot;

namespace {

constexpr u32 kNone = entity::kNone;

// LevelEvent.SOUND_BLAZE_FIREBALL: what a blaze is heard by as it shoots.
constexpr u32 kLevelEventBlazeFireball = 1018;

// The fields of a BlazeAttackGoal.
struct BlazeAttackState {
    i32 attack_step;  // attackStep: 1 charged, 2 to 4 the shots, then the rest
    i32 attack_time;  // attackTime: the ticks until the next step
    i32 last_seen;    // lastSeen: the ticks since the target was last in sight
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

// RandomSource.triangle(mean, spread): "mean + spread * (nextDouble() - nextDouble())" - the first draw first.
double triangle(Game::MobTick& t, double mean, double spread) {
    const double a = t.next_double();
    const double b = t.next_double();
    return mean + spread * (a - b);
}

}  // namespace

// ---------------------------------------------------------------------------- the blaze

// Blaze.customServerAiStep, behind its navigation's tick: every hundred ticks of its mind it draws how far above the
// eyes of whom it is after it may be ("random.triangle(0.5, 6.891)" - the first draw is in its first tick: the 0.5 it
// is made with is never read); below that - and that one is one it may attack - it rises, by three tenths of what it
// is short of three tenths of a block a tick.
void Game::blaze_step(MobTick& t) {
    BlazeOwn& o = own<BlazeOwn>(t.mind, mobs::kClassBlaze);
    if (--o.next_change <= 0) {
        o.next_change = 100;
        o.allowed_height_offset = static_cast<float>(triangle(t, 0.5, 6.891));
    }
    const u32 target = target_of(t.row, t.mind);  // (one it may attack: canAttack is asked there)
    if (target == kNone) return;
    if (!(ents_.y[target] + static_cast<double>(size_of(target).eyes) >
          t.self.eye_y() + static_cast<double>(o.allowed_height_offset)))
        return;
    // "setDeltaMovement(getDeltaMovement().add(0.0, (0.30000001192092896 - movement.y) * 0.30000001192092896, 0.0));
    // needsSync = true"
    const u32 row = t.row;
    ents_.vx[row] = ents_.vx[row] + 0.0;
    ents_.vy[row] = ents_.vy[row] + (0.30000001192092896 - ents_.vy[row]) * 0.30000001192092896;
    ents_.vz[row] = ents_.vz[row] + 0.0;
    ents_.flags[row] |= flag::kNeedsSync;
}

// Blaze.setCharged: the bit of DATA_FLAGS_ID its client burns for - and what isOnFire says of it: powder snow it is in goes, a
// cauldron of water loses a level with each tick (Game::melt), so it does not rest while it is charged (tick_living).
void Game::set_charged(u32 row, bool charged) {
    ents_.set_monster(row, cold::kCharged, charged, ed::blaze::kFlags);
    const u32 slot = ents_.slot[row];
    if (slot >= movers_.size()) return;
    movers_[slot].body.charged = charged;
    if (charged) wake(slot);
}

// BlazeAttackGoal.canUse: it has a target, alive, that it may attack (and canContinueToUse is Goal's: canUse).
bool Goals::blaze_attack_can_use(T& t, const Row&, void*) { return t.g.target_of(t.row, t.mind) != kNone; }

void Goals::blaze_attack_start(T&, const Row&, void* state) { static_cast<BlazeAttackState*>(state)->attack_step = 0; }

void Goals::blaze_attack_stop(T& t, const Row&, void* state) {
    t.g.set_charged(t.row, false);
    static_cast<BlazeAttackState*>(state)->last_seen = 0;
}

// BlazeAttackGoal.tick: within two blocks, in sight, it hits once a second and goes for it; within its follow range,
// in sight, it charges (attackStep 1: three seconds), shoots once on each of the next three steps (a third of a second
// apart) and rests (five seconds) - looking at it all the while; farther, or out of sight, it goes where it was last
// seen for five ticks more.
void Goals::blaze_attack_tick(T& t, const Row&, void* state) {
    BlazeAttackState& s = *static_cast<BlazeAttackState*>(state);
    Game& g = t.g;
    --s.attack_time;
    const u32 target = g.target_of(t.row, t.mind);
    if (target == kNone) return;
    const bool sees = g.sees(t, target);
    if (sees)
        s.last_seen = 0;
    else
        ++s.last_seen;
    const double tx = g.ents_.x[target], ty = g.ents_.y[target], tz = g.ents_.z[target];
    const double dx = tx - t.self.x, dy = ty - t.self.y, dz = tz - t.self.z;
    const double distance = dx * dx + dy * dy + dz * dz;  // distanceToSqr
    if (distance < 4.0) {
        if (!sees) return;
        if (s.attack_time <= 0) {
            s.attack_time = 20;
            g.mob_attack(t, target);  // doHurtTarget
            if (t.row == kNone) return;
        }
        ai::set_wanted_position(t.way(), tx, ty, tz, 1.0);
        return;
    }
    const double follow = g.ents_.attrs.value(t.slot, attr::kFollowRange);  // getFollowDistance
    if (distance < follow * follow && sees) {
        // "target.getY(0.5) - blaze.getY(0.5)": between the middles of the two.
        const double yd =
            (ty + static_cast<double>(g.size_of(target).height) * 0.5) - (t.self.y + static_cast<double>(t.self.height) * 0.5);
        if (s.attack_time <= 0) {
            ++s.attack_step;
            if (s.attack_step == 1) {
                s.attack_time = 60;
                g.set_charged(t.row, true);
            } else if (s.attack_step <= 4) {
                s.attack_time = 6;
            } else {
                s.attack_time = 100;
                s.attack_step = 0;
                g.set_charged(t.row, false);
            }
            if (s.attack_step > 1) {
                const double sqd = std::sqrt(std::sqrt(distance)) * 0.5;
                const entity::Cold* c = g.ents_.cold(t.row);
                if (!(c && (c->bits & cold::kSilent)))
                    g.level_event(kLevelEventBlazeFireball, {floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)}, 0);
                // "new Vec3(random.triangle(xd, 2.297 * sqd), yd, random.triangle(zd, 2.297 * sqd))" - x drawn first.
                double direction[3];
                direction[0] = triangle(t, dx, 2.297 * sqd);
                direction[1] = yd;
                direction[2] = triangle(t, dz, 2.297 * sqd);
                g.shoot_small_fireball(t, direction);
                if (t.row == kNone) return;
            }
        }
        // "blaze.getLookControl().setLookAt(target, 10.0f, 10.0f)": its eyes.
        ai::set_look_at(t.mind, tx, ty + static_cast<double>(g.size_of(target).eyes), tz, 10.0f, 10.0f);
        return;
    }
    if (s.last_seen < 5) ai::set_wanted_position(t.way(), tx, ty, tz, 1.0);
}

const u16 Goals::kBlazeAttackState = sizeof(BlazeAttackState);

// "new SmallFireball(level, blaze, direction.normalize())": where the blaze stands, turned as it is, its - and set
// half a block above its middle ("setPos(getX(), blaze.getY(0.5) + 0.5, getZ())"); moving the way it was shot at a
// tenth of a block a tick (assignDirectionalMovement: "direction.normalize().scale(accelerationPower)"). Its item is
// the one it is made with, never set (setItem): whoever sees it is not told of it.
void Game::shoot_small_fireball(MobTick& t, const double direction[3]) {
    if (UNLIKELY(ents_.full())) return;
    double v[3] = {direction[0], direction[1], direction[2]};
    normalize(v);
    normalize(v);
    for (double& a : v) a = a * 0.1;
    const double x = t.self.x, y = t.self.y + static_cast<double>(t.self.height) * 0.5 + 0.5, z = t.self.z;
    // Entity.setRot: "setYRot(yRot % 360.0f); setXRot(xRot % 360.0f)" - and setXRot holds it to a quarter turn.
    const float yaw = std::fmod(t.self.yaw, 360.0f), pitch = phys::clamp_pitch(std::fmod(t.self.pitch, 360.0f));
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const u32 slot =
        add_shot(entity_type::kSmallFireball, uuid, x, y, z, v, yaw, pitch, default_shot_item(kShotSmallFireball), t.row);
    const u32 row = ents_.by_slot(slot);
    ents_.flags[row] |= flag::kNeedsSync;
    ents_.shot_flags[row] = static_cast<u8>(ents_.shot_flags[row] & ~shot::kItemSet);
    ents_.dirty[row] &= ~(1u << ed::fireball::kItemStack);
    t.row = ents_.by_slot(t.slot);
}

// ---------------------------------------------------------------------------- what it shoots

// AbstractHurtingProjectile.accelerationPower
double Game::fireball_power(u32 row) const {
    const entity::Cold* c = ents_.cold(row);
    return c ? c->power : 0.1;
}

// AbstractHurtingProjectile.tick: faster along its way and slower by the air (phys::hurting_begin); gone where there
// is no chunk (an owner that is gone is none: EntityReference finds no entity that is removed), and far over the top of the
// world (killIfTooHigh); the way is cut short
// at a block, and an entity in what is left of it counts; turned towards its way, put there (hurting_move), then
// Projectile.tick - is it clear of who shot it, Entity.baseTick -, a second alight ("if (shouldBurn())
// igniteForSeconds(1)" - DragonFireball.shouldBurn, AbstractWindCharge.shouldBurn, WitherSkull.shouldBurn: no), and what it hit
// is told. (A wind charge's too, behind what is its own: Game::tick_wind_charge.)
void Game::tick_fireball(u32 slot, u32 row) {
    Shot& s = shots_[slot];
    // (WitherSkull.getInertia: "isDangerous() ? 0.73f : super.getInertia()")
    const phys::Kind& kind =
        UNLIKELY(s.kind == kShotWitherSkull) && ents_.dangerous(row) ? phys::kBlueSkull : body_of_shot(s.kind);
    phys::Motion m = motion_of(row);
    phys::World w = phys_world();
    phys::Body& body = movers_[slot].body;
    float rot[2] = {ents_.yaw[row], ents_.pitch[row]};
    const double began[3] = {m.pos[0], m.pos[1], m.pos[2]};
    phys::Flight f;
    const u32 owner = shot_owner(slot);
    // (A tag's `acceleration_power` may be any double, and vanilla goes along a way of 1e300 blocks one by one, for ever: here
    // no tick makes it faster by more than this, which has it out of the chunks there are - and gone - in a few.)
    constexpr double kMostPower = 256.0;
    phys::hurting_begin(w, kind, m, body, std::clamp(fireball_power(row), -kMostPower, kMostPower), f);
    // "!level().hasChunkAt(blockPosition())" (BlockPos.containing of a place a tag may have put it at: floor_int
    // saturates, and a chunk that far is not there)
    if (!world_.find(floor_int(m.pos[0]) >> 4, floor_int(m.pos[2]) >> 4)) return remove_shot(slot);
    // killIfTooHigh: "getBlockY() > level().getMaxY() + 30"
    if (UNLIKELY(floor_int(m.pos[1]) > world_.max_y() + 30)) return fireball_killed_from_height(slot);
    double at[3];
    const u32 met = shot_meets(slot, row, f.from, f.to, m.vel, owner, at);
    const entity::Handle target = met == kNone ? 0 : ents_.handle(met);
    phys::hurting_move(w, kind, m, body, f.from, met == kNone ? f.to : at, rot);
    ents_.x[row] = m.pos[0], ents_.y[row] = m.pos[1], ents_.z[row] = m.pos[2];
    if (!s.left_owner) s.left_owner = shot_outside_owner(slot, row, owner, m.vel);  // checkLeftOwner
    const phys::Fate fate = phys::shot_base_tick(w, kind, m, body);
    store_motion(row, m, body);
    move_in_target_grid(slot, m.pos[0], m.pos[2]);
    ents_.yaw[row] = rot[0], ents_.pitch[row] = rot[1];
    if (UNLIKELY(fate == phys::Fate::kGone)) return remove_shot(slot);  // it fell out of the world
    shot_took_fire(slot, began);
    shot_fired(slot);
    if (s.kind == kShotSmallFireball || s.kind == kShotLargeFireball) ignite(row, 1.0f);
    if (UNLIKELY(movers_[slot].body.told)) {
        entities_told(slot);
        if (!is_shot(slot)) return;
    }
    if (UNLIKELY(!in_portal_.empty()) && by_portal(slot, false)) return;
    // "if (hitResult.getType() != MISS && isAlive()) hitTargetOrDeflectSelf(hitResult)"
    if (target != 0)
        shot_hit_entity(slot, target, at);
    else if (f.block.hit)
        shot_hit_block(slot, f.block);
}

// SmallFireball.onHitEntity, then onHit: what it hits is alight for five seconds and hurt by five - of a fireball,
// its owner's, or nobody's (DamageSources.fireball: UNATTRIBUTED_FIREBALL, the fireball's own) - and what it did not
// hurt has the fire it had back; what it hurt answers as to a blow (EnchantmentHelper.doPostAttackEffects: thorns -
// a fireball holds no weapon). Then it is gone.
void Game::fireball_hit_entity(u32 slot, u32 victim, const double at[3]) {
    const entity::Handle target = ents_.handle(victim);
    const u32 owner = shot_owner(slot);
    const EventSource itself = shot_source(slot);
    entity::DamageSource source;
    source.type = owner == kNone ? dmg::kUnattributedFireball : dmg::kFireball;
    source.direct = slot;
    source.cause = owner == kNone ? slot : ents_.slot[owner];
    const u32 part = shots_[slot].met_part;  // (a dragon's: no fire hurts it, and what is done to it but that, nobody sees)
    if (UNLIKELY(part != kNone)) {
        hurt_part(victim, part, source, 5.0f);
        shot_landed(slot, itself, at[0], at[1], at[2]);
        if (is_shot(slot)) remove_shot(slot);
        return;
    }
    const i32 fire_before = fire_of(victim);
    ignite(victim, 5.0f);
    if (hurt(victim, source, 5.0f)) {
        post_attack_effects(target, source, nullptr);
    } else if (const u32 now = ents_.resolve(target); now != kNone) {  // "entity.setRemainingFireTicks(remainingFireTicks)"
        const u32 vs = ents_.slot[now];
        if (vs < movers_.size() && (movers_[vs].kind != gp::kMoverNone || now < players_.size()))
            movers_[vs].body.fire_ticks = fire_before;
    }
    shot_landed(slot, itself, at[0], at[1], at[2]);
    if (is_shot(slot)) remove_shot(slot);
}

// SmallFireball.onHitBlock, then onHit: the block is told (BlockState.onProjectileHit), and where it came from, if that
// is air, a fire is lit ("setBlockAndUpdate(pos, BaseFireBlock.getState(level, pos))") - "if (!(owner instanceof Mob) ||
// getGameRules().get(MOB_GRIEFING))". Then it is gone.
void Game::fireball_hit_block(u32 slot, const world::ClipHit& hit, BlockState state) {
    shot_hits_block(slot, hit, state);
    if (!is_shot(slot)) return;
    const BlockPos pos{hit.x + world::kStepX[hit.face], hit.y + world::kStepY[hit.face], hit.z + world::kStepZ[hit.face]};
    if (!spared_by_rule(shot_owner(slot)) && world::is_air(world_.block(pos.x, pos.y, pos.z))) set_block(pos, fire_state(pos));
    if (!is_shot(slot)) return;
    shot_landed_in(slot, {hit.x, hit.y, hit.z});
    remove_shot(slot);
}

}  // namespace server
