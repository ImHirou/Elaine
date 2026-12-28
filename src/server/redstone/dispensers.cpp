// SPDX-License-Identifier: GPL-3.0-or-later
// The dropper and the dispenser. Ports of (26.3):
//   DispenserBlock (neighborChanged, tick, dispenseFrom, getStateForPlacement, getDispensePosition),
//   DropperBlock.dispenseFrom, DispenserBlockEntity (getRandomSlot, insertItem)
//   DefaultDispenseItemBehavior (dispense, execute, spawnItem, consumeWithRemainder,
//   addToInventoryOrDispense), OptionalDispenseItemBehavior.playSound
//   and, of DispenseItemBehavior.bootStrap, what a dispenser does with: TNT (a primed one before it), an
//   empty bucket (the fluid before it is taken up), flint and steel (FlintAndSteelDispenseItemBehavior: a sulfur
//   cube with TNT in it is lit, else there is a fire before it, a candle lit, TNT set off), and a
//   carved pumpkin and a wither skeleton's skull (a golem or a wither gets its head, or somebody there puts it on)
//
// Their nine stacks are a Chest's (Game::chests_); a signal that arrives - at the block, or at the one
// over it - sets them off four ticks later (a scheduled tick), and they stay `triggered` until it leaves.
//
//   and ProjectileDispenseBehavior, of what flies here: an arrow of any kind, a snowball, an egg of any colour, a potion that is
//   thrown, a bottle o' enchanting, a firework rocket, a wind charge, a fire charge (gen::dispenser::kShots: the item, and its
//   DispenseConfig)
//   ...and of a glass bottle, which it fills, and a bottle of water, which makes mud (server/items/bottles.cpp),
//   and of an armor stand, which it puts up before it (server/entities/armor_stands.cpp)
//   ...and of what is used on the block before it or on who stands there - full buckets, bone meal, glowstone, honeycomb, shears,
//   a brush, spawn eggs, what a sulfur cube swallows (server/redstone/dispense_items.cpp)
// The whole list is docs/conventions/redstone.md's: "What a dispenser does".
//
// Which items have a behaviour of their own is the jar's (DispenserBlock.DISPENSER_REGISTRY, as a table:
// gen::dispenser::kSpecial); one of those that nobody ported - another version's - stays in here, with a click (level event
// 1001), and is not dropped. A pearl has none (it is no ProjectileItem): it is dropped, as in vanilla. What is worn has none but
// for that pumpkin and that skull: it is put on who stands before it, or dropped (EquipmentDispenseItemBehavior:
// Game::dispense_equipment, server/mobs/pickup.cpp) - the other heads too.
#include <algorithm>
#include <iterator>

#include "server/blocks/lit.hpp"
#include "server/game.hpp"
#include "server/mobs/sulfur_cube.hpp"
#include "server/records/criteria.hpp"
#include "server/redstone/redstone.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using namespace redstone;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace st = world::state;

namespace {

constexpr i32 kTriggerDuration = 4;  // DispenserBlock.TRIGGER_DURATION
// LevelEvent.SOUND_DISPENSER_DISPENSE, _FAIL, SOUND_DISPENSER_PROJECTILE_LAUNCH, PARTICLES_SHOOT_SMOKE
constexpr u32 kEventDispense = 1000, kEventFail = 1001, kEventLaunch = 1002, kEventSmoke = 2000;
constexpr u32 kEventRocket = 1004;      // SOUND_FIREWORK_SHOOT
constexpr u32 kEventWindCharge = 1051;  // SOUND_WIND_CHARGE_SHOOT
constexpr u32 kEventFireCharge = 1018;  // SOUND_BLAZE_FIREBALL
constexpr u32 kSlots = 9;

u32 dispenser_facing(BlockState s, const BlockInfo& info) { return kFacingOfSix[(s - info.first_state) / disp::kFacingStride]; }

// What each of gen::dispenser::kShoot* is, as an entity. (An arrow: by its item.)
u32 shot_type(u8 what, u32 item) {
    switch (what) {
        case gen::dispenser::kShootSnowball: return entity_type::kSnowball;
        case gen::dispenser::kShootEgg: return entity_type::kEgg;
        case gen::dispenser::kShootSplashPotion: return entity_type::kSplashPotion;
        case gen::dispenser::kShootLingeringPotion: return entity_type::kLingeringPotion;
        case gen::dispenser::kShootExperienceBottle: return entity_type::kExperienceBottle;
        case gen::dispenser::kShootFireCharge: return entity_type::kSmallFireball;
        default: return item == gen::item::kSpectralArrow ? entity_type::kSpectralArrow : entity_type::kArrow;
    }
}

// What a dispenser shoots `item` as (ProjectileDispenseBehavior), or null.
const gen::dispenser::Shot* dispenser_shot(u32 item) {
    for (const gen::dispenser::Shot& shot : gen::dispenser::kShots)
        if (shot.item == item) return &shot;
    return nullptr;
}

}  // namespace

