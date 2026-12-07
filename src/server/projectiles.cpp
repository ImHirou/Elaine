// SPDX-License-Identifier: GPL-3.0-or-later
// What flies: an arrow, a spectral arrow, a snowball, an egg, an ender pearl. Ports of (26.3):
//   Projectile (tick, checkLeftOwner, isOutsideOwnerCollisionRange, canHitEntity, hitTargetOrDeflectSelf, deflect,
//   onHit, onHitBlock, getAddEntityPacket's owner), ProjectileUtil (getHitResultOnMoveVector, getEntityHitResult,
//   getManyEntityHitResult, computeMargin), ThrowableProjectile.tick, ThrowableItemProjectile,
//   Snowball (onHitEntity, onHit), AbstractArrow (tick, stepMoveAndHit, canHitEntity, onHitEntity, onHitBlock)
//
// How one moves is src/phys's (phys::throwable_*, phys::arrow_*: held to recordings of a vanilla server); who is
// in its way is asked here, between the parts of its tick, and what it hits is told here.
//
// A projectile is a row of the entity table like any other entity - its velocity, how it is turned, the stack it
// is shown as (what is thrown) or picked up as (an arrow), who shot it - and a Shot by its slot for the rest.
// Every one is made by add_shot, whoever asks: a hand, a bow, a dispenser, a command, a chunk that comes back.
//
// What is NOT here:
//   * the other projectiles - a trident, a fireball, a potion, a firework, a hook: they stay where they are put;
//   * an arrow that pierces (a crossbow's): none is shot, and a tag that asks for one is refused;
//   * the world border, vehicles (who rides with whom), game events.
#include <algorithm>
#include <cmath>

#include "server/game.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;
namespace dmg = proto::gen::damage;
namespace flag = entity::flag;
namespace shot = entity::shot;

namespace {

constexpr u8 kEventHit = 3;  // EntityEvent 3, of a snowball and an egg: its client breaks it into particles

// AABB.intersects(AABB) of a projectile's box as it is asked about: "getBoundingBox().expandTowards(delta).inflate(1.0)".
world::Aabb reach_of(const world::Aabb& box, const double velocity[3]) {
    return world::inflated(world::expand_towards(box, velocity[0], velocity[1], velocity[2]), 1.0, 1.0, 1.0);
}

double distance2(const double a[3], const double b[3]) {
    const double dx = b[0] - a[0], dy = b[1] - a[1], dz = b[2] - a[2];
    return dx * dx + dy * dy + dz * dz;
}

}  // namespace

// Which of the projectiles this server moves an entity type is.
u8 Game::shot_kind(u32 type) {
    switch (type) {
        case entity_type::kArrow: return kShotArrow;
        case entity_type::kSpectralArrow: return kShotSpectral;
        case entity_type::kSnowball: return kShotSnowball;
        case entity_type::kEgg: return kShotEgg;
        case entity_type::kEnderPearl: return kShotPearl;
        default: return kNoShot;
    }
}

// ThrowableItemProjectile.getDefaultItem, AbstractArrow.getDefaultPickupItem: one of the item its class is of -
// what a projectile is shown or picked up as when nothing says otherwise.
ItemStack Game::default_shot_item(u8 kind) {
    static constexpr u32 kItems[] = {
        0, gen::item::kArrow, gen::item::kSpectralArrow, gen::item::kSnowball, gen::item::kEgg, gen::item::kEnderPearl};
    return ItemStack(kItems[kind], 1);
}

// ---------------------------------------------------------------------------- made and gone

// A projectile with everything about it said, as it is after Projectile.shoot - `velocity`, and turned that way
// (`yaw`, `pitch`) - and Level.addFreshEntity: a new one, one out of a tag, one that comes back with its chunk.
// `stack`: what it is shown as (ThrowableItemProjectile.setItem: one of it) or, an arrow, picked up as.
// `owner`: the row of who shot it, kNone for nobody. Returns its slot.
u32 Game::add_shot(u32 type, Uuid uuid, double x, double y, double z, const double velocity[3], float yaw, float pitch,
                   ItemStack stack, u32 owner) {
    const u8 kind = shot_kind(type);
    DCHECK(kind != kNoShot);
    // (Who shot it, before the row is made: making it may move the rows.)
    const entity::Handle by = owner == kNone ? 0 : ents_.handle(owner);
    const Uuid by_uuid = owner == kNone ? Uuid{} : ents_.uuid[owner];
    entity::Store::Moves moved;
    const u32 row = tracker_.spawn(type, false, uuid, x, y, z, yaw, pitch, moved);
    ents_.vx[row] = velocity[0], ents_.vy[row] = velocity[1], ents_.vz[row] = velocity[2];
    tracker_.created_with_velocity(row);
    ents_.set_shot_owner(row, by);
    if (arrow_kind(kind)) {
        ents_.item[row] = std::move(stack);
        ents_.fuse[row] = shot::kNoColor;  // Arrow.ID_EFFECT_COLOR as a client assumes it: any other is sent
    } else {
        ents_.set_thrown_item(row, std::move(stack));
    }
    const u32 slot = ents_.slot[row];
    if (slot >= shots_.size()) shots_.resize(std::max<usize>(ents_.slot_count(), slot + 1));
    Shot& s = shots_[slot];
    s = {};
    s.kind = kind;
    s.has_owner = owner != kNone;
    s.owner_uuid = by_uuid;
    s.index = static_cast<u32>(shot_slots_.size());
    s.old_pos[0] = x, s.old_pos[1] = y, s.old_pos[2] = z;
    shot_slots_.push_back(slot);
    start_ticking(slot, gp::kMoverShot);
    return slot;
}

