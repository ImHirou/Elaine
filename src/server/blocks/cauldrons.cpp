// SPDX-License-Identifier: GPL-3.0-or-later
// Cauldrons: the empty one, and what it is with water, lava or powder snow in it.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   AbstractCauldronBlock (useItemOn, tick), CauldronBlock (shouldHandlePrecipitation, handlePrecipitation,
//   receiveStalactiteDrip), LayeredCauldronBlock (handleEntityOnFireInside, lowerFillLevel, handlePrecipitation,
//   receiveStalactiteDrip, getAnalogOutputSignal), LavaCauldronBlock.getAnalogOutputSignal
//   CauldronInteractions (bootStrap and its lambdas, fillBucket, emptyBucket, the three fill...Interactions,
//   shulkerBoxInteraction, bannerInteraction, dyedItemIteration, isUnderWater), CauldronInteraction.Dispatcher.get
//   ItemUtils.createFilledResult (Game::filled_result), ServerLevel.tickChunk and tickPrecipitation - of the latter
//   what a cauldron is told - and Biome.getPrecipitationAt
// What is in one does to an entity is physics' (phys::check_inside_leg: kInsideCauldron, kInsideLavaCauldron); what
// drips into one is a stalactite's to say (server/blocks/speleothems.cpp).
//
// Which chunks the rain is asked about: vanilla draws a column in every chunk that ticks, and only a cauldron
// under it does anything about it - so the chunks that may hold one are listed (when one is set, when a chunk comes
// with one) and the others are not drawn for.
//
// What is NOT here:
//   * the rest of tickPrecipitation: water that freezes and snow that lies down where it is cold;
//   * statistics (USE_CAULDRON, FILL_CAULDRON, CLEAN_ARMOR, CLEAN_BANNER, CLEAN_SHULKER_BOX).
#include "item/codec.hpp"
#include "server/game.hpp"
#include "worldgen/material.hpp"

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
constexpr u32 kPotionWater = 0;                                         // Potions.WATER, as minecraft:potion has it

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

