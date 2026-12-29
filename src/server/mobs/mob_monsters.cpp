// SPDX-License-Identifier: GPL-3.0-or-later
// What a monster is beside its goals (docs/conventions/mob-ai.md, "A class's own code"): the light it stands
// in and the sun over it, a zombie's young and what one is made with, one that drowns into a drowned and a husk into a zombie, a
// creeper's fuse, a spider's wall, the goal of a skeleton's bow - and what a stray's, a bogged's and a parched's arrows carry, a
// skeleton that freezes into a stray, a bogged's mushrooms, a wither skeleton's sword and burning arrows.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Monster (aiStep: updateNoActionTime; getProjectile), Mob.aiStep (burnUndead, isSunBurnTick),
//   Zombie (setBaby, finalizeSpawn, handleAttributes, getBaseExperienceReward, tick, convertsToWhenDrowning, getConversionSound,
//   add / readAdditionalSaveData; a drowned and a zombie villager have files of their own beside it: mob_drowned.cpp,
//   mob_zombie_villager.cpp),
//   ZombifiedPiglin (populateDefaultEquipmentSlots, randomizeReinforcementsChance, add / readAdditionalSaveData; the rest
//   of it is server/mobs/mob_zombified_piglin.cpp),
//   Husk (finalizeSpawn, convertsToWhenDrowning, getConversionSound; its doHurtTarget is mob_attack's),
//   ConversionTracker (tick, startConversion, doConversion, add / readAdditionalSaveData),
//   Creeper (tick, explodeCreeper, causeFallDamage, mobInteract, ignite, add / readAdditionalSaveData),
//   Spider (tick: setClimbing; onClimbable is the physics': phys::Body::climbs),
//   AbstractSkeleton (reassessWeaponGoal, performRangedAttack, getArrow, populateDefaultEquipmentSlots,
//   finalizeSpawn), Skeleton (tick: its freezingTracker), Stray, Bogged and Parched (getArrow; Bogged's shear),
//   WitherSkeleton (populateDefaultEquipmentSlots, finalizeSpawn, getArrow; its doHurtTarget is mob_attack's),
//   ProjectileUtil.getMobArrow, AbstractArrow.setBaseDamageFromMob,
//   LivingEntity.startUsingItem / stopUsingItem / getTicksUsingItem of a mob
// Whom a monster is after and how it hits is Mob's, and is server/mobs/mobs.cpp; its goals are goals_target.cpp and
// goals_attack.cpp.
//
// What a monster shows - its raised arms, a zombie that is a baby, a creeper's swelling, a spider at a wall -
// is the entity's (entity::Cold::monster), set through entity::Store::set_monster; what its class counts - a
// creeper's fuse, how often a skeleton shoots - is behind its mind (goals.hpp: CreeperOwn, SkeletonOwn). How long it has drawn
// is any mob's that uses something in a hand (server/mobs/item_use.cpp).
//
// What is NOT here:
//   * who comes on whom (server/mobs/jockeys.cpp);
//   * the villager a zombie turns (server/mobs/mob_zombie_villager.cpp);
//   * the reinforcements a zombie calls when it is hurt (server/mobs/reinforcements.cpp), and the doors it breaks
//     (server/mobs/goals_doors.cpp);
//   * what a mob picks up (server/mobs/pickup.cpp; what it is made holding and wearing is server/mobs/equipment.cpp);
#include <algorithm>
#include <cmath>

#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"

#include "item/food.hpp"
#include "server/entities/combat.hpp"
#include "server/items/loot.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace ed = proto::gen::entity_data;
namespace gp = proto::gen::physics;
namespace it = proto::gen::item;
namespace cold = entity::cold;
namespace fx = proto::gen::effect;
namespace attr = entity::attr;

namespace {

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }

const mobs::Mob& mob_of(const ai::Mind& m) { return mobs::kMobs[mobs::kMobOf[m.type]]; }

constexpr std::string_view kBabySpeed = "minecraft:baby";  // Zombie.SPEED_MODIFIER_BABY_ID

}  // namespace

// A ConversionTracker, as the constructor of its class makes it.
struct Game::Conversion {
    mobs::Class cls;         // the class it is of: its state is behind the mind (ConversionOwn)
    i32 afflicted_for;       // totalAfflictionTime: the ticks it is afflicted for before it begins to convert
    i32 converts_for;        // totalConversionTime: ...and the ticks it converts for, shaking
    u32 into;                // convertsTo: the entity type it becomes
    u32 sound;               // conversionSound: a level event, where the new one stands
    u32 data;                // conversionId: the synchronized flag that it converts
    u16 shown;               // ...and what has it here (entity::cold)
    bool zombie_attributes;  // postConversionStep: Zombie's, "converted.handleAttributes(..., CONVERSION)"
    const char* afflicted_key;
    const char* conversion_key;
};

