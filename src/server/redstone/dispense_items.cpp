// SPDX-License-Identifier: GPL-3.0-or-later
// What each behaviour of a dispenser does: execute() of the DispenseBehaviors (26.4, net.minecraft.core.dispenser), a case each,
// by their numbers in minecraft:dispense_behavior_type (item::Dispense). Which of them are tried for a stack, and what is heard
// and seen of it, is server/redstone/dispensers.cpp's.
//
// Each uses what a hand's use of the item is made of: nothing is ported twice. **None asks whether its item is one that names
// it**: a data pack, or a stack, may name any for anything, and what is no bucket, no egg, nothing that flies fails there, as in
// vanilla.
//
// What makes somebody of a stack copies its components, and nobody stands behind a dispenser who could pay: dispenser_may_use is
// asked behind all that refuses, and where it says no the stack stays, with a click (which vanilla never has it do).
#include <algorithm>
#include <cmath>

#include "item/codec.hpp"
#include "server/blocks/lit.hpp"
#include "server/game.hpp"
#include "server/mobs/sulfur_cube.hpp"
#include "server/redstone/dispense.hpp"
#include "world/fluid.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace item_kind = proto::gen::item_kind;
namespace it = proto::gen::item;
namespace gd = proto::gen::dispense;

namespace {

constexpr u32 kEventGrowth = 1505;  // LevelEvent.PARTICLES_AND_SOUND_PLANT_GROWTH

u32 shot_type(gd::Shot what, u32 item) {
    switch (what) {
        case gd::Shot::kSnowball: return entity_type::kSnowball;
        case gd::Shot::kIceBall: return entity_type::kIceBall;
        case gd::Shot::kEgg: return entity_type::kEgg;
        case gd::Shot::kSplashPotion: return entity_type::kSplashPotion;
        case gd::Shot::kLingeringPotion: return entity_type::kLingeringPotion;
        case gd::Shot::kExperienceBottle: return entity_type::kExperienceBottle;
        case gd::Shot::kFireCharge: return entity_type::kSmallFireball;
        case gd::Shot::kTrident: return entity_type::kTrident;
        default: return item == it::kSpectralArrow ? entity_type::kSpectralArrow : entity_type::kArrow;
    }
}

// A rocket goes by Entity.move, which looks at every block of the box that its way lies in - and how hard and how wide it is shot
// may be 128 each, by a pack or by a stack that anybody in creative mode has made: millions of blocks a tick. (Projectile.shoot
// draws up to so much of its power to either side.) Vanilla goes through them.
bool too_far_for_a_rocket(float power, float uncertainty) {
    constexpr double kMostBlocks = 1 << 17;
    const double aside = static_cast<double>(power) * 0.0172275 * static_cast<double>(uncertainty);
    return !((static_cast<double>(power) + aside + 1.0) * (aside + 1.0) * (aside + 1.0) < kMostBlocks);
}

}  // namespace

gd::Behavior dispense_row(const item::DispenseBehavior& its) {
    gd::Behavior row{};
    row.type = static_cast<u8>(its.type), row.sound = gd::kNoSound, row.transformer = static_cast<u16>(its.transformer);
    row.uncertainty = its.uncertainty, row.power = its.power, row.scale = its.scale;
    std::copy_n(its.offset, 3, row.offset);
    row.volume.kind = its.volume.kind, row.pitch.kind = its.pitch.kind;
    std::copy_n(its.volume.v, 4, row.volume.v), std::copy_n(its.pitch.v, 4, row.pitch.v);
    return row;
}

float dispense_drawn(const gd::Drawn& number, const packs::Draws& draws) {
    packs::FloatProvider of;
    of.kind = static_cast<packs::FloatProvider::Kind>(number.kind);
    std::copy_n(number.v, 4, of.v);
    return of.sample(draws);
}

const gd::ShotAs* shot_as(u32 item) {
    for (const gd::ShotAs& shot : gd::kShots)
        if (shot.item == item) return &shot;
    return nullptr;
}

