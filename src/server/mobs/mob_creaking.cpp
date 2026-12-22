// SPDX-License-Identifier: GPL-3.0-or-later
// The creaking (net.minecraft.world.entity.monster.creaking.Creaking, CreakingAi, 26.3): a monster with a Brain that is after
// whoever has looked at it from near, and does not move while anybody it may attack looks at it. One that a creaking heart made
// (server/blocks/creaking_hearts.cpp) no blow hurts - the heart feels it -, no fire burns and no portal takes; it searches its
// way within thirty-two blocks of the heart (ai/walk_nodes.cpp: Walker::bound), and is gone with it. Each function is named for
// the method it follows:
//   Creaking.aiStep, checkCanMove, activate, deactivate, tick, tickDeath (Game::tick_vitals counts), tearDown,
//   creakingDeathEffects, hurtServer, blameSourceForDamage, playerIsStuckInYou, setTransient, and its tag
//   CreakingAi.updateActivity; CreakingAi$1, a Swim that jumps only while it may move
//
// What its class does not let happen while it may not move is asked where that happens (Game::creaking_frozen): its navigation
// and its three controls (Game::think), its body's rotation (Game::turn_body), a push and a knock (Game::push, push_entities,
// knockback).
//
// Whether it may move, is after somebody, falls to pieces and has a home are four bits of Cold::state (entity::creaking).
//
// What is NOT here:
//   * attackAnimationRemainingTicks, its eyes that glow and flicker, its animations: a client's (entity events 4 and 66);
//   * isAlliedTo: nobody is of a team.
#include <algorithm>

#include "server/mobs/behaviors.hpp"

#include "ai/navigation.hpp"
#include "entity/damage.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace creaking = entity::creaking;
namespace dmg = proto::gen::damage;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr double kActivationRangeSqr = 144.0;  // ACTIVATION_RANGE_SQ
constexpr i32 kInvulnerableTicks = 8;          // INVULNERABILITY_ANIMATION_DURATION
constexpr i32 kMaxStuck = 4;                   // MAX_PLAYER_STUCK_COUNTER
constexpr u8 kEventInvulnerable = 66;          // "level().broadcastEntityEvent(this, 66)"

template <std::size_t N>
bool one_of(const unsigned short (&items)[N], u32 item) {
    return std::find(std::begin(items), std::end(items), item) != std::end(items);
}

}  // namespace

// Creaking's constructor: "getNavigation().setCanFloat(true)" (its controls are Game::think's; "xpReward = 0": gen_experience).
void Game::creaking_made(ai::Mind& m) {
    m.nav.can_float = true;
    m.steer.floats = true;
}

// Creaking.tick, before all of the rest: one whose heart is gone, or has another creaking, has no health left. (And dies of it in
// this very tick: one that was at rest is ticked in full from here on.)
void Game::creaking_before(u32 row) {
    if (!heart_bound(row) || !(health(row) > 0.0f) || has_heart(row)) return;
    set_health(row, 0.0f);
    wake(ents_.slot[row]);
}

// ---------------------------------------------------------------------------- may it move?

// Creaking.aiStep, before Monster's - also of one that lies dying or whose tag says NoAI: a tick fewer that a blow does nothing
// to it; then whether it may move now. As that changes it is heard to, and one that stops, stops where it is (Mob.stopInPlace).
void Game::creaking_looks(MobTick& t) {
    ai::Mind& m = t.mind;
    CreakingOwn& o = own<CreakingOwn>(m, mobs::kClassCreaking);
    if (o.invulnerable > 0) --o.invulnerable;
    const bool could = !ents_.creaking(t.row, creaking::kFrozen), can = creaking_can_move(t);
    if (can != could) {
        game_event_of(events::kEntityAction, t.row);
        if (!can) {
            ai::nav_stop(t.way().nav, path_pool_);
            m.steer.xxa = m.steer.yya = m.steer.zza = 0.0f;  // (Mob.setSpeed: "super.setSpeed(speed); setZza(speed)")
            m.steer.speed = 0.0f;
            ents_.vx[t.row] = ents_.vy[t.row] = ents_.vz[t.row] = 0.0;
            still_turning(t.slot);
        }
        make_sound(t.row, can ? gen::sound::kEntityCreakingUnfreeze : gen::sound::kEntityCreakingFreeze);
    }
    ents_.set_creaking(t.row, creaking::kFrozen, !can);
}

