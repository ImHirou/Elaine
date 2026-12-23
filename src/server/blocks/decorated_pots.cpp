// SPDX-License-Identifier: GPL-3.0-or-later
// The decorated pot. Ports of (26.3):
//   DecoratedPotBlock (getStateForPlacement, useItemOn, useWithoutItem, playerWillDestroy, onProjectileHit,
//   getDrops, getCloneItemStack), DecoratedPotBlockEntity (getUpdateTag, wobble, triggerEvent,
//   collectImplicitComponents)
//
// Its one stack is a Chest's (chest_kind, one slot): what a hopper fills and empties, what a comparator reads,
// what spills when the block goes, what is written with the chunk. Its four sherds - PotDecorations: back, left,
// right, front - are the entry `sherds` of the kept tag, as the tag of a vanilla pot has them, and the item's
// POT_DECORATIONS. What a client is shown is the block entity's update tag, which lies with its chunk; a stack
// that goes in or out is not told (DecoratedPotBlockEntity has no setChanged of its own).
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "server/game.hpp"

#include PROTO_GEN_MINING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace pot = proto::gen::props::decorated_pot;
namespace comp = item::component;

namespace {

constexpr u8 kEventWobbles = 1;                         // DecoratedPotBlockEntity.EVENT_POT_WOBBLES
enum Wobble : u8 { kWobblePositive, kWobbleNegative };  // DecoratedPotBlockEntity.WobbleStyle

bool cracked(BlockState state) { return (state - pot::kFirst) / pot::kCrackedStride % 2 == 0; }

}  // namespace

// DecoratedPotBlock.getStateForPlacement: turned as its placer looks, wet in a source of water, whole.
BlockState Game::pot_for_placement(u32 pi, BlockPos at) const {
    const u32 facing = horizontal_direction(ents_.yaw[pi]) - world::kNorth;
    return static_cast<BlockState>(pot::kFirst + pot::kCrackedStride + facing * pot::kFacingStride +
                                   (world::holds_water_source(state_for_client(at)) ? 0 : 1));
}

// DecoratedPotBlockEntity.getUpdateTag (saveCustomOnly): its sherds, if it has any, and - "if (!trySaveLootTable)" -
// its stack, if it holds one.
void Game::show_pot(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    if (world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind != block_kind::kDecoratedPot) return;
    const Chest& c = chests_[ref->data];
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    nbt::Doc doc;
    if (const nbt::Tag sherds = kept_entry(c.keep, "sherds", doc)) w.put_raw("sherds", sherds.type, sherds.bytes());
    if (const nbt::Tag table = kept_entry(c.keep, "LootTable", doc)) {
        w.put_raw("LootTable", table.type, table.bytes());
        if (const nbt::Tag seed = doc.root().get("LootTableSeed")) w.put_raw("LootTableSeed", seed.type, seed.bytes());
    } else if (!c.items[0].empty()) {
        w.begin_compound("item");
        item::stack_to_nbt(c.items[0], w);
        w.end_compound();
    }
    w.end_compound();
    world_.set_block_entity_tag(pos.x, pos.y, pos.z, {tag.data, tag.len});
}

