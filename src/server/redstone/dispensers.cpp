// SPDX-License-Identifier: GPL-3.0-or-later
// The dropper and the dispenser. Ports of (26.4):
//   DispenserBlock (neighborChanged, tick, dispenseFrom, getDispenseMethods, getStateForPlacement, getDispensePosition),
//   DropperBlock.getDispenseMethods, DispenserBlockEntity (getRandomSlot, insertItem)
//   DispenseBehavior (dispense, consumeWithRemainder, addToInventoryOrDispense, what is heard and seen of one),
//   DropItemDispenseBehavior.spawnItem, ShootProjectileDispenseBehavior.playSuccessSound
//
// Their nine stacks are a Chest's (Game::chests_); a signal that arrives - at the block, or at the one
// over it - sets them off four ticks later (a scheduled tick), and they stay `triggered` until it leaves.
//
// What comes of the stack that is drawn is data: its component `dispense_behavior` names a list of behaviours, or is one
// (item/dispense_behavior.hpp), which are tried one after another until one does something, or says that nothing more is to be
// tried; a dropper has a list of its own, whatever lies in it. The lists are gen::dispense::kLists, the jar's or a data pack's
// (server/packs/read/dispense.cpp); what each behaviour does is server/redstone/dispense_items.cpp. docs/conventions/redstone.md,
// "What a dispenser does", has all of them.
#include <algorithm>
#include <iterator>

#include "server/game.hpp"
#include "server/records/criteria.hpp"
#include "server/redstone/dispense.hpp"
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
namespace gd = proto::gen::dispense;

namespace {

constexpr i32 kTriggerDuration = 4;  // DispenserBlock.TRIGGER_DURATION
// LevelEvent.SOUND_DISPENSER_DISPENSE, _FAIL, PARTICLES_SHOOT_SMOKE
constexpr u32 kEventDispense = 1000, kEventFail = 1001, kEventSmoke = 2000;
constexpr u32 kSlots = 9;

u32 dispenser_facing(BlockState s, const BlockInfo& info) { return kFacingOfSix[(s - info.first_state) / disp::kFacingStride]; }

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

// DropItemDispenseBehavior.spawnItem: out of the face, with a speed that is drawn.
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

// DispenserBlock.dispenseFrom, DropperBlock's too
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
        level_event(kEventFail, pos, 0);
        return game_event(events::kBlockActivate, pos, kNone, state);
    }
    const u32 facing = dispenser_facing(state, info);
    Dispensing d{pos, step(pos, facing), facing, id, static_cast<u32>(slot), chests_[id].items[slot]};
    // getDispenseMethods: a dropper's own list; the stack's component, and of one that has none nothing. (An item that a feature
    // of the world leaves out is dropped: there is none of those here.)
    if (info.kind == block_kind::kDropper) {
        dispense(d, gd::kLists[reg::dispense_behavior::kDropper]);
    } else {
        const item::DispensedBy by = item::dispense_behavior_of(d.stack);
        if (by.state == item::DispensedBy::kEntry && by.entry < gd::kLists.size()) {
            dispense(d, gd::kLists[by.entry]);
        } else {
            std::vector<item::DispenseBehavior> own;
            if (by.state == item::DispensedBy::kList && !by.behaviors(own)) own.clear();
            dispense(d, std::span<const item::DispenseBehavior>(own));
        }
    }
    // "blockEntity.setItem(slot, ...)": what is left of it - where that dispenser still is (what grew, hatched or went off before
    // it may have done anything).
    if (!dispenser_there(d)) return;
    if (d.stack.empty()) d.stack = {};
    chests_[id].items[slot] = std::move(d.stack);
    world_.mark_dirty(pos.x, pos.z);
    container_changed(pos);
}

bool Game::dispenser_there(const Dispensing& d) const {
    const world::BlockEntityRef* now = world_.block_entity(d.pos.x, d.pos.y, d.pos.z);
    return now && now->data == d.chest;
}

