// SPDX-License-Identifier: GPL-3.0-or-later
// BlockState.canSurvive: whether a block can stay where it stands, or could stand where somebody is about to put it - every
// class of the 26.3 jar that has a say in it, each named at its case. For the two that ask: the game (Game::can_survive), and
// world generation, where a data pack's feature or template places what no table knows (worldgen/survive.hpp).
//
// A template over whoever can say what is where:
//
//   block(x, y, z)                 getBlockState: VOID_AIR above and below the world
//   raw_brightness(x, y, z)        getRawBrightness(pos, 0)
//   sturdy(x, y, z, dir)           isFaceSturdy(dir), and center(...), rigid(x, y, z): the same with SupportType.CENTER, and
//   upwards
//                                  with RIGID. A table by state (StayByState) but for a block whose shape is its block entity's.
//   holds_head(head, base)         PistonHeadBlock.canSurvive: is this the piston of that head, or one on its way?
//   tables()                       StayTables: those of the program's tables that a tag has a say in - as they lie now, or as
//   they
//                                  were when the server started, by which a world is generated for as long as it runs.
#pragma once

#include <algorithm>

#include "world/block.hpp"
#include "world/shapes.hpp"
#include "world/stay_tables.hpp"

namespace world {

// Of whoever has no block that is in a shape of its own: what a state says of its faces.
template <class Level>
struct StayByState {
    bool sturdy(i32 x, i32 y, i32 z, u32 dir) { return face_sturdy(self().block(x, y, z), dir); }
    bool center(i32 x, i32 y, i32 z, u32 dir) { return face_sturdy_center(self().block(x, y, z), dir); }
    bool rigid(i32 x, i32 y, i32 z) { return (state::kRedstone[self().block(x, y, z)] & state::kRigidTop) != 0; }
    bool holds_head(BlockState head, BlockState base) { return shapes::fits_head(head, base); }