// DecoratedPotBlock.useItemOn: one of what the hand holds goes in, if the pot is empty or holds the same and has
// room - it wobbles, is heard (the fuller the higher) and dust comes out of its neck. Whatever else: useWithoutItem
// (TRY_WITH_EMPTY_HAND) - it wobbles the other way, heard to refuse. Either is the click's end.
Game::Used Game::use_decorated_pot(u32 pi, BlockPos pos, const ItemStack& held, u32 hand) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return Used::kPass;
    if (has_loot_table(ref->data)) unpack_loot(ref->data, false, 0, pi);  // getTheItem: "unpackLootTable(null)"
    ItemStack& in = chests_[ref->data].items[0];
    const double x = pos.x + 0.5, y = pos.y + 0.5, z = pos.z + 0.5;
    if (!held.empty() && (in.empty() || (item::same_item_same_components(in, held) && in.count() < in.max_stack()))) {
        block_event(pos.x, pos.y, pos.z, kEventWobbles, kWobblePositive);
        award_stat(pi, stat::used(held.item()));
        if (in.empty())
            in = held.with_count(1);  // "itemStack.consumeAndReturn(1, player)"
        else
            in = in.with_count(in.count() + 1);
        consume(pi, hand);
        const float bend = static_cast<float>(in.count()) / static_cast<float>(in.max_stack());
        play_sound(gen::sound::kBlockDecoratedPotInsert, cb::Sound::kSourceBlocks, x, y, z, 1.0f, 0.7f + 0.5f * bend);
        send_particles(gen::particle::kDustPlume, x, pos.y + 1.2, z, 7, 0.0, 0.0, 0.0, 0.0);
        world_.mark_dirty(pos.x, pos.z);
        container_changed(pos);
        game_event(events::kBlockChange, pos, pi);
        return of_item(Used::kSuccess);
    }
    if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
    play_sound(gen::sound::kBlockDecoratedPotInsertFail, cb::Sound::kSourceBlocks, x, y, z, 1.0f, 1.0f);
    block_event(pos.x, pos.y, pos.z, kEventWobbles, kWobbleNegative);
    game_event(events::kBlockChange, pos, pi);
    return Used::kSuccess;
}

// DecoratedPotBlock.playerWillDestroy: what #breaks_decorated_pots has in the hand cracks it first - no client
// is shown that (flags 260) - unless an enchantment of #prevents_decorated_pot_shattering is on it. The state it
// is destroyed as.
BlockState Game::pot_will_be_destroyed(u32 pi, BlockPos pos, BlockState state) {
    const ItemStack& with = players_[pi].menu.inv.selected_item();
    bool breaks = false;
    for (const u16 breaker : gen::mining::kPotBreakers) breaks |= !with.empty() && with.item() == breaker;
    for (const u16 keeper : gen::mining::kPotKeepers) breaks &= with.enchantment_level(keeper) == 0;
    if (!breaks || cracked(state)) return state;
    const BlockState next = static_cast<BlockState>(state - pot::kCrackedStride);
    set_block(pos, next, kUpdateAged);
    return next;
}

// DecoratedPotBlock.onProjectileHit, by what may break blocks (Game::shot_may_break): cracked, and destroyed with its
// drops.
void Game::pot_shot(BlockState state, BlockPos pos, u32 by) {
    if (!cracked(state)) set_block(pos, static_cast<BlockState>(state - pot::kCrackedStride), kUpdateAged);
    break_block(pos, true, kUpdateLimit, by);
}

// DecoratedPotBlock.getDrops: the dynamic drop "sherds" - left, back, front, right: each that is there.
void Game::pot_sherds(BlockPos pos, std::vector<ItemStack>& out) const {
    base::ByteBuf value;
    if (!block_entity_component(pos, comp::kPotDecorations, value)) return;
    std::vector<item::Contained> sides;
    item::contained(comp::kPotDecorations, {value.data, value.len}, sides);
    for (const u32 side : {1u, 0u, 3u, 2u})  // (PotDecorations: back, left, right, front)
        for (const item::Contained& c : sides)
            if (c.slot == side)
                if (ItemStack stack = item::stack_of(c); !stack.empty()) out.push_back(std::move(stack));
}

// DecoratedPotBlock.getCloneItemStack: "createDecoratedPotInstance(decorations)" - the pot with its sherds, and
// nothing of what it holds.
ItemStack Game::pot_item(BlockPos pos) {
    ItemStack stack(world::block_info_of(world_.block(pos.x, pos.y, pos.z)).item, 1);
    static constexpr u16 kSherds[1] = {comp::kPotDecorations};
    copy_block_entity_components(stack, pos, kSherds);
    return stack;
}

}  // namespace server
