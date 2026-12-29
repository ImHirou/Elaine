// SPDX-License-Identifier: GPL-3.0-or-later
// A firework rocket. Ports of (26.3):
//   FireworkRocketEntity (its constructors, tick, explode, dealExplosionDamage, onHitEntity, onHitBlock,
//   calculateHorizontalHurtKnockbackDirection), FireworkRocketItem (useOn, use, asProjectile), Entity.getHandHoldingItemAngle
//
// A rocket is a Shot (server/entities/projectiles.cpp): add_shot makes it, tick_shot hands it its tick, what it hits comes back
// here. How it flies is phys::rocket_*. It is one of three: one that goes up by itself, faster every tick; one that was shot at
// an angle (Entity data: shot::kAtAngle - a crossbow's, a dispenser's), which flies on as it was shot; and one that somebody
// who glides holds (its `fuse` column: whom, as a client is told, id + 1), which is where that one is, and takes it along.
//
// The boost, and who makes it: a client is told whom the rocket is attached to, and for as long as it has that rocket it draws
// its own player on by itself, every tick (FireworkRocketEntity.tick runs there too). So what a boost feels like is said by two
// packets, the one that shows the rocket and the one that takes it away - and what is done here to the velocity the server has
// of the player is for what that is asked for: how hard it hits a wall, what those who see it are told of it, how far it may go.
//
// How long it lives is drawn as it is made: ten ticks for each measure of gunpowder and one more, and up to eleven. What it does
// when that is over, or when it hits: whoever sees it is told (entity event 17) and draws the stars by the stack it is shown
// as; with stars in it, it hurts what is within five blocks and in its sight.
//
// What is NOT here: that the block it hits has it inside once more than its way says (onHitBlock: BlockState.entityInside - of
// the blocks that stop a rocket honey alone does anything about it then: it would slow one that comes down along its side for
// good).
#include <algorithm>
#include <cmath>

#include "item/ammo.hpp"
#include "phys/mth.hpp"
#include "server/game.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace dmg = proto::gen::damage;
namespace shot = entity::shot;
namespace flag = entity::flag;

// FireworkRocketEntity(level, x, y, z, stack) and those that call it: a rocket at `at` that shows `stack` - all of it, however
// many that are -, `owner`'s (a row; kNone: nobody's), about to go up, with the time it has drawn. `towards`: shot that way
// before it is in the level (Projectile.spawnProjectileUsingShoot, CrossbowItem.shootProjectile). Returns its slot.
u32 Game::make_rocket(const double at[3], ItemStack stack, u32 owner, bool at_angle, const double* towards, float power,
                      float uncertainty) {
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    // "int flightCount = 1; if (fireworks != null) flightCount += fireworks.flightDuration();
    // setDeltaMovement(random.triangle(0.0, 0.002297), 0.05, random.triangle(0.0, 0.002297));
    // lifetime = 10 * flightCount + random.nextInt(6) + random.nextInt(7)" (an int's sums, which wrap)
    const u32 flights = 1u + static_cast<u32>(item::fireworks_of(stack).flight);
    double drawn[4];
    for (double& d : drawn) d = random_double();
    phys::Motion m{{at[0], at[1], at[2]}, {0.0 + 0.002297 * (drawn[0] - drawn[1]), 0.05, 0.0 + 0.002297 * (drawn[2] - drawn[3])}};
    float rot[2] = {0.0f, 0.0f};
    const u32 more = random_int(6), most = random_int(7);
    if (towards) {
        double off[6];
        for (double& d : off) d = random_double();
        phys::shoot(m, rot, towards[0], towards[1], towards[2], power, uncertainty, off);
    }
    const u32 slot =
        add_shot(entity_type::kFireworkRocket, uuid, at[0], at[1], at[2], m.vel, rot[0], rot[1], std::move(stack), owner);
    shots_[slot].lifetime = static_cast<i32>(10u * flights + more + most);
    const u32 row = ents_.by_slot(slot);
    if (at_angle) ents_.set_arrow_flag(row, shot::kAtAngle, true);
    if (towards) ents_.flags[row] |= flag::kNeedsSync;  // (Projectile.shoot)
    spawned_of(slot, ents_.item[row]);                  // applyOnProjectileSpawned(level, stack): with flame in it, it burns
    return slot;
}