// DispenserBlock.neighborChanged
void Game::dispenser_neighbor_changed(BlockState state, const BlockInfo& info, BlockPos pos) {
    const bool should = has_neighbour_signal(pos) || has_neighbour_signal({pos.x, pos.y + 1, pos.z});
    const bool triggered = (state - info.first_state) % 2 == 0;
    if (should && !triggered) {
        schedule_tick(pos, state, kTriggerDuration);
        set_block(pos, static_cast<BlockState>(state - 1), kUpdateClients);
    } else if (!should && triggered) {
        set_block(pos, static_cast<BlockState>(state + 1), kUpdateClients);
    }
}

// DefaultDispenseItemBehavior.spawnItem: out of the face, with a speed that is drawn.
void Game::dispenser_spawn_item(BlockPos pos, u32 facing, ItemStack stack) {
    // DispenserBlock.getDispensePosition: seven tenths of a block from the middle, along the face
    const double x = pos.x + 0.5 + 0.7 * world::kStepX[facing], z = pos.z + 0.5 + 0.7 * world::kStepZ[facing];
    const double y = pos.y + 0.5 + 0.7 * world::kStepY[facing] - (facing < world::kNorth ? 0.125 : 0.15625);
    const double pow = random_double() * 0.1 + 0.2;
    // RandomSource.triangle(mode, deviation): mode + deviation * (nextDouble() - nextDouble())
    const auto triangle = [&](double mode) { return mode + 0.0172275 * 6.0 * (random_double() - random_double()); };
    const double vx = triangle(world::kStepX[facing] * pow), vy = triangle(0.2), vz = triangle(world::kStepZ[facing] * pow);
    // ("new ItemEntity(level, spawnX, spawnY, spawnZ, itemStack)" and no setDefaultPickUpDelay: whoever stands there
    // has it in the same tick)
    spawn_item(std::move(stack), x, y, z, vx, vy, vz, 0, 0);
}

// "Projectile.spawnProjectileUsingShoot(projectileItem.asProjectile(level, position, stack, direction), level, stack, ...)":
// what `stack` - one of them - is in flight, made at `at` and shot along `towards` as hard and as wide as its DispenseConfig
// has it. For a dispenser, and for what hangs over a trial spawner's players. `pickup`: who may take an arrow (kPickup*). Its
// slot; kNone: it is nothing that flies here.
u32 Game::shoot_stack(const double at[3], const double towards[3], ItemStack stack, u8 pickup) {
    const gen::dispenser::Shot* const shot = dispenser_shot(stack.item());
    if (!shot) return kNone;
    // FireworkRocketItem.asProjectile: shot at an angle.
    if (shot->what == gen::dispenser::kShootRocket)
        return make_rocket(at, std::move(stack), kNone, true, towards, shot->power, shot->uncertainty);
    if (shot->what == gen::dispenser::kShootWindCharge)  // (server/entities/wind_charges.cpp)
        return shoot_wind_charge(at, towards, stack, shot->power, shot->uncertainty);
    // (FireChargeItem.asProjectile draws a way for its fireball, and Projectile.shoot another in its place, which is the one it
    // goes.)
    const u32 type = shot_type(shot->what, stack.item());
    const ItemStack one = stack;
    const u32 made = shoot_towards(type, at, towards, std::move(stack), shot->power, shot->uncertainty);
    if (shot->what == gen::dispenser::kShootArrow)
        make_arrow(type, made, {}, pickup, false);
    else
        spawned_of(made, one);  // applyOnProjectileSpawned(level, stack)
    return made;
}

