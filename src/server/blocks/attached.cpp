// SPDX-License-Identifier: GPL-3.0-or-later
// What lies on a block, hangs from one or clings to one: carpets, the pale moss carpet, the ladder, the lily
// pad, layers of snow, the blocks of faces (glow lichen, the sculk vein, a clump of resin), hanging moss, the
// spore blossom, the dirt path, scaffolding. Each is asked where it may be (canSurvive), what it is placed as
// (getStateForPlacement) and what it becomes when a block beside it changes (updateShape) - by
// server/blocks/block_actions.cpp and server/blocks/block_updates.cpp.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   CarpetBlock, MossyCarpetBlock (getUpdatedState, createTopperWithSideChance, setPlacedBy, its bone meal)
//   LadderBlock, LilyPadBlock.mayPlaceOn, SnowLayerBlock, SporeBlossomBlock, PathBlock
//   MultifaceBlock (canAttachTo, getStateForPlacement, isValidStateForPlacement, updateShape, canBeReplaced)
//   MultifaceSpreader, its DefaultSpreaderConfig and its three SpreadTypes (the lichen's bone meal; the sculk
//   vein's spreading is its catalyst's charge: server/blocks/sculk.cpp)
//   HangingMossBlock (canStayAtPosition, getTip, its bone meal)
//   ScaffoldingBlock (getDistance, isBottom, tick), ScaffoldingBlockItem.updatePlacementContext
//
// What is NOT here:
//   * a boat on a lily pad (LilyPadBlock.entityInside breaks the pad): there are no boats;
//   * snow that falls (ServerLevel.tickPrecipitation): rain falls on no block yet. A layer melts by a light all the same;
//   * the "build limit" message of a row of scaffolding that leaves the world.
#include "server/game.hpp"
#include "world/shapes.hpp"

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace block_flag = world::block_flag;
namespace props = proto::gen::props;
namespace st = world::state;
using world::shapes::flag;
using world::shapes::with_flag;

namespace {

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }
constexpr u8 kHorizontal[4] = {world::kNorth, world::kEast, world::kSouth, world::kWest};  // Direction.Plane.HORIZONTAL

template <usize N>
bool one_of(const unsigned short (&blocks)[N], BlockState state) {
    const u32 block = world::block_of(state);
    for (const unsigned short b : blocks)
        if (b == block) return true;
    return false;
}

// ---- MultifaceBlock: down, east, north, south, up, waterlogged, west - a face that is there is `true`.
constexpr u32 kFaceStride[6] = {props::multiface::kDownStride,  props::multiface::kUpStride,   props::multiface::kNorthStride,
                                props::multiface::kSouthStride, props::multiface::kWestStride, props::multiface::kEastStride};
bool has_face(BlockState s, const BlockInfo& info, u32 dir) { return flag(s, info, kFaceStride[dir]); }
u32 face_count(BlockState s, const BlockInfo& info) {
    u32 n = 0;
    for (u32 dir = 0; dir < 6; ++dir) n += has_face(s, info, dir) ? 1 : 0;
    return n;
}

// ---- MossyCarpetBlock: bottom (true, false), then east, north, south, west (none, low, tall).
enum : u32 { kSideNone, kSideLow, kSideTall };
constexpr u32 kMossStride[6] = {0,
                                0,
                                props::mossy_carpet::kNorthStride,
                                props::mossy_carpet::kSouthStride,
                                props::mossy_carpet::kWestStride,
                                props::mossy_carpet::kEastStride};
bool moss_base(BlockState s, const BlockInfo& info) { return flag(s, info, props::mossy_carpet::kBottomStride); }
u32 moss_side(BlockState s, const BlockInfo& info, u32 dir) { return (s - info.first_state) / kMossStride[dir] % 3; }
BlockState with_moss_side(BlockState s, const BlockInfo& info, u32 dir, u32 side) {
    return static_cast<BlockState>(s + (static_cast<i32>(side) - static_cast<i32>(moss_side(s, info, dir))) *
                                           static_cast<i32>(kMossStride[dir]));
}
bool moss_has_faces(BlockState s, const BlockInfo& info) {  // hasFaces
    return moss_base(s, info) || (s - info.first_state) % props::mossy_carpet::kBottomStride != 0;
}

