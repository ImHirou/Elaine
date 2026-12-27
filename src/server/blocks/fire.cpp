// SPDX-License-Identifier: GPL-3.0-or-later
// Fire and soul fire: where one can be, what it is placed as, how fire ages, burns what burns beside it,
// spreads and goes out - and what lights one besides a player's hand: lava, an explosion.
//
// From the 26.3 jar, each function names the method it follows:
//   BaseFireBlock (getState, canBePlacedAt, onPlace), FireBlock (getStateForPlacement, getStateWithAge,
//   canSurvive, updateShape, onPlace, tick, checkBurnOut, getIgniteOdds, getBurnOdds, isValidFireLocation,
//   isNearRain), SoulFireBlock (canSurvive, updateShape)
//   ServerLevel.canSpreadFireAround, ChunkMap.anyPlayerCloseEnoughTo
//   LavaFluid (randomTick, hasFlammableNeighbours, isFlammable), ServerExplosion.createFire
//
// Which blocks burn, and how readily, is the jar's (gen::fire::kOdds: the two maps FireBlock.bootStrap
// fills). What a fire does to who is in it is physics' to find (phys: kInsideFire) and Game::tick_health's
// to deal; who lights one by hand is server/blocks/candles.cpp (use_lighter), a dispenser server/redstone/dispensers.cpp;
// that a fire put out by hand is heard is server/blocks/mining.cpp; where rain falls is Game::raining_at.
//
// A fire's tick draws from the level's random source, and so does everything else: no two servers burn a
// forest down the same way, and nothing here tries to.
//
// The portal a fire lights in a frame of obsidian (BaseFireBlock.onPlace, and canBePlacedAt's isPortal) is
// server/blocks/portal_blocks.cpp's.
//
// What is NOT here:
//   * fireballs, a campfire: none of them is here to light one (lightning does: server/lightning.cpp, bolt_lights);
#include <cmath>

#include "server/dimensions.hpp"
#include "server/game.hpp"

#include PROTO_GEN_BIOMES_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace environment = proto::gen::environment;
namespace props = proto::gen::props;
namespace st = world::state;

namespace {

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }

// FireBlock.getIgniteOdds(state) / getBurnOdds(state): the block's - and nothing of a state that is
// waterlogged, which of the blocks that burn is every state that holds a fluid (gen.py checks).
u32 ignite_odds(BlockState s) { return world::fluid_of(s) ? 0u : gen::fire::kOdds[world::block_of(s)].ignite; }
u32 burn_odds(BlockState s) { return world::fluid_of(s) ? 0u : gen::fire::kOdds[world::block_of(s)].burn; }
bool can_burn(BlockState s) { return ignite_odds(s) > 0; }  // FireBlock.canBurn
u32 fire_flags(BlockState s) { return gen::fire::kOdds[world::block_of(s)].flags; }

// FireBlock's state: age (0..15), then east, north, south, up, west - each true, false. No side downwards.
constexpr u32 kSideStride[6] = {0,
                                props::fire::kUpStride,
                                props::fire::kNorthStride,
                                props::fire::kSouthStride,
                                props::fire::kWestStride,
                                props::fire::kEastStride};
u32 fire_age(BlockState s) { return (s - props::fire::kFirst) / props::fire::kAgeStride; }
BlockState with_age(BlockState s, u32 age) { return static_cast<BlockState>(s + (age - fire_age(s)) * props::fire::kAgeStride); }

}  // namespace

// BaseFireBlock.getState: soul fire on what is of #soul_fire_base_blocks; else fire, as
// FireBlock.getStateForPlacement(level, pos) has it - without a side on what burns or holds it from
// below, and else with a side towards everything around that burns.
BlockState Game::fire_state(BlockPos pos) const {
    const BlockPos below{pos.x, pos.y - 1, pos.z};
    const BlockState under = state_for_client(below);
    if (fire_flags(under) & gen::fire::kSoulBase) return static_cast<BlockState>(gen::block::kSoulFire);
    BlockState state = static_cast<BlockState>(gen::block::kFire);  // (its default: no age, no side)
    if (can_burn(under) || face_sturdy_at(below, world::kUp)) return state;
    for (u32 dir = world::kUp; dir < 6; ++dir)
        if (can_burn(state_for_client(step(pos, dir)))) state = static_cast<BlockState>(state - kSideStride[dir]);
    return state;
}

