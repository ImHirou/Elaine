// SPDX-License-Identifier: GPL-3.0-or-later
// What a bottle that was thrown does where it breaks. Ports of (26.3):
//   AbstractThrownPotion (onHit, onHitBlock, affectEntitiesAround, douseFire), ThrownSplashPotion.onHitAsPotion,
//   ThrownLingeringPotion.onHitAsPotion, ThrownExperienceBottle.onHit
//   Entity.extinguishFire, Axolotl.rehydrate, and who is on fire (Entity.isOnFire, and the three that answer it themselves)
//
// How one flies, and who is in its way, is every thrown thing's (server/entities/projectiles.cpp); the cloud a lingering one
// leaves is server/entities/clouds.cpp's. A potion reads its stack where it breaks: what the stack holds is what it does.
//
// What is NOT here: the smoke of a campfire that is put out (a client's, for its own player); a potion an effect
// lies under another in (a stack keeps none: item/components.cpp).
#include <algorithm>
#include <cmath>

#include "server/game.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace dmg = proto::gen::damage;
namespace entity_type = proto::gen::entity_type;
namespace fx = proto::gen::effect;
namespace props = proto::gen::props;

namespace {

// LevelEvent.PARTICLES_SPELL_POTION_SPLASH and PARTICLES_INSTANT_POTION_SPLASH, with the potion's colour; SOUND_SPLASH_POTION and
// SOUND_INSTANT_SPLASH_POTION (26.3 has the sound apart, which a silent one does not make).
constexpr u32 kEventSplash = 2002, kEventInstantSplash = 2007, kSoundSplash = 1053, kSoundInstantSplash = 1054;
constexpr double kSplashRange = 4.0, kSplashRange2 = 16.0;  // SPLASH_RANGE, SPLASH_RANGE_SQ
constexpr i32 kExperienceColour = -13083194;                // ThrownExperienceBottle.onHit: PotionContents.BASE_POTION_COLOR

// AABB.distanceToSqr(AABB)
double apart2(const world::Aabb& a, const world::Aabb& b) {
    double d[3];
    for (u32 i = 0; i < 3; ++i) d[i] = std::max(std::max(a.min[i] - b.max[i], b.min[i] - a.max[i]), 0.0);
    return d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
}

}  // namespace

// Entity.isOnFire: "!fireImmune() && remainingFireTicks > 0" - a blaze's: "isCharged()", a strider's and a magma cube's: no.
bool Game::on_fire(u32 row) const {
    const u32 type = ents_.type[row];
    if (UNLIKELY(type == entity_type::kBlaze)) return ents_.monster(row, entity::cold::kCharged);
    if (UNLIKELY(type == entity_type::kStrider || type == entity_type::kMagmaCube)) return false;
    return fire_of(row) > 0 && !gen::physics::kEntity[type].fire_immune && !heart_bound(row);
}

// Entity.extinguishFire: "if (isOnFire()) playEntityOnFireExtinguishedSound(); clearFire()" - what of its fire there was to
// burn is gone; what counts up to where a fire takes hold (a player's, below nought) stays.
void Game::extinguish(u32 row) {
    const u32 slot = ents_.slot[row];
    if (slot < movers_.size() && (movers_[slot].kind != gen::physics::kMoverNone || row < players_.size())) {
        phys::Body& body = movers_[slot].body;
        if (on_fire(row)) hiss(row, body);
        body.fire_ticks = std::min(0, body.fire_ticks);
        wake(slot);
        return;
    }
    if (!on_fire(row)) return;
    phys::Body none;  // (of what nothing moves: its fire is as its tag said it)
    hiss(row, none);
    entity::Cold& c = ents_.make_cold(row);
    c.fire = static_cast<i16>(std::min(0, static_cast<i32>(c.fire)));
}