// Creaking.checkCanMove: of the players its sensor last found, those it may attack - but, once it is after somebody, none
// that hides their look (#gaze_disguise_equipment on the head). One of them who looks at it, through glass too, holds it
// where it is; if it was after nobody, only one within twelve blocks does, and it is after them from now on.
bool Game::creaking_can_move(MobTick& t) {
    const bool active = ents_.creaking(t.row, creaking::kActive);
    const ai::Memory* players = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestPlayers);
    bool potential = false;
    for (u32 i = 0, n = players ? players->v.list.count : 0; i < n; ++i) {
        const u32 pi = ents_.resolve(players->v.list.items[i]);
        if (pi == kNone || !can_attack(t.row, pi)) continue;
        potential = true;
        // LivingEntity.PLAYER_NOT_WEARING_DISGUISE_ITEM
        if (active)
            if (const ItemStack& head = equipment(pi, item::equip::kHead);
                UNLIKELY(!head.empty()) && one_of(mobs::kGazeDisguise, head.item()))
                continue;
        // One that is after nobody is held by nobody further off, look as they may: how far is asked first here, for a look is
        // three heights and a line of sight to each.
        const double y = t.self.y, eyes = t.self.eye_y();
        const double dx = ents_.x[pi] - t.self.x, dy = ents_.y[pi] - y, dz = ents_.z[pi] - t.self.z;
        if (!active && dx * dx + dy * dy + dz * dz >= kActivationRangeSqr) continue;
        // "{getEyeY(), getY() + 0.5 * getScale(), (getEyeY() + getY()) / 2.0}" (its scale is 1: nothing changes it)
        const double heights[] = {eyes, y + 0.5, (eyes + y) / 2.0};
        if (!looking_at(t.row, pi, 0.5, false, world::ClipBlock::kVisual, heights)) continue;
        if (!active) creaking_activates(t, pi);
        return false;
    }
    if (active && !potential) creaking_deactivates(t);
    return true;
}

// Creaking.activate / deactivate
void Game::creaking_activates(MobTick& t, u32 pi) {
    ai::set_entity(*t.brain, *t.def, mobs::kMemoryAttackTarget, ents_.handle(pi));
    game_event_of(events::kEntityAction, t.row);
    make_sound(t.row, gen::sound::kEntityCreakingActivate);
    ents_.set_creaking(t.row, creaking::kActive, true);
}
void Game::creaking_deactivates(MobTick& t) {
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryAttackTarget);
    game_event_of(events::kEntityAction, t.row);
    make_sound(t.row, gen::sound::kEntityCreakingDeactivate);
    ents_.set_creaking(t.row, creaking::kActive, false);
}

// customServerAiStep, behind "getBrain().tick(level, this)": CreakingAi.updateActivity - while it may not move it is idle,
// whatever it is after; else FIGHT, or IDLE.
void Game::creaking_step(MobTick& t) {
    if (creaking_frozen(t.row))
        ai::use_default_activity(*t.brain, *t.def);
    else
        ai::set_active_to_first_valid(*t.brain, *t.def, {t.def->type->update, t.def->type->update_count});
}

// CreakingAi$1.checkExtraStartConditions: "body.canMove() && super.checkExtraStartConditions(level, body)" - and, of a Swim,
// canStillUse.
bool Behaviors::creaking_swim_can_start(T& t, const Row& row, void* state) {
    return can_move(t) && swim_can_start(t, row, state);
}

bool Behaviors::can_move(const T& t) { return !t.g.creaking_frozen(t.row); }

// ---------------------------------------------------------------------------- a blow

// Creaking.blameSourceForDamage: "resolveMobResponsibleForDamage(source); return resolvePlayerResponsibleForDamage(source)" -
// which answers with the player who hit it last, for the hundred ticks that is remembered, though this blow be another's. (A wolf
// that is somebody's has no mind yet, and hits nobody.) Their row; kNone.
u32 Game::creaking_blames(u32 row, const DamageSource& source) {
    hurt_by_mob(row, source);
    entity::Vitals& v = vitals_of(row);
    if (const u32 by = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
        by != kNone && by < players_.size()) {
        v.by_player = refer_to(by);
        v.by_player_time = entity::kPlayerMemory;
        wake(ents_.slot[row]);
    }
    const u32 who = referred(v.by_player);
    return who != kNone && who < players_.size() ? who : kNone;
}

// Creaking.hurtServer: one that is bound to a heart takes no harm of what somebody alive or something that flies does to it, or a
// player had done; it sways, and its heart feels a player's blow. Anything else does nothing at all to it - but what
// bypasses invulnerability, which hurts it like any other.
bool Game::creaking_hurt(u32 row, const DamageSource& source, float damage) {
    ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !heart_bound(row) || source.is(dmg::kTagBypassesInvulnerability)) return hurt_living(row, source, damage);
    CreakingOwn& o = own<CreakingOwn>(*m, mobs::kClassCreaking);
    // "isInvulnerableTo(level, source) || invulnerabilityAnimationRemainingTicks > 0 || isDeadOrDying()"
    if (invulnerable_to_base(row, source) || immune_to(row, source) || o.invulnerable > 0 || dead_or_dying(row)) return false;
    const u32 player = creaking_blames(row, source);
    // "directEntity instanceof LivingEntity || directEntity instanceof Projectile || responsiblePlayer != null"
    const u32 direct = source.direct == entity::kNoEntity ? kNone : ents_.by_slot(source.direct);
    if (!(direct != kNone && (living(direct) || is_shot(source.direct))) && player == kNone) return false;
    o.invulnerable = kInvulnerableTicks;
    wake(ents_.slot[row]);
    entity_event(row, kEventInvulnerable);
    game_event_of(events::kEntityAction, row);
    const entity::Cold& c = *ents_.cold(row);
    if (const CreakingHeart* h = heart_at({c.home_pos[0], c.home_pos[1], c.home_pos[2]});
        h && heart_protector(h->gadget) == row) {
        if (player != kNone) heart_hurt(h->gadget);
        // Mob.playHurtSound: "resetAmbientSoundTime(); super.playHurtSound(source)"
        m->ambient_sound_time = -static_cast<i32>(mobs::kMobs[mobs::kMobOf[m->type]].ambient_interval);
        make_sound(row, hurt_sound(row, source, false));
    }
    return true;
}