// FireBlock.getStateWithAge: ...of that age, if it is fire.
BlockState Game::fire_with_age(BlockPos pos, u32 age) const {
    const BlockState state = fire_state(pos);
    return world::block_info_of(state).kind == block_kind::kFire ? with_age(state, age) : state;
}

// FireBlock.isValidFireLocation: something beside it, over it or under it burns.
bool Game::fire_valid_location(BlockPos pos) const {
    for (u32 dir = 0; dir < 6; ++dir)
        if (can_burn(state_for_client(step(pos, dir)))) return true;
    return false;
}

// FireBlock.canSurvive: on a whole face, or where something around it burns. SoulFireBlock.canSurvive: on
// what is of #soul_fire_base_blocks.
bool Game::fire_survives(BlockState state, BlockPos pos) const {
    const BlockPos below{pos.x, pos.y - 1, pos.z};
    if (world::block_info_of(state).kind == block_kind::kSoulFire)
        return (fire_flags(state_for_client(below)) & gen::fire::kSoulBase) != 0;
    return face_sturdy_at(below, world::kUp) || fire_valid_location(pos);
}

// FireBlock.updateShape: what it would be placed as here, at the age it has - or nothing, where it cannot
// stay. SoulFireBlock.updateShape: itself, or nothing.
BlockState Game::fire_update_shape(BlockState state, BlockPos pos) const {
    if (!fire_survives(state, pos)) return world::kAir;
    return world::block_info_of(state).kind == block_kind::kSoulFire ? state : fire_with_age(pos, fire_age(state));
}

// BaseFireBlock.onPlace: one that was no fire before lights the portal it is in the frame of, where it is in a
// dimension of portals (server/blocks/portal_blocks.cpp) - or else goes where it cannot be.
// FireBlock.onPlace: behind that it asks for its tick - whatever its age was changed from, and a portal or none.
void Game::fire_placed(BlockState state, BlockPos pos, BlockState old) {
    if (world::block_of(old) != world::block_of(state) && !light_nether_portal(pos) && !fire_survives(state, pos))
        remove_block(pos);
    if (world::block_info_of(state).kind == block_kind::kFire) schedule_tick(pos, state, 30 + static_cast<i32>(random_int(10)));
}

// BaseFireBlock.canBePlacedAt(level, pos, forwardDirection): in air, where the fire it would be can stay - or where it
// would light a portal (isPortal: server/blocks/portal_blocks.cpp), which is asked only where it could not stay.
bool Game::fire_can_be_placed_at(BlockPos pos, u32 forward) {
    return world::is_air(state_for_client(pos)) && (fire_survives(fire_state(pos), pos) || fire_is_portal(pos, forward));
}

// ServerLevel.canSpreadFireAround: the game rule fire_spread_radius_around_player - everywhere at -1, else
// within that many blocks of somebody who is no spectator (ChunkMap.anyPlayerCloseEnoughTo: from its feet to
// the block's corner).
bool Game::can_spread_fire_around(BlockPos pos) const {
    if (fire_spread_radius_ == -1) return true;
    const double radius = static_cast<double>(fire_spread_radius_);
    const u32 n = static_cast<u32>(players_.size());
    for (u32 pi = 0; pi < n; ++pi) {
        if (players_[pi].spectator()) continue;
        const double dx = ents_.x[pi] - static_cast<double>(pos.x), dy = ents_.y[pi] - static_cast<double>(pos.y),
                     dz = ents_.z[pi] - static_cast<double>(pos.z);
        if (std::sqrt(dx * dx + dy * dy + dz * dz) < radius) return true;
    }
    return false;
}

// FireBlock.isNearRain: rain falls on the block or on one of the four beside it.
bool Game::fire_near_rain(BlockPos pos) const {
    return raining_at(pos) || raining_at({pos.x - 1, pos.y, pos.z}) || raining_at({pos.x + 1, pos.y, pos.z}) ||
           raining_at({pos.x, pos.y, pos.z - 1}) || raining_at({pos.x, pos.y, pos.z + 1});
}