// FireworkRocketItem.useOn: set off where it was clicked, a little off that face - by anybody but who glides, whose click on
// a block is for itself (PASS: its client says use_item next).
Game::Used Game::use_rocket_on(u32 pi, const sb::UseItemOn& u, const ItemStack& held) {
    if (players_[pi].own.glides) return Used::kPass;
    // Where in the block it was clicked is the client's word, and a NaN passes for one on the way here, as in vanilla
    // (Game::on_use_item_on) - where a rocket is then made at no place there is. Here none is, and none is used up.
    if (UNLIKELY(!std::isfinite(u.cursor_x) || !std::isfinite(u.cursor_y) || !std::isfinite(u.cursor_z))) return Used::kFail;
    if (UNLIKELY(!may_use(pi, held))) return Used::kFail;
    if (UNLIKELY(ents_.full())) return Used::kSuccess;
    // "clickLocation.x + (double) direction.getStepX() * 0.15"
    const double at[3] = {
        (static_cast<double>(u.pos.x) + static_cast<double>(u.cursor_x)) + static_cast<double>(world::kStepX[u.direction]) * 0.15,
        (static_cast<double>(u.pos.y) + static_cast<double>(u.cursor_y)) + static_cast<double>(world::kStepY[u.direction]) * 0.15,
        (static_cast<double>(u.pos.z) + static_cast<double>(u.cursor_z)) +
            static_cast<double>(world::kStepZ[u.direction]) * 0.15};
    make_rocket(at, held, pi, false);
    return Used::kSuccess;
}

// FireworkRocketItem.use: who glides holds on to one. False: nobody does (PASS).
bool Game::use_rocket(u32 pi, const ItemStack& held, u32 hand) {
    if (!players_[pi].own.glides) return false;
    if (UNLIKELY(!may_use(pi, held))) return false;
    // "if (player.dropAllLeashConnections(null)) level.playSound(null, player, SoundEvents.LEAD_BREAK, SoundSource.NEUTRAL, 1,
    // 1)"
    if (UNLIKELY(drop_all_leads(pi, kNone)))
        entity_sound(ents_.slot[pi], gen::sound::kItemLeadBreak, cb::Sound::kSourceNeutral, 1.0f, 1.0f);
    if (LIKELY(!ents_.full())) {
        const double at[3] = {ents_.x[pi], ents_.y[pi], ents_.z[pi]};
        const u32 slot = make_rocket(at, held, pi, false);
        // "entityData.set(DATA_ATTACHED_TO_TARGET, OptionalInt.of(stuckTo.getId())); attachedToEntity = stuckTo"
        shots_[slot].attached = ents_.handle(pi);
        ents_.set_attached_to(ents_.by_slot(slot), static_cast<u32>(ents_.net_id(pi)));
    }
    consume(pi, hand);
    award_stat(pi, stat::used(gen::item::kFireworkRocket));
    return true;
}

// Whom the rocket is attached to, as a row: while it is here, and alive or dying. Who has come back from death since is somebody
// else (another ServerPlayer). Who has changed dimension is not (ServerPlayer.teleport keeps the object): in vanilla a rocket it
// left behind goes on where that one is by now, in the dimension it was set off in, and adds to its velocity with every tick.
// Here it is let go of: a game has nobody else's players.
u32 Game::attached_to(const Shot& s) const { return s.attached == 0 ? kNone : in_level(ents_.resolve(s.attached)); }

// ...and nobody's rocket is attached to `row` any more (it dies and comes back: Game::respawn).
void Game::let_go_of_rockets(u32 row) {
    const entity::Handle who = ents_.handle(row);
    for (const u32 slot : shot_slots_)
        if (UNLIKELY(shots_[slot].attached == who)) shots_[slot].attached = 0;
}