// DispenserBlock / DropperBlock.dispenseFrom
void Game::dispense_from(BlockState state, const BlockInfo& info, BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (ref && (ref->data & kOpaqueBlockEntity)) return;
    const u32 id = ref ? ref->data : kNone;  // (one that is missing has nothing in it: block_entity_at)
    if (LIKELY(id != kNone) && has_loot_table(id) && !unpack_loot(id)) return;
    // DispenserBlockEntity.getRandomSlot: one of the stacks it holds, each as likely as the other.
    i32 slot = -1;
    u32 odds = 1;
    for (u32 i = 0; i < kSlots && LIKELY(id != kNone); ++i)
        if (!chests_[id].items[i].empty() && random_int(odds++) == 0) slot = static_cast<i32>(i);
    if (slot < 0) {
        if (info.kind != block_kind::kDropper) game_event(events::kBlockActivate, pos, kNone, state);  // (not DropperBlock's)
        return level_event(kEventFail, pos, 0);
    }
    const u32 facing = dispenser_facing(state, info);
    const BlockPos front = step(pos, facing);
    const auto dispensed = [&](bool ok) {  // playSound, playAnimation
        level_event(ok ? kEventDispense : kEventFail, pos, 0);
        level_event(kEventSmoke, pos, static_cast<i32>(facing));
    };
    const auto changed = [&] {
        world_.mark_dirty(pos.x, pos.z);
        container_changed(pos);
    };
    const auto take_one = [&] {
        ItemStack& s = chests_[id].items[slot];
        s.shrink(1);
        if (s.empty()) s = {};
    };
    if (info.kind == block_kind::kDropper) {
        // Into the container before it, if there is one - else out, as an item.
        ContainerView into;
        if (any_container_at(front, into,
                             true)) {  // HopperBlockEntity.getContainerAt: a block, or a cart, a boat that holds something
            ItemStack one = chests_[id].items[slot].with_count(1);
            add_item_to_container(kNone, into, one, world::opposite(facing));
            if (one.empty()) take_one();
        } else {
            dispenser_spawn_item(pos, facing, chests_[id].items[slot].with_count(1));
            take_one();
            dispensed(true);
        }
        return changed();
    }
    const u32 item = chests_[id].items[slot].item();
    namespace it = gen::item;
    // What is used on the block before it, or on who stands there. (By a copy, and only while the dispenser is still what it was:
    // what grows or hatches there may do anything.)
    ItemStack used = chests_[id].items[slot], remainder;
    if (const Dispensed how = dispense_use(pos, facing, used, remainder); how != Dispensed::kNotMine) {
        if (const world::BlockEntityRef* now = world_.block_entity(pos.x, pos.y, pos.z); !now || now->data != id) return;
        if (how == Dispensed::kDropped || how == Dispensed::kDroppedTwice) {
            dispenser_spawn_item(pos, facing, used.with_count(1));
            take_one();
            if (how == Dispensed::kDroppedTwice) dispensed(true);
        } else if (!remainder.empty()) {
            dispenser_remainder(id, static_cast<u32>(slot), pos, facing, std::move(remainder));
        } else {
            chests_[id].items[slot] = std::move(used);
        }
        dispensed(how != Dispensed::kFailed);
    } else if (item == it::kTnt) {  // a primed TNT at the foot of the block before it
        // "new PrimedTnt(level, x + 0.5, y, z + 0.5, null)", heard
        const bool lit = prime_tnt(front, 80, true, kNone, events::kEntityPlace);  // (that it may go off: dispense_use)
        if (lit) take_one();
        dispensed(lit);
    } else if (const gen::dispenser::Shot* const shot = dispenser_shot(item)) {
        // ProjectileDispenseBehavior.execute: ProjectileItem.asProjectile - an arrow that anybody may pick up, a
        // snowball, an egg, a bottle; nobody's - made seven tenths of a block from the middle along the face and a tenth up
        // (DispenseConfig.DEFAULT's positionFunction), and shot that way (Projectile.spawnProjectileUsingShoot).
        // Heard as a launch (playSound: level event 1002). A rocket has a place of its own, just outside the face
        // (FireworkRocketItem.createDispenseConfig, getEntityJustOutsideOfBlockPos), and is heard as itself.
        if (ents_.full()) return level_event(kEventFail, pos, 0);
        const double at[3] = {(pos.x + 0.5) + (0.7 * world::kStepX[facing] + 0.0),
                              (pos.y + 0.5) + (0.7 * world::kStepY[facing] + 0.1),
                              (pos.z + 0.5) + (0.7 * world::kStepZ[facing] + 0.0)};
        const double towards[3] = {static_cast<double>(world::kStepX[facing]), static_cast<double>(world::kStepY[facing]),
                                   static_cast<double>(world::kStepZ[facing])};
        // (...and a wind charge and a fire charge a whole block out: "getDispensePosition(source, 1.0, Vec3.ZERO)".)
        const bool rocket = shot->what == gen::dispenser::kShootRocket, wind = shot->what == gen::dispenser::kShootWindCharge;
        const bool fire = shot->what == gen::dispenser::kShootFireCharge;
        const double off = wind || fire ? 1.0 : 0.5000099999997474;
        const double outside[3] = {(pos.x + 0.5) + world::kStepX[facing] * off, (pos.y + 0.5) + world::kStepY[facing] * off,
                                   (pos.z + 0.5) + world::kStepZ[facing] * off};
        shoot_stack(rocket || wind || fire ? outside : at, towards, chests_[id].items[slot].with_count(1), kPickupAllowed);
        take_one();
        level_event(rocket ? kEventRocket : wind ? kEventWindCharge : fire ? kEventFireCharge : kEventLaunch, pos, 0);
        level_event(kEventSmoke, pos, static_cast<i32>(facing));
    } else if (item::is_shulker_box(item)) {
        // ShulkerBoxDispenseBehavior, an OptionalDispenseItemBehavior: the box is placed before it, or it clicks.
        // (The box it places is a block entity of the store the dispenser's stacks are in: by a copy.)
        ItemStack boxes = chests_[id].items[slot];
        const bool placed = dispense_shulker_box(pos, facing, boxes);
        chests_[id].items[slot] = std::move(boxes);
        dispensed(placed);
    } else if (item == it::kBucket) {  // the fluid before it is taken up; the full bucket stays in it, or falls out
        const BlockState target = world_.block(front.x, front.y, front.z);
        const u32 filled = pickup_block(front, target, false);
        if (filled == 0) {
            dispenser_spawn_item(pos, facing, chests_[id].items[slot].with_count(1));
            take_one();
        } else {
            game_event(events::kFluidPickup, front);
            dispenser_remainder(id, static_cast<u32>(slot), pos, facing, ItemStack(filled, 1));
        }
        dispensed(true);
    } else if (item == it::kGlassBottle) {
        ItemStack filled;
        const bool fills = dispense_bottle(front, filled);
        if (fills) {
            game_event(events::kFluidPickup, pos);  // (takeLiquid: at the dispenser, not at what it takes)
            dispenser_remainder(id, static_cast<u32>(slot), pos, facing, std::move(filled));
        } else {  // "return super.execute(source, dispensed)", with its success as it was set: false
            dispenser_spawn_item(pos, facing, chests_[id].items[slot].with_count(1));
            take_one();
        }
        dispensed(fills);
    } else if (item == it::kPotion) {
        const ItemStack held = chests_[id].items[slot];
        if (dispense_potion(pos, front, held)) {
            dispenser_remainder(id, static_cast<u32>(slot), pos, facing, ItemStack(it::kGlassBottle, 1));
        } else {  // "defaultDispenseItemBehavior.dispense(source, dispensed)": which is heard and seen itself, and then this is
            dispenser_spawn_item(pos, facing, held.with_count(1));
            take_one();
            dispensed(true);
        }
        dispensed(true);
    } else if (item == it::kFlintAndSteel) {
        // FlintAndSteelDispenseItemBehavior: a sulfur cube with TNT in it is lit; else there is a fire in the block before it,
        // where one can be; else what stands there is lit - a candle, a cake's - or goes off (TNT). It wears by one whatever came
        // of it: with nothing to light it has still "succeeded": its one failure is a TNT that may not go off (tnt_explodes).
        const BlockState target = state_for_client(front);
        bool lit = true;
        if (SulfurCubeCode::light(*this, front)) {
        } else if (fire_can_be_placed_at(front, facing)) {  // ("canBePlacedAt(level, targetPos, facing)": up and down too)
            set_block(front, fire_state(front));
            game_event(events::kBlockPlace, front);
        } else if (lit::campfire_can_be(target) || lit::candle_can_be(target)) {  // "setBlockAndUpdate(.., LIT, true)"
            set_block(front, lit::with(target, true));
            game_event(events::kBlockChange, front);
        } else if (world::block_info_of(target).kind == block_kind::kTnt) {
            lit = prime_tnt(front, 80, true);
            if (lit) remove_block(front);
        }
        if (lit) wear_stack(chests_[id].items[slot], 1);
        dispensed(lit);
    } else if (item == it::kArmorStand) {
        const ItemStack held = chests_[id].items[slot];
        if (dispense_armor_stand(front, facing, held)) take_one();
        dispensed(true);
    } else if (item == it::kCarvedPumpkin || item == it::kWitherSkeletonSkull) {
        // Two OptionalDispenseItemBehaviors: the head of a golem or of a wither that lacks nothing else
        // (server/blocks/golems.cpp), or "setSuccess(EquipmentDispenseItemBehavior.dispenseEquipment(source, dispensed))" - on
        // somebody's head, and where nobody can wear it, it stays in here with the click.
        const ItemStack held = chests_[id].items[slot];
        const bool gone =
            dispense_head(front, item, facing) || (held.equip_slot() != gen::kNoEquipSlot && dispense_equipment(front, held));
        if (gone) take_one();
        dispensed(gone);
    } else if (const u32 kind = chests_[id].items[slot].info().kind;
               kind == gen::item_kind::kBoat || kind == gen::item_kind::kMinecart) {
        // BoatDispenseItemBehavior, MinecartDispenseItemBehavior: it stands before it, on water, on a rail - or, where it cannot,
        // is dropped by "defaultDispenseItemBehavior.dispense(source, dispensed)", which is heard and seen itself, and then this
        // is.
        const ItemStack held = chests_[id].items[slot].with_count(1);
        if (!dispenser_may_use(held)) return level_event(kEventFail, pos, 0);  // (what it is called, its data: the boat's then)
        if (!(kind == gen::item_kind::kBoat ? dispense_boat(pos, facing, held) : dispense_minecart(pos, facing, held))) {
            dispenser_spawn_item(pos, facing, held);
            dispensed(true);
        }
        take_one();
        dispensed(true);
    } else if (item == it::kChest) {
        // An OptionalDispenseItemBehavior: onto a tame donkey, mule or llama before it that has none ("setSuccess(true)"); else
        // "super.execute(source, dispensed)": it is dropped - and nobody ever says that this was no success, which it begins
        // with.
        if (!dispense_chest(front)) dispenser_spawn_item(pos, facing, chests_[id].items[slot].with_count(1));
        take_one();
        dispensed(true);
    } else if (!std::binary_search(std::begin(gen::dispenser::kSpecial), std::end(gen::dispenser::kSpecial),
                                   static_cast<u16>(item))) {
        // DispenserBlock.getDefaultDispenseMethod, of what has no behaviour of its own: what is worn is put on who
        // stands before it and can wear it (EquipmentDispenseItemBehavior: "dispenseEquipment(source, dispensed) ?
        // dispensed : super.execute(source, dispensed)"), and what is not, or fits nobody there, is dropped. (Its
        // other two - what a sulfur cube swallows, a spawn egg - are dispense_use's: here is what no cube took, and an
        // egg that names nobody.)
        const ItemStack held = chests_[id].items[slot];
        if (held.equip_slot() == gen::kNoEquipSlot || !dispense_equipment(front, held))
            dispenser_spawn_item(pos, facing, held.with_count(1));
        take_one();
        dispensed(true);
    } else {
        // A behaviour that is not ported: nothing leaves it.
        return level_event(kEventFail, pos, 0);
    }
    changed();
}

