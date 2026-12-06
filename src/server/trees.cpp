// SPDX-License-Identifier: GPL-3.0-or-later
// Trees in a world that is lived in: saplings and the mangrove's propagule, which grow into one; leaves,
// which know how far their log is and go when it is gone; and a feature of world generation placed where
// somebody stands (Feature.place on a ServerLevel).
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   SaplingBlock (randomTick, advanceTree, the three of BonemealableBlock)
//   TreeGrower (growTree, canGrow, getMinimumHeight, hasFlowers, findTwoByTwoSaplingPos)
//   MangrovePropaguleBlock (canSurvive, updateShape, randomTick, getStateForPlacement, bone meal)
//   LeavesBlock (updateShape, tick, randomTick, updateDistance, getStateForPlacement), MangroveLeavesBlock
//   TreeFeature.place as far as it differs in a level from a chunk in the making: what is told to whom
// Their place in the hooks is server/block_updates.cpp.
//
// The tree itself is src/worldgen's (tree.cpp), which is vanilla's TreeFeature block for block and works on a
// worldgen::Region - the nine chunks a decoration has at hand. So a tree of the live world is placed in a
// copy: the chunks around the sapling as a Region reads them (their sections are borrowed, not copied: a
// Region packs nothing until it is told to, and this one is told to forget), the feature run there, and every
// block it set - in the order it set them - set in the world as TreeFeature sets it in a level
// (Level.setBlock(pos, state, 19): the neighbours hear of it, their shapes are left alone). What vanilla does
// last, StructureTemplate.updateShapeAtEdge, is done here by the game's own hooks - a fence beside the trunk
// reaches for it, the leaves of the tree next to it look for their log again.
//
// What a tree reads while it is placed is the world as it was when it began: in vanilla a block that hears
// of a log beside it (neighborChanged) could change before the tree reads it. Nothing ported does.
//
// What is NOT here:
//   * the azalea's tree and the huge mushroom out of bone meal - the same road (grow_feature), not taken yet;
//   * game events, and the sound of leaves (animateTick is the client's).
#include "server/game.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/shape.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace st = world::state;
namespace ft = proto::gen::worldgen::feature;

// What a feature is placed with, kept from one to the next (the tick thread's; made when the first tree grows).
struct LiveFeatures {
    worldgen::RegionWork region;
    worldgen::FeatureWork work;
    world::GenChunk chunks[9];
    // RandomState's seeds, of a world whose chunks the overworld's generator does not make (a flat one):
    // a Region is one of a world. Nothing a tree does asks it.
    std::unique_ptr<worldgen::Overworld> overworld;
    std::vector<i32> trace;  // x, y, z, state of every block the feature set, in that order
};
void LiveFeaturesFree::operator()(LiveFeatures* p) const { delete p; }

namespace {

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }

const ft::Grower* grower_of(const BlockInfo& info) {
    for (const ft::GrowerBlock& b : ft::kGrowerBlocks)
        if (b.first_state == info.first_state) return &ft::kGrowers[b.grower];
    return nullptr;
}

// ---- MangrovePropaguleBlock's state: age (0..4), hanging, stage (0, 1), waterlogged - each of the last (true, false).
namespace pp = props::propagule;
constexpr u32 kPropaguleGrown = 4;  // MangrovePropaguleBlock.isFullyGrown
bool propagule_hangs(BlockState s, const BlockInfo& info) { return (s - info.first_state) / pp::kHangingStride % 2 == 0; }
u32 propagule_age(BlockState s, const BlockInfo& info) { return (s - info.first_state) / pp::kAgeStride; }

// SaplingBlock.STAGE - the one property of a sapling, and one of the propagule's.
u32 stage_stride(const BlockInfo& info) {
    return info.kind == block_kind::kPropagule ? pp::kStageStride : props::sapling::kStageStride;
}

