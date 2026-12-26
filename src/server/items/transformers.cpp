// SPDX-License-Identifier: GPL-3.0-or-later
// What an item makes of the block it is used on, where that is another block in its place:
// HoneycombItem.useOn (wax on copper) and BlockTransformer.transformBlock (26.3) - the axe that
// strips a log, scrapes copper a stage back and takes its wax off.
//
// In 26.x an axe is no class: Item.useOn asks the stack for its BLOCK_TRANSFORMER component, which
// names an entry of the registry data/minecraft/block_transformer/ - a list of transforms, each a
// state provider, a sound and a particle. The tables are generated from those files (gen_game.py,
// block_transforms; world::block_transform reads them): every rule of the axe is "this block becomes that one with its
// properties" - or, the hoe's, "a block of this tag with air on it becomes this state" - and that is
// all the code below can run: the axe, the hoe and the shovel (gen_game.PORTED_TRANSFORMERS). A rule
// whose result is a block the server cannot simulate (none is, today: gen_game.block_transforms keeps
// such a rule with nothing to become) does nothing. A door's transforms say that the new
// state is not to be asked of its neighbours first (update_from_neighbors: false - it would be
// made the other half's old block again): the half that was clicked is set, and the other
// half takes after it (DoorBlock.updateShape).
//
// A stack's transformer is its item's own: the component is not one a patch may set here
// (item/components.cpp), only take away. What the transform says the tool wears by, it wears by
// (ItemStack.hurtAndBreak: Game::hurt_and_break) - but in the hand of a creative player.
#include "item/codec.hpp"
#include "server/game.hpp"
#include "server/items/loot.hpp"
#include "server/records/criteria.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;

namespace {

constexpr u32 kLevelEventWaxOn = 3003;  // LevelEvent.PARTICLES_AND_SOUND_WAX_ON

// ItemStack.has(type): the patch's word, else the item's.
bool has_component(const ItemStack& stack, u32 type) {
    if (stack.empty()) return false;
    const item::Patches::Found found = item::effective(stack, type);
    if (found.state != item::Patches::State::kInherit) return found.state == item::Patches::State::kSet;
    return item::default_of(stack.item(), type).has;
}

}  // namespace

// HoneycombItem.getWaxed, and "setBlockAndUpdate" of what it gives: copper takes wax - the waxed block with the properties it
// had. False: it is nothing that takes any. (A hand's honeycomb, and a dispenser's.)
bool Game::wax_block(BlockPos pos, BlockState& waxed) {
    const BlockState old = world_.block(pos.x, pos.y, pos.z);
    const u32 into = world::waxed_block(world::block_of(old));
    if (!into) return false;
    waxed = static_cast<BlockState>(into + (old - world::block_info_of(old).first_state));
    set_block(pos, waxed);
    return true;
}

// HoneycombItem.useOn. (An advancement hears of it twice, as of whatever transforms a block: here, of the block as it was, and
// from Game::on_use_item_on, of what it is then.)
Game::Used Game::use_honeycomb(u32 pi, const sb::UseItemOn& u) {
    const BlockPos pos = u.pos;
    const BlockState old = world_.block(pos.x, pos.y, pos.z);
    const world::BlockInfo& was = world::block_info_of(old);
    BlockState waxed;
    if (!world::waxed_block(world::block_of(old))) return Used::kPass;
    Criteria::item_used_on_block(*this, pi, pos, equipment(pi, u.hand == 0 ? item::equip::kMainhand : item::equip::kOffhand));
    if (!wax_block(pos, waxed)) return Used::kPass;
    game_event(events::kBlockChange, pos, pi, waxed);
    // (Its holder's client did both by itself.)
    level_event(kLevelEventWaxOn, pos, 0, pi);
    play_sound(gen::sound::kItemHoneycombWaxOn, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f, pi);
    // The other half of a double chest shows it too - and the sound is played again, where it was.
    BlockPos other;
    if (was.kind == block_kind::kChest && chest_other_half(old, pos, other)) {
        game_event(events::kBlockChange, other, pi, world_.block(other.x, other.y, other.z));
        level_event(kLevelEventWaxOn, other, 0, pi);
        play_sound(gen::sound::kItemHoneycombWaxOn, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f,
                   pi);
    }
    return Used::kSuccess;
}

// Item.useOn -> BlockTransformer.transformBlock: the first transform of the stack's transformer
// that has something to make of the block, on a face it allows.
Game::Used Game::transform_block(u32 pi, const sb::UseItemOn& u, const ItemStack& held) {
    const u32 transformer = world::transformer_of(held.item());
    if (!transformer || !has_component(held, item::component::kBlockTransformer)) return Used::kPass;
    // playerHasBlockingItemUseIntent: with a shield in the other hand the click is the shield's,
    // unless the player sneaks.
    const Player& p = players_[pi];
    if (u.hand == 0 && !p.shift && has_component(p.menu.inv.items[inv::kOffhand], item::component::kBlocksAttacks))
        return Used::kPass;
    const BlockPos pos = u.pos;
    const BlockState old = world_.block(pos.x, pos.y, pos.z);
    const world::BlockInfo& was = world::block_info_of(old);
    world::BlockTransform transform;
    const bool air_above = world::is_air(state_for_client({pos.x, pos.y + 1, pos.z}));  // (BlockState.isAir: the blocks of #air)
    if (!world::block_transform(transformer, world::block_of(old), u.direction, air_above, transform)) return Used::kPass;
    if (!transform.into) return Used::kPass;  // (a block this server cannot simulate: left as it is)
    // CopyPropertiesProvider: the new block withPropertiesOf the old state.
    // ...or the state a rule names as it is (the hoe's farmland).
    BlockState now = static_cast<BlockState>(transform.exact ? transform.into : transform.into + (old - was.first_state));
    if (transform.from_neighbors) now = update_from_neighbour_shapes(now, pos);
    Criteria::item_used_on_block(*this, pi, pos, held);  // (of the block as it was)
    // "loot.ifPresent(... Block.dropFromBlockInteractLootTable ...)": what the old block gives the tool, out of
    // its middle or out of the face that was clicked (DropStrategy) - the roots of rooted dirt.
    if (transform.loot) {
        std::vector<ItemStack> drops;
        block_drops(old, pos, held, true, drops, loot::interact_table(transform.loot), nullptr, pi);
        for (ItemStack& stack : drops)
            transform.drop_at_face ? pop_resource_from_face(pos, u.direction, std::move(stack))
                                   : pop_resource(pos, std::move(stack));
    }
    set_block(pos, now);
    play_sound(transform.sound, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f, pi);
    if (transform.level_event) level_event(transform.level_event, pos, 0, pi);
    game_event(events::kBlockChange, pos, pi, now);
    BlockPos other;
    if (transform.copper_chest && transform.level_event && was.kind == block_kind::kChest && copper_chest(was) &&
        chest_other_half(old, pos, other)) {
        game_event(events::kBlockChange, other, pi, world_.block(other.x, other.y, other.z));
        level_event(transform.level_event, other, 0, pi);
    }
    // ...and the tool is the worse for it (itemDamagePerUse).
    if (transform.item_damage) hurt_and_break(pi, u.hand, static_cast<i32>(transform.item_damage));
    return Used::kSuccess;
}

}  // namespace server
