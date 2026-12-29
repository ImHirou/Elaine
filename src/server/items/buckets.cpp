// SPDX-License-Identifier: GPL-3.0-or-later
// Buckets: emptied where their holder looks, and filled.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   BucketItem.use, emptyContents, playEmptySound, getFluidContext
//   Item.getPlayerPOVHitResult (the look: world::clip_outline is BlockGetter.clip)
//   ItemUtils.createFilledResult, Inventory.contains
// What a block does when a fluid is put into it or taken out of it is server/blocks/fluids.cpp
// (place_liquid, pickup_block: LiquidBlockContainer, BucketPickup).
//
// Of a creative player a bucket stays what it is: emptied it is still full, and one
// that is filled puts a full one beside it - if the inventory has none yet.
//
// What is NOT here:
//   * the bucket of a mob (MobBucketItem: server/items/mob_buckets.cpp, which pours out its water here), of milk: other
//     classes. (The one of powder snow is a block's item - SolidBucketItem: server/blocks/block_actions.cpp - but in a
//     dispenser, and an empty bucket takes the snow up here.)
//   * a block of an imported world that holds water and is of a class that is not ported: it
//     takes none and gives none (server/blocks/fluids.cpp), though a bucket emptied at it sounds.
#include <cmath>

#include "phys/mth.hpp"
#include "server/game.hpp"
#include "server/records/criteria.hpp"
#include "world/collide.hpp"
#include "world/fluid.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace fluid = world::fluid;
namespace st = world::state;

// Item.getPlayerPOVHitResult: what its holder looks at - from the eyes of the pose it has, along
// Entity.calculateViewVector(xRot, yRot), as far as its hand reaches; outlines, and the fluid asked for.
world::ClipHit Game::pov_hit(u32 pi, world::ClipFluid fluid_mode) const {
    const float eyes = pose_size(ents_.pose[pi]).eyes;
    const double from[3] = {ents_.x[pi], ents_.y[pi] + static_cast<double>(eyes), ents_.z[pi]};
    const float real_x = ents_.pitch[pi] * 0.017453292f, real_y = -ents_.yaw[pi] * 0.017453292f;
    const float y_cos = phys::mth_cos(static_cast<double>(real_y)), y_sin = phys::mth_sin(static_cast<double>(real_y));
    const float x_cos = phys::mth_cos(static_cast<double>(real_x)), x_sin = phys::mth_sin(static_cast<double>(real_x));
    const double view[3] = {static_cast<double>(y_sin * x_cos), static_cast<double>(-x_sin), static_cast<double>(y_cos * x_cos)};
    const double reach = block_reach(pi);  // Player.blockInteractionRange
    const double to[3] = {from[0] + view[0] * reach, from[1] + view[1] * reach, from[2] + view[2] * reach};
    return world::clip_outline(world_, from, to, fluid_mode);
}

// BucketItem.use: where the holder looks - as far as its hand reaches, a source of fluid
// stopping the look of an empty bucket and nothing but blocks that of a full one - the bucket is
// emptied into the block that was met if that holds water by itself, else against the side
// that was met; or, empty, filled from the block that was met.
// ItemUtils.createFilledResult(the stack in the hand, player, `made`): one of the stack is used up
// and `made` takes its place - in the hand if that was the last, else in the inventory, or on the
// ground. A creative player keeps what it held, and gets `made` if it has none like it.
// (`limit_creative` false - a banner, a shulker box washed in a cauldron: a creative player gets `made` whatever it has.)
void Game::filled_result(u32 pi, u32 hand, ItemStack made, bool limit_creative, ItemStack* left) {
    Player& p = players_[pi];
    Inventory& inv = p.menu.inv;
    ItemStack& stack = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
    touch_inventory(pi);
    if (p.instabuild() && !limit_creative) {  // (ItemStack.consume takes nothing of it)
        inv.add(-1, made, true);
        if (left) *left = std::move(made);
        return;
    }
    if (p.instabuild()) {
        bool has = false;  // Inventory.contains
        for (const ItemStack& s : inv.items) has = has || (!s.empty() && item::same_item_same_components(s, made));
        if (!has) inv.add(-1, made, true);
        if (left) *left = std::move(made);
        return;
    }
    stack.shrink(1);
    const bool into_hand = stack.empty(), falls = !into_hand && (!inv.add(-1, made, false) || !made.empty());
    if (left) *left = made;
    if (into_hand)
        stack = std::move(made), put_out_of_hand_.emplace();
    else if (falls)
        drop(pi, std::move(made), false, true);  // Prediction.PREDICTED
}

