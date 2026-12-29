// SPDX-License-Identifier: GPL-3.0-or-later
// What flies: an arrow, a spectral arrow, a snowball, an egg, an ender pearl, a potion that is thrown and a bottle o' enchanting
// - what those two spill is server/entities/potions.cpp's - and a blaze's small fireball and the dragon's, whose own is
// server/mobs/mob_blaze.cpp (the cloud that one leaves: server/entities/clouds.cpp). Ports of (26.3):
//   Projectile (tick, checkLeftOwner, isOutsideOwnerCollisionRange, canHitEntity, hitTargetOrDeflectSelf, deflect,
//   onHit, onHitBlock, getAddEntityPacket's owner), ProjectileUtil (getHitResultOnMoveVector, getEntityHitResult,
//   getManyEntityHitResult, computeMargin), ThrowableProjectile.tick, ThrowableItemProjectile,
//   Snowball (onHitEntity, onHit), ThrownEgg.onHit, ThrownEnderpearl.onHit, AbstractArrow (tick, stepMoveAndHit,
//   canHitEntity, onHitEntity, onHitBlock, doKnockback, playerTouch, tryPickup), Arrow / SpectralArrow
//   .doPostHurtEffects (what a trident has of its own: server/entities/tridents.cpp), and BlockBehaviour.onProjectileHit of the
//   block classes that have one and are ported (what shoots them, a bow and a crossbow: server/items/ranged_weapons.cpp)
//
// How one moves is src/phys's (phys::throwable_*, phys::arrow_*: held to recordings of a vanilla server); who is
// in its way is asked here, between the parts of its tick, and what it hits is told here.
//
// A projectile is a row of the entity table like any other entity - its velocity, how it is turned, the stack it
// is shown as (what is thrown) or picked up as (an arrow), who shot it - and a Shot by its slot for the rest.
// Every one is made by add_shot, whoever asks: a hand, a bow, a dispenser, a command, a chunk that comes back.
//
// What is elsewhere: a firework rocket (server/entities/fireworks.cpp), a trident (tridents.cpp), a fishing hook (fishing.cpp),
// a wind charge, a ghast's fireball, and how a blow throws those back (wind_charges.cpp), a wither's skull
// (server/mobs/wither_skulls.cpp).
#include <algorithm>
#include <cmath>

#include "item/ammo.hpp"
#include "item/codec.hpp"
#include "server/entities/combat.hpp"
#include "server/entities/enchantment_effects.hpp"
#include "server/game.hpp"
#include "server/items/loot_level.hpp"
#include "server/records/criteria.hpp"
#include "server/records/scores.hpp"
#include "server/records/tracks.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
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
        case entity_type::kShulkerBullet: return kShotBullet;
        case entity_type::kSmallFireball: return kShotSmallFireball;
        case entity_type::kSplashPotion: return kShotSplashPotion;
        case entity_type::kLingeringPotion: return kShotLingeringPotion;
        case entity_type::kExperienceBottle: return kShotExperienceBottle;
        case entity_type::kDragonFireball: return kShotDragonFireball;
        case entity_type::kFireworkRocket: return kShotRocket;
        case entity_type::kTrident: return kShotTrident;
        case entity_type::kWindCharge: return kShotWindCharge;
        case entity_type::kBreezeWindCharge: return kShotBreezeWindCharge;
        case entity_type::kEyeOfEnder: return kShotEye;
        case entity_type::kFishingBobber: return kShotHook;
        case entity_type::kLlamaSpit: return kShotSpit;
        case entity_type::kFireball: return kShotLargeFireball;
        case entity_type::kWitherSkull: return kShotWitherSkull;
        case entity_type::kIceBall: return kShotIceBall;
        default: return kNoShot;
    }
}

// ThrowableItemProjectile.getDefaultItem, AbstractArrow.getDefaultPickupItem, Fireball.getDefaultItem: one of the
// item its class is of - what a projectile is shown or picked up as when nothing says otherwise.
ItemStack Game::default_shot_item(u8 kind) {
    static constexpr u32 kItems[] = {0,
                                     gen::item::kArrow,
                                     gen::item::kSpectralArrow,
                                     gen::item::kSnowball,
                                     gen::item::kEgg,
                                     gen::item::kEnderPearl,
                                     0,
                                     gen::item::kFireCharge,
                                     gen::item::kSplashPotion,
                                     gen::item::kLingeringPotion,
                                     gen::item::kExperienceBottle,
                                     0,
                                     gen::item::kFireworkRocket,
                                     gen::item::kTrident,
                                     0,
                                     0,
                                     gen::item::kEnderEye,
                                     0,
                                     gen::item::kFireCharge,
                                     0,
                                     0,
                                     gen::item::kIceBall};
    static_assert(std::size(kItems) == kShotKinds && kShotBullet == 6 && kShotDragonFireball == 11 && kShotRocket == 12 &&
                  kShotTrident == 13 && kShotEye == 16 && kShotHook == 17 && kShotLargeFireball == 18 && kShotSpit == 19 &&
                  kShotWitherSkull == 20 && kShotIceBall == 21);
    // (a ShulkerBullet is no item's, nor is a DragonFireball, a wind charge, a hook, spit, a WitherSkull)
    if (!has_item(kind)) return {};
    return ItemStack(kItems[kind], 1);
}

// The body it flies as: its size, and what pulls it down (ThrowableProjectile.getDefaultGravity, AbstractThrownPotion's,
// ThrownExperienceBottle's) - of what is thrown, and of a fireball.
const phys::Kind& Game::body_of_shot(u8 kind) {
    switch (kind) {
        case kShotPearl: return phys::kPearl;
        case kShotSplashPotion:
        case kShotLingeringPotion: return phys::kPotion;
        case kShotExperienceBottle: return phys::kExperienceBottle;
        case kShotSmallFireball:
        case kShotWitherSkull: return phys::kHurting;  // (a blue one is slower: phys::kBlueSkull, which tick_fireball takes)
        case kShotLargeFireball:                       // (EntityTypes.FIREBALL: a block wide as well)
        case kShotDragonFireball: return phys::kDragonFireball;
        case kShotWindCharge:
        case kShotBreezeWindCharge: return phys::kWindCharge;
        case kShotHook: return phys::kHook;
        default: return phys::kThrown;
    }
}

// ---------------------------------------------------------------------------- made and gone

