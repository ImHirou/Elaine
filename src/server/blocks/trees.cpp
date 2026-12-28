// SPDX-License-Identifier: GPL-3.0-or-later
// Trees in a world that is lived in: saplings and the mangrove's propagule, which grow into one; leaves,
// which know how far their log is and go when it is gone; and a feature of world generation placed where
// somebody stands (Feature.place on a ServerLevel).
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   SaplingBlock (randomTick, advanceTree, the three of BonemealableBlock)
//   TreeGrower (growTree, canGrow, getMinimumHeight, hasFlowers, findTwoByTwoSaplingPos)
//   MangrovePropaguleBlock (updateShape, randomTick, getStateForPlacement, bone meal)
//   LeavesBlock (updateShape, tick, randomTick, updateDistance, getStateForPlacement), MangroveLeavesBlock
//   TreeFeature.place as far as it differs in a level from a chunk in the making: what is told to whom
// Their place in the hooks is server/blocks/block_updates.cpp.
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
//   * the sound of leaves (animateTick is the client's).
#include "server/game.hpp"
#include "server/live_features.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/place.hpp"
#include "worldgen/shape.hpp"

#include <optional>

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
    LiveFeatures() {}  // (or making one would fill it all with noughts first, and most of it is room for taller worlds)
    worldgen::RegionWork region;
    worldgen::FeatureWork work;
    std::unique_ptr<world::GenChunk> chunks[9];  // (of the dimension's height: made at the first)
    // RandomState's seeds, of a dimension whose chunks no generator of noise makes (a flat one): a Region is
    // one of a world - its height, its sea. Nothing a tree does asks it for more.
    std::unique_ptr<worldgen::NoiseWorld> own_world;
    worldgen::Ground ground{};  // ...and what such a dimension stands on (Game::place_world): its layers, and
    std::vector<u16> layers;    // from where to where a height is drawn in one
    worldgen::settings::Preset counted{};
    std::vector<i32> trace;             // x, y, z, state of every block the features set, in that order...
    std::vector<u32> flags;             // ...and how each was set (Region::set_trace_flags)
    std::vector<std::vector<u8>> mobs;  // whom a piece made, for the game to finalize (Region::set_live_mobs)
    u64 folded = 0;
    // Whether what is placed may be anything (`/place`: Game::live_run_whole), and what a structure's pieces have learnt in the
    // chunks they were placed in before (world::GenNote), by chunk: they are lent to the next that hold it.
    bool whole = false;
    LiveNotes* notes = nullptr;
    worldgen::FeatureRandom source{worldgen::XoroshiroRandom{u64{0}, u64{0}}};
    std::optional<worldgen::Region> at;  // between live_begin and live_end
};
void LiveFeaturesFree::operator()(LiveFeatures* p) const { delete p; }

namespace {

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }

const ft::Grower* grower_of(const BlockInfo& info) {
    for (const ft::GrowerBlock& b : ft::kGrowerBlocks)
        if (b.first_state == info.first_state) return &ft::kGrowers[b.grower];
    return nullptr;
}