namespace {

// Zombie's drowningTracker: "new ConversionTracker(this, DATA_DROWNED_CONVERSION_ID, this::convertsToWhenDrowning,
// this::getConversionSound, () -> isEyeInFluid(FluidTags.WATER), "InWaterTime", 600, "DrownedConversionTime", 300, (converted,
// level) -> converted.handleAttributes(...))" - of a zombie convertsToWhenDrowning is EntityTypes.DROWNED and getConversionSound
// 1040, of a husk EntityTypes.ZOMBIE and 1041, of a frostbite EntityTypes.ZOMBIE and 1057. (Every other zombie has it too, and
// never ticks, writes or reads it - a drowned, a zombie villager, a zombified piglin: convertsInWater, "return false".)
constexpr Game::Conversion zombie_drowns(u32 into, u32 sound) {
    return {.cls = mobs::kClassZombie,
            .afflicted_for = 600,
            .converts_for = 300,
            .into = into,
            .sound = sound,
            .data = ed::zombie::kDrownedConversion,
            .shown = cold::kConverting,
            .zombie_attributes = true,
            .afflicted_key = "InWaterTime",
            .conversion_key = "DrownedConversionTime"};
}
constexpr Game::Conversion kZombieDrowns = zombie_drowns(entity_type::kDrowned, 1040);
constexpr Game::Conversion kHuskDrowns = zombie_drowns(entity_type::kZombie, 1041);
constexpr Game::Conversion kFrostbiteDrowns = zombie_drowns(entity_type::kZombie, 1057);
// Zombie's freezingTracker: "new ConversionTracker(this, DATA_FROSTBITE_CONVERSION_ID, this::convertsToWhenFreezing,
// this::getFreezingConversionSound, () -> isInPowderSnow && !isWearingFreezeImmuneWearables(), "FreezingTime", 140,
// "FrostbiteConversionTime", 300, (converted, level) -> converted.handleAttributes(...))" - of a zombie EntityTypes.FROSTBITE and
// 1056, of a husk EntityTypes.ZOMBIE and 1041, of a drowned EntityTypes.ZOMBIE and 1058. (convertsWhenFreezing, "return false": a
// frostbite, a zombie villager, a zombified piglin.)
constexpr Game::Conversion zombie_freezes(u32 into, u32 sound) {
    return {.cls = mobs::kClassZombie,
            .afflicted_for = 140,
            .converts_for = 300,
            .into = into,
            .sound = sound,
            .data = ed::zombie::kFrostbiteConversion,
            .shown = cold::kFreezing,
            .zombie_attributes = true,
            .afflicted_key = "FreezingTime",
            .conversion_key = "FrostbiteConversionTime"};
}
constexpr Game::Conversion kZombieFreezes = zombie_freezes(entity_type::kFrostbite, 1056);
constexpr Game::Conversion kHuskFreezes = zombie_freezes(entity_type::kZombie, 1041);
constexpr Game::Conversion kDrownedFreezes = zombie_freezes(entity_type::kZombie, 1058);
// Zombie.convertsInWater and convertsWhenFreezing, with what it becomes: null, "return false".
constexpr const Game::Conversion* drowns_into(u32 type) {
    return type == entity_type::kZombie      ? &kZombieDrowns
           : type == entity_type::kHusk      ? &kHuskDrowns
           : type == entity_type::kFrostbite ? &kFrostbiteDrowns
                                             : nullptr;
}
constexpr const Game::Conversion* freezes_into(u32 type) {
    return type == entity_type::kZombie    ? &kZombieFreezes
           : type == entity_type::kHusk    ? &kHuskFreezes
           : type == entity_type::kDrowned ? &kDrownedFreezes
                                           : nullptr;
}
// Skeleton's freezingTracker: "new ConversionTracker(this, DATA_STRAY_CONVERSION_ID, () -> EntityTypes.STRAY, () -> 1048,
// () -> isInPowderSnow && !isWearingFreezeImmuneWearables(), "FreezingTime", 140, "StrayConversionTime", 300, null)".
constexpr Game::Conversion kSkeletonFreezes{.cls = mobs::kClassSkeleton,
                                            .afflicted_for = 140,
                                            .converts_for = 300,
                                            .into = entity_type::kStray,
                                            .sound = 1048,
                                            .data = ed::skeleton::kStrayConversion,
                                            .shown = cold::kConverting,
                                            .zombie_attributes = false,
                                            .afflicted_key = "FreezingTime",
                                            .conversion_key = "StrayConversionTime"};

// What a tracker counts: which of its class's it is.
ConversionOwn& counts_of(ai::Mind& m, const Game::Conversion& how) {
    if (how.cls.number != mobs::kClassZombie.number) return own<ConversionOwn>(m, how.cls);
    ZombieOwn& z = own<ZombieOwn>(m, how.cls);
    return how.shown == cold::kFreezing ? z.freezes : z.drowns;
}
const ConversionOwn& counts_of(const ai::Mind& m, const Game::Conversion& how) {
    return counts_of(const_cast<ai::Mind&>(m), how);
}

}  // namespace

// ---------------------------------------------------------------------------- made, and read from a tag

// The constructors of a monster's classes (make_mind): a creeper's fuse of thirty ticks and blast of three
// blocks; a skeleton's weapon goal - "reassessWeaponGoal()", which finds nothing in its hands yet.
void Game::monster_made(ai::Mind& m) {
    if (is_a(m, mobs::kClassCreeper)) {
        CreeperOwn& c = own<CreeperOwn>(m, mobs::kClassCreeper);
        c.max_swell = 30, c.radius = 3;
    }
    if (is_a(m, mobs::kClassAbstractSkeleton)) reassess_weapon(ents_.by_slot(m.slot));
}

// What a monster's class reads of its tag, once the entity is what the tag says (apply_entity_tag): a zombie
// that is a baby is one in its speed too, and its tracker is where its tag says; a creeper's fuse; a skeleton
// looks at what it holds; an endermite is as old as its tag says.
void Game::monster_loaded(u32 row, const MonsterTag& tag) {
    const u32 slot = ents_.slot[row];
    ai::Mind* m = mind_of(slot);
    if (!m) return;
    if (is_a(*m, mobs::kClassZombie)) {
        baby_zombie_loaded(row, (tag.monster & cold::kBabyZombie) != 0);
        set_can_break_doors(row, (tag.monster & cold::kBreaksDoors) != 0);
        // "if (convertsInWater()) drowningTracker.readAdditionalSaveData(input); if (convertsWhenFreezing()) freezingTracker...".
        if (const Conversion* how = drowns_into(m->type))
            conversion_loaded(row, *m, *how, tag.affliction_time, tag.conversion_time);
        if (const Conversion* how = freezes_into(m->type))
            conversion_loaded(row, *m, *how, tag.freezing_time, tag.frostbite_time);
        if (is_a(*m, mobs::kClassZombifiedPiglin)) anger_loaded(row, *m, tag);  // ZombifiedPiglin's, behind Zombie's
    } else if (is_a(*m, mobs::kClassCreeper)) {
        CreeperOwn& c = own<CreeperOwn>(*m, mobs::kClassCreeper);
        c.max_swell = tag.creeper_fuse, c.radius = tag.creeper_radius;
        if (tag.monster & cold::kPowered) ents_.dirty[row] |= 1u << ed::creeper::kIsPowered;
        if (tag.monster & cold::kIgnited) ents_.dirty[row] |= 1u << ed::creeper::kIsIgnited;
    } else if (is_a(*m, mobs::kClassSkeleton)) {
        conversion_loaded(row, *m, kSkeletonFreezes, tag.affliction_time, tag.conversion_time);
    } else if (is_a(*m, mobs::kClassBogged)) {
        if (tag.monster & cold::kSheared) ents_.dirty[row] |= 1u << ed::bogged::kSheared;
    } else if (is_a(*m, mobs::kClassEnderman)) {
        enderman_loaded(row, *m, tag);
    } else if (is_a(*m, mobs::kClassZoglin)) {  // Zoglin.readAdditionalSaveData: "setBaby(getBooleanOr("IsBaby", false))"
        if (tag.monster & cold::kBabyZombie) {
            ents_.make_cold(row).monster &= static_cast<u16>(~cold::kBabyZombie);  // (set anew: its damage goes with it)
            set_baby_zoglin(row, true);
        } else if (tag.was_baby) {
            ents_.make_cold(row).monster |= cold::kBabyZombie;
            set_baby_zoglin(row, false);
        }
    } else if (is_a(*m, mobs::kClassEndermite)) {
        own<EndermiteOwn>(*m, mobs::kClassEndermite).life = tag.lifetime;
    }
    if (is_a(*m, mobs::kClassAbstractSkeleton)) reassess_weapon(row);
}