// Entity.discard.
void Game::remove_shot(u32 slot) {
    Shot& s = shots_[slot];
    DCHECK(s.kind != kNoShot);
    shot_slots_[s.index] = shot_slots_.back();
    shots_[shot_slots_.back()].index = s.index;
    shot_slots_.pop_back();
    s = {};
    stop_ticking(slot);
    entity::Store::Moves moved;
    tracker_.despawn(ents_.by_slot(slot), out_.data(), moved);
}

// Projectile.getOwner: the row of who shot it - kNone for nobody, and for somebody who is not here.
// (EntityReference: by the entity it has, else by the UUID - which finds a player that came back.)
u32 Game::shot_owner(u32 slot) {
    const Shot& s = shots_[slot];
    if (!s.has_owner) return kNone;
    const u32 row = ents_.by_slot(slot);
    if (const u32 owner = ents_.resolve(ents_.shot_owner(row)); owner != kNone) return owner;
    for (u32 pi = 0, np = static_cast<u32>(players_.size()); pi < np; ++pi) {
        if (!(ents_.uuid[pi] == s.owner_uuid)) continue;
        ents_.set_shot_owner(row, ents_.handle(pi));
        return pi;
    }
    return kNone;
}

// Projectile.setOwner
void Game::set_shot_owner(u32 slot, u32 owner) {
    Shot& s = shots_[slot];
    s.has_owner = owner != kNone;
    s.owner_uuid = owner == kNone ? Uuid{} : ents_.uuid[owner];
    ents_.set_shot_owner(ents_.by_slot(slot), owner == kNone ? 0 : ents_.handle(owner));
}

// ---------------------------------------------------------------------------- thrown

// Projectile.spawnProjectileFromRotation(factory, level, stack, shooter, yOffset, power, uncertainty): one of
// `type`, made a tenth of a block under its shooter's eyes ("getEyeY() - 0.10000000149011612"), its shooter's,
// and shot the way that one looks - off by what is drawn, and with what the shooter moves by itself.
u32 Game::shoot_from(u32 type, u32 shooter, ItemStack stack, float y_offset, float power, float uncertainty) {
    phys::Motion m{{ents_.x[shooter], eye_y(shooter) - 0.10000000149011612, ents_.z[shooter]}, {0, 0, 0}};
    float rot[2] = {0, 0};
    double drawn[6];
    for (double& d : drawn) d = random_double();
    phys::shoot_from_rotation(m, rot, ents_.pitch[shooter], ents_.yaw[shooter], y_offset, power, uncertainty, drawn,
                              players_[shooter].known, (ents_.flags[shooter] & flag::kOnGround) != 0);
    // Mth.createInsecureUUID
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const u32 slot = add_shot(type, uuid, m.pos[0], m.pos[1], m.pos[2], m.vel, rot[0], rot[1], std::move(stack), shooter);
    ents_.flags[ents_.by_slot(slot)] |= flag::kNeedsSync;  // Projectile.shoot: "needsSync = true"
    return slot;
}

