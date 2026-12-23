// SPDX-License-Identifier: GPL-3.0-or-later
// Candles: up to four in a block, each placed onto the ones that are there; lit by flint and steel or a fire
// charge, put out by an empty hand, by the water they take and by a burst of wind. And a candle on a cake.
//
// From the 26.3 jar, each function names the method it follows:
//   AbstractCandleBlock (extinguish, setLit, onExplosionHit), CandleBlock (useItemOn, canBeReplaced,
//   getStateForPlacement, placeLiquid, canLight), CandleCakeBlock (useItemOn, useWithoutItem, candleHit, canLight)
//   CakeBlock (useItemOn: the candle; eat), FlintAndSteelItem.useOn, FireChargeItem.useOn
//
// What is NOT here:
//   * the smoke of a candle that is put out: Level.addParticle, which a server does not send.
#include "server/game.hpp"
#include "server/records/criteria.hpp"
#include "world/shapes.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
using world::shapes::flag;
using world::shapes::with_flag;

namespace {

// CandleBlock: candles (1..4), lit, waterlogged. CandleCakeBlock: lit.
bool candle_lit(BlockState s, const BlockInfo& info) {
    return flag(s, info, info.kind == block_kind::kCandle ? props::candle::kLitStride : props::candle_cake::kLitStride);
}
BlockState with_lit(BlockState s, const BlockInfo& info, bool lit) {
    return with_flag(s, info, info.kind == block_kind::kCandle ? props::candle::kLitStride : props::candle_cake::kLitStride, lit);
}

}  // namespace

// `candles`: 1..4
u32 Game::candles(BlockState state, const BlockInfo& info) {
    return (state - info.first_state) / props::candle::kCandlesStride + 1;
}

// CandleBlock.getStateForPlacement: one more onto the candles that are there; else one, wet in a source of water.
BlockState Game::candle_for_placement(const BlockInfo& block, BlockPos at) const {
    const BlockState there = state_for_client(at);
    if (world::block_of(there) == world::block_of(block.default_state))
        return static_cast<BlockState>(there + (candles(there, block) < 4 ? props::candle::kCandlesStride : 0));
    return static_cast<BlockState>(block.default_state - (world::holds_water_source(there) ? 1 : 0));
}