Game::Used Game::use_bucket(u32 pi, const ItemStack& held, u32 hand) {
    const u32 item = held.item();
    const u32 content = item == fluid::kBucket[fluid::kWater]  ? fluid::kWater
                        : item == fluid::kBucket[fluid::kLava] ? fluid::kLava
                                                               : fluid::kEmpty;
    const world::ClipHit hit = pov_hit(pi, content == fluid::kEmpty ? world::ClipFluid::kSourceOnly : world::ClipFluid::kNone);
    if (!hit.hit) return Used::kPass;
    const BlockPos pos{hit.x, hit.y, hit.z};
    const BlockPos beside{hit.x + world::kStepX[hit.face], hit.y + world::kStepY[hit.face], hit.z + world::kStepZ[hit.face]};
    if (UNLIKELY(!may_interact(pos) || !may_use_at(pi, beside, hit.face, held))) return Used::kPass;  // (FAIL)
    const BlockState clicked = world_.block(pos.x, pos.y, pos.z);
    if (content != fluid::kEmpty) {
        const BlockPos into = (st::kFluidFacts[clicked] & st::kFluidContainer) && content == fluid::kWater ? pos : beside;
        // (FAIL where it went nowhere: to the server that is what PASS is - no arm swings.)
        if (!empty_bucket(pi, content, into, &hit)) return Used::kPass;
        Criteria::placed_block(*this, pi, into, held);  // ("placePos": there, wherever it went)
        award_stat(pi, stat::used(item));
        // createFilledResult(stack, player, getEmptySuccessItem): an empty bucket - or, for a
        // creative player, the stack itself: its bucket is as it was.
        if (!players_[pi].instabuild()) filled_result(pi, hand, ItemStack(gen::item::kBucket, 1));
        return Used::kSuccess;
    }
    // BucketPickup.pickupBlock: what the block gives - a source its whole self, a block that
    // holds water its water.
    const u32 taken = pickup_block(pos, clicked, players_[pi].instabuild());
    if (!taken) return Used::kPass;
    award_stat(pi, stat::used(item));
    // getPickupSound, as Player.playSound: where the player is, to everyone else.
    play_sound(bucket_filled_sound(taken), cb::Sound::kSourcePlayers, ents_.x[pi], ents_.y[pi], ents_.z[pi], 1.0f, 1.0f, pi);
    game_event(events::kFluidPickup, pos, pi);
    ItemStack full;
    filled_result(pi, hand, ItemStack(taken, 1), true, &full);
    Criteria::filled_bucket(*this, pi, full);  // ("taken", which is nothing any more where it went into the inventory)
    return Used::kSuccess;
}

// BucketPickup.getPickupSound, by the bucket that pickup_block has given.
u32 Game::bucket_filled_sound(u32 taken) {
    return taken == fluid::kBucket[fluid::kLava]   ? gen::sound::kItemBucketFillLava
           : taken == gen::item::kPowderSnowBucket ? gen::sound::kItemBucketFillPowderSnow
                                                   : gen::sound::kItemBucketFill;
}