// AbstractThrownPotion.douseFire: a fire is out - broken, and drops nothing -, a candle and a campfire that burn are put out.
void Game::douse_fire(u32 slot, BlockPos pos) {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    const world::BlockInfo& info = world::block_info_of(state);
    switch (info.kind) {
        case block_kind::kFire:  // BlockTags.FIRE
        case block_kind::kSoulFire: break_block(pos, false, kUpdateLimit, ents_.by_slot(slot)); break;
        case block_kind::kCandle:
        case block_kind::kCandleCake:
            candle_blown(state, pos);
            break;  // AbstractCandleBlock.isLit: extinguish(null, state, level, pos)
        case block_kind::kCampfire:
            if ((state - info.first_state) / props::campfire::kLitStride % 2 != 0) break;  // CampfireBlock.isLitCampfire
            level_event(kLevelEventExtinguishFire, pos, 0);
            game_event(events::kBlockChange, pos, shot_owner(slot));  // "CampfireBlock.douse(getOwner(), ..)"
            set_block(pos, static_cast<BlockState>(state + props::campfire::kLitStride));
            break;
        default: break;
    }
}

// AbstractThrownPotion.affectEntitiesAround, of a bottle of water - each by the tag of the potion that says so: whatever water
// hurts is hurt by a point, and whatever burns is put out, within four blocks of where it broke (from feet to where it is); an
// axolotl anywhere in the box has air for a minute and a half more.
void Game::potion_reaches(u32 slot, const item::PotionFacts& potion) {
    const bool hurts = potion.tags & fx::kPotionHurtsWaterSensitiveEntities;
    const bool puts_out = potion.tags & fx::kPotionExtinguishesEntities;
    const bool rehydrates = potion.tags & fx::kPotionRehydratesAxolotls;
    if (!hurts && !puts_out && !rehydrates) return;
    std::vector<entity::Handle> near;
    living_in(world::inflated(box_of(ents_.by_slot(slot)), kSplashRange, 2.0, kSplashRange), near);
    const auto sensitive = [&](u32 row) { return (dmg::kEntity[ents_.type[row]].flags & dmg::kWaterSensitive) != 0; };
    if (hurts || puts_out) {
        // "getEntitiesOfClass(LivingEntity.class, aabb, WATER_SENSITIVE_OR_ON_FIRE)": as they are before any of them is touched
        std::vector<entity::Handle> wanted;
        for (const entity::Handle h : near)
            if (const u32 row = ents_.resolve(h); sensitive(row) || on_fire(row)) wanted.push_back(h);
        for (const entity::Handle h : wanted) {
            u32 row = ents_.resolve(h);
            const u32 self = ents_.by_slot(slot);
            if (row == kNone || self == kNone || !is_shot(slot)) continue;
            const double dx = ents_.x[self] - ents_.x[row], dy = ents_.y[self] - ents_.y[row], dz = ents_.z[self] - ents_.z[row];
            if (!(dx * dx + dy * dy + dz * dz < kSplashRange2)) continue;
            if (hurts && sensitive(row)) {
                // damageSources().indirectMagic(this, getOwner())
                entity::DamageSource source = entity::damage_of(dmg::kIndirectMagic);
                source.direct = slot;
                if (const u32 owner = shot_owner(slot); owner != kNone) source.cause = ents_.slot[owner];
                hurt(row, source, 1.0f);
                if ((row = ents_.resolve(h)) == kNone) continue;
            }
            if (puts_out && on_fire(row) && !dead_or_dying(row)) extinguish(row);
        }
    }
    if (rehydrates)
        for (const entity::Handle h : near)
            if (const u32 row = ents_.resolve(h); row != kNone && ents_.type[row] == entity_type::kAxolotl)
                ents_.set_air(row, std::min(java_add(ents_.air(row), 1800), ents_.max_air(row)));  // Axolotl.rehydrate
}

