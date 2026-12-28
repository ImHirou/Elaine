// SPDX-License-Identifier: GPL-3.0-or-later
// Campfires - the campfire and the soul campfire. Ports of (26.3), each function naming the method it follows:
//   CampfireBlock (getStateForPlacement, updateShape, useItemOn, entityInside, placeLiquid, onProjectileHit,
//   canLight, isLitCampfire), CampfireBlockEntity (placeFood, cookTick, cooldownTick, markUpdated, getUpdateTag)
//
// Four things lie on it, each cooking for itself: a click puts one of what the hand holds on the first free
// place, if a campfire cooks it (RecipePropertySet.CAMPFIRE_INPUT), and when its time is up what it became
// drops out. A fire that is out cools what it had begun, two ticks a tick. What lives is burnt in one that is
// lit; a shovel puts it out (#douses_campfires), and so does the water it takes; flint and steel, a fire charge
// and what flies burning light it. Over a bale of hay its smoke rises higher (signal_fire: the client's).
//
// The four stacks are a Chest's (chest_kind), with how long each has cooked and how long it takes in
// Chest::num; what a client is shown is the block entity's update tag (show_items). No hopper reaches them:
// CampfireBlockEntity is no Container.
//
// (A splash of water puts one out: Game::douse_fire, server/entities/potions.cpp.)
#include "item/codec.hpp"
#include "item/food.hpp"
#include "item/recipes.hpp"
#include "nbt/nbt.hpp"
#include "server/game.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace fire = proto::gen::props::campfire;

namespace {

// CampfireBlock's state: facing (north, south, west, east), lit, signal_fire, waterlogged - "true" first.
bool flag(BlockState s, const BlockInfo& info, u32 stride) { return (s - info.first_state) / stride % 2 == 0; }
BlockState with_flag(BlockState s, const BlockInfo& info, u32 stride, bool on) {
    return flag(s, info, stride) == on ? s : static_cast<BlockState>(on ? s - stride : s + stride);
}
// CampfireBlock.isSmokeSource
bool smoke_source(BlockState below) { return world::block_of(below) == world::block_of(gen::block::kHayBlock); }

}  // namespace

// CampfireBlock.getStateForPlacement: turned as its placer looks, wet - and out - in water, its smoke a signal
// over a bale of hay.
BlockState Game::campfire_for_placement(u32 pi, const BlockInfo& block, BlockPos at) const {
    const bool water = world::holds_water_source(state_for_client(at));
    const u32 facing = horizontal_direction(ents_.yaw[pi]) - world::kNorth;
    return static_cast<BlockState>(block.first_state + facing * fire::kFacingStride + (water ? fire::kLitStride : 0) +
                                   (smoke_source(state_for_client({at.x, at.y - 1, at.z})) ? 0 : fire::kSignalFireStride) +
                                   (water ? 0 : fire::kWaterloggedStride));
}

// CampfireBlock.updateShape: its smoke by what it stands on.
BlockState Game::campfire_update_shape(BlockState state, u32 dir, BlockState neighbour) const {
    if (dir != world::kDown) return state;
    return with_flag(state, world::block_info_of(state), fire::kSignalFireStride, smoke_source(neighbour));
}

// CampfireBlock.canLight: a campfire that is neither lit nor wet.
bool Game::campfire_can_light(BlockState state) const {
    const BlockInfo& info = world::block_info_of(state);
    return info.kind == block_kind::kCampfire && !flag(state, info, fire::kLitStride) &&
           !flag(state, info, fire::kWaterloggedStride);
}

// CampfireBlock.placeLiquid: water comes into it - it is wet and out, and one that burned is heard to go out.
void Game::campfire_takes_water(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    if (flag(state, info, fire::kLitStride)) {
        play_sound(gen::sound::kEntityGenericExtinguishFire, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5,
                   1.0f, 1.0f);
        game_event(events::kBlockChange, pos);  // douse
    }
    set_block(pos, with_flag(with_flag(state, info, fire::kWaterloggedStride, true), info, fire::kLitStride, false));
}