namespace {

// Entity.calculateViewVector(xRot, yRot)
void view_vector(float x_rot, float y_rot, double out[3]) {
    const float x = x_rot * 0.017453292f, y = -y_rot * 0.017453292f;
    const float y_cos = phys::mth_cos(static_cast<double>(y)), y_sin = phys::mth_sin(static_cast<double>(y));
    const float x_cos = phys::mth_cos(static_cast<double>(x)), x_sin = phys::mth_sin(static_cast<double>(x));
    out[0] = static_cast<double>(y_sin * x_cos), out[1] = static_cast<double>(-x_sin),
    out[2] = static_cast<double>(y_cos * x_cos);
}

}  // namespace

// Whom a rocket pulls along and where that puts the rocket: into its hand (getHandHoldingItemAngle, for as long as it glides -
// else at its feet), as fast as it is.
void Game::rocket_pulls(u32 who, phys::Motion& m) {
    double hand[3] = {0, 0, 0};
    if (((ents_.shared_flags[who] >> entity::shared_flag::kFallFlying) & 1) && who < players_.size()) {
        // "movement.add(lookAngle.x * 0.1 + (lookAngle.x * 1.5 - movement.x) * 0.5, ...)"
        double look[3];
        view_vector(ents_.pitch[who], ents_.yaw[who], look);
        double* const vel[3] = {&ents_.vx[who], &ents_.vy[who], &ents_.vz[who]};
        for (u32 a = 0; a < 3; ++a) *vel[a] = *vel[a] + (look[a] * 0.1 + (look[a] * 1.5 - *vel[a]) * 0.5);
        // The hand that has a rocket: the main one, but for who has one in the other alone.
        const Inventory& inv = players_[who].menu.inv;
        const bool other = inv.items[inv::kOffhand].item() == gen::item::kFireworkRocket &&
                           inv.selected_item().item() != gen::item::kFireworkRocket;
        const bool right = (ents_.main_hand[who] == entity::kMainHandRight) != other;
        view_vector(0.0f, ents_.yaw[who] + static_cast<float>(right ? 80 : -80), hand);
        for (double& h : hand) h = h * 0.5;
    }
    m.pos[0] = ents_.x[who] + hand[0], m.pos[1] = ents_.y[who] + hand[1], m.pos[2] = ents_.z[who] + hand[2];
    m.vel[0] = ents_.vx[who], m.vel[1] = ents_.vy[who], m.vel[2] = ents_.vz[who];
}