// ---- ScaffoldingBlock: bottom (true, false), distance (0..7), waterlogged.
u32 scaffold_distance(BlockState s, const BlockInfo& info) {
    return (s - info.first_state) / props::scaffolding::kDistanceStride % 8;
}
BlockState scaffold_state(const BlockInfo& info, u32 distance, bool bottom, bool wet) {
    return static_cast<BlockState>(info.first_state + (bottom ? 0 : props::scaffolding::kBottomStride) +
                                   distance * props::scaffolding::kDistanceStride + (wet ? 0 : 1));
}

}  // namespace

// BlockBehaviour.canSurvive of the blocks of this file.
bool Game::attached_survives(BlockState state, const BlockInfo& info, BlockPos pos) const {
    const BlockState below = state_for_client({pos.x, pos.y - 1, pos.z});
    const BlockState above = state_for_client({pos.x, pos.y + 1, pos.z});
    switch (info.kind) {
        case block_kind::kCarpet: return !world::is_air(below);  // CarpetBlock: "!level.isEmptyBlock(pos.below())"
        case block_kind::kMossyCarpet:                           // a base on anything, a carpet without one on a base
            if (moss_base(state, info)) return !world::is_air(below);
            return world::block_of(below) == world::block_of(state) && moss_base(below, info);
        case block_kind::kLadder: {  // LadderBlock.canAttachTo: the block behind it has a whole face towards it
            const u32 facing = world::kNorth + (state - info.first_state) / props::ladder::kFacingStride;
            return face_sturdy_at(step(pos, world::opposite(facing)), facing);
        }
        case block_kind::kShelfMushroom: {  // ShelfMushroomBlock.canSurvive: the same, of its own facing
            const u32 facing = world::kNorth + (state - info.first_state) % props::shelf_mushroom::kAgeStride;
            return face_sturdy_at(step(pos, world::opposite(facing)), facing);
        }
        case block_kind::kLilyPad:
            // LilyPadBlock.mayPlaceOn: on a source of water, or on ice - with nothing wet in its own place
            // ("fluidAbove.is(Fluids.EMPTY)": the block over the one it lies on).
            return (world::holds_water_source(below) || one_of(gen::attached::kLilyPadBlocks, below)) &&
                   !world::fluid_of(state_for_client(pos));
        case block_kind::kSnowLayer:
            if (one_of(gen::attached::kNoSnowLayer, below)) return false;
            if (one_of(gen::attached::kSnowLayerOverride, below)) return true;
            // "Block.isFaceFull(belowState.getCollisionShape(level, pos.below()), UP) || eight layers of itself"
            return world::collision_face_full(below, world::kUp) ||
                   (world::block_of(below) == world::block_of(state) && below - info.first_state == 7);
        case block_kind::kMultiface: {  // every face it has holds, and it has one
            bool any = false;
            for (u32 dir = 0; dir < 6; ++dir) {
                if (!has_face(state, info, dir)) continue;
                if (!vine_attaches(step(pos, dir), dir)) return false;
                any = true;
            }
            return any;
        }
        case block_kind::kHangingMoss:  // canStayAtPosition: under what holds a face, or under more of itself
            return ((st::kFaceFull[above] >> world::kDown) & 1) || world::block_of(above) == world::block_of(state);
        case block_kind::kPath:  // PathBlock: not under what is solid - but a fence gate
            return !world::is_solid(above) || world::block_info_of(above).kind == block_kind::kGate;
        case block_kind::kSporeBlossom:  // "Block.canSupportCenter(level, pos.above(), DOWN) && !level.isWaterAt(pos)"
            return world::face_sturdy_center(above, world::kDown) && !world::holds_water(state_for_client(pos));
        case block_kind::kScaffolding: return scaffolding_distance(pos) < 7;
        default: return true;
    }
}