void shot_by(const ItemStack& stack, ShotBy& out) {
    constexpr auto kShoots = item::Dispense::kShootProjectile;
    // (DEFAULT is what default_projectile says in the jar.)
    out.row = gd::jar::kBehaviors[gd::jar::kLists[reg::dispense_behavior::kDefaultProjectile].first];
    const item::DispensedBy by = item::dispense_behavior_of(stack);
    if (by.state == item::DispensedBy::kEntry && by.entry < gd::kLists.size()) {
        const gd::List list = gd::kLists[by.entry];
        for (u32 i = 0; i < list.count; ++i)
            if (const gd::Behavior& its = gd::kBehaviors[list.first + i]; its.type == static_cast<u8>(kShoots)) {
                out.row = its;
                return;
            }
    } else if (by.state == item::DispensedBy::kList && by.behaviors(out.own)) {
        const auto its = std::ranges::find(out.own, kShoots, &item::DispenseBehavior::type);
        if (its != out.own.end()) out.row = dispense_row(*its), out.written = its->sound();
    }
}

// "Projectile.spawnProjectileUsingShoot(projectileItem.asProjectile(level, position, stack, direction), level, stack, ...)":
// what `stack` - one of them - is in flight, made at `at` and shot along `towards`, so hard and so wide. For a dispenser, and for
// what hangs over a trial spawner's players. `pickup`: who may take an arrow, a trident (kPickup*). Its slot; kNone: it is no
// ProjectileItem.
u32 Game::shoot_stack(const double at[3], const double towards[3], ItemStack stack, float power, float uncertainty, u8 pickup) {
    const gd::ShotAs* const shot = shot_as(stack.item());
    if (!shot) return kNone;
    // FireworkRocketItem.asProjectile: shot at an angle.
    if (shot->what == gd::Shot::kRocket)
        return too_far_for_a_rocket(power, uncertainty)
                   ? kNone
                   : make_rocket(at, std::move(stack), kNone, true, towards, power, uncertainty);
    if (shot->what == gd::Shot::kWindCharge)  // (server/entities/wind_charges.cpp)
        return shoot_wind_charge(at, towards, stack, power, uncertainty);
    // (FireChargeItem.asProjectile draws a way for its fireball, and Projectile.shoot another in its place, which is the one it
    // goes.)
    const u32 type = shot_type(shot->what, stack.item());
    if (UNLIKELY(shot_kind(type) == kNoShot)) return kNone;
    const ItemStack one = stack;
    const u32 made = shoot_towards(type, at, towards, std::move(stack), power, uncertainty);
    if (shot->what == gd::Shot::kArrow)
        make_arrow(type, made, {}, pickup, false);
    else if (shot->what == gd::Shot::kTrident)
        shots_[made].pickup = pickup;
    else
        spawned_of(made, one);  // applyOnProjectileSpawned(level, stack)
    return made;
}

