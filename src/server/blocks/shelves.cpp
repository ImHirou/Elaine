// SPDX-License-Identifier: GPL-3.0-or-later
// Shelves: three stacks that are seen. Ports of (26.3), each function naming the method it follows:
//   ShelfBlock (getStateForPlacement, neighborChanged, onPlace, affectNeighborsAfterRemoval, useItemOn,
//   swapSingleItem, swapHotbar, getAnalogOutputSignal), ShelfBlockEntity (getUpdateTag, swapItemNoUpdate, setChanged)
//   SideChainPartBlock and its Neighbors (getAllBlocksConnectedTo, updateSelfAndNeighborsOnPoweringUp,
//   updateNeighborsAfterPoweringDown, setPart), SideChainPart
//   SelectableSlotContainer (getHitSlot)
//
// A click on its front swaps the stack in the main hand with the third of the shelf it hits. Under a signal a
// shelf is `powered` and joins the powered shelves beside it that face its way - three in a row at most
// (`side_chain`) - and a click swaps the whole row with the right end of the hotbar instead.
//
// The stacks are a Chest's (chest_kind): what a hopper reads and fills, what spills when the block goes, what
// is written with the chunk. Beside them the kept tag holds `align_items_to_bottom` where it is true - nothing
// in the game sets it, a tag does - and the block entity's components. What a client is shown is the block
// entity's update tag, which lies with its chunk and follows every change (container_changed).
//
#include <cmath>

#include "item/codec.hpp"
#include "item/using.hpp"
#include "nbt/nbt.hpp"
#include "server/game.hpp"
#include "server/redstone/redstone.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using namespace redstone;
using world::BlockInfo;
using world::BlockState;

namespace {

// ---- ShelfBlock's state: facing (north, south, west, east), powered, side_chain, waterlogged (props::shelf).
namespace shelf = props::shelf;
// SideChainPart, in the order of its constants - which is the order of the property's values.
enum Part : u32 { kUnconnected, kRight, kCenter, kLeft };
constexpr u32 kNoPart = ~0u;        // SideChainPartBlock.EmptyNeighbor
constexpr u32 kMaxChainLength = 3;  // ShelfBlock.getMaxChainLength

u32 shelf_facing(BlockState s, const BlockInfo& info) { return world::kNorth + (s - info.first_state) / shelf::kFacingStride; }
bool shelf_powered(BlockState s, const BlockInfo& info) { return (s - info.first_state) / shelf::kPoweredStride % 2 == 0; }
u32 shelf_part(BlockState s, const BlockInfo& info) { return (s - info.first_state) / shelf::kSideChainStride % 4; }
BlockState with_part(BlockState s, const BlockInfo& info, u32 part) {
    return static_cast<BlockState>(s + (static_cast<i32>(part) - static_cast<i32>(shelf_part(s, info))) *
                                           static_cast<i32>(shelf::kSideChainStride));
}

// SideChainPart.whenConnectedToTheRight / whenConnectedToTheLeft / whenDisconnectedFromTheRight /
// whenDisconnectedFromTheLeft: the left end of a row is the part that is joined to its right.
constexpr u8 kConnectedRight[4] = {kLeft, kCenter, kCenter, kLeft};
constexpr u8 kConnectedLeft[4] = {kRight, kRight, kCenter, kCenter};
constexpr u8 kDisconnectedRight[4] = {kUnconnected, kRight, kRight, kUnconnected};
constexpr u8 kDisconnectedLeft[4] = {kUnconnected, kUnconnected, kLeft, kLeft};

// ShelfBlock.isConnectable: one of #wooden_shelves that is powered. (What is no shelf has no row to be in.)
bool connectable(BlockState s, const BlockInfo& info) {
    return info.kind == block_kind::kShelf && world::is(s, world::tag::block::kWoodenShelves) && shelf_powered(s, info);
}

// SelectableSlotContainer.getHitSlot, of one row of three: the third of the front that was hit, counted from the
// left of who looks at it - or none, for a click on another face.
bool hit_slot(const sb::UseItemOn& u, u32 facing, u32& slot) {
    if (u.direction != facing) return false;
    // ("hitResult.getLocation().subtract(hitBlockPos)", with the block before the face: floats that became doubles.)
    const BlockPos before = step(u.pos, u.direction);
    const double x = (static_cast<double>(u.pos.x) + static_cast<double>(u.cursor_x)) - static_cast<double>(before.x);
    const double z = (static_cast<double>(u.pos.z) + static_cast<double>(u.cursor_z)) - static_cast<double>(before.z);
    const float along = facing == world::kNorth   ? static_cast<float>(1.0 - x)
                        : facing == world::kSouth ? static_cast<float>(x)
                        : facing == world::kWest  ? static_cast<float>(z)
                                                  : static_cast<float>(1.0 - z);
    // getSection(coordinate, 3)
    const float pixel = along * 16.0f, size = 16.0f / 3.0f;
    slot = static_cast<u32>(std::clamp(static_cast<i32>(std::floor(pixel / size)), 0, 2));
    return true;
}

}  // namespace