  private:
    Level& self() { return static_cast<Level&>(*this); }
};

namespace stay {

namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace blk = proto::gen::block;

inline constexpr u32 kHorizontal[4] = {kNorth, kEast, kSouth, kWest};  // Direction.Plane.HORIZONTAL
// ...as FACING counts them where all six are (north, east, south, west, up, down), and HORIZONTAL_FACING (from north on).
inline constexpr u8 kFacingOfSix[6] = {kNorth, kEast, kSouth, kWest, kUp, kDown};
ALWAYS_INLINE u32 horizontal(BlockState s, const BlockInfo& info, u32 stride) {
    return kNorth + (s - info.first_state) / stride % 4;
}

// VineBlock's faces: a bit a direction, set where the face is there - (true, false) each.
inline constexpr u32 kVineStride[6] = {0,
                                       props::vine::kUpStride,
                                       props::vine::kNorthStride,
                                       props::vine::kSouthStride,
                                       props::vine::kWestStride,
                                       props::vine::kEastStride};
inline bool vine_face(BlockState s, const BlockInfo& info, u32 dir) { return (s - info.first_state) / kVineStride[dir] % 2 == 0; }
// MultifaceBlock.canAttachTo: the face of the neighbour that is turned to the vine is whole, in its support shape or in its
// collision shape.
ALWAYS_INLINE bool vine_attaches(BlockState neighbour, u32 dir) { return state::kFaceFull[neighbour] >> opposite(dir) & 1; }

// ScaffoldingBlock.getDistance: none on a whole face; one more than the scaffolding below, or beside it, whichever is nearest to
// what holds it; seven with nothing.
template <class Level>
u32 scaffolding_distance(Level& level, i32 x, i32 y, i32 z) {
    const auto its = [](BlockState s, const BlockInfo& info) {
        return (s - info.first_state) / props::scaffolding::kDistanceStride % 8;
    };
    const BlockState below = level.block(x, y - 1, z);
    const BlockInfo& below_info = block_info_of(below);
    u32 distance = 7;
    if (below_info.kind == block_kind::kScaffolding)
        distance = its(below, below_info);
    else if (face_sturdy(below, kUp))
        return 0;
    for (const u32 dir : kHorizontal) {
        const BlockState beside = level.block(x + kStepX[dir], y, z + kStepZ[dir]);
        const BlockInfo& info = block_info_of(beside);
        if (info.kind != block_kind::kScaffolding) continue;
        distance = std::min(distance, its(beside, info) + 1);
        if (distance == 1) break;
    }
    return distance;
}

// FireBlock.canBurn: "state.getValueOrElse(WATERLOGGED, false) ? false : igniteOdds > 0".
ALWAYS_INLINE bool can_burn(const StayTables& t, BlockState s) { return !fluid_of(s) && t.fire[block_of(s)].ignite > 0; }

}  // namespace stay

template <class Level>
bool can_stay(Level& level, BlockState state, i32 x, i32 y, i32 z) {
    using namespace stay;
    const StayTables& t = level.tables();
    const BlockInfo& info = block_info_of(state);
    const auto at = [&](u32 dir) { return level.block(x + kStepX[dir], y + kStepY[dir], z + kStepZ[dir]); };
    const auto below = [&] { return level.block(x, y - 1, z); };
    // Block.canSupportCenter(level, pos.above(), DOWN): "direction == DOWN && state.is(UNSTABLE_BOTTOM_CENTER) ? false : ...".
    const auto hangs = [&] { return !(t.connect[at(kUp)] & state::kUnstableBottomCenter) && level.center(x, y + 1, z, kDown); };
    // The block behind it has a whole face towards it.
    const auto against = [&](u32 facing) {
        const u32 back = opposite(facing);
        return level.sturdy(x + kStepX[back], y + kStepY[back], z + kStepZ[back], facing);
    };
    const auto upper = [&](BlockState s, const BlockInfo& its, u32 stride) {
        return (s - its.first_state) / stride % 2 == 0;
    };  // DOUBLE_BLOCK_HALF: upper, lower
    // DoublePlantBlock.canSurvive of the upper half: on the lower one of its own block.
    const auto on_its_lower = [&](u32 stride) {
        const BlockState under = below();
        return block_of(under) == block_of(state) && !upper(under, block_info_of(under), stride);
    };
    switch (info.kind) {
        case block_kind::kTorch:          // BaseTorchBlock: Block.canSupportCenter(level, below, UP)
        case block_kind::kRedstoneTorch:  // ...
        case block_kind::kCandle:         // CandleBlock: the same
            return level.center(x, y - 1, z, kUp);
        case block_kind::kWallTorch: return against(horizontal(state, info, 1));  // WallTorchBlock.canSurvive
        case block_kind::kRedstoneWallTorch: return against(horizontal(state, info, props::redstone_wall_torch::kFacingStride));
        case block_kind::kSign:        // StandingSignBlock: "level.getBlockState(pos.below()).isSolid()"
        case block_kind::kCake:        // CakeBlock
        case block_kind::kCandleCake:  // CandleCakeBlock
        case block_kind::kBanner:      // BannerBlock
            return is_solid(below());
        case block_kind::kWallSign:  // WallSignBlock, WallBannerBlock: against what is solid
            return is_solid(at(opposite(horizontal(state, info, props::wall_sign::kFacingStride))));
        case block_kind::kWallBanner: return is_solid(at(opposite(horizontal(state, info, props::horizontal::kFacingStride))));
        case block_kind::kHangingSign:  // CeilingHangingSignBlock: "isFaceSturdy(..., DOWN, SupportType.CENTER)", whatever the
                                        // block is
            return level.center(x, y + 1, z, kDown);
        case block_kind::kAmethystCluster:  // AmethystClusterBlock
            return against(kFacingOfSix[(state - info.first_state) / props::amethyst_cluster::kFacingStride]);

        // ---- plants. VegetationBlock.mayPlaceOn of the block below: what the plant's class asks is a bit of that state, and the
        // plant says which.
        case block_kind::kPlant:
        case block_kind::kEyeblossom:
        case block_kind::kBerryBush:
        case block_kind::kSapling:
        case block_kind::kSeagrass:
        case block_kind::kSegmented: return (t.supports(below()) & info.alt[0]) != 0;
        case block_kind::kBigDripleaf:        // BigDripleafBlock: on a leaf, a stem or what #supports_big_dripleaf has
        case block_kind::kBigDripleafStem: {  // BigDripleafStemBlock: on a stem or the tag's, under a stem or a leaf
            const BlockState under = below();
            const u32 kind = block_info_of(under).kind;
            const bool held = (t.supports(under) & info.alt[0]) != 0;
            if (info.kind == block_kind::kBigDripleaf)
                return kind == block_kind::kBigDripleaf || kind == block_kind::kBigDripleafStem || held;
            const u32 over = block_info_of(at(kUp)).kind;
            return (kind == block_kind::kBigDripleafStem || held) &&
                   (over == block_kind::kBigDripleafStem || over == block_kind::kBigDripleaf);
        }
        case block_kind::kNetherWart: return (t.grow[below()] & state::kSupportsNetherWart) != 0;  // NetherWartBlock.mayPlaceOn
        case block_kind::kCrop:  // CropBlock: "hasSufficientLight(level, pos) && super.canSurvive(...)"
            return level.raw_brightness(x, y, z) >= 8 && (t.grow[below()] & state::kSupportsCrops) != 0;
        case block_kind::kStem:
        case block_kind::kAttachedStem:  // StemBlock, AttachedStemBlock.mayPlaceOn
            return t.is(below(),
                        info.alt[0] == blk::kPumpkin ? tag::block::kSupportsPumpkinStem : tag::block::kSupportsMelonStem);
        case block_kind::kSmallMushroom: {
            // MushroomBlock: on mycelium and its like in any light, else in the dark on what is solid all through.
            const BlockState under = below();
            if (t.grow[under] & state::kMushroomGround) return true;
            return level.raw_brightness(x, y, z) < 13 && (state::kFaceFull[under] & state::kSolidRender) != 0;
        }
        case block_kind::kDoublePlant: {  // DoublePlantBlock
            constexpr u32 kHalf = props::double_plant::kHalfStride;
            return upper(state, info, kHalf) ? on_its_lower(kHalf) : (t.supports(below()) & info.alt[0]) != 0;
        }
        case block_kind::kTallSeagrass: {  // TallSeagrassBlock: on what holds it, in water that fills its place
            constexpr u32 kHalf = props::double_plant::kHalfStride;
            if (upper(state, info, kHalf)) return on_its_lower(kHalf);
            const BlockState here = level.block(x, y, z);
            return (t.supports(below()) & info.alt[0]) && t.in_water(here) && fluid_amount(fluid_of(here)) == 8;
        }
        case block_kind::kSmallDripleaf: {
            // SmallDripleafBlock.mayPlaceOn: on clay or moss - or, in a source of water, on soil.
            constexpr u32 kHalf = props::small_dripleaf::kHalfStride;
            if (upper(state, info, kHalf)) return on_its_lower(kHalf);
            const u32 held = t.supports(below());
            return (held & info.alt[0]) || (holds_water_source(level.block(x, y, z)) && (held & info.alt[1]));
        }
        case block_kind::kPitcherCrop: {
            // PitcherCropBlock: "isLower(state) && !sufficientLight(level, pos) ? false : super.canSurvive(...)".
            const auto lower = [](BlockState s, const BlockInfo& its) {
                return its.kind == block_kind::kPitcherCrop && (s - its.first_state) % props::pitcher_crop::kAgeStride == 1;
            };
            const BlockState under = below();
            if (!lower(state, info)) return lower(under, block_info_of(under));
            return level.raw_brightness(x, y, z) >= 8 && (t.grow[under] & state::kSupportsCrops) != 0;
        }
        case block_kind::kPropagule:  // MangrovePropaguleBlock: one that hangs, under mangrove leaves; one that stands, as a
                                      // sapling
            if ((state - info.first_state) / props::propagule::kHangingStride % 2 == 0)
                return (t.tree[at(kUp)] & state::kHoldsPropagule) != 0;
            return (t.supports(below()) & info.alt[0]) != 0;
        case block_kind::kSugarCane: {  // SugarCaneBlock: on sugar cane - or on what holds it, with water or frosted ice beside
                                        // that
            const BlockState under = below();
            if (block_info_of(under).kind == block_kind::kSugarCane) return true;
            if (!(t.holds[under] & state::kSupportsSugarCane)) return false;
            for (const u32 dir : kHorizontal)
                if (t.holds[level.block(x + kStepX[dir], y - 1, z + kStepZ[dir])] & state::kWetsSugarCane) return true;
            return false;
        }
        case block_kind::kCactus: {  // CactusBlock: nothing solid beside it, and no lava; on a cactus or on what holds one; no
                                     // liquid on it
            for (const u32 dir : kHorizontal) {
                const BlockState beside = at(dir);
                if (is_solid(beside) || t.in_lava(beside)) return false;
            }
            const BlockState under = below();
            if (block_info_of(under).kind != block_kind::kCactus && !(t.holds[under] & state::kSupportsCactus)) return false;
            return !(t.holds[at(kUp)] & state::kLiquid);
        }
        case block_kind::kGrowHead:
        case block_kind::kGrowBody: {
            // GrowingPlantBlock: on more of itself, or on a whole face of what it grows from - which is not what its class
            // refuses (canAttachTo: kelp on magma).
            const u32 dir = info.alt[1] & 1 ? u32{kDown} : u32{kUp};
            const BlockState from = at(opposite(dir));
            if ((info.alt[1] & 2) && (t.holds[from] & state::kCannotSupportKelp)) return false;
            const u32 block = block_of(from);
            return block == block_of(state) || block == block_of(static_cast<BlockState>(info.alt[0])) || face_sturdy(from, dir);
        }
        case block_kind::kCocoa:  // CocoaBlock: the block it faces holds it
            return (t.holds[at(kNorth + (state - info.first_state) % props::cocoa::kAgeStride)] & state::kSupportsCocoa) != 0;
        case block_kind::kVine:
            // VineBlock: "hasFaces(getUpdatedState(...))". (The top asks the block above for the face it would ask of a block
            // below: "isAcceptableNeighbour(level, abovePos, Direction.DOWN)", as written.)
            if (vine_face(state, info, kUp) && vine_attaches(at(kUp), kDown)) return true;
            for (const u32 dir : kHorizontal) {
                if (!vine_face(state, info, dir)) continue;
                if (vine_attaches(at(dir), dir)) return true;
                const BlockState above = at(kUp);
                const BlockInfo& its = block_info_of(above);
                if (its.kind == block_kind::kVine && vine_face(above, its, dir)) return true;
            }
            return false;
        case block_kind::kBambooSapling:
        case block_kind::kBamboo: return (t.holds[below()] & state::kSupportsBamboo) != 0;
        case block_kind::kChorusFlower: {
            // ChorusFlowerBlock: on its plant or on end stone - or over air, beside one plant and nothing else.
            const BlockState under = below();
            if (block_info_of(under).kind == block_kind::kChorusPlant || (t.grow[under] & state::kSupportsChorus)) return true;
            if (!is_air(under)) return false;
            bool one = false;
            for (const u32 dir : kHorizontal) {
                const BlockState beside = at(dir);
                if (block_info_of(beside).kind == block_kind::kChorusPlant) {
                    if (one) return false;
                    one = true;
                } else if (!is_air(beside)) {
                    return false;
                }
            }
            return one;
        }
        case block_kind::kChorusPlant: {
            // ChorusPlantBlock: on its own kind or end stone - or, with air above or below, beside a plant that stands on one of
            // the two.
            const BlockState under = below();
            const bool between = !is_air(at(kUp)) && !is_air(under);
            const auto holds = [&](BlockState s) {
                return block_info_of(s).kind == block_kind::kChorusPlant || t.is(s, tag::block::kSupportsChorusPlant);
            };
            for (const u32 dir : kHorizontal) {
                if (block_info_of(at(dir)).kind != block_kind::kChorusPlant) continue;
                if (between) return false;
                if (holds(level.block(x + kStepX[dir], y - 1, z + kStepZ[dir]))) return true;
            }
            return holds(under);
        }

        // ---- what lives in water
        case block_kind::kCoral: return level.sturdy(x, y - 1, z, kUp);  // BaseCoralPlantTypeBlock
        case block_kind::kCoralWallFan:                                  // BaseCoralWallFanBlock
            return against(horizontal(state, info, props::coral_wall_fan::kFacingStride));
        case block_kind::kSeaPickle: {
            // SeaPickleBlock.mayPlaceOn: "!getCollisionShape().getFaceShape(UP).isEmpty() || isFaceSturdy(UP)".
            const BlockState under = below();
            if (face_sturdy(under, kUp)) return true;
            Box own;  // (of a speleothem, bamboo: moved by where it stands)
            for (const Box& b : collision_boxes_at(under, x, z, own))
                if (b.max[1] >= 1.0) return true;
            return false;
        }
        case block_kind::kBubbleColumn: {  // BubbleColumnBlock: on more of itself, or on what makes bubbles
            const BlockState under = below();
            return block_info_of(under).kind == block_kind::kBubbleColumn || t.is(under, proto::gen::bubbles::kPushUp) ||
                   t.is(under, proto::gen::bubbles::kDragDown);
        }
        case block_kind::kFrogspawn: {  // FrogspawnBlock.mayPlaceOn: on a source of water, with nothing wet in its own place
            const BlockState under = below();
            return (t.fluid_is(under, tag::fluid::kSupportsFrogspawn) || t.is(under, tag::block::kSupportsFrogspawn)) &&
                   !fluid_of(level.block(x, y, z));
        }
        case block_kind::kLilyPad: {  // LilyPadBlock.mayPlaceOn: "fluidAbove.is(Fluids.EMPTY)", of the block over the one it lies
                                      // on
            const BlockState under = below();
            return (t.fluid_is(under, tag::fluid::kSupportsLilyPad) || t.is(under, proto::gen::attached::kLilyPadBlocks)) &&
                   !fluid_of(level.block(x, y, z));
        }

        // ---- what lies on, hangs from or leans against something
        case block_kind::kCarpet: return !is_air(below());  // CarpetBlock: "!level.isEmptyBlock(pos.below())"
        case block_kind::kMossyCarpet: {                    // MossyCarpetBlock: a base on anything, one without on a base
            constexpr u32 kBottom = props::mossy_carpet::kBottomStride;
            const BlockState under = below();
            if (shapes::flag(state, info, kBottom)) return !is_air(under);
            return block_of(under) == block_of(state) && shapes::flag(under, info, kBottom);
        }
        case block_kind::kLadder: return against(horizontal(state, info, props::ladder::kFacingStride));  // canAttachTo
        case block_kind::kShelfMushroom:                                                                  // ShelfMushroomBlock
            return against(kNorth + (state - info.first_state) % props::shelf_mushroom::kAgeStride);
        case block_kind::kSnowLayer: {  // SnowLayerBlock
            const BlockState under = below();
            if (t.is(under, proto::gen::attached::kNoSnowLayer)) return false;
            if (t.is(under, proto::gen::attached::kSnowLayerOverride)) return true;
            // "Block.isFaceFull(belowState.getCollisionShape(level, pos.below()), UP) || eight layers of itself"
            return collision_face_full(under, kUp) || (block_of(under) == block_of(state) && under - info.first_state == 7);
        }
        case block_kind::kMultiface: {  // MultifaceBlock: every face it has holds, and it has one
            constexpr u32 kStride[6] = {props::multiface::kDownStride,  props::multiface::kUpStride,
                                        props::multiface::kNorthStride, props::multiface::kSouthStride,
                                        props::multiface::kWestStride,  props::multiface::kEastStride};
            bool any = false;
            for (u32 dir = 0; dir < 6; ++dir) {
                if (!shapes::flag(state, info, kStride[dir])) continue;
                if (!vine_attaches(at(dir), dir)) return false;
                any = true;
            }
            return any;
        }
        case block_kind::kHangingMoss: {  // HangingMossBlock.canStayAtPosition
            const BlockState above = at(kUp);
            return vine_attaches(above, kUp) || block_of(above) == block_of(state);
        }
        case block_kind::kHangingRoots: return level.sturdy(x, y + 1, z, kDown);  // HangingRootsBlock
        case block_kind::kSporeBlossom:  // SporeBlossomBlock: "Block.canSupportCenter(level, pos.above(), DOWN) &&
                                         // !level.isWaterAt(pos)"
            return hangs() && !t.in_water(level.block(x, y, z));
        case block_kind::kLantern:  // LanternBlock: Block.canSupportCenter of what it hangs from or stands on
            return (state - info.first_state) / props::lantern::kHangingStride != 0 ? level.center(x, y - 1, z, kUp) : hangs();
        case block_kind::kSpeleothem: {
            // SpeleothemBlock.isValidSpeleothemPlacement: behind it - under one that points up, over one that points down - a
            // whole face, or more of itself that points the same way.
            constexpr u32 kPoints = props::pointed_dripstone::kVertical_directionStride;
            const auto tip = [](BlockState s, const BlockInfo& its) {
                return (s - its.first_state) / kPoints % 2 ? u32{kDown} : u32{kUp};
            };
            const u32 dir = tip(state, info), back = opposite(dir);
            const BlockState there = at(back);
            return level.sturdy(x, y + kStepY[back], z, dir) || (block_of(there) == block_of(state) && tip(there, info) == dir);
        }
        case block_kind::kBell: {  // BellBlock: under a ceiling, on a block whose middle holds it; else on a whole face
            namespace bell = props::bell;
            enum : u32 { kFloor, kCeiling };  // BellAttachType
            const u32 attached = (state - info.first_state) / bell::kAttachmentStride;
            if (attached == kCeiling) return hangs();
            return against(attached == kFloor ? u32{kUp} : opposite(horizontal(state, info, bell::kFacingStride)));
        }
        case block_kind::kFire: {  // FireBlock: on a whole face, or where something beside it, over it or under it burns
            if (level.sturdy(x, y - 1, z, kUp)) return true;
            for (u32 dir = 0; dir < 6; ++dir)
                if (can_burn(t, at(dir))) return true;
            return false;
        }
        case block_kind::kSoulFire:  // SoulFireBlock: on what is of #soul_fire_base_blocks
            return (t.fire[block_of(below())].flags & proto::gen::fire::kSoulBase) != 0;
        case block_kind::kFarmland: {  // FarmlandBlock: nothing solid on it - or what keeps farmland (a crop, a stem, a fence
                                       // gate)
            const BlockState above = at(kUp);
            return !is_solid(above) || (t.grow[above] & state::kMaintainsFarmland) != 0;
        }
        case block_kind::kPath: {  // PathBlock: not under what is solid - but a fence gate
            const BlockState above = at(kUp);
            return !is_solid(above) || block_info_of(above).kind == block_kind::kGate;
        }
        case block_kind::kScaffolding: return scaffolding_distance(level, x, y, z) < 7;
        case block_kind::kDoor: {  // DoorBlock: the lower half on a whole face, the upper half on its own block
            if (!upper(state, info, props::door::kHalfStride)) return level.sturdy(x, y - 1, z, kUp);
            return block_of(below()) == block_of(state);
        }

        // ---- redstone
        case block_kind::kWire: {  // RedstoneWireBlock.canSurviveOn: a whole face to lie on - or a hopper
            return level.sturdy(x, y - 1, z, kUp) || block_of(below()) == block_of(static_cast<BlockState>(blk::kHopper));
        }
        case block_kind::kRepeater:
        case block_kind::kComparator:   // DiodeBlock.canSurviveOn: isFaceSturdy(UP, SupportType.RIGID)
        case block_kind::kRail:         // BaseRailBlock: Block.canSupportRigidBlock
        case block_kind::kPoweredRail:  // ...
        case block_kind::kDetectorRail: return level.rigid(x, y - 1, z);
        case block_kind::kPlate:
        case block_kind::kWeightedPlate:  // BasePressurePlateBlock
            return level.rigid(x, y - 1, z) || level.center(x, y - 1, z, kUp);
        case block_kind::kLever:
        case block_kind::kButton: {  // FaceAttachedHorizontalDirectionalBlock.canAttach
            enum : u32 { kFaceFloor, kFaceWall, kFaceCeiling };
            const u32 face = (state - info.first_state) / props::button::kFaceStride;
            return against(face == kFaceCeiling ? u32{kDown}
                           : face == kFaceFloor ? u32{kUp}
                                                : horizontal(state, info, props::button::kFacingStride));
        }
        case block_kind::kTripwireHook:  // TripWireHookBlock: on a whole face behind it
            return against(horizontal(state, info, props::tripwire_hook::kFacingStride));
        case block_kind::kPistonHead: {  // PistonHeadBlock: on the piston it came out of (isFittingBase), or on one that is on
                                         // its way
            const u32 facing = kFacingOfSix[(state - props::piston_head::kFirst) / props::piston_head::kFacingStride];
            return level.holds_head(state, at(opposite(facing)));
        }
        default: return true;  // BlockBehaviour.canSurvive
    }
}

}  // namespace world