// CampfireBlock.entityInside: what lives is burnt by one that is lit - by one, or the soul fire's two.
void Game::campfire_entity_inside(u32 row, BlockState state, const BlockInfo& info) {
    if (!flag(state, info, fire::kLitStride) || !living(row)) return;
    hurt(row, entity::damage_of(gen::damage::kCampfire), static_cast<float>(info.alt[0]));
}

// BlockEntity.getUpdateTag of the block entities whose stacks are seen and who say nothing else (a campfire's:
// "ContainerHelper.saveAllItems(output, items, true)" - the list, of none too).
void Game::show_items(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    const u32 n = container_size(world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind);
    const Chest& c = chests_[ref->data];
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    u32 held = 0;
    for (u32 i = 0; i < n; ++i) held += !c.items[i].empty();
    w.begin_list("Items", held ? nbt::kCompound : nbt::kEnd, held);
    for (u32 i = 0; i < n; ++i) {
        if (c.items[i].empty()) continue;
        w.put_byte("Slot", static_cast<i8>(i));
        item::stack_to_nbt(c.items[i], w);
        w.end_compound();
    }
    w.end_compound();
    world_.set_block_entity_tag(pos.x, pos.y, pos.z, {tag.data, tag.len});
}

// CampfireBlock.useItemOn: what a campfire cooks goes on it, one from either hand, where a place is free
// (CampfireBlockEntity.placeFood) - CONSUME where none is; a shovel puts out one that is lit, and wears.
Game::Used Game::use_campfire(u32 pi, BlockPos pos, BlockState state, const BlockInfo& info, const ItemStack& held, u32 hand) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (held.empty()) return Used::kPass;
    if (const item::Smelting recipe = item::cooking(item::Cooker::kCampfire, held.item());
        ref && !(ref->data & kOpaqueBlockEntity) && recipe.result != 0) {
        Chest& c = chests_[ref->data];
        for (u32 slot = 0; slot < kCampfireSlots; ++slot) {
            if (!c.items[slot].empty()) continue;
            c.num[Chest::kCookTotal + slot] = recipe.ticks;
            c.num[Chest::kCookProgress + slot] = 0;
            c.items[slot] = held.with_count(1);  // "placeItem.consumeAndReturn(1, sourceEntity)"
            consume(pi, hand);
            game_event(events::kBlockChange, pos, pi, state);
            // markUpdated: "setChanged(); sendBlockUpdated(...)"
            world_.mark_dirty(pos.x, pos.z);
            container_changed(pos);
            world_.block_changed(pos.x, pos.y, pos.z);
            award_stat(pi, stat::gen::kInteractWithCampfire);
            return Used::kSuccessServer;
        }
        return Used::kConsume;
    }
    if (item::douses_campfires(held.item()) && flag(state, info, fire::kLitStride)) {
        level_event(kLevelEventExtinguishFire, pos, 0);
        game_event(events::kBlockChange, pos, pi);  // douse
        set_block(pos, with_flag(state, info, fire::kLitStride, false));
        hurt_and_break(pi, hand, 1);
        return Used::kSuccess;
    }
    return Used::kPass;
}