// FireworkRocketEntity.tick: Projectile.tick first (is it clear of who set it off, Entity.baseTick); then where it is - with whom
// it is attached to, or on its way (Entity.move, with the blocks it goes through) -, what was in the way of that is hit,
// it is turned the way it goes, heard in its first tick, and when its time is over it goes off.
void Game::tick_rocket(u32 slot, u32 row) {
    Shot& s = shots_[slot];
    shot_fired(slot);
    phys::Motion m = motion_of(row);
    phys::World w = phys_world(slot);
    const double began[3] = {m.pos[0], m.pos[1], m.pos[2]};
    float turned[2] = {ents_.yaw[row], ents_.pitch[row]};  // yRotO, xRotO
    deflect_turn_ = 0.0f;
    const u32 owner = shot_owner(slot);
    if (!s.left_owner) s.left_owner = shot_outside_owner(slot, row, owner, m.vel);  // checkLeftOwner
    if (UNLIKELY(phys::shot_base_tick(w, phys::kRocket, m, movers_[slot].body) == phys::Fate::kGone)) return remove_shot(slot);
    if (UNLIKELY(!in_portal_.empty()) && by_portal(slot, false)) return;
    const bool attached = ents_.fuse[row] != 0;  // isAttachedToEntity: what the entity data say
    phys::Flight f;
    if (UNLIKELY(attached)) {
        if (const u32 who = attached_to(s); who != kNone) rocket_pulls(who, m);
        ents_.x[row] = m.pos[0], ents_.y[row] = m.pos[1], ents_.z[row] = m.pos[2];
        phys::rocket_look(w, m, movers_[slot].body, f);
    } else {
        phys::rocket_begin(w, m, movers_[slot].body, (ents_.shot_flags[row] & shot::kAtAngle) != 0, f);
    }
    // ProjectileUtil.getHitResultOnMoveVector: from where it is now, the way cut short at a block, and who is in what is left.
    double at[3];
    const u32 met = shot_meets(slot, row, f.from, f.to, m.vel, owner, at);
    const entity::Handle target = met == kNone ? 0 : ents_.handle(met);
    if (LIKELY(!attached)) phys::rocket_move(w, m, movers_[slot].body, began);
    store_motion(row, m, movers_[slot].body);
    if (UNLIKELY(movers_[slot].body.heard)) play_step(row, movers_[slot].body);
    shot_took_fire(slot, began);
    if (UNLIKELY(movers_[slot].body.told)) {
        entities_told(slot);
        if (!is_shot(slot)) return;
    }
    // (...and one that waits for a portal of this very dimension has hit nothing on this side.)
    const bool taken = UNLIKELY(!in_portal_.empty()) && by_portal(slot, true);
    if (UNLIKELY(taken) && !is_shot(slot)) return;
    const bool silent = [&] {
        const entity::Cold* c = ents_.cold(ents_.by_slot(slot));
        return c && (c->bits & entity::cold::kSilent);
    }();
    const auto launched = [&](const double where[3]) {
        // "if (life == 0 && !isSilent()) level.playSound(null, x, y, z, FIREWORK_ROCKET_LAUNCH, SoundSource.AMBIENT, 3.0f, 1.0f)"
        if (!silent)
            play_sound(gen::sound::kEntityFireworkRocketLaunch, cb::Sound::kSourceAmbient, where[0], where[1], where[2], 3.0f,
                       1.0f);
    };
    const bool first = shots_[slot].life == 0;
    if (!taken && (target != 0 || f.block.hit)) {
        // "hitTargetOrDeflectSelf(hitResult); needsSync = true"
        const double where[3] = {m.pos[0], m.pos[1], m.pos[2]};
        if (target != 0)
            shot_hit_entity(slot, target, at);
        else
            shot_hit_block(slot, f.block);
        if (!is_shot(slot)) {  // (it went off: what is left of its tick is that it is heard, if this was its first)
            if (first) launched(where);
            return;
        }
        ents_.flags[ents_.by_slot(slot)] |= flag::kNeedsSync;
        turned[0] = turned[0] + deflect_turn_;  // (ProjectileDeflection.REVERSE: who sent it back turned both)
    }
    row = ents_.by_slot(slot);
    // updateRotation: a fifth of the way from how it was turned as the tick began
    const double way[3] = {ents_.vx[row], ents_.vy[row], ents_.vz[row]};
    float rot[2] = {turned[0], turned[1]};
    phys::turn_along(way, rot);
    ents_.yaw[row] = rot[0], ents_.pitch[row] = rot[1];
    if (first) launched(m.pos);
    Shot& now = shots_[slot];
    now.life = static_cast<i32>(static_cast<u32>(now.life) + 1);
    if (now.life > now.lifetime) explode_rocket(slot);
}

// FireworkRocketEntity.onHitEntity, onHitBlock: it goes off at whom it hits - and at a block with a star in it alone; one with
// none goes on along it. The block is told either way (Projectile.onHitBlock: BlockState.onProjectileHit).
void Game::rocket_hit_block(u32 slot, const world::ClipHit& hit, world::BlockState state) {
    const u32 row = ents_.by_slot(slot);
    const EventSource itself = shot_source(slot);
    if (item::fireworks_of(ents_.item[row]).stars == 0)
        shot_hits_block(slot, hit, state);
    else  // (In vanilla the block is told behind the explosion, of a rocket that is gone by then. What a block here asks of it -
          // whose it is, whether it burns, where it hit - is what it was a moment before.)
        explode_rocket(slot, &hit, state);
    shot_landed_in(slot, {hit.x, hit.y, hit.z}, &itself);
}