// SnowballItem / EggItem / EnderpearlItem.use: heard by everybody about, thrown the way its holder looks at a
// block and a half a tick, one less in the hand - and of a pearl, a second before the next (its use_cooldown:
// ItemStack.applyAfterUseComponentSideEffects).
Game::Used Game::throw_item(u32 pi, const ItemStack& held, u32 hand) {
    const u32 kind = held.info().kind;
    const bool egg = kind == gen::item_kind::kEgg, pearl = kind == gen::item_kind::kEnderPearl;
    const u32 type = egg ? entity_type::kEgg : pearl ? entity_type::kEnderPearl : entity_type::kSnowball;
    const u32 sound = egg     ? gen::sound::kEntityEggThrow
                      : pearl ? gen::sound::kEntityEnderPearlThrow
                              : gen::sound::kEntitySnowballThrow;
    // (An egg is heard among the players' sounds, the other two among the neutral ones.)
    play_sound(sound, egg ? cb::Sound::kSourcePlayers : cb::Sound::kSourceNeutral, ents_.x[pi], ents_.y[pi], ents_.z[pi], 0.5f,
               0.4f / (random_float() * 0.4f + 0.8f));
    const u32 item = held.item();
    shoot_from(type, pi, held.with_count(1), 0.0f, 1.5f, 1.0f);
    consume(pi, hand);
    if (const u32 ticks = item::use_cooldown(item)) add_cooldown(pi, item, ticks);
    return Used::kSuccess;
}

// ---------------------------------------------------------------------------- who is in the way

// Entity.canBeHitByProjectile: "isAlive() && isPickable()" - what lives and is not dying, a primed TNT, a falling
// block, a boat; no marker, no spectator, and nothing that is merely there (an item, an orb, another projectile).
bool Game::can_be_hit(u32 row) const {
    if (row < players_.size()) return !players_[row].spectator() && !dead_or_dying(row);
    const u32 type = ents_.type[row];
    if (!entity_type::kInfo[type].pickable) return false;
    if (!living(row)) return true;
    if (dead_or_dying(row)) return false;
    if (type != entity_type::kArmorStand) return true;
    const entity::Cold* cold = ents_.cold(row);
    return !(cold && (cold->bits & entity::cold::kMarker));
}

// Level.getEntities(shot, area, ...), of what can be hit at all: the rows of what is pickable and touches `area`,
// from the places such entities are kept in - players and what lives and moves, what nothing moves, primed TNT,
// falling blocks. Rows: good until anything is made or removed.
void Game::pickable_in(const world::Aabb& area, std::vector<u32>& rows) {
    rows.clear();
    const auto in_grid = [&](PushGrid& grid, float half_width) {
        const double reach = static_cast<double>(half_width);
        grid.for_each(push_cell_of(area.min[0] - reach), push_cell_of(area.min[2] - reach), push_cell_of(area.max[0] + reach),
                      push_cell_of(area.max[2] + reach), [&](u32 slot) {
                          const u32 row = ents_.by_slot(slot);
                          if (row != kNone && world::intersects(area, box_of(row))) rows.push_back(row);
                      });
    };
    in_grid(push_grid_, push_half_width_);
    if (still_grid_.size() != 0) in_grid(still_grid_, still_half_width_);
    for (const std::vector<u32>* slots : {&tnt_, &falling_slots_})
        for (const u32 slot : *slots)
            if (const u32 row = ents_.by_slot(slot); row != kNone && world::intersects(area, box_of(row))) rows.push_back(row);
}

// Projectile.canHitEntity, and AbstractArrow's: what can be hit at all - but not who shot it until it is clear of
// them (isPassengerOfSameVehicle: nothing rides here), and no player by a player's arrow where players may not
// hurt players (Player.canHarmPlayer: the game rule; there are no teams).
bool Game::shot_can_hit(u32 slot, u32 target, u32 owner) const {
    const Shot& s = shots_[slot];
    const u32 np = static_cast<u32>(players_.size());
    if (arrow_kind(s.kind) && target < np && owner != kNone && owner < np && !pvp_) return false;
    if (!can_be_hit(target)) return false;
    return !(owner != kNone && !s.left_owner && target == owner);
}

// Projectile.isOutsideOwnerCollisionRange: nobody shot it, or who did no longer touches the way it is about to go
// (and is something that can be touched: EntitySelector.CAN_BE_PICKED).
bool Game::shot_outside_owner(u32, u32 row, u32 owner, const double velocity[3]) {
    if (owner == kNone) return true;
    const bool pickable = owner < players_.size() ? !players_[owner].spectator() : entity_type::kInfo[ents_.type[owner]].pickable;
    return !(pickable && world::intersects(reach_of(box_of(row), velocity), box_of(owner)));
}