// BlockBehaviour.updateShape of the same blocks: what `state` at `pos` becomes when the block in direction
// `dir` of it is `neighbour`.
BlockState Game::attached_update(BlockState state, const BlockInfo& info, BlockPos pos, u32 dir, BlockState neighbour) {
    switch (info.kind) {
        case block_kind::kCarpet:
        case block_kind::kSnowLayer: return can_survive(state, pos) ? state : world::kAir;
        case block_kind::kMossyCarpet: {
            if (!can_survive(state, pos)) return world::kAir;
            const BlockState shaped = mossy_updated(state, pos, false);
            return moss_has_faces(shaped, info) ? shaped : world::kAir;
        }
        case block_kind::kLadder: {
            const u32 facing = world::kNorth + (state - info.first_state) / props::ladder::kFacingStride;
            return world::opposite(dir) == facing && !can_survive(state, pos) ? world::kAir : state;
        }
        case block_kind::kShelfMushroom: {
            const u32 facing = world::kNorth + (state - info.first_state) % props::shelf_mushroom::kAgeStride;
            return world::opposite(dir) == facing && !can_survive(state, pos) ? world::kAir : state;
        }
        case block_kind::kLilyPad: return can_survive(state, pos) ? state : world::kAir;  // (VegetationBlock.updateShape)
        case block_kind::kMultiface: {
            // (Without a face it is nothing; with one towards what changed, it keeps that while it holds.)
            if (face_count(state, info) == 0) return world::kAir;
            if (!has_face(state, info, dir) || ((st::kFaceFull[neighbour] >> world::opposite(dir)) & 1)) return state;
            return face_count(state, info) == 1 ? world::kAir : with_flag(state, info, kFaceStride[dir], false);
        }
        case block_kind::kHangingMoss: {
            if (!can_survive(state, pos)) schedule_tick(pos, state, 1);
            const bool tip = world::block_of(state_for_client({pos.x, pos.y - 1, pos.z})) != world::block_of(state);
            return with_flag(state, info, props::hanging_moss::kTipStride, tip);
        }
        case block_kind::kPath:
            if (dir == world::kUp && !can_survive(state, pos)) schedule_tick(pos, state, 1);
            return state;
        case block_kind::kSporeBlossom: return dir == world::kUp && !can_survive(state, pos) ? world::kAir : state;
        case block_kind::kScaffolding:  // it looks again how far it is from what holds it, a tick on
            schedule_tick(pos, state, 1);
            return state;
        default: return state;
    }
}

// BlockBehaviour.tick of them.
void Game::tick_attached(BlockState state, const BlockInfo& info, BlockPos pos) {
    switch (info.kind) {
        case block_kind::kHangingMoss:
            if (!can_survive(state, pos)) break_block(pos, true);
            break;
        case block_kind::kPath: turn_to_base_block(state, pos); break;  // PathBlock.tick: whatever is above it now
        case block_kind::kScaffolding: {
            const u32 distance = scaffolding_distance(pos);
            const BlockState now = scaffold_state(info, distance, scaffolding_bottom(pos, distance), world::fluid_of(state) != 0);
            if (distance == 7) {
                // Nothing holds it: it falls - or, having been held a moment ago, breaks.
                if (scaffold_distance(state, info) == 7)
                    fall(pos, now);
                else
                    break_block(pos, true);
            } else if (now != state) {
                set_block(pos, now);
            }
            break;
        }
        default: break;
    }
}

// SnowLayerBlock.randomTick: where the light of blocks is above eleven it is gone, and drops what it drops.
void Game::tick_snow_layer(BlockState state, BlockPos pos) {
    if (world_.light().light(world::LightEngine::kBlock, pos.x, pos.y, pos.z) <= 11) return;
    drop_resources(state, pos);
    remove_block(pos);
    game_event(events::kBlockDestroy, pos, kNone, state);
}

// BlockBehaviour.canBeReplaced(state, context) of the classes here that have their own. `clicked`:
// BlockPlaceContext.replacingClickedOnBlock().
bool Game::attached_replaceable(BlockState s, const BlockInfo& b, u32 item, u32 face, bool clicked) const {
    switch (b.kind) {
        case block_kind::kSnowLayer: {  // one more layer of its own item, onto its top; else as a single layer gives way
            const u32 layers = s - b.first_state + 1;
            if (item == b.item && layers < 8) return !clicked || face == world::kUp;
            return layers == 1;
        }
        // MultifaceBlock: to any other item - and to its own while it has a face to spare.
        case block_kind::kMultiface: return item != b.item || face_count(s, b) < 6;
        case block_kind::kScaffolding: return item == b.item;  // to more scaffolding alone
        default: return false;
    }
}

// ---------------------------------------------------------------------------- placing