// A projectile with everything about it said, as it is after Projectile.shoot - `velocity`, and turned that way
// (`yaw`, `pitch`) - and Level.addFreshEntity: a new one, one out of a tag, one that comes back with its chunk.
// `stack`: what it is shown as (ThrowableItemProjectile.setItem: one of it) or, an arrow, picked up as - of a
// fireball, as what reads its tag sets it (Fireball.readAdditionalSaveData: "setItem(...)"), which its viewers are
// told of; what a blaze shoots is told of nothing (Game::shoot_small_fireball).
// `owner`: the row of who shot it, kNone for nobody. Returns its slot.
u32 Game::add_shot(u32 type, Uuid uuid, double x, double y, double z, const double velocity[3], float yaw, float pitch,
                   ItemStack stack, u32 owner) {
    const u8 kind = shot_kind(type);
    DCHECK(kind != kNoShot);
    // (Who shot it, before the row is made: making it may move the rows.)
    const entity::Handle by = owner == kNone ? 0 : ents_.handle(owner);
    const Uuid by_uuid = owner == kNone ? Uuid{} : ents_.uuid[owner];
    entity::Store::Moves moved;
    // (Entity.setYRot, setXRot, setDeltaMovement: what is no number is not taken.)
    const u32 row =
        tracker_.spawn(type, false, uuid, x, y, z, std::isfinite(yaw) ? yaw : 0.0f, std::isfinite(pitch) ? pitch : 0.0f, moved);
    if (LIKELY(std::isfinite(velocity[0]) && std::isfinite(velocity[1]) && std::isfinite(velocity[2])))
        ents_.vx[row] = velocity[0], ents_.vy[row] = velocity[1], ents_.vz[row] = velocity[2];
    else
        ents_.vx[row] = ents_.vy[row] = ents_.vz[row] = 0.0;
    tracker_.created_with_velocity(row);
    ents_.set_shot_owner(row, by);
    if (arrow_kind(kind)) {
        // Arrow.ID_EFFECT_COLOR as a client assumes it: any other is sent. (A trident's column has how hard it is drawn back -
        // ThrownTrident's constructors: "entityData.set(ID_LOYALTY, getLoyaltyFromItem(...))".)
        ents_.fuse[row] = kind == kShotTrident ? 0 : shot::kNoColor;
        // (...which is set, and so is news with its first tick to who has just been told it: SynchedEntityData.set.)
        if (UNLIKELY(kind == kShotTrident)) ents_.set_trident(row, Enchants::loyalty(*this, stack, row), false);
        ents_.item[row] = std::move(stack);
    } else if (has_item(kind)) {
        static_assert(proto::gen::entity_data::fireball::kItemStack ==
                          proto::gen::entity_data::throwable_item_projectile::kItemStack &&
                      proto::gen::entity_data::firework_rocket_entity::kIdFireworksItem ==
                          proto::gen::entity_data::throwable_item_projectile::kItemStack);
        ents_.set_thrown_item(row, std::move(stack));
        if (kind == kShotSmallFireball || kind == kShotLargeFireball) ents_.shot_flags[row] |= shot::kItemSet;
        if (kind == kShotRocket) ents_.fuse[row] = 0;  // attached to nobody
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
    if (UNLIKELY(kind == kShotTrident)) {
        s.sound = gen::sound::kItemTridentHitGround;  // getDefaultHitGroundSoundEvent
        s.arrow.water_inertia = 0.99f;                // getWaterInertia
    }
    if (UNLIKELY(target_kind(kind))) {
        static_assert(entity_type::kInfo[entity_type::kFireball].width <= 2 * kTargetReach &&
                      entity_type::kInfo[entity_type::kShulkerBullet].width <= 2 * kTargetReach &&
                      entity_type::kInfo[entity_type::kWindCharge].width <= 2 * kTargetReach &&
                      entity_type::kInfo[entity_type::kBreezeWindCharge].width <= 2 * kTargetReach);
        s.gx = push_cell_of(x), s.gz = push_cell_of(z);
        s.cell = target_grid_.add(s.gx, s.gz, slot);
        s.in_grid = true;
    }
    DCHECK(static_cast<double>(entity_type::kInfo[type].width) <= 2 * kTargetReach);  // (shots_near)
    if (UNLIKELY(shot_cells_kept_)) enter_shot_cells(slot);
    start_ticking(slot, gp::kMoverShot);
    if (UNLIKELY(kind == kShotHook)) fishing_hook_made(slot, owner);
    return slot;
}

// Entity.discard.
void Game::remove_shot(u32 slot, bool told) {
    if (!told) Scores::gone(*this, ents_.by_slot(slot));
    unride(ents_.by_slot(slot));
    Shot& s = shots_[slot];
    DCHECK(s.kind != kNoShot);
    if (s.in_grid) {
        const u32 filler = target_kind(s.kind) ? target_grid_.remove(s.gx, s.gz, s.cell) : arrow_grid_.remove(s.gx, s.gz, s.cell);
        if (filler != ~0u) shots_[filler].cell = s.cell;
    }
    if (UNLIKELY(shot_cells_kept_)) leave_shot_cells(slot);
    if (UNLIKELY(s.kind == kShotHook)) fishing_hook_gone(slot);
    forget_pierced(s);
    shot_slots_[s.index] = shot_slots_.back();
    shots_[shot_slots_.back()].index = s.index;
    shot_slots_.pop_back();
    s = {};
    stop_ticking(slot);
    entity::Store::Moves moved;
    tracker_.despawn(ents_.by_slot(slot), out_.data(), moved);
}

// Projectile.getOwner: the row of who shot it - kNone for nobody, and for somebody who is not here. (An EntityReference,
// as Game::referred reads one; its handle is in the entity table, where the tracker has it for the add_entity.) By the
// UUID it finds whoever has it: a player that came back, and the skeleton whose chunk was loaded after its arrow's.
// `though_dead`: a player whose death is over as well, who is out of the level
// (ThrownEnderpearl.findOwnerIncludingDeadPlayer).
u32 Game::shot_owner(u32 slot, bool though_dead) {
    const Shot& s = shots_[slot];
    if (!s.has_owner) return kNone;
    const u32 row = ents_.by_slot(slot);
    u32 owner = ents_.resolve(ents_.shot_owner(row));
    if (owner == kNone && (owner = ents_.find(s.owner_uuid)) != kNone) ents_.set_shot_owner(row, ents_.handle(owner));
    return though_dead ? owner : in_level(owner);
}

// ---------------------------------------------------------------------------- thrown

// Projectile.spawnProjectileFromRotation(factory, level, stack, shooter, yOffset, power, uncertainty): one of
// `type`, made a tenth of a block under its shooter's eyes ("getEyeY() - 0.10000000149011612"), its shooter's,
// and shot the way that one looks - off by what is drawn, and with what the shooter moves by itself.
// (`angle`: that much to the side, as BowItem.shootProjectile has it of a second arrow.)
u32 Game::shoot_from(u32 type, u32 shooter, ItemStack stack, float y_offset, float power, float uncertainty, float angle) {
    phys::Motion m{{ents_.x[shooter], eye_y(shooter) - 0.10000000149011612, ents_.z[shooter]}, {0, 0, 0}};
    float rot[2] = {0, 0};
    double drawn[6];
    for (double& d : drawn) d = random_double();
    phys::shoot_from_rotation(m, rot, ents_.pitch[shooter], ents_.yaw[shooter] + angle, y_offset, power, uncertainty, drawn,
                              known_movement(shooter).data(), (ents_.flags[shooter] & flag::kOnGround) != 0);
    // Mth.createInsecureUUID
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const u32 slot = add_shot(type, uuid, m.pos[0], m.pos[1], m.pos[2], m.vel, rot[0], rot[1], std::move(stack), shooter);
    ents_.flags[ents_.by_slot(slot)] |= flag::kNeedsSync;  // Projectile.shoot: "needsSync = true"
    return slot;
}

// Projectile.spawnProjectileUsingShoot(projectile, level, stack, x, y, z, power, uncertainty) - a dispenser's, which nobody
// shot, a crossbow's: one of `type` made at `at` and shot along `towards`, off by what is drawn.
u32 Game::shoot_towards(u32 type, const double at[3], const double towards[3], ItemStack stack, float power, float uncertainty,
                        u32 owner) {
    phys::Motion m{{at[0], at[1], at[2]}, {0, 0, 0}};
    float rot[2] = {0, 0};
    double drawn[6];
    for (double& d : drawn) d = random_double();
    phys::shoot(m, rot, towards[0], towards[1], towards[2], power, uncertainty, drawn);
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const u32 slot = add_shot(type, uuid, m.pos[0], m.pos[1], m.pos[2], m.vel, rot[0], rot[1], std::move(stack), owner);
    ents_.flags[ents_.by_slot(slot)] |= flag::kNeedsSync;
    return slot;
}

// SnowballItem / EggItem / EnderpearlItem / IceBallItem.use: heard by everybody about, thrown the way its holder looks at a
// block and a half a tick, one less in the hand - and of a pearl, a second before the next (its use_cooldown: Game::after_use,
// of whoever asked for this). SplashPotionItem / LingeringPotionItem / ExperienceBottleItem.use: the
// same, but twenty degrees over that way ("-20.0f") and slower.
Game::Used Game::throw_item(u32 pi, const ItemStack& held, u32 hand) {
    if (UNLIKELY(ents_.full())) return Used::kFail;
    struct Throw {
        u32 type, sound, source;
        float y_offset, power;
    };
    const Throw how = [&]() -> Throw {
        constexpr u32 kNeutral = cb::Sound::kSourceNeutral, kPlayers = cb::Sound::kSourcePlayers;
        switch (held.info().kind) {
            case gen::item_kind::kEgg: return {entity_type::kEgg, gen::sound::kEntityEggThrow, kPlayers, 0.0f, 1.5f};
            case gen::item_kind::kIceBall: return {entity_type::kIceBall, gen::sound::kEntityIceBallThrow, kPlayers, 0.0f, 1.5f};
            case gen::item_kind::kEnderPearl:
                return {entity_type::kEnderPearl, gen::sound::kEntityEnderPearlThrow, kNeutral, 0.0f, 1.5f};
            case gen::item_kind::kSplashPotion:
                return {entity_type::kSplashPotion, gen::sound::kEntitySplashPotionThrow, kPlayers, -20.0f, 0.5f};
            case gen::item_kind::kLingeringPotion:
                return {entity_type::kLingeringPotion, gen::sound::kEntityLingeringPotionThrow, kNeutral, -20.0f, 0.5f};
            case gen::item_kind::kExperienceBottle:
                return {entity_type::kExperienceBottle, gen::sound::kEntityExperienceBottleThrow, kNeutral, -20.0f, 0.7f};
            default: return {entity_type::kSnowball, gen::sound::kEntitySnowballThrow, kNeutral, 0.0f, 1.5f};
        }
    }();
    if (UNLIKELY(shot_kind(how.type) == kNoShot)) return Used::kFail;  // (a type that this server does not move)
    play_sound(how.sound, how.source, ents_.x[pi], ents_.y[pi], ents_.z[pi], 0.5f, 0.4f / (random_float() * 0.4f + 0.8f));
    const u32 item = held.item();
    spawned_of(shoot_from(how.type, pi, held.with_count(1), how.y_offset, how.power, 1.0f), held);
    award_stat(pi, stat::used(item));
    consume(pi, hand);
    return Used::kSuccess;
}

// ---------------------------------------------------------------------------- shot

// Entity.applyComponentsFromItemStack(stack), Entity's own part of it: an entity made of a stack that has a name goes by
// it ("setCustomName(value)": true), and keeps its custom data ("this.customData = value") - a compound, as its type and its
// payload; none where it is empty.
bool Game::name_after_stack(u32 row, const ItemStack& stack) {
    if (LIKELY(!stack.patch())) return false;  // (no item has either by itself)
    using State = item::Patches::State;
    const item::Patches::Found name = item::effective(stack, item::component::kCustomName);
    const bool named = name.state == State::kSet && !name.value.empty();
    if (named) {
        ents_.make_cold(row).name.assign(name.value.begin(), name.value.end());
        ents_.dirty[row] |= 1u << proto::gen::entity_data::entity::kCustomName;
    }
    const item::Patches::Found data = item::effective(stack, item::component::kCustomData);
    if (data.state == State::kSet && data.value.size() > 2 && data.value[0] == nbt::kCompound)
        ents_.make_cold(row).data.assign(data.value.begin(), data.value.end());
    return named;
}

// AbstractArrow's constructor for what a weapon shoots, on the arrow `slot` that was made of the stack it is
// picked up as: that one's name ("applyComponentsFromItemStack(pickupItemStack)" - what is thrown,
// ThrowableItemProjectile, takes none), by what, whether anybody may pick it up, how many it goes through
// ("setPierceLevel((byte) pierceLevel)": piercing), whether it is critical - and its colour, if it carries a potion
// (Arrow.updateColor). Then Projectile.applyOnProjectileSpawned: what the weapon's
// enchantments do to what it shoots (flame: it burns). Returns its row.
u32 Game::make_arrow(u32 type, u32 slot, const ItemStack& weapon, u8 pickup, bool critical) {
    const u32 row = ents_.by_slot(slot);
    name_after_stack(row, ents_.item[row]);
    Shot& s = shots_[slot];
    s.pickup = pickup;
    s.weapon = item::fired_from(weapon, 1);
    if (UNLIKELY(weapon.enchanted()))
        if (const i32 pierces = Enchants::piercing(*this, weapon, ents_.item[row], shot_owner(slot)); pierces > 0)
            ents_.set_arrow_pierce(row, static_cast<i8>(pierces));
    ents_.set_arrow_flag(row, shot::kCritical, critical);
    if (type == entity_type::kArrow) ents_.set_arrow_color(row, item::potion_color(ents_.item[row]));
    // (The stack it is made of first, then the weapon where that is another item: EnchantmentHelper.onProjectileSpawned.)
    const u32 made_of = ents_.item[row].item();
    spawned_of(slot, ents_.item[row], Enchants::kNowhere);
    if (!weapon.empty() && weapon.item() != made_of) spawned_of(slot, weapon, Enchants::kShotWeapon);
    return ents_.by_slot(slot);
}

// EnchantmentHelper.onProjectileSpawned(level, stack, projectile): what the enchantments of a stack do to what was made of it or
// shot by it, once it is in the level - flame alone does anything (PROJECTILE_SPAWNED), and asks for nothing: a rocket that
// carries it burns as an arrow does. Ignite.apply: "entity.igniteForSeconds(duration)".
void Game::spawned_of(u32 slot, const ItemStack& stack, u32 at) {
    if (beside(gen::combat::kDoesProjectileSpawned)) return is_shot(slot) ? Enchants::spawned(*this, slot, stack, at) : void();
    const float seconds = item::shot_ignite_seconds(stack);
    if (LIKELY(!(seconds > 0.0f))) return;
    phys::Body& body = movers_[slot].body;
    body.fire_ticks = std::max(body.fire_ticks, floor_int(static_cast<double>(seconds * 20.0f)));
}

// ---------------------------------------------------------------------------- who is in the way

// Entity.canBeHitByProjectile: "isAlive() && isPickable()" - what lives and is not dying, a primed TNT, a falling
// block, a boat; no marker, no spectator, and nothing that is merely there (an item, an orb, another projectile).
bool Game::can_be_hit(u32 row) const {
    if (row < players_.size()) return !players_[row].spectator() && !dead_or_dying(row);
    const u32 type = ents_.type[row];
    if (!entity_type::pickable(type)) return false;
    if (!living(row)) return true;
    if (dead_or_dying(row)) return false;
    if (type != entity_type::kArmorStand) return true;
    const entity::Cold* cold = ents_.cold(row);
    return !(cold && (cold->bits & entity::cold::kMarker));
}

// Level.getEntities(shot, area, ...), of what can be hit at all: the rows of what is pickable and touches `area`,
// from the places such entities are kept in - players and what lives and moves, what nothing moves, primed TNT,
// falling blocks, what flies and can be hit. Rows: good until anything is made or removed.
void Game::pickable_in(const world::Aabb& area, std::vector<u32>& rows) {
    rows.clear();
    const auto in_grid = [&](PushGrid& grid, float half_width) {
        const double reach = static_cast<double>(half_width);
        grid.for_each(push_cell_of(area.min[0] - reach), push_cell_of(area.min[2] - reach), push_cell_of(area.max[0] + reach),
                      push_cell_of(area.max[2] + reach), [&](u32 slot) {
                          const u32 row = ents_.by_slot(slot);
                          if (row != kNone && world::intersects(area, box_of(row)) && !out_of_sections(row, area))
                              rows.push_back(row);
                      });
    };
    in_grid(push_grid_, push_half_width_);
    if (still_grid_.size() != 0) in_grid(still_grid_, still_half_width_);
    for (const std::vector<u32>* slots : {&tnt_, &falling_slots_})
        for (const u32 slot : *slots)
            if (const u32 row = ents_.by_slot(slot); row != kNone && world::intersects(area, box_of(row))) rows.push_back(row);
    targets_in(area, [&](u32 row) { rows.push_back(row); });
}

// What flies and can be hit is somewhere else: whoever moves one says so - its tick (tick_fireball, tick_bullet) and
// Game::teleport.
void Game::move_in_target_grid(u32 slot, double x, double z) {
    Shot& s = shots_[slot];
    const i32 gx = push_cell_of(x), gz = push_cell_of(z);
    if (LIKELY(gx == s.gx && gz == s.gz) || !target_kind(s.kind)) return;
    const u32 filler = target_grid_.remove(s.gx, s.gz, s.cell);
    if (filler != ~0u) shots_[filler].cell = s.cell;
    s.gx = gx, s.gz = gz;
    s.cell = target_grid_.add(gx, gz, slot);
}

// ...and all that flies (shots_near): in the cells while those are kept, and where it is by now.
void Game::enter_shot_cells(u32 slot) {
    Shot& s = shots_[slot];
    const u32 row = ents_.by_slot(slot);
    s.px = ShotCells::cell_of(floor_int(ents_.x[row])), s.pz = ShotCells::cell_of(floor_int(ents_.z[row]));
    s.place = shot_cells_.add(s.px, s.pz, slot);
}
void Game::leave_shot_cells(u32 slot) {
    const Shot& s = shots_[slot];
    if (const u32 filler = shot_cells_.remove(s.px, s.pz, s.place); filler != ~0u) shots_[filler].place = s.place;
}
void Game::move_in_shot_cells(u32 slot) {
    if (UNLIKELY(!is_shot(slot))) return;  // (its tick was its end)
    const Shot& s = shots_[slot];
    const u32 row = ents_.by_slot(slot);
    if (LIKELY(ShotCells::cell_of(floor_int(ents_.x[row])) == s.px && ShotCells::cell_of(floor_int(ents_.z[row])) == s.pz))
        return;
    leave_shot_cells(slot);
    enter_shot_cells(slot);
}
void Game::keep_shot_cells(bool keep) {
    if (LIKELY(keep == shot_cells_kept_)) return;
    for (const u32 slot : shot_slots_) keep ? enter_shot_cells(slot) : leave_shot_cells(slot);
    shot_cells_kept_ = keep;
}

// Projectile.canHitEntity, and AbstractArrow's: what can be hit at all - but not who shot it, nor what that one sits on and who
// sits there too, until it is clear of them all, and no player by a player's arrow where that one may not hurt them
// (Player.canHarmPlayer: the game rule, and their teams).
bool Game::shot_can_hit(u32 slot, u32 target, u32 owner) const {
    const Shot& s = shots_[slot];
    const u32 np = static_cast<u32>(players_.size());
    if (arrow_kind(s.kind) && target < np && owner != kNone && owner < np && !can_harm_player(owner, target)) return false;
    if (!can_be_hit(target)) return false;
    // "piercingIgnoreEntityIds == null || !piercingIgnoreEntityIds.contains(entity.getId())": whom it has gone through.
    if (UNLIKELY(s.pierced_count != 0) && has_pierced(s, ents_.handle(target), kNone)) return false;
    // AbstractHurtingProjectile.canHitEntity: "super.canHitEntity(entity) && !entity.noPhysics" (an armor stand that nothing
    // holds up).
    if (UNLIKELY(hurting_kind(s.kind)) && target >= np)
        if (const u32 its = ents_.slot[target]; its < movers_.size() && movers_[its].body.no_physics) return false;
    // AbstractWindCharge's, before it: "if (entity instanceof AbstractWindCharge) return false; if (entity.is(END_CRYSTAL))
    // return false".
    if (UNLIKELY(wind_charge_kind(s.kind)))
        if (const u32 type = ents_.type[target];
            type == entity_type::kWindCharge || type == entity_type::kBreezeWindCharge || type == entity_type::kEndCrystal)
            return false;
    return !(owner != kNone && !s.left_owner && same_vehicle(owner, target));
}

// AbstractArrow.piercingIgnoreEntityIds, of the arrow `s`.
bool Game::has_pierced(const Shot& s, entity::Handle who, u32 part) const {
    for (u32 i = s.pierced; i != kNone; i = pierced_[i].next)
        if (pierced_[i].who == who && pierced_[i].part == part) return true;
    return false;
}

void Game::pierce(Shot& s, entity::Handle who, u32 part) {
    u32 at = pierced_free_;
    if (at != kNone)
        pierced_free_ = pierced_[at].next;
    else
        at = static_cast<u32>(pierced_.size()), pierced_.emplace_back();
    pierced_[at] = {who, part, s.pierced};
    s.pierced = at;
    ++s.pierced_count;
}

// AbstractArrow.resetPiercedEntities - and an arrow that is gone.
void Game::forget_pierced(Shot& s) {
    while (s.pierced != kNone) {
        const u32 at = s.pierced;
        s.pierced = pierced_[at].next;
        pierced_[at].next = pierced_free_;
        pierced_free_ = at;
    }
    s.pierced_count = 0;
}

// Projectile.isOutsideOwnerCollisionRange: nobody shot it, or who did no longer touches the way it is about to go
// (and is something that can be touched: EntitySelector.CAN_BE_PICKED) - nor does anybody of those they sit with, from what
// is under them all ("owner.getRootVehicle().getSelfAndPassengers()").
bool Game::shot_outside_owner(u32, u32 row, u32 owner, const double velocity[3]) {
    if (owner == kNone) return true;
    const world::Aabb way = reach_of(box_of(row), velocity);
    const auto touches = [&](u32 who) { return world::intersects(way, box_of(who)); };
    if (LIKELY(!ents_.mounted(owner))) return !touches(owner);
    // "getOwner().getRootVehicle().getSelfAndPassengers()"
    aboard_.assign(1, ents_.riding.root(ents_.slot[owner]));
    ents_.riding.indirect(aboard_[0], aboard_);
    return std::none_of(aboard_.begin(), aboard_.end(), [&](u32 who) { return touches(ents_.by_slot(who)); });
}

// ProjectileUtil.computeMargin: nothing in its first two ticks, then a twentieth of a block more every tick up to 0.3 -
// "Math.max(0.0f, Math.min(0.3f, (float) (tickCount - 2) / 20.0f))".
float Game::shot_margin(const Shot& s) {
    return std::max(0.0f, std::min(0.3f, static_cast<float>(static_cast<i32>(s.ticks) - 2) / 20.0f));
}

// ProjectileUtil.getEntityHitResult(level, shot, from, to, box, canHitEntity, computeMargin(shot)), of all that is no arrow: of
// what the way from `from` to `to` enters - each box grown by the margin - the one it enters first; its row, and where,
// or kNone.
u32 Game::shot_meets(u32 slot, u32 row, const double from[3], const double to[3], const double velocity[3], u32 owner,
                     double at[3]) {
    Shot& s = shots_[slot];
    const world::Aabb area = reach_of(box_of(row), velocity);
    s.met_part = kNone;
    pickable_in(area, shot_scratch_);
    if (LIKELY(shot_scratch_.empty() && dragons_.empty())) return kNone;
    const double margin = static_cast<double>(shot_margin(s));
    u32 found = kNone;
    double nearest = 1.7976931348623157e308;
    const auto look = [&](u32 target, const world::Aabb& box, u32 part) {
        // "bb = entity.getBoundingBox().inflate(margin); location = bb.clip(from, to)" - the nearest, by where.
        double where[3];
        if (!world::clip_box(world::inflated(box, margin, margin, margin), from, to, where)) return;
        const double order = distance2(from, where);
        if (!(order < nearest)) return;
        nearest = order;
        found = target, s.met_part = part;
        at[0] = where[0], at[1] = where[1], at[2] = where[2];
    };
    for (const u32 target : shot_scratch_) {
        if (UNLIKELY(target == row)) continue;  // (Level.getEntities(shot, ...): all but itself - a bullet is in that list)
        if (!shot_can_hit(slot, target, owner)) continue;
        look(target, box_of(target), kNone);
    }
    // A dragon is hit where its parts are (EnderDragon.isPickable: no; EnderDragonPart's: yes) - by what it shot itself not
    // before that is clear of it (Projectile.canHitEntity: "owner.isPartOfSameEntityGraph(entity)", and a part is of its
    // dragon's: EnderDragonPart.getGraphRoot). And a part lives as long as it is there.
    parts_in(area, [&](u32 dragon, u32 part) {
        if (shot_spares_parts(s, owner, dragon)) return;
        look(dragon, dragon_part_box(dragon, part), part);
    });
    return found;
}

// ...and of an arrow (AbstractArrow.stepMoveAndHit: findHitEntities, ProjectileUtil.getManyEntityHitResult): all of them, into
// arrow_meets_. What the way enters is the box itself; else, within the margin of it, where nothing stands between there and its
// middle - then the hit is where the margin was entered. "entitiesHit.sort(comparingDouble(hit ->
// initialPosition.distanceToSqr(hit.getEntity().position())))": the first is the one that stands nearest, wherever it was hit.
void Game::arrow_meets(u32 slot, u32 row, const double from[3], const double to[3], const double velocity[3], u32 owner) {
    arrow_meets_.clear();
    if (UNLIKELY(shots_[slot].kind == kShotTrident)) {
        // ThrownTrident.findHitEntities: "findHitEntity(from, to) != null ? List.of(...) : List.of()", which is nobody once it
        // has hit ("if (dealtDamage) return null") - and one that goes back is stopped by nothing (AbstractArrow.tick: no
        // stepMoveAndHit).
        if (shots_[slot].dealt_damage || movers_[slot].body.no_physics) return;
        double at[3];
        if (const u32 met = shot_meets(slot, row, from, to, velocity, owner, at); met != kNone)
            arrow_meets_.push_back({ents_.handle(met), shots_[slot].met_part, {at[0], at[1], at[2]}, 0.0});
        return;
    }
    const world::Aabb area = reach_of(box_of(row), velocity);
    pickable_in(area, shot_scratch_);
    if (LIKELY(shot_scratch_.empty() && dragons_.empty())) return;
    const Shot& s = shots_[slot];
    const float margin = shot_margin(s);
    const auto look = [&](u32 target, const world::Aabb& box, const double (&feet)[3], u32 part) {
        double where[3];
        if (!world::clip_box(box, from, to, where)) {
            const double wide = static_cast<double>(margin);
            if (!(margin > 0.0f) || !world::clip_box(world::inflated(box, wide, wide, wide), from, to, where)) return;
            double towards[3] = {(box.min[0] + box.max[0]) / 2.0, (box.min[1] + box.max[1]) / 2.0,
                                 (box.min[2] + box.max[2]) / 2.0};
            if (const world::ClipHit block = world::clip_to_border(world_, where, towards); block.hit)
                towards[0] = block.at[0], towards[1] = block.at[1], towards[2] = block.at[2];
            double surface[3];
            if (!world::clip_box(box, where, towards, surface)) return;
        }
        const ArrowMeets met{ents_.handle(target), part, {where[0], where[1], where[2]}, distance2(from, feet)};
        // (In its place, behind those that stand as near: a stable sort, of the few there are.)
        usize at = arrow_meets_.size();
        while (at != 0 && met.order < arrow_meets_[at - 1].order) --at;
        arrow_meets_.insert(arrow_meets_.begin() + static_cast<std::ptrdiff_t>(at), met);
    };
    for (const u32 target : shot_scratch_)
        if (LIKELY(target != row) && shot_can_hit(slot, target, owner))
            look(target, box_of(target), {ents_.x[target], ents_.y[target], ents_.z[target]}, kNone);
    // ...and a dragon's parts, as shot_meets has them - each an entity of its own, whom an arrow goes through once.
    parts_in(area, [&](u32 dragon, u32 part) {
        if (UNLIKELY(s.pierced_count != 0) && has_pierced(s, ents_.handle(dragon), part)) return;
        if (shot_spares_parts(s, owner, dragon)) return;
        look(dragon, dragon_part_box(dragon, part), dragon_of(dragon).body.part[part], part);
    });
}

// ---------------------------------------------------------------------------- the tick

void Game::tick_shot(u32 slot, u32 row) {
    Shot& s = shots_[slot];
    ++s.ticks;
    if (UNLIKELY(s.kind == kShotBullet)) {
        if (difficulty_ != Difficulty::kPeaceful) shot_fired(slot);  // (its "super.tick()" is before it moves)
        return tick_bullet(slot, row);                               // (server/mobs/mob_shulker.cpp; it asks where it was)
    }
    s.old_pos[0] = ents_.x[row], s.old_pos[1] = ents_.y[row], s.old_pos[2] = ents_.z[row];
    if (UNLIKELY(fireball_kind(s.kind))) return tick_fireball(slot, row);  // (server/mobs/mob_blaze.cpp)
    if (UNLIKELY(s.kind == kShotRocket)) return tick_rocket(slot, row);    // (server/entities/fireworks.cpp)
    if (UNLIKELY(s.kind == kShotTrident)) return tick_trident(slot, row);
    if (UNLIKELY(wind_charge_kind(s.kind))) return tick_wind_charge(slot, row);
    if (UNLIKELY(s.kind == kShotEye)) return tick_ender_eye(slot, row);
    if (UNLIKELY(s.kind == kShotHook)) return tick_fishing_hook(slot, row);
    if (UNLIKELY(s.kind == kShotSpit)) return tick_spit(slot, row);  // (server/mobs/mob_llama.cpp)
    if (arrow_kind(s.kind)) return tick_arrow(slot, row);
    tick_thrown(slot, row);
    if (is_shot(slot) && shots_[slot].kind == kShotPearl) hold_pearl(slot);
}

// ThrownEnderpearl.tick, behind the rest of it: "if ((--ticketTimer <= 0L || previousChunkX != ... || previousChunkZ != ...) &&
// owner instanceof ServerPlayer) ticketTimer = registerAndUpdateEnderPearlTicket(this)" - the chunk it is in, and two about it,
// are held for forty ticks, and anew when they are nearly over or it is in another chunk; for a player that is on the server,
// wherever in it, and one that is dead (findOwnerIncludingDeadPlayer). So it flies on with nobody near, and lands.
void Game::hold_pearl(u32 slot) {
    constexpr i32 kRadius = 2, kTicks = 40;
    Shot& s = shots_[slot];
    const u32 row = ents_.by_slot(slot);
    const i32 cx = chunk_of(ents_.x[row]), cz = chunk_of(ents_.z[row]);
    if (s.ticket_timer > 0) --s.ticket_timer;
    if (LIKELY(s.ticket_timer > 0 && chunk_of(s.old_pos[0]) == cx && chunk_of(s.old_pos[2]) == cz)) return;
    const u32 owner = shot_owner(slot, true);
    if (owner != kNone ? owner >= players_.size() : !s.has_owner || others_.who(s.owner_uuid) == nullptr) return;
    place_ticket(cx, cz, kRadius, kTicks);
    s.ticket_timer = kTicks - 1;
}

// Projectile.tick: "if (!hasBeenShot) { gameEvent(PROJECTILE_SHOOT, getOwner()); hasBeenShot = true; }" - the "super.tick()" of
// each class, wherever in its tick that stands.
void Game::shot_fired(u32 slot) {
    Shot& s = shots_[slot];
    if (LIKELY(s.has_been_shot)) return;
    s.has_been_shot = true;
    if (UNLIKELY(listeners_.any())) game_event_of(events::kProjectileShoot, ents_.by_slot(slot), shot_owner(slot));
}

// Projectile.onHit, behind what the class makes of its hit: PROJECTILE_LAND, where it met an entity or in the block it met. The
// hit may have been its end - an arrow is gone in it, a rocket goes off at the block -: `itself` is taken down before
// (shot_source: nothing while nobody listens).
EventSource Game::shot_source(u32 slot) { return UNLIKELY(listeners_.any()) ? event_source(ents_.by_slot(slot)) : EventSource{}; }
void Game::shot_landed(u32 slot, const EventSource& itself, double x, double y, double z) {
    if (UNLIKELY(listeners_.any()) && itself.there)
        post_game_event(events::kProjectileLand, x, y, z, is_shot(slot) ? ents_.by_slot(slot) : kNone, kNoState, &itself);
}
void Game::shot_landed_in(u32 slot, BlockPos pos, const EventSource* itself) {
    if (LIKELY(!listeners_.any()) || (!is_shot(slot) && !(itself && itself->there))) return;
    const bool here = is_shot(slot);
    post_game_event(events::kProjectileLand, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, here ? ents_.by_slot(slot) : kNone,
                    world_.block(pos.x, pos.y, pos.z), here ? nullptr : itself);
}

// What a tick said of fire and lava, taken (Game::took_fire): a tick of burning and lava hurt nothing that flies
// (Projectile.hurtServer: "markHurt(); return false") - its viewers are told how it moves. (A fireball's, and a wind charge's,
// is AbstractHurtingProjectile's, "return false" alone: they are not; and a blaze's and a ghast's fireball go out unheard -
// Fireball's playEntityOnFireExtinguishedSound is empty.)
void Game::shot_took_fire(u32 slot, const double began[3]) {
    const u32 row = ents_.by_slot(slot);
    phys::Body& body = movers_[slot].body;
    const u8 flies = shots_[slot].kind;
    const bool unhurt = hurting_kind(flies) || flies == kShotEye;  // (EyeOfEnder.hurtServer: "return false" too)
    if (UNLIKELY(flies == kShotSmallFireball || flies == kShotLargeFireball)) body.extinguished = false;
    if (const Burnt burnt = took_fire(row, body, began, false); UNLIKELY(burnt.any()) && !unhurt)
        ents_.flags[row] |= flag::kSyncVelocity;
    // PowderSnowBlock.entityInside: what burns in it melts it - "entity.mayInteract(level, pos)".
    // (Of a player's each cell is asked by itself.)
    if (UNLIKELY(body.melted)) {
        const u32 owner = shot_owner(slot);
        if (owner < players_.size() || owner == kNone || mob_griefing_)
            melt_all(body, row, owner);
        else
            body.melted = 0;
    }
    movers_[slot].body.freezes = 0, movers_[slot].body.ignited = false;
}

// ThrowableProjectile.tick: gravity and drag, the look along its way, there; then Projectile.tick - is it clear
// of who threw it, Entity.baseTick - and what it hit is told.
void Game::tick_thrown(u32 slot, u32 row) {
    Shot& s = shots_[slot];
    // ThrownEnderpearl.tick: the pearl of a player who has died is gone, by the game rule ender_pearls_vanish_on_death.
    // (An owner that died in another dimension: its game says so - Note::kOwnerDied, Game::owner_died.)
    if (s.kind == kShotPearl && LIKELY(pearls_vanish_)) {
        if (const u32 owner = shot_owner(slot, true); owner != kNone && owner < players_.size() && dead_or_dying(owner))
            return remove_shot(slot);
    }
    const phys::Kind& kind = body_of_shot(s.kind);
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
    shot_fired(slot);
    shot_took_fire(slot, began);
    // (applyEffectsFromBlocks comes before the hit: a plate it flew into has clicked before it breaks.)
    if (UNLIKELY(movers_[slot].body.told)) {
        entities_told(slot);
        if (!is_shot(slot)) return;
    }
    if (UNLIKELY(!in_portal_.empty()) && by_portal(slot, false)) return;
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
    w.arrow_life = arrow_life_;
    float rot[2] = {ents_.yaw[row], ents_.pitch[row]};
    const double began[3] = {m.pos[0], m.pos[1], m.pos[2]};
    phys::Flight f;
    const phys::ArrowTick tick = phys::arrow_begin(w, m, movers_[slot].body, s.arrow, rot, f, &random_float_of, this);
    ents_.set_arrow_flag(row, shot::kInGround, s.arrow.in_ground);
    if (tick != phys::ArrowTick::kFlies) {
        store_motion(row, m, movers_[slot].body);
        if (tick == phys::ArrowTick::kGone) return remove_shot(slot);  // tickDespawn: its minute in the ground is over
        shot_took_fire(slot, began);  // (and its fire is shown as the tick left it: setSharedFlagOnFire)
        sync_arrow_grid(slot);
        // Arrow.tick: half a minute in the ground, and the potion it carried is gone.
        if (UNLIKELY(s.arrow.in_ground_time >= 600) && s.kind == kShotArrow && ents_.fuse[row] != shot::kNoColor)
            tipped_arrow_fades(slot);
        return;
    }
    ents_.yaw[row] = rot[0], ents_.pitch[row] = rot[1];
    ents_.vx[row] = m.vel[0], ents_.vy[row] = m.vel[1], ents_.vz[row] = m.vel[2];
    if (!s.left_owner) s.left_owner = shot_outside_owner(slot, row, shot_owner(slot), m.vel);  // checkLeftOwner
    const bool first = !s.has_been_shot;
    // stepMoveAndHit: to the first of whom its way goes through, all of whom are hit - until one deflects it, or it is gone, as
    // one that does not pierce is with the first it hurts. One that pierces goes on from there to where a block ends its way,
    // past those it has hit: each time round it has hit one more, and it hits no more than its level says and one.
    for (;;) {
        double from[3], at[3];
        for (u32 a = 0; a < 3; ++a) from[a] = m.pos[a];
        const u32 owner = shot_owner(slot);
        arrow_meets(slot, row, from, f.to, m.vel, owner);
        for (u32 a = 0; a < 3; ++a) at[a] = arrow_meets_.empty() ? f.to[a] : arrow_meets_[0].at[a];
        phys::arrow_move(w, m, movers_[slot].body, from, at);
        store_motion(row, m, movers_[slot].body);
        // "applyEffectsFromBlocks(initialPosition, nextLocation)" comes before the hit - the button an arrow flew into is in
        // before the arrow is heard.
        if (UNLIKELY(movers_[slot].body.told)) {
            entities_told(slot);
            row = ents_.by_slot(slot);
            if (row == kNone || !is_shot(slot)) return;
        }
        const bool taken = UNLIKELY(!in_portal_.empty()) && by_portal(slot, true);
        if (UNLIKELY(taken) && !is_shot(slot)) return;
        if (taken || (arrow_meets_.empty() && !f.block.hit)) break;
        const entity::Handle whose = owner == kNone ? 0 : ents_.handle(owner);
        bool deflected = false;
        if (arrow_meets_.empty()) {
            shot_hit_block(slot, f.block);
        } else {  // hitTargetsOrDeflectSelf
            // (By index: nothing that a hit does looks along an arrow's way, but the list is a member.)
            for (usize i = 0; i < arrow_meets_.size() && !deflected && is_shot(slot); ++i) {
                const ArrowMeets met = arrow_meets_[i];
                shots_[slot].met_part = met.part;
                deflected = shot_hit_entity(slot, met.who, met.at);
            }
        }
        // (What it hit may have made and removed entities - itself too: nothing from before is good now. Of one that is gone the
        // tick goes on to its end all the same, where it is told that it was shot.)
        row = ents_.by_slot(slot);
        if (row == kNone || !is_shot(slot)) {
            if (UNLIKELY(first)) game_event(events::kProjectileShoot, at[0], at[1], at[2], whose ? ents_.resolve(whose) : kNone);
            return;
        }
        ents_.flags[row] |= flag::kNeedsSync;  // "needsSync = true"
        m = motion_of(row);
        if (arrow_meets_.empty() || deflected || LIKELY(ents_.arrow_pierce(row) <= 0)) break;
    }
    shot_fired(slot);
    const phys::Fate fate = phys::arrow_end(w, m, movers_[slot].body, shots_[slot].arrow);
    store_motion(row, m, movers_[slot].body);
    if (UNLIKELY(fate == phys::Fate::kGone)) return remove_shot(slot);
    shot_took_fire(slot, began);
    sync_arrow_grid(slot);
    if (UNLIKELY(!in_portal_.empty())) by_portal(slot, false);  // (its base tick's: one in the ground has none)
}

// An arrow that is in the ground is in arrow_grid_, by where it is; one that is not, is not. (...nor a trident, but for one
// that comes back, whom its owner takes out of the air: AbstractArrow.playerTouch, "isInGround() || isNoPhysics()" -, and but
// for the tick after a piston has pushed one loose, which may push it again: Game::collect_entities.)
void Game::sync_arrow_grid(u32 slot) {
    Shot& s = shots_[slot];
    const u32 row = ents_.by_slot(slot);
    const i32 gx = item_cell_of(ents_.x[row]), gz = item_cell_of(ents_.z[row]);
    const bool there = s.arrow.in_ground || UNLIKELY(movers_[slot].body.no_physics || s.loose_until >= time_);
    if (s.in_grid && (!there || gx != s.gx || gz != s.gz)) {
        const u32 filler = arrow_grid_.remove(s.gx, s.gz, s.cell);
        if (filler != ~0u) shots_[filler].cell = s.cell;
        s.in_grid = false;
    }
    if (!s.in_grid && there && arrow_kind(s.kind)) {
        s.gx = gx, s.gz = gz;
        s.cell = arrow_grid_.add(gx, gz, slot);
        s.in_grid = true;
    }
}

// Arrow.tick, of one with a potion that has been in the ground for six hundred ticks: its puff (entity event 0),
// and it is an arrow like any other - "setPickupItemStack(new ItemStack(Items.ARROW))".
void Game::tipped_arrow_fades(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    entity_event(row, 0);
    ents_.item[row] = ItemStack(gen::item::kArrow, 1);
    ents_.set_arrow_color(row, shot::kNoColor);
}

// Player.aiStep -> AbstractArrow.playerTouch: an arrow in the ground that has done shaking, and that the box of
// a player - grown by a block sideways and half a block up and down - touches, is picked up if it may be
// (tryPickup: one that was shot with arrows to spare by anybody, the others by who has everything) - seen by
// whoever sees it (LivingEntity.take), and gone. A trident is there for who threw it alone (ThrownTrident.playerTouch:
// "ownedBy(player) || getOwner() == null" - "getOwner()" finds a player in whichever dimension it is; for anybody where that one
// is in none, or is a mob that is not in this one: of those no game knows another's), and on its way back to that one it is
// taken whatever it was thrown with (tryPickup: "super.tryPickup(player) || isNoPhysics() && ownedBy(player) &&
// player.getInventory().add(getPickupItem())").
void Game::pick_up_arrows(u32 pi) {
    if (UNLIKELY(players_[pi].spectator())) return;
    const world::Aabb area = touch_area(pi);
    shot_scratch_.clear();
    arrow_grid_.for_each(item_cell_of(area.min[0] - 0.25), item_cell_of(area.min[2] - 0.25), item_cell_of(area.max[0] + 0.25),
                         item_cell_of(area.max[2] + 0.25), [&](u32 slot) {
                             if (world::intersects(area, box_of(ents_.by_slot(slot)))) shot_scratch_.push_back(slot);
                         });
    if (LIKELY(shot_scratch_.empty())) return;
    Player& p = players_[pi];
    bool took = false;
    for (usize i = 0; i < shot_scratch_.size(); ++i) {  // (by index, and by slot: one that is gone moves rows)
        const u32 slot = shot_scratch_[i];
        const Shot& s = shots_[slot];
        const bool comes_back = UNLIKELY(movers_[slot].body.no_physics);
        if (!(s.arrow.in_ground || comes_back) || s.arrow.shake > 0) continue;
        const u32 row = ents_.by_slot(slot);
        const bool own = s.has_owner && s.owner_uuid == p.uuid;
        if (UNLIKELY(s.kind == kShotTrident) && !own &&
            (shot_owner(slot) != kNone || (s.has_owner && others_.who(s.owner_uuid) != nullptr)))
            continue;
        if (!(s.pickup == kPickupCreativeOnly && p.instabuild())) {
            if (s.pickup != kPickupAllowed && !(comes_back && own)) continue;
            ItemStack stack = ents_.item[row];  // "player.getInventory().add(getPickupItem())": a copy
            if (!p.menu.inv.add(-1, stack, p.instabuild())) continue;
        }
        scratch_.clear();
        write_packet(scratch_, s_.compression_threshold, cb::TakeItemEntity{ents_.net_id(row), ents_.net_id(pi), 1});
        tracker_.broadcast(row, {scratch_.data, scratch_.len}, out_.data());
        remove_shot(slot);
        took = true;
    }
    // ServerPlayer.take: ...and the menu is synchronised at once.
    if (took) {
        tell_menu(pi);
        dirty_[pi] |= kEquipDirty;
    }
}

// ---------------------------------------------------------------------------- what it hit

// Projectile.deflect(REVERSE, by, this.owner, false, power): back the way it came, at half of `power` its speed
// and turned about - and whose it was, whether or not that one is here now. onDeflection(false), of a fireball: it
// speeds up by half as much from now on ("accelerationPower *= 0.5"). The turn is kept for who is in the middle of its tick:
// how it was turned as that began is turned with it ("projectile.yRotO += rotation").
void Game::deflect_shot(u32 slot, double power) { deflect_shot(slot, {power, power, power}); }

void Game::deflect_shot(u32 slot, const double (&power)[3]) {
    const u32 row = ents_.by_slot(slot);
    phys::Motion m = motion_of(row);
    float rot[2] = {ents_.yaw[row], ents_.pitch[row]};
    deflect_turn_ = phys::deflect_reverse(m, rot, power, random_float());
    ents_.vx[row] = m.vel[0], ents_.vy[row] = m.vel[1], ents_.vz[row] = m.vel[2];
    ents_.yaw[row] = rot[0];
    ents_.flags[row] |= flag::kNeedsSync;
    if (UNLIKELY(hurting_kind(shots_[slot].kind))) ents_.make_cold(row).power *= 0.5;
}

// Projectile.hitTargetOrDeflectSelf, of an entity: what deflects (Entity.deflection: #deflects_projectiles - a
// breeze, heard as it does: Breeze.PROJECTILE_DEFLECTION - but no wind charge: Breeze.deflection, NONE of a WIND_CHARGE and a
// BREEZE_WIND_CHARGE) sends it back once, and is not hit. True: it was that.
bool Game::shot_deflected(u32 slot, u32 target) {
    if (LIKELY(!gen::tag::has(gen::tag::entity_type::kDeflectsProjectiles, ents_.type[target]))) return false;
    Shot& s = shots_[slot];
    const bool breeze = ents_.type[target] == entity_type::kBreeze;
    if (breeze && wind_charge_kind(s.kind)) return false;
    const entity::Handle by = ents_.handle(target);
    if (s.deflected_by == by) return true;
    if (breeze)  // (anybody else's is ProjectileDeflection.REVERSE, which nobody hears)
        entity_sound(ents_.slot[target], gen::sound::kEntityBreezeDeflect, gp::kEntity[entity_type::kBreeze].sound_source, 1.0f,
                     1.0f);
    deflect_shot(slot, 1.0);
    shots_[slot].deflected_by = by;
    return true;
}

// Projectile.hitTargetOrDeflectSelf + onHit, of an entity: onHitEntity, as its class has it. True: it was deflected.
bool Game::shot_hit_entity(u32 slot, entity::Handle target, const double at[3]) {
    const u32 row = ents_.resolve(target);
    if (row == kNone) return false;
    if (shot_deflected(slot, row)) return true;
    shot_redirects(slot, row);  // Projectile.onHit, first: what is thrown back by what flies into it (wind_charges.cpp)
    const u8 kind = shots_[slot].kind;
    if (kind == kShotSmallFireball) return fireball_hit_entity(slot, row, at), false;  // (server/mobs/mob_blaze.cpp)
    const EventSource itself = shot_source(slot);
    if (kind == kShotHook) {  // (server/entities/fishing.cpp)
        hook_hits_entity(slot, row);
        shot_landed(slot, itself, at[0], at[1], at[2]);
        return false;
    }
    if (UNLIKELY(kind == kShotTrident) || wind_charge_kind(kind)) {  // (a trident is an arrow too)
        bool turned = false;
        if (kind == kShotTrident)
            turned = trident_hit_entity(slot, target, at);  // (server/entities/tridents.cpp)
        else
            wind_charge_hit(slot, target, at, nullptr);  // (server/entities/wind_charges.cpp)
        shot_landed(slot, itself, at[0], at[1], at[2]);
        return turned;
    }
    if (kind == kShotLargeFireball) return large_fireball_hit(slot, target, at, nullptr), false;  // (wind_charges.cpp, too)
    if (kind == kShotWitherSkull) return wither_skull_hit(slot, target, at, nullptr), false;      // (mobs/wither_skulls.cpp)
    if (kind == kShotSpit) {
        spit_hit_entity(slot, row);  // (server/mobs/mob_llama.cpp)
        shot_landed(slot, itself, at[0], at[1], at[2]);
        return false;
    }
    if (arrow_kind(kind) || kind == kShotRocket) {
        if (kind == kShotRocket)
            explode_rocket(slot);  // (server/entities/fireworks.cpp)
        else
            arrow_hit_entity(slot, target);
        shot_landed(slot, itself, at[0], at[1], at[2]);
        return false;
    }
    // (Of these none has an onHitEntity: what is hit is not hurt by the bottle. Their onHit begins with
    // "super.onHit(hitResult)".)
    if (kind == kShotDragonFireball || potion_kind(kind) || kind == kShotExperienceBottle) {
        shot_landed(slot, itself, at[0], at[1], at[2]);
        if (kind == kShotDragonFireball)
            dragon_fireball_hit(slot);  // (server/entities/clouds.cpp)
        else if (potion_kind(kind))
            potion_hit(slot, target, at, nullptr);  // (server/entities/potions.cpp)
        else
            experience_bottle_hit(slot, at, nullptr);
        return false;
    }
    // ThrownEgg / ThrownEnderpearl.onHitEntity: "entity.hurt(damageSources().thrown(this, getOwner()), 0)"; and
    // ThrowableBallProjectile's: "wasHurt = entity.hurtServer(serverLevel, source, (float) damage); if (wasHurt && damage > 0 &&
    // entity instanceof LivingEntity mob) EnchantmentHelper.doPostAttackEffectsWithItemSource(serverLevel, mob, source,
    // getWeaponItem())" - the stack it is shown as, which does nothing where nobody that lives has thrown it
    // ("attackerlessOnBreak" is null, as it is not of a trident) -, where getDamage is 3 of a snowball to a blaze, and of a ball
    // of ice "Mth.ceil(Math.clamp(pow * 1.3f, 0.0f, 2.1474836E9f))", by how fast it is.
    const u32 owner = shot_owner(slot);
    entity::DamageSource source;
    source.type = dmg::kThrown;
    source.direct = slot;
    source.cause = owner == kNone ? entity::kNoEntity : ents_.slot[owner];
    float damage = kind == kShotSnowball && ents_.type[row] == entity_type::kBlaze ? 3.0f : 0.0f;
    const u32 self = ents_.by_slot(slot);
    if (kind == kShotIceBall) damage = hit::ice_ball_damage(ents_.vx[self], ents_.vy[self], ents_.vz[self]);
    const u32 part = shots_[slot].met_part;
    const ItemStack thrown = damage > 0.0f ? ents_.item[self] : ItemStack();
    const bool hurt_it = hurt_part(row, part, source, damage);
    const u32 thrower =
        source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);  // (its row may be another by now)
    if (hurt_it && damage > 0.0f && part == kNone)
        post_attack_effects(target, source, thrower != kNone && living(thrower) ? &thrown : nullptr, Enchants::kShotItem);
    shot_landed(slot, itself, at[0], at[1], at[2]);
    if (is_shot(slot)) thrown_hit(slot, {at[0], at[1], at[2]});
    return false;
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
// endermite is left where it stood ("random.nextFloat() < 0.05f && level.isSpawningMonsters()" - the game rules
// spawn_mobs and spawn_monsters - "&& difficulty != PEACEFUL": the draw is made either way). An owner in another dimension comes
// here too, if it lives (isAllowedToTeleportOwner: "owner.canUsePortal(true)") - its game is asked for it (pull_owner).
void Game::pearl_hit(u32 slot) {
    const double to[3] = {shots_[slot].old_pos[0], shots_[slot].old_pos[1], shots_[slot].old_pos[2]};
    const u32 owner = shot_owner(slot);
    if (owner == kNone) return pull_owner(slot, to);
    if (UNLIKELY(owner >= players_.size())) return pearl_takes_other(owner, to);
    if (dead_or_dying(owner) || sleeping(owner)) return;             // isAllowedToTeleportOwner
    const bool cooldown = portal_cooldown(ents_.by_slot(slot)) > 0;  // "if (this.isOnPortalCooldown())"
    pearl_takes(owner, to, random_float() < 0.05f && spawning_monsters() && difficulty_ != Difficulty::kPeaceful, cooldown);
}

// ...the rest of it, for an owner that is in this level: `mite` - the endermite was drawn; `cooldown` - the pearl
// had come through a portal a moment ago, and its owner is not to be taken by the one it may land in.
void Game::pearl_takes(u32 owner, const double to[3], bool mite, bool cooldown) {
    const entity::Handle who = ents_.handle(owner);
    if (mite) {
        // "endermite.snapTo(owner.getX(), owner.getY(), owner.getZ(), owner.getYRot(), owner.getXRot())"
        const double x = ents_.x[owner], y = ents_.y[owner], z = ents_.z[owner];
        const float yaw = ents_.yaw[owner], pitch = ents_.pitch[owner];
        if (!ents_.full()) {
            const u32 made = ents_.by_slot(summon(entity_type::kEndermite, x, y, z, yaw));
            ents_.pitch[made] = pitch;
        }
    }
    u32 pi = ents_.resolve(who);
    if (cooldown) set_portal_cooldown(pi);  // "owner.setPortalCooldown()"
    // "player.teleport(new TeleportTransition(level, teleportPos, Vec3.ZERO, 0.0f, 0.0f, Relative.ROTATION, ...))":
    // there, still, and turned as it was.
    if (teleport(pi, to[0], to[1], to[2], kRelYRot | kRelXRot, ents_.yaw[pi], ents_.pitch[pi], false))
        return pearl_lands_with(pi, to);
    // "level.playSound(null, x, y, z, SoundEvents.PLAYER_TELEPORT, SoundSource.PLAYERS)"
    play_sound(gen::sound::kEntityPlayerTeleport, cb::Sound::kSourcePlayers, to[0], to[1], to[2], 1.0f, 1.0f);
}

// ...and for an owner that is no player - none throws one, but a tag may say so ("Owner"): it is there, still and turned
// as it is, with no fall behind it, and is not hurt ("owner.teleport(new TeleportTransition(level, teleportPos, Vec3.ZERO,
// owner.getYRot(), owner.getXRot(), ...))").
void Game::pearl_takes_other(u32 owner, const double to[3]) {
    if (!alive(owner)) return;  // isAllowedToTeleportOwner
    static constexpr double kStill[3] = {0, 0, 0};
    const u32 who = ents_.slot[owner];
    teleport(owner, to[0], to[1], to[2], 0, ents_.yaw[owner], ents_.pitch[owner], false, kStill);
    if (who < movers_.size()) movers_[who].body.fall_distance = 0;
    play_sound(gen::sound::kEntityPlayerTeleport, cb::Sound::kSourcePlayers, to[0], to[1], to[2], 1.0f, 1.0f);
}

// What the pearl does to its owner once that stands where it landed - here, or having come from another
// dimension for it (Game::arrive): "newOwner.resetFallDistance(); newOwner.resetCurrentImpulseContext();
// newOwner.hurtServer(player.level(), this.damageSources().enderPearl(), 5.0F)", and the sound of it.
void Game::pearl_lands_with(u32 pi, const double at[3]) {
    Tracks::reset_fall_distance(*this, pi);
    reset_impulse(pi);
    hurt(pi, entity::damage_of(dmg::kEnderPearl), 5.0f);
    play_sound(gen::sound::kEntityPlayerTeleport, cb::Sound::kSourcePlayers, at[0], at[1], at[2], 1.0f, 1.0f);
}

// A pearl landed and who threw it is not in this level. A player that is online in another dimension is asked
// for (Note::kPull): the game that has it sends it here, and what the pearl does to it is done when it stands.
// The endermite is drawn here, where the pearl is - before it is known whether the owner lives (vanilla draws
// only then: one number of this level's random more, where the owner is dead).
void Game::pull_owner(u32 slot, const double to[3]) {
    const Shot& s = shots_[slot];
    if (!s.has_owner || !others_.who(s.owner_uuid)) return;
    Note note;
    note.kind = Note::kPull;
    note.to = Note::kWhoHas;
    note.home = static_cast<u8>(dimension_);
    note.who_hi = s.owner_uuid.hi, note.who_lo = s.owner_uuid.lo;
    note.x = to[0], note.y = to[1], note.z = to[2];
    note.mite = random_float() < 0.05f && spawning_monsters() && difficulty_ != Difficulty::kPeaceful;
    note.cooldown = portal_cooldown(ents_.by_slot(slot)) > 0;
    send_note(note, {});
}

// Projectile.hitTargetOrDeflectSelf + onHit, of a block: one that is air by now is no hit at all - it flies on
// from there. Else onHitBlock (the block is told: BlockState.onProjectileHit), and what its class does.
// ...or of the world border (isWorldBorderHit): an arrow, a trident and a hook come back from it (shouldBounceOnWorldBorder:
// "deflect(ProjectileDeflection.REVERSE, null, owner, false, 0.2)"); to anything else it is a hit like another, of whatever
// block is where that was, air too.
void Game::shot_hit_block(u32 slot, const world::ClipHit& hit) {
    if (UNLIKELY(hit.border) && (arrow_kind(shots_[slot].kind) || shots_[slot].kind == kShotHook)) return deflect_shot(slot, 0.2);
    // (AbstractArrow.onHitBlock: "lastState = level().getBlockState(pos)" - before the block hears of it.)
    const BlockState state = world_.block(hit.x, hit.y, hit.z);
    if (world::is_air(state) && LIKELY(!hit.border)) return;
    if (shots_[slot].kind == kShotSmallFireball) return fireball_hit_block(slot, hit, state);  // (server/mobs/mob_blaze.cpp)
    if (shots_[slot].kind == kShotRocket) return rocket_hit_block(slot, hit, state);           // (server/entities/fireworks.cpp)
    if (wind_charge_kind(shots_[slot].kind)) {  // (server/entities/wind_charges.cpp)
        const EventSource itself = shot_source(slot);
        wind_charge_hit(slot, 0, hit.at, &hit);
        return shot_landed_in(slot, {hit.x, hit.y, hit.z}, &itself);
    }
    shot_hits_block(slot, hit, state);
    if (!is_shot(slot)) return;
    const u8 kind = shots_[slot].kind;
    if (UNLIKELY(kind == kShotTrident)) {  // AbstractArrow.onHitBlock: "hitBlockEnchantmentEffects(level, hitResult, weaponItem)"
        trident_hit_block(slot, hit);
        if (!is_shot(slot)) return;
    }
    if (arrow_kind(kind) && beside(gen::combat::kDoesHitBlock)) {
        shot_struck_block(slot, hit);
        if (!is_shot(slot)) return;
    }
    if (arrow_kind(kind)) {
        arrow_hit_block(slot, hit, state);
        return shot_landed_in(slot, {hit.x, hit.y, hit.z});
    }
    if (kind == kShotHook) {  // (server/entities/fishing.cpp)
        hook_hits_block(slot, hit);
        return shot_landed_in(slot, {hit.x, hit.y, hit.z});
    }
    if (kind == kShotLargeFireball) return large_fireball_hit(slot, 0, hit.at, &hit);  // (wind_charges.cpp)
    if (kind == kShotWitherSkull) return wither_skull_hit(slot, 0, hit.at, &hit);      // (server/mobs/wither_skulls.cpp)
    // (A potion's onHitBlock puts out what burns there before the event of it is posted: potion_hit does both.)
    if (potion_kind(kind)) return potion_hit(slot, 0, hit.at, &hit);
    shot_landed_in(slot, {hit.x, hit.y, hit.z});
    if (kind == kShotDragonFireball) return dragon_fireball_hit(slot);
    if (kind == kShotSpit) return remove_shot(slot);  // LlamaSpit.onHitBlock
    if (kind == kShotExperienceBottle) return experience_bottle_hit(slot, hit.at, &hit);
    thrown_hit(slot, hit.at);
}

// Projectile.mayInteract: a player's where that one may (Level.mayInteract: within the world border), and nobody's, always; of
// anybody else by the game rule mob_griefing.
bool Game::shot_may_interact(u32 slot, BlockPos pos) {
    const bool within = LIKELY(in_border(pos));
    if (LIKELY(mob_griefing_ && within)) return true;
    const u32 owner = shot_owner(slot);
    if (owner < players_.size()) return within;
    return owner == kNone || mob_griefing_;
}

// Projectile.mayBreak: what is in the type tag #impact_projectiles - an arrow, a trident, a snowball, an egg, a fireball, a wind
// charge, a rocket; no pearl, no bottle, and no shulker's bullet -, by the rule projectiles_can_break_blocks,
// and by ownerCanBreakBlock: anybody's what the CAN_BREAK of its stack names - an arrow's, which has it from there
// (AbstractArrow's applyComponentsFromItemStack), and no other's -; else nobody's where a player that is new would be no
// adventurer
// ("level.getServer().getDefaultGameType()": /defaultgamemode's), a player's who is none, and a mob's by the rule mob_griefing.
bool Game::shot_may_break(u32 slot, BlockPos pos) {
    if (!projectiles_can_break_blocks_) return false;
    const u8 kind = shots_[slot].kind;
    if (!gen::tag::has(gen::tag::entity_type::kImpactProjectiles, ents_.type[ents_.by_slot(slot)])) return false;
    if (arrow_kind(kind) && Tables::names_block(*this, ents_.item[ents_.by_slot(slot)], item::component::kCanBreak, pos))
        return true;
    const u32 owner = shot_owner(slot);
    if (owner == kNone) return default_mode_ != GameType::kAdventure;
    return owner < players_.size() ? players_[owner].mode != GameType::kAdventure : mob_griefing_;
}

// BlockState.onProjectileHit, of the classes that have one and are ported: a target gives a signal - the nearer
// its middle the hit, the stronger; what burns sets off TNT and lights candles and campfires; what breaks blocks breaks a
// chorus flower and a decorated pot; amethyst chimes.
void Game::shot_hits_block(u32 slot, const world::ClipHit& hit, BlockState state) {
    const BlockInfo& info = world::block_info_of(state);
    const BlockPos pos{hit.x, hit.y, hit.z};
    const Shot& s = shots_[slot];
    // Entity.isOnFire; WitherSkull's: "return false".
    const bool burns = movers_[slot].body.fire_ticks > 0 && s.kind != kShotWitherSkull;
    switch (info.kind) {
        case block_kind::kTarget: {
            // TargetBlock.updateRedstoneOutput -> getRedstoneStrength: by how far from the middle of the face that
            // was hit, along the two axes of that face - for twenty ticks of an arrow, eight of anything else; one
            // that is giving a signal already gives it on.
            const auto off = [&](u32 axis) { return std::fabs((hit.at[axis] - std::floor(hit.at[axis])) - 0.5); };
            const double far = hit.face < world::kNorth  ? std::max(off(0), off(2))
                               : hit.face < world::kWest ? std::max(off(0), off(1))
                                                         : std::max(off(1), off(2));
            const i32 strength = std::max(1, static_cast<i32>(std::ceil(15.0 * std::clamp((0.5 - far) / 0.5, 0.0, 1.0))));
            const u32 owner = shot_owner(slot);
            if (!has_scheduled_tick(pos, state)) {
                const i32 lasts = arrow_kind(s.kind) ? 20 : 8;
                set_block(pos, static_cast<BlockState>(info.first_state + static_cast<u32>(strength)));
                schedule_tick(pos, state, lasts);
            }
            // TargetBlock.onProjectileHit, behind it: "if (owner instanceof ServerPlayer)" - of one that gives a signal already,
            // too.
            if (owner < players_.size()) {
                award_stat(owner, stat::gen::kTargetHit);
                if (is_shot(slot)) Criteria::target_hit(*this, owner, ents_.by_slot(slot), hit.at, strength);
            }
            break;
        }
        case block_kind::kTnt: {
            // TntBlock.onProjectileHit -> prime(level, pos, owner, the arrow's stack): of an adventurer's only what that
            // names - "level.removeBlock(pos, false)".
            const u32 owner = shot_owner(slot);
            const bool adventurer = owner < players_.size() && players_[owner].mode == GameType::kAdventure;
            if (!burns || !shot_may_interact(slot, pos)) break;
            if (adventurer && !(arrow_kind(s.kind) &&
                                Tables::names_block(*this, ents_.item[ents_.by_slot(slot)], item::component::kCanBreak, pos)))
                break;
            if (prime_tnt(pos, 80, true, owner)) set_block(pos, world::kAir);
            break;
        }
        case block_kind::kCandle:
        case block_kind::kCandleCake:  // AbstractCandleBlock.onProjectileHit: "setLit(level, state, pos, true)"
            if (burns) light_candle(state, pos);
            break;
        case block_kind::kCampfire:
            // CampfireBlock.onProjectileHit: what burns lights one that is out and dry - where its shooter may interact
            // ("mayInteract"), which an adventurer may.
            if (burns && shot_may_interact(slot, pos) && campfire_can_light(state))
                set_block(pos, static_cast<BlockState>(state - gen::props::campfire::kLitStride));
            break;
        // ChorusFlowerBlock.onProjectileHit: "mayInteract && mayBreak" - "destroyBlock(pos, true)".
        case block_kind::kChorusFlower:
            if (shot_may_interact(slot, pos) && shot_may_break(slot, pos))
                break_block(pos, true, kUpdateLimit, ents_.by_slot(slot));
            break;
        case block_kind::kBuddingAmethyst:
        case block_kind::kAmethystCluster: amethyst_chimes(pos); break;
        case block_kind::kBigDripleaf:
            dripleaf_shot(state, pos);
            break;  // server/blocks/dripleaf.cpp
        // DecoratedPotBlock.onProjectileHit: "mayInteract && mayBreak".
        case block_kind::kDecoratedPot:
            if (shot_may_interact(slot, pos) && shot_may_break(slot, pos)) pot_shot(state, pos, ents_.by_slot(slot));
            break;  // server/blocks/decorated_pots.cpp
        // SpeleothemBlock.onProjectileHit: "mayInteract && mayBreak && projectile instanceof ThrownTrident &&
        // projectile.getDeltaMovement().length() > 0.6" - "level.destroyBlock(pos, true)".
        case block_kind::kSpeleothem: {
            const u32 row = ents_.by_slot(slot);
            const double x = ents_.vx[row], y = ents_.vy[row], z = ents_.vz[row];
            if (s.kind == kShotTrident && std::sqrt(x * x + y * y + z * z) > 0.6 && shot_may_interact(slot, pos) &&
                shot_may_break(slot, pos))
                break_block(pos, true);
            break;
        }
        // BellBlock.onProjectileHit: rung on the side that was hit, as by a hand (server/blocks/bells.cpp).
        case block_kind::kBell: {
            const u32 owner = shot_owner(slot);  // ("projectile.getOwner() instanceof Player player ? player : null")
            bell_shot(state, pos, hit.face, hit.at[1] - static_cast<double>(pos.y), owner < players_.size() ? owner : kNone);
            break;
        }
        default:
            if (state == gen::block::kAmethystBlock) amethyst_chimes(pos);
            break;
    }
}

// AmethystBlock.onProjectileHit: "playSound(null, pos, AMETHYST_BLOCK_CHIME, BLOCKS, 1.0f, 0.5f + random.nextFloat() * 1.2f)"
void Game::amethyst_chimes(BlockPos pos) {
    play_sound(gen::sound::kBlockAmethystBlockChime, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f,
               0.5f + random_float() * 1.2f);
}

// ThrowableBallProjectile.onHit, and what an egg and a pearl share with it: it breaks - seen by whoever sees it, entity event 3
// (a pearl's burst is its client's own), and heard of a ball of ice that is not silent (getHitSound), where it hit - and is gone.
void Game::thrown_hit(u32 slot, const double (&at)[3]) {
    const u8 kind = shots_[slot].kind;
    if (kind == kShotEgg) egg_hit(slot);
    if (kind == kShotPearl) pearl_hit(slot);
    // (A chick, an endermite, a hit: entities were made, and rows moved.)
    if (!is_shot(slot)) return;
    if (kind != kShotPearl) entity_event(ents_.by_slot(slot), kEventHit);
    if (kind == kShotIceBall && !silent(ents_.by_slot(slot)))
        play_sound(gen::sound::kEntityIceBallBreak, cb::Sound::kSourceNeutral, at[0], at[1], at[2], 0.5f,
                   0.4f / (random_float() * 0.4f + 0.8f));
    remove_shot(slot);
}

// AbstractArrow.onHitBlock: it stays in the block - a twentieth of a block back out of it, still, shaking for
// seven ticks - and is heard.
void Game::arrow_hit_block(u32 slot, const world::ClipHit&, BlockState state) {
    const u32 row = ents_.by_slot(slot);
    Shot& s = shots_[slot];
    phys::Motion m = motion_of(row);
    phys::arrow_stick(m, s.arrow, state);
    ents_.x[row] = m.pos[0], ents_.y[row] = m.pos[1], ents_.z[row] = m.pos[2];
    ents_.vx[row] = m.vel[0], ents_.vy[row] = m.vel[1], ents_.vz[row] = m.vel[2];
    // "playSound(getHitGroundSoundEvent(), 1.0f, 1.2f / (random.nextFloat() * 0.2f + 0.9f))"
    const entity::Cold* cold = ents_.cold(row);
    if (!(cold && (cold->bits & entity::cold::kSilent)))
        play_sound(s.sound == kNone ? u32{gen::sound::kEntityArrowHit} : s.sound, gp::kEntity[ents_.type[row]].sound_source,
                   m.pos[0], m.pos[1], m.pos[2], 1.0f, 1.2f / (random_float() * 0.2f + 0.9f));
    ents_.set_arrow_flag(row, shot::kInGround, true);
    ents_.set_arrow_flag(row, shot::kCritical, false);  // setCritArrow(false)
    // "setPierceLevel((byte) 0); setSoundEvent(SoundEvents.ARROW_HIT); resetPiercedEntities()"
    ents_.set_arrow_pierce(row, 0);
    s.sound = kNone;
    forget_pierced(s);
}

// AbstractArrow.onHitEntity: as hard as it is fast - "Mth.ceil(Math.clamp(speed * baseDamage, 0, Integer.MAX_VALUE))",
// and up to half of that and one more for a critical one - by who shot it, or by itself. What it hurt is hit,
// and the arrow is gone - unless it pierces: that one goes on, and is gone when it comes to one more than it may go through;
// what it did not hurt sends it back, a tenth as fast - but an enderman, whom it has not met at all.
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
    // "EnchantmentHelper.modifyDamage(level, weapon, entity, damageSource, arrowDamage)": power, of an arrow.
    double arrow_damage = s.base_damage;
    const item::Hit who{ents_.type[victim], owner == kNone ? ents_.type[row] : ents_.type[owner], ents_.type[row]};
    if (!s.weapon.empty())
        arrow_damage =
            static_cast<double>(Enchants::damage(*this, s.weapon, who, victim, source, static_cast<float>(arrow_damage)));
    const double hard = std::clamp(static_cast<double>(speed) * arrow_damage, 0.0, 2.147483647E9);
    i32 damage = java_int(std::ceil(hard));
    const bool pierces = UNLIKELY(ents_.arrow_pierce(row) > 0);
    if (pierces) {
        // "if (piercingIgnoreEntityIds.size() < getPierceLevel() + 1) piercingIgnoreEntityIds.add(entity.getId()); else
        // { discard(); return; }"
        if (s.pierced_count >= ents_.arrow_pierce(row) + 1) return remove_shot(slot);
        pierce(shots_[slot], target, s.met_part);
    }
    if (ents_.shot_flags[row] & shot::kCritical)  // "random.nextInt(damage / 2 + 2)" more
        damage =
            static_cast<i32>(std::min<i64>(static_cast<i64>(random_int(static_cast<u32>(damage / 2 + 2))) + damage, 2147483647));
    // "if (currentOwner instanceof LivingEntity livingOwner) livingOwner.setLastHurtMob(entity)": hurt or not. (A part of a
    // dragon is nobody that lives.)
    if (owner != kNone && living(owner)) hurt_somebody(owner, s.met_part == kNone ? victim : kNone);
    // What burns sets what it hits alight for five seconds - which is taken back if the hit does nothing.
    const u32 part = s.met_part;  // (what it does to a part of a dragon but hurt it, nobody sees: that is set alight)
    const u32 victim_type = ents_.type[victim];
    const bool victim_lives = part == kNone && living(victim);
    const i32 fire_before = fire_of(victim);
    const bool burning =
        !movers_[slot].body.fire_immune && movers_[slot].body.fire_ticks > 0 && LIKELY(part == kNone);  // Entity.isOnFire
    if (burning) ignite(victim, 5.0f);
    const bool silent = [&] {
        const entity::Cold* cold = ents_.cold(row);
        return cold && (cold->bits & entity::cold::kSilent);
    }();
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const u32 sound_source = gp::kEntity[ents_.type[row]].sound_source;
    const u32 sound = s.sound == kNone ? u32{gen::sound::kEntityArrowHit} : s.sound;
    if (hurt_part(victim, part, source, static_cast<float>(damage))) {
        // (The hit may have made entities: rows are asked for again. And "entity instanceof LivingEntity": a part is none, no
        // arrow sticks in it, and it takes no potion.)
        if (LIKELY(part == kNone)) arrow_hurt(slot, target, source);
        if (victim_lives) arrow_killed(slot, owner, target, victim_type);
        if (!silent) play_sound(sound, sound_source, x, y, z, 1.0f, 1.2f / (random_float() * 0.2f + 0.9f));
        if (!pierces && is_shot(slot)) remove_shot(slot);
        return;
    }
    row = ents_.by_slot(slot);
    victim = ents_.resolve(target);
    if (row == kNone || !is_shot(slot)) return;
    // "if (entity.projectileReceivesSideEffectsOnHit(false))": of all there are an enderman alone says no ("return wasHurt").
    // The arrow flies on through where it stood as fast as it was - and has set it alight, if it burns.
    if (victim != kNone && ents_.type[victim] == entity_type::kEnderman) return;
    // "entity.setRemainingFireTicks(remainingFireTicks); deflect(REVERSE, entity, owner, false, 0.2)"
    if (victim != kNone && burning) {
        const u32 vs = ents_.slot[victim];
        if (vs < movers_.size() && (movers_[vs].kind != gp::kMoverNone || victim < players_.size()))
            movers_[vs].body.fire_ticks = fire_before;
    }
    deflect_shot(slot, 0.2);
    // "if (getDeltaMovement().lengthSqr() < 1.0E-7)": what has no speed left falls as the item it is, where it may be taken.
    if (ents_.vx[row] * ents_.vx[row] + ents_.vy[row] * ents_.vy[row] + ents_.vz[row] * ents_.vz[row] < 1.0E-7) {
        ItemStack stack = shots_[slot].pickup == kPickupAllowed ? ents_.item[row] : ItemStack{};
        remove_shot(slot);
        if (!stack.empty())
            spawn_at_location(std::move(stack), x, y + static_cast<double>(0.1f), z);  // spawnAtLocation(stack, 0.1f)
    }
}