// ProjectileUtil.getEntityHitResult(level, shot, from, to, box, canHitEntity, computeMargin(shot)): of what the
// way from `from` to `to` enters - each box grown by the margin - the one it enters first; its row, and where,
// or kNone. The margin: nothing in its first two ticks, then a twentieth of a block more every tick up to 0.3.
// (stepMoveAndHit's of an arrow that does not pierce comes to the same but for what it calls "first": see there.)
u32 Game::shot_meets(u32 slot, u32 row, const double from[3], const double to[3], const double velocity[3], u32 owner,
                     double at[3]) {
    const Shot& s = shots_[slot];
    pickable_in(reach_of(box_of(row), velocity), shot_scratch_);
    if (LIKELY(shot_scratch_.empty())) return kNone;
    // "Math.max(0.0f, Math.min(0.3f, (float) (tickCount - 2) / 20.0f))"
    const float margin = std::max(0.0f, std::min(0.3f, static_cast<float>(static_cast<i32>(s.ticks) - 2) / 20.0f));
    const bool arrow = arrow_kind(s.kind);
    u32 found = kNone;
    double nearest = 1.7976931348623157e308;
    for (const u32 target : shot_scratch_) {
        if (!shot_can_hit(slot, target, owner)) continue;
        const world::Aabb box = box_of(target);
        const world::Aabb wide =
            world::inflated(box, static_cast<double>(margin), static_cast<double>(margin), static_cast<double>(margin));
        double where[3], order;
        if (!arrow) {
            // "bb = entity.getBoundingBox().inflate(margin); location = bb.clip(from, to)" - the nearest, by where.
            if (!world::clip_box(wide, from, to, where)) continue;
            order = distance2(from, where);
        } else {
            // ProjectileUtil.getManyEntityHitResult: the box itself; else, within the margin of it, where
            // nothing stands between there and its middle - then the hit is where the margin was entered.
            if (!world::clip_box(box, from, to, where)) {
                if (!(margin > 0.0f) || !world::clip_box(wide, from, to, where)) continue;
                double towards[3] = {(box.min[0] + box.max[0]) / 2.0, (box.min[1] + box.max[1]) / 2.0,
                                     (box.min[2] + box.max[2]) / 2.0};
                if (const world::ClipHit block =
                        world::clip(world_, where, towards, world::ClipBlock::kCollider, world::ClipFluid::kNone);
                    block.hit)
                    towards[0] = block.at[0], towards[1] = block.at[1], towards[2] = block.at[2];
                double surface[3];
                if (!world::clip_box(box, where, towards, surface)) continue;
            }
            // stepMoveAndHit: "entitiesHit.sort(comparingDouble(hit ->
            // initialPosition.distanceToSqr(hit.getEntity().position())))"
            // - the first is the one that stands nearest, wherever it was hit.
            const double feet[3] = {ents_.x[target], ents_.y[target], ents_.z[target]};
            order = distance2(from, feet);
        }
        if (!(order < nearest)) continue;
        nearest = order;
        found = target;
        at[0] = where[0], at[1] = where[1], at[2] = where[2];
    }
    return found;
}

// ---------------------------------------------------------------------------- the tick

void Game::tick_shot(u32 slot, u32 row) {
    Shot& s = shots_[slot];
    ++s.ticks;
    s.has_been_shot = true;  // (Projectile.tick; the game event of it is nobody's here)
    s.old_pos[0] = ents_.x[row], s.old_pos[1] = ents_.y[row], s.old_pos[2] = ents_.z[row];
    if (arrow_kind(s.kind))
        tick_arrow(slot, row);
    else
        tick_thrown(slot, row);
}

// What a tick said of fire and lava, taken (Game::took_fire): a tick of burning and lava hurt nothing that flies
// (Projectile.hurtServer: "markHurt(); return false") - its viewers are told how it moves.
void Game::shot_took_fire(u32 slot, const double began[3]) {
    const u32 row = ents_.by_slot(slot);
    phys::Body& body = movers_[slot].body;
    if (const Burnt burnt = took_fire(row, body, began, false); UNLIKELY(burnt.burned || burnt.lava != 0))
        ents_.flags[row] |= flag::kSyncVelocity;
    // PowderSnowBlock.entityInside: what burns in it melts it - "entity.mayInteract(level, pos)", which is the
    // game rule mob_griefing's to say for what a mob shot, and that rule is as it is made here.
    if (UNLIKELY(body.melted)) {
        const BlockPos at{body.melt_at[0], body.melt_at[1], body.melt_at[2]};
        body.melted = false;
        break_block(at, false);
    }
    movers_[slot].body.freezes = 0, movers_[slot].body.ignited = false;
}