// Block.getStateForPlacement of kPlaceLadder ... kPlaceScaffolding; Section::kNoState: it cannot be.
BlockState Game::attached_for_placement(u32 pi, const sb::UseItemOn& u, const BlockInfo& block, u32 kind, BlockPos at,
                                        bool replacing_clicked) const {
    const BlockState there = state_for_client(at);
    const bool wet = world::holds_water_source(there);
    switch (kind) {
        case block_flag::kPlaceLadder: {
            // Not onto a ladder that hangs on the face that was clicked; then on the first wall it looks at that holds it.
            if (!replacing_clicked) {
                const BlockState behind = state_for_client(step(at, world::opposite(u.direction)));
                if (world::block_of(behind) == world::block_of(block.default_state) && u.direction >= world::kNorth &&
                    (behind - block.first_state) / props::ladder::kFacingStride == u.direction - world::kNorth)
                    return world::Section::kNoState;
            }
            u32 dirs[6];
            placement_directions(pi, u.direction, replacing_clicked, dirs);
            for (const u32 dir : dirs) {
                if (dir < world::kNorth) continue;
                const BlockState s = static_cast<BlockState>(
                    block.first_state + (world::opposite(dir) - world::kNorth) * props::ladder::kFacingStride + 1);
                if (can_survive(s, at)) return static_cast<BlockState>(s - (wet ? 1 : 0));
            }
            return world::Section::kNoState;
        }
        case block_flag::kPlaceShelfMushroom: {  // on the first wall its placer looks at that holds it, the smaller one
            u32 dirs[6];
            placement_directions(pi, u.direction, replacing_clicked, dirs);
            for (const u32 dir : dirs) {
                if (dir < world::kNorth) continue;
                const BlockState s = static_cast<BlockState>(block.first_state + (world::opposite(dir) - world::kNorth) *
                                                                                     props::shelf_mushroom::kFacingStride);
                if (can_survive(s, at)) return s;
            }
            return world::Section::kNoState;
        }
        case block_flag::kPlaceSnowLayer:  // one more onto the layers that are there
            if (world::block_of(there) == world::block_of(block.default_state))
                return static_cast<BlockState>(std::min<u32>(there + 1, block.first_state + 7));
            return block.default_state;
        case block_flag::kPlaceMultiface: {
            u32 dirs[6];
            placement_directions(pi, u.direction, replacing_clicked, dirs);
            for (const u32 dir : dirs)
                if (multiface_valid(block, there, at, dir)) return multiface_with(block, there, dir);
            return world::Section::kNoState;
        }
        case block_flag::kPlaceMossyCarpet: return mossy_updated(block.default_state, at, true);
        case block_flag::kPlaceScaffolding: {
            const u32 distance = scaffolding_distance(at);
            return scaffold_state(block, distance, scaffolding_bottom(at, distance), wet);
        }
        default: return block.default_state;
    }
}

// MultifaceBlock.isValidStateForPlacement: a face towards `dir` at `at`, where `old` is - not one it has, and on
// what holds one.
bool Game::multiface_valid(const BlockInfo& block, BlockState old, BlockPos at, u32 dir) const {
    if (world::block_of(old) == world::block_of(block.default_state) && has_face(old, block, dir)) return false;
    return vine_attaches(step(at, dir), dir);
}

// MultifaceBlock.getStateForPlacement(oldState, level, pos, direction), of a face that is valid: onto the
// block of it that is there, or a new one - wet in a source of water.
BlockState Game::multiface_with(const BlockInfo& block, BlockState old, u32 dir) const {
    BlockState state = old;
    if (world::block_of(old) != world::block_of(block.default_state))
        state = static_cast<BlockState>(block.default_state -
                                        (world::holds_water_source(old) ? props::multiface::kWaterloggedStride : 0));
    return with_flag(state, block, kFaceStride[dir], true);
}