// AbstractArrow.onHitEntity, what follows a hit that hurt something alive: one more arrow sticks in it - none that goes through
// -, it is thrown the way the arrow flew if the weapon says so (doKnockback: punch - six tenths of a block a level, less what it
// resists), what the arrow carries is its (doPostHurtEffects: a potion's effects, a spectral arrow's glow), and a player whose
// arrow hit another player hears it (game event 6).
void Game::arrow_hurt(u32 slot, entity::Handle target, const DamageSource& source) {
    u32 victim = ents_.resolve(target), row = ents_.by_slot(slot);
    if (victim == kNone || row == kNone || !is_shot(slot) || !living(victim)) return;
    const Shot& s = shots_[slot];
    u32 owner = shot_owner(slot);
    if (LIKELY(ents_.arrow_pierce(row) <= 0)) {  // "if (!level().isClientSide() && getPierceLevel() <= 0)"
        entity::Vitals& v = vitals_of(victim);
        if (v.arrows < 255) ++v.arrows;  // "mob.setArrowCount(mob.getArrowCount() + 1)"
        ents_.set_arrow_count(victim, v.arrows);
        const u32 vs = ents_.slot[victim];
        // (What nothing ticks has its counters looked at beside the others' ticks: Game::hurt entered it.)
        wake(vs);
    }
    shot_knocks(slot, victim, owner, source);
    // "EnchantmentHelper.doPostAttackEffectsWithItemSource(serverLevel, mob, damageSource, getWeaponItem())": thorns, of whom it
    // hit. (Of the jar's nothing on a bow does anything here: it asks for a hit that is its dealer's own.)
    {
        const ItemStack weapon = s.weapon;
        const entity::Handle by = owner == kNone ? 0 : ents_.handle(owner);
        post_attack_effects(target, source, &weapon, Enchants::kShotWeapon);
        victim = ents_.resolve(target), row = ents_.by_slot(slot);
        if (victim == kNone || row == kNone || !is_shot(slot)) return;
        owner = by ? ents_.resolve(by) : kNone;
    }
    const Shot& now = shots_[slot];  // (what an enchantment has made may have moved them)
    // doPostHurtEffects. Arrow: "potionContents.forEachEffect(effect -> mob.addEffect(effect, effectSource), scale)";
    // SpectralArrow: "mob.addEffect(new MobEffectInstance(MobEffects.GLOWING, duration, 0), getEffectSource())".
    const u32 source_slot = owner == kNone ? slot : ents_.slot[owner];
    if (now.kind == kShotSpectral) {
        add_effect(victim,
                   {now.glow, static_cast<u8>(gen::effect::kGlowing), 0, entity::Effect::kVisible | entity::Effect::kShowIcon},
                   source_slot);
    } else if (ents_.fuse[row] != shot::kNoColor) {
        std::vector<item::EffectInstance> given;
        const ItemStack carried = ents_.item[row];  // (a copy: an effect may be the end of somebody, and rows move)
        item::potion_effects(carried, given);
        const float scale = item::potion_duration_scale(carried);
        for (const item::EffectInstance& i : given) {
            const u32 whom = ents_.resolve(target);
            if (whom == kNone) break;
            add_effect(whom, entity::Effect::of(i).scaled(scale), source_slot);
        }
    }
    // "if (mob instanceof Player && owner instanceof ServerPlayer && !isSilent() && mob != owner)"
    const u32 hit = ents_.resolve(target);
    const u32 np = static_cast<u32>(players_.size());
    if (hit != kNone && hit < np && owner != kNone && owner < np && hit != owner) {
        const u32 arrow = ents_.by_slot(slot);
        const entity::Cold* cold = arrow == kNone ? nullptr : ents_.cold(arrow);
        if (!(cold && (cold->bits & entity::cold::kSilent))) send(owner, cb::GameEvent{6, 0.0f});  // PLAY_ARROW_HIT_SOUND
    }
}

