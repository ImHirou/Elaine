// SPDX-License-Identifier: GPL-3.0-or-later
// Cauldrons: the empty one, and what it is with water, lava or powder snow in it.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   AbstractCauldronBlock (useItemOn, tick), CauldronBlock (shouldHandlePrecipitation, handlePrecipitation,
//   receiveStalactiteDrip), LayeredCauldronBlock (handleEntityOnFireInside, lowerFillLevel, handlePrecipitation,
//   receiveStalactiteDrip, getAnalogOutputSignal), LavaCauldronBlock.getAnalogOutputSignal
//   CauldronInteractions (bootStrap and its lambdas, fillBucket, emptyBucket, the three fill...Interactions,
//   shulkerBoxInteraction, bannerInteraction, dyedItemIteration, isUnderWater), CauldronInteraction.Dispatcher.get
//   ItemUtils.createFilledResult (Game::filled_result)
// What is in one does to an entity is physics' (phys::check_inside_leg: kInsideCauldron, kInsideLavaCauldron); what
// drips into one is a stalactite's to say (server/blocks/speleothems.cpp).
//
// When rain or snow falls into one is server/precipitation.cpp's to say.
#include "item/codec.hpp"
#include "server/game.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace comp = item::component;
namespace fluid = world::fluid;

namespace {

constexpr u32 kLevelEventDripLava = 1046, kLevelEventDripWater = 1047;  // LevelEvent.SOUND_POINTED_DRIPSTONE_DRIP_*_INTO_CAULDRON
constexpr float kRainFillChance = 0.05f, kSnowFillChance = 0.1f;        // RAIN_FILL_CHANCE, POWDER_SNOW_FILL_CHANCE

// Which of the four blocks a state is of (the layered ones have three states: LEVEL, one to three).
enum : u32 { kEmpty, kWater, kLava, kSnow };
u32 content(BlockState s) {
    const BlockState first = world::block_info_of(s).first_state;
    return first == gen::block::kWaterCauldron        ? kWater
           : first == gen::block::kLavaCauldron       ? kLava
           : first == gen::block::kPowderSnowCauldron ? kSnow
                                                      : kEmpty;
}
constexpr BlockState kEmptyCauldron = static_cast<BlockState>(gen::block::kCauldron);
constexpr BlockState kLavaCauldron = static_cast<BlockState>(gen::block::kLavaCauldron);
BlockState water_cauldron(u32 level) { return static_cast<BlockState>(gen::block::kWaterCauldron + level - 1); }
BlockState snow_cauldron(u32 level) { return static_cast<BlockState>(gen::block::kPowderSnowCauldron + level - 1); }
u32 level_of(BlockState s) { return s - world::block_info_of(s).first_state + 1; }  // of a layered one

// The stack with component `type` set to `value`, or without it (PatchedDataComponentMap.set, remove).
void change_component(ItemStack& s, u32 type, const std::span<const u8>* value) {
    item::PatchBuilder patch(s.patch());
    if (value)
        patch.set(type, *value);
    else
        patch.remove(type);
    item::PatchId id = 0;
    if (patch.build(id) == item::Verdict::kOk) s = ItemStack(s.item(), s.count(), item::sanitized(s.item(), id));
}

// The stack's patch, with a reference of the caller's own.
item::PatchId retained(const ItemStack& s) {
    if (!s.has_patch()) return 0;
    item::patches().retain(s.patch());
    return s.patch();
}

// Items.BANNER (the sixteen that stand: a BannerItem's block), Items.DYED_SHULKER_BOX (every box but the plain one).
bool is_banner(u32 item) {
    const u32 block = world::item_info(item).block;
    return block != gen::kNoBlock && world::block_info(block).kind == block_kind::kBanner;
}

}  // namespace

// LayeredCauldronBlock.lowerFillLevel: a level less - the empty cauldron after the first.
void Game::lower_cauldron(BlockState state, BlockPos pos) {
    const BlockState now = level_of(state) == 1 ? kEmptyCauldron : static_cast<BlockState>(state - 1);
    set_block(pos, now);
    game_event(events::kBlockChange, pos, kNone, now);
}