// TreeGrower.getMinimumHeight, 0 where there is none: "treeFeature.trunkPlacer().getBaseHeight()" of its shortest tree - as long
// as that is a tree, of which a data pack may have made something else.
i32 minimum_height(const ft::Grower& g) {
    if (g.shortest >= std::size(ft::kFeatures)) return 0;
    const ft::Feature& f = ft::kFeatures[g.shortest];
    return f.type == ft::FeatureType::kTree ? ft::kTrunks[ft::kTrees[f.a].trunk].base_height : 0;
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

// The chunks around `around` are lent to a Region, for features to be placed in and for whoever places them to
// read what they made (live_block): nothing of it is in the world until live_end. False - and nothing begun -
// where the chunks around are not all there, which vanilla would wait for, and which are waited for if `brings`. `whole`: with
// all that a tree of the jar's does not ask for: the other three heightmaps, how light it is, who stands where.
bool Game::live_begin(BlockPos around, bool whole, bool brings) {
    const proto::gen::worldgen::Preset& preset = worldgen::settings::kPresets[dim_.preset];
    const u32 sections = static_cast<u32>(preset.level_height) / 16;
    if (world_.min_y() != preset.level_min_y || world_.sections() != sections) return false;
    const i32 cx = around.x >> 4, cz = around.z >> 4;
    const world::Chunk* live[9];
    if (UNLIKELY(brings)) {
        for (i32 i = 0; i < 9; ++i) world_.ticking(cx - 1 + i % 3, cz - 1 + i / 3);
        read_brought();
    }
    for (i32 i = 0; i < 9; ++i)
        if (!(live[i] = world_.find(cx - 1 + i % 3, cz - 1 + i / 3))) return false;
    if (!live_features_) live_features_.reset(new LiveFeatures());
    LiveFeatures& lf = *live_features_;
    DCHECK(!lf.at);
    if (!noise_generator_ && !lf.own_world) lf.own_world = std::make_unique<worldgen::NoiseWorld>(info_.seed, dim_.preset);
    world::GenChunk* chunks[9];
    for (u32 i = 0; i < 9; ++i) {
        if (UNLIKELY(!lf.chunks[i])) lf.chunks[i].reset(world::GenChunk::make(sections));
        world::GenChunk& g = *lf.chunks[i];
        const world::Chunk& c = *live[i];
        g.x = c.x, g.z = c.z;
        g.sections_count = static_cast<u8>(sections);
        const u16* const biomes = c.biome_row();
        for (u32 si = 0; si < sections; ++si) {
            g.sections[si] = c.sections[si];
            // The biome of every cell, as the chunk has it (a flower of bone meal is its biome's).
            const world::BiomeSection* cells = c.biomes && c.biomes[si].count ? &c.biomes[si] : nullptr;
            for (u32 cell = 0; cell < 64; ++cell)
                g.cells[si * 64 + cell] = cells ? cells->palette[cells->index[cell]] : biomes[si];
        }
        // The heightmaps a live chunk keeps (the floor of the sea is not one of them: nothing but `whole` asks).
        for (u32 column = 0; column < 256; ++column) {
            g.height[world::heightmap::kWorldSurface][column] = static_cast<i16>(c.world_surface_at(column));
            g.height[world::heightmap::kMotionBlocking][column] = static_cast<i16>(c.motion_blocking_at(column));
            g.height[world::heightmap::kMotionBlockingNoLeaves][column] =
                static_cast<i16>(c.motion_blocking_no_leaves_at(column));
        }
        // (The two a chunk is made by a live one has no more: "Heightmap.primeHeightmaps" makes them of the blocks as they are.
        // Vanilla makes them once and lets them be, whatever is built there until the chunk is read again.)
        if (UNLIKELY(whole)) {
            worldgen::prime_heightmaps(g, 1u << world::heightmap::kOceanFloor | 1u << world::heightmap::kOceanFloorWg |
                                              1u << world::heightmap::kWorldSurfaceWg);
            if (lf.notes)
                if (const auto at = lf.notes->of.find(LiveNotes::key(c.x, c.z)); at != lf.notes->of.end()) g.notes = at->second;
        }
        chunks[i] = &g;
    }
    lf.whole = whole;
    lf.trace.clear();
    lf.flags.clear();
    lf.mobs.clear();
    lf.work.edges.clear();
    lf.folded = 0;
    lf.at.emplace(lf.region, noise_generator_ ? noise_generator_->world() : *lf.own_world, chunks, cx - 1, cz - 1, 3, 3);
    lf.at->begin(cx, cz);
    lf.at->set_log(&lf.folded);
    lf.at->set_trace(&lf.trace);
    lf.at->set_trace_flags(&lf.flags);
    lf.at->set_sea_level(sea_level_);
    if (of_no_noise()) lf.at->set_anchors(plain_min_y(), plain_depth(), sea_level_);
    if (UNLIKELY(whole)) {
        lf.at->set_live_mobs(&lf.mobs);
        // LevelReader.getRawBrightness(pos, 0); getBrightness(LightLayer.BLOCK, pos)
        lf.at->set_light(
            [](const void* game, i32 x, i32 y, i32 z, bool block) {
                const Game& g = *static_cast<const Game*>(game);
                return static_cast<i32>(block ? u32{g.world_.light().light(world::LightEngine::kBlock, x, y, z)}
                                              : g.raw_brightness({x, y, z}, 0));
            },
            this);
        // EntityGetter.isUnobstructed(null, Shapes.block().move(pos))
        lf.at->set_free([](const void* game, i32 x, i32 y, i32 z) {
            const world::Box cell{{static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)},
                                  {x + 1.0, y + 1.0, z + 1.0}};
            constexpr double kWhereItIs[3] = {0.0, 0.0, 0.0};
            return !static_cast<const Game*>(game)->anybody_in({&cell, 1}, kWhereItIs, nullptr);
        });
    }
    lf.work.edge_is_callers = true;
    // (Everybody waits for it, and each block of it is set once more in the level.)
    lf.at->allow(worldgen::Region::kLiveWork), lf.at->set_costs(worldgen::Region::kLiveSet);
    // (The level's own source in vanilla: which tree it is, is nobody's to foretell.)
    lf.source.inner = worldgen::XoroshiroRandom{random(), random()};
    return true;
}

