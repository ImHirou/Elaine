// SPDX-License-Identifier: GPL-3.0-or-later
// Eggs: a turtle's, a sniffer's, and frogspawn.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   TurtleEggBlock (getStateForPlacement, onPlace, randomTick, shouldUpdateHatchLevel, onSand, stepOn, fallOn,
//   destroyEgg, canDestroyEgg, decreaseEggs, playerDestroy)
//   SnifferEggBlock (onPlace, hatchBoost, tick)
//   FrogspawnBlock (canSurvive, mayPlaceOn, onPlace, tick, hatchFrogspawn, spawnTadpoles)
//
// What hatches is an entity as /summon makes one. A small sniffer, a small turtle and a tadpole, which grows into a frog, have
// their minds (server/mobs/mob_sniffer.cpp, mob_turtle.cpp, mob_tadpole.cpp). The two that are not grown up grow
// (server/mobs/ageable.cpp).
//
// What is NOT here:
//   * spawn protection (canDestroyEgg; a zombie that sets out to break one: server/mobs/goals_blocks.cpp);
//   * a falling block that lands in frogspawn (entityInside).
#include <algorithm>

#include "server/clock.hpp"
#include "server/game.hpp"
#include "server/mobs/goals.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace entity_type = proto::gen::entity_type;
namespace props = proto::gen::props;

namespace {

constexpr u32 kLevelEventTurtleEggPlacement = 2012;  // LevelEvent.PARTICLES_TURTLE_EGG_PLACEMENT
constexpr u32 kLevelEventEggCrack = 3009;            // LevelEvent.PARTICLES_EGG_CRACK
constexpr i32 kSnifferHatchTicks = 24000, kSnifferBoostedHatchTicks = 12000, kSnifferHatchOffset = 300;
constexpr i32 kFrogspawnMinDelay = 3600, kFrogspawnMaxDelay = 12000;
constexpr i32 kTurtleBabyAge = -24000;  // AgeableMob.BABY_START_AGE ("turtle.setAge(-24000)")

u32 eggs_of(BlockState state, const BlockInfo& info) { return (state - info.first_state) / props::turtle_egg::kEggsStride + 1; }
u32 hatch_of(BlockState state, const BlockInfo& info) { return (state - info.first_state) % props::turtle_egg::kEggsStride; }

}  // namespace

// TurtleEggBlock.getStateForPlacement: one more onto the eggs that are there, up to four - else one.
BlockState Game::turtle_egg_for_placement(const BlockInfo& block, BlockPos at) const {
    const BlockState there = state_for_client(at);
    if (world::block_of(there) != world::block_of(block.default_state)) return block.default_state;
    return eggs_of(there, block) < 4 ? static_cast<BlockState>(there + props::turtle_egg::kEggsStride) : there;
}

// FrogspawnBlock.mayPlaceOn: on a source of water, with nothing wet in its own place.
bool Game::frogspawn_survives(BlockPos pos) const {
    const BlockState below = state_for_client({pos.x, pos.y - 1, pos.z});
    return (world::fluid_is(below, world::tag::fluid::kSupportsFrogspawn) ||
            world::is(below, world::tag::block::kSupportsFrogspawn)) &&
           !world::fluid_of(state_for_client(pos));
}

// onPlace of the three - of every state that is set, a later one of the same block too.
void Game::egg_placed(BlockState state, const BlockInfo& info, BlockPos pos) {
    const BlockState below = state_for_client({pos.x, pos.y - 1, pos.z});
    switch (info.kind) {
        case block_kind::kTurtleEgg:  // on sand it is seen to settle
            if (world::is(below, gen::attached::kSand)) level_event(kLevelEventTurtleEggPlacement, pos, 15);
            break;
        case block_kind::kSnifferEgg: {  // a third of its time to the next crack - of half the time on moss - and a little more
            const bool boosted = world::is(below, gen::attached::kSnifferEggBoost);
            if (boosted) level_event(kLevelEventEggCrack, pos, 0);
            game_event(events::kBlockPlace, pos, kNone, state);
            schedule_tick(pos, state,
                          (boosted ? kSnifferBoostedHatchTicks : kSnifferHatchTicks) / 3 +
                              static_cast<i32>(random_int(kSnifferHatchOffset)));
            break;
        }
        default:  // FrogspawnBlock: "random.nextInt(minHatchTickDelay, maxHatchTickDelay)"
            schedule_tick(pos, state, kFrogspawnMinDelay + static_cast<i32>(random_int(kFrogspawnMaxDelay - kFrogspawnMinDelay)));
            break;
    }
}