// ...and the last of it: "if (!entity.isAlive() && piercedAndKilledEntities != null) piercedAndKilledEntities.add(mob)", whoever
// shot it, then "if (currentOwner instanceof ServerPlayer player)" KILLED_BY_ARROW - of one that pierces with all it has killed
// so far, whatever came of this hit, of any other with the one it killed. `type`: what it hit was, which may be gone.
void Game::arrow_killed(u32 slot, u32 owner, entity::Handle target, u32 type) {
    if (!is_shot(slot)) return;
    const Shot& s = shots_[slot];
    const u32 victim = ents_.resolve(target);
    const bool killed = victim == kNone || !alive(victim);
    const bool pierces = UNLIKELY(s.pierced != kNone);
    if (killed && pierces) pierced_[s.pierced].killed = type;  // (this one: the last that was entered)
    if (!(killed || pierces) || owner >= players_.size() || !Criteria::heard(*this, owner, trigger::kKilledByArrow)) return;
    std::vector<Criteria::Victim> victims;  // (each with its row while it still lies there)
    if (pierces) {
        for (u32 i = s.pierced; i != kNone; i = pierced_[i].next)
            if (pierced_[i].killed != kNone) victims.push_back({pierced_[i].killed, ents_.resolve(pierced_[i].who)});
    } else {
        victims.push_back({type, victim});
    }
    const ItemStack weapon = s.weapon;
    Criteria::killed_by_arrow(*this, owner, victims, weapon.empty() ? nullptr : &weapon);
}