// `d.stack`: what lies in the slot that was drawn (a copy: what is done here may move the dispenser's own) - one less of it, or
// worn, or what it has become, where that is what comes of it. What fails leaves it as it was.
Game::Dispensed Game::dispense_one(Dispensing& d, const gd::Behavior& does) {
    using enum item::Dispense;
    const BlockPos pos = d.pos, front = d.front;
    const u32 facing = d.facing;
    ItemStack& stack = d.stack;
    if (UNLIKELY(stack.empty())) return Dispensed::kFailed;
    const auto used_up = [&] {
        stack.shrink(1);
        return Dispensed::kDone;
    };
    switch (static_cast<item::Dispense>(does.type)) {
        case kDropItem: dispenser_spawn_item(pos, facing, stack.with_count(1)); return used_up();
        case kInsertIntoContainer: {
            // Into the container before it (HopperBlockEntity.getContainerAt: a block, or a cart, a boat that holds something).
            ContainerView into;
            if (!any_container_at(front, into)) return Dispensed::kFailed;
            ItemStack one = stack.with_count(1);
            add_item_to_container(kNone, into, one, world::opposite(facing));
            return one.empty() ? used_up() : Dispensed::kStopped;
        }
        case kShootProjectile: {
            if (!shot_as(stack.item())) return Dispensed::kFailed;
            if (ents_.full()) return Dispensed::kStopped;
            // getDispensePosition(source, scale, offset)
            const double at[3] = {(pos.x + 0.5) + (does.scale * world::kStepX[facing] + does.offset[0]),
                                  (pos.y + 0.5) + (does.scale * world::kStepY[facing] + does.offset[1]),
                                  (pos.z + 0.5) + (does.scale * world::kStepZ[facing] + does.offset[2])};
            // (An offset is any number - a pack's, a stack's -, and what follows counts cells from the place: outside of where
            // `/summon` makes anybody nobody is made. Level.isInSpawnableBounds, which vanilla does not ask.)
            // Nor where no chunk is: vanilla brings none in for it, and keeps the shot in a section by itself until somebody
            // comes - here an entity is its chunk's, which would be made and kept for it.
            if (UNLIKELY(!(std::abs(at[0]) < 3.0e7 && std::abs(at[2]) < 3.0e7 && std::abs(at[1]) < 2.0e7)) ||
                !world_.find(chunk_of(at[0]), chunk_of(at[2])))
                return Dispensed::kStopped;
            const double towards[3] = {static_cast<double>(world::kStepX[facing]), static_cast<double>(world::kStepY[facing]),
                                       static_cast<double>(world::kStepZ[facing])};
            return shoot_stack(at, towards, stack.with_count(1), does.power, does.uncertainty, kPickupAllowed) == kNone
                       ? Dispensed::kFailed
                       : used_up();
        }
        case kEmptyBucket: {
            // "dispensed.getItem() instanceof DispensibleContainerItem": emptyContents(null, level, target, null) - into what
            // gives way or takes it -, then checkExtraContent. (An empty one empties nothing.)
            const u32 kind = stack.info().kind;
            if (kind == item_kind::kMobBucket) {  // (server/items/mob_buckets.cpp)
                const Dispensed came = dispense_mob_bucket(front, stack);
                if (came == Dispensed::kDone) dispenser_remainder(d, ItemStack(it::kBucket, 1));
                return came;
            }
            const u32 item = stack.item();
            const bool empties =
                kind == item_kind::kSolidBucket ? empty_snow_bucket(front)
                : item == it::kWaterBucket || item == it::kLavaBucket
                    ? empty_bucket(kNone, item == it::kWaterBucket ? world::fluid::kWater : world::fluid::kLava, front, nullptr)
                    : false;
            if (!empties) return Dispensed::kFailed;
            dispenser_remainder(d, ItemStack(it::kBucket, 1));
            return Dispensed::kDone;
        }
        case kFillBucket: {  // the fluid before it is taken up, and heard; the full bucket stays in it, or falls out
            const u32 filled = pickup_block(front, world_.block(front.x, front.y, front.z), false);
            if (filled == 0) return Dispensed::kFailed;
            play_sound(bucket_filled_sound(filled), cb::Sound::kSourceBlocks, front.x + 0.5, front.y + 0.5, front.z + 0.5, 1.0f,
                       1.0f);
            game_event(events::kFluidPickup, front);
            dispenser_remainder(d, ItemStack(filled, 1));
            return Dispensed::kDone;
        }
        case kFillBottle: {  // (server/items/bottles.cpp)
            ItemStack filled;
            if (!dispense_bottle(front, filled)) return Dispensed::kFailed;
            game_event(events::kFluidPickup, pos);  // (takeLiquid: at the dispenser, not at what it takes)
            dispenser_remainder(d, std::move(filled));
            return Dispensed::kDone;
        }
        case kConvertToMud:
            if (!dispense_potion(pos, front, stack)) return Dispensed::kFailed;
            dispenser_remainder(d, ItemStack(it::kGlassBottle, 1));
            return Dispensed::kDone;
        case kGrowPlant:
            // "growCrop(dispensed, level, target) || growWaterPlant(dispensed, level, target, null)"
            if (!grow_crop(front) && !grow_water_plant(front, world::kDown)) return Dispensed::kFailed;
            level_event(kEventGrowth, front, 15);
            return used_up();
        case kChargeRespawnAnchor: {
            const BlockState there = world_.block(front.x, front.y, front.z);
            const world::BlockInfo& info = world::block_info_of(there);
            if (info.kind != block_kind::kRespawnAnchor) return Dispensed::kFailed;
            if (there - info.first_state >= 4) return Dispensed::kStopped;  // (RespawnAnchorBlock.CHARGE is 4: full)
            charge_anchor(front, there, kNone);
            return used_up();
        }
        case kTransformBlock:
            return transform_by_nobody(does.transformer, front, world::opposite(facing), stack) ? Dispensed::kDone
                                                                                                : Dispensed::kFailed;
        case kIgnite: return dispense_light(front, facing, stack) ? Dispensed::kDone : Dispensed::kFailed;
        case kSpawnTnt:  // a primed one at the foot of the block before it, where TNT goes off at all
            // "new PrimedTnt(level, x + 0.5, y, z + 0.5, null)", heard
            return prime_tnt(front, 80, true, kNone, events::kEntityPlace) ? used_up() : Dispensed::kFailed;
        case kShear:
            if (!shear_hive(front, stack) && !shear_somebody(front, stack)) return Dispensed::kFailed;
            wear_stack(stack, 1);
            return Dispensed::kDone;
        case kBrushArmadillo:
            if (!brush_armadillo(front, stack)) return Dispensed::kFailed;
            wear_stack(stack, 16);
            return Dispensed::kDone;
        case kEquip:  // (server/mobs/pickup.cpp)
            return stack.equip_slot() != gen::kNoEquipSlot && dispense_equipment(front, stack) ? used_up() : Dispensed::kFailed;
        case kEquipSulfurCube:
            return gen::tag::has(gen::kSulfurCubeSwallowable, stack.item()) && SulfurCubeCode::feed(*this, front, stack)
                       ? used_up()
                       : Dispensed::kFailed;
        case kEquipChest: return stack.item() == it::kChest && dispense_chest(front) ? used_up() : Dispensed::kFailed;
        case kSpawnGolemFromCarvedPumpkin:  // (server/blocks/golems.cpp)
            return dispense_golem_head(front) ? used_up() : Dispensed::kFailed;
        case kSpawnWitherFromWitherSkeletonSkull:
            return dispense_wither_head(front, facing, stack.item()) ? used_up() : Dispensed::kFailed;
        case kPlaceArmorStand:  // (where none can be made it "succeeds" all the same, and stays)
            if (ents_.full() || !dispenser_may_use(stack)) return Dispensed::kStopped;
            if (dispense_armor_stand(front, facing, stack)) stack.shrink(1);
            return Dispensed::kDone;
        case kPlaceBoat: {  // beside it, on water - or, where it cannot, the next thing that is tried
            const Dispensed came = dispense_boat(pos, facing, stack);
            return came == Dispensed::kDone ? used_up() : came;
        }
        case kPlaceMinecart: {
            const Dispensed came = dispense_minecart(pos, facing, stack);
            return came == Dispensed::kDone ? used_up() : came;
        }
        case kPlaceBlock: return dispense_block(pos, facing, stack);
        case kSpawnMob: {
            // "TypedEntityData.getType(dispensed)", then "type.spawn(level, dispensed, null, source.pos().relative(direction),
            // DISPENSER, direction != UP, false)": in peace no monster comes of it.
            const EggType egg = egg_type(stack);
            if (!egg.ok || !can_spawn(egg.type)) return Dispensed::kFailed;
            // (An egg of what cannot be made here has been paid for, and is not tried twice.)
            if (ents_.full() || !dispenser_may_use(stack) ||
                hatch(kNone, stack, egg, front, facing != world::kUp, false) == kNone)
                return Dispensed::kStopped;
            game_event(events::kEntityPlace, pos);  // (at the dispenser)
            return used_up();
        }
    }
    return Dispensed::kFailed;
}

// IgniteDispenseBehavior.tryIgnite: a sulfur cube with TNT in it is lit; else there is a fire in the block before it,
// where one can be; else what stands there is lit - a candle, a cake's, a campfire - or goes off (TNT). It wears where that did
// something.
bool Game::dispense_light(BlockPos front, u32 facing, ItemStack& stack) {
    const BlockState target = state_for_client(front);
    if (SulfurCubeCode::light(*this, front)) {
    } else if (fire_can_be_placed_at(front, facing)) {  // ("canBePlacedAt(level, targetPos, facing)": up and down too)
        set_block(front, fire_state(front));
        game_event(events::kBlockPlace, front);
    } else if (lit::campfire_can_be(target) || lit::candle_can_be(target)) {  // "setBlockAndUpdate(.., LIT, true)"
        set_block(front, lit::with(target, true));
        game_event(events::kBlockChange, front);
    } else if (world::block_info_of(target).kind == block_kind::kTnt && prime_tnt(front, 80, true)) {
        remove_block(front);
    } else {
        return false;
    }
    wear_stack(stack, 1);
    return true;
}

}  // namespace server