// AbstractCandleBlock.extinguish: dark, and heard by everybody. ("setBlock(pos, state.setValue(LIT, false), 11)")
void Game::extinguish_candle(BlockState state, BlockPos pos, u32 by) {
    set_block(pos, with_lit(state, world::block_info_of(state), false));
    play_sound(gen::sound::kBlockCandleExtinguish, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
    game_event(events::kBlockChange, pos, by);
}

// AbstractCandleBlock.onProjectileHit, of what burns: one that can be lit (canBeLit: not lit - and a candle not
// wet) is ("setBlock(pos, state.setValue(LIT, true), 11)").
bool Game::light_candle(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    if (candle_lit(state, info) || (info.kind == block_kind::kCandle && world::fluid_of(state))) return false;
    set_block(pos, with_lit(state, info, true));
    return true;
}

// CandleBlock.placeLiquid: water comes into it - it is wet, and out.
void Game::candle_takes_water(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    const BlockState wet = static_cast<BlockState>(state - info.wet_stride);
    if (candle_lit(state, info))
        extinguish_candle(wet, pos);
    else
        set_block(pos, wet);
}

// AbstractCandleBlock.onExplosionHit, of an explosion that triggers blocks (a burst of wind), and AbstractThrownPotion.douseFire:
// out.
void Game::candle_blown(BlockState state, BlockPos pos) {
    if (candle_lit(state, world::block_info_of(state))) extinguish_candle(state, pos);
}

// CandleBlock.useItemOn, CandleCakeBlock.useItemOn / useWithoutItem.
Game::Used Game::use_candle(u32 pi, BlockPos pos, BlockState state, const ItemStack& held, u32 hand) {
    const Player& p = players_[pi];
    const BlockInfo& info = world::block_info_of(state);
    if (info.kind == block_kind::kCandle) {
        // An empty hand puts it out - of who may build ("player.getAbilities().mayBuild").
        if (!held.empty() || !p.may_build() || !candle_lit(state, info)) return Used::kPass;
        extinguish_candle(state, pos, pi);
        return Used::kSuccess;
    }
    // The cake's: what lights it is the item's to do; an empty hand on the candle - the upper half - puts it out;
    // anything else eats the cake under it, and the candle falls off.
    if (held.item() == gen::item::kFlintAndSteel || held.item() == gen::item::kFireCharge) return Used::kPass;
    if (using_ && static_cast<double>(using_->cursor_y) > 0.5 && held.empty() && candle_lit(state, info)) {
        extinguish_candle(state, pos, pi);
        return of_item(Used::kSuccess);
    }
    if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
    // "CakeBlock.eat(level, pos, Blocks.CAKE.defaultBlockState(), player)", then "dropResources(state, level, pos)".
    if (!eat_cake(pi, pos, static_cast<BlockState>(gen::block::kCake))) return Used::kPass;
    drop_resources(state, pos);
    return Used::kSuccess;
}

// CakeBlock.useItemOn: a candle on a whole cake makes the cake of that candle.
bool Game::candle_on_cake(u32 pi, BlockPos pos, const ItemStack& held, u32 hand) {
    if (held.empty() || held.info().block == gen::kNoBlock) return false;
    const BlockInfo& candle = world::block_info(held.info().block);
    if (candle.kind != block_kind::kCandle) return false;  // (#candles, the items, and CandleBlock: gen.py holds them equal)
    consume(pi, hand);
    play_sound(gen::sound::kBlockCakeAddCandle, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
    set_block(pos, static_cast<BlockState>(candle.alt[0]));
    game_event(events::kBlockChange, pos, pi);
    award_stat(pi, stat::used(held.item()));
    return true;
}

// FlintAndSteelItem.useOn / FireChargeItem.useOn: a candle that can be lit is (CandleBlock.canLight: not lit,
// not wet; CandleCakeBlock.canLight: not lit); else a fire where the clicked face looks, if one can be there
// (BaseFireBlock.canBePlacedAt, getState: server/blocks/fire.cpp); else nothing - FAIL, which swings no arm.
Game::Used Game::use_lighter(u32 pi, const sb::UseItemOn& u, const ItemStack& held) {
    const BlockState state = state_for_client(u.pos);
    const BlockInfo& info = world::block_info_of(state);
    const bool candle = info.kind == block_kind::kCandle && !world::fluid_of(state);
    const bool campfire = campfire_can_light(state);  // (CampfireBlock.canLight: server/blocks/campfires.cpp)
    const bool lights = campfire || ((candle || info.kind == block_kind::kCandleCake) && !candle_lit(state, info));
    // What is lit, where, and as what: the candle - or the fire, in the block the face looks into.
    const BlockPos at = lights ? u.pos
                               : BlockPos{u.pos.x + world::kStepX[u.direction], u.pos.y + world::kStepY[u.direction],
                                          u.pos.z + world::kStepZ[u.direction]};
    // ("BaseFireBlock.canBePlacedAt(level, relativePos, context.getHorizontalDirection())": the way its player looks.)
    if (!lights && !fire_can_be_placed_at(at, horizontal_direction(ents_.yaw[pi]))) return Used::kPass;
    const BlockState lit = campfire ? static_cast<BlockState>(state - props::campfire::kLitStride)
                           : lights ? with_lit(state, info, true)
                                    : fire_state(at);
    const double x = at.x + 0.5, y = at.y + 0.5, z = at.z + 0.5;
    if (held.info().kind == gen::item_kind::kFlintAndSteel) {
        // "level.playSound(player, pos, FLINTANDSTEEL_USE, BLOCKS, 1.0F, random.nextFloat() * 0.4F + 0.8F)": its own
        // client made the sound.
        play_sound(gen::sound::kItemFlintandsteelUse, cb::Sound::kSourceBlocks, x, y, z, 1.0f, random_float() * 0.4f + 0.8f, pi);
        set_block(at, lit);
        // (Of a fire: "gameEvent(player, BLOCK_PLACE, pos)" - at the block that was clicked, not where the fire is.)
        game_event(lights ? events::kBlockChange : events::kBlockPlace, u.pos, pi);
        // (Of a fire that is made, and by flint and steel alone: FireChargeItem says nothing.)
        if (!lights) Criteria::placed_block(*this, pi, at, held);
        hurt_and_break(pi, u.hand, 1);
    } else {
        // FireChargeItem.playSound: to everybody; "itemStack.shrink(1)" - which ServerPlayerGameMode.useItemOn takes back for who
        // has no end of them.
        play_sound(gen::sound::kItemFirechargeUse, cb::Sound::kSourceBlocks, x, y, z, 1.0f,
                   (random_float() - random_float()) * 0.2f + 1.0f);
        set_block(at, lit);
        game_event(lights ? events::kBlockChange : events::kBlockPlace, at, pi);
        consume(pi, u.hand);
    }
    return Used::kSuccess;
}

}  // namespace server
