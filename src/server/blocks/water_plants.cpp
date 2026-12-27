// SPDX-License-Identifier: GPL-3.0-or-later
// What lives in the sea: corals, seagrass, sea pickles - and bone meal on the ground under water.
//
// From the 26.3 jar; each function names the method it follows:
//   CoralBlock; BaseCoralPlantTypeBlock (scanForWater, tryScheduleDieTick) and what is one - BaseCoralPlantBlock,
//   BaseCoralFanBlock, BaseCoralWallFanBlock, the dead; CoralPlantBlock, CoralFanBlock, CoralWallFanBlock, the
//   living; StandingAndWallBlockItem.getPlacementState (a fan's item)
//   SeagrassBlock, SeaPickleBlock (their hooks, and what bone meal does to them)
//   BoneMealItem.growWaterPlant
//
// A coral lives while water touches it: in its own block, or in one of the six around it. One that hears of a
// change (updateShape), or is placed, and finds none asks for a tick three to five seconds on, and is its dead
// block then - dry - if there is still none. The dead ask nothing.
//
// What is NOT here: the biome a block stands in is the one of its cell of four blocks (Game::biome_at), where
// vanilla's BiomeManager moves the cells' edges about by the seed - bone meal at the very edge of a warm ocean
// may grow seagrass where vanilla grew coral.
#include "base/among.hpp"
#include "proto/tags.hpp"
#include "server/game.hpp"

#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace blk = proto::gen::block;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace st = world::state;

namespace {

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }

// BaseCoralWallFanBlock's state: facing (north, south, west, east - Direction's own order), waterlogged.
u32 wall_fan_facing(BlockState s, const BlockInfo& info) {
    return world::kNorth + (s - info.first_state) / props::coral_wall_fan::kFacingStride;
}
// "fluidState.is(FluidTags.WATER) && fluidState.isFull()"
bool full_water(BlockState s) { return (st::kHolds[s] & st::kFullWater) != 0; }
// "state.is(Blocks.WATER)": the block of water, of any level
bool water_block(BlockState s) { return world::block_of(s) == world::block_of(static_cast<BlockState>(blk::kWater)); }

}  // namespace

// ---------------------------------------------------------------------------- corals

// CoralBlock.scanForWater / BaseCoralPlantTypeBlock.scanForWater: water in it (a block of coral holds none),
// or in one of the six blocks around it.
bool Game::coral_wet(BlockState state, BlockPos pos) const {
    if (world::holds_water(state)) return true;
    for (u32 dir = 0; dir < 6; ++dir)
        if (world::holds_water(state_for_client(step(pos, dir)))) return true;
    return false;
}

// tryScheduleDieTick: "ticks.scheduleTick(pos, this, 60 + random.nextInt(40))" where no water touches it.
void Game::coral_die_tick(BlockState state, BlockPos pos) {
    if (!coral_wet(state, pos)) schedule_tick(pos, state, 60 + static_cast<i32>(random_int(40)));
}

// BaseCoralPlantTypeBlock.canSurvive: on a whole face - BaseCoralWallFanBlock's: against one.
bool Game::coral_survives(BlockState state, const BlockInfo& info, BlockPos pos) const {
    if (info.kind == block_kind::kCoralWallFan) {
        const u32 facing = wall_fan_facing(state, info);
        return face_sturdy_at(step(pos, world::opposite(facing)), facing);
    }
    return face_sturdy_at({pos.x, pos.y - 1, pos.z}, world::kUp);
}

// updateShape of the seven classes: gone with what holds it; and the living look for water (alt[2]: what it
// dies into - the dead have none).
BlockState Game::coral_update(BlockState state, const BlockInfo& info, BlockPos pos, u32 dir) {
    if (info.kind == block_kind::kCoral && dir == world::kDown && !coral_survives(state, info, pos)) return world::kAir;
    if (info.kind == block_kind::kCoralWallFan && world::opposite(dir) == wall_fan_facing(state, info) &&
        !coral_survives(state, info, pos))
        return world::kAir;
    if (info.alt[2]) coral_die_tick(state, pos);
    return state;
}

// tick of the living: still no water - it is its dead block, dry, turned as it was. ("setBlock(pos, dead, 2)".)
void Game::tick_coral(BlockState state, const BlockInfo& info, BlockPos pos) {
    if (!info.alt[2] || coral_wet(state, pos)) return;
    const BlockState dead =
        info.kind == block_kind::kCoralBlock
            ? static_cast<BlockState>(info.alt[2])
            : static_cast<BlockState>(info.alt[2] + ((state - info.first_state) | 1u));  // waterlogged: true, false
    set_block(pos, dead, kUpdateClients);
}