// ShelfBlock.getStateForPlacement: its back to its placer, powered under a signal, wet in a source of water.
BlockState Game::shelf_for_placement(u32 pi, const BlockInfo& block, BlockPos at) const {
    const u32 facing = world::opposite(horizontal_direction(ents_.yaw[pi]));
    return static_cast<BlockState>(block.first_state + (facing - world::kNorth) * shelf::kFacingStride +
                                   (has_neighbour_signal(at) ? 0 : shelf::kPoweredStride) +
                                   (world::holds_water_source(state_for_client(at)) ? 0 : shelf::kWaterloggedStride));
}

// ShelfBlock.neighborChanged: powered while a signal arrives - heard - and a shelf that loses it leaves its row.
void Game::shelf_neighbor_changed(BlockState state, const BlockInfo& info, BlockPos pos) {
    const bool signal = has_neighbour_signal(pos);
    if (shelf_powered(state, info) == signal) return;
    BlockState now = static_cast<BlockState>(signal ? state - shelf::kPoweredStride : state + shelf::kPoweredStride);
    if (!signal) now = with_part(now, info, kUnconnected);
    set_block(pos, now);
    play_sound(signal ? gen::sound::kBlockShelfActivate : gen::sound::kBlockShelfDeactivate, cb::Sound::kSourceBlocks,
               pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
    game_event(signal ? events::kBlockActivate : events::kBlockDeactivate, pos, kNone, now);
}

// SideChainPartBlock.setPart
void Game::shelf_set_part(BlockPos pos, u32 part) {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    const BlockInfo& info = world::block_info_of(state);
    if (info.kind != block_kind::kShelf || shelf_part(state, info) == part) return;
    set_block(pos, with_part(state, info, part));
}

// SideChainPartBlock.getAllBlocksConnectedTo: the row the shelf at `pos` is in, from its left end - the shelves
// beside it that face its way, are powered and are joined towards it. (Three by the rules; five at most where a
// command set parts no rule would.) 0: no powered shelf is there.
u32 Game::shelf_connected(BlockPos pos, BlockPos out[5]) const {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    const BlockInfo& info = world::block_info_of(state);
    if (!connectable(state, info)) return 0;
    const u32 facing = shelf_facing(state, info);
    // Neighbors.createNewNeighbor: a shelf that is connectable and faces the same way, or nothing.
    const auto part_at = [&](BlockPos at) {
        const BlockState s = world_.block(at.x, at.y, at.z);
        const BlockInfo& i = world::block_info_of(s);
        return connectable(s, i) && shelf_facing(s, i) == facing ? shelf_part(s, i) : kNoPart;
    };
    // addBlocksConnectingTowards: a step at a time, taking what is joined towards that end ("isConnectionTowards":
    // a middle, or that end itself), until a place that is no middle.
    BlockPos side[2][kMaxChainLength - 1];
    u32 count[2] = {0, 0};
    for (u32 which = 0; which < 2; ++which) {  // left (Direction.getClockWise of its facing), then right
        const u32 dir = which == 0 ? clockwise(facing) : counter_clockwise(facing);
        const u32 end = which == 0 ? kLeft : kRight;
        BlockPos at = pos;
        for (u32 steps = 1; steps < kMaxChainLength; ++steps) {
            at = step(at, dir);
            const u32 part = part_at(at);
            if (part == kCenter || part == end) side[which][count[which]++] = at;
            if (part != kCenter) break;  // (isUnconnectableOrChainEnd)
        }
    }
    u32 n = 0;
    for (u32 i = count[0]; i > 0; --i) out[n++] = side[0][i - 1];  // ("results::addFirst")
    out[n++] = pos;
    for (u32 i = 0; i < count[1]; ++i) out[n++] = side[1][i];
    return n;
}

// ShelfBlock.onPlace - of every change of its state, not of a new block alone. Powered:
// SideChainPartBlock.updateSelfAndNeighborsOnPoweringUp - it joins the row on its left, then the one on its right,
// each if the whole is three shelves at most - unless the change is a neighbour's joining or leaving it. Not
// powered: updateNeighborsAfterPoweringDown.
void Game::shelf_placed(BlockState state, const BlockInfo& info, BlockPos pos, BlockState old) {
    const u32 facing = shelf_facing(state, info);
    const BlockPos left = step(pos, clockwise(facing)), right = step(pos, counter_clockwise(facing));
    const auto part_at = [&](BlockPos at) {
        const BlockState s = world_.block(at.x, at.y, at.z);
        const BlockInfo& i = world::block_info_of(s);
        return connectable(s, i) && shelf_facing(s, i) == facing ? shelf_part(s, i) : kNoPart;
    };
    if (!shelf_powered(state, info)) {
        if (const u32 part = part_at(left); part != kNoPart) shelf_set_part(left, kDisconnectedRight[part]);
        if (const u32 part = part_at(right); part != kNoPart) shelf_set_part(right, kDisconnectedLeft[part]);
        return;
    }
    // isBeingUpdatedByNeighbor
    const BlockInfo& was = world::block_info_of(old);
    if (shelf_part(state, info) != kUnconnected || (connectable(old, was) && shelf_part(old, was) != kUnconnected)) return;
    const u32 left_part = part_at(left), right_part = part_at(right);
    BlockPos row[5];
    const u32 on_left = left_part != kNoPart ? shelf_connected(left, row) : 0;
    const u32 on_right = right_part != kNoPart ? shelf_connected(right, row) : 0;
    u32 length = 1, self = kUnconnected;
    if (on_left > 0 && length + on_left <= kMaxChainLength) {  // canConnect
        self = kConnectedLeft[self];
        shelf_set_part(left, kConnectedRight[left_part]);
        length += on_left;
    }
    if (on_right > 0 && length + on_right <= kMaxChainLength) {
        self = kConnectedRight[self];
        shelf_set_part(right, kConnectedLeft[right_part]);
    }
    shelf_set_part(pos, self);
}

// ShelfBlock.affectNeighborsAfterRemoval, after the comparators: updateNeighborsAfterPoweringDown - the shelves
// that were beside it are joined to it no more.
void Game::shelf_removed(BlockState old, const BlockInfo& info, BlockPos pos) {
    const u32 facing = shelf_facing(old, info);
    const BlockPos sides[2] = {step(pos, clockwise(facing)), step(pos, counter_clockwise(facing))};
    for (u32 which = 0; which < 2; ++which) {
        const BlockState s = world_.block(sides[which].x, sides[which].y, sides[which].z);
        const BlockInfo& i = world::block_info_of(s);
        if (!connectable(s, i) || shelf_facing(s, i) != facing) continue;
        shelf_set_part(sides[which], (which == 0 ? kDisconnectedRight : kDisconnectedLeft)[shelf_part(s, i)]);
    }
}

// ShelfBlock.getAnalogOutputSignal: out of its back alone, a bit for each third that holds something.
u32 Game::shelf_output_signal(BlockState state, const BlockInfo& info, BlockPos pos, u32 direction) const {
    if (direction != world::opposite(shelf_facing(state, info))) return 0;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return 0;
    const Chest& c = chests_[ref->data];
    return (c.items[0].empty() ? 0u : 1u) | (c.items[1].empty() ? 0u : 2u) | (c.items[2].empty() ? 0u : 4u);
}

// ShelfBlockEntity.getUpdateTag: its stacks - "saveAllItems(output, items, true)": the list, of none too - and
// whether they lie at its bottom.
void Game::show_shelf(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    if (world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind != block_kind::kShelf) return;
    const Chest& c = chests_[ref->data];
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    u32 held = 0;
    for (u32 i = 0; i < kShelfSlots; ++i) held += !c.items[i].empty();
    w.begin_list("Items", held ? nbt::kCompound : nbt::kEnd, held);
    for (u32 i = 0; i < kShelfSlots; ++i) {
        if (c.items[i].empty()) continue;
        w.put_byte("Slot", static_cast<i8>(i));
        item::stack_to_nbt(c.items[i], w);
        w.end_compound();
    }
    nbt::Doc doc;
    w.put_byte("align_items_to_bottom", kept_entry(c.keep, "align_items_to_bottom", doc) ? 1 : 0);
    w.end_compound();
    world_.set_block_entity_tag(pos.x, pos.y, pos.z, {tag.data, tag.len});
}

// ShelfBlock.swapHotbar: every shelf of the row swaps its three stacks with three slots of the hotbar - the
// row's right end with the hotbar's - and says it changed, whether or not anything moved.
bool Game::shelf_swap_hotbar(u32 pi, BlockPos pos) {
    BlockPos row[5];
    const u32 n = shelf_connected(pos, row);
    if (n == 0) return false;
    Inventory& inv = players_[pi].menu.inv;
    bool any = false;
    for (u32 i = 0; i < n; ++i) {
        const world::BlockEntityRef* ref = world_.block_entity(row[i].x, row[i].y, row[i].z);
        if (!ref || (ref->data & kOpaqueBlockEntity)) continue;
        Chest& c = chests_[ref->data];
        for (u32 slot = 0; slot < kShelfSlots; ++slot) {
            const i32 to = 9 - static_cast<i32>((n - i) * kShelfSlots) + static_cast<i32>(slot);
            if (to < 0) continue;  // (a row longer than the hotbar: one no rule makes)
            const ItemStack placed = inv.items[to], removed = c.items[slot];
            if (static_cast<u32>(to) == inv.selected) put_out_of_hand_ = placed;  // (the stack itself lies in the shelf)
            inv.items[to] = {};
            c.items[slot] = placed;
            if (placed.empty() && removed.empty()) continue;
            inv.items[to] = removed;
            any = true;
        }
        world_.mark_dirty(row[i].x, row[i].z);
        game_event(events::kEntityInteract, row[i], kNone, world_.block(row[i].x, row[i].y, row[i].z));
        container_changed(row[i]);
    }
    touch_inventory(pi);
    return any;
}

// ShelfBlock.useItemOn: the main hand's, on the front. A shelf that is not powered swaps the third that was hit
// with the hand (swapSingleItem: a creative player that takes nothing keeps what it put); a powered one swaps
// its row with the hotbar.
Game::Used Game::use_shelf(u32 pi, BlockPos pos, BlockState state, const BlockInfo& info, const ItemStack& held, u32 hand) {
    Player& p = players_[pi];
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || hand != cb::SwingAnimation::kMainHand || !using_) return Used::kPass;
    u32 slot;
    if (!hit_slot(*using_, shelf_facing(state, info), slot)) return Used::kPass;
    const double x = pos.x + 0.5, y = pos.y + 0.5, z = pos.z + 0.5;
    if (shelf_powered(state, info)) {
        if (!shelf_swap_hotbar(pi, pos)) return Used::kConsume;
        play_sound(gen::sound::kBlockShelfMultiSwap, cb::Sound::kSourceBlocks, x, y, z, 1.0f, 1.0f);
        return Used::kSuccessServer;
    }
    Chest& c = chests_[ref->data];
    const ItemStack removed = c.items[slot];
    c.items[slot] = held;
    p.menu.inv.selected_item() = p.instabuild() && removed.empty() ? held : removed;
    put_out_of_hand_ = held;  // (the stack itself lies in the shelf; what a creative player keeps is a copy)
    ++p.menu.inv.hand_moved;
    touch_inventory(pi);
    // (ShelfBlockEntity.setChanged - of a swap of nothing with nothing too - with ITEM_INTERACT_FINISH: "newInventoryItem
    // .has(USE_EFFECTS) && !newInventoryItem.get(USE_EFFECTS).interactVibrations() ? null : ..", so of an empty hand as well.)
    world_.mark_dirty(pos.x, pos.z);
    if (const item::UseEffects now = item::use_effects_of(p.menu.inv.selected_item());
        UNLIKELY(listeners_.any()) && !(now.is && !now.vibrates))
        game_event(events::kItemInteractFinish, pos, kNone, state);
    container_changed(pos);
    if (!removed.empty()) {
        play_sound(held.empty() ? gen::sound::kBlockShelfTakeItem : gen::sound::kBlockShelfSingleSwap, cb::Sound::kSourceBlocks,
                   x, y, z, 1.0f, 1.0f);
    } else if (!held.empty()) {
        play_sound(gen::sound::kBlockShelfPlaceItem, cb::Sound::kSourceBlocks, x, y, z, 1.0f, 1.0f);
    } else {
        return Used::kPass;
    }
    return Used::kSuccessServer;
}

}  // namespace server