// CampfireBlockEntity.cookTick, of one that is lit: every stack cooks a tick, and one whose time is up drops out
// as what it became (Containers.dropItemStack, at the block) and is seen to be gone. cooldownTick, of one that
// is out: what had begun to cook loses two ticks a tick.
void Game::tick_campfire(u32 chest) {
    Chest& c = chests_[chest];
    const BlockPos pos{c.x, c.y, c.z};
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    const BlockInfo& info = world::block_info_of(state);
    if (UNLIKELY(info.kind != block_kind::kCampfire)) return;
    bool changed = false;
    if (flag(state, info, fire::kLitStride)) {
        for (u32 slot = 0; slot < kCampfireSlots; ++slot) {
            if (LIKELY(c.items[slot].empty())) continue;
            changed = true;
            i32& progress = c.num[Chest::kCookProgress + slot];  // (it and its total: any two ints a tag gave them)
            if ((progress = java_add(progress, 1)) < c.num[Chest::kCookTotal + slot]) continue;
            // "recipeCache.getRecipeFor(input, level).map(r -> r.value().assemble(input)).orElse(itemStack)"
            const item::Smelting recipe = item::cooking(item::Cooker::kCampfire, c.items[slot].item(), c.last_recipe);
            ItemStack result = recipe.result != 0 ? item::cooked(recipe) : c.items[slot].take();
            c.items[slot] = {};
            drop_contents(pos, &result, 1);
            show_items(pos);
            world_.block_changed(pos.x, pos.y, pos.z);
            game_event(events::kBlockChange, pos, kNone, state);
        }
    } else {
        for (u32 slot = 0; slot < kCampfireSlots; ++slot) {
            i32& progress = c.num[Chest::kCookProgress + slot];
            if (LIKELY(progress <= 0)) continue;
            changed = true;
            // "Math.clamp(cookingProgress - 2, 0, Math.max(0, cookingTime))" (BURN_COOL_SPEED)
            progress = std::clamp(progress - 2, 0, std::max(0, c.num[Chest::kCookTotal + slot]));
        }
    }
    if (changed) world_.mark_dirty(pos.x, pos.z);
}

// What ticks among the block entities that are a Chest and neither hopper nor crafter: jukeboxes, campfires and
// brewing stands - in the order they were made, where their chunks tick (Level.shouldTickBlocksAt). `before`: only
// the ones made before that chest, from where the last call of this tick stopped; ~0: all that are left, which
// ends the tick's walk.
void Game::tick_tickers(u32 before) {
    for (; ticker_at_ < tickers_.size(); ++ticker_at_) {
        const u32 id = tickers_[ticker_at_];
        if (id == kNone) {
            ticker_holes_ = true;
            continue;
        }
        const Chest& c = chests_[id];
        if (c.made >= before) return;
        // One with nothing to do costs this test: a jukebox that is silent (and under no container: a look at its block), a
        // campfire nothing lies on and nothing has cooked on.
        if (c.ticker == Chest::kJukeboxTicker) {
            if (LIKELY(c.num[Chest::kSong] == 0) && LIKELY(!jukebox_waits(c))) continue;
        } else if (c.ticker == Chest::kBrewingTicker) {
            // (A stand that neither brews nor could begin to, has fuel or none to take, and whose bottles are
            // the ones its block shows.)
            const i32 bottles = (c.items[0].empty() ? 0 : 1) | (c.items[1].empty() ? 0 : 2) | (c.items[2].empty() ? 0 : 4);
            if (LIKELY(c.num[Chest::kBrewTime] <= 0 && c.items[3].empty() && bottles == c.num[Chest::kBrewBottles] &&
                       (c.num[Chest::kBrewFuel] > 0 || c.items[4].empty())))
                continue;
        } else {
            bool idle = true;
            for (u32 slot = 0; slot < kCampfireSlots; ++slot)
                idle &= c.items[slot].empty() && c.num[Chest::kCookProgress + slot] <= 0;
            if (LIKELY(idle)) continue;
        }
        const world::Chunk* chunk = world_.find(c.x >> 4, c.z >> 4);
        if (UNLIKELY(!chunk || !chunk->ticking || !in_border({c.x, c.y, c.z}))) continue;
        if (c.ticker == Chest::kJukeboxTicker)
            tick_jukebox(id);
        else if (c.ticker == Chest::kBrewingTicker)
            tick_brewing_stand(id);
        else
            tick_campfire(id);
    }
    if (before != ~0u) return;
    // (The last call of a tick: every one has had its turn.)
    if (UNLIKELY(ticker_holes_)) {
        usize kept = 0;
        for (const u32 id : tickers_)
            if (id != kNone) tickers_[kept++] = id;
        tickers_.resize(kept);
    }
    ticker_at_ = 0;
    ticker_holes_ = false;
}

}  // namespace server