// Zombie, ZombifiedPiglin, Creeper, Skeleton, Bogged, Zoglin, Enderman and Endermite.addAdditionalSaveData. `all`: every key, as
// a vanilla server writes them (what `/data get` shows); else only what is not what the type is made as (a chunk's bytes - where
// a tracker is always written: what it reads back without one is not what it was).
void Game::write_monster_tag(u32 row, nbt::Writer& w, bool all) const {
    const u32 slot = ents_.slot[row];
    const ai::Mind* m = mind_of(slot);
    if (!m || !is_a(*m, mobs::kClassMonster)) return;
    const entity::Cold* c = ents_.cold(row);
    const u16 bits = c ? c->monster : 0;
    if (is_a(*m, mobs::kClassZombie)) {
        if (all || (bits & cold::kBabyZombie)) w.put_byte("IsBaby", (bits & cold::kBabyZombie) != 0);
        if (all || (bits & cold::kBreaksDoors)) w.put_byte("CanBreakDoors", (bits & cold::kBreaksDoors) != 0);
        // "if (convertsInWater()) drowningTracker.addAdditionalSaveData(output); if (convertsWhenFreezing()) freezingTracker...".
        if (const Conversion* how = drowns_into(m->type)) write_conversion(row, *m, *how, movers_[slot].body.eyes_in_water, w);
        if (const Conversion* how = freezes_into(m->type)) write_conversion(row, *m, *how, takes_frost(row), w);
        // ZombifiedPiglin.addAdditionalSaveData, behind Zombie's: "addPersistentAngerSaveData(output)".
        if (is_a(*m, mobs::kClassZombifiedPiglin)) write_anger_tag(*m, w, all);
    } else if (is_a(*m, mobs::kClassCreeper)) {
        const CreeperOwn& o = own<CreeperOwn>(*m, mobs::kClassCreeper);
        if (all || (bits & cold::kPowered)) w.put_byte("powered", (bits & cold::kPowered) != 0);
        if (all || o.max_swell != 30) w.put_short("Fuse", o.max_swell);
        if (all || o.radius != 3) w.put_byte("ExplosionRadius", o.radius);
        if (all || (bits & cold::kIgnited)) w.put_byte("ignited", (bits & cold::kIgnited) != 0);
    } else if (is_a(*m, mobs::kClassSkeleton)) {
        write_conversion(row, *m, kSkeletonFreezes, takes_frost(row), w);
    } else if (is_a(*m, mobs::kClassBogged)) {  // Bogged.addAdditionalSaveData: "sheared"
        if (all || (bits & cold::kSheared)) w.put_byte("sheared", (bits & cold::kSheared) != 0);
    } else if (is_a(*m, mobs::kClassZoglin)) {  // Zoglin.addAdditionalSaveData: "IsBaby"
        if (all || (bits & cold::kBabyZombie)) w.put_byte("IsBaby", (bits & cold::kBabyZombie) != 0);
    } else if (is_a(*m, mobs::kClassEnderman)) {
        write_enderman_tag(row, *m, w, all);
    } else if (is_a(*m, mobs::kClassEndermite)) {  // Endermite.addAdditionalSaveData: "Lifetime"
        const i32 life = own<EndermiteOwn>(*m, mobs::kClassEndermite).life;
        if (all || life != 0) w.put_int("Lifetime", life);
    }
}

// ---------------------------------------------------------------------------- the light, and the sun

// What a monster's classes do before the rest of its tick. Creeper.tick: its fuse, and the end of it - false: it
// is gone. Monster.aiStep: "updateNoActionTime()" - in the light it counts itself idle three times as fast,
// and does not stroll. Endermite.tick, Silverfish.tick: its body, the way it is turned (mob_mites.cpp).
// (Sniffer.tick - no monster's - has its own there too: mob_sniffer.cpp.)
bool Game::mob_before(u32 slot, u32& row, ai::Mind& m) {
    if (const auto fn = hooks_of(m.type).before; UNLIKELY(fn != nullptr)) {
        if (!fn(*this, slot, row, m) || (row = ents_.by_slot(slot)) == kNone) return false;
        if (!is_a(m, mobs::kClassMonster)) return true;
    }
    if (is_a(m, mobs::kClassSniffer)) return sniffer_before(slot, row);
    if (is_a(m, mobs::kClassStrider)) return strider_before(slot, row, m), true;  // (an Animal: nothing of a Monster's)
    if (is_a(m, mobs::kClassCreeper) && !creeper_tick(slot, row, m)) return false;
    if (UNLIKELY(is_a(m, mobs::kClassCreaking))) creaking_before(row);  // Creaking.tick: whether its heart stands
    // Skeleton.tick: "freezingTracker.tick(); super.tick()" - in powder snow, as its last tick left it.
    if (is_a(m, mobs::kClassSkeleton) && !conversion_tick(slot, row, m, kSkeletonFreezes, takes_frost(row))) return false;
    // Enderman.aiStep, before the rest of it: "jumping = false; updatePersistentAnger(level, true)".
    if (UNLIKELY(is_a(m, mobs::kClassEnderman))) {
        m.steer.jumping = false;
        update_persistent_anger(row, m, true);
    }
    if ((row = ents_.by_slot(slot)) == kNone) return false;
    if (UNLIKELY(is_a(m, mobs::kClassRaider))) {
        raider_before(row, m);  // Raider.aiStep, ahead of Monster's: a raid that is about it (server/mobs/raids.cpp)
        m.no_action_time += 2;  // Raider.updateNoActionTime, in the place of Monster's: dark or not
    } else if (brightness_of(row) > 0.5f) {
        m.no_action_time += 2;
    }
    if (is_a(m, mobs::kClassEndermite | mobs::kClassSilverfish)) mite_tick(row, m);  // its body, before the rest of it
    return true;
}