// FireworkRocketEntity.explode, dealExplosionDamage: seen (entity event 17), and with stars in it felt - in full by whom it is
// attached to, by everybody else that lives within five blocks and that it sees, at the foot or the middle, the less the
// further off. Then it is gone.
void Game::explode_rocket(u32 slot, const world::ClipHit* hit, world::BlockState state) {
    const u32 row = ents_.by_slot(slot);
    entity_event(row, 17);
    game_event_of(gen::game_event::kExplode, row, shot_owner(slot));
    const u32 stars = item::fireworks_of(ents_.item[row]).stars;
    if (stars != 0) {
        const float damage = 5.0f + static_cast<float>(stars * 2);
        const u32 owner = shot_owner(slot);
        entity::DamageSource source;  // DamageSources.fireworks(this, getOwner())
        source.type = dmg::kFireworks;
        source.direct = slot;
        source.cause = owner == kNone ? entity::kNoEntity : ents_.slot[owner];
        const u32 holds = attached_to(shots_[slot]);
        const entity::Handle attached = holds == kNone ? 0 : ents_.handle(holds);
        const double from[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
        const world::Aabb box = world::inflated(box_of(row), 5.0, 5.0, 5.0);
        if (attached != 0) hurt(holds, source, damage);
        living_in(box, rocket_near_);
        for (usize i = 0; i < rocket_near_.size(); ++i) {
            const u32 target = ents_.resolve(rocket_near_[i]);
            if (target == kNone || rocket_near_[i] == attached) continue;
            const double dx = from[0] - ents_.x[target], dy = from[1] - ents_.y[target], dz = from[2] - ents_.z[target];
            if (!(dx * dx + dy * dy + dz * dz <= 25.0)) continue;
            bool sees = false;
            for (u32 step = 0; step < 2 && !sees;
                 ++step) {  // "new Vec3(target.getX(), target.getY(0.5 * testStep), target.getZ())"
                const double to[3] = {
                    ents_.x[target],
                    ents_.y[target] + static_cast<double>(size_of(target).height) * (0.5 * static_cast<double>(step)),
                    ents_.z[target]};
                sees = !world::clip(world_, from, to, world::ClipBlock::kCollider, world::ClipFluid::kNone).hit;
            }
            if (!sees) continue;
            // "damageAmount * (float) Math.sqrt((5.0 - (double) distanceTo(target)) / 5.0)", distanceTo a float: Mth.sqrt of
            // floats
            const float fx = static_cast<float>(dx), fy = static_cast<float>(dy), fz = static_cast<float>(dz);
            const float distance = std::sqrt(fx * fx + fy * fy + fz * fz);
            hurt(target, source, damage * static_cast<float>(std::sqrt((5.0 - static_cast<double>(distance)) / 5.0)));
        }
    }
    if (hit && is_shot(slot)) shot_hits_block(slot, *hit, state);
    if (is_shot(slot)) remove_shot(slot);
}

// LivingEntity.updateFallFlying, of a player that glides: "checkFallFlyTicks = fallFlyTicks + 1; if (checkFallFlyTicks % 10 == 0
// && checkFallFlyTicks / 10 % 2 == 0)" - with every twentieth tick what it glides with wears by one: one of them, where it wears
// more than one.
void Game::wear_wings(u32 pi) {
    u32 worn[item::equip::kCount], n = 0;
    for (u32 slot = 0; slot < item::equip::kCount; ++slot)
        if (item::can_glide_with(equipment(pi, slot), slot)) worn[n++] = slot;
    if (n != 0) wear(pi, worn[random_int(n)], 1);
}

// LivingEntity.handleFallFlyingCollisions, of a player whose glide ended at a wall: "playSound(getFallDamageSound((int)
// dmg), 1.0f, 1.0f)" - its own client hears nothing of it (Player.playSound: all but itself) - ";
// hurt(damageSources().flyIntoWall(), dmg)".
void Game::fly_into_wall(u32 pi, float damage) {
    const u32 sound = java_int(damage) > 4 ? gen::sound::kEntityPlayerBigFall : gen::sound::kEntityPlayerSmallFall;
    play_sound(sound, cb::Sound::kSourcePlayers, ents_.x[pi], ents_.y[pi], ents_.z[pi], 1.0f, 1.0f, pi);
    hurt(pi, entity::damage_of(dmg::kFlyIntoWall), damage);
}

}  // namespace server
