// SPDX-License-Identifier: GPL-3.0-or-later
// Llamas (net.minecraft.world.entity.animal.equine.Llama, TraderLlama, 26.3), what they are beside being horses that carry a
// chest (mob_horse.cpp: what one is made and born with, its food, its chest, its screen, its tag), and what they spit
// (net.minecraft.world.entity.projectile.LlamaSpit). Each function is named for the method it follows:
//   Llama.spit, performRangedAttack, LlamaHurtByTargetGoal                  it spits at who hurt it, once
//   LlamaFollowCaravanGoal, joinCaravan, leaveCaravan                       it walks behind the one before it
//   TraderLlama.maybeDespawn, canDespawn                                    one that nobody takes in is gone in two days
//   LlamaSpit.tick, onHitEntity, onHitBlock                                 what it spits (Game::kShotSpit)
//   TraderLlamaDefendWanderingTraderGoal                                    who hurts the trader that leads it is spat at
//
// What is NOT here:
//   * a tame wolf, which no llama is after: nothing tames one here yet (LlamaAttackWolfGoal: "!((Wolf) target).isTame()").
#include <algorithm>
#include <cmath>

#include "phys/mth.hpp"
#include "server/mobs/goals.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace dmg = proto::gen::damage;
namespace entity_type = proto::gen::entity_type;
namespace snd = proto::gen::sound;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr i32 kCaravanLimit = 8;  // LlamaFollowCaravanGoal.CARAVAN_LIMIT

// LlamaSpit: a quarter of a block wide and high, "getDefaultGravity() { return 0.06; }", "getAirDrag() { return 0.99f; }".
constexpr phys::Kind kSpit{0.25f, 0.25f, 0.0f, 0.06, 0.500001f, false};
constexpr float kSpitDrag = 0.99f;

// The fields of LlamaFollowCaravanGoal.
struct CaravanState {
    double speed;    // speedModifier - nought: as it was made
    i32 far_checks;  // distCheckCounter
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

LlamaOwn* llama_of(ai::Mind* m) { return m && is_a(*m, mobs::kClassLlama) ? &own<LlamaOwn>(*m, mobs::kClassLlama) : nullptr; }

}  // namespace

const u16 Goals::kCaravanState = sizeof(CaravanState);

// Llama's constructor: "getNavigation().setRequiredPathLength(40.0f)" - it looks for its way as far as that, and at as many
// nodes. TraderLlama's: "despawnDelay = 47999".
void Game::llama_made(ai::Mind& m) {
    m.nav.required_path_length = 40.0f;
    mind_attributes(ents_.by_slot(m.slot));
    if (is_a(m, mobs::kClassTraderLlama))
        own<TraderLlamaOwn>(m, mobs::kClassTraderLlama).despawn_delay = horses::kTraderLlamaStays;
}

// ---------------------------------------------------------------------------- it spits

// Llama.performRangedAttack, spit: from before its mouth, at a third of the height of who is meant and a fifth of the way
// there higher.
void Game::llama_spit(MobTick& t, u32 target) {
    if (UNLIKELY(ents_.full())) return;
    const double turned = static_cast<double>(t.mind.body_yaw * 0.017453292f);
    const double ahead = static_cast<double>(t.self.width + 1.0f) * 0.5;
    const double at[3] = {t.self.x - ahead * static_cast<double>(phys::mth_sin(turned)), t.self.eye_y() - 0.10000000149011612,
                          t.self.z + ahead * static_cast<double>(phys::mth_cos(turned))};
    const double xd = ents_.x[target] - t.self.x, zd = ents_.z[target] - t.self.z;
    const double yd = ents_.y[target] + static_cast<double>(size_of(target).height) * 0.3333333333333333 - at[1];
    const double yo = std::sqrt(xd * xd + zd * zd) * 0.20000000298023224;
    const double towards[3] = {xd, yd + yo, zd};
    shoot_towards(entity_type::kLlamaSpit, at, towards, {}, 1.5f, 10.0f, t.row);  // (rangedAttackUncertainty: ten)
    if ((t.row = ents_.by_slot(t.slot)) == kNone) return;
    if (const entity::Cold* c = ents_.cold(t.row); !(c && (c->bits & entity::cold::kSilent)))
        mob_play_sound(t.row, snd::kEntityLlamaSpit, 1.0f, 1.0f + (random_float() - random_float()) * 0.2f);
    if (LlamaOwn* l = llama_of(&t.mind)) l->did_spit = true;
}

// LlamaHurtByTargetGoal.canContinueToUse: once it has spat it is even with who hurt it. (Whatever it spat at: at a wolf, too,
// and then its next anger is over as it begins.)
bool Goals::llama_hurt_by_can_continue(T& t, const Row& row, void* state) {
    if (LlamaOwn* l = llama_of(&t.mind); l && l->did_spit) {
        l->did_spit = false;
        return false;
    }
    return target_can_continue(t, row, state);
}