// What burns in a block that minds: powder snow is gone (PowderSnowBlock.entityInside: "level.destroyBlock(pos,
// false)"), a cauldron of water loses a level, and one of snow is one of water a level lower
// (LayeredCauldronBlock.handleEntityOnFireInside). `by`: what burns, by its row - the snow is gone "if (getGameRules().get(
// MOB_GRIEFING) || e instanceof Player)".
void Game::melt(BlockPos pos, u32 by, u32 asks) {
    if (UNLIKELY(asks < players_.size() && !may_interact(pos))) return;  // "e.mayInteract(level, pos)": Entity's is yes
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (world::block_info_of(state).kind != block_kind::kCauldron) {
        if (!mob_griefing_ && by >= players_.size()) return;
        break_block(pos, false);
        return;
    }
    switch (content(state)) {
        case kWater: lower_cauldron(state, pos); break;
        case kSnow: lower_cauldron(water_cauldron(level_of(state)), pos); break;
        default: break;
    }
}

// ...each cell of the two that something burns in as its tick ended (phys::Body::melted), in the order it was in them.
void Game::melt_all(phys::Body& body, u32 by, u32 asks) {
    if (asks == kNone) asks = by;
    const u32 n = body.melted, near = std::min(n, phys::Body::kMaxMelts);
    body.melted = 0;
    melts_.clear();
    for (u32 i = 0; i < near; ++i) melts_.push_back({body.melt_at[i][0], body.melt_at[i][1], body.melt_at[i][2]});
    if (n > near && phys_scratch_.melts_of == &body)
        for (u32 i = 0; i < std::min<usize>(n - near, phys_scratch_.melt_past.size()); ++i)
            melts_.push_back(phys_scratch_.melt_past[i]);
    for (const auto& at : melts_) melt({at[0], at[1], at[2]}, by, asks);
}

