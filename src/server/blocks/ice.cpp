// SPDX-License-Identifier: GPL-3.0-or-later
// Ice, which melts beside a light - frosted ice, the ice a frost walker leaves on water, which is water again in a few
// seconds - and brittle ice, which cracks under who walks on it, and breaks.
//
// From the 26.4 jar: IceBlock (randomTick, melt, meltsInto), CrackingIceBlock (slightlyMelt, propagateMelting), FrostedIceBlock
// (onPlace, tick, neighborChanged, fewerNeigboursThan, shouldEnvironmentIncreaseCracking, getTickDelay), BrittleIceBlock (stepOn,
// shouldEntityIncreaseCracking, melt, playCrackingIceParticle, getCrackingIceSound, meltsInto, getTickDelay). What cracks has
// four ages. Frosted ice, once placed, asks for a tick three to six seconds on; a tick makes it an age older if it is light
// enough where it is - the lighter the older it is - and, two times in three, only where fewer than four of its kind are around
// it; at its last age it melts instead, and each of its kind beside it is an age older with it. One that hears that the ice
// beside it went, and has fewer than two of its kind left around it, melts at once: a sheet of it goes from the edge in. Whatever
// a tick did not melt asks for the next one, one to two seconds on. Brittle ice minds no light: whoever lives and stands on it
// makes it an age older, once in twenty-four ticks - its scheduled tick does nothing but say that they are not over -, and at the
// last it breaks, and what is beside it is an age older.
//
// Who makes frosted ice: a frost walker (server/entities/boots.cpp), and a command. Brittle ice: water beside blue ice
// (server/blocks/fluids.cpp), the ice caves, a hand.
//
// What is NOT here: spawn protection ("isUnderSpawnProtection": no player cracks brittle ice there), which this server has
// nowhere.
#include "server/game.hpp"