// AbstractArrow.doKnockback: whom the arrow - or the trident - hit is thrown the way that flew, as the weapon it was shot with
// says (punch).
void Game::shot_knocks(u32 slot, u32 victim, u32 owner, const DamageSource& source) {
    const Shot& s = shots_[slot];
    if (LIKELY(s.weapon.empty())) return;
    const u32 row = ents_.by_slot(slot);
    const item::Hit who{ents_.type[victim], owner == kNone ? ents_.type[row] : ents_.type[owner], ents_.type[row]};
    const double knockback = static_cast<double>(Enchants::knockback(*this, s.weapon, who, victim, source, 0.0f));
    if (!(knockback > 0.0)) return;
    const double resisted = std::max(0.0, 1.0 - ents_.attrs.value(ents_.slot[victim], entity::attr::kKnockbackResistance));
    // "getDeltaMovement().multiply(1.0, 0.0, 1.0).normalize().scale(knockback * 0.6 * resistance)"
    double v[3] = {ents_.vx[row] * 1.0, ents_.vy[row] * 0.0, ents_.vz[row] * 1.0};
    const double length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    const double scale = knockback * 0.6 * resisted;
    if (length < 9.999999747378752E-6) return;
    v[0] = v[0] / length * scale, v[2] = v[2] / length * scale;
    if (v[0] * v[0] + v[2] * v[2] > 0.0) push(victim, v[0], 0.1, v[2]);
}