// AbstractCauldronBlock.useItemOn: what the table of the cauldron's kind has for the item (the three full
// buckets are in all four) - and for any other the click goes on ("TRY_WITH_EMPTY_HAND": nothing here).
Game::Used Game::use_cauldron(u32 pi, BlockPos pos, BlockState state, const ItemStack& held, u32 hand) {
    if (held.empty()) return Used::kPass;
    Player& p = players_[pi];
    const u32 item = held.item(), what = content(state);
    const double x = pos.x + 0.5, y = pos.y + 0.5, z = pos.z + 0.5;
    const auto sound = [&](u32 id) {
        play_sound(id, cb::Sound::kSourceBlocks, x, y, z, 1.0f, 1.0f);
    };  // (playSound(null, pos, ..))
    // "player.awardStat(Stats.USE_CAULDRON); player.awardStat(Stats.ITEM_USED.get(itemUsed))", behind setItemInHand: what the
    // hand held before it.
    const auto counted = [&](stat::gen::Custom which, u32 used) {
        award_stat(pi, which);
        award_stat(pi, stat::used(used));
    };
    // emptyBucket: the bucket is empty, the cauldron is `full`.
    const auto fill = [&](BlockState full, u32 heard) {
        filled_result(pi, hand, ItemStack(gen::item::kBucket, 1));
        counted(stat::gen::kFillCauldron, item);
        set_block(pos, full);
        sound(heard);
        game_event(events::kFluidPlace, pos);
        return Used::kSuccess;
    };
    // fillBucket: all of it into the bucket, if the cauldron is full.
    const auto take = [&](bool full, u32 bucket, u32 heard) {
        if (!full) return Used::kPass;
        filled_result(pi, hand, ItemStack(bucket, 1));
        counted(stat::gen::kUseCauldron, item);
        set_block(pos, kEmptyCauldron);
        sound(heard);
        game_event(events::kFluidPickup, pos);
        return Used::kSuccess;
    };
    // isUnderWater: lava and snow go into no cauldron with water over it ("CONSUME").
    const auto under_water = [&] { return world::holds_water(state_for_client({pos.x, pos.y + 1, pos.z})); };
    if (item == gen::item::kWaterBucket) return fill(water_cauldron(3), gen::sound::kItemBucketEmpty);
    if (item == gen::item::kLavaBucket)
        return under_water() ? Used::kConsume : fill(kLavaCauldron, gen::sound::kItemBucketEmptyLava);
    if (item == gen::item::kPowderSnowBucket)
        return under_water() ? Used::kConsume : fill(snow_cauldron(3), gen::sound::kItemBucketEmptyPowderSnow);
    switch (what) {
        case kEmpty:  // a bottle of water: the first level
            if (item != gen::item::kPotion || !item::potion_facts(held).is_water()) return Used::kPass;
            filled_result(pi, hand, ItemStack(gen::item::kGlassBottle, 1));
            counted(stat::gen::kUseCauldron, item);
            set_block(pos, water_cauldron(1));
            sound(gen::sound::kItemBottleEmpty);
            game_event(events::kFluidPlace, pos);
            return Used::kSuccess;
        case kLava:
            return item == gen::item::kBucket ? take(true, gen::item::kLavaBucket, gen::sound::kItemBucketFillLava) : Used::kPass;
        case kSnow:
            return item == gen::item::kBucket
                       ? take(level_of(state) == 3, gen::item::kPowderSnowBucket, gen::sound::kItemBucketFillPowderSnow)
                       : Used::kPass;
        default: break;
    }
    // ---- water
    const u32 level = level_of(state);
    ItemStack& in_hand = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    if (item::is_washed_of_dye(item)) {  // dyedItemIteration: the stack itself, without its colour
        if (item::effective(held, comp::kDyedColor).state != item::Patches::State::kSet) return Used::kPass;
        change_component(in_hand, comp::kDyedColor, nullptr);
        touch_inventory(pi);
        award_stat(pi, stat::gen::kCleanArmor);
        lower_cauldron(state, pos);
        return Used::kSuccess;
    }
    if (item == gen::item::kBucket) return take(level == 3, gen::item::kWaterBucket, gen::sound::kItemBucketFill);
    if (item == gen::item::kGlassBottle) {
        filled_result(pi, hand, item::water_bottle());
        counted(stat::gen::kUseCauldron, item);
        lower_cauldron(state, pos);
        sound(gen::sound::kItemBottleFill);
        game_event(events::kFluidPickup, pos);
        return Used::kSuccess;
    }
    if (item == gen::item::kPotion) {
        if (level == 3 || !item::potion_facts(held).is_water()) return Used::kPass;
        filled_result(pi, hand, ItemStack(gen::item::kGlassBottle, 1));
        // "Stats.ITEM_USED.get(itemInHand.getItem())", of this one alone behind createFilledResult, which has taken one from that
        // very stack: of the last bottle nothing is left, and what is counted is air.
        counted(stat::gen::kUseCauldron, held.count() == 1 && !p.instabuild() ? gen::item::kAir : item);
        set_block(pos, static_cast<BlockState>(state + 1));  // "state.cycle(LEVEL)"
        sound(gen::sound::kItemBottleEmpty);
        game_event(events::kFluidPlace, pos);
        return Used::kSuccess;
    }
    if (is_banner(item)) {  // bannerInteraction: one of them, without its last pattern
        const item::Patches::Found patterns = item::effective(held, comp::kBannerPatterns);
        if (patterns.state != item::Patches::State::kSet) return Used::kPass;
        // BannerPatternLayers as it is kept: how many, then of each its pattern and its colour.
        Reader r(patterns.value);
        const u32 layers = r.varint();
        if (!r.ok || layers == 0) return Used::kPass;
        const u8* const first = r.p;
        for (u32 i = 0; i + 1 < layers; ++i) r.varint(), r.varint();
        if (!r.ok) return Used::kPass;
        std::vector<u8> value(static_cast<usize>(r.p - first) + 16);
        u8* out = put_varint(value.data(), layers - 1);
        out = std::copy(first, r.p, out);
        ItemStack cleaned(held.item(), 1, retained(held));
        const std::span<const u8> kept{value.data(), static_cast<usize>(out - value.data())};
        change_component(cleaned, comp::kBannerPatterns, &kept);
        filled_result(pi, hand, std::move(cleaned), false);
        award_stat(pi, stat::gen::kCleanBanner);
        lower_cauldron(state, pos);
        return Used::kSuccess;
    }
    if (item != gen::item::kShulkerBox && item::is_shulker_box(item)) {
        // shulkerBoxInteraction: "itemInHand.transmuteCopy(Blocks.SHULKER_BOX, 1)" - the plain box, with all it holds
        filled_result(pi, hand, ItemStack(gen::item::kShulkerBox, 1, item::sanitized(gen::item::kShulkerBox, retained(held))),
                      false);
        award_stat(pi, stat::gen::kCleanShulkerBox);
        lower_cauldron(state, pos);
        return Used::kSuccess;
    }
    return Used::kPass;
}