// DefaultDispenseItemBehavior.consumeWithRemainder: one of the stack in `slot` is used up, and what is left of it - a bucket that
// is full, a bottle that is empty - takes its place, or is put with the others (addToInventoryOrDispense), or falls out, which is
// heard and seen by itself.
void Game::dispenser_remainder(u32 id, u32 slot, BlockPos pos, u32 facing, ItemStack remainder) {
    ItemStack& s = chests_[id].items[slot];
    s.shrink(1);
    if (s.empty()) {
        s = std::move(remainder);
        return;
    }
    if (dispenser_insert(id, remainder)) return;
    dispenser_spawn_item(pos, facing, std::move(remainder));
    level_event(kEventDispense, pos, 0);
    level_event(kEventSmoke, pos, static_cast<i32>(facing));
}

// DispenserBlockEntity.insertItem: onto the same thing, or into the first empty slot. True: all of it went in.
bool Game::dispenser_insert(u32 id, ItemStack& stack) {
    for (u32 i = 0; i < kSlots && !stack.empty(); ++i) {
        ItemStack& target = chests_[id].items[i];
        if (!target.empty() && !item::same_item_same_components(stack, target)) continue;
        const i32 room = static_cast<i32>(std::min<u32>(99, stack.max_stack())) - static_cast<i32>(target.count());
        const i32 moved = std::min(static_cast<i32>(stack.count()), room);
        if (moved <= 0) continue;
        if (target.empty())
            target = stack.with_count(static_cast<u32>(moved));
        else
            target.grow(static_cast<u32>(moved));
        stack.shrink(static_cast<u32>(moved));
    }
    return stack.empty();
}