// ---------------------------------------------------------------------------- what nothing moves

// Where what nothing moves is (still_grid_): a mannequin, a painting - what Game::summon and a chunk that comes
// back leave standing where they are. Kept so that what flies finds them (pickable_in).
void Game::enter_still_grid(u32 slot, double x, double z, float width) {
    if (slot >= movers_.size()) movers_.resize(std::max<usize>(ents_.slot_count(), slot + 1));
    Mover& mv = movers_[slot];
    // (What lives has been given a new one: keep_untickable. A painting has none of what a hit left to who had the slot.)
    if (!living(ents_.by_slot(slot)) && mv.kind == gp::kMoverNone) mv = {};  // (a crystal has just been given a new one)
    mv.gx = push_cell_of(x), mv.gz = push_cell_of(z);
    mv.cell = still_grid_.add(mv.gx, mv.gz, slot);
    mv.in_still_grid = true;
    const u32 type = ents_.type[ents_.by_slot(slot)];
    count_type(type, 1);
    still_half_width_ = std::max(still_half_width_, side_of(type, width));
    if (UNLIKELY(type == entity_type::kPufferfish))
        ents_.make_cold(ents_.by_slot(slot));  // (what has one is asked for its own size)
    if (UNLIKELY(entity_type::kInfo[type].solid)) enter_wall_grid(slot), wake_at_wall(ents_.by_slot(slot));  // (a boat)
}