// ThrowableProjectile.tick: gravity and drag, the look along its way, there; then Projectile.tick - is it clear
// of who threw it, Entity.baseTick - and what it hit is told.
void Game::tick_thrown(u32 slot, u32 row) {
    Shot& s = shots_[slot];
    // ThrownEnderpearl.tick: the pearl of a player who has died is gone (the game rule ender_pearls_vanish_on_death,
    // which is as it is made).
    if (s.kind == kShotPearl) {
        if (const u32 owner = shot_owner(slot); owner != kNone && owner < players_.size() && dead_or_dying(owner))
            return remove_shot(slot);
    }
    const phys::Kind& kind = s.kind == kShotPearl ? phys::kPearl : phys::kThrown;
    phys::Motion m = motion_of(row);
    phys::World w = phys_world();
    phys::Body& body = movers_[slot].body;
    float rot[2] = {ents_.yaw[row], ents_.pitch[row]};
    const double began[3] = {m.pos[0], m.pos[1], m.pos[2]};
    phys::Flight f;
    phys::throwable_begin(w, kind, m, body, f);
    // ProjectileUtil.getHitResult: the way is cut short at a block, and an entity in what is left of it counts.
    const u32 owner = shot_owner(slot);
    double at[3];
    const u32 met = shot_meets(slot, row, f.from, f.to, m.vel, owner, at);
    const entity::Handle target = met == kNone ? 0 : ents_.handle(met);
    phys::throwable_move(w, kind, m, body, f.from, met == kNone ? f.to : at, rot);
    ents_.x[row] = m.pos[0], ents_.y[row] = m.pos[1], ents_.z[row] = m.pos[2];
    if (!s.left_owner) s.left_owner = shot_outside_owner(slot, row, owner, m.vel);  // checkLeftOwner
    const phys::Fate fate = phys::shot_base_tick(w, kind, m, body);
    store_motion(row, m, body);
    ents_.yaw[row] = rot[0], ents_.pitch[row] = rot[1];
    if (UNLIKELY(fate == phys::Fate::kGone)) return remove_shot(slot);  // it fell out of the world
    shot_took_fire(slot, began);
    // "if (result.getType() != MISS && isAlive()) hitTargetOrDeflectSelf(result)"
    if (target != 0)
        shot_hit_entity(slot, target, at);
    else if (f.block.hit)
        shot_hit_block(slot, f.block);
}

// AbstractArrow.tick: in the ground it waits (and falls out when the block is gone); else it looks along its way,
// is put where that ends, and what it hit there is told - then drag, gravity, Entity.baseTick.
void Game::tick_arrow(u32 slot, u32 row) {
    Shot& s = shots_[slot];
    phys::Motion m = motion_of(row);
    phys::World w = phys_world();
    float rot[2] = {ents_.yaw[row], ents_.pitch[row]};
    const double began[3] = {m.pos[0], m.pos[1], m.pos[2]};
    phys::Flight f;
    const phys::ArrowTick tick = phys::arrow_begin(w, m, movers_[slot].body, s.arrow, rot, f, &random_float_of, this);
    ents_.set_arrow_flag(row, shot::kInGround, s.arrow.in_ground);
    if (tick != phys::ArrowTick::kFlies) {
        store_motion(row, m, movers_[slot].body);
        if (tick == phys::ArrowTick::kGone) return remove_shot(slot);  // tickDespawn: its minute in the ground is over
        shot_took_fire(slot, began);  // (and its fire is shown as the tick left it: setSharedFlagOnFire)
        return;
    }
    ents_.yaw[row] = rot[0], ents_.pitch[row] = rot[1];
    ents_.vx[row] = m.vel[0], ents_.vy[row] = m.vel[1], ents_.vz[row] = m.vel[2];
    const u32 owner = shot_owner(slot);
    if (!s.left_owner) s.left_owner = shot_outside_owner(slot, row, owner, m.vel);  // checkLeftOwner
    // stepMoveAndHit, of an arrow that does not pierce: once.
    double at[3];
    const u32 met = shot_meets(slot, row, f.from, f.to, m.vel, owner, at);
    const entity::Handle target = met == kNone ? 0 : ents_.handle(met);
    phys::arrow_move(w, m, movers_[slot].body, f.from, met == kNone ? f.to : at);
    store_motion(row, m, movers_[slot].body);
    if (target != 0)
        shot_hit_entity(slot, target, at);
    else if (f.block.hit)
        shot_hit_block(slot, f.block);
    if (target != 0 || f.block.hit) {
        // (What it hit may have made and removed entities - itself too: nothing from before is good now.)
        row = ents_.by_slot(slot);
        if (row == kNone || !is_shot(slot)) return;
        ents_.flags[row] |= flag::kNeedsSync;  // "needsSync = true"
        m = motion_of(row);
    }
    const phys::Fate fate = phys::arrow_end(w, m, movers_[slot].body, shots_[slot].arrow);
    store_motion(row, m, movers_[slot].body);
    if (UNLIKELY(fate == phys::Fate::kGone)) return remove_shot(slot);
    shot_took_fire(slot, began);
}