// BaseCoralPlantTypeBlock.getStateForPlacement - wet in water that fills its place - and, of a fan,
// StandingAndWallBlockItem.getPlacementState over it: the first of the directions its player looks along that it
// can be at - down: standing; to a side: on that wall, if BaseCoralWallFanBlock.getStateForPlacement found one that
// holds it (the first it looks at); never up.
BlockState Game::coral_for_placement(u32 pi, const sb::UseItemOn& u, const BlockInfo& block, u32 kind, BlockPos at,
                                     bool replacing_clicked) const {
    const u32 dry = full_water(state_for_client(at)) ? 0 : 1;
    if (kind == world::block_flag::kPlaceCoral) return static_cast<BlockState>(block.first_state + dry);
    const BlockInfo& wall_block = world::block_info_of(static_cast<BlockState>(block.alt[1]));
    u32 dirs[6];
    placement_directions(pi, u.direction, replacing_clicked, dirs);
    BlockState wall = world::Section::kNoState;
    for (const u32 dir : dirs) {
        if (dir < world::kNorth) continue;
        const BlockState s = static_cast<BlockState>(
            block.alt[1] + (world::opposite(dir) - world::kNorth) * props::coral_wall_fan::kFacingStride + dry);
        if (coral_survives(s, wall_block, at)) {
            wall = s;
            break;
        }
    }
    for (const u32 dir : dirs) {
        if (dir == world::kUp) continue;
        const BlockState possible = dir == world::kDown ? static_cast<BlockState>(block.alt[0] + dry) : wall;
        if (possible != world::Section::kNoState && can_survive(possible, at)) return possible;
    }
    return world::Section::kNoState;
}

// ---------------------------------------------------------------------------- seagrass, sea pickles

// SeaPickleBlock.getStateForPlacement: one more onto the pickles that are there; else one, wet in a source of
// water ("replacedFluidState.is(Fluids.WATER)").
BlockState Game::sea_pickle_for_placement(const BlockInfo& block, BlockPos at) const {
    const BlockState there = state_for_client(at);
    if (world::block_of(there) == world::block_of(static_cast<BlockState>(block.first_state)))
        return static_cast<BlockState>(there + (sea_pickles(there, block) < 4 ? props::sea_pickle::kPicklesStride : 0));
    return static_cast<BlockState>(block.first_state + (world::holds_water_source(there) ? 0 : 1));
}

// SeaPickleBlock.mayPlaceOn, of the block under it: the top of its collision shape is not empty, or its upper
// face is whole ("!getCollisionShape().getFaceShape(UP).isEmpty() || isFaceSturdy(UP)").
bool Game::sea_pickle_survives(BlockPos pos) const {
    const BlockState below = state_for_client({pos.x, pos.y - 1, pos.z});
    if (world::face_sturdy(below, world::kUp)) return true;
    bool dynamic = false;
    for (const world::Box& b : world::collision_boxes(below, dynamic))
        if (b.max[1] >= 1.0) return true;
    return false;
}

// `pickles`: 1..4
u32 Game::sea_pickles(BlockState state, const BlockInfo& info) {
    return (state - info.first_state) / props::sea_pickle::kPicklesStride + 1;
}

// SeagrassBlock.performBonemeal: the tall one - where a block of water is on it (isValidBonemealTarget).
bool Game::meal_seagrass(BlockPos pos, BlockState tall) {
    const BlockPos above{pos.x, pos.y + 1, pos.z};
    if (!water_block(state_for_client(above))) return false;
    set_block(pos, tall, kUpdateClients);
    set_block(above, static_cast<BlockState>(tall - props::double_plant::kHalfStride), kUpdateClients);
    return true;
}

// SeaPickleBlock.performBonemeal, of one that is alive (wet) on a block of coral: four where it stands, and
// around it - a diamond five across, its own level and the one below - one time in six one to four more in each
// block of water over coral.
bool Game::meal_sea_pickle(BlockState state, const BlockInfo& info, BlockPos pos) {
    const auto on_coral = [&](BlockPos p) {
        return world::is(state_for_client({p.x, p.y - 1, p.z}), world::tag::block::kCoralBlocks);
    };
    if (!world::holds_water(state) || !on_coral(pos)) return false;
    i32 z_span = 1, z_off = 0;
    for (i32 x = 0; x < 5; ++x) {
        for (i32 z = 0; z < z_span; ++z) {
            for (i32 y = pos.y - 1; y < pos.y + 1; ++y) {
                const BlockPos p{pos.x - 2 + x, y, pos.z - z_off + z};
                if (p == pos) continue;
                if (random_int(6) != 0 || !water_block(state_for_client(p)) || !on_coral(p)) continue;
                set_block(p, static_cast<BlockState>(info.first_state + random_int(4) * props::sea_pickle::kPicklesStride));
            }
        }
        if (x < 2)
            z_span += 2, ++z_off;
        else
            z_span -= 2, --z_off;
    }
    set_block(pos,
              static_cast<BlockState>(info.first_state + 3 * props::sea_pickle::kPicklesStride + (state - info.first_state) % 2),
              kUpdateClients);
    return true;
}