// ---------------------------------------------------------------------------- it follows the one before it

// LlamaFollowCaravanGoal.firstIsLeashed: whether the one at the head of the row before `row` is led - the ninth is not asked.
bool Goals::caravan_is_led(Game& g, u32 row, i32 counter) {
    for (; counter <= kCaravanLimit; ++counter) {
        const LlamaOwn* l = llama_of(g.mind_of(g.ents_.slot[row]));
        if (!l || !l->caravan_head) return false;
        row = g.ents_.resolve(l->caravan_head);
        if (row == kNone) return false;
        if (g.leashed(row)) return true;
    }
    return false;
}

// It gets behind the nearest llama within nine blocks that is the last of a caravan, or else that is led and has nobody behind it
// - further than two blocks from it, and not where the row is long enough.
bool Goals::caravan_can_use(T& t, const Row&, void*) {
    Game& g = t.g;
    LlamaOwn* const l = llama_of(&t.mind);
    if (LIKELY(g.ents_.leads.none()) || g.leashed(t.row) || l->caravan_head) return false;  // (no caravan is without a lead)
    world::Aabb area = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
    area = world::inflated(area, 9.0, 4.0, 9.0);
    u32 closest = kNone;
    double nearest = 1.7976931348623157E308;
    g.living_in(area, g.caravan_);
    const auto among = [&](bool in_caravan) {
        for (const entity::Handle who : g.caravan_) {
            const u32 row = g.ents_.resolve(who);
            if (row == t.row || !entity::is_llama(g.ents_.type[row])) continue;
            const LlamaOwn* other = llama_of(g.mind_of(g.ents_.slot[row]));
            if (!other || other->caravan_tail || !(in_caravan ? other->caravan_head != 0 : g.leashed(row))) continue;
            const double dx = t.self.x - g.ents_.x[row], dy = t.self.y - g.ents_.y[row], dz = t.self.z - g.ents_.z[row];
            const double d = dx * dx + dy * dy + dz * dz;
            if (d > nearest) continue;
            nearest = d, closest = row;
        }
    };
    among(true);
    if (closest == kNone) among(false);
    if (closest == kNone || nearest < 4.0) return false;
    if (!g.leashed(closest) && !caravan_is_led(g, closest, 1)) return false;
    // joinCaravan
    l->caravan_head = g.ents_.handle(closest);
    llama_of(g.mind_of(g.ents_.slot[closest]))->caravan_tail = g.ents_.handle(t.row);
    return true;
}

// As long as the first is led. One that is left behind by more than twenty-six blocks goes faster, three times - for twenty ticks
// of its mind each - and then gives up.
bool Goals::caravan_can_continue(T& t, const Row& row, void* state) {
    CaravanState& s = *static_cast<CaravanState*>(state);
    Game& g = t.g;
    const LlamaOwn* const l = llama_of(&t.mind);
    const u32 head = l->caravan_head ? g.ents_.resolve(l->caravan_head) : kNone;
    if (head == kNone || !g.alive(head) || !caravan_is_led(g, t.row, 0)) return false;
    const double dx = t.self.x - g.ents_.x[head], dy = t.self.y - g.ents_.y[head], dz = t.self.z - g.ents_.z[head];
    if (dx * dx + dy * dy + dz * dz > 676.0) {
        const double speed = s.speed == 0.0 ? row.speed : s.speed;
        if (speed <= 3.0) {
            s.speed = speed * 1.2;
            s.far_checks = ai::reduced_tick_delay(40);
            return true;
        }
        if (s.far_checks == 0) return false;
    }
    if (s.far_checks > 0) --s.far_checks;
    return true;
}

// leaveCaravan
void Goals::caravan_stop(T& t, const Row&, void* state) {
    LlamaOwn* const l = llama_of(&t.mind);
    if (const u32 head = l->caravan_head ? t.g.ents_.resolve(l->caravan_head) : kNone; head != kNone)
        if (LlamaOwn* before = llama_of(t.g.mind_of(t.g.ents_.slot[head]))) before->caravan_tail = 0;
    l->caravan_head = 0;
    static_cast<CaravanState*>(state)->speed = 2.1;
}