// ---------------------------------------------------------------------------- what it hit

// Projectile.deflect(REVERSE, by, newOwner, false, power): back the way it came, at half of `power` its speed
// and turned about - and it is `new_owner`'s (kNone: nobody's).
void Game::deflect_shot(u32 slot, double power, u32 new_owner) {
    const u32 row = ents_.by_slot(slot);
    phys::Motion m = motion_of(row);
    float rot[2] = {ents_.yaw[row], ents_.pitch[row]};
    phys::deflect_reverse(m, rot, power, random_float());
    ents_.vx[row] = m.vel[0], ents_.vy[row] = m.vel[1], ents_.vz[row] = m.vel[2];
    ents_.yaw[row] = rot[0];
    ents_.flags[row] |= flag::kNeedsSync;
    set_shot_owner(slot, new_owner);
}

// Projectile.hitTargetOrDeflectSelf, of an entity: what deflects (Entity.deflection: #deflects_projectiles - a
// breeze, heard as it does: Breeze.PROJECTILE_DEFLECTION) sends it back once, and is not hit. True: it was that.
bool Game::shot_deflected(u32 slot, u32 target) {
    if (LIKELY(ents_.type[target] != entity_type::kBreeze)) return false;
    Shot& s = shots_[slot];
    const entity::Handle by = ents_.handle(target);
    if (s.deflected_by == by) return true;
    play_sound(gen::sound::kEntityBreezeDeflect, gp::kEntity[entity_type::kBreeze].sound_source, ents_.x[target], ents_.y[target],
               ents_.z[target], 1.0f, 1.0f);
    deflect_shot(slot, 1.0, shot_owner(slot));
    shots_[slot].deflected_by = by;
    return true;
}

// Projectile.hitTargetOrDeflectSelf + onHit, of an entity: onHitEntity, as its class has it.
void Game::shot_hit_entity(u32 slot, entity::Handle target, const double[3]) {
    const u32 row = ents_.resolve(target);
    if (row == kNone) return;
    if (shot_deflected(slot, row)) return;
    const u8 kind = shots_[slot].kind;
    if (arrow_kind(kind)) return arrow_hit_entity(slot, target);
    // Snowball / ThrownEgg / ThrownEnderpearl.onHitEntity: "entity.hurt(damageSources().thrown(this, getOwner()), 0)"
    // - a snowball three points to a blaze.
    const u32 owner = shot_owner(slot);
    entity::DamageSource source;
    source.type = dmg::kThrown;
    source.direct = slot;
    source.cause = owner == kNone ? entity::kNoEntity : ents_.slot[owner];
    hurt(row, source, kind == kShotSnowball && ents_.type[row] == entity_type::kBlaze ? 3.0f : 0.0f);
    if (is_shot(slot)) thrown_hit(slot);
}

// ThrownEgg.onHit: one egg in eight hatches - a chick, or of one in thirty-two of those four - and it breaks.
void Game::egg_hit(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    if (random_int(8) == 0) {
        const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
        const float yaw = ents_.yaw[row];
        const ItemStack egg = ents_.item[row];  // (a copy: making a chick may move the rows)
        const u32 count = random_int(32) == 0 ? 4 : 1;
        for (u32 i = 0; i < count; ++i)
            if (!hatch_chick(x, y, z, yaw, egg)) break;  // "if (!chicken.fudgePositionAfterSizeChange(...)) break"
    }
}