// ---------------------------------------------------------------------------- the crafter
//
// CrafterBlock, CrafterBlockEntity. Its nine stacks are a grid: a signal that arrives makes, four ticks later, what
// they make - one of each is used up - and sends it out of its front as a dropper would, into the container there
// or onto the ground; what an ingredient leaves behind (a bucket) follows it out. A slot can be shut: nothing is put
// into it, and a comparator counts it as full.

namespace {

namespace crafter = props::crafter;
constexpr i32 kCraftingTickDelay = 4;  // CrafterBlock.CRAFTING_TICK_DELAY
constexpr u8 kMaxCraftingTicks = 6;    // CrafterBlock.MAX_CRAFTING_TICKS: how long it shows that it made something
constexpr u32 kEventCraft = 1049, kEventCraftFail = 1050,
              kEventWhiteSmoke = 2010;  // LevelEvent.SOUND_CRAFTER_CRAFT, _FAIL, PARTICLES_SHOOT_WHITE_SMOKE
constexpr u32 kGrid = 9;
// FrontAndTop.front(), by `orientation`: down_east .. down_west, up_east .. up_west, west_up, east_up, north_up, south_up
constexpr u8 kFrontOfOrientation[12] = {world::kDown, world::kDown, world::kDown, world::kDown, world::kUp,    world::kUp,
                                        world::kUp,   world::kUp,   world::kWest, world::kEast, world::kNorth, world::kSouth};
bool crafter_triggered(BlockState s, const BlockInfo& info) { return (s - info.first_state) % 2 == 0; }
u32 crafter_front(BlockState s, const BlockInfo& info) {
    return kFrontOfOrientation[(s - info.first_state) / crafter::kOrientationStride % 12];
}
// The number (server/records/recipe_book.hpp) of the recipe that item::craft names by its row.
RecipeNumber crafted_recipe(u32 row) { return recipe_number(item::RecipeTable::kCrafting, row); }

}  // namespace