// ---------------------------------------------------------------------------- bone meal under water

// BoneMealItem.growWaterPlant: on a block of water that fills its place, 128 tries - each a walk of up to seven
// steps from it, given up at a wall - at seagrass; in a biome that makes corals of bone meal (the warm ocean), a
// coral fan on the wall that was clicked the first time, and one time in four something of #underwater_bonemeals
// afterwards. Where the thing can stand and the place is such water, it is set; where seagrass stands already,
// it grows tall one time in ten. (`face`: that was clicked - world::kDown for none, a dispenser's: no fan is set for either.)
bool Game::grow_water_plant(BlockPos pos, u32 face) {
    // (HorizontalDirectionalBlock.FACING: north, south, west, east, as Direction has them. A `facing` that can be up is another.)
    const auto has_facing = [](BlockState s) {
        return world::property_value(s, "facing") != world::kNoId && world::with_property(s, "facing", 4) == s &&
               world::with_property(s, "facing", 5) == s;
    };
    const auto turned = [&](BlockState s, u32 dir) {
        return has_facing(s) ? world::with_property(s, "facing", dir - world::kNorth) : s;
    };
    const BlockState at = state_for_client(pos);
    if (!water_block(at) || !full_water(at)) return false;
    for (u32 j = 0; j < 128; ++j) {
        BlockPos test = pos;
        BlockState grow = static_cast<BlockState>(blk::kSeagrass);
        bool walled = false;
        for (u32 i = 0; i < j / 16 && !walled; ++i) {
            const i32 dx = static_cast<i32>(random_int(3)) - 1;
            const i32 dy_a = static_cast<i32>(random_int(3)) - 1, dy_b = static_cast<i32>(random_int(3));
            const i32 dz = static_cast<i32>(random_int(3)) - 1;
            test = {test.x + dx, test.y + dy_a * dy_b / 2, test.z + dz};
            // BlockState.isCollisionShapeFullBlock
            walled = (gen::physics::kState[state_for_client(test)] & gen::physics::kShapeMask) == gen::physics::kShapeCube;
        }
        if (walled) continue;
        // "BuiltInRegistries.BLOCK.getRandomElementOf(tag, random).map(b -> b.defaultBlockState()).orElse(stateToGrow)"
        const auto one_of = [&](std::string_view tag) {
            const proto::Tags::Tag* const its = proto::tags().find("minecraft:block", tag);
            if (its && !its->members.empty())
                grow = world::block_info(its->members[random_int(static_cast<u32>(its->members.size()))]).default_state;
        };
        if (base::among(world::tag::biome::kProducesCoralsFromBonemeal, biome_at(test.x, test.y, test.z))) {
            if (j == 0 && face >= world::kNorth) {  // "...setValue(FACING, clickedFace)", of what has one
                one_of("minecraft:wall_corals");
                grow = turned(grow, face);
            } else if (random_int(4) == 0) {
                one_of("minecraft:underwater_bonemeals");
            }
        }
        if (world::is(grow, world::tag::block::kWallCorals) && has_facing(grow)) {
            // (Direction.Plane.HORIZONTAL.getRandomDirection: of north, east, south, west)
            static constexpr u8 kHorizontal[4] = {world::kNorth, world::kEast, world::kSouth, world::kWest};
            for (u32 d = 0; !can_survive(grow, test) && d < 4; ++d) grow = turned(grow, kHorizontal[random_int(4)]);
        }
        if (!can_survive(grow, test)) continue;
        const BlockState there = state_for_client(test);
        if (water_block(there) && full_water(there))
            set_block(test, grow);
        else if (there == static_cast<BlockState>(blk::kSeagrass) &&
                 water_block(state_for_client({test.x, test.y + 1, test.z})) && random_int(10) == 0)
            meal_seagrass(test, static_cast<BlockState>(blk::kTallSeagrass));
    }
    return true;
}

}  // namespace server