// ...and behind it. Mob.aiStep: "if (is(EntityTypeTags.BURN_IN_DAYLIGHT)) burnUndead()", then what lies by a mob that may
// pick it up (`picks`: cold::kPickUpLoot - of any mob, pickup.cpp); Spider.tick:
// "setClimbing(horizontalCollision)", as this tick's move left that; Zombie.tick: "if (convertsInWater()) drowningTracker.tick();
// if (convertsWhenFreezing()) freezingTracker.tick()", its eyes in water and its body in snow as this tick last found them;
// Endermite.aiStep: its life (mob_mites.cpp); a silverfish that went into a stone is discarded;
// SnowGolem.aiStep - which is no monster's, and has its water and its own behind Mob's all the same -, and IronGolem's.
// True: its next tick reads something this one did not - it is not at rest. (A husk that became a zombie is gone, and a zombie
// that became a drowned or a frostbite: whoever called asks for its slot again.)
bool Game::mob_after(u32 slot, u32 row, ai::Mind& m, bool picks) {
    const mobs::Mob& type = mob_of(m);
    // (The tail of LivingEntity.aiStep, before Mob's own: water and rain hurt what is sensitive to them - and what is
    // hurt is not at rest.)
    if (UNLIKELY(type.water_sensitive)) {
        water_hurts(row);
        if ((row = ents_.by_slot(slot)) == kNone) return false;
    }
    if (base::among(mobs::kBurnInDaylight, ents_.type[row])) burn_undead(row);
    // (A silverfish that went into a stone is discarded, and picks up nothing more.)
    if (UNLIKELY(type.classes & mobs::kClassSilverfish) && own<SilverfishOwn>(m, mobs::kClassSilverfish).merged &&
        ents_.by_slot(slot) != kNone)
        remove_entity(slot);
    const bool took = UNLIKELY(picks) && ents_.by_slot(slot) != kNone && pick_up_loot(slot);
    if ((type.classes & mobs::kClassSpider) && (row = ents_.by_slot(slot)) != kNone)
        return spider_climbs(row, (ents_.flags[row] & entity::flag::kHorizontalCollision) != 0) || took;
    if ((type.classes & mobs::kClassZombie) && (row = ents_.by_slot(slot)) != kNone) {
        if (const Conversion* how = drowns_into(m.type);
            how && !conversion_tick(slot, row, m, *how, movers_[slot].body.eyes_in_water))
            return false;
        if (const Conversion* how = freezes_into(m.type); how && !conversion_tick(slot, row, m, *how, takes_frost(row)))
            return false;
    }
    // Endermite.aiStep, behind Monster's: its life - it may be over, and the endermite gone.
    if ((type.classes & mobs::kClassEndermite) && (row = ents_.by_slot(slot)) != kNone) endermite_ages(slot, row, m);
    // SnowGolem.aiStep, behind Mob's: it melts, and leaves snow (mob_snow_golem.cpp).
    if (UNLIKELY(type.classes & mobs::kClassSnowGolem) && (row = ents_.by_slot(slot)) != kNone) snow_golem_step(slot, row);
    // IronGolem.aiStep, behind Mob's: "updatePersistentAnger(level, true)" (its two counters are nobody's here).
    if (UNLIKELY(type.classes & mobs::kClassIronGolem) && (row = ents_.by_slot(slot)) != kNone)
        update_persistent_anger(row, m, true);
    // AbstractHorse.aiStep, behind Animal's: it mends, it grazes, it comes down again (mob_horse.cpp).
    if (UNLIKELY(type.classes & mobs::kClassAbstractHorse) && (row = ents_.by_slot(slot)) != kNone) horse_step(row, m);
    // Strider.tick, behind all of super's: lava bears it (mob_strider.cpp).
    if (UNLIKELY(type.classes & mobs::kClassStrider) && (row = ents_.by_slot(slot)) != kNone)
        return strider_after(slot, row) || took;
    if (const auto fn = hooks_of(m.type).after; UNLIKELY(fn != nullptr) && (row = ents_.by_slot(slot)) != kNone)
        return fn(*this, slot, row, m) || took;
    return took;
}

// Mob.burnUndead: under the sun (isSunBurnTick: while monsters burn, in light over a half, by a draw that the
// light makes likelier, dry, with the sky over its eyes) it is set alight for eight seconds - unless something
// is on its head, which wears for it one time in two.
void Game::burn_undead(u32 row) {
    // (The place is worked out where a pack has it asked for: this is every undead's, in every tick.)
    if (dead_or_dying(row) || !monsters_burn(LIKELY(places_ == nullptr) ? BlockPos{} : block_position(ents_, row))) return;
    const float br = brightness_of(row);
    if (!(br > 0.5f)) return;
    const u32 slot = ents_.slot[row];
    const phys::Body& body = movers_[slot].body;
    const PoseSize size = size_of(row);
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    // "isInWaterOrRain() || isInPowderSnow || wasInPowderSnow" - Entity.isInRain: where its feet are, or its head.
    bool sheltered = body.in_water || body.in_powder_snow || body.was_in_powder_snow;
    if (!sheltered && UNLIKELY(raining())) {
        const BlockPos feet{floor_i(x), floor_i(y), floor_i(z)};
        sheltered = raining_at(feet) || raining_at({feet.x, floor_i(y + static_cast<double>(size.height)), feet.z});
    }
    if (!(random_float() * 30.0f < (br - 0.4f) * 2.0f)) return;
    if (sheltered) return;
    if (!sees_sky({floor_i(x), floor_i(y + static_cast<double>(size.eyes)), floor_i(z)})) return;
    // sunProtectionSlot: its head - of ZombieHorse and ZombieNautilus, which have none of their own to cover, what lies on them.
    const u32 type = ents_.type[row];
    const bool rideable = type == entity_type::kZombieHorse || type == entity_type::kZombieNautilus;
    const u32 covered = rideable ? item::equip::kBody : item::equip::kHead;
    if (const ItemStack& cover = equipment(row, covered); !cover.empty()) {
        if (cover.damageable()) wear(row, covered, static_cast<i32>(random_int(2)));
        return;
    }
    ignite(row, 8.0f);
}

// ---------------------------------------------------------------------------- a zombie

// Zombie.setBaby: the synchronized flag - a smaller body, to the server too (onSyncedDataUpdated:
// refreshDimensions) - and half as fast again ("speed.removeModifier(SPEED_MODIFIER_BABY_ID); if (baby)
// speed.addTransientModifier(SPEED_MODIFIER_BABY)": 0.5, of its base). One that is made grown in the world is moved to where that
// fits (Entity.refreshDimensions).
void Game::set_baby_zombie(u32 row, bool baby) {
    // (Whether this has been here: its flag may be a tag's, which is on it by now.)
    const bool was = ents_.attrs.has_modifier(ents_.slot[row], attr::kMovementSpeed, kBabySpeed);
    ents_.set_monster(row, cold::kBabyZombie, baby, ed::zombie::kBaby);
    change_attribute(row, attr::kMovementSpeed, [&](entity::Attributes& at, u32 s) {
        at.remove_modifier(s, attr::kMovementSpeed, kBabySpeed);
        if (baby)
            at.add_modifier(s, attr::kMovementSpeed, entity::make_modifier(kBabySpeed, 0.5, attr::kAddMultipliedBase), false);
    });
    if (was && !baby && had_ticks(ents_.slot[row])) grown(row, young_size(ents_.type[row]));
    wake(ents_.slot[row]);
}

// Zombie.readAdditionalSaveData: "setBaby(input.getBooleanOr("IsBaby", false))" - whose entity::Cold is by now what the tag said.
void Game::baby_zombie_loaded(u32 row, bool baby) {
    if (baby) {
        ents_.make_cold(row).monster &= static_cast<u16>(~cold::kBabyZombie);  // (set anew: the speed goes with it)
        set_baby_zombie(row, true);
    } else if (ents_.attrs.has_modifier(ents_.slot[row], attr::kMovementSpeed, kBabySpeed)) {
        set_baby_zombie(row, false);  // (finalizeSpawn made a baby, and a spawn egg's tag says that it is none)
    }
}