// ---- LeavesBlock's: distance (1..7), persistent, waterlogged.
namespace lv = props::leaves;
constexpr u32 kDecayDistance = 7;  // LeavesBlock.DECAY_DISTANCE
u32 leaf_distance(BlockState s, const BlockInfo& info) { return (s - info.first_state) / lv::kDistanceStride + 1; }
bool leaf_persistent(BlockState s, const BlockInfo& info) { return (s - info.first_state) / lv::kPersistentStride % 2 == 0; }
// LeavesBlock.getDistanceAt: nothing from a log, its own from leaves, seven from anything else.
u32 distance_at(BlockState s) {
    if (st::kTree[s] & st::kPreventsLeafDecay) return 0;
    if (st::kTree[s] & st::kHasDistance) return leaf_distance(s, world::block_info_of(s));
    return kDecayDistance;
}

}  // namespace

// ---------------------------------------------------------------------------- a feature in the live world

// Feature.place(level, generator, random, origin) of a row of the features' table. False: it placed nothing -
// or the chunks around are not all there, which vanilla would wait for.
bool Game::grow_feature(u32 feature, BlockPos origin) {
    if (world_.min_y() != worldgen::Region::kMinY || world_.sections() != worldgen::Terrain::kSections) return false;
    const i32 cx = origin.x >> 4, cz = origin.z >> 4;
    const world::Chunk* live[9];
    for (i32 i = 0; i < 9; ++i)
        if (!(live[i] = world_.find(cx - 1 + i % 3, cz - 1 + i / 3))) return false;
    if (!live_features_) live_features_.reset(new LiveFeatures());
    LiveFeatures& lf = *live_features_;
    if (!noise_generator_ && !lf.overworld) lf.overworld = std::make_unique<worldgen::Overworld>(info_.seed);
    world::GenChunk* chunks[9];
    for (u32 i = 0; i < 9; ++i) {
        world::GenChunk& g = lf.chunks[i];
        const world::Chunk& c = *live[i];
        g.x = c.x, g.z = c.z;
        g.sections_count = static_cast<u8>(worldgen::Terrain::kSections);
        for (u32 si = 0; si < worldgen::Terrain::kSections; ++si) g.sections[si] = c.sections[si];
        // The heightmaps a live chunk keeps (the floor of the sea is not one of them: nothing here asks).
        for (u32 column = 0; column < 256; ++column) {
            g.height[world::heightmap::kWorldSurface][column] = static_cast<i16>(c.world_surface.get(column));
            g.height[world::heightmap::kMotionBlocking][column] = static_cast<i16>(c.motion_blocking.get(column));
            g.height[world::heightmap::kMotionBlockingNoLeaves][column] =
                static_cast<i16>(c.motion_blocking_no_leaves.get(column));
        }
        chunks[i] = &g;
    }
    lf.trace.clear();
    // TreeFeature.BLOCK_UPDATE_FLAGS (19): told to the neighbours and the clients, the shapes around left as they are.
    static constexpr u32 kTreeFlags = kUpdateNeighbors | kUpdateClients | kUpdateKnownShape;
    bool placed;
    {
        worldgen::Region region(lf.region, noise_generator_ ? noise_generator_->world() : *lf.overworld, chunks, cx - 1, cz - 1,
                                3, 3);
        region.begin(cx, cz);
        u64 folded = 0;
        region.set_log(&folded);
        region.set_trace(&lf.trace);
        lf.work.edge_is_callers = true;
        worldgen::Decorator decorator(region, lf.work);
        // (The level's own source in vanilla: which tree it is, is nobody's to foretell.)
        worldgen::FeatureRandom source{worldgen::XoroshiroRandom{random(), random()}};
        placed = decorator.place_feature(feature, source, {origin.x, origin.y, origin.z});
        // The sections are the world's again before the world changes.
        region.discard();
        for (world::GenChunk& g : lf.chunks)
            for (u32 si = 0; si < worldgen::Terrain::kSections; ++si) g.sections[si] = world::Section{};
        for (usize at = 0; at + 4 <= lf.trace.size(); at += 4) {
            const BlockPos pos{lf.trace[at], lf.trace[at + 1], lf.trace[at + 2]};
            const BlockState state = static_cast<BlockState>(lf.trace[at + 3]);
            if (!set_block(pos, state, kTreeFlags)) continue;
            // A block entity the feature filled in (a nest's bees): nothing here knows what it holds - it is
            // kept as the tag a chunk in the making would save, like the nest of a tree that came with the world.
            const u32 type = world::block_info_of(state).block_entity;
            const std::span<const u8> tag = region.block_entity_tag(pos.x, pos.y, pos.z);
            if (!tag.empty() && (world::flags_of(state) & st::kBlockEntity) && type < gen::block_entity_type::kCount &&
                world_.block(pos.x, pos.y, pos.z) == state && !world_.block_entity(pos.x, pos.y, pos.z))
                world_.add_block_entity(pos.x, pos.y, pos.z, type, keep_opaque(tag));
        }
    }
    for (world::GenChunk& g : lf.chunks) {
        g.marks.clear(), g.block_ticks.clear(), g.fluid_ticks.clear(), g.block_entities.clear();
        g.tags.clear(), g.notes.clear(), g.entities.clear();
        g.entity_count = 0;
    }
    // TreeFeature.place: StructureTemplate.updateShapeAtEdge(level, 3, shape, ...) - every face between a block
    // of the tree and one that is not: the one inside is asked its shape, then the one outside, and what
    // either becomes is set without telling its neighbours ("updateFlags & -2").
    if (placed && ft::kFeatures[feature].type == ft::FeatureType::kTree) {
        const i32* b = lf.work.tree_box;
        const worldgen::ShapeBox box{b[0], b[1], b[2], b[3], b[4], b[5]};
        worldgen::for_all_faces(worldgen::ShapeBits{lf.work.shape, box}, [&](i32 x, i32 y, i32 z, u32 dir) {
            const BlockPos pos{x, y, z}, beside_pos = step(pos, dir);
            const BlockState state = world_.block(x, y, z), beside = world_.block(beside_pos.x, beside_pos.y, beside_pos.z);
            const BlockState made = update_shape(state, pos, dir, beside_pos, beside);
            if (made != state) set_block(pos, made, kUpdateClients);
            const BlockState made_beside = update_shape(beside, beside_pos, world::opposite(dir), pos, made);
            if (made_beside != beside) set_block(beside_pos, made_beside, kUpdateClients);
        });
    }
    return placed;
}