// CrafterBlock.getStateForPlacement: its front to its placer; its top by where the placer looks, of one that
// faces up or down. Held at once where a signal is.
BlockState Game::crafter_for_placement(u32 pi, const BlockInfo& block, BlockPos at) const {
    u32 dirs[6];
    nearest_looking_directions(pi, dirs);
    const u32 front = world::opposite(dirs[0]);
    const u32 looks = horizontal_direction(ents_.yaw[pi]);
    u32 orientation;
    if (front < world::kNorth) {
        static constexpr u8 kOfTop[6] = {0, 0, 1,
                                         2, 3, 0};  // (east, north, south, west - by Direction: north, south, west, east)
        const u32 top = front == world::kDown ? world::opposite(looks) : looks;
        orientation = (front == world::kDown ? 0 : 4) + kOfTop[top];
    } else {
        static constexpr u8 kOfFront[6] = {0, 0, 10, 11, 8, 9};
        orientation = kOfFront[front];
    }
    return static_cast<BlockState>(block.first_state + crafter::kCraftingStride + orientation * crafter::kOrientationStride +
                                   (has_neighbour_signal(at) ? 0 : 1));
}

// CrafterBlock.neighborChanged: a signal that arrives holds it and asks for the tick that crafts; one that goes
// lets it go.
void Game::crafter_neighbor_changed(BlockState state, const BlockInfo& info, BlockPos pos) {
    const bool should = has_neighbour_signal(pos), triggered = crafter_triggered(state, info);
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    Chest* be = ref && !(ref->data & kOpaqueBlockEntity) ? &chests_[ref->data] : nullptr;
    if (should && !triggered) {
        schedule_tick(pos, state, kCraftingTickDelay);
        set_block(pos, static_cast<BlockState>(state - 1), kUpdateClients);
        if (be) be->triggered = true;
    } else if (!should && triggered) {
        const u32 off = state - info.first_state;
        set_block(pos, static_cast<BlockState>(info.first_state + crafter::kCraftingStride + off % crafter::kCraftingStride + 1),
                  kUpdateClients);
        if (be) be->triggered = false;
    }
}