// Zombie.handleAttributes(difficultyModifier, spawnReason): a chance of reinforcements of its own, a little weight,
// a longer sight where the place is hard - and one in twenty of those places makes a leader: more reinforcements,
// more health (all of it, but of one that another became) and the doors it breaks.
void Game::zombie_attributes(u32 row, float special, SpawnReason reason) {
    // randomizeReinforcementsChance - a zombified piglin's: "setBaseValue(0.0)", with no draw.
    const ai::Mind* m = mind_of(ents_.slot[row]);
    const double reinforcements = m && is_a(*m, mobs::kClassZombifiedPiglin) ? 0.0 : random_double() * 0.10000000149011612;
    change_attribute(row, attr::kSpawnReinforcements,
                     [&](entity::Attributes& a, u32 s) { a.set_base(s, attr::kSpawnReinforcements, reinforcements); });
    const double weight = random_double() * 0.05000000074505806;
    change_attribute(row, attr::kKnockbackResistance, [&](entity::Attributes& a, u32 s) {
        a.remove_modifier(s, attr::kKnockbackResistance, "minecraft:random_spawn_bonus");
        a.add_modifier(s, attr::kKnockbackResistance,
                       entity::make_modifier("minecraft:random_spawn_bonus", weight, attr::kAddValue), true);
    });
    const double sight = random_double() * 1.5 * static_cast<double>(special);
    if (sight > 1.0)
        change_attribute(row, attr::kFollowRange, [&](entity::Attributes& a, u32 s) {
            a.remove_modifier(s, attr::kFollowRange, "minecraft:zombie_random_spawn_bonus");
            a.add_modifier(s, attr::kFollowRange,
                           entity::make_modifier("minecraft:zombie_random_spawn_bonus", sight, attr::kAddMultipliedTotal), true);
        });
    if (!(random_float() < special * 0.05f)) return;
    const double more = random_double() * 0.25 + 0.5, health_more = random_double() * 3.0 + 1.0;
    change_attribute(row, attr::kSpawnReinforcements, [&](entity::Attributes& a, u32 s) {
        a.remove_modifier(s, attr::kSpawnReinforcements, "minecraft:leader_zombie_bonus");
        a.add_modifier(s, attr::kSpawnReinforcements,
                       entity::make_modifier("minecraft:leader_zombie_bonus", more, attr::kAddValue), true);
    });
    change_attribute(row, attr::kMaxHealth, [&](entity::Attributes& a, u32 s) {
        a.remove_modifier(s, attr::kMaxHealth, "minecraft:leader_zombie_bonus");
        a.add_modifier(s, attr::kMaxHealth,
                       entity::make_modifier("minecraft:leader_zombie_bonus", health_more, attr::kAddMultipliedTotal), true);
    });
    if (reason != SpawnReason::kConversion) set_health(row, max_health(row));  // (nor LOAD, DIMENSION_TRAVEL: not here)
    set_can_break_doors(row, true);
}

// The finalizeSpawn of a monster's class, behind Mob's (Game::finalize_spawn): what one is made as where
// nothing says - by `/summon` without a tag, by an egg, by natural spawning (`reason`).
void Game::finalize_monster(u32 row, SpawnGroup& group, SpawnReason reason) {
    const u32 slot = ents_.slot[row];
    ai::Mind* m = mind_of(slot);
    if (!m || !is_a(*m, mobs::kClassMonster)) return;
    const mobs::ClassMask classes = mobs::kMobs[mobs::kMobOf[m->type]].classes;
    const BlockPos at{floor_i(ents_.x[row]), floor_i(ents_.y[row]), floor_i(ents_.z[row])};
    const float special = special_multiplier(group.asks_at(at));
    if (is_a(*m, mobs::kClassZombie)) {
        // Zombie.finalizeSpawn: "setCanPickUpLoot(random.nextFloat() < 0.55f * difficultyModifier)"; one in twenty
        // is a baby (getSpawnAsBabyOdds) - and one in twenty of those rides a chicken that is near, or else
        // one in twenty a chicken of its own (come_on_chicken); "setCanBreakDoors(random.nextFloat() < difficultyModifier *
        // 0.1f)".
        // (Not of one that another became: that keeps what it was given.)
        if (reason != SpawnReason::kConversion && random_float() < 0.55f * special)
            ents_.make_cold(row).bits |= cold::kPickUpLoot;
        // (ZombieGroupData: the first of a group draws whether they are young, all of them.)
        if (group.kind == SpawnGroup::kNone) group.kind = SpawnGroup::kZombie, group.baby = random_float() < 0.05f;
        if (group.kind == SpawnGroup::kZombie && group.baby) {
            set_baby_zombie(row, true);
            come_on_chicken(slot, group.can_spawn_jockey);
            if ((row = ents_.by_slot(slot)) == kNone) return;
        }
        if (random_float() < special * 0.1f) set_can_break_doors(row, true);
        // "if (spawnReason != CONVERSION) { populateDefaultEquipmentSlots(random, difficulty);
        // populateDefaultEquipmentEnchantments(level, random, difficulty); }" - the class's (a zombified piglin's is
        // its golden weapon alone), then the pumpkin of Halloween, then handleAttributes (server/mobs/equipment.cpp).
        if (reason != SpawnReason::kConversion &&
            (!populate_equipment(slot, classes, special) || !enchant_spawn_equipment(slot, classes, special)))
            return;
        if (!halloween_head(slot) || (row = ents_.by_slot(slot)) == kNone) return;
        zombie_attributes(row, special, reason);
        if (is_a(*m, mobs::kClassHusk)) {
            // Husk.finalizeSpawn, behind Zombie's: "setCanPickUpLoot(random.nextFloat() < 0.55f * difficultyModifier)"
            // once more; and one that spawns naturally (HuskGroupData.triedToSpawnCamelHusk) where a camel husk would
            // have room - "level.noCollision(EntityTypes.CAMEL_HUSK.getSpawnAABB(...))", at the middle of its block -
            // rides one, "random.nextFloat() < 0.1f": an iron spear in its hand, and a parched on the camel behind it.
            entity::Cold& c = ents_.make_cold(row);
            c.bits =
                static_cast<u16>(random_float() < 0.55f * special ? c.bits | cold::kPickUpLoot : c.bits & ~cold::kPickUpLoot);
            if (reason == SpawnReason::kNatural &&
                spawn_box_free(entity_type::kCamelHusk, reason, at.x + 0.5, static_cast<double>(at.y), at.z + 0.5))
                come_on_camel_husk(slot, reason);
        }
    } else if (is_a(*m, mobs::kClassAbstractSkeleton)) {
        // AbstractSkeleton.finalizeSpawn: populateDefaultEquipmentSlots - Mob's armour and a bow; a wither skeleton's
        // is a stone sword and nothing of Mob's - and populateDefaultEquipmentEnchantments (a wither skeleton's is
        // nothing: server/mobs/equipment.cpp), then "reassessWeaponGoal()", "setCanPickUpLoot(random.nextFloat() <
        // 0.55f * ...)" and the pumpkin of Halloween.
        const bool wither = is_a(*m, mobs::kClassWitherSkeleton);
        if (!populate_equipment(slot, classes, special) || !enchant_spawn_equipment(slot, classes, special)) return;
        if ((row = ents_.by_slot(slot)) == kNone) return;
        reassess_weapon(row);
        if ((row = ents_.by_slot(slot)) == kNone) return;
        if (random_float() < 0.55f * special) ents_.make_cold(row).bits |= cold::kPickUpLoot;
        if (!halloween_head(slot) || (row = ents_.by_slot(slot)) == kNone) return;
        // WitherSkeleton.finalizeSpawn, behind AbstractSkeleton's: "getAttribute(ATTACK_DAMAGE).setBaseValue(4.0);
        // reassessWeaponGoal()".
        if (wither) {
            change_attribute(row, attr::kAttackDamage,
                             [](entity::Attributes& a, u32 s) { a.set_base(s, attr::kAttackDamage, 4.0); });
            reassess_weapon(row);
        }
    } else if (is_a(*m, mobs::kClassZoglin)) {
        // Zoglin.finalizeSpawn: "if (level.getRandom().nextFloat() < 0.2f) setBaby(true)" (PROBABILITY_OF_SPAWNING_AS_BABY)
        if (random_float() < 0.2f) set_baby_zoglin(row, true);
    } else if (is_a(*m, mobs::kClassSpider)) {
        // Spider.finalizeSpawn: one in a hundred carries a skeleton (carry_skeleton); and where the game
        // is hard the first of a group may draw an effect that all of them have, for good (SpiderEffectsGroupData).
        carry_skeleton(slot, reason);
        if ((row = ents_.by_slot(slot)) == kNone) return;
        if (group.kind == SpawnGroup::kNone) {
            group.kind = SpawnGroup::kSpider;
            if (difficulty_ == Difficulty::kHard && random_float() < 0.1f * special) {
                const u32 drawn = random_int(5);
                group.effect = static_cast<i16>(drawn <= 1   ? fx::kSpeed
                                                : drawn <= 2 ? fx::kStrength
                                                : drawn <= 3 ? fx::kRegeneration
                                                             : fx::kInvisibility);
            }
        }
        if (group.kind == SpawnGroup::kSpider && group.effect >= 0)
            add_effect(row, entity::Effect{entity::Effect::kInfinite, static_cast<u8>(group.effect), 0});
    } else if (is_a(*m, mobs::kClassVindicator)) {
        // Vindicator.finalizeSpawn, behind Raider's (Game::finalize_raider) and Mob's: "getNavigation().setCanOpenDoors(true);
        // populateDefaultEquipmentSlots(random, difficulty); populateDefaultEquipmentEnchantments(level, random, difficulty)".
        m->nav.can_open_doors = true;
        if (populate_equipment(slot, classes, special)) enchant_spawn_equipment(slot, classes, special);
    }
}