// ---------------------------------------------------------------------------- saplings

// TreeGrower.hasFlowers: a flower in the five by three by five blocks around the sapling.
bool Game::flowers_near(BlockPos pos) const {
    for (i32 dy = -1; dy <= 1; ++dy)
        for (i32 dz = -2; dz <= 2; ++dz)
            for (i32 dx = -2; dx <= 2; ++dx)
                if (st::kTree[state_for_client({pos.x + dx, pos.y + dy, pos.z + dz})] & st::kFlower) return true;
    return false;
}

// TreeGrower.findTwoByTwoSaplingPos: the square of four of the sapling's block that `pos` is a corner of -
// its corner of least x and z in `corner`.
bool Game::sapling_square(BlockState state, BlockPos pos, BlockPos& corner) const {
    const u32 block = world::block_of(state);
    for (i32 dx = 0; dx >= -1; --dx)
        for (i32 dz = 0; dz >= -1; --dz) {
            const auto is = [&](i32 x, i32 z) {
                return world::block_of(state_for_client({pos.x + dx + x, pos.y, pos.z + dz + z})) == block;
            };
            if (is(0, 0) && is(1, 0) && is(0, 1) && is(1, 1)) {
                corner = {pos.x + dx, pos.y, pos.z + dz};
                return true;
            }
        }
    return false;
}