// AbstractCauldronBlock.tick - which a stalactite that drips asks for: if there is still one over it, with a
// fluid over that which this cauldron takes, it has a level more of it (receiveStalactiteDrip, and is heard to).
// Lava goes into an empty one alone; water into what holds water and is not full.
void Game::tick_cauldron(BlockState state, BlockPos pos) {
    BlockPos tip;
    if (!stalactite_over_cauldron(pos, tip)) return;
    const u32 dripped = stalactite_fluid(tip, nullptr);  // getCauldronFillFluidType
    const u32 what = content(state);
    if (dripped == fluid::kWater && (what == kEmpty || (what == kWater && level_of(state) < 3))) {
        const BlockState now = what == kEmpty ? water_cauldron(1) : static_cast<BlockState>(state + 1);
        set_block(pos, now);
        game_event(events::kBlockChange, pos, kNone, now);
        level_event(kLevelEventDripWater, pos, 0);
    } else if (dripped == fluid::kLava && what == kEmpty) {
        set_block(pos, kLavaCauldron);
        game_event(events::kBlockChange, pos, kNone, kLavaCauldron);
        level_event(kLevelEventDripLava, pos, 0);
    }
}

// PointedDripstoneBlock.findFillableCauldronBelowStalactiteTip's question: "canReceiveStalactiteDrip(fluid)" - which a
// full cauldron of water answers as one that is not.
bool Game::cauldron_takes_drip(BlockState state, u32 dripped) const {
    if (world::block_info_of(state).kind != block_kind::kCauldron) return false;
    const u32 what = content(state);
    return what == kEmpty || (what == kWater && dripped == fluid::kWater);
}

// LayeredCauldronBlock.getAnalogOutputSignal: its level; LavaCauldronBlock's: three; the empty one's: none.
u32 Game::cauldron_output_signal(BlockState state) const {
    switch (content(state)) {
        case kEmpty: return 0;
        case kLava: return 3;
        default: return level_of(state);
    }
}

// ---------------------------------------------------------------------------- rain

// CauldronBlock.handlePrecipitation, LayeredCauldronBlock's: now and then (shouldHandlePrecipitation: rain one
// time in twenty, snow one in ten) an empty one has a level of what falls, and one that holds that a level more.
void Game::handle_precipitation(BlockState state, BlockPos pos, bool snow) {
    const u32 what = content(state);
    if (what == kLava) return;
    if (random_float() >= (snow ? kSnowFillChance : kRainFillChance)) return;
    if (what == kEmpty)
        set_block(pos, snow ? snow_cauldron(1) : water_cauldron(1));
    else if (level_of(state) != 3 && (what == kSnow) == snow)
        set_block(pos, static_cast<BlockState>(state + 1));
    else
        return;
    game_event(events::kBlockChange, pos);
}

}  // namespace server