// ---------------------------------------------------------------------------- one that becomes another

// ConversionTracker.tick, of one that lives and thinks: for as long as it is afflicted - a husk's eyes in water - it
// counts, from the end of the count it converts for as long again (and is seen to: it shakes), and then it is
// another (doConversion); a tick that it is not afflicted, the count is -1 and it converts no more.
// False: it is another now, and gone.
bool Game::conversion_tick(u32, u32 row, ai::Mind& m, const Conversion& how, bool afflicted) {
    if (dead_or_dying(row) || no_ai(row)) return true;  // "mob.isAlive() && !mob.isNoAi()"
    ConversionOwn& c = counts_of(m, how);
    if (!afflicted) {
        c.affliction = -1;
        ents_.set_monster(row, how.shown, false, how.data);  // setConverting(false)
        return true;
    }
    if (!ents_.monster(row, how.shown)) {
        if ((c.affliction = java_add(c.affliction, 1)) >= how.afflicted_for) {  // startConversion(totalConversionTime)
            c.conversion = how.converts_for;
            ents_.set_monster(row, how.shown, true, how.data);
        }
        return true;
    }
    if ((c.conversion = java_sub(c.conversion, 1)) >= 0) return true;
    // doConversion: "mob.convertTo(convertsTo.get(), ConversionParams.single(mob, true, true), converted -> {
    // postConversionStep.accept(converted, level); if (!converted.isSilent()) level.levelEvent(null, conversionSound,
    // converted.blockPosition(), 0); })" - and where none could be made it stays, and tries again in its next tick.
    const u32 made = convert_mob(row, how.into, true);
    if (made == kNone) return true;
    const u32 now = ents_.by_slot(made);
    const BlockPos at{floor_i(ents_.x[now]), floor_i(ents_.y[now]), floor_i(ents_.z[now])};
    if (how.zombie_attributes) zombie_attributes(now, special_multiplier(at), SpawnReason::kConversion);
    const entity::Cold* quiet = ents_.cold(ents_.by_slot(made));
    if (!(quiet && (quiet->bits & cold::kSilent))) level_event(how.sound, at, 0);
    return false;
}

// ConversionTracker.addAdditionalSaveData: "putInt(conversionTimeTag, isConverting() ? conversionTime : -1);
// putInt(afflictionTimeTag, isAfflicted() ? afflictionTime : -1)" - whether it is afflicted as its last tick found it.
void Game::write_conversion(u32 row, const ai::Mind& m, const Conversion& how, bool afflicted, nbt::Writer& w) const {
    const ConversionOwn& c = counts_of(m, how);
    w.put_int(how.conversion_key, ents_.monster(row, how.shown) ? c.conversion : -1);
    w.put_int(how.afflicted_key, afflicted ? c.affliction : -1);
}

// ConversionTracker.readAdditionalSaveData: "afflictionTime = getIntOr(afflictionTimeTag, 0); conversionTime =
// getIntOr(conversionTimeTag, -1); if (conversionTime != -1) startConversion(conversionTime); else setConverting(false)".
void Game::conversion_loaded(u32 row, ai::Mind& m, const Conversion& how, i32 affliction, i32 conversion) {
    ConversionOwn& c = counts_of(m, how);
    c.affliction = affliction;
    if (conversion != -1) c.conversion = conversion;
    ents_.set_monster(row, how.shown, conversion != -1, how.data);
}

// "isInPowderSnow && !isWearingFreezeImmuneWearables()" - LivingEntity's, over EquipmentSlotGroup.ARMOR -: what the snow makes
// another of a zombie and of a skeleton. (Not canFreeze: a skeleton never freezes, and the undead are #immune_to_freezing.)
bool Game::takes_frost(u32 row) const {
    if (LIKELY(!movers_[ents_.slot[row]].body.in_powder_snow)) return false;
    namespace eq = item::equip;
    for (const u32 slot : {eq::kFeet, eq::kLegs, eq::kChest, eq::kHead, eq::kBody})
        if (const ItemStack& worn = equipment(row, slot);
            !worn.empty() && gen::tag::has(gen::damage::kFreezeImmuneWearables, worn.item()))
            return false;
    return true;
}

// ---------------------------------------------------------------------------- a creeper

// Creeper.setSwellDir: 1 while it swells, -1 while it does not.
void Game::set_swell_dir(u32 row, bool swelling) { ents_.set_monster(row, cold::kSwelling, swelling, ed::creeper::kSwellDir); }