// Feature.place(level, generator, random, origin) of a row of the features' table - or PlacedFeature.place of a
// row of the placed features' - in what live_begin began.
bool Game::live_place(u32 feature, BlockPos origin, bool is_placed) {
    LiveFeatures& lf = *live_features_;
    worldgen::Decorator decorator(*lf.at, lf.work);
    const worldgen::Pos at{origin.x, origin.y, origin.z};
    if (is_placed) return decorator.place(feature, lf.source, at, nullptr);
    return decorator.place_feature(feature, lf.source, at);
}

// What a block is there, with what was placed since live_begin.
BlockState Game::live_block(BlockPos pos) { return live_features_->at->block(pos.x, pos.y, pos.z); }
void Game::live_set(BlockPos pos, BlockState state, u32 flags) {
    live_features_->at->set_block(pos.x, pos.y, pos.z, state, flags);
}
u32 Game::live_biome(BlockPos pos) { return live_features_->at->biome(pos.x, pos.y, pos.z); }
u32 Game::live_int(u32 bound) { return static_cast<u32>(live_features_->source.next_int(static_cast<i32>(bound))); }
float Game::live_float() { return live_features_->source.next_float(); }

// Every block that was set since live_begin is set in the world, in that order and with the flags it was set
// with there (a tree's 19: the neighbours hear of it, their shapes are left alone); one that was broken
// (Level.destroyBlock) breaks, seen and heard, and drops what it drops.
void Game::live_end() {
    LiveFeatures& lf = *live_features_;
    worldgen::Region& region = *lf.at;
    // The sections are the world's again before the world changes.
    region.discard();
    for (const std::unique_ptr<world::GenChunk>& g : lf.chunks)
        for (u32 si = 0; si < g->sections_count; ++si) g->sections[si] = world::Section{};
    static constexpr u32 kKnown = kUpdateNeighbors | kUpdateClients | kUpdateUnseen | kUpdateKnownShape | kUpdateSuppressDrops |
                                  kUpdateMoveByPiston | kUpdateSkipContainer | kUpdateSkipOnPlace;
    for (usize i = 0; i * 4 + 4 <= lf.trace.size(); ++i) {
        const BlockPos pos{lf.trace[i * 4], lf.trace[i * 4 + 1], lf.trace[i * 4 + 2]};
        const BlockState state = static_cast<BlockState>(lf.trace[i * 4 + 3]);
        if (lf.flags[i] & worldgen::Region::kDestroyed) {
            break_block(pos, true);
            continue;
        }
        if (UNLIKELY(lf.flags[i] & worldgen::Region::kTold)) {
            update_neighbors_at(pos, world::block_of(state));
            continue;
        }
        // (BulkSectionAccess: an ore goes into the section itself, and nobody hears of it - no neighbour, and no client either,
        // which sees it when it is sent the chunk again.)
        if (UNLIKELY(lf.flags[i] & worldgen::Region::kBare)) {
            set_block(pos, state,
                      kUpdateUnseen | kUpdateKnownShape | kUpdateSuppressDrops | kUpdateSkipContainer | kUpdateSkipOnPlace);
            continue;
        }
        if (!set_block(pos, state, lf.flags[i] & kKnown)) continue;
        // A block entity the feature filled in (a nest's bees, where a gateway leads): nothing here knows what it holds - it
        // is kept as the tag a chunk in the making would save, like the nest of a tree that came with the world.
        const u32 type = world::block_info_of(state).block_entity;
        const std::span<const u8> tag = region.block_entity_tag(pos.x, pos.y, pos.z);
        if (!tag.empty() && (world::flags_of(state) & st::kBlockEntity) && type < gen::block_entity_type::kCount &&
            world_.block(pos.x, pos.y, pos.z) == state) {
            // A nest of the game's own (server/blocks/hives.cpp): the bees the feature put in it go into the one set_block made.
            nbt::Doc doc;
            const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
            if (ref && !(ref->data & kOpaqueBlockEntity) && world::block_info_of(state).kind == block_kind::kBeehive &&
                doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone) {
                if (Hive* h = hive_of(ref->data)) read_hive_tag(doc.root(), *h);
            } else if (ref && !(ref->data & kOpaqueBlockEntity) && world::block_info_of(state).kind == block_kind::kEndGateway &&
                       doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone) {
                // ...and a gateway's exit (TheEndGatewayBlockEntity.setExitPosition, which is a setChanged).
                if (Gateway* g = gateway_of(ref->data)) read_gateway_tag(doc.root(), *g), gateway_changed(pos, true);
            } else if (UNLIKELY(lf.whole) && ref && !(ref->data & kOpaqueBlockEntity)) {
                // ...and whatever else has something in it: a chest and its loot, a spawner, a sign.
                bool changed = false;
                std::string why;
                if (doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
                    load_block_entity(pos, doc.root(), true, changed, why);
                if (changed) world_.block_changed(pos.x, pos.y, pos.z);
            } else if (!ref) {
                world_.add_block_entity(pos.x, pos.y, pos.z, type, keep_opaque(tag));
            }
        }
    }
    lf.at.reset();
    if (UNLIKELY(lf.whole)) live_rest();
    for (const std::unique_ptr<world::GenChunk>& lent : lf.chunks) {
        world::GenChunk& g = *lent;
        g.marks.clear(), g.block_ticks.clear(), g.fluid_ticks.clear(), g.block_entities.clear();
        g.tags.clear(), g.notes.clear(), g.entities.clear();
        g.entity_count = 0;
    }
    // TreeFeature.place: StructureTemplate.updateShapeAtEdge(level, 3, shape, ...) - every face between a block
    // of the tree and one that is not: the one inside is asked its shape, then the one outside, and what
    // either becomes is set without telling its neighbours ("updateFlags & -2").
    for (worldgen::FeatureWork::Edge& edge : lf.work.edges) {
        const i32* b = edge.box;
        const worldgen::ShapeBox box{b[0], b[1], b[2], b[3], b[4], b[5]};
        worldgen::for_all_faces(worldgen::ShapeBits{edge.shape, box}, [&](i32 x, i32 y, i32 z, u32 dir) {
            const BlockPos pos{x, y, z}, beside_pos = step(pos, dir);
            const BlockState state = world_.block(x, y, z), beside = world_.block(beside_pos.x, beside_pos.y, beside_pos.z);
            const BlockState made = update_shape(state, pos, dir, beside_pos, beside);
            if (made != state) set_block(pos, made, kUpdateClients);
            const BlockState made_beside = update_shape(beside, beside_pos, world::opposite(dir), pos, made);
            if (made_beside != beside) set_block(beside_pos, made_beside, kUpdateClients);
        });
    }
    lf.whole = false;
}

// What `whole` placed beside its blocks: the ticks it asked for - at once, unless the block that was set asked for its own ("one
// per position and type") -, who came with it, and what its pieces will want to know in the next chunk.
void Game::live_rest() {
    LiveFeatures& lf = *live_features_;
    for (const std::unique_ptr<world::GenChunk>& lent : lf.chunks) {
        world::GenChunk& g = *lent;
        const auto place = [&](const world::SavedTick& t) {
            return BlockPos{g.x * 16 + t.x, world_.min_y() + static_cast<i32>(t.y), g.z * 16 + t.z};
        };
        for (const world::SavedTick& t : g.block_ticks) {
            const BlockPos at = place(t);
            world_.schedule_tick(at.x, at.y, at.z, t.type, t.delay, t.priority);
        }
        for (const world::SavedTick& t : g.fluid_ticks) {
            const BlockPos at = place(t);
            world_.schedule_fluid_tick(at.x, at.y, at.z, t.type, t.delay);
        }
        if (lf.notes) lf.notes->of[LiveNotes::key(g.x, g.z)] = g.notes;
        // ("addFreshEntityWithPassengers": as one of a structure that generated is made - server/mobs/structure_mobs.cpp.)
        nbt::Doc doc;
        for (usize at = 0; at + 4 <= g.entities.size();) {
            const u32 len = load_le<u32>(g.entities.data() + at);
            if (doc.parse({g.entities.data() + at + 4, len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
                make_generated_entity(doc.root());
            at += 4 + usize{len};
        }
    }
    // "mob.finalizeSpawn(level, level.getCurrentDifficultyAt(pos), EntitySpawnReason.STRUCTURE, null)", of a level somebody lives
    // in. (A hut's cat is any cat, and not the black one: the level looks for the hut in its chunks, and the start of one that
    // was placed is in none.)
    nbt::Doc doc;
    for (const std::vector<u8>& tag : lf.mobs)
        if (u32 slot = kNone; doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
                              make_generated_entity(doc.root(), &slot) && slot != kNone)
            finalize_spawn(slot, nullptr, SpawnReason::kStructure);
}

// The generator's world - or, where no noise makes this dimension, one of its seed for what a Region asks of one, and what is
// there instead of terrain: the layers of a flat world, or nothing.
worldgen::PlaceWorld Game::place_world() {
    if (noise_generator_) return {noise_generator_->world(), noise_generator_->ground(), own_biome()};
    if (!live_features_) live_features_.reset(new LiveFeatures());
    LiveFeatures& lf = *live_features_;
    if (!lf.own_world) lf.own_world = std::make_unique<worldgen::NoiseWorld>(info_.seed, dim_.preset);
    if (generator_.is_flat() && !lf.ground.counted) {
        // (FlatLevelGeneratorSettings.adjustGenerationSettings: a layer that stops nobody is none, but what a feature lays.)
        namespace wg = worldgen::settings;
        for (const BlockState s : flat_generator_.column())
            lf.layers.push_back(wg::kHeightmaps[s] & wg::kMotionBlocking ? s : u16{world::kAir});
        lf.counted = wg::kPresets[dim_.preset];
        lf.counted.min_y = plain_min_y(), lf.counted.gen_depth = plain_depth(), lf.counted.sea_level = sea_level_;
        lf.ground.layers = lf.layers, lf.ground.counted = &lf.counted;
    }
    lf.ground.sea = sea_level_, lf.ground.none = world_.min_y();
    return {*lf.own_world, &lf.ground, own_biome()};
}

// Anything of world generation, about a place, in the live world: `/place`. The chunks about it are brought in where they are
// not there. `notes`: what is kept from one chunk of a structure to the next.
bool Game::live_run_whole(BlockPos around, LiveNotes* notes, const LiveMaker& make) {
    if (!live_features_) live_features_.reset(new LiveFeatures());
    LiveFeatures& lf = *live_features_;
    lf.notes = notes;
    if (!live_begin(around, true, true)) {
        lf.notes = nullptr;
        return false;
    }
    // (A structure is as large as it is: whoever may say `/place` has said it. A feature has a tree's work: commands/place.cpp.)
    lf.at->allow(worldgen::Region::kChunkWork), lf.at->set_costs(worldgen::Region::kSet);
    LiveWork with{*lf.at, lf.work, lf.source};
    const bool made = make(with);
    live_end();
    lf.notes = nullptr;
    return made;
}

// One feature, at once: Feature.place in the live world. False: it placed nothing.
bool Game::grow_feature(u32 feature, BlockPos origin) {
    if (!live_begin(origin, features_of_packs())) return false;
    const bool placed = live_place(feature, origin, false);
    live_end();
    return placed;
}
// What a sapling, a mushroom or bone meal places is one of a dozen features of the jar's, of which is known what they ask for.
// With a data pack's features it may be anything.
// Registries.FEATURE.get: a data pack may have taken one of the jar's away (`filter` in its pack.mcmeta), and who asks for it by
// its name - a sapling, a mushroom - finds none, and stays what it is.
bool Game::feature_is_there(u32 row) { return ft::kFeatures[row].type != ft::FeatureType::kUnported; }
bool Game::features_of_packs() { return std::size(ft::kFeatures) != std::size(ft::jar::kFeatures); }

bool Game::live_run(BlockPos around, const LivePlacer& place) {
    if (!live_begin(around)) return false;
    LiveFeatures& lf = *live_features_;
    worldgen::Decorator decorator(*lf.at, lf.work);
    place(decorator);
    live_end();
    return true;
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
bool Game::grow_tree(u32 grower, BlockState state, BlockPos pos) {
    const ft::Grower* g = &ft::kGrowers[grower];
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
    if (mega >= 0 && feature_is_there(static_cast<u32>(mega)) && sapling_square(state, pos, corner)) {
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
    if (tree < 0 || !feature_is_there(static_cast<u32>(tree))) return false;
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
    else if (const ft::Grower* g = grower_of(info))
        grow_tree(static_cast<u32>(g - ft::kGrowers), state, pos);
}

// AzaleaBlock, of BonemealableBlock: with room for its tree and no fluid over it, it takes the bone meal, and
// nearly every other time is the tree (TreeGrower.AZALEA).
bool Game::meal_azalea(BlockState state, BlockPos pos) {
    const i32 top = pos.y + minimum_height(ft::kGrowers[ft::kAzaleaGrower]) + 2;
    if (top < world_.min_y() || top > world_.max_y() || world::fluid_of(state_for_client({pos.x, pos.y + 1, pos.z})))
        return false;
    if (static_cast<double>(random_float()) < 0.45) grow_tree(ft::kAzaleaGrower, state, pos);
    return true;
}

// The feature a block names (MushroomBlock.feature, NetherFungusBlock.feature, BonemealableFeaturePlacerBlock.feature):
// its row of the features' table, or -1: of none, or of one that a data pack has taken away.
i32 Game::feature_of(const BlockInfo& info) {
    for (const ft::BlockFeature& b : ft::kBlockFeatures)
        if (b.first_state == info.first_state) return feature_is_there(b.feature) ? static_cast<i32>(b.feature) : -1;
    return -1;
}

// GrassBlock.performBonemeal: a hundred and twenty-eight tries, each a walk of up to seven steps over the grass
// from the block above - and where it ends in air, short grass (the placed feature grass_bonemeal) or, one time
// in eight, one of the biome's flowers; short grass it comes upon is tall grass one time in ten.
void Game::meal_grass(BlockState state, BlockPos pos) {
    if (!live_begin(pos, features_of_packs())) return;
    const u32 grass_block = world::block_of(state);
    const BlockInfo& short_grass = world::block_info_of(static_cast<BlockState>(gen::block::kShortGrass));
    const BlockInfo& tall_grass = world::block_info_of(static_cast<BlockState>(gen::block::kTallGrass));
    const BlockPos above{pos.x, pos.y + 1, pos.z};
    for (u32 attempt = 0; attempt < 128; ++attempt) {
        BlockPos test = above;
        bool stopped = false;
        for (u32 i = 0; i < attempt / 16 && !stopped; ++i) {
            const i32 dx = static_cast<i32>(live_int(3)) - 1;  // nextIntBetweenInclusive(-1, 1)
            const i32 up = static_cast<i32>(live_int(3)) - 1;
            const i32 dy = up * static_cast<i32>(live_int(3)) / 2;
            const i32 dz = static_cast<i32>(live_int(3)) - 1;
            test = {test.x + dx, test.y + dy, test.z + dz};
            // stopBonemealSpread: off the grass, or into a block that fills its place
            stopped = world::block_of(live_block({test.x, test.y - 1, test.z})) != grass_block ||
                      worldgen::in_state_set(ft::kSetCollisionFull, live_block(test));
        }
        if (stopped) continue;
        // placeBonemealEffect
        const BlockState there = live_block(test);
        const bool in_height = test.y >= world_.min_y() && test.y <= world_.max_y();
        if (world::block_of(there) == world::block_of(static_cast<BlockState>(short_grass.first_state)) && live_float() < 0.1f) {
            // TallGrassBlock, of BonemealableBlock: where tall grass could stand and the block above is empty.
            const BlockPos over{test.x, test.y + 1, test.z};
            if ((st::kSupport[live_block({test.x, test.y - 1, test.z})] & tall_grass.alt[0]) && world::is_air(live_block(over)) &&
                over.y <= world_.max_y()) {
                live_set(test, static_cast<BlockState>(tall_grass.default_state), kUpdateClients);
                live_set(over, static_cast<BlockState>(tall_grass.default_state - props::double_plant::kHalfStride),
                         kUpdateClients);
            }
        }
        if (!world::is_air(there) || !in_height) continue;
        if (live_float() < 0.125f) {
            const u32 biome = live_biome(test), there_are = worldgen::bone_meal_features(biome);
            if (there_are == 0) continue;
            live_place(worldgen::bone_meal_feature(biome, live_int(there_are)), test, false);  // Util.getRandom
        } else {
            live_place(ft::kGrassBonemeal, test, true);
        }
    }
    live_end();
}

// NyliumBlock.performBonemeal: the nether's vegetation, on it.
void Game::meal_nylium(BlockPos above) { grow_feature(ft::kNyliumBonemeal, above); }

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
        return can_survive(state, pos) ? state : world::kAir;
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
            const i32 top = pos.y + minimum_height(*g);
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