// CrafterBlock.dispenseItem: into the container before it - one by one into a crafter - and the rest onto the ground, which
// whoever is within eight blocks of it is told of: by what recipe (`recipe`: item::craft's), and what lies in its grid, of which
// nothing is used up yet.
void Game::crafter_dispense_item(u32 id, BlockPos pos, u32 front, ItemStack stack, u32 recipe) {
    ContainerView into;
    if (any_container_at(step(pos, front), into, true)) {
        if (into.kind == block_kind::kCrafter) {
            while (!stack.empty()) {
                ItemStack one = stack.with_count(1);
                add_item_to_container(kNone, into, one, world::opposite(front));
                if (!one.empty()) break;
                stack.shrink(1);
            }
        } else {
            while (!stack.empty()) {
                const u32 before = stack.count();
                add_item_to_container(kNone, into, stack, world::opposite(front));
                if (stack.count() == before) break;
            }
        }
    }
    if (stack.empty()) return;
    dispenser_spawn_item(pos, front, std::move(stack));
    // "level.getEntitiesOfClass(ServerPlayer.class, AABB.ofSize(centerPos, 17.0, 17.0, 17.0))"
    const double x = pos.x + 0.5, y = pos.y + 0.5, z = pos.z + 0.5;
    players_in({{x - 8.5, y - 8.5, z - 8.5}, {x + 8.5, y + 8.5, z + 8.5}}, [&](u32 pi) {
        if (UNLIKELY(Criteria::heard(*this, pi, trigger::kCrafterRecipeCrafted)))
            Criteria::crafter_recipe_crafted(*this, pi, crafted_recipe(recipe), {chests_[id].items, kGrid});
    });
    level_event(kEventCraft, pos, 0);
    level_event(kEventWhiteSmoke, pos, static_cast<i32>(front));
}