// FireBlock.getIgniteOdds(level, pos): of a block of air, how readily the likeliest of the six around it
// catches fire.
u32 Game::fire_ignite_odds_at(BlockPos pos) const {
    if (!world::is_air(state_for_client(pos))) return 0;
    u32 odds = 0;
    for (u32 dir = 0; dir < 6; ++dir) odds = std::max(odds, ignite_odds(state_for_client(step(pos, dir))));
    return odds;
}

// FireBlock.checkBurnOut: the block at `pos` burns away, by its odds in `chance` - into more fire, the younger
// the fire the likelier (and never in the rain), or into nothing. TNT goes off.
void Game::fire_check_burn_out(BlockPos pos, u32 chance, u32 age) {
    const BlockState old = state_for_client(pos);
    if (random_int(chance) >= burn_odds(old)) return;
    if (random_int(age + 10) < 5 && !raining_at(pos))
        set_block(pos, fire_with_age(pos, std::min(age + random_int(5) / 4, 15u)));
    else
        remove_block(pos);
    if (world::block_info_of(old).kind == block_kind::kTnt) prime_tnt(pos, 80, true);  // TntBlock.prime(level, pos)
}

// FireBlock.tick, every 30 to 39 ticks: where somebody is near enough (the game rule), it goes out where it
// cannot be, or in the rain; it ages; on nothing that burns it dies young, and old on what does; then the
// six blocks around it may burn away, and the air within one block of it - four above - may catch fire from
// what burns beside that. Written as vanilla has it, with what it does to a fire it has just put out.
void Game::tick_fire(BlockState state, BlockPos pos) {
    schedule_tick(pos, state, 30 + static_cast<i32>(random_int(10)));
    if (!can_spread_fire_around(pos)) return;
    if (!fire_survives(state, pos)) remove_block(pos);
    const BlockPos below{pos.x, pos.y - 1, pos.z};
    const bool infiniburn =  // "belowState.is(level.dimensionType().infiniburn())"
        LIKELY(dim_type_.infiniburn != gen::dimension::kOwnInfiniburn)
            ? (fire_flags(state_for_client(below)) & gen::fire::kInfiniburn[dim_type_.infiniburn]) != 0
            : burns_for_ever(state_for_client(below));
    const u32 age = fire_age(state);
    if (!infiniburn && raining() && fire_near_rain(pos) &&
        random_float() < 0.2f + static_cast<float>(static_cast<i32>(age)) * 0.03f) {
        remove_block(pos);
        return;
    }
    const u32 new_age = std::min(15u, age + random_int(3) / 2);
    // "level.setBlock(pos, state, 260)": no client is told (a fire looks the same at every age).
    if (age != new_age) set_block(pos, with_age(state, new_age), kUpdateAged);
    if (!infiniburn) {
        if (!fire_valid_location(pos)) {
            if (!face_sturdy_at(below, world::kUp) || age > 3) remove_block(pos);
            return;
        }
        if (age == 15 && random_int(4) == 0 && !can_burn(state_for_client(below))) {
            remove_block(pos);
            return;
        }
    }
    // EnvironmentAttributes.INCREASED_FIRE_BURNOUT, the biome's, of the cell of four blocks the fire is in.
    const bool increased_burnout =
        UNLIKELY(places_ != nullptr)
            ? says(of_place::kGameplayIncreasedFireBurnout, pos) != 0
            : environment::says(noise_biome_at(pos.x, pos.y, pos.z), environment::kAsksIncreasedFireBurnout, false);
    const u32 extra = increased_burnout ? 50 : 0;
    fire_check_burn_out({pos.x + 1, pos.y, pos.z}, 300 - extra, age);
    fire_check_burn_out({pos.x - 1, pos.y, pos.z}, 300 - extra, age);
    fire_check_burn_out(below, 250 - extra, age);
    fire_check_burn_out({pos.x, pos.y + 1, pos.z}, 250 - extra, age);
    fire_check_burn_out({pos.x, pos.y, pos.z - 1}, 300 - extra, age);
    fire_check_burn_out({pos.x, pos.y, pos.z + 1}, 300 - extra, age);
    const i32 difficulty = static_cast<i32>(difficulty_);  // Difficulty.getId
    for (i32 xx = -1; xx <= 1; ++xx) {
        for (i32 zz = -1; zz <= 1; ++zz) {
            for (i32 yy = -1; yy <= 4; ++yy) {
                if (xx == 0 && yy == 0 && zz == 0) continue;
                const u32 rate = yy > 1 ? 100u + static_cast<u32>(yy - 1) * 100u : 100u;
                const BlockPos test{pos.x + xx, pos.y + yy, pos.z + zz};
                const i32 ignite = static_cast<i32>(fire_ignite_odds_at(test));
                if (ignite <= 0) continue;
                i32 odds = (ignite + 40 + difficulty * 7) / (static_cast<i32>(age) + 30);
                if (increased_burnout) odds /= 2;
                if (odds <= 0 || static_cast<i32>(random_int(rate)) > odds) continue;
                if (raining() && fire_near_rain(test)) continue;
                set_block(test, fire_with_age(test, std::min(15u, age + random_int(5) / 4)));
            }
        }
    }
}