// SnifferEggBlock.tick: a crack more, twice - and then the egg is gone and a small sniffer stands in its place.
// FrogspawnBlock.tick: gone, and where it could stay two to five tadpoles are in the water under it.
void Game::tick_egg(BlockState state, const BlockInfo& info, BlockPos pos) {
    const double cx = pos.x + 0.5, cy = pos.y + 0.5, cz = pos.z + 0.5;
    if (info.kind == block_kind::kSnifferEgg) {
        const float pitch = 0.9f + random_float() * 0.2f;
        if (state - info.first_state < 2) {
            play_sound(gen::sound::kBlockSnifferEggCrack, cb::Sound::kSourceBlocks, cx, cy, cz, 0.7f, pitch);
            set_block(pos, static_cast<BlockState>(state + props::sniffer_egg::kHatchStride), kUpdateClients);
            return;
        }
        play_sound(gen::sound::kBlockSnifferEggHatch, cb::Sound::kSourceBlocks, cx, cy, cz, 0.7f, pitch);
        break_block(pos, false);
        if (ents_.full()) return;  // (EntityType.create gave none)
        // "Mth.wrapDegrees(level.getRandom().nextFloat() * 360.0f)"
        float yaw = random_float() * 360.0f;
        if (yaw >= 180.0f) yaw = yaw - 360.0f;
        // "sniffer.setBaby(true)"
        set_age(ents_.by_slot(summon(entity_type::kSniffer, cx, cy, cz, yaw)), baby_start_age(entity_type::kSniffer));
        return;
    }
    const bool stays = frogspawn_survives(pos);
    break_block(pos, false);
    if (!stays) return;
    play_sound(gen::sound::kBlockFrogspawnHatch, cb::Sound::kSourceBlocks, cx, cy, cz, 1.0f, 1.0f);
    // spawnTadpoles: "random.nextInt(2, 6)" of them, each somewhere over the block (getRandomTadpolePositionOffset),
    // half a block down, turned any way - and never to be taken away for being far from everybody.
    const u32 count = 2 + random_int(4);
    for (u32 i = 0; i < count && !ents_.full(); ++i) {
        const double x = pos.x + std::clamp(random_double(), 0.20000000298023224, 0.7999999970197678);
        const double z = pos.z + std::clamp(random_double(), 0.20000000298023224, 0.7999999970197678);
        const float yaw = static_cast<float>(1 + random_int(360));
        const u32 row = ents_.by_slot(summon(entity_type::kTadpole, x, pos.y - 0.5, z, yaw));
        ents_.make_cold(row).bits |= entity::cold::kPersistent;
    }
}

// TurtleEggBlock.randomTick: where the hour has it (shouldUpdateHatchLevel: the dimension's
// turtle_egg_hatch_chance - in the overworld certain for a while before dawn, one in five hundred else) an egg on
// sand cracks, twice - and then each egg of the block is a small turtle.
void Game::tick_turtle_egg(BlockState state, BlockPos pos) {
    const float chance = UNLIKELY(places_ != nullptr)
                             ? says_number(of_place::kGameplayTurtleEggHatchChance, pos)
                             : turtle_egg_hatch_chance(dim_.type, clocks_[reg::world_clock::kOverworld].total_ticks);
    if (!(chance > 0.0f && random_float() < chance)) return;
    if (!world::is(state_for_client({pos.x, pos.y - 1, pos.z}), gen::attached::kSand)) return;
    const BlockInfo& info = world::block_info_of(state);
    const double cx = pos.x + 0.5, cy = pos.y + 0.5, cz = pos.z + 0.5;
    const float pitch = 0.9f + random_float() * 0.2f;
    if (hatch_of(state, info) < 2) {
        play_sound(gen::sound::kEntityTurtleEggCrack, cb::Sound::kSourceBlocks, cx, cy, cz, 0.7f, pitch);
        set_block(pos, static_cast<BlockState>(state + props::turtle_egg::kHatchStride), kUpdateClients);
        game_event(events::kBlockChange, pos, kNone, state);
        return;
    }
    play_sound(gen::sound::kEntityTurtleEggHatch, cb::Sound::kSourceBlocks, cx, cy, cz, 0.7f, pitch);
    remove_block(pos);
    game_event(events::kBlockDestroy, pos, kNone, state);
    for (u32 i = 0; i < eggs_of(state, info); ++i) {
        level_event(kLevelEventDestroyBlock, pos, state);
        if (ents_.full()) continue;
        const u32 slot = summon(entity_type::kTurtle, pos.x + 0.3 + static_cast<double>(i) * 0.2, pos.y, pos.z + 0.3, 0.0f);
        set_age(ents_.by_slot(slot), kTurtleBabyAge);
        own<TurtleOwn>(*mind_of(slot), mobs::kClassTurtle).home = pos;  // "turtle.setHomePos(pos)": where it will lay its own
    }
}

// TurtleEggBlock.decreaseEggs: one egg fewer - heard, and seen to break - and of the last one nothing is left.
// `state`: the eggs as they were, wherever they are now (a player's breaking has taken the block already).
void Game::decrease_eggs(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    play_sound(gen::sound::kEntityTurtleEggBreak, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 0.7f,
               0.9f + random_float() * 0.2f);
    if (eggs_of(state, info) <= 1) {
        break_block(pos, false);
        return;
    }
    set_block(pos, static_cast<BlockState>(state - props::turtle_egg::kEggsStride), kUpdateClients);
    game_event(events::kBlockDestroy, pos, kNone, state);
    level_event(kLevelEventDestroyBlock, pos, state);
}

// TurtleEggBlock.destroyEgg, under what steps on the eggs (one time in a hundred) or comes down on them (one in
// three): whatever lives, but a turtle and a bat (canDestroyEgg) - and of all but players, while the rule mob_griefing holds.
void Game::trample_egg(u32 row, BlockPos pos, u32 randomness) {
    const BlockState state = state_for_client(pos);
    if (world::block_info_of(state).kind != block_kind::kTurtleEgg) return;
    const u32 type = ents_.type[row];
    if (type == entity_type::kTurtle || type == entity_type::kBat || !living(row)) return;
    if (!mob_griefing_ && row >= players_.size()) return;
    if (random_int(randomness) == 0) decrease_eggs(state, pos);
}

}  // namespace server
