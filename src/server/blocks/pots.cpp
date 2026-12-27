// SPDX-License-Identifier: GPL-3.0-or-later
// Flower pots: FlowerPotBlock of the 26.3 jar (useItemOn, useWithoutItem, randomTick). A pot with a plant in
// it is a block of its own; which plant's item makes which pot is a table (proto::gen::pot:
// FlowerPotBlock.POTTED_BY_CONTENT), what is in a pot its block's (BlockInfo::alt).
//
// What is NOT here: the trail of sparks an eyeblossom sends up as it opens or shuts
// (EyeblossomBlock.Type.spawnTransformParticle: a particle with options, which no packet of ours writes yet).
#include "server/game.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;

// useItemOn: the item of a plant that has a pot goes into an empty one - into a full one nothing does, and the
// click is the pot's all the same. Any other item, or none: useWithoutItem - a full pot gives its plant back,
// into the inventory or at its player's feet, and is empty.
Game::Used Game::use_pot(u32 pi, BlockPos pos, BlockState state, const ItemStack& held, u32 hand) {
    const BlockInfo& info = world::block_info_of(state);
    const bool is_empty = info.alt[0] == 0;
    const gen::pot::Row* potted = nullptr;
    if (!held.empty())
        for (const gen::pot::Row& row : gen::pot::kRows)
            if (row.item == held.item()) potted = &row;
    if (potted) {
        if (!is_empty) return of_item(Used::kConsume);
        set_block(pos, static_cast<BlockState>(potted->state));
        game_event(events::kBlockChange, pos, pi);
        award_stat(pi, stat::gen::kPotFlower);
        consume(pi, hand);
        return of_item(Used::kSuccess);
    }
    if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;  // (TRY_WITH_EMPTY_HAND: the main hand's alone)
    if (is_empty) return Used::kConsume;
    Player& p = players_[pi];
    ItemStack plant(info.alt[0], 1);
    if (!p.menu.inv.add(-1, plant, p.instabuild())) drop(pi, std::move(plant), false, true);  // Prediction.PREDICTED
    touch_inventory(pi);
    set_block(pos, static_cast<BlockState>(gen::block::kFlowerPot));
    game_event(events::kBlockChange, pos, pi);
    return Used::kSuccess;
}

// randomTick: an eyeblossom in a pot is open while the attribute gameplay/eyeblossom_open says so where it stands,
// and is heard to turn.
void Game::tick_pot(BlockState, const BlockInfo& info, BlockPos pos) {
    if (!info.alt[1]) return;
    const bool open = info.alt[2] != 0;
    const bool should = eyeblossom_opens(open, pos);  // server/blocks/dripleaf.cpp
    if (open == should) return;
    set_block(pos, static_cast<BlockState>(info.alt[1]));
    // (EyeblossomBlock.Type.fromBoolean(isOpen).transform(): the kind it is now.)
    play_sound(should ? gen::sound::kBlockEyeblossomOpenLong : gen::sound::kBlockEyeblossomCloseLong, cb::Sound::kSourceBlocks,
               pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
}

}  // namespace server