// DispenseBehavior.dispense(behaviors, source, dispensed), of an entry of the registry; and of a list that a stack has.
void Game::dispense(Dispensing& d, const gd::List& list) {
    for (u32 i = 0; i < list.count; ++i)
        if (dispensed(d, gd::kBehaviors[list.first + i], nullptr)) return;
    not_dispensed(d);
}
void Game::dispense(Dispensing& d, std::span<const item::DispenseBehavior> own) {
    for (const item::DispenseBehavior& its : own) {
        const item::Sound sound = its.sound();
        if (dispensed(d, dispense_row(its), its.has_sound() ? &sound : nullptr)) return;
    }
    not_dispensed(d);
}

// Nothing did anything: it clicks (playDefaultFailureSound, playDefaultAnimation).
void Game::not_dispensed(const Dispensing& d) {
    level_event(kEventFail, d.pos, 0);
    level_event(kEventSmoke, d.pos, static_cast<i32>(d.facing));
}

// One of them. True: it was the last to be tried - "result.shouldStop()": playAnimation, then playSuccessSound or
// playFailureSound, which are the behaviour's. `sound`: a sound that a stack has said, in the place of the row's.
bool Game::dispensed(Dispensing& d, const gd::Behavior& does, const item::Sound* sound) {
    const Dispensed came = dispense_one(d, does);
    if (came == Dispensed::kFailed) return false;
    const auto type = static_cast<item::Dispense>(does.type);
    if (type == item::Dispense::kInsertIntoContainer) return true;  // (its three are empty: nothing is heard or seen)
    level_event(kEventSmoke, d.pos, static_cast<i32>(d.facing));
    if (came == Dispensed::kStopped) return level_event(kEventFail, d.pos, 0), true;
    // Out of the middle of its face: "Vec3.atCenterOf(pos).relative(direction, 0.5)"
    const double x = (d.pos.x + 0.5) + 0.5 * world::kStepX[d.facing], y = (d.pos.y + 0.5) + 0.5 * world::kStepY[d.facing],
                 z = (d.pos.z + 0.5) + 0.5 * world::kStepZ[d.facing];
    constexpr u32 kBlocks = cb::Sound::kSourceBlocks;
    switch (type) {
        case item::Dispense::kFillBottle: play_sound(gen::sound::kItemBottleFill, kBlocks, x, y, z, 1.0f, 1.0f); break;
        case item::Dispense::kIgnite: lighter_sound(d.front, false, kBlocks); break;  // FlintAndSteelItem.playSound
        case item::Dispense::kShootProjectile: {
            if (!sound && does.sound == gd::kNoSound) {  // DEFAULT_SOUND
                play_sound(gen::sound::kBlockDispenserLaunch, kBlocks, x, y, z, 1.0f, 1.2f);
                break;
            }
            const packs::Draws draws = provider_draws();
            const float volume = dispense_drawn(does.volume, draws), pitch = dispense_drawn(does.pitch, draws);
            if (sound)
                play_sound(*sound, kNone, kBlocks, x, y, z, volume, pitch);
            else
                play_sound(does.sound, kBlocks, x, y, z, volume, pitch);
            break;
        }
        default: level_event(kEventDispense, d.pos, 0); break;
    }
    return true;
}

// DispenseBehavior.consumeWithRemainder: one of the stack is used up, and what is left of it - a bucket that
// is full, a bottle that is empty - takes its place, or is put with the others (addToInventoryOrDispense), or falls out, which is
// heard and seen by itself.
void Game::dispenser_remainder(Dispensing& d, ItemStack remainder) {
    d.stack.shrink(1);
    if (d.stack.empty()) {
        d.stack = std::move(remainder);
        return;
    }
    if (!dispenser_there(d)) return;
    // (The stack in the slot is the one in hand: what goes in goes beside it as it is now.)
    ItemStack& s = chests_[d.chest].items[d.slot];
    s = d.stack;
    const bool all = dispenser_insert(d.chest, remainder);
    d.stack = s;
    if (all) return;
    dispenser_spawn_item(d.pos, d.facing, std::move(remainder));
    level_event(kEventDispense, d.pos, 0);
    level_event(kEventSmoke, d.pos, static_cast<i32>(d.facing));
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
    const u32 looks = placer_looks(pi);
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
    if (any_container_at(step(pos, front), into)) {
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