// CrafterBlock.dispenseFrom (its tick)
void Game::crafter_dispense(BlockState state, const BlockInfo& info, BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (UNLIKELY(!ref)) return level_event(kEventCraftFail, pos, 0);  // (one that is missing has nothing in it: block_entity_at)
    if (ref->data & kOpaqueBlockEntity) return;
    const u32 id = ref->data;
    if (has_loot_table(id) && !unpack_loot(id)) return;
    // (Where a grid is held against thousands of a pack's recipes the crafters pay for it out of the dispensers' purse, and one
    // that finds it empty clicks: Menu::looked.)
    if (UNLIKELY(crafters_look_long_) && !dispensers_may(0)) return level_event(kEventCraftFail, pos, 0);
    u32 recipe = item::kNoRecipe;
    const u64 before = item::recipe_steps;
    ItemStack result = item::craft(chests_[id].items, 3, 3, &menu_world_, &recipe);
    if (const u64 steps = item::recipe_steps - before; UNLIKELY(steps >= Menu::kLongLook)) {
        crafters_look_long_ = true;
        dispensed_bytes_ += steps * Menu::kLookStep;
    }
    // (Where the crafters of a dimension have made more maps of late than there are to be - MapThrottle - one is as a grid
    // that makes nothing: it clicks, and all that lies in it is there for the next time.)
    if (result.empty() || (makes_map(result) && !crafter_maps_.take(tick_, MapThrottle::kWorld)))
        return level_event(kEventCraftFail, pos, 0);
    chests_[id].crafting = kMaxCraftingTicks;
    set_block(pos, static_cast<BlockState>(info.first_state + (state - info.first_state) % crafter::kCraftingStride),
              kUpdateClients);
    const u32 front = crafter_front(state, info);
    map_crafted(result);  // "results.onCraftedBySystem(level)": a map that was made larger becomes that map
    crafter_dispense_item(id, pos, front, std::move(result), recipe);
    // pickedRecipe.getRemainingItems(craftInput): what the ingredients leave, before any of them is used up (a banner
    // copied, a book copied, a bucket), out after the result
    ItemStack remainder[kGrid];
    item::remaining(chests_[id].items, 3, 3, recipe, remainder);
    for (ItemStack& left : remainder)
        if (!left.empty()) crafter_dispense_item(id, pos, front, std::move(left), recipe);
    for (u32 i = 0; i < kGrid; ++i) {
        ItemStack& in = chests_[id].items[i];
        if (in.empty()) continue;
        in.shrink(1);
        if (in.empty()) in = {};
    }
    world_.mark_dirty(pos.x, pos.z);
    container_changed(pos);
}

// CrafterBlockEntity.serverTick, of each in the order they were made: it shows that it made something for six ticks.
void Game::tick_crafters() {
    const usize n = crafter_order_.size();
    bool gone = false;
    for (usize i = 0; i < n; ++i) {
        const u32 id = crafter_order_[i];
        if (id == kNone) {
            gone = true;
            continue;
        }
        // "int craftingTicksRemaining = entity.craftingTicksRemaining - 1; if (craftingTicksRemaining < 0) return": what is
        // nought stays that, and so does what a tag said below it - but for the least int, which is the largest then.
        const i32 left = java_sub(chests_[id].crafting, 1);
        if (LIKELY(left < 0)) continue;
        const BlockPos pos{chests_[id].x, chests_[id].y, chests_[id].z};
        const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
        if (UNLIKELY(!chunk || !chunk->ticking || !in_border(pos))) continue;
        world_.mark_dirty(pos.x, pos.z);
        if ((chests_[id].crafting = left) != 0) continue;
        const BlockState state = world_.block(pos.x, pos.y, pos.z);
        const BlockInfo& info = world::block_info_of(state);
        if (info.kind != block_kind::kCrafter) continue;
        set_block(pos, static_cast<BlockState>(info.first_state + crafter::kCraftingStride +
                                               (state - info.first_state) % crafter::kCraftingStride));
    }
    if (gone) {
        usize kept = 0;
        for (const u32 id : crafter_order_)
            if (id != kNone) crafter_order_[kept++] = id;
        crafter_order_.resize(kept);
    }
}

// handleContainerSlotStateChanged -> CrafterBlockEntity.setSlotState: an empty slot of the crafter that is open is
// shut, or opened.
void Game::on_container_slot_state(u32 pi, const sb::ContainerSlotStateChanged& s) {
    Player& p = players_[pi];
    if (p.spectator() || s.container_id != p.menu.container_id() || !p.menu.crafter()) return;
    Chest& be = chests_[p.open_data[0]];
    if (s.slot >= kGrid || !be.items[s.slot].empty()) return;  // slotCanBeDisabled
    be.disabled = static_cast<u16>(s.enabled ? be.disabled & ~(1u << s.slot) : be.disabled | (1u << s.slot));
    world_.mark_dirty(be.x, be.z);
    container_changed({be.x, be.y, be.z});
}

}  // namespace server