// PotionContents.is(Potions.WATER), of the stack's potion_contents (as its StreamCodec has it: the potion first).
bool is_water_potion(const ItemStack& stack) {
    const item::Patches::Found f = item::effective(stack, comp::kPotionContents);
    if (f.state != item::Patches::State::kSet || f.value.empty()) return false;
    Reader r(f.value);
    return r.u8v() != 0 && r.varint() == kPotionWater && r.ok;
}
// PotionContents.createItemStack(Items.POTION, Potions.WATER): the potion, no colour, no effects, no name.
ItemStack water_bottle() {
    ItemStack stack(gen::item::kPotion, 1);
    u8 value[16];  // (put_varint stores eight bytes, whatever the number's length)
    u8* p = value;
    *p++ = 1;
    p = put_varint(p, kPotionWater);
    *p++ = 0, *p++ = 0, *p++ = 0;
    const std::span<const u8> contents{value, static_cast<usize>(p - value)};
    change_component(stack, comp::kPotionContents, &contents);
    return stack;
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
// (LayeredCauldronBlock.handleEntityOnFireInside).
void Game::melt(BlockPos pos) {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (world::block_info_of(state).kind != block_kind::kCauldron) {
        break_block(pos, false);
        return;
    }
    switch (content(state)) {
        case kWater: lower_cauldron(state, pos); break;
        case kSnow: lower_cauldron(water_cauldron(level_of(state)), pos); break;
        default: break;
    }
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
    // emptyBucket: the bucket is empty, the cauldron is `full`.
    const auto fill = [&](BlockState full, u32 heard) {
        filled_result(pi, hand, ItemStack(gen::item::kBucket, 1));
        set_block(pos, full);
        sound(heard);
        game_event(events::kFluidPlace, pos);
        return Used::kSuccess;
    };
    // fillBucket: all of it into the bucket, if the cauldron is full.
    const auto take = [&](bool full, u32 bucket, u32 heard) {
        if (!full) return Used::kPass;
        filled_result(pi, hand, ItemStack(bucket, 1));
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
            if (item != gen::item::kPotion || !is_water_potion(held)) return Used::kPass;
            filled_result(pi, hand, ItemStack(gen::item::kGlassBottle, 1));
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
        lower_cauldron(state, pos);
        return Used::kSuccess;
    }
    if (item == gen::item::kBucket) return take(level == 3, gen::item::kWaterBucket, gen::sound::kItemBucketFill);
    if (item == gen::item::kGlassBottle) {
        filled_result(pi, hand, water_bottle());
        lower_cauldron(state, pos);
        sound(gen::sound::kItemBottleFill);
        game_event(events::kFluidPickup, pos);
        return Used::kSuccess;
    }
    if (item == gen::item::kPotion) {
        if (level == 3 || !is_water_potion(held)) return Used::kPass;
        filled_result(pi, hand, ItemStack(gen::item::kGlassBottle, 1));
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
        lower_cauldron(state, pos);
        return Used::kSuccess;
    }
    if (item != gen::item::kShulkerBox && item::is_shulker_box(item)) {
        // shulkerBoxInteraction: "itemInHand.transmuteCopy(Blocks.SHULKER_BOX, 1)" - the plain box, with all it holds
        filled_result(pi, hand, ItemStack(gen::item::kShulkerBox, 1, item::sanitized(gen::item::kShulkerBox, retained(held))),
                      false);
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

// A cauldron was set at `pos`, or a chunk came with one: its chunk is asked about the rain from now on.
void Game::note_cauldron(i32 cx, i32 cz) {
    for (const ChunkXz& c : rained_chunks_)
        if (c.x == cx && c.z == cz) return;
    rained_chunks_.push_back({cx, cz});
}

// A chunk that has just entered the world: does it hold a cauldron? (By its sections' palettes.)
void Game::find_cauldrons(const world::Chunk& c) {
    const auto is = [](BlockState s) { return world::block_info_of(s).kind == block_kind::kCauldron; };
    for (u32 si = 0; si < c.sections_count; ++si) {
        const world::Section& s = c.sections[si];
        bool found = false;
        if (s.bits == 0) {
            found = is(s.single);
        } else if (s.bits == world::Section::kDirectBits) {
            for (u32 i = 0; i < world::Section::kVolume && !found; ++i) found = is(s.get(i));
        } else {
            const u16* refs = s.refs();
            for (u32 i = 0; i < s.palette_len && !found; ++i) found = refs[i] && is(s.palette[i]);
        }
        if (found) return note_cauldron(c.x, c.z);
    }
}

// ServerLevel.tickChunk, "iceandsnow", in the rain: random-tick-speed times a tick, one time in forty-eight, a
// column of each chunk that is simulated is picked and what stands highest in it is told of what falls there
// (tickPrecipitation: Block.handlePrecipitation, which only cauldrons have) - of the chunks that may hold one.
// A chunk that is gone leaves the list here.
void Game::tick_precipitation() {
    if (LIKELY(rained_chunks_.empty()) || !raining()) return;
    const u32 speed = static_cast<u32>(random_tick_speed_);
    for (usize k = 0; k < rained_chunks_.size();) {
        const ChunkXz at = rained_chunks_[k];
        const world::Chunk* c = world_.find(at.x, at.z);
        if (!c) {
            rained_chunks_[k] = rained_chunks_.back();
            rained_chunks_.pop_back();
            continue;
        }
        ++k;
        if (!world_.ticks_at_random(*c)) continue;  // (ServerLevel.tickChunk has both)
        for (u32 i = 0; i < speed; ++i) {
            if (random_int(48) != 0) continue;
            const u32 lx = random_int(16), lz = random_int(16);
            // getHeightmapPos(MOTION_BLOCKING, pos).below(): the highest block that stops what moves
            const u32 top = c->motion_blocking.get(lx + lz * 16);
            if (top == 0) continue;
            const BlockPos below{at.x * 16 + static_cast<i32>(lx), world_.min_y() + static_cast<i32>(top) - 1,
                                 at.z * 16 + static_cast<i32>(lz)};
            const BlockState state = world_.block(below.x, below.y, below.z);
            if (world::block_info_of(state).kind != block_kind::kCauldron) continue;
            // Biome.getPrecipitationAt(belowPos), of the biome over it: none, or snow where it is cold, or rain
            const u16 biome = biome_at(below.x, below.y + 1, below.z);
            if (!worldgen::has_precipitation(biome)) continue;
            handle_precipitation(state, below, !worldgen::warm_enough_to_rain(biome, below.x, below.y, below.z));
        }
    }
}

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