// ---------------------------------------------------------------------------- its end

// Creaking.creakingDeathEffects(source), and what CreakingHeartBlockEntity.removeProtector does behind it: it dies of what took
// its heart, twitches - forty-five ticks of its death, for one that falls to pieces (Game::tick_vitals) -, and is torn down then.
void Game::creaking_dies(u32 row, const DamageSource& source) {
    const entity::Handle self = ents_.handle(row);
    creaking_blames(row, source);
    die(row, source);
    if ((row = ents_.resolve(self)) == kNone) return;
    make_sound(row, gen::sound::kEntityCreakingTwitch);
    ents_.set_creaking(row, creaking::kTearingDown, true);  // setTearingDown
    set_health(row, 0.0f);
    wake(ents_.slot[row]);
}

// Creaking.tearDown: chips of pale oak and of a heart where it stood, its death heard, and it is gone.
void Game::creaking_tear_down(u32 row) {
    const world::Aabb box = box_of(row);
    double middle[3], spread[3];
    for (u32 a = 0; a < 3; ++a) {
        middle[a] = box.min[a] + 0.5 * (box.max[a] - box.min[a]);
        spread[a] = (box.max[a] - box.min[a]) * 0.3;
    }
    // "Blocks.CREAKING_HEART.defaultBlockState().setValue(CreakingHeartBlock.STATE, CreakingHeartState.AWAKE)" - from the first
    // of the three, uprooted, to the last.
    constexpr u32 kAwakeHeart = gen::block::kCreakingHeart + 2 * gen::props::creaking_heart::kCreaking_heart_stateStride;
    send_particles(gen::particle::kBlockCrumble, middle[0], middle[1], middle[2], 100, spread[0], spread[1], spread[2], 0.0, 0,
                   gen::block::kPaleOakWood);
    send_particles(gen::particle::kBlockCrumble, middle[0], middle[1], middle[2], 10, spread[0], spread[1], spread[2], 0.0, 0,
                   kAwakeHeart);
    make_sound(row, hurt_sound(row, {}, true));
    remove_entity(ents_.slot[row]);
}

// Creaking.playerIsStuckInYou, which its heart asks each time it looks about: whether somebody's eyes have been in it the fifth
// time running.
bool Game::player_stuck_in(u32 row) {
    ai::Mind* m = mind_of(ents_.slot[row]);
    const ai::Brain* b = m ? brain_of(*m) : nullptr;
    if (!b) return false;
    CreakingOwn& o = own<CreakingOwn>(*m, mobs::kClassCreaking);
    const ai::Memory* players = ai::memory_of(*b, brain_def(b->def), mobs::kMemoryNearestPlayers);
    const world::Aabb box = box_of(row);
    for (u32 i = 0, n = players ? players->v.list.count : 0; i < n; ++i) {
        const u32 pi = ents_.resolve(players->v.list.items[i]);
        if (pi == kNone) continue;
        const double eye[3] = {ents_.x[pi], eye_y(pi), ents_.z[pi]};
        bool within = true;  // AABB.contains
        for (u32 a = 0; a < 3; ++a) within &= eye[a] >= box.min[a] && eye[a] < box.max[a];
        if (within) return ++o.stuck > kMaxStuck;
    }
    o.stuck = 0;
    return false;
}

// ---------------------------------------------------------------------------- its home, and its tag

// Creaking.setTransient: from now on it is bound to the heart at `home` - it is on fire no more (fireImmune), and what would hurt
// it is no way it avoids (gen::mobs::kHeartBoundMalus: Game::self_of).
void Game::set_transient(u32 row, BlockPos home) {
    ents_.set_creaking_home(row, {home.x, home.y, home.z});
    if (const u32 slot = ents_.slot[row]; slot < movers_.size()) movers_[slot].body.fire_immune = true;
    wake(ents_.slot[row]);
}

// Creaking.addAdditionalSaveData: "output.storeNullable("home_pos", BlockPos.CODEC, getHomePos())". (Whether it moves, is after
// somebody or falls to pieces is not saved.)
void Game::write_creaking_tag(u32 row, nbt::Writer& w) const {
    if (heart_bound(row)) w.put_int_array("home_pos", ents_.cold(row)->home_pos);
}

}  // namespace server