namespace server {

using namespace proto;
using world::BlockState;
namespace blk = proto::gen::block;
namespace block_kind = proto::gen::block_kind;

namespace {

constexpr u32 kMaxAge = 3;         // CrackingIceBlock.MAX_AGE
constexpr i32 kBrittleDelay = 24;  // BrittleIceBlock.TICK_DELAY

}  // namespace

// IceBlock.melt: it is said to have gone; then there is water where it was - which hears of it at once, as of a neighbour's
// change
// ("level.neighborChanged(pos, water, null)") - or nothing, where water does not stay. BrittleIceBlock.melt: it breaks
// ("level.destroyBlock(pos, false)").
void Game::melt_ice(BlockPos pos) {
    const BlockState ice = world_.block(pos.x, pos.y, pos.z);
    if (world::block_info_of(ice).kind == block_kind::kBrittleIce) {
        break_block(pos, false);
        return;
    }
    game_event(events::kBlockDestroy, pos, kNone, ice);
    if (water_evaporates(pos)) {
        remove_block(pos);
        return;
    }
    const BlockState water = static_cast<BlockState>(blk::kWater);
    set_block(pos, water);
    add_update({NeighborUpdate::kSimple, kNoSide, 0, false, 0, static_cast<u16>(world::block_of(water)), pos, {}, 0, 0});
}

// IceBlock.randomTick: "if (level.getBrightness(LightLayer.BLOCK, pos) > 11 - state.getLightDampening()) melt(state, level,
// pos)" - the light of blocks alone: no sun melts it. (Frosted ice, whose class inherits it, has no random ticks.)
void Game::tick_ice(BlockState state, BlockPos pos) {
    if (static_cast<i32>(world_.light().light(world::LightEngine::kBlock, pos.x, pos.y, pos.z)) >
        11 - static_cast<i32>(world::dampening(state)))
        melt_ice(pos);
}

// CrackingIceBlock.slightlyMelt: an age older (a change no neighbour is told of: flags 2) - brittle ice is heard to crack, and
// the first time bits of it are seen to fly (playCrackingIceParticle: LevelEvent.PARTICLES_DESTROY_BLOCK, of what it was) - or,
// at the last, melted: true.
bool Game::slightly_melt(BlockState state, BlockPos pos) {
    const world::BlockInfo& info = world::block_info_of(state);
    const u32 age = state - info.first_state;
    if (age >= kMaxAge) {
        melt_ice(pos);
        return true;
    }
    set_block(pos, static_cast<BlockState>(state + 1), kUpdateClients);
    if (info.kind == block_kind::kBrittleIce) {
        play_sound(gen::sound::kBlockBrittleIceCrack, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f,
                   1.0f);
        if (age == 0) level_event(kLevelEventBlockBits, pos, state);
    }
    game_event(events::kBlockChange, pos, kNone, state);
    return false;
}

// CrackingIceBlock.propagateMelting: what melted takes its like beside it with it - each an age older, and what is left of it
// looks again (getTickDelay: brittle ice in twenty-four ticks, frosted ice in one to two seconds).
void Game::propagate_melting(BlockPos pos, u32 kind) {
    for (u32 dir = 0; dir < 6; ++dir) {  // Direction.values()
        const BlockPos at{pos.x + world::kStepX[dir], pos.y + world::kStepY[dir], pos.z + world::kStepZ[dir]};
        const BlockState beside = state_for_client(at);
        if (world::block_info_of(beside).kind == kind && !slightly_melt(beside, at)) schedule_tick(at, beside, crack_delay(kind));
    }
}

// getTickDelay, of the two ("Mth.nextInt(random, 20, 40)").
i32 Game::crack_delay(u32 kind) {
    return kind == block_kind::kBrittleIce ? kBrittleDelay : 20 + static_cast<i32>(random_int(21));
}

// BrittleIceBlock.stepOn: of whoever lives and stands on it - carefully or not -, but of #does_not_break_brittle_ice and, where
// mob_griefing is off, of all but players. While a tick is asked for nothing cracks.
void Game::brittle_ice_stepped_on(u32 row, BlockPos pos, BlockState state) {
    const u32 type = ents_.type[row];
    if (!entity_type::kInfo[type].living || world::tag::has(world::tag::entity_type::kDoesNotBreakBrittleIce, type)) return;
    if (!mob_griefing_ && row >= players_.size()) return;
    if (has_scheduled_tick(pos, state)) return;
    if (slightly_melt(state, pos)) propagate_melting(pos, block_kind::kBrittleIce);
    schedule_tick(pos, state, crack_delay(block_kind::kBrittleIce));
}

// FrostedIceBlock.fewerNeigboursThan: fewer than `limit` of the six blocks around it are frosted ice.
bool Game::fewer_frosted_than(BlockPos pos, u32 limit) const {
    u32 found = 0;
    for (u32 dir = 0; dir < 6; ++dir) {
        const BlockState s =
            state_for_client({pos.x + world::kStepX[dir], pos.y + world::kStepY[dir], pos.z + world::kStepZ[dir]});
        if (world::block_info_of(s).kind == block_kind::kFrostedIce && ++found >= limit) return false;
    }
    return true;
}

// FrostedIceBlock.tick, shouldEnvironmentIncreaseCracking: "level.dimension() == Level.END ?
// level.getBrightness(LightLayer.BLOCK, pos) : level.getMaxLocalRawBrightness(pos)" - a block's light or the sky's, less what the
// time of day takes; in the end, whose sky is as bright at any hour, a block's alone. (By its name: a data pack's dimension of
// the end's type is not the end.)
void Game::tick_frosted_ice(BlockState state, BlockPos pos) {
    const i32 age = static_cast<i32>(state - world::block_info_of(state).first_state);
    if ((random_int(3) == 0 || fewer_frosted_than(pos, 4)) &&
        static_cast<i32>(dimension_ == kEndDimension
                             ? u32{world_.light().light(world::LightEngine::kBlock, pos.x, pos.y, pos.z)}
                             : raw_brightness(pos)) > 11 - age - static_cast<i32>(world::dampening(state)) &&
        slightly_melt(state, pos))
        return propagate_melting(pos, block_kind::kFrostedIce);
    schedule_tick(pos, state, crack_delay(block_kind::kFrostedIce));
}

}  // namespace server
