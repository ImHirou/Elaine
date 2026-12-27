// SPDX-License-Identifier: GPL-3.0-or-later
// BlockState.updateShape, for what world generation calls it on: the blocks at the edge of a tree
// (StructureTemplate.updateShapeAtEdge, at the end of TreeFeature.place) - a leaf asks for a tick, a
// flower whose ground a root took goes, water beside a new block is let flow.
//
// A hundred classes have the method; which of them a block has is a table (ft::kShapeOf: gamedata's
// owner of the hook), and what it does is a case here, written from the class and named after it.
// Most classes cannot stand beside a tree in a world of terrain and features (rails, doors,
// redstone); they have no case, and whatever would call one is counted
// (`unported`, Region::Counts::unported_shapes) - tests and probes hold that at nothing.
//
// A template over whoever can say what block is where and take a tick: the generator's Region.
#pragma once

#include <vector>

#include "world/chunk.hpp"
#include "world/shapes.hpp"
#include "worldgen/props.hpp"
#include "worldgen/survive.hpp"

namespace worldgen {

// LeavesBlock.getDistanceAt: 0 for what keeps leaves alive, a leaf's own distance, 7 for all else -
// and getOptionalDistanceAt: -1 where there is none to speak of.
inline i32 optional_leaf_distance(u32 state) {
    namespace ft = proto::gen::worldgen::feature;
    if (state_in(ft::kSetKeepsLeaves, state)) return 0;
    if (prop::has(state, ft::Prop::kDistance)) return static_cast<i32>(prop::get(state, ft::Prop::kDistance)) + 1;
    return -1;
}

// MossyCarpetBlock.getUpdatedState: a carpet of pale moss with the sides it sends up the walls
// beside it - low, or tall under more of it, or none where there is nothing to climb. A side by
// its direction (kMossyWall); none, low, tall are 0, 1, 2.
inline constexpr proto::gen::worldgen::feature::Prop kMossyWall[6] = {
    proto::gen::worldgen::feature::Prop::kBottom,    proto::gen::worldgen::feature::Prop::kBottom,
    proto::gen::worldgen::feature::Prop::kWallNorth, proto::gen::worldgen::feature::Prop::kWallSouth,
    proto::gen::worldgen::feature::Prop::kWallWest,  proto::gen::worldgen::feature::Prop::kWallEast};
template <class Level>
u16 mossy_carpet_updated(Level& level, u16 state, i32 x, i32 y, i32 z, bool create_sides) {
    namespace ft = proto::gen::worldgen::feature;
    namespace blk = proto::gen::block;
    using ft::Prop;
    constexpr u32 kHorizontal[4] = {world::kNorth, world::kEast, world::kSouth, world::kWest};
    const u32 carpet = world::block_of(blk::kPaleMossCarpet);
    bool have_above = false, have_below = false;
    u16 above = 0, below = 0;
    const bool base = prop::flag(state, Prop::kBottom);
    create_sides |= base;
    for (const u32 direction : kHorizontal) {
        const Prop wall = kMossyWall[direction];
        u32 side = 0;
        if (state_in(ft::kSetVineAttaches[direction], level.block(x + world::kStepX[direction], y, z + world::kStepZ[direction])))
            side = create_sides ? 1u : prop::get(state, wall);
        if (side == 1) {
            if (!have_above) above = level.block(x, y + 1, z), have_above = true;
            if (world::block_of(above) == carpet && prop::get(above, wall) != 0 && !prop::flag(above, Prop::kBottom)) side = 2;
            if (!base) {
                if (!have_below) below = level.block(x, y - 1, z), have_below = true;
                if (world::block_of(below) == carpet && prop::get(below, wall) == 0) side = 0;
            }
        }
        state = prop::with(state, wall, side);
    }
    return state;
}

// SpeleothemBlock: a spike of dripstone or sulfur. Its tip points up (0) or down (1); it is a tip
// where two meet, a tip, the piece behind a tip, a middle piece, the base (0 .. 4).
inline bool speleothem_pointing(u32 state, u32 tip) {  // isSpeleothemWithDirection
    namespace ft = proto::gen::worldgen::feature;
    return state_in(ft::kSetSpeleothems, state) &&
           (prop::get(state, ft::Prop::kVerticalDirection) == 1 ? world::kDown : world::kUp) == tip;
}
// isValidSpeleothemPlacement: on a whole face, or on more of itself that points the same way.
template <class Level>
bool speleothem_stays(Level& level, u32 block, i32 x, i32 y, i32 z, u32 tip) {
    namespace ft = proto::gen::worldgen::feature;
    const u16 behind = level.block(x, y - world::kStepY[tip], z);
    return state_in(ft::kSetSturdy[tip], behind) || (speleothem_pointing(behind, tip) && world::block_of(behind) == block);
}
// calculateSpeleothemThickness
template <class Level>
u32 speleothem_thickness(Level& level, u32 block, i32 x, i32 y, i32 z, u32 tip, bool merge_opposing_tips) {
    namespace ft = proto::gen::worldgen::feature;
    enum : u32 { kTipMerge, kTip, kFrustum, kMiddle, kBase };
    const u32 base = world::opposite(tip);
    const u16 in_front = level.block(x, y + world::kStepY[tip], z);
    if (speleothem_pointing(in_front, base) && world::block_of(in_front) == block)
        return merge_opposing_tips || prop::get(in_front, ft::Prop::kThickness) == kTipMerge ? kTipMerge : kTip;
    if (!speleothem_pointing(in_front, tip)) return kTip;
    if (prop::get(in_front, ft::Prop::kThickness) <= kTip) return kFrustum;
    return speleothem_pointing(level.block(x, y - world::kStepY[tip], z), tip) ? kMiddle : kBase;
}

// `level`: block(x, y, z), raw_brightness(x, y, z), schedule_tick(x, y, z, type, fluid),
// has_block_tick(x, y, z, block) - is a tick of that block asked for there -
// reset_countdown(x, y, z): the potent sulfur there reaches for its block entity - and random():
// the source a rule draws from (the level's own: LevelAccessor.getRandom).
// `direction`: from the block to the neighbour whose state is `neighbour`.
template <class Level>
u16 update_shape(Level& level, u16 state, i32 x, i32 y, i32 z, u32 direction, u16 neighbour, u64& unported) {
    namespace ft = proto::gen::worldgen::feature;
    namespace blk = proto::gen::block;
    using ft::Prop;
    using ft::ShapeOp;
    const u32 block = world::block_of(state);
    const ShapeOp op = ft::kShapeOf[block];
    if (op == ShapeOp::kNone) return state;
    // BlockState.canSurvive, for the rules that ask it. (A rule that is not ported: counted, and the block stays.)
    const auto survives_here = [&]() {
        const u16 row = ft::kShapeSurvive[ft::kShapeSurviveAt[block] + (state - world::block_info(block).first_state)];
        if (row == 0xFFFF) {
            trace_unported("canSurvive of the state", state);
            ++unported;
            return true;
        }
        return survives(level, ft::kSurvive[row], x, y, z);
    };
    const auto water_tick = [&]() { level.schedule_tick(x, y, z, world::fluid::kWater, true); };
    const auto block_tick = [&]() { level.schedule_tick(x, y, z, block, false); };
    switch (op) {
        case ShapeOp::kNone: return state;
        case ShapeOp::kLeaves: {
            if (prop::flag(state, Prop::kWaterlogged)) water_tick();
            const i32 at_neighbour = optional_leaf_distance(neighbour);
            const i32 from = (at_neighbour < 0 ? 7 : at_neighbour) + 1;
            if (from != 1 || static_cast<i32>(prop::get(state, Prop::kDistance)) + 1 != from) block_tick();
            return state;
        }
        case ShapeOp::kSnowy:
            if (direction != world::kUp) return state;
            return prop::with_flag(state, Prop::kSnowy, state_in(ft::kSetSnowySetting, neighbour));
        case ShapeOp::kSurviveOrAir: return survives_here() ? state : world::kAir;
        case ShapeOp::kDoublePlant: {
            // The other half is gone or is not this plant's: so is this one.
            const u32 half = prop::get(state, Prop::kHalf);  // upper, lower
            if (direction < 2 && (half == 1) == (direction == world::kUp)) {
                if (world::block_of(neighbour) != block || prop::get(neighbour, Prop::kHalf) == half) return world::kAir;
            }
            if (half == 1 && direction == world::kDown && !survives_here()) return world::kAir;
            return survives_here() ? state : world::kAir;
        }
        case ShapeOp::kSeagrass: {
            if (!survives_here()) return world::kAir;
            water_tick();
            return state;
        }
        case ShapeOp::kLiquid:
            if (state_in(ft::kSetFluidSource, state) || state_in(ft::kSetFluidSource, neighbour))
                level.schedule_tick(x, y, z, world::fluid_type(world::fluid_of(state)), true);
            if (direction == world::kDown && state_in(ft::kSetBubbleColumnIn, state) &&
                state_in(ft::kSetBubbleColumnBelow, neighbour))
                block_tick();
            return state;
        case ShapeOp::kFalling: block_tick(); return state;
        case ShapeOp::kHugeMushroom:
            // A side that has the same mushroom against it is an inside.
            if (world::block_of(neighbour) != block) return state;
            return prop::with_flag(state, prop::side_of(direction), false);
        case ShapeOp::kVine: {
            if (direction == world::kDown) return state;
            // VineBlock.getUpdatedState: a side stays while it has something to hold on to - a
            // block's face, or the same side of a vine above.
            u16 made = state;
            const u16 above = level.block(x, y + 1, z);
            if (prop::flag(made, Prop::kUp))
                made = prop::with_flag(made, Prop::kUp, state_in(ft::kSetVineAttaches[world::kDown], above));
            constexpr u32 kHorizontal[4] = {world::kNorth, world::kEast, world::kSouth, world::kWest};
            bool any = prop::flag(made, Prop::kUp);
            for (const u32 d : kHorizontal) {
                const Prop side = prop::side_of(d);
                if (!prop::flag(made, side)) continue;
                const bool held = state_in(ft::kSetVineAttaches[d], level.block(x + world::kStepX[d], y, z + world::kStepZ[d])) ||
                                  (world::block_of(above) == block && prop::flag(above, side));
                made = prop::with_flag(made, side, held);
                any |= held;
            }
            return any ? made : static_cast<u16>(world::kAir);
        }
        case ShapeOp::kCocoa:
            if (direction == prop::direction_of(prop::get(state, Prop::kHorizontalFacing)) && !survives_here())
                return world::kAir;
            return state;
        case ShapeOp::kShelfMushroom:
            if (direction == world::opposite(prop::direction_of(prop::get(state, Prop::kHorizontalFacing))) && !survives_here())
                return world::kAir;
            return state;
        case ShapeOp::kMangrovePropagule:
            if (prop::flag(state, Prop::kWaterlogged)) water_tick();
            return survives_here() ? state : world::kAir;
        case ShapeOp::kWaterTick:
            if (prop::flag(state, Prop::kWaterlogged)) water_tick();
            return state;
        case ShapeOp::kHangingMoss: {
            const u16 above = level.block(x, y + 1, z);
            if (!(state_in(ft::kSetVineAttaches[world::kUp], above) || world::block_of(above) == block)) block_tick();
            return prop::with_flag(state, Prop::kTip, world::block_of(level.block(x, y - 1, z)) != block);
        }
        case ShapeOp::kSurviveOrTick:
            if (!survives_here()) block_tick();
            return state;
        case ShapeOp::kBamboo:
            if (!survives_here()) block_tick();
            if (direction == world::kUp && world::block_of(neighbour) == block &&
                prop::get(neighbour, Prop::kAge1) > prop::get(state, Prop::kAge1))
                return prop::with(state, Prop::kAge1, (prop::get(state, Prop::kAge1) + 1) % 2);  // BlockState.cycle
            return state;
        case ShapeOp::kBambooSapling:
            if (!survives_here()) return world::kAir;
            if (direction == world::kUp && world::block_of(neighbour) == world::block_of(blk::kBamboo)) return blk::kBamboo;
            return state;
        case ShapeOp::kTick: block_tick(); return state;
        case ShapeOp::kMossyCarpet: {
            if (!survives_here()) return world::kAir;
            const u16 made = mossy_carpet_updated(level, state, x, y, z, false);
            // hasFaces: the carpet itself, or a side.
            bool any = prop::flag(made, Prop::kBottom);
            for (u32 d = 2; d < 6; ++d) any |= prop::get(made, kMossyWall[d]) != 0;
            return any ? made : static_cast<u16>(world::kAir);
        }
        case ShapeOp::kSpeleothem: {
            if (prop::flag(state, Prop::kWaterlogged)) water_tick();
            if (direction != world::kUp && direction != world::kDown) return state;
            const u32 tip = prop::get(state, Prop::kVerticalDirection) == 1 ? world::kDown : world::kUp;
            // (One that hangs and is about to fall is left as it is.)
            if (tip == world::kDown && level.has_block_tick(x, y, z, block)) return state;
            if (direction == world::opposite(tip) && !speleothem_stays(level, block, x, y, z, tip)) {
                block_tick();  // (in two ticks if it hangs, in one if it stands: a chunk in the making keeps no delay)
                return state;
            }
            const bool merge = prop::get(state, Prop::kThickness) == 0;
            return prop::with(state, Prop::kThickness, speleothem_thickness(level, block, x, y, z, tip, merge));
        }
        case ShapeOp::kPotentSulfur: {
            // PotentSulfurBlock.validBlockState: dry without a source of water on it; under water a geyser
            // by what lies below - lava: without end; magma: now and then - or merely wet.
            enum : u32 { kDry, kWet, kDormant, kErupting, kContinuous };
            if (!state_in(ft::kSetWaterSource, level.block(x, y + 1, z)))
                return prop::with(state, Prop::kPotentSulfurState, kDry);
            const u16 below = level.block(x, y - 1, z);
            if (state_in(ft::kSetContinuousGeyser, below) && state_in(ft::kSetSourceIfFluid, below))
                return prop::with(state, Prop::kPotentSulfurState, kContinuous);
            if (state_in(ft::kSetPeriodicGeyser, below) && state_in(ft::kSetSourceIfFluid, below)) {
                const u32 now = prop::get(state, Prop::kPotentSulfurState);
                if (now != kErupting && now != kDormant) level.reset_countdown(x, y, z);
                return now == kErupting ? state : prop::with(state, Prop::kPotentSulfurState, kDormant);
            }
            return prop::with(state, Prop::kPotentSulfurState, kWet);
        }
        case ShapeOp::kStairs: {
            // StairBlock: the corner is looked at again when a block beside the stairs changes.
            namespace shapes = world::shapes;
            const world::BlockInfo& info = world::block_info(block);
            if (shapes::flag(state, info, shapes::props::stairs::kWaterloggedStride)) water_tick();
            if (direction < world::kNorth) return state;
            const shapes::Stairs stairs = shapes::stairs_of(state, info);
            return shapes::with_stairs_shape(state, info, shapes::stairs_shape(stairs.facing, stairs.top, [&](u32 d) {
                                                 return level.block(x + world::kStepX[d], y + world::kStepY[d],
                                                                    z + world::kStepZ[d]);
                                             }));
        }
        case ShapeOp::kFence: {
            // FenceBlock: the arm on that side, to what stands there now.
            namespace shapes = world::shapes;
            const world::BlockInfo& info = world::block_info(block);
            if (shapes::flag(state, info, shapes::props::cross::kWaterloggedStride)) water_tick();
            if (direction < world::kNorth) return state;
            return shapes::with_flag(state, info, shapes::kCrossStride[direction],
                                     shapes::connects(info.kind, state, neighbour, direction, world::start_tables.connect));
        }
        case ShapeOp::kChest: {
            // ChestBlock: a single chest becomes the other half of a half that reaches for it, and a
            // half whose other half is gone a single chest.
            namespace shapes = world::shapes;
            enum : u32 { kSingle, kLeft, kRight };
            constexpr u32 kClockwise[6] = {0, 0, world::kEast, world::kWest, world::kNorth, world::kSouth};
            const u32 first = world::block_info(block).first_state;
            const auto type_of = [&](u32 s) {
                return (s - first) % shapes::props::chest::kFacingStride / shapes::props::chest::kTypeStride;
            };
            const auto facing_of = [&](u32 s) { return world::kNorth + (s - first) / shapes::props::chest::kFacingStride; };
            const auto with_type = [&](u32 type) {
                return static_cast<u16>(state + (static_cast<i32>(type) - static_cast<i32>(type_of(state))) *
                                                    static_cast<i32>(shapes::props::chest::kTypeStride));
            };
            // getConnectedDirection: where a half's other half is.
            const auto connected = [&](u32 s) {
                return type_of(s) == kLeft ? kClockwise[facing_of(s)] : shapes::kCounterClockwise[facing_of(s)];
            };
            if (shapes::flag(state, world::block_info(block), shapes::props::chest::kWaterloggedStride)) water_tick();
            if (world::block_of(neighbour) == block && direction >= world::kNorth) {
                const u32 other = type_of(neighbour);
                if (type_of(state) == kSingle && other != kSingle && facing_of(state) == facing_of(neighbour) &&
                    connected(neighbour) == world::opposite(direction))
                    return with_type(other == kLeft ? kRight : kLeft);
                return state;
            }
            return connected(state) == direction ? with_type(kSingle) : state;
        }
        case ShapeOp::kWall: {
            // WallBlock: its sides as they are - or, towards the neighbour, as that now says - under
            // what stands on it (topUpdate, sideUpdate).
            namespace shapes = world::shapes;
            const world::BlockInfo& info = world::block_info(block);
            const bool wet = shapes::flag(state, info, shapes::props::wall::kWaterloggedStride);
            if (wet) water_tick();
            if (direction == world::kDown) return state;
            bool connected[6] = {};
            for (u32 d = world::kNorth; d <= world::kEast; ++d)
                connected[d] = shapes::wall_side(state, info, d) != shapes::kSideNone;
            if (direction != world::kUp)
                connected[direction] =
                    shapes::connects(shapes::block_kind::kWall, state, neighbour, direction, world::start_tables.connect);
            const u16 above = direction == world::kUp ? neighbour : level.block(x, y + 1, z);
            return shapes::wall_block(info, wet, shapes::wall_above(above, x, z, world::start_tables.wall_above), connected);
        }
        case ShapeOp::kWallHung:
            // LadderBlock, WallSignBlock: gone with what it hangs on.
            if (direction == world::opposite(prop::direction_of(prop::get(state, Prop::kHorizontalFacing))) && !survives_here())
                return world::kAir;
            if (prop::flag(state, Prop::kWaterlogged)) water_tick();
            return state;
        case ShapeOp::kWallTorch:
            if (direction == world::opposite(prop::direction_of(prop::get(state, Prop::kHorizontalFacing))) && !survives_here())
                return world::kAir;
            return state;
        case ShapeOp::kTorch: return direction == world::kDown && !survives_here() ? static_cast<u16>(world::kAir) : state;
        case ShapeOp::kDoor: {
            // DoorBlock: a half without its other half is gone - or is the other half's, as it stands now.
            const u32 half = prop::get(state, Prop::kHalf);  // upper, lower
            if (direction < 2 && (half == 1) == (direction == world::kUp)) {
                if (ft::kShapeOf[world::block_of(neighbour)] == ShapeOp::kDoor && prop::get(neighbour, Prop::kHalf) != half)
                    return prop::with(neighbour, Prop::kHalf, half);
                return world::kAir;
            }
            return half == 1 && direction == world::kDown && !survives_here() ? static_cast<u16>(world::kAir) : state;
        }
        case ShapeOp::kBed: {
            // AbstractBedBlock: a half whose other half is gone goes too; one that has it is slept in as it is.
            const u32 facing = prop::direction_of(prop::get(state, Prop::kHorizontalFacing));
            const u32 part = prop::get(state, Prop::kPart);  // head, foot
            if (direction != (part == 1 ? facing : world::opposite(facing))) return state;
            if (world::block_of(neighbour) != block || prop::get(neighbour, Prop::kPart) == part) return world::kAir;
            return prop::with_flag(state, Prop::kOccupied, prop::flag(neighbour, Prop::kOccupied));
        }
        case ShapeOp::kKelpPlant: {
            // GrowingPlantBodyBlock, of kelp: it breaks when what it stands on is gone, and is the plant's
            // head - of an age that is drawn - where nothing of the plant is above it any more.
            if (direction == world::kDown && !survives_here()) block_tick();
            if (direction == world::kUp && world::block_of(neighbour) != block &&
                world::block_of(neighbour) != world::block_of(blk::kKelp))
                return static_cast<u16>(blk::kKelp + static_cast<u32>(level.random().next_int(25)));
            water_tick();
            return state;
        }
        case ShapeOp::kCoralBlock:
        case ShapeOp::kCoralPlant:
        case ShapeOp::kCoralWallFan: {
            // CoralBlock, CoralPlantBlock / CoralFanBlock, CoralWallFanBlock: coral that has no water at
            // it dies - in a while that is drawn (a chunk in the making keeps no delay, but the draw is made).
            const auto die_if_dry = [&]() {
                if (op != ShapeOp::kCoralBlock && prop::flag(state, Prop::kWaterlogged)) return;
                for (u32 d = 0; d < 6; ++d)
                    if (state_in(ft::kSetHoldsWater,
                                 level.block(x + world::kStepX[d], y + world::kStepY[d], z + world::kStepZ[d])))
                        return;
                level.random().next_int(40);
                block_tick();
            };
            if (op == ShapeOp::kCoralBlock) {
                die_if_dry();
                return state;
            }
            if (op == ShapeOp::kCoralPlant) {
                if (direction == world::kDown && !survives_here()) return world::kAir;
                die_if_dry();
                if (prop::flag(state, Prop::kWaterlogged)) water_tick();
                return state;
            }
            if (direction == world::opposite(prop::direction_of(prop::get(state, Prop::kHorizontalFacing))) && !survives_here())
                return world::kAir;
            if (prop::flag(state, Prop::kWaterlogged)) water_tick();
            die_if_dry();
            return state;
        }
        case ShapeOp::kPath:
            // PathBlock: a path with something solid on it turns to dirt, a tick later.
            if (direction == world::kUp && !survives_here()) block_tick();
            return state;
        case ShapeOp::kAttachedStem: {
            // AttachedStemBlock: with its fruit gone it is the stem again, full grown; otherwise a plant.
            const bool melon = block == world::block_of(blk::kAttachedMelonStem);
            if (world::block_of(neighbour) != world::block_of(melon ? blk::kMelon : blk::kPumpkin) &&
                direction == prop::direction_of(prop::get(state, Prop::kHorizontalFacing)))
                return prop::with(melon ? blk::kMelonStem : blk::kPumpkinStem, Prop::kAge7, 7);
            return survives_here() ? state : static_cast<u16>(world::kAir);
        }
        case ShapeOp::kFaceAttached: {
            // FaceAttachedHorizontalDirectionalBlock (a lever, a button): gone with what it is fixed to.
            const u32 face = prop::get(state, Prop::kFace);  // floor, wall, ceiling
            const u32 fixed_to = face == 0   ? u32{world::kDown}
                                 : face == 2 ? u32{world::kUp}
                                             : world::opposite(prop::direction_of(prop::get(state, Prop::kHorizontalFacing)));
            if (direction == fixed_to && !survives_here()) return world::kAir;
            return state;
        }
        case ShapeOp::kRedstoneWire: {
            // RedstoneWireBlock: gone with what it lies on; a side is "up" where the wire climbs the
            // block beside it, "side" where something there takes a wire, and a wire that leads
            // nowhere or one way only is drawn through.
            enum : u32 { kClimbs, kBeside, kNoSide };  // RedstoneSide: up, side, none
            static constexpr Prop kSide[6] = {Prop::kWireNorth, Prop::kWireNorth, Prop::kWireNorth,
                                              Prop::kWireSouth, Prop::kWireWest,  Prop::kWireEast};
            static constexpr u32 kHorizontal[4] = {world::kNorth, world::kEast, world::kSouth, world::kWest};
            const auto lies_on = [](u16 s) {  // canSurviveOn
                return state_in(ft::kSetSturdy[world::kUp], s) || world::block_of(s) == world::block_of(blk::kHopper);
            };
            if (direction == world::kDown) return lies_on(neighbour) ? state : static_cast<u16>(world::kAir);
            const bool can_climb = !state_in(ft::kSetRedstoneConductor, level.block(x, y + 1, z));
            const auto side_to = [&](u32 d) -> u32 {  // getConnectingSide
                const i32 rx = x + world::kStepX[d], rz = z + world::kStepZ[d];
                const u16 beside = level.block(rx, y, rz);
                if (can_climb && (state_in(ft::kSetTrapdoors, beside) || lies_on(beside)) &&
                    state_in(ft::kSetWireConnects[0], level.block(rx, y + 1, rz)))
                    return state_in(ft::kSetSturdy[world::opposite(d)], beside) ? kClimbs : kBeside;
                if (state_in(ft::kSetWireConnects[d], beside) || (!state_in(ft::kSetRedstoneConductor, beside) &&
                                                                  state_in(ft::kSetWireConnects[0], level.block(rx, y - 1, rz))))
                    return kBeside;
                return kNoSide;
            };
            const auto leads = [&](u16 s, u32 d) { return prop::get(s, kSide[d]) != kNoSide; };
            const auto leads_nowhere = [&](u16 s) {  // isDot
                return !leads(s, world::kNorth) && !leads(s, world::kSouth) && !leads(s, world::kEast) && !leads(s, world::kWest);
            };
            const auto connection_state = [&](u16 from) -> u16 {  // getConnectionState
                const bool was_dot = leads_nowhere(from);
                u16 made = from;
                for (const u32 d : kHorizontal) made = prop::with(made, kSide[d], side_to(d));  // getMissingConnections, of none
                if (was_dot && leads_nowhere(made)) return made;
                const bool north = leads(made, world::kNorth), south = leads(made, world::kSouth),
                           east = leads(made, world::kEast), west = leads(made, world::kWest);
                const bool north_south_empty = !north && !south, east_west_empty = !east && !west;
                if (!west && north_south_empty) made = prop::with(made, Prop::kWireWest, kBeside);
                if (!east && north_south_empty) made = prop::with(made, Prop::kWireEast, kBeside);
                if (!north && east_west_empty) made = prop::with(made, Prop::kWireNorth, kBeside);
                if (!south && east_west_empty) made = prop::with(made, Prop::kWireSouth, kBeside);
                return made;
            };
            if (direction == world::kUp) return connection_state(state);
            const u32 side = side_to(direction);
            const bool cross = leads(state, world::kNorth) && leads(state, world::kSouth) && leads(state, world::kEast) &&
                               leads(state, world::kWest);
            if ((side != kNoSide) == leads(state, direction) && !cross) return prop::with(state, kSide[direction], side);
            u16 crossed = state;  // (crossState, with the wire's power)
            for (const u32 d : kHorizontal) crossed = prop::with(crossed, kSide[d], kBeside);
            return connection_state(prop::with(crossed, kSide[direction], side));
        }
        case ShapeOp::kFenceGate: {
            // FenceGateBlock: between walls - a wall on either of the sides it hangs from - it sits lower.
            if (direction == world::kDown || direction == world::kUp) return state;
            const u32 facing = prop::direction_of(prop::get(state, Prop::kHorizontalFacing));
            const bool faces_along_z = facing == world::kNorth || facing == world::kSouth;
            const bool beside = direction == world::kWest || direction == world::kEast;
            if (faces_along_z != beside) return state;
            const u32 other = world::opposite(direction);
            const bool in_wall = state_in(ft::kSetWalls, neighbour) ||
                                 state_in(ft::kSetWalls, level.block(x + world::kStepX[other], y, z + world::kStepZ[other]));
            return prop::with_flag(state, Prop::kInWall, in_wall);
        }
        case ShapeOp::kCampfire:
            // CampfireBlock: its smoke rises higher over a bale of hay.
            if (prop::flag(state, Prop::kWaterlogged)) water_tick();
            if (direction != world::kDown) return state;
            return prop::with_flag(state, Prop::kSignalFire, world::block_of(neighbour) == world::block_of(blk::kHayBlock));
        case ShapeOp::kDeadCoral:
            // BaseCoralPlantTypeBlock: dead coral stays while it has something to stand on.
            if (prop::flag(state, Prop::kWaterlogged)) water_tick();
            return direction == world::kDown && !survives_here() ? static_cast<u16>(world::kAir) : state;
        case ShapeOp::kDeadCoralWallFan:
            if (prop::flag(state, Prop::kWaterlogged)) water_tick();
            if (direction == world::opposite(prop::direction_of(prop::get(state, Prop::kHorizontalFacing))) && !survives_here())
                return world::kAir;
            return state;
        case ShapeOp::kUnported: break;
    }
    trace_unported("updateShape of the block", block);
    ++unported;
    return state;
}

// Block.updateFromNeighbourShapes: a block told of all six of its neighbours, in the order shapes
// are asked in - west, east, north, south, down, up.
template <class Level>
u16 update_from_neighbour_shapes(Level& level, u16 state, i32 x, i32 y, i32 z, u64& unported) {
    constexpr u32 kOrder[6] = {world::kWest, world::kEast, world::kNorth, world::kSouth, world::kDown, world::kUp};
    for (const u32 direction : kOrder) {
        const u16 neighbour =
            level.block(x + world::kStepX[direction], y + world::kStepY[direction], z + world::kStepZ[direction]);
        state = update_shape(level, state, x, y, z, direction, neighbour, unported);
    }
    return state;
}

// BitSetDiscreteVoxelShape: a box of blocks, and which of them something set.
struct ShapeBox {
    i32 x0, y0, z0, x1, y1, z1;
    bool inside(i32 x, i32 y, i32 z) const { return x >= x0 && x <= x1 && z >= z0 && z <= z1 && y >= y0 && y <= y1; }
    i32 xs() const { return x1 - x0 + 1; }
    i32 ys() const { return y1 - y0 + 1; }
    i32 zs() const { return z1 - z0 + 1; }
    usize cells() const { return static_cast<usize>(xs()) * static_cast<usize>(ys()) * static_cast<usize>(zs()); }
};
struct ShapeBits {
    std::vector<u64>& bits;
    const ShapeBox& box;
    usize index(i32 x, i32 y, i32 z) const {
        return (static_cast<usize>(x - box.x0) * static_cast<usize>(box.ys()) + static_cast<usize>(y - box.y0)) *
                   static_cast<usize>(box.zs()) +
               static_cast<usize>(z - box.z0);
    }
    void fill(i32 x, i32 y, i32 z) {
        const usize i = index(x, y, z);
        bits[i >> 6] |= u64{1} << (i & 63);
    }
    bool full(i32 x, i32 y, i32 z) const {
        const usize i = index(x, y, z);
        return bits[i >> 6] >> (i & 63) & 1;
    }
};

// DiscreteVoxelShape.forAllFaces: `face(x, y, z, direction)` for every face between a block of the
// shape and one outside it - along z for every (x, y), along y for every (z, x), along x for every (y, z).
template <class Face>
void for_all_faces(const ShapeBits& shape, Face&& face) {
    const ShapeBox& box = shape.box;
    const auto run = [&](u32 a_size, u32 b_size, u32 c_size, u32 negative, auto&& at) {
        for (u32 a = 0; a < a_size; ++a)
            for (u32 b = 0; b < b_size; ++b) {
                bool last = false;
                for (u32 c = 0; c <= c_size; ++c) {
                    const bool full = c != c_size && at(a, b, c, false, 0);
                    if (!last && full) at(a, b, c, true, negative);
                    if (last && !full) at(a, b, c - 1, true, negative ^ 1);
                    last = full;
                }
            }
    };
    const u32 xs = static_cast<u32>(box.xs()), ys = static_cast<u32>(box.ys()), zs = static_cast<u32>(box.zs());
    const auto cell = [&](u32 x, u32 y, u32 z, bool tell, u32 direction) {
        const i32 wx = box.x0 + static_cast<i32>(x), wy = box.y0 + static_cast<i32>(y), wz = box.z0 + static_cast<i32>(z);
        if (!tell) return shape.full(wx, wy, wz);
        face(wx, wy, wz, direction);
        return true;
    };
    run(xs, ys, zs, world::kNorth, [&](u32 a, u32 b, u32 c, bool tell, u32 d) { return cell(a, b, c, tell, d); });
    run(zs, xs, ys, world::kDown, [&](u32 a, u32 b, u32 c, bool tell, u32 d) { return cell(b, c, a, tell, d); });
    run(ys, zs, xs, world::kWest, [&](u32 a, u32 b, u32 c, bool tell, u32 d) { return cell(c, a, b, tell, d); });
}

// StructureTemplate.updateShapeAtEdge: every face between a block that was set and one that was
// not - the block inside is told of its neighbour, then the neighbour of it, the faces in the
// order of for_all_faces. `flags`: what a block that changes is set with (the caller's, less
// the bit that tells neighbours). `level`: update_shape's, and set_block and note_unported_shapes.
template <class Level>
void update_shape_at_edge(Level& level, const ShapeBits& shape, u32 flags) {
    for_all_faces(shape, [&](i32 x, i32 y, i32 z, u32 direction) {
        const i32 nx = x + world::kStepX[direction], ny = y + world::kStepY[direction], nz = z + world::kStepZ[direction];
        const u16 state = level.block(x, y, z), beside = level.block(nx, ny, nz);
        u64 unported = 0;
        const u16 made = update_shape(level, state, x, y, z, direction, beside, unported);
        if (made != state) level.set_block(x, y, z, made, flags);
        const u16 made_beside = update_shape(level, beside, nx, ny, nz, world::opposite(direction), made, unported);
        if (made_beside != beside) level.set_block(nx, ny, nz, made_beside, flags);
        if (unported) level.note_unported_shapes(unported);
    });
}

}  // namespace worldgen