// MossyCarpetBlock.getUpdatedState: a side against every whole face beside it - new ones only where `create_sides`
// or it has its base - tall where the carpet above has that side and no base, and none, of a carpet without a
// base, where the one below has none.
BlockState Game::mossy_updated(BlockState state, BlockPos pos, bool create_sides) const {
    const BlockInfo& info = world::block_info_of(state);
    const bool base = moss_base(state, info);
    create_sides |= base;
    const BlockState above = state_for_client({pos.x, pos.y + 1, pos.z}), below = state_for_client({pos.x, pos.y - 1, pos.z});
    const bool moss_above = world::block_of(above) == world::block_of(state);
    const bool moss_below = world::block_of(below) == world::block_of(state);
    for (const u32 dir : kHorizontal) {
        u32 side =
            vine_attaches(step(pos, dir), dir) ? (create_sides ? u32{kSideLow} : moss_side(state, info, dir)) : u32{kSideNone};
        if (side == kSideLow) {
            if (moss_above && moss_side(above, info, dir) != kSideNone && !moss_base(above, info)) side = kSideTall;
            if (!base && moss_below && moss_side(below, info, dir) == kSideNone) side = kSideNone;
        }
        state = with_moss_side(state, info, dir, side);
    }
    return state;
}

// MossyCarpetBlock.createTopperWithSideChance: the carpet without a base that hangs over the one at `pos` - each
// of its sides kept by `keep` (a coin for who places one, always for bone meal); air: none.
BlockState Game::mossy_topper(BlockState carpet, BlockPos pos, bool by_chance) {
    const BlockInfo& info = world::block_info_of(carpet);
    const BlockPos above{pos.x, pos.y + 1, pos.z};
    const BlockState there = state_for_client(above);
    const bool moss = world::block_of(there) == world::block_of(carpet);
    if ((moss && moss_base(there, info)) || (!moss && !world::is_replaceable(there))) return world::kAir;
    BlockState topper =
        mossy_updated(static_cast<BlockState>(info.default_state + props::mossy_carpet::kBottomStride), above, true);
    for (const u32 dir : kHorizontal)
        if (moss_side(topper, info, dir) != kSideNone && by_chance && !(random() >> 63))  // RandomSource.nextBoolean
            topper = with_moss_side(topper, info, dir, kSideNone);
    return moss_has_faces(topper, info) && topper != there ? topper : world::kAir;
}

// MossyCarpetBlock.setPlacedBy: by chance, the carpet that hangs above it.
void Game::mossy_placed(BlockPos pos, BlockState state) {
    const BlockState topper = mossy_topper(state, pos, true);
    if (!world::is_air(topper)) set_block({pos.x, pos.y + 1, pos.z}, topper);
}

// ScaffoldingBlock.getDistance: none on a whole face; one more than the scaffolding below, or beside it,
// whichever is nearest to what holds it; seven with nothing.
u32 Game::scaffolding_distance(BlockPos pos) const {
    const BlockState below = state_for_client({pos.x, pos.y - 1, pos.z});
    const BlockInfo& below_info = world::block_info_of(below);
    u32 distance = 7;
    if (below_info.kind == block_kind::kScaffolding)
        distance = scaffold_distance(below, below_info);
    else if (world::face_sturdy(below, world::kUp))
        return 0;
    for (const u32 dir : kHorizontal) {
        const BlockState beside = state_for_client(step(pos, dir));
        const BlockInfo& info = world::block_info_of(beside);
        if (info.kind != block_kind::kScaffolding) continue;
        distance = std::min(distance, scaffold_distance(beside, info) + 1);
        if (distance == 1) break;
    }
    return distance;
}

// ScaffoldingBlock.isBottom: a piece that hangs, with none below it.
bool Game::scaffolding_bottom(BlockPos pos, u32 distance) const {
    return distance > 0 && world::block_info_of(state_for_client({pos.x, pos.y - 1, pos.z})).kind != block_kind::kScaffolding;
}

// ScaffoldingBlockItem.updatePlacementContext: used on scaffolding, the piece goes to the end of the row - up,
// or the way its player looks when the top was clicked (a sneaking player's goes out of the face it clicked) -
// seven pieces at most sideways; used anywhere else, it is placed where something would hold it. False: nowhere -
// and who would build over the top of the world with it is told so.
// `at` is where a block would go, and where this one does.
bool Game::scaffolding_place_at(u32 pi, const sb::UseItemOn& u, const ItemStack& held, BlockPos& at) {
    const BlockInfo& there = world::block_info_of(state_for_client(at));
    if (there.kind != block_kind::kScaffolding) return scaffolding_distance(at) != 7;
    u32 dir;
    if (players_[pi].shift)
        dir = u.inside ? world::opposite(u.direction) : u.direction;
    else
        dir = u.direction == world::kUp ? horizontal_direction(ents_.yaw[pi]) : u32{world::kUp};
    BlockPos to = step(at, dir);
    for (u32 sideways = 0; sideways < 7;) {
        if (to.y < world_.min_y() || to.y > world_.max_y()) {  // Level.isInWorldBounds
            if (to.y > world_.max_y()) build_limit_message(pi, true);
            return false;
        }
        const BlockState s = state_for_client(to);
        if (world::block_info_of(s).kind != block_kind::kScaffolding) {
            if (!can_be_replaced(pi, s, held, u, true)) return false;
            at = to;
            return true;
        }
        to = step(to, dir);
        if (dir >= world::kNorth) ++sideways;
    }
    return false;
}