// LavaFluid.randomTick: where somebody is near enough, lava sets fire to the air over it - one to two steps
// up and aside, beside something that lava lights - or, one time in three, to the air on top of such a
// block beside it. (The fire on top of a block is the one BaseFireBlock.getState makes for the block's own
// place: vanilla asks it of `testPos`, not of the place above.)
void Game::lava_random_tick(BlockPos pos) {
    if (!can_spread_fire_around(pos)) return;
    const auto loaded = [&](BlockPos p) {  // Level.isLoaded
        return p.y >= world_.min_y() && p.y <= world_.max_y() && world_.find(p.x >> 4, p.z >> 4) != nullptr;
    };
    const auto flammable = [&](BlockPos p) {  // LavaFluid.isFlammable
        if (p.y >= world_.min_y() && p.y <= world_.max_y() && !world_.find(p.x >> 4, p.z >> 4)) return false;
        return (fire_flags(state_for_client(p)) & gen::fire::kIgnitedByLava) != 0;
    };
    const u32 passes = random_int(3);
    if (passes > 0) {
        BlockPos test = pos;
        for (u32 pass = 0; pass < passes; ++pass) {
            const i32 dx = static_cast<i32>(random_int(3)) - 1, dz = static_cast<i32>(random_int(3)) - 1;
            test = {test.x + dx, test.y + 1, test.z + dz};
            if (!loaded(test)) return;
            const BlockState state = state_for_client(test);
            if (world::is_air(state)) {
                bool beside = false;  // hasFlammableNeighbours
                for (u32 dir = 0; dir < 6 && !beside; ++dir) beside = flammable(step(test, dir));
                if (beside) {
                    set_block(test, fire_state(test));
                    return;
                }
            } else if (fire_flags(state) & gen::fire::kStopsLavaFire) {
                return;
            }
        }
        return;
    }
    for (u32 i = 0; i < 3; ++i) {
        const i32 dx = static_cast<i32>(random_int(3)) - 1, dz = static_cast<i32>(random_int(3)) - 1;
        const BlockPos test{pos.x + dx, pos.y, pos.z + dz};
        if (!loaded(test)) return;
        const BlockPos above{test.x, test.y + 1, test.z};
        if (world::is_air(state_for_client(above)) && flammable(test)) set_block(above, fire_state(test));
    }
}

// ServerExplosion.createFire: of the blocks the explosion reached, one in three that is air now, over a
// block that is whole (isSolidRender), is fire.
void Game::explosion_fire() {
    for (usize i = 0; i < blown_.size(); ++i) {  // (by index: a block that is set may do anything)
        const BlockPos pos{blown_[i].x, blown_[i].y, blown_[i].z};
        if (random_int(3) != 0 || !world::is_air(state_for_client(pos))) continue;
        if (!(st::kFaceFull[state_for_client({pos.x, pos.y - 1, pos.z})] & st::kSolidRender)) continue;
        set_block(pos, fire_state(pos));
    }
}

}  // namespace server