// BucketItem.emptyContents: the fluid into the block at `pos` - if that is air, or gives way to
// it, or takes it (and its holder is not sneaking at it: then, as when it takes none, the
// fluid goes against the side that was clicked instead, `hit` saying which; the second try has
// no `hit`). True if it went anywhere - or would have, the place being a source already.
// `pi` kNone: nobody's - a dispenser's, which has no `hit` either. `fish_sound`: that of MobBucketItem.playEmptySound, in the
// place of BucketItem's, and no game event with it.
bool Game::empty_bucket(u32 pi, u32 content, BlockPos pos, const world::ClipHit* hit, u32 fish_sound) {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    const u32 facts = st::kFluidFacts[state];
    const bool may_replace = world::fluid_replaces(state);
    const bool container = (facts & st::kFluidContainer) != 0;
    // LiquidBlockContainer.canPlaceLiquid: a block that holds water takes a source of it (a
    // barrier from a player in creative mode: everyone here) - of the classes that are ported.
    const bool takes = container && content == fluid::kWater &&
                       (facts & (st::kTakesWater | (pi != kNone && players_[pi].instabuild() ? st::kCreativeOnly : 0)));
    const bool place = may_replace || takes;
    const bool sneaking = pi != kNone && players_[pi].shift;  // Entity.isShiftKeyDown
    if (!(world::is_air(state) || (place && (!sneaking || hit == nullptr)))) {
        if (!hit) return false;
        return empty_bucket(
            pi, content,
            {hit->x + world::kStepX[hit->face], hit->y + world::kStepY[hit->face], hit->z + world::kStepZ[hit->face]}, nullptr,
            fish_sound);
    }
    const double x = pos.x + 0.5, y = pos.y + 0.5, z = pos.z + 0.5;
    const auto emptied = [&]() {  // playEmptySound: at the block, to everyone but who did it
        if (fish_sound) {
            play_sound(fish_sound, cb::Sound::kSourceNeutral, x, y, z, 1.0f, 1.0f, pi);
            return true;
        }
        play_sound(content == fluid::kLava ? gen::sound::kItemBucketEmptyLava : gen::sound::kItemBucketEmpty,
                   cb::Sound::kSourceBlocks, x, y, z, 1.0f, 1.0f, pi);
        game_event(events::kFluidPlace, pos, pi);
        return true;
    };
    if (water_evaporates(pos) && content == fluid::kWater) {
        // Where water does not last it is gone with a hiss and in smoke - but not outside the world.
        if (pos.y < world_.min_y() || pos.y > world_.max_y()) return false;  // Level.isInValidBounds
        play_sound(gen::sound::kBlockFireExtinguish, cb::Sound::kSourceBlocks, x, y, z, 0.5f,
                   2.6f + (random_float() - random_float()) * 0.8f, pi);
        // "serverLevel.sendParticles(ParticleTypes.LARGE_SMOKE, x, y, z, 8, 1.0, 1.0, 1.0, 0.0, ALTERNATIVE)", of the block's own
        // numbers: its corner. (Who emptied it is shown it too: its client makes none.)
        constexpr u32 kAlternative = 1;  // RandomizationType.ALTERNATIVE
        send_particles({.particle = gen::particle::kLargeSmoke,
                        .x = static_cast<double>(pos.x),
                        .y = static_cast<double>(pos.y),
                        .z = static_cast<double>(pos.z),
                        .dx = 1.0f,
                        .dy = 1.0f,
                        .dz = 1.0f,
                        .speed_x = 0.0f,
                        .speed_y = 0.0f,
                        .speed_z = 0.0f,
                        .count = 8,
                        .randomization = kAlternative});
        return true;
    }
    if (container && content == fluid::kWater) {
        place_liquid(pos, state,
                     fluid_rules(fluid::kWaterFamily).source());  // (true whether it took any or was wet already)
        return emptied();
    }
    // What gives way and is no liquid breaks, with its drops (Level.destroyBlock) - then the source.
    if (may_replace && !(facts & st::kIsLiquid)) break_block(pos, true);
    // content.defaultFluidState().createLegacyBlock(): the fluid's block, a source
    const BlockState source = world::fluid_block(fluid_rules(world::fluid::kFamily[content]).source());
    if (set_block(pos, source) || world::fluid_source(world::fluid_of(state))) return emptied();
    return false;
}

// SolidBucketItem.emptyContents, of powder snow and by nobody (a dispenser's; a hand's is placed as a block is): into air, and
// nothing else.
bool Game::empty_snow_bucket(BlockPos pos) {
    if (pos.y < world_.min_y() || pos.y > world_.max_y() || !world::is_air(state_for_client(pos))) return false;
    set_block(pos, static_cast<BlockState>(gen::block::kPowderSnow));
    game_event(events::kFluidPlace, pos);
    play_sound(gen::sound::kItemBucketEmptyPowderSnow, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f,
               1.0f);
    return true;
}

}  // namespace server