// ThrownEnderpearl.onHit: who threw it is where the pearl was as this tick began - if that one is here, alive
// and awake - turned as it is, with no fall behind it, and five points the worse for it; one time in twenty an
// endermite is left where it stood (not in a peaceful world).
void Game::pearl_hit(u32 slot) {
    const u32 owner = shot_owner(slot);
    if (owner == kNone || owner >= players_.size()) return;  // (nothing but a player throws one here)
    if (dead_or_dying(owner) || sleeping(owner)) return;     // isAllowedToTeleportOwner
    const double to[3] = {shots_[slot].old_pos[0], shots_[slot].old_pos[1], shots_[slot].old_pos[2]};
    const entity::Handle who = ents_.handle(owner);
    if (random_float() < 0.05f && difficulty_ != Difficulty::kPeaceful) {
        // "endermite.snapTo(owner.getX(), owner.getY(), owner.getZ(), owner.getYRot(), owner.getXRot())"
        const double x = ents_.x[owner], y = ents_.y[owner], z = ents_.z[owner];
        const float yaw = ents_.yaw[owner], pitch = ents_.pitch[owner];
        if (ents_.size() < entity::kMaxEntities) {
            const u32 mite = ents_.by_slot(summon(entity_type::kEndermite, x, y, z, yaw));
            ents_.pitch[mite] = pitch;
        }
    }
    u32 pi = ents_.resolve(who);
    // "player.teleport(new TeleportTransition(level, teleportPos, Vec3.ZERO, 0.0f, 0.0f, Relative.ROTATION, ...))":
    // there, still, and turned as it was.
    constexpr u32 kRelYRot = 8, kRelXRot = 16;  // Relative, as player_position has them (Game::teleport)
    if (teleport(pi, to[0], to[1], to[2], kRelYRot | kRelXRot, ents_.yaw[pi], ents_.pitch[pi], false)) {
        movers_[ents_.slot[pi]].body.fall_distance = 0;  // resetFallDistance
        reset_impulse(pi);                               // resetCurrentImpulseContext
        hurt(pi, entity::damage_of(dmg::kEnderPearl), 5.0f);
    }
    // "level.playSound(null, x, y, z, SoundEvents.PLAYER_TELEPORT, SoundSource.PLAYERS)"
    play_sound(gen::sound::kEntityPlayerTeleport, cb::Sound::kSourcePlayers, to[0], to[1], to[2], 1.0f, 1.0f);
}

// Projectile.hitTargetOrDeflectSelf + onHit, of a block: one that is air by now is no hit at all - it flies on
// from there. Else onHitBlock (the block is told: BlockState.onProjectileHit), and what its class does.
void Game::shot_hit_block(u32 slot, const world::ClipHit& hit) {
    if (world::is_air(world_.block(hit.x, hit.y, hit.z))) return;
    if (arrow_kind(shots_[slot].kind)) return arrow_hit_block(slot, hit);
    thrown_hit(slot);
}

// Snowball.onHit, and what an egg and a pearl share with it: it breaks - seen by whoever sees it, entity event 3
// (a pearl's burst is its client's own) - and is gone.
void Game::thrown_hit(u32 slot) {
    const u8 kind = shots_[slot].kind;
    if (kind == kShotEgg) egg_hit(slot);
    if (kind == kShotPearl) pearl_hit(slot);
    // (A chick, an endermite, a hit: entities were made, and rows moved.)
    if (!is_shot(slot)) return;
    if (kind != kShotPearl) entity_event(ents_.by_slot(slot), kEventHit);
    remove_shot(slot);
}

// AbstractArrow.onHitBlock: it stays in the block - a twentieth of a block back out of it, still, shaking for
// seven ticks - and is heard.
void Game::arrow_hit_block(u32 slot, const world::ClipHit& hit) {
    const u32 row = ents_.by_slot(slot);
    Shot& s = shots_[slot];
    phys::Motion m = motion_of(row);
    phys::arrow_stick(m, s.arrow, world_.block(hit.x, hit.y, hit.z));
    ents_.x[row] = m.pos[0], ents_.y[row] = m.pos[1], ents_.z[row] = m.pos[2];
    ents_.vx[row] = m.vel[0], ents_.vy[row] = m.vel[1], ents_.vz[row] = m.vel[2];
    // "playSound(getHitGroundSoundEvent(), 1.0f, 1.2f / (random.nextFloat() * 0.2f + 0.9f))"
    const entity::Cold* cold = ents_.cold(row);
    if (!(cold && (cold->bits & entity::cold::kSilent)))
        play_sound(gen::sound::kEntityArrowHit, gp::kEntity[ents_.type[row]].sound_source, m.pos[0], m.pos[1], m.pos[2], 1.0f,
                   1.2f / (random_float() * 0.2f + 0.9f));
    ents_.set_arrow_flag(row, shot::kInGround, true);
    ents_.set_arrow_flag(row, shot::kCritical, false);  // setCritArrow(false)
}