// TreeGrower.growTree: the big tree where four stand in a square and the grower has one, else one of its
// trees - with bees, perhaps, where flowers are near. The saplings make room first, and are back if no tree came.
bool Game::grow_tree(BlockState state, BlockPos pos) {
    const ft::Grower* g = grower_of(world::block_info_of(state));
    if (!g) return false;
    // WeightedList.getRandom
    const auto pick = [&](u32 first, u32 count, i32 total) -> i32 {
        if (count == 0 || total <= 0) return -1;
        i32 left = static_cast<i32>(random_int(static_cast<u32>(total)));
        for (u32 i = first; i < first + count; ++i)
            if ((left -= ft::kGrowerTrees[i].weight) < 0) return static_cast<i32>(ft::kGrowerTrees[i].value);
        return -1;
    };
    // TreeGrower.removeSapling (818): no drop, no onPlace, no shapes - the sapling makes room.
    static constexpr u32 kRemoveSapling =
        kUpdateClients | kUpdateKnownShape | kUpdateSuppressDrops | kUpdateSkipContainer | kUpdateSkipOnPlace;
    const auto remove = [&](BlockPos p) {
        set_block(p, static_cast<BlockState>(st::fluid_legacy_of(world_.block(p.x, p.y, p.z))), kRemoveSapling);
    };
    const i32 mega = pick(g->mega, g->mega_count, g->mega_total);
    BlockPos corner;
    if (mega >= 0 && sapling_square(state, pos, corner)) {
        // (getSurroundingBlockStates: the four in this order, as they are)
        const BlockPos four[4] = {corner,
                                  {corner.x + 1, corner.y, corner.z},
                                  {corner.x, corner.y, corner.z + 1},
                                  {corner.x + 1, corner.y, corner.z + 1}};
        BlockState were[4];
        for (u32 i = 0; i < 4; ++i) were[i] = world_.block(four[i].x, four[i].y, four[i].z);
        for (const BlockPos& p : four) remove(p);
        if (grow_feature(static_cast<u32>(mega), corner)) return true;
        for (u32 i = 0; i < 4; ++i) set_block(four[i], were[i], kUpdateAged);  // resetSaplings: 260
        return false;
    }
    const bool with_flowers = flowers_near(pos) && g->flower_count != 0;
    const i32 tree =
        with_flowers ? pick(g->flowers, g->flower_count, g->flower_total) : pick(g->trees, g->tree_count, g->tree_total);
    if (tree < 0) return false;
    remove(pos);
    if (grow_feature(static_cast<u32>(tree), pos)) return true;
    set_block(pos, state, kUpdateAged);
    return false;
}

// SaplingBlock.advanceTree: a stage older - which no client is told - and at the second stage, the tree.
void Game::advance_tree(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    const u32 stride = stage_stride(info);
    if ((state - info.first_state) / stride % 2 == 0)
        set_block(pos, static_cast<BlockState>(state + stride), kUpdateAged);
    else
        grow_tree(state, pos);
}

// MangrovePropaguleBlock.canSurvive: one that hangs, under what holds it (mangrove leaves); one that
// stands, on what its class says (VegetationBlock.mayPlaceOn: its bit of state::kSupport).
bool Game::propagule_survives(BlockState state, const BlockInfo& info, BlockPos pos) const {
    if (propagule_hangs(state, info)) return (st::kTree[state_for_client({pos.x, pos.y + 1, pos.z})] & st::kHoldsPropagule) != 0;
    return (st::kSupport[state_for_client({pos.x, pos.y - 1, pos.z})] & info.alt[0]) != 0;
}

// MangrovePropaguleBlock.getStateForPlacement: standing, of the last age, wet in a source of water.
BlockState Game::propagule_for_placement(const BlockInfo& block, BlockPos at) const {
    const bool wet = world::holds_water_source(state_for_client(at));
    return static_cast<BlockState>(block.first_state + kPropaguleGrown * pp::kAgeStride + pp::kHangingStride + (wet ? 0 : 1));
}

// ---------------------------------------------------------------------------- leaves

// LeavesBlock.updateDistance: one more than the nearest of the six around it says, seven at most - asked in
// the order of Direction.values(), no further once a log is found.
BlockState Game::leaves_updated(BlockState state, BlockPos pos) const {
    u32 distance = kDecayDistance;
    for (u32 dir = 0; dir < 6; ++dir) {
        distance = std::min(distance, distance_at(state_for_client(step(pos, dir))) + 1);
        if (distance == 1) break;
    }
    const BlockInfo& info = world::block_info_of(state);
    return static_cast<BlockState>(state - (leaf_distance(state, info) - 1) * lv::kDistanceStride +
                                   (distance - 1) * lv::kDistanceStride);
}

// LeavesBlock.getStateForPlacement: leaves a hand placed stay (persistent), wet in a source of water.
BlockState Game::leaves_for_placement(const BlockInfo& block, BlockPos at) const {
    const bool wet = world::holds_water_source(state_for_client(at));
    return leaves_updated(static_cast<BlockState>(block.first_state + (kDecayDistance - 1) * lv::kDistanceStride + (wet ? 0 : 1)),
                          at);
}

// ---------------------------------------------------------------------------- the hooks