// ---------------------------------------------------------------------------- bone meal

// HangingMossBlock.performBonemeal: one more of it under its tip, where air is.
bool Game::meal_hanging_moss(BlockState state, const BlockInfo& info, BlockPos pos) {
    BlockPos tip = pos;
    while (world::block_of(state_for_client({tip.x, tip.y - 1, tip.z})) == world::block_of(state)) --tip.y;
    const BlockPos grow{tip.x, tip.y - 1, tip.z};
    if (!world::is_air(state_for_client(grow)) || grow.y < world_.min_y()) return false;
    set_block(grow, with_flag(state, info, props::hanging_moss::kTipStride, true));
    return true;
}

// MossyCarpetBlock.performBonemeal: the carpet above its base, with every side it can have.
bool Game::meal_mossy_carpet(BlockState state, const BlockInfo& info, BlockPos pos) {
    if (!moss_base(state, info)) return false;
    const BlockState topper = mossy_topper(state, pos, false);
    if (world::is_air(topper)) return false;
    set_block({pos.x, pos.y + 1, pos.z}, topper);
    return true;
}

// GlowLichenBlock.performBonemeal -> MultifaceSpreader.spreadFromRandomFaceTowardRandomDirection: from one of
// its faces, in an order that is drawn, one more face - in its own block, on the block beside it, or round the
// corner of what it clings to (SpreadType, in that order) - the first that can be. False where none can
// (isValidBonemealTarget: canSpreadInAnyDirection).
bool Game::meal_lichen(BlockState state, const BlockInfo& info, BlockPos pos) {
    struct Spread {
        BlockPos pos;
        u32 face;
    };
    // MultifaceSpreader.getSpreadFromFaceTowardDirection, with DefaultSpreaderConfig.canSpreadInto.
    const auto spread_from = [&](u32 from, u32 towards, Spread& out) {
        if ((from >> 1) == (towards >> 1)) return false;
        if (!has_face(state, info, from) || has_face(state, info, towards)) return false;
        const BlockPos beside = step(pos, towards);
        const Spread tries[3] = {{pos, towards}, {beside, from}, {step(beside, from), world::opposite(towards)}};
        for (const Spread& s : tries) {
            const BlockState there = state_for_client(s.pos);
            const bool own = world::block_of(there) == world::block_of(state);
            // stateCanBeReplaced: air, more of itself, or a source of water (the block of it).
            if (!world::is_air(there) && !own &&
                !(world::block_of(there) == world::block_of(gen::block::kWater) && world::holds_water_source(there)))
                continue;
            if (!multiface_valid(info, there, s.pos, s.face)) continue;
            out = s;
            return true;
        }
        return false;
    };
    Spread found;
    bool any = false;
    for (u32 from = 0; from < 6 && !any; ++from)
        for (u32 towards = 0; towards < 6 && !any; ++towards) any = spread_from(from, towards, found);
    if (!any) return false;
    const auto shuffled = [&](u32 out[6]) {  // Direction.allShuffled
        for (u32 i = 0; i < 6; ++i) out[i] = i;
        for (u32 i = 6; i > 1; --i) std::swap(out[i - 1], out[random_int(i)]);
    };
    u32 faces[6];
    shuffled(faces);
    for (const u32 from : faces) {
        if (!has_face(state, info, from)) continue;
        u32 dirs[6];
        shuffled(dirs);
        for (const u32 towards : dirs) {
            if (!spread_from(from, towards, found)) continue;
            // SpreadConfig.placeBlock: "level.setBlock(pos, spreadState, 2)"
            if (set_block(found.pos, multiface_with(info, state_for_client(found.pos), found.face), kUpdateClients)) return true;
        }
    }
    return true;
}

}  // namespace server
