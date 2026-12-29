// SPDX-License-Identifier: GPL-3.0-or-later
// BlockState.updateShape of the blocks that nothing of the jar's puts where world generation asks it (worldgen/shape.hpp has
// those that it does, by a table of classes): a data pack's feature or template may set any block there is, and what is set at
// the edge of a tree or of a template is told of what stands beside it. By the block's kind, each class named at its case.
//
// The game has the same rules for blocks in a level that ticks (Game::shape_beside), where a tick has a delay and what changes
// is told on. Here a tick is asked for and no more: a chunk in the making keeps none.
//
// `level`: worldgen/shape.hpp's.
#pragma once

#include "world/chunk.hpp"
#include "world/portal_shape.hpp"
#include "world/shapes.hpp"
#include "worldgen/props.hpp"
#include "worldgen/survive.hpp"

namespace worldgen {

namespace shape_rules {

namespace ft = proto::gen::worldgen::feature;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace blk = proto::gen::block;
namespace shapes = world::shapes;
using world::BlockInfo;
using world::BlockState;

// A level as world::PortalShape asks one: by the tags as the server started with them, and from the world's floor up.
template <class Level>
struct PortalLevel {
    Level& level;
    BlockState block(i32 x, i32 y, i32 z) { return static_cast<BlockState>(level.block(x, y, z)); }
    i32 min_y() const { return level.min_y(); }
    static bool is(BlockState s, world::tag::Block set) { return world::start_tables.stay.is(s, set); }
};

// GrowingPlantHeadBlock and GrowingPlantBodyBlock: a head and its body, whichever of the two is given (BlockInfo::alt: the
// other's state; 1: it grows down, 2: kelp, 4: with BERRIES as its last property; of a head [2]: how far apart its ages are).
struct Growing {
    u32 dir;  // growthDirection
    bool kelp, berries;
    const BlockInfo &head, &body;
    explicit Growing(const BlockInfo& info)
        : dir(info.alt[1] & 1 ? world::kDown : world::kUp),
          kelp(info.alt[1] & 2),
          berries(info.alt[1] & 4),
          head(info.kind == block_kind::kGrowHead ? info : world::block_info_of(static_cast<BlockState>(info.alt[0]))),
          body(info.kind == block_kind::kGrowHead ? world::block_info_of(static_cast<BlockState>(info.alt[0])) : info) {}
    bool part(BlockState s) const {
        const BlockInfo& its = world::block_info_of(s);
        return &its == &head || &its == &body;
    }
    // (CaveVines.BERRIES goes along: true, false.)
    BlockState of(const BlockInfo& to, u32 age, BlockState from) const {
        const u32 bare = berries && (from - world::block_info_of(from).first_state) % 2 != 0;
        return static_cast<BlockState>(to.first_state + (age != 0 ? age * to.alt[2] : 0) + bare);
    }
};

// ConcretePowderBlock.touchesLiquid: water on one of its sides, not held off by a whole face - as it is written, with the block
// that was looked at last where the next is asked about (the one below counts only where the powder's own place holds water).
template <class Level>
bool touches_water(Level& level, i32 x, i32 y, i32 z) {
    const auto wet = [](BlockState s) { return world::start_tables.stay.in_water(s); };
    BlockState there = static_cast<BlockState>(level.block(x, y, z));
    for (u32 dir = 0; dir < 6; ++dir) {  // Direction.values()
        if (dir == world::kDown && !wet(there)) continue;
        there = static_cast<BlockState>(level.block(x + world::kStepX[dir], y + world::kStepY[dir], z + world::kStepZ[dir]));
        if (wet(there) && !world::face_sturdy(there, world::opposite(dir))) return true;
    }
    return false;
}

// NoteBlock.setInstrument: what is over it, if that plays from there (a head) - else what is under it, if that does (a block).
template <class Level>
BlockState with_instrument(Level& level, BlockState state, i32 x, i32 y, i32 z) {
    constexpr u32 kBase = 20;  // the first twenty of NoteBlockInstrument are played by the block below
    namespace note = props::note_block;
    u32 its = world::state::kInstrument[level.block(x, y + 1, z)];
    if (its < kBase) {
        its = world::state::kInstrument[level.block(x, y - 1, z)];
        if (its >= kBase) its = 0;
    }
    const u32 now = (state - note::kFirst) / note::kInstrumentStride;
    return static_cast<BlockState>(state + its * note::kInstrumentStride - now * note::kInstrumentStride);
}

// FireBlock.getStateWithAge: as BaseFireBlock.getState has a fire here - soul fire on what that burns on; without a side on what
// burns or holds it from below; else with one towards all that burns around it -, of the age it has.
template <class Level>
BlockState fire_here(Level& level, BlockState state, i32 x, i32 y, i32 z) {
    namespace fire = props::fire;
    constexpr u32 kSide[6] = {0, fire::kUpStride, fire::kNorthStride, fire::kSouthStride, fire::kWestStride, fire::kEastStride};
    const world::StayTables& t = world::start_tables.stay;
    const auto burns = [&](BlockState s) { return world::stay::can_burn(t, s); };
    const BlockState below = static_cast<BlockState>(level.block(x, y - 1, z));
    if (t.fire[world::block_of(below)].flags & proto::gen::fire::kSoulBase) return static_cast<BlockState>(blk::kSoulFire);
    u32 made =
        blk::kFire + (state - fire::kFirst) / fire::kAgeStride * fire::kAgeStride;  // (the default: of no age, with no side)
    if (!burns(below) && !world::face_sturdy(below, world::kUp))
        for (u32 dir = world::kUp; dir < 6; ++dir)
            if (burns(
                    static_cast<BlockState>(level.block(x + world::kStepX[dir], y + world::kStepY[dir], z + world::kStepZ[dir]))))
                made -= kSide[dir];
    return static_cast<BlockState>(made);
}

// RepeaterBlock.isLocked: a diode at one of its sides that is on and points at it. (A comparator that is on puts out something.)
template <class Level>
bool locked(Level& level, u32 facing, i32 x, i32 y, i32 z) {
    for (const u32 side : {world::kNorth, world::kSouth, world::kWest, world::kEast}) {
        if (shapes::same_axis(side, facing)) continue;
        const BlockState there = static_cast<BlockState>(level.block(x + world::kStepX[side], y, z + world::kStepZ[side]));
        const BlockInfo& its = world::block_info_of(there);
        if (its.kind != block_kind::kRepeater && its.kind != block_kind::kComparator) continue;
        static_assert(props::repeater::kFacingStride == props::comparator::kFacingStride &&
                      props::repeater::kPoweredStride == props::comparator::kPoweredStride);
        if (shapes::flag(there, its, props::repeater::kPoweredStride) &&
            world::stay::horizontal(there, its, props::repeater::kFacingStride) == side)
            return true;
    }
    return false;
}

// ChestBlock.updateShape: a single chest becomes the other half of a half that reaches for it, and a half whose other half is
// gone a single chest. `joins`: chestCanConnectTo of the neighbour.
enum : u32 { kSingle, kLeft, kRight };  // ChestType
constexpr u32 chest_type(u32 at) { return at % props::chest::kFacingStride / props::chest::kTypeStride; }
constexpr u32 chest_facing(u32 at) { return world::kNorth + at / props::chest::kFacingStride; }
// getConnectedDirection: where a half's other half is.
constexpr u32 other_half(u32 at) {
    constexpr u32 kClockwise[6] = {0, 0, world::kEast, world::kWest, world::kNorth, world::kSouth};
    return chest_type(at) == kLeft ? kClockwise[chest_facing(at)] : shapes::kCounterClockwise[chest_facing(at)];
}
inline u16 chest_beside(BlockState state, u32 direction, BlockState neighbour, bool joins) {
    const u32 first = world::block_info_of(state).first_state, at = state - first;
    const auto with_type = [&](u32 type) {
        return static_cast<u16>(state + type * props::chest::kTypeStride - chest_type(at) * props::chest::kTypeStride);
    };
    if (joins && direction >= world::kNorth) {
        const u32 other = neighbour - world::block_info_of(neighbour).first_state;
        if (chest_type(at) == kSingle && chest_type(other) != kSingle && chest_facing(at) == chest_facing(other) &&
            other_half(other) == world::opposite(direction))
            return with_type(chest_type(other) == kLeft ? kRight : kLeft);
        return state;
    }
    return other_half(at) == direction ? with_type(kSingle) : static_cast<u16>(state);
}

}  // namespace shape_rules

template <class Level>
NOINLINE u16 shape_by_rule(Level& level, u16 of, i32 x, i32 y, i32 z, u32 direction, u16 beside) {
    using namespace shape_rules;
    const auto state = static_cast<BlockState>(of), neighbour = static_cast<BlockState>(beside);
    const BlockInfo& info = world::block_info_of(state);
    const u32 block = world::block_of(state), towards = world::opposite(direction);
    constexpr auto kAir = static_cast<u16>(world::kAir);
    const auto stays = [&] { return stays_by_rule(level, state, x, y, z); };
    const auto tick = [&] { level.schedule_tick(x, y, z, block, false); };
    // SimpleWaterloggedBlock: "if (state.getValue(WATERLOGGED)) ticks.scheduleTick(pos, Fluids.WATER, ...)", which every class
    // that can be under water has in this method.
    const auto water = [&] {
        if (prop::flag(state, ft::Prop::kWaterlogged)) level.schedule_tick(x, y, z, world::fluid::kWater, true);
    };
    // Gone with what is in that direction, where it cannot stay without; else its water looks again.
    const auto held_from = [&](u32 from) -> u16 {
        if (direction == from && !stays()) return kAir;
        water();
        return state;
    };
    switch (info.kind) {
        case block_kind::kPlate:
        case block_kind::kWeightedPlate:  // BasePressurePlateBlock
        case block_kind::kCandleCake:     // CandleCakeBlock
        case block_kind::kBanner:         // BannerBlock
        case block_kind::kCake:           // CakeBlock
        case block_kind::kSign:           // StandingSignBlock, then SignBlock
        case block_kind::kComparator:     // ComparatorBlock (canSurviveOn: canSurvive's)
            return held_from(world::kDown);
        case block_kind::kHangingSign:                                 // CeilingHangingSignBlock, then SignBlock
        case block_kind::kSporeBlossom:                                // SporeBlossomBlock
        case block_kind::kHangingRoots: return held_from(world::kUp);  // HangingRootsBlock
        case block_kind::kRedstoneWallTorch:
            return held_from(world::opposite(world::stay::horizontal(state, info, props::redstone_wall_torch::kFacingStride)));
        case block_kind::kTripwireHook:
            return held_from(world::opposite(world::stay::horizontal(state, info, props::tripwire_hook::kFacingStride)));
        case block_kind::kPistonHead:
            return held_from(world::opposite(
                world::stay::kFacingOfSix[(state - props::piston_head::kFirst) / props::piston_head::kFacingStride]));
        case block_kind::kLantern: {  // LanternBlock: its water first
            water();
            const bool hangs = shapes::flag(state, info, props::lantern::kHangingStride);
            return direction == (hangs ? u32{world::kUp} : u32{world::kDown}) && !stays() ? kAir : of;
        }
        case block_kind::kAmethystCluster:  // AbstractCrystalClusterBlock: the same
        case block_kind::kIceCrystal:
            water();
            return towards == world::stay::kFacingOfSix[(state - info.first_state) / props::amethyst_cluster::kFacingStride] &&
                           !stays()
                       ? kAir
                       : of;
        case block_kind::kSeaPickle:  // SeaPickleBlock
            if (!stays()) return kAir;
            water();
            return of;
        case block_kind::kFrogspawn:
            return stays() ? of : kAir;  // FrogspawnBlock

        // ---- what falls, and what looks again in a tick
        case block_kind::kConcretePowder:  // ConcretePowderBlock, then FallingBlock
            if (touches_water(level, x, y, z)) return static_cast<u16>(info.alt[0]);
            tick();
            return of;
        case block_kind::kScaffolding:  // ScaffoldingBlock
            water(), tick();
            return of;
        case block_kind::kBubbleColumn: {  // BubbleColumnBlock, with canOccupy of what is over it: a source of what bubbles rise
                                           // in
            level.schedule_tick(x, y, z, world::fluid::kWater, true);
            const bool rises =
                world::block_info_of(neighbour).kind == block_kind::kLiquid && state_in(ft::kSetBubbleColumnIn, neighbour);
            if (!stays() || direction == world::kDown || (direction == world::kUp && rises)) tick();
            return of;
        }
        case block_kind::kObserver:  // ObserverBlock.startSignal: "if (!ticks.getBlockTicks().hasScheduledTick(pos, this))"
            if (world::stay::kFacingOfSix[(state - info.first_state) / props::observer::kFacingStride] == direction &&
                !shapes::flag(state, info, props::observer::kPoweredStride) && !level.has_block_tick(x, y, z, block))
                tick();
            return of;
        case block_kind::kChorusFlower:  // ChorusFlowerBlock
            if (direction != world::kUp && !stays()) tick();
            return of;

        // ---- arms, sides and halves
        case block_kind::kChorusPlant: {  // ChorusPlantBlock
            namespace arm = props::chorus_plant;
            constexpr u32 kArm[6] = {arm::kDownStride,  arm::kUpStride,   arm::kNorthStride,
                                     arm::kSouthStride, arm::kWestStride, arm::kEastStride};
            if (!stays()) {
                tick();
                return of;
            }
            const u32 kind = world::block_info_of(neighbour).kind;
            const bool joins =
                kind == block_kind::kChorusPlant || kind == block_kind::kChorusFlower ||
                (direction == world::kDown && world::start_tables.stay.is(neighbour, world::tag::block::kSupportsChorusPlant));
            return shapes::with_flag(state, info, kArm[direction], joins);
        }
        case block_kind::kTripwire: {  // TripWireBlock.shouldConnectTo: more string, or a hook that faces this way
            namespace arm = props::tripwire;
            constexpr u32 kArm[6] = {0, 0, arm::kNorthStride, arm::kSouthStride, arm::kWestStride, arm::kEastStride};
            if (direction < world::kNorth) return of;
            const BlockInfo& its = world::block_info_of(neighbour);
            const bool joins = its.kind == block_kind::kTripwire ||
                               (its.kind == block_kind::kTripwireHook &&
                                world::stay::horizontal(neighbour, its, props::tripwire_hook::kFacingStride) == towards);
            return shapes::with_flag(state, info, kArm[direction], joins);
        }
        case block_kind::kMultiface: {  // MultifaceBlock: a face is gone with what it is on, and the block with the last
            namespace face = props::multiface;
            constexpr u32 kFace[6] = {face::kDownStride,  face::kUpStride,   face::kNorthStride,
                                      face::kSouthStride, face::kWestStride, face::kEastStride};
            water();
            u32 faces = 0;
            for (u32 d = 0; d < 6; ++d) faces |= static_cast<u32>(shapes::flag(state, info, kFace[d])) << d;
            if (faces == 0) return kAir;
            if (!(faces >> direction & 1) || world::stay::vine_attaches(neighbour, direction)) return of;
            return faces == 1u << direction ? kAir : shapes::with_flag(state, info, kFace[direction], false);
        }
        case block_kind::kSmallDripleaf: water(); [[fallthrough]];  // SmallDripleafBlock, then DoublePlantBlock
        case block_kind::kPitcherCrop: {
            // PitcherCropBlock: "isDouble(state.getValue(AGE))", from 3 on, is a DoublePlantBlock; before that it is a plant.
            const u32 half = prop::get(state, ft::Prop::kHalf);  // upper, lower
            const bool two =
                info.kind == block_kind::kSmallDripleaf || (state - info.first_state) / props::pitcher_crop::kAgeStride >= 3;
            if (two && direction < world::kNorth && (half == 1) == (direction == world::kUp) &&
                (world::block_of(neighbour) != block || prop::get(neighbour, ft::Prop::kHalf) == half))
                return kAir;
            return stays() ? of : kAir;
        }
        case block_kind::kChest: {
            // CopperChestBlock, after ChestBlock: it joins any copper chest, and a half is of the block that its other half is
            // of.
            const BlockInfo& other = world::block_info_of(neighbour);
            const bool joins =
                other.kind == block_kind::kChest && world::start_tables.stay.is(neighbour, world::tag::block::kCopperChests);
            water();
            const u16 made = chest_beside(state, direction, neighbour, joins);
            const u32 at = made - info.first_state;
            if (!joins || chest_type(at) == kSingle || other_half(at) != direction) return made;
            return static_cast<u16>(other.first_state + at);  // withPropertiesOf
        }

        // ---- what grows
        case block_kind::kGrowHead: {  // GrowingPlantHeadBlock: with more of the plant ahead of it, it is the body
            const Growing g(info);
            const auto ahead = [&] {
                return static_cast<BlockState>(level.block(x + world::kStepX[g.dir], y + world::kStepY[g.dir], z));
            };
            if (towards == g.dir) {
                if (!stays())
                    tick();
                else if (g.part(ahead()))
                    return g.of(g.body, 0, state);
            }
            if (direction == g.dir && g.part(neighbour)) return g.of(g.body, 0, state);
            if (g.kelp) level.schedule_tick(x, y, z, world::fluid::kWater, true);
            return of;
        }
        case block_kind::kGrowBody: {  // GrowingPlantBodyBlock: with none of it ahead, it is a head, of an age that is drawn
            const Growing g(info);
            if (towards == g.dir && !stays()) tick();
            if (direction == g.dir && !g.part(neighbour))
                return g.of(g.head, static_cast<u32>(level.random().next_int(25)), state);
            if (g.kelp) level.schedule_tick(x, y, z, world::fluid::kWater, true);
            return of;
        }
        case block_kind::kBigDripleaf:  // BigDripleafBlock: under another leaf it is a stem, as it faces and as wet
            if (direction == world::kDown && !stays()) return kAir;
            water();
            if (direction == world::kUp && world::block_of(neighbour) == block)
                return world::with_properties_of(static_cast<BlockState>(blk::kBigDripleafStem), state);
            return of;
        case block_kind::kBigDripleafStem:  // BigDripleafStemBlock
            if (direction < world::kNorth && !stays()) tick();
            water();
            return of;

        // ---- fire, portals, bells, notes, repeaters
        case block_kind::kFire: return stays() ? fire_here(level, state, x, y, z) : kAir;      // FireBlock
        case block_kind::kSoulFire: return stays() ? static_cast<u16>(blk::kSoulFire) : kAir;  // SoulFireBlock
        case block_kind::kJukebox: {  // JukeboxBlock.withUpdatedPlaylistMode: under a chest that is no half of a pair it plays
                                      // what lies there
            namespace jukebox = props::jukebox;
            const auto over = static_cast<BlockState>(level.block(x, y + 1, z));
            const BlockInfo& its = world::block_info_of(over);
            const bool plays = world::is(over, world::tag::block::kJukeboxContainers) && its.kind == block_kind::kChest &&
                               chest_type(over - its.first_state) == kSingle;
            const u32 mode = (state - info.first_state) / jukebox::kPlaylistModeStride % 2;  // true, false
            return static_cast<u16>(state + (plays ? 0 : 1) * jukebox::kPlaylistModeStride - mode * jukebox::kPlaylistModeStride);
        }
        case block_kind::kNoteBlock:  // NoteBlock
            return direction < world::kNorth ? with_instrument(level, state, x, y, z) : of;
        case block_kind::kNetherPortal: {
            PortalLevel<Level> there{level};
            return world::PortalShape::block_beside(there, state, {x, y, z}, direction, neighbour);
        }
        case block_kind::kRepeater: {  // RepeaterBlock
            if (direction == world::kDown && !stays()) return kAir;
            const u32 facing = world::stay::horizontal(state, info, props::repeater::kFacingStride);
            if (shapes::same_axis(direction, facing)) return of;
            return shapes::with_flag(state, info, props::repeater::kLockedStride, locked(level, facing, x, y, z));
        }
        case block_kind::kBell: {
            // BellBlock: gone with what holds it - but one between two walls, which hangs on from the other; one that gets a
            // whole face on its other side is between the two. (The face of the neighbour that one between walls asks about is
            // the one that looks away from it: vanilla's.)
            namespace bell = props::bell;
            enum : u32 { kFloor, kCeiling, kSingleWall, kDoubleWall };  // BellAttachType
            const u32 attached = (state - info.first_state) / bell::kAttachmentStride;
            const u32 facing = world::stay::horizontal(state, info, bell::kFacingStride);
            const u32 held = attached == kFloor ? u32{world::kDown} : attached == kCeiling ? u32{world::kUp} : facing;
            const auto made = [&](u32 how, u32 to) {
                return static_cast<u16>(info.first_state + how * bell::kAttachmentStride +
                                        (to - world::kNorth) * bell::kFacingStride +
                                        (state - info.first_state) % bell::kFacingStride);
            };
            if (held == direction && attached != kDoubleWall && !stays()) return kAir;
            if (!shapes::same_axis(direction, facing)) return of;
            if (attached == kDoubleWall && !world::face_sturdy(neighbour, direction)) return made(kSingleWall, towards);
            if (attached == kSingleWall && world::opposite(held) == direction && world::face_sturdy(neighbour, facing))
                return made(kDoubleWall, facing);
            return of;
        }
        default: water(); return of;
    }
}

}  // namespace worldgen