// BlockBehaviour.updateShape of the propagule and of leaves (a sapling is a plant: VegetationBlock's). The
// tick of the water in a wet one is asked for by Game::update_shape, for every class at once.
BlockState Game::tree_update(BlockState state, const BlockInfo& info, BlockPos pos, u32 dir, BlockState neighbour) {
    if (info.kind == block_kind::kPropagule)  // (the block above, then - as a plant - whichever: one question here)
        return propagule_survives(state, info, pos) ? state : world::kAir;
    // LeavesBlock.updateShape: unless the neighbour is the log it already counts from, it looks again a tick on.
    const u32 from_neighbour = distance_at(neighbour) + 1;
    if (from_neighbour != 1 || leaf_distance(state, info) != from_neighbour) schedule_tick(pos, state, 1);
    return state;
}

// BlockBehaviour.tick: LeavesBlock's - "level.setBlockAndUpdate(pos, updateDistance(state, level, pos))".
void Game::tick_leaves(BlockState state, BlockPos pos) { set_block(pos, leaves_updated(state, pos)); }

// BlockBehaviour.randomTick of the three.
void Game::tick_tree(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    switch (info.kind) {
        case block_kind::kSapling:  // SaplingBlock.randomTick: in the light, one tick in seven
            if (raw_brightness({pos.x, pos.y + 1, pos.z}) >= 9 && random_int(7) == 0) advance_tree(state, pos);
            break;
        case block_kind::kPropagule:
            // MangrovePropaguleBlock.randomTick: one that stands grows as a sapling does, in any light; one
            // that hangs is an age older until it is grown.
            if (!propagule_hangs(state, info)) {
                if (random_int(7) == 0) advance_tree(state, pos);
            } else if (propagule_age(state, info) < kPropaguleGrown) {
                set_block(pos, static_cast<BlockState>(state + pp::kAgeStride), kUpdateClients);
            }
            break;
        case block_kind::kLeaves:
            // LeavesBlock.randomTick: seven from a log and not placed by hand, they drop what they drop and are
            // gone (removeBlock: the water stays where they held some).
            if (leaf_persistent(state, info) || leaf_distance(state, info) != kDecayDistance) break;
            drop_resources(state, pos);
            remove_block(pos);
            break;
        default: break;
    }
}

// BoneMealItem.growCrop for the three: false where the block is no target now (isValidBonemealTarget). A
// target takes the bone meal whether it helped or not (isBonemealSuccess).
bool Game::meal_tree(BlockState state, const BlockInfo& info, BlockPos pos) {
    switch (info.kind) {
        case block_kind::kSapling: {
            // SaplingBlock.isValidBonemealTarget: TreeGrower.canGrow - a grower of big trees only needs its
            // square - and room for its shortest tree under the build height.
            const ft::Grower* g = grower_of(info);
            if (!g) return false;
            const bool flowers = flowers_near(pos) && g->flower_count != 0;
            BlockPos corner;
            if ((flowers ? g->flower_count : g->tree_count) == 0 && g->mega_count != 0 && !sapling_square(state, pos, corner))
                return false;
            const i32 top = pos.y + std::max(g->min_height, 0);
            if (top < world_.min_y() || top > world_.max_y()) return false;
            if (static_cast<double>(random_float()) < 0.45) advance_tree(state, pos);
            return true;
        }
        case block_kind::kPropagule: {
            const bool hangs = propagule_hangs(state, info);
            if (hangs && propagule_age(state, info) >= kPropaguleGrown) return false;
            if (hangs)  // an age older, always
                set_block(pos, static_cast<BlockState>(state + pp::kAgeStride), kUpdateClients);
            else if (static_cast<double>(random_float()) < 0.45)  // SaplingBlock.isBonemealSuccess
                advance_tree(state, pos);
            return true;
        }
        case block_kind::kLeaves: {
            // MangroveLeavesBlock (BlockInfo::alt[0] says so): over air, a new propagule hangs under them.
            const BlockPos below{pos.x, pos.y - 1, pos.z};
            if (!info.alt[0] || !world::is_air(state_for_client(below))) return false;
            // MangrovePropaguleBlock.createNewHangingPropagule: hanging, of no age, dry.
            set_block(below, static_cast<BlockState>(info.alt[1]), kUpdateClients);
            return true;
        }
        default: return false;
    }
}

}  // namespace server