// AbstractArrow.onHitEntity: as hard as it is fast - "Mth.ceil(Mth.clamp(speed * baseDamage, 0, Integer.MAX_VALUE))",
// and up to half of that and one more for a critical one - by who shot it, or by itself. What it hurt is hit,
// and the arrow is gone; what it did not hurt sends it back, a tenth as fast.
void Game::arrow_hit_entity(u32 slot, entity::Handle target) {
    u32 row = ents_.by_slot(slot);
    u32 victim = ents_.resolve(target);
    const Shot& s = shots_[slot];
    const float speed = static_cast<float>(
        std::sqrt(ents_.vx[row] * ents_.vx[row] + ents_.vy[row] * ents_.vy[row] + ents_.vz[row] * ents_.vz[row]));
    const u32 owner = shot_owner(slot);
    entity::DamageSource source;
    source.type = dmg::kArrow;
    source.direct = slot;
    source.cause = owner == kNone ? slot : ents_.slot[owner];  // "damageSources().arrow(this, owner != null ? owner : this)"
    const double hard = std::clamp(static_cast<double>(speed) * s.base_damage, 0.0, 2.147483647E9);
    i32 damage = java_int(std::ceil(hard));
    if (ents_.shot_flags[row] & shot::kCritical)  // "random.nextInt(damage / 2 + 2)" more
        damage =
            static_cast<i32>(std::min<i64>(static_cast<i64>(random_int(static_cast<u32>(damage / 2 + 2))) + damage, 2147483647));
    // What burns sets what it hits alight for five seconds - which is taken back if the hit does nothing.
    const i32 fire_before = fire_of(victim);
    const bool burning = !movers_[slot].body.fire_immune && movers_[slot].body.fire_ticks > 0;  // Entity.isOnFire
    if (burning) ignite(victim, 5.0f);
    const bool silent = [&] {
        const entity::Cold* cold = ents_.cold(row);
        return cold && (cold->bits & entity::cold::kSilent);
    }();
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const u32 sound_source = gp::kEntity[ents_.type[row]].sound_source;
    if (hurt(victim, source, static_cast<float>(damage))) {
        // (The hit may have made entities: rows are asked for again.)
        if (!silent) play_sound(gen::sound::kEntityArrowHit, sound_source, x, y, z, 1.0f, 1.2f / (random_float() * 0.2f + 0.9f));
        if (is_shot(slot)) remove_shot(slot);
        return;
    }
    row = ents_.by_slot(slot);
    victim = ents_.resolve(target);
    if (row == kNone || !is_shot(slot)) return;
    // "entity.setRemainingFireTicks(remainingFireTicks); deflect(REVERSE, entity, owner, false, 0.2)"
    if (victim != kNone && burning) {
        const u32 vs = ents_.slot[victim];
        if (vs < movers_.size() && (movers_[vs].kind != gp::kMoverNone || victim < players_.size()))
            movers_[vs].body.fire_ticks = fire_before;
    }
    deflect_shot(slot, 0.2, shot_owner(slot));
    // "if (getDeltaMovement().lengthSqr() < 1.0E-7)": what has no speed left falls as the item it is, where it may be taken.
    if (ents_.vx[row] * ents_.vx[row] + ents_.vy[row] * ents_.vy[row] + ents_.vz[row] * ents_.vz[row] < 1.0E-7) {
        ItemStack stack = shots_[slot].pickup == kPickupAllowed ? ents_.item[row] : ItemStack{};
        remove_shot(slot);
        if (!stack.empty())
            spawn_item(std::move(stack), x, y + static_cast<double>(0.1f), z, 10);  // spawnAtLocation(stack, 0.1f)
    }
}

// ---------------------------------------------------------------------------- what nothing moves

// Where what nothing moves is (still_grid_): a chicken, a bat, a boat - what Game::summon and a chunk that comes
// back leave standing where they are. Kept so that what flies finds them (pickable_in).
void Game::enter_still_grid(u32 slot, double x, double z, float width) {
    if (slot >= movers_.size()) movers_.resize(std::max<usize>(ents_.slot_count(), slot + 1));
    Mover& mv = movers_[slot];
    mv.gx = push_cell_of(x), mv.gz = push_cell_of(z);
    mv.cell = still_grid_.add(mv.gx, mv.gz, slot);
    mv.in_still_grid = true;
    still_half_width_ = std::max(still_half_width_, width / 2.0f);
}

void Game::leave_still_grid(u32 slot) {
    if (slot >= movers_.size() || !movers_[slot].in_still_grid) return;
    Mover& mv = movers_[slot];
    const u32 filler = still_grid_.remove(mv.gx, mv.gz, mv.cell);
    if (filler != ~0u) movers_[filler].cell = mv.cell;
    mv.in_still_grid = false;
}

// ...put somewhere else (a teleport).
void Game::move_in_still_grid(u32 slot, double x, double z) {
    if (slot >= movers_.size() || !movers_[slot].in_still_grid) return;
    Mover& mv = movers_[slot];
    const i32 gx = push_cell_of(x), gz = push_cell_of(z);
    if (gx == mv.gx && gz == mv.gz) return;
    const u32 filler = still_grid_.remove(mv.gx, mv.gz, mv.cell);
    if (filler != ~0u) movers_[filler].cell = mv.cell;
    mv.gx = gx, mv.gz = gz;
    mv.cell = still_grid_.add(gx, gz, slot);
}

}  // namespace server