// To two blocks behind it. One that somebody has tied to a fence meanwhile stays where it is ("getLeashHolder() instanceof
// LeashFenceKnotEntity").
void Goals::caravan_tick(T& t, const Row& row, void* state) {
    Game& g = t.g;
    const LlamaOwn* const l = llama_of(&t.mind);
    if (const entity::Lead* lead = g.ents_.leads.find(g.ents_.slot[t.row]); lead && lead->held() && lead->knot) return;
    const u32 head = l->caravan_head ? g.ents_.resolve(l->caravan_head) : kNone;
    if (head == kNone) return;
    double delta[3] = {g.ents_.x[head] - t.self.x, g.ents_.y[head] - t.self.y, g.ents_.z[head] - t.self.z};
    // Entity.distanceTo: of floats
    const float fx = static_cast<float>(t.self.x - g.ents_.x[head]), fy = static_cast<float>(t.self.y - g.ents_.y[head]),
                fz = static_cast<float>(t.self.z - g.ents_.z[head]);
    const double far = static_cast<double>(std::sqrt(fx * fx + fy * fy + fz * fz));
    normalize(delta);
    const double way = std::max(far - 2.0, 0.0);
    const double speed = static_cast<CaravanState*>(state)->speed;
    ai::nav_move_to(t.way(), t.goer(), t.env, t.self.x + delta[0] * way, t.self.y + delta[1] * way, t.self.z + delta[2] * way, 1,
                    speed == 0.0 ? row.speed : speed);
}

// ---------------------------------------------------------------------------- a trader's

// Who leads it, if that is a wandering trader (TraderLlama.isLeashedToWanderingTrader).
u32 Game::traders_lead(u32 row) const {
    if (LIKELY(ents_.leads.none())) return kNone;
    const entity::Lead* lead = ents_.leads.find(ents_.slot[row]);
    const u32 holder = lead && lead->at == entity::Lead::kHeld ? ents_.resolve(lead->holder) : kNone;
    return holder != kNone && ents_.type[holder] == entity_type::kWanderingTrader ? holder : kNone;
}

// TraderLlama.maybeDespawn, behind AbstractHorse's aiStep: a tick less of the time it stays, where nobody has made it theirs -
// not tame, no player on it, its age not locked, not one that is to stay, led by nobody but a trader. One that is stays as long
// as the trader does ("getLeashHolder().getDespawnDelay() - 1": a tick less, so its lead is not left behind): of one that an egg
// or a command made that is nought, and it is gone at once.
void Game::trader_llama_step(u32 row, ai::Mind& m) {
    const entity::Cold* c = ents_.cold(row);
    if (ents_.horse_flag(row, entity::horse::kTame) || (c && (c->bits & (entity::cold::kAgeLocked | entity::cold::kPersistent))))
        return;
    if (UNLIKELY(is_vehicle(row)) && first_passenger(row) < players_.size()) return;  // hasExactlyOnePlayerPassenger
    const u32 trader = traders_lead(row);
    if (leashed(row) && trader == kNone) return;  // isLeashedToSomethingOtherThanTheWanderingTrader
    TraderLlamaOwn& o = own<TraderLlamaOwn>(m, mobs::kClassTraderLlama);
    o.despawn_delay = java_sub(trader != kNone ? trader_stays(trader) : o.despawn_delay, 1);
    if (LIKELY(o.despawn_delay > 0)) return;
    const u32 slot = ents_.slot[row];
    let_go(slot, false);  // removeLeash
    remove_entity(slot);
}

// TraderLlamaDefendWanderingTraderGoal.canUse: "ownerLastHurtBy = owner.getLastHurtByMob()" - of the trader that leads it -,
// "return owner.getLastHurtByMobTimestamp() != timestamp && canAttack(ownerLastHurtBy, TargetingConditions.DEFAULT)": another hit
// than the one it answered last. (Which one that is is asked first: it is the same in nearly every look.)
bool Goals::defend_trader_can_use(T& t, const Row&, void* state) {
    TargetState& s = *static_cast<TargetState*>(state);
    Game& g = t.g;
    const u32 trader = g.traders_lead(t.row);
    if (LIKELY(trader == kNone) || g.vitals_of(trader).by_mob_tick == s.timestamp) return false;
    const u32 by = g.last_hurt_by_mob(trader);
    s.target = by == kNone ? 0 : g.ents_.handle(by);
    return may_attack(t, by);
}

void Goals::defend_trader_start(T& t, const Row&, void* state) {
    TargetState& s = *static_cast<TargetState*>(state);
    Game& g = t.g;
    g.set_target(t.row, t.mind, s.target ? g.ents_.resolve(s.target) : kNone);
    if (const u32 trader = g.traders_lead(t.row); trader != kNone) s.timestamp = g.vitals_of(trader).by_mob_tick;
    s.unseen_ticks = 0;  // TargetGoal.start
}