// Creeper.tick, before the rest of its tick: one that was lit swells whatever it wants; a fuse that begins is
// heard; it burns up or down by a tick, and at its end the creeper goes off. False: it did.
bool Game::creeper_tick(u32 slot, u32 row, ai::Mind& m) {
    if (dead_or_dying(row)) return true;
    CreeperOwn& c = own<CreeperOwn>(m, mobs::kClassCreeper);
    if (ents_.monster(row, cold::kIgnited)) set_swell_dir(row, true);
    const i32 dir = ents_.monster(row, cold::kSwelling) ? 1 : -1;
    if (dir > 0 && c.swell == 0) {
        // "playSound(SoundEvents.CREEPER_PRIMED, 1.0f, 0.5f)"
        const entity::Cold* cold_now = ents_.cold(row);
        if (!(cold_now && (cold_now->bits & cold::kSilent)))
            play_sound(gen::sound::kEntityCreeperPrimed, gp::kEntity[ents_.type[row]].sound_source, ents_.x[row], ents_.y[row],
                       ents_.z[row], 1.0f, 0.5f);
        game_event_of(events::kPrimeFuse, row);
    }
    c.swell = std::max(java_add(c.swell, dir), 0);
    if (c.swell < c.max_swell) return true;
    c.swell = c.max_swell;
    explode_creeper(slot);
    return false;
}

// Creeper.explodeCreeper: a blast of its radius - of twice that, charged - that breaks blocks as a mob's does,
// whose damage is the creeper's own (DamageSources.explosion(creeper, creeper)); its effects hear of its end,
// and it is gone.
void Game::explode_creeper(u32 slot) {
    u32 row = ents_.by_slot(slot);
    const ai::Mind* m = mind_of(slot);
    if (row == kNone || !m) return;
    const float radius =
        static_cast<float>(own<CreeperOwn>(*m, mobs::kClassCreeper).radius) * (ents_.monster(row, cold::kPowered) ? 2.0f : 1.0f);
    vitals_of(row).dead = true;  // "this.dead = true": nothing of its own blast is done to it
    Blast blast = tnt_blast();
    blast.by_source = true;
    blast.interaction = Blast::kMob;
    explode(ents_.x[row], ents_.y[row], ents_.z[row], radius, slot, &blast);
    if ((row = ents_.by_slot(slot)) == kNone) return;
    creeper_cloud(row);  // spawnLingeringCloud (server/entities/clouds.cpp)
    row = ents_.by_slot(slot);
    effects_of_the_dead(row, true);  // triggerOnDeathMobEffects(KILLED)
    if (ents_.by_slot(slot) != kNone) remove_entity(slot);
}

// Entity.killedEntity of who killed a mob ("source.getEntity()", which LivingEntity.die asks before the gameEvent
// ENTITY_DIE and the mob's own loot). False: nothing more of its death happens - of a villager that is a zombie villager
// now (Zombie's: server/mobs/mob_zombie_villager.cpp). Creeper's answers true, as Entity's does: "if (shouldDropLoot(level)
// && isPowered() && !droppedSkulls) entity.dropFromLootTable(level, source,
// false, BuiltInLootTables.CHARGED_CREEPER, itemStack -> { entity.spawnAtLocation(level, itemStack); droppedSkulls =
// true; })" - a charged creeper's blast gives the head of the first it kills whose type the table names, and no
// other. (Its shouldDropLoot is Monster's: "return level.getGameRules().get(GameRules.MOB_DROPS)".)
bool Game::killed_entity(u32 row, const DamageSource& source) {
    if (source.cause == entity::kNoEntity) return true;
    const u32 killer = ents_.by_slot(source.cause);
    if (killer == kNone) return true;
    if (killer < players_.size()) {  // Player.killedEntity: "awardStat(Stats.ENTITY_KILLED.get(entity.getType())); return true"
        award_stat(killer, stat::killed(ents_.type[row]));
        return true;
    }
    if (std::binary_search(std::begin(mobs::kZombies), std::end(mobs::kZombies), ents_.type[killer]))
        return zombie_killed(killer, row);
    const ai::Mind* m = mind_of(source.cause);
    if (LIKELY(!m || !is_a(*m, mobs::kClassCreeper))) return true;
    if (!mob_drops_ || !ents_.monster(killer, cold::kPowered) || own<CreeperOwn>(*m, mobs::kClassCreeper).dropped_skulls)
        return true;
    if (drop_from_loot_table(row, source, false, gen::loot::kChargedCreeper) == 0) return true;
    if (ai::Mind* now = mind_of(source.cause); now && is_a(*now, mobs::kClassCreeper))  // (the stacks are entities)
        own<CreeperOwn>(*now, mobs::kClassCreeper).dropped_skulls = true;
    return true;
}

// Creeper.causeFallDamage, behind LivingEntity's: a fall shortens its fuse - "swell += (int) (fallDistance *
// 1.5)", to five ticks before the end at the most. (A tag's `fall_distance` is any double: Java's cast and sum.)
void Game::creeper_fell(u32 row, double distance) {
    ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassCreeper)) return;
    CreeperOwn& c = own<CreeperOwn>(*m, mobs::kClassCreeper);
    c.swell = std::min(java_add(c.swell, java_int(distance * 1.5)), static_cast<i32>(c.max_swell) - 5);
}

// ---------------------------------------------------------------------------- a spider

// Spider.setClimbing: the bit a client turns it to the wall for - and what its next tick's move asks
// (Spider.onClimbable: "return isClimbing()").
// True: it is another than it was.
bool Game::spider_climbs(u32 row, bool climbing) {
    phys::Body& body = movers_[ents_.slot[row]].body;
    const bool changed = body.climbs != climbing;
    ents_.set_monster(row, cold::kClimbing, climbing, ed::spider::kFlags);
    body.climbs = climbing;
    return changed;
}

// ---------------------------------------------------------------------------- a skeleton

// Bogged.shear: "level.playSound(null, this, SoundEvents.BOGGED_SHEAR, soundSource, 1.0f, 1.0f)", what the table of
// a shorn bogged gives - two mushrooms - each where the top of it is ("spawnAtLocation(level, drop, getBbHeight())":
// a stack as it comes, a tick's hop, ten ticks before it may be picked up), and it is shorn - shown.
void Game::shear_bogged(u32 row, const ItemStack& tool, u32 source) {
    const u32 slot = ents_.slot[row];
    entity_sound(slot, gen::sound::kEntityBoggedShear, source, 1.0f, 1.0f);
    std::vector<ItemStack> drops = mob_loot(row, gen::loot::kShearBogged, &tool);
    if ((row = ents_.by_slot(slot)) == kNone) return;
    const double x = ents_.x[row], y = ents_.y[row] + static_cast<double>(size_of(row).height), z = ents_.z[row];
    for (ItemStack& stack : drops) spawn_at_location(std::move(stack), x, y, z);
    if ((row = ents_.by_slot(slot)) != kNone) ents_.set_monster(row, cold::kSheared, true, ed::bogged::kSheared);
}

// LivingEntity.isHolding(item): in either hand.
bool Game::mob_holds(u32 row, u32 item) const {
    const ItemStack& main = equipment(row, item::equip::kMainhand);
    const ItemStack& off = equipment(row, item::equip::kOffhand);
    return (!main.empty() && main.item() == item) || (!off.empty() && off.item() == item);
}