// ThrownSplashPotion.onHitAsPotion: whoever is within four blocks of the bottle's box - from box to box, his grown by the margin
// it hit with - has what the potion gives, the less the farther off he is: an instant effect by that much, any other for so much
// of its time, and not at all where that is a second or less.
void Game::splash_effects(u32 slot, const ItemStack& stack, const double at[3]) {
    std::vector<item::EffectInstance> given;
    item::potion_effects(stack, given);
    const float duration_scale = item::potion_duration_scale(stack);
    const u32 row = ents_.by_slot(slot);
    // "getBoundingBox().move(hitResult.getLocation().subtract(position()))"
    const world::Aabb box = world::moved(box_of(row), at[0] - ents_.x[row], at[1] - ents_.y[row], at[2] - ents_.z[row]);
    // ProjectileUtil.computeMargin
    const double margin =
        static_cast<double>(std::max(0.0f, std::min(0.3f, static_cast<float>(static_cast<i32>(shots_[slot].ticks) - 2) / 20.0f)));
    std::vector<entity::Handle> near;
    living_in(world::inflated(box, kSplashRange, 2.0, kSplashRange), near);
    const u32 owner_row = shot_owner(slot);
    const u32 owner = owner_row == kNone ? kNone : ents_.slot[owner_row];
    for (const entity::Handle h : near) {
        u32 who = ents_.resolve(h);
        // isAffectedByPotions: "!isDeadOrDying()", and of an armor stand no
        if (who == kNone || dead_or_dying(who) || ents_.type[who] == entity_type::kArmorStand) continue;
        const double dist = apart2(box, world::inflated(box_of(who), margin, margin, margin));
        if (!(dist < kSplashRange2)) continue;
        if (UNLIKELY(!may_give())) return;
        const double scale = 1.0 - std::sqrt(dist) / kSplashRange;
        for (const item::EffectInstance& i : given) {
            if ((who = ents_.resolve(h)) == kNone) break;
            ++given_;
            if (fx::kInfo[i.effect].instantaneous) {
                apply_instant_effect(who, i.effect, i.amplifier, scale, slot, owner);
                continue;
            }
            // "mapDuration(d -> (int) (scale * (double) d * (double) durationScale + 0.5))" - an infinite one and one of no ticks
            // stay - and a new instance of it, whose icon is shown if it is.
            entity::Effect e = entity::Effect::of(i);
            if (!e.infinite() && e.duration != 0)
                e.duration = java_int(scale * static_cast<double>(e.duration) * static_cast<double>(duration_scale) + 0.5);
            e.flags = static_cast<u8>((e.flags & entity::Effect::kAmbient) |
                                      (e.visible() ? entity::Effect::kVisible | entity::Effect::kShowIcon : 0));
            if (e.ends_within(20)) continue;
            add_effect(who, e, owner == kNone ? slot : owner);  // getEffectSource
        }
    }
}

// Projectile.getOwner, of a player who is in another dimension by now ("level.getEntityInAnyDimension"): who that is, for what
// keeps an EntityReference of its own - it finds them when they are back. Nobody: whoever is nowhere, as one that has left the
// server is; and a mob elsewhere, of which this game knows nothing.
entity::Ref Game::owner_away(u32 slot) const {
    const Shot& s = shots_[slot];
    if (!s.has_owner || !others_.who(s.owner_uuid)) return {};
    return {s.owner_uuid, 0, true};
}