constinit const GoalOps kGoalOpsTraderLlamaDefendWanderingTrader = {
    .can_use = Goals::defend_trader_can_use,
    .can_continue = Goals::target_can_continue,
    .start = Goals::defend_trader_start,
    .stop = Goals::target_stop,
    .state_size = sizeof(TargetState),
};

// ---------------------------------------------------------------------------- what it spits

// LlamaSpit.tick: Projectile's first; then what is in its way is told before it is there; it is turned; gone where it touches no
// air at all, and in water; else slower, pulled down, and there. What it is moved by is what it was moved by as the tick began: a
// breeze that throws it back turns it about, and it flies on all the same ("movement" is read ahead of the hit).
void Game::tick_spit(u32 slot, u32 row) {
    Shot& s = shots_[slot];
    phys::Motion m = motion_of(row);
    phys::World w = phys_world();
    const u32 owner = shot_owner(slot);
    shot_fired(slot);
    if (!s.left_owner) s.left_owner = shot_outside_owner(slot, row, owner, m.vel);  // checkLeftOwner
    if (UNLIKELY(phys::shot_base_tick(w, kSpit, m, movers_[slot].body) == phys::Fate::kGone)) return remove_shot(slot);
    store_motion(row, m, movers_[slot].body);
    shot_took_fire(slot, m.pos);  // (in water, where it ends, it is heard to splash first)
    const double movement[3] = {m.vel[0], m.vel[1], m.vel[2]};
    // ProjectileUtil.getHitResultOnMoveVector: the way is cut short at a block, and an entity in what is left counts.
    const double from[3] = {m.pos[0], m.pos[1], m.pos[2]};
    const double to[3] = {from[0] + movement[0], from[1] + movement[1], from[2] + movement[2]};
    const world::ClipHit block = world::clip(world_, from, to, world::ClipBlock::kCollider, world::ClipFluid::kNone);
    const double end[3] = {block.hit ? block.at[0] : to[0], block.hit ? block.at[1] : to[1], block.hit ? block.at[2] : to[2]};
    double at[3];
    if (const u32 met = shot_meets(slot, row, from, end, movement, owner, at); met != kNone)
        shot_hit_entity(slot, ents_.handle(met), at);
    else if (block.hit)
        shot_hit_block(slot, block);
    if (!is_shot(slot)) return;  // onHitBlock: "discard()"
    row = ents_.by_slot(slot);
    const double now[3] = {ents_.vx[row], ents_.vy[row], ents_.vz[row]};
    float rot[2] = {ents_.yaw[row], ents_.pitch[row]};
    phys::turn_along(now, rot);  // updateRotation
    ents_.yaw[row] = rot[0], ents_.pitch[row] = rot[1];
    if (UNLIKELY(movers_[slot].body.in_water) || !touches_air(box_of(row))) return remove_shot(slot);
    const double drag = static_cast<double>(kSpitDrag);
    const bool falls = !(ents_.flags[row] & entity::flag::kNoGravity);
    ents_.vx[row] = movement[0] * drag, ents_.vz[row] = movement[2] * drag;
    ents_.vy[row] = movement[1] * drag + (falls ? -kSpit.gravity : 0.0);
    ents_.x[row] = to[0], ents_.y[row] = to[1], ents_.z[row] = to[2];
}

// "level().findBlocksIn(getBoundingBox()).filterState(BlockState::isAir)": whether any block that the box is in is air - and out
// of the world all of it is.
bool Game::touches_air(const world::Aabb& box) const {
    const i32 x0 = floor_int(box.min[0]), y0 = floor_int(box.min[1]), z0 = floor_int(box.min[2]);
    const i32 x1 = floor_int(box.max[0]), y1 = floor_int(box.max[1]), z1 = floor_int(box.max[2]);
    for (i32 y = y0; y <= y1; ++y)
        for (i32 z = z0; z <= z1; ++z)
            for (i32 x = x0; x <= x1; ++x)
                if (world::is_air(world_.block(x, y, z))) return true;
    return false;
}

// LlamaSpit.onHitEntity: a point of its llama's, where that one lives still. It is not gone by it: it goes through whom it hits,
// and hurts them again if they are in its way once their half a second is over.
void Game::spit_hit_entity(u32 slot, u32 victim) {
    const u32 by = shot_owner(slot);
    if (by == kNone || !living(by)) return;
    entity::DamageSource source;
    source.type = dmg::kSpit;
    source.direct = slot;
    source.cause = ents_.slot[by];
    if (const u32 part = shots_[slot].met_part; UNLIKELY(part != kNone)) {  // (a dragon's: it answers no thorns)
        hurt_part(victim, part, source, 1.0f);
        return;
    }
    const entity::Handle target = ents_.handle(victim);
    if (hurt(victim, source, 1.0f)) post_attack_effects(target, source, nullptr);
}

}  // namespace server