// Mob.setItemSlot, of one stack: what a mob holds or wears in a slot, with what follows from another stack
// there - its attributes, who sees it, and a skeleton's choice of weapon (onEquipItem: equipment_changed).
void Game::set_mob_item(u32 row, u32 slot, ItemStack stack) {
    entity::Cold& c = ents_.make_cold(row);
    c.worn[slot] = std::move(stack);
    equipment_changed(row, tracker_.shown_equipment(row), c.worn);
    tracker_.show_equipment(row, ents_.cold(row)->worn, out_.data());
}

// AbstractSkeleton.reassessWeaponGoal: both its weapon goals are taken away - one that runs is stopped - and
// the one for what it holds is there again: the bow's, with a bow in a hand - a shot every twenty ticks on
// hard and every forty else (a bogged's and a parched's: fifty and seventy), by the difficulty as it is now - or
// the melee's.
void Game::reassess_weapon(u32 row) {
    const u32 slot = ents_.slot[row];
    ai::Mind* m = mind_of(slot);
    if (!m || !is_a(*m, mobs::kClassAbstractSkeleton)) return;
    const mobs::Mob& type = mob_of(*m);
    DCHECK(type.late == 2 && mobs::kRows[type.goals + type.goal_count - 2].kind == mobs::kGoalRangedBowAttack);
    const u32 bow = type.goal_count - 2u, melee = bow + 1;
    if ((m->running[0] >> bow | m->running[0] >> melee) & 1) {
        const phys::Kind kind = kind_of(slot, row);
        MobTick t = tick_of(slot, row, *m, kind);
        remove_goal(t, melee);
        remove_goal(t, bow);
        if ((row = ents_.by_slot(slot)) == kNone) return;
        store_self(row, t.self);
    }
    m->absent |= 1u << bow | 1u << melee;
    const bool holds_bow = mob_holds(row, it::kBow);
    if (holds_bow)
        own<SkeletonOwn>(*m, mobs::kClassAbstractSkeleton).attack_interval =
            difficulty_ == Difficulty::kHard ? type.bow_hard : type.bow_normal;  // getHardAttackInterval, getAttackInterval
    m->absent &= ~(1u << (holds_bow ? bow : melee));
}

// AbstractSkeleton.performRangedAttack(target, power): an arrow - Monster.getProjectile: the arrows it holds in
// its other hand, else a plain one - made at its eyes as ProjectileUtil.getMobArrow makes it (as hard as the
// bow was drawn and the game is, by a draw; nobody's to pick up), shot at a third of the way up its target and
// a fifth of the distance higher, at 1.6 blocks a tick, off by more the easier the game is.
void Game::ranged_attack(MobTick& t, u32 target, float power) {
    if (UNLIKELY(ents_.full())) return;
    const u32 slot = t.slot;
    const u32 row = t.row;
    const bool main =
        !equipment(row, item::equip::kMainhand).empty() && equipment(row, item::equip::kMainhand).item() == it::kBow;
    const ItemStack bow = equipment(row, main ? item::equip::kMainhand : item::equip::kOffhand);  // getWeaponHoldingHand
    const auto arrows = [](const ItemStack& stack) { return !stack.empty() && stack.info().kind == gen::item_kind::kArrow; };
    ItemStack ammo(it::kArrow, 1);
    // ProjectileWeaponItem.getHeldProjectile: the off hand's, then the main hand's.
    if (arrows(equipment(row, item::equip::kOffhand)))
        ammo = equipment(row, item::equip::kOffhand).with_count(1);
    else if (arrows(equipment(row, item::equip::kMainhand)))
        ammo = equipment(row, item::equip::kMainhand).with_count(1);
    const u32 type = ammo.item() == it::kSpectralArrow ? entity_type::kSpectralArrow : entity_type::kArrow;
    // The class's getArrow, behind getMobArrow: a stray's, a bogged's and a parched's arrow carries an effect -
    // "if (arrow instanceof Arrow) arrow.addEffect(new MobEffectInstance(effect, ticks))", which is its pickup
    // stack's potion_contents (and its colour).
    if (type == entity_type::kArrow && t.type.arrow_effect != mobs::kNoArrowEffect)
        ammo = item::with_effect_added(ammo, item::EffectInstance{t.type.arrow_effect, 0, 6, t.type.arrow_ticks});
    // AbstractArrow(type, owner, level, ...): "owner.getX(), owner.getEyeY() - 0.1f, owner.getZ()".
    const double at[3] = {t.self.x, t.self.eye_y() - 0.10000000149011612, t.self.z};
    // setBaseDamageFromMob: "power * 2.0f + random.triangle(difficulty.getId() * 0.11, 0.57425)"
    const double base = static_cast<double>(power * 2.0f) + (static_cast<double>(static_cast<i32>(difficulty_)) * 0.11 +
                                                             0.57425 * (random_double() - random_double()));
    const PoseSize whom = size_of(target);
    const double xd = ents_.x[target] - t.self.x;
    const double yd = ents_.y[target] + static_cast<double>(whom.height) * 0.3333333333333333 - at[1];
    const double zd = ents_.z[target] - t.self.z;
    const double distance = std::sqrt(xd * xd + zd * zd);
    // Projectile.spawnProjectileUsingShoot(arrow, level, projectile, xd, yd + distance *
    // arrow.getTrajectoryCorrectionFactor(), zd, 1.6f, uncertainty)
    phys::Motion m{{at[0], at[1], at[2]}, {0, 0, 0}};
    float rot[2] = {0, 0};
    double drawn[6];
    for (double& d : drawn) d = random_double();
    phys::shoot(m, rot, xd, yd + distance * phys::correction_of(phys::kArrow), zd, 1.6f,
                static_cast<float>(14 - static_cast<i32>(difficulty_) * 4), drawn);  // RangedAttackMob.rangedAttackUncertainty
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const u32 shot = add_shot(type, uuid, m.pos[0], m.pos[1], m.pos[2], m.vel, rot[0], rot[1], std::move(ammo), row);
    ents_.flags[ents_.by_slot(shot)] |= entity::flag::kNeedsSync;
    make_arrow(type, shot, bow, kPickupDisallowed, false);
    // WitherSkeleton.getArrow: "arrow.igniteForSeconds(100.0f)" - igniteForTicks: as long as that, if it burns less.
    if (t.type.arrow_fire > 0.0f) {
        phys::Body& body = movers_[shot].body;
        body.fire_ticks = std::max(body.fire_ticks, static_cast<i32>(std::floor(t.type.arrow_fire * 20.0f)));
    }
    shots_[shot].base_damage = base;
    if ((t.row = ents_.by_slot(slot)) == kNone) return;
    // "playSound(SoundEvents.SKELETON_SHOOT, 1.0f, 1.0f / (getRandom().nextFloat() * 0.4f + 0.8f))"
    const float pitch = 1.0f / (random_float() * 0.4f + 0.8f);
    const entity::Cold* c = ents_.cold(t.row);
    if (!(c && (c->bits & cold::kSilent)))
        play_sound(gen::sound::kEntitySkeletonShoot, gp::kEntity[ents_.type[t.row]].sound_source, t.self.x, t.self.y, t.self.z,
                   1.0f, pitch);
}

}  // namespace server