// ThrownLingeringPotion.onHitAsPotion: a cloud of what it holds, about whom it hit or else where it is - three blocks wide each
// way, gone in half a minute, and sooner by whom it reaches -, by the name of its stack and with its data
// (applyComponentsFromItemStack).
void Game::lingering_cloud(u32 slot, const ItemStack& stack, entity::Handle victim) {
    u32 at = ents_.resolve(victim);
    if (at == kNone) at = ents_.by_slot(slot);
    CloudSpec cloud;
    cloud.x = ents_.x[at], cloud.y = ents_.y[at], cloud.z = ents_.z[at];
    // "entityHitResult.getEntity()": of a dragon that is the part it broke on, not the dragon.
    if (const u32 part = shots_[slot].met_part; UNLIKELY(part != kNone) && at != ents_.by_slot(slot)) {
        const double (&there)[3] = dragon_of(at).body.part[part];
        cloud.x = there[0], cloud.y = there[1], cloud.z = there[2];
    }
    if (const u32 owner = shot_owner(slot); owner == kNone)
        cloud.away = owner_away(slot);
    else if (living(owner))
        cloud.owner = ents_.handle(owner);
    cloud.radius = 3.0f;
    cloud.radius_on_use = -0.5f;
    cloud.duration = 600;
    cloud.wait = 10;
    cloud.radius_per_tick = -cloud.radius / static_cast<float>(cloud.duration);
    cloud.potion = stack;
    cloud.duration_scale = item::potion_duration_scale(stack);
    if (const u32 made = spawn_cloud(cloud); made != kNone) name_after_stack(made, stack);
}

// AbstractThrownPotion.onHit, behind Projectile's (which tells the block that was hit): fire about that block is put out by water
// (onHitBlock), then who is about has his share, then the potion does as it is thrown; it is seen and heard to break, and is
// gone.
void Game::potion_hit(u32 slot, entity::Handle victim, const double at[3], const world::ClipHit* block) {
    const ItemStack stack = ents_.item[ents_.by_slot(slot)];  // (a copy: what it does may move the rows)
    const item::PotionFacts potion = item::potion_facts(stack);
    if (block && (potion.tags & fx::kPotionDousesFire)) {
        const BlockPos beside{block->x + world::kStepX[block->face], block->y + world::kStepY[block->face],
                              block->z + world::kStepZ[block->face]};
        douse_fire(slot, beside);
        douse_fire(slot, {block->x, block->y, block->z});  // "blockEffectPos.relative(hitDirection.getOpposite())"
        // Direction.Plane.HORIZONTAL: north, east, south, west
        for (const u32 to : {u32{world::kNorth}, u32{world::kEast}, u32{world::kSouth}, u32{world::kWest}})
            douse_fire(slot, {beside.x + world::kStepX[to], beside.y, beside.z + world::kStepZ[to]});
    }
    // (Projectile.onHit, of a block: behind onHitBlock. Of one that hit somebody it is posted already: shot_hit_entity.)
    if (block) shot_landed_in(slot, {block->x, block->y, block->z});
    potion_reaches(slot, potion);
    if (!is_shot(slot)) return;
    if (potion.has_effects) {
        if (shots_[slot].kind == kShotSplashPotion)
            splash_effects(slot, stack, at);
        else
            lingering_cloud(slot, stack, victim);
        if (!is_shot(slot)) return;
    }
    const u32 row = ents_.by_slot(slot);
    const BlockPos pos{floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])};
    level_event(potion.instant ? kEventInstantSplash : kEventSplash, pos, potion.colour);
    if (!silent(row)) level_event(potion.instant ? kSoundInstantSplash : kSoundSplash, pos, 0);
    remove_shot(slot);
}

// ThrownExperienceBottle.onHit: three points to eleven, by two draws - off the side of the block it hit, or back the way it came.
void Game::experience_bottle_hit(u32 slot, const double at[3], const world::ClipHit* block) {
    const u32 row = ents_.by_slot(slot);
    const BlockPos pos{floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])};
    level_event(kEventSplash, pos, kExperienceColour);
    if (!silent(row)) level_event(kSoundSplash, pos, 0);
    i32 points = 3 + static_cast<i32>(random_int(5));
    points += static_cast<i32>(random_int(5));
    const double way[3] = {block ? static_cast<double>(world::kStepX[block->face]) : ents_.vx[row] * -1.0,
                           block ? static_cast<double>(world::kStepY[block->face]) : ents_.vy[row] * -1.0,
                           block ? static_cast<double>(world::kStepZ[block->face]) : ents_.vz[row] * -1.0};
    award_experience(at[0], at[1], at[2], points, way);
    remove_shot(slot);
}

}  // namespace server