void Game::leave_still_grid(u32 slot) {
    if (slot >= movers_.size() || !movers_[slot].in_still_grid) return;
    Mover& mv = movers_[slot];
    if (UNLIKELY(mv.wall != kNone)) leave_wall_grid(slot);
    const u32 filler = still_grid_.remove(mv.gx, mv.gz, mv.cell);
    if (filler != ~0u) movers_[filler].cell = mv.cell;
    mv.in_still_grid = false;
    if (const u32 row = ents_.by_slot(slot); row != kNone) left_grid(ents_.type[row], still_half_width_, true);
}

// ...put somewhere else (a teleport).
void Game::move_in_still_grid(u32 slot, double x, double z) {
    if (slot >= movers_.size() || !movers_[slot].in_still_grid) return;
    Mover& mv = movers_[slot];
    const i32 gx = push_cell_of(x), gz = push_cell_of(z);
    if (gx == mv.gx && gz == mv.gz) return;
    const bool wall = mv.wall != kNone;
    if (UNLIKELY(wall)) leave_wall_grid(slot);
    const u32 filler = still_grid_.remove(mv.gx, mv.gz, mv.cell);
    if (filler != ~0u) movers_[filler].cell = mv.cell;
    mv.gx = gx, mv.gz = gz;
    mv.cell = still_grid_.add(gx, gz, slot);
    if (UNLIKELY(wall)) enter_wall_grid(slot);
}

}  // namespace server
