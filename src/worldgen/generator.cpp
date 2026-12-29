// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/generator.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

#include "base/platform.hpp"
#include "world/chunk_io.hpp"
#include "world/gen_chunk.hpp"
#include "worldgen/beard.hpp"
#include "worldgen/carver.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/material.hpp"
#include "worldgen/mobs.hpp"
#include "worldgen/pieces.hpp"
#include "worldgen/spawn_boxes.hpp"
#include "worldgen/starts.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

namespace worldgen {

namespace st = proto::gen::worldgen::structure;

namespace {

// "biomeDecoration = (!this.voidGen || sourceBiome.is(Biomes.THE_VOID)) && this.decoration", voidGen: "layers.stream().allMatch(s
// -> s.is(Blocks.AIR))" - of none too.
bool grows_in(const world::FlatSettings& flat) {
    const auto air = [](const world::FlatGenerator::Layer& layer) {
        return layer.height == 0 || layer.state == static_cast<u16>(proto::gen::block::kAir);
    };
    return flat.features &&
           (!std::ranges::all_of(flat.layers, air) || flat.biome == static_cast<u16>(proto::reg::worldgen_biome::kTheVoid));
}

}  // namespace

namespace {

// What a thread makes chunks with: the contexts a chunk has in vanilla - one for its biomes, one
// for its terrain, and none (a context without caches) for the biomes the carvers ask for - and
// the terrain while it is made. Kept between chunks: nothing is allocated for the second chunk a
// thread makes.
struct Work {
    u64 world;  // NoiseWorld::number
    Sampler biomes, terrain_sampler, uncached;
    // What starts in a chunk asks the climate through one context (ChunkGenerator.createStructures);
    // the search for a stronghold's place has its own, and may come between two such questions.
    Sampler starts, column;
    RingSearch rings;
    // What the chunks of an area are made from together, and the one that is being made.
    TerrainArea area;
    BiomeColumns columns;
    CarverArea carvers;
    Terrain terrain;
    References references;  // what a chunk's terrain gives way to: the starts it refers to...
    Beard beard;            // ...as a density
    BiomeGrid grid;
    CarvingMask mask;

    explicit Work(const NoiseWorld& w)
        : world(w.number()),
          biomes(w.noises()),
          terrain_sampler(w.noises()),
          uncached(w.noises(), false),
          starts(w.noises()),
          column(w.noises()),
          rings(w.noises()) {}
};

Work& work_for(const NoiseWorld& world) {
    thread_local std::unique_ptr<Work> work;
    if (!work || work->world != world.number()) work = std::make_unique<Work>(world);
    return *work;
}

// The chunks (cx, cz) .. `chunks` a side are made next, from here on.
void begin_area(Work& w, const NoiseWorld& world, i32 cx, i32 cz, i32 chunks) {
    w.biomes.reset();
    w.columns.begin(w.biomes, world.generation(), cx, cz, chunks, world.level_min_y(), world.level_sections());
    w.area.begin(world, w.terrain_sampler, cx, cz, chunks);
    if (world.height() > 0) w.carvers.begin(world, w.uncached, cx, cz, chunks);
}

// A chunk as the `noise_biomes` and `terrain` statuses leave it: its cells and those around it in w.grid, and the terrain.
Terrain& make_terrain(Work& w, const NoiseWorld& world, i32 cx, i32 cz, const Beard* beard) {
    w.columns.grid(w.biomes, cx, cz, w.grid, nullptr);
    Terrain& t = w.terrain;
    t.begin(world, cx, cz);
    if (UNLIKELY(world.height() <= 0)) return t;  // ("if (noiseSettings.height() <= 0) return completedFuture(chunk)")
    NoiseChunk chunk(world, w.terrain_sampler, cx, cz, beard, &w.area);
    w.mask.begin(world);
    w.carvers.mark(cx, cz, w.mask);
    build_terrain(world, chunk, w.grid, &w.mask, t);
    return t;
}

}  // namespace

// ---------------------------------------------------------------------------- a world that no noise makes

NoiseGenerator::NoiseGenerator(i64 seed, base::Bits structures, u32 preset, const world::FlatSettings* layers)
    : world_(seed, preset, true,
             layers ? make_flat_order(layers->biome, layers->lakes, grows_in(*layers)) : std::make_shared<FeatureOrder>()),
      placements_(world_, made_here(std::move(structures)), layers),
      plain_(make_plain(world_, layers)) {}

bool NoiseGenerator::only_layers() const {
    return plain_ && !plain_->every_state && !placements_.any() && world_.generation().features->slots().empty();
}

std::unique_ptr<const NoiseGenerator::Plain> NoiseGenerator::make_plain(const NoiseWorld& world,
                                                                        const world::FlatSettings* layers) {
    namespace wg = proto::gen::worldgen;
    auto out = std::make_unique<Plain>();
    out->every_state = layers == nullptr;
    out->biome = possible_biomes(world.preset()).empty() ? u16{0} : possible_biomes(world.preset())[0];
    out->spawn_height = 64;  // ChunkGenerator.getSpawnHeight
    if (layers) {
        const u32 most = static_cast<u32>(world.level_height());
        for (const world::FlatGenerator::Layer& layer : layers->layers)
            for (u32 i = 0; i < layer.height; ++i) {
                // "if (!Heightmap.Types.MOTION_BLOCKING.isOpaque().test(layer)) { layers.set(i, null); addFeature(..., new
                // FillLayerFeature(i, layer)) }"
                const bool stays = wg::kHeightmaps[layer.state] & wg::kMotionBlocking;
                if (!stays && out->column.size() < most)
                    out->fills.push_back({static_cast<i32>(out->column.size()), layer.state});
                out->column.push_back(stays ? layer.state : u16{world::kAir});
            }
        // ("Math.min(heightAccessor.getHeight(), layers.size())": there may be more of them than the level is high.)
        const usize there = std::min<usize>(out->column.size(), most);
        out->spawn_height = world.level_min_y() + static_cast<i32>(there);
        for (usize y = 0; y < there; ++y) {
            const u32 counts = wg::kHeightmaps[out->column[y]];
            for (u32 type = 0; type < world::heightmap::kCount; ++type)
                if (counts >> type & 1) out->height[type] = static_cast<i16>(y + 1);
        }
    }
    out->ground = {out->column, world.sea_level()};
    return out;
}

// FlatLevelSource.buildTerrain, DebugLevelSource's (which is none), and the biome of every cell.
void NoiseGenerator::plain_base(i32 cx, i32 cz, world::GenChunk& out) const {
    out.x = cx, out.z = cz;
    out.sections_count = static_cast<u8>(world_.level_sections());
    out.version = 0, out.decorated = false;
    world::fill_layers({&out.sections[0], out.sections_count}, out.alloc, plain_->column);
    out.biomes_present.clear(std::size(proto::gen::worldgen::kBiomeTemperature));
    out.one_biome(plain_->biome);
    for (u32 type = 0; type < world::heightmap::kCount; ++type) std::fill_n(out.height[type], 256, plain_->height[type]);
    out.marks.clear(), out.block_ticks.clear(), out.fluid_ticks.clear();
    out.block_entities.clear(), out.tags.clear(), out.notes.clear();
    out.entities.clear(), out.entity_count = 0;
    out.structure_boxes.clear();
}

// "GRID_WIDTH = Mth.ceil(Mth.sqrt((float)ALL_BLOCKS.size())); GRID_HEIGHT = Mth.ceil((float)ALL_BLOCKS.size() /
// (float)GRID_WIDTH)" - and ALL_BLOCKS are the states of each block in the order of the registry, which is the order of their
// numbers.
u16 every_state_at(i32 x, i32 z) {
    constexpr i32 kAll = static_cast<i32>(world::state::kCount);
    static const i32 kWide = static_cast<i32>(std::ceil(std::sqrt(static_cast<float>(kAll))));
    static const i32 kLong = static_cast<i32>(std::ceil(static_cast<float>(kAll) / static_cast<float>(kWide)));
    if (x <= 0 || z <= 0 || x % 2 == 0 || z % 2 == 0) return world::kAir;
    x /= 2, z /= 2;
    if (x >= kWide || z >= kLong) return world::kAir;
    const i32 index = x * kWide + z;
    return index < kAll ? static_cast<u16>(index) : u16{world::kAir};
}

u32 every_entity_at(i32 x, i32 z) {
    constexpr i32 kAll = static_cast<i32>(proto::gen::entity_type::kCount);
    static const i32 kWide = static_cast<i32>(std::ceil(std::sqrt(static_cast<float>(kAll))));
    static const i32 kLong = static_cast<i32>(std::ceil(static_cast<float>(kAll) / static_cast<float>(kWide)));
    if (x >= 0 || z >= 0 || x % 8 != 0 || z % 8 != 0) return world::kNoId;
    const i32 column = (-x - 1) / 8, row = (-z - 1) / 8;
    if (column >= kWide || row >= kLong || column * kWide + row >= kAll) return world::kNoId;
    return static_cast<u32>(column * kWide + row);
}

namespace {

// DebugLevelSource.applyBiomeDecoration, of the chunk the region has begun.
void place_every_state(Region& region) {
    constexpr i32 kBarrierHeight = 60, kHeight = 70;
    for (i32 x = region.center_x() * 16, dx = 0; dx < 16; ++dx, ++x)
        for (i32 z = region.center_z() * 16, dz = 0; dz < 16; ++dz, ++z) {
            region.set_block(x, kBarrierHeight, z, static_cast<u16>(proto::gen::block::kBarrier), 2);
            region.set_block(x, kHeight, z, every_state_at(x, z), 2);
        }
    // spawnOriginalMobs: one of every type of entity, from (-8, -8) on every eight blocks to the north and then to the west, and
    // its young over it. They are named after what they are, do nothing, and nothing harms them.
    namespace entity_type = proto::gen::entity_type;
    const auto put = [&](u32 type, i32 x, i32 y, i32 z, bool young) {
        const std::string_view id = world::entity_type_name(type);
        std::string named = "entity." + std::string(id);  // EntityType.getDescription
        std::ranges::replace(named, ':', '.');
        base::ByteBuf tag;
        nbt::Writer w(tag);
        w.root(nbt::kCompound);
        w.put_string("id", id);
        w.begin_list("Pos", nbt::kDouble, 3);
        w.put_double(x), w.put_double(y), w.put_double(z);
        w.begin_list("Rotation", nbt::kFloat, 2);
        w.put_float(0.0f), w.put_float(0.0f);
        w.put_byte("Invulnerable", 1);
        w.begin_compound("CustomName");
        w.put_string("translate", named);
        w.end_compound();
        if (entity_type::kInfo[type].mob) w.put_byte("NoAI", 1);
        if (young) w.put_int("Age", type == entity_type::kSniffer ? -48000 : -24000), w.put_byte("AgeLocked", 1);
        w.end_compound();
        region.add_entity(x, z, {tag.data, tag.len});
    };
    for (i32 x = region.center_x() * 16, dx = 0; dx < 16; ++dx, ++x)
        for (i32 z = region.center_z() * 16, dz = 0; dz < 16; ++dz, ++z) {
            const u32 type = every_entity_at(x, z);
            // (No tag makes a player, and a bobber is never saved: EntityType.create, Entity.save.)
            if (type == world::kNoId || !world::summonable(type)) continue;
            put(type, x, kHeight, z, false);
            if (entity_type::kInfo[type].ageable) put(type, x, kHeight + 6, z, true);  // MOB_BABY_HEIGHT
        }
    region.center().decorated = true;
}

}  // namespace

bool NoiseGenerator::spawn_origin(i32& x, i32& z) {
    if (world_.preset_id() != settings::preset::kOverworld) return false;
    if (plain_) return x = z = 0, true;  // ChunkGenerator.getOrigin
    Work& w = work_for(world_);
    worldgen::spawn_origin(w.biomes, world_.preset(), x, z);
    return true;
}

namespace {

// ChunkGenerator.createStructures: what starts in the chunk, added to `made`. `ground`: of a world that no noise makes.
void chunk_starts(Work& w, const NoiseWorld& world, const Ground* ground, const StructurePlacements& placements, i32 cx, i32 cz,
                  StartsBuilder& made) {
    // One climate sampler for everything the chunk tries.
    w.starts.reset();
    StartClimate climate{w.starts, world.generation()};
    StartContext chunk{world, placements, climate, w.column, cx, cz, made, false, false, ground};
    create_structures(
        placements, world.seed(), cx, cz, w.rings,
        [](void* ctx, u32 structure) { return make_start(*static_cast<StartContext*>(ctx), structure); },
        [](void* ctx, u32 structure) {  // (what the chunk's own sets have started is behind what every other chunk's have)
            const StartContext& in = *static_cast<StartContext*>(ctx);
            const std::vector<Start>& all = in.out.starts();
            for (usize i = all.size(); i-- > 0 && all[i].cx == in.cx && all[i].cz == in.cz;)
                if (all[i].structure == structure) return true;
            return false;
        },
        &chunk);
}

}  // namespace

world::GenStarts* NoiseGenerator::make_starts(i32 sx, i32 sz) {
    Work& w = work_for(world_);
    StartsBuilder made;
    for (i32 x = 0; x < 1 << world::kStartsShift; ++x)
        for (i32 z = 0; z < 1 << world::kStartsShift; ++z)
            chunk_starts(w, world_, ground(), placements_, (sx << world::kStartsShift) + x, (sz << world::kStartsShift) + z,
                         made);
    auto* square = new world::GenStarts{sx, sz, {}};
    if (!made.empty()) square->bytes = made.finish();
    return square;
}

void NoiseGenerator::locate(Search& search) {
    Work& w = work_for(world_);
    StartsBuilder made;
    struct Found {
        bool any = false;
        i32 at[3] = {0, 0, 0};
        u16 structure = 0;
        Search::Claim start{};
    };
    // StructureStart.canBeReferenced, the other way round: a map was made to this start already.
    const auto known = [&](const Search::Claim& claim) {
        return std::find(search.known.begin(), search.known.end(), claim) != search.known.end();
    };
    // ChunkGenerator.getStructureGeneratingAt: the start of one of `structures` in a chunk the set's
    // placement picked (at most one structure of a set starts in a chunk), named by the block the
    // placement gives for the chunk (StructurePlacement.getLocatePos).
    const auto start_at = [&](u32 set, const base::Bits& structures, ChunkAt chunk) {
        Found found;
        if (!placements_.is_structure_chunk(set, chunk.x, chunk.z, w.rings)) return found;
        // StructureCheck.canCreateStructure: whether one of them has a place to start at there at all -
        // which most chunks answer with a look at the climate, where the chunk's starts are a village built.
        bool could = false;
        structures.each([&](u32 structure) {
            if (could) return;
            made.clear();
            w.starts.reset();
            StartClimate climate{w.starts, world_.generation()};
            StartContext asked{world_, placements_, climate, w.column, chunk.x, chunk.z, made, true, false, ground()};
            could = make_start(asked, structure);
        });
        if (!could) return found;
        made.clear();
        chunk_starts(w, world_, ground(), placements_, chunk.x, chunk.z, made);
        for (const Start& s : made.starts()) {
            if (!structures.has(s.structure)) continue;
            // "if (createReference && !tryAddReference(structureManager, start)) continue"
            if (search.skip_known && known({s.structure, chunk.x, chunk.z})) continue;
            const i32* offset = st::kSets[set].locate;
            found.any = true;
            found.at[0] = chunk.x * 16 + offset[0], found.at[1] = offset[1], found.at[2] = chunk.z * 16 + offset[2];
            found.structure = s.structure;
            found.start = {s.structure, chunk.x, chunk.z};
            break;
        }
        return found;
    };
    // BlockPos.distSqr from where the search began.
    const auto distance_to = [&](i32 x, i32 y, i32 z) {
        const double dx = static_cast<double>(x) - search.x, dy = static_cast<double>(y) - search.y,
                     dz = static_cast<double>(z) - search.z;
        return dx * dx + dy * dy + dz * dz;
    };
    // "if (newDistanceSqr < distanceSqr) nearest = ..."
    const auto take_if_nearer = [&](const Found& found) {
        const double distance = distance_to(found.at[0], found.at[1], found.at[2]);
        if (distance >= search.distance) return;
        search.distance = distance;
        search.found = true;
        search.at[0] = found.at[0], search.at[1] = found.at[1], search.at[2] = found.at[2];
        search.structure = found.structure;
        search.start = found.start;
    };
    // The search is over: of a map's, what the map shows of the place is still to make.
    const auto finish = [&] {
        if (search.found && search.zoom >= 0 && search.watery.empty()) {
            search.radius = -2;
            return;
        }
        search.done = true;
    };
    if (search.radius == -2) {
        // MapItem.renderBiomePreviewMap's first loop: the biome at the sea's level of each point of the
        // map, as it is of a chunk that is not there (LevelReader.getUncachedBiome: BiomeManager's cell), which is
        // every chunk of a place nobody has been to. Of one that is there Game::found_map asks the chunk.
        const i32 scale = 1 << search.zoom;
        const i32 start_x = map_center(search.at[0], search.zoom) / scale - 64,
                  start_z = map_center(search.at[2], search.zoom) / scale - 64;
        const i64 zoom_seed = obfuscate_seed(world_.seed());
        w.starts.reset();
        StartClimate climate{w.starts, world_.generation()};
        search.watery.resize(128 * 128);
        for (i32 row = 0; row < 128; ++row)
            for (i32 column = 0; column < 128; ++column) {
                const QuartCell cell =
                    zoom_cell(zoom_seed, (start_x + column) * scale, world_.sea_level(), (start_z + row) * scale);
                const u16 biome = climate.biome(cell.x, cell.y, cell.z);
                search.watery[static_cast<usize>(row * 128 + column)] =
                    proto::gen::tag::has(proto::gen::tag::biome::kWaterOnMapOutlines, biome);
            }
        search.done = true;
        return;
    }

    if (search.radius < 0) {
        // ExplorationMapFunction.claimStructureAt: StructureManager.getStructureAt of the block the search
        // begins at - a start of the wanted whose box holds it, among those the block's chunk refers to
        // (starts no further than eight chunks). It is a map's from now on, though no map leads to it.
        if (search.skip_known) {
            base::Bits wanted;
            for (const u16 structure : search.wanted) wanted.set(structure);
            const i32 cx = search.x >> 4, cz = search.z >> 4;
            for (i32 z = cz - 8; z <= cz + 8 && !search.inside; ++z)
                for (i32 x = cx - 8; x <= cx + 8 && !search.inside; ++x) {
                    bool starts = false;
                    for (u32 set = 0; set < std::size(st::kSets) && !starts; ++set) {
                        const st::Set& s = st::kSets[set];
                        bool has = false;
                        for (u32 e = s.first; e < static_cast<u32>(s.first + s.entries); ++e)
                            has |= wanted.has(st::kEntries[e].structure);
                        starts = has && placements_.possible(set) && placements_.is_structure_chunk(set, x, z, w.rings);
                    }
                    if (!starts) continue;
                    made.clear();
                    chunk_starts(w, world_, ground(), placements_, x, z, made);
                    for (const Start& s : made.starts()) {
                        if (!wanted.has(s.structure) || !s.box.contains(search.x, search.y, search.z)) continue;
                        search.inside = true;
                        search.here = {s.structure, x, z};
                        if (!known(search.here))
                            search.known.push_back(search.here);  // "if (start.canBeReferenced()) addReference"
                        break;
                    }
                }
        }
        // The placements of the wanted structures (ChunkGeneratorStructureState.getPlacementsForStructure:
        // of a structure with no biome of this world, none), each with the structures asked of it.
        // (A set whose one place is where a player begins is not looked at, as in vanilla: findNearestMapStructure knows two
        // kinds.)
        std::vector<std::pair<u32, base::Bits>> rings;
        for (const u16 structure : search.wanted) {
            if (!placements_.biomes(structure).meets(world_.preset().biomes)) continue;
            for (const u32 set : st::kSetOrder) {
                const st::Set& s = st::kSets[set];
                bool has = false;
                for (u32 e = s.first; e < static_cast<u32>(s.first + s.entries); ++e)
                    has |= st::kEntries[e].structure == structure;
                if (!has || !placements_.possible(set) || s.placed == st::Placed::kOrigin) continue;
                if (s.placed == st::Placed::kRings) {
                    auto of = std::find_if(rings.begin(), rings.end(), [&](const auto& ring) { return ring.first == set; });
                    if (of == rings.end()) of = rings.insert(of, {set, {}});
                    of->second.set(structure);
                    continue;
                }
                auto scan = search.spread.begin();
                while (scan != search.spread.end() && scan->set != set) ++scan;
                if (scan == search.spread.end()) scan = search.spread.insert(scan, {static_cast<u16>(set), {}});
                scan->structures.set(structure);
            }
        }
        for (const auto& [set, structures] : rings) {
            // getNearestGeneratedStructure over the rings: of the 128 places in their order, each that
            // is nearer - by the middle of its chunk, at y 32 - than the last that had a start is
            // asked for its start, and the last that had one is the answer.
            const auto of = std::ranges::find(placements_.ring_sets(), set, &StructurePlacements::RingSet::set);
            Found nearest;
            double closest = 0;
            for (u32 i = of->first; i < of->first + of->count; ++i) {
                const ChunkAt chunk = placements_.ring(i, w.rings);
                const double distance = distance_to(chunk.x * 16 + 8, 32, chunk.z * 16 + 8);
                if (nearest.any && distance >= closest) continue;
                const Found found = start_at(set, structures, chunk);
                if (!found.any) continue;
                nearest = found;
                closest = distance;
            }
            if (nearest.any) take_if_nearer(nearest);
        }
        search.radius = 0;
        if (search.spread.empty() || search.max_radius < 0)
            finish();  // "for (int radius = 0; radius <= maxSearchRadius; radius++)"
        return;
    }

    // The spread sets, one square ring of each: of a set the first start of the ring in the order
    // it is walked, of the sets' the nearest. A ring in which any set had one is the last.
    const i32 radius = search.radius, origin_x = search.x >> 4, origin_z = search.z >> 4;
    bool any = false;
    for (const Search::Scan& scan : search.spread) {
        const i32 spacing = st::kSets[scan.set].spacing;
        Found found;
        for (i32 x = -radius; x <= radius && !found.any; ++x) {
            const bool x_edge = x == -radius || x == radius;
            for (i32 z = -radius; z <= radius && !found.any; ++z) {
                if (!x_edge && z != -radius && z != radius) continue;
                found = start_at(scan.set, scan.structures,
                                 placements_.potential_chunk(scan.set, origin_x + spacing * x, origin_z + spacing * z));
            }
        }
        if (!found.any) continue;
        any = true;
        take_if_nearer(found);
    }
    if (any || ++search.radius > search.max_radius) finish();
}

void NoiseGenerator::locate_biome(BiomeSearch& search) {
    // "possibleBiomes().stream().filter(allowed)": of the source's own.
    base::Bits candidates = search.wanted;
    candidates.keep(world_.preset().biomes);
    if (!candidates.any()) {
        search.done = true;
        return;
    }
    // (createCachingResolver: one context for all of the search. A cache answers for the place it was asked last, so it is begun
    // anew with every step, whichever worker takes that.)
    Work& w = work_for(world_);
    w.starts.reset();
    const i32 low = world_.level_min_y() + 1, high = world_.level_min_y() + world_.level_height();
    for (u32 column = 0; column < BiomeSearch::kColumnsAStep; ++column) {
        if (!search.spiral.next()) {
            search.done = true;
            return;
        }
        const i32 x = search.x + search.spiral.x * BiomeSearch::kAcross, z = search.z + search.spiral.z * BiomeSearch::kAcross;
        out_from_origin(search.y, low, high, BiomeSearch::kUp, [&](i32 y) {
            const u16 biome = biome_by_value(w.starts, world_.generation(), x >> 2, y >> 2, z >> 2, search.last);
            if (!candidates.has(biome)) return true;
            search.at[0] = x, search.at[1] = y, search.at[2] = z;
            search.biome = biome;
            search.done = search.found = true;
            return false;
        });
        if (search.done) return;
    }
}

void NoiseGenerator::upscale_cells(const u16* cells, i32 min_y, const world::CellsAround* kept, world::Chunk& c,
                                   world::ChunkArena& arena) {
    Work& w = work_for(world_);
    if (kept && kept->known == world::CellsAround::kRing) {
        // (Nothing of it is asked: a climate is what takes the time here.)
    } else if (plain_) {
        w.grid.height = c.sections_count * 4;
        std::fill_n(w.grid.cells, BiomeGrid::kWidth * BiomeGrid::kWidth * w.grid.height, plain_->biome);
    } else {
        w.biomes.reset();
        fill_biome_grid(w.biomes, world_.generation(), c.x, c.z, min_y, c.sections_count, w.grid, nullptr);
    }
    world::blocks_of_cells(cells, min_y, world_.zoom_seed(), kept, &w.grid, -1, c, arena);
}

u16 NoiseGenerator::biome(i32 qx, i32 qy, i32 qz) const {
    i32 last = kNoLeaf;
    return biome_by_value(work_for(world_).uncached, world_.generation(), qx, qy, qz, last);
}

void NoiseGenerator::find_ring(RingStarts& rings) {
    const u32 index = static_cast<u32>(rings.places.size());
    if (index < placements_.ring_count()) {
        Work& w = work_for(world_);
        const auto of = std::ranges::find_if(placements_.ring_sets(), [&](const auto& s) { return index < s.first + s.count; });
        const st::Set& set = st::kSets[of->set];
        const ChunkAt chunk = placements_.ring(index, w.rings);
        // (What the chunk will have, by the code that will make it: as locate() asks.)
        StartsBuilder made;
        chunk_starts(w, world_, ground(), placements_, chunk.x, chunk.z, made);
        bool starts = false;
        for (const Start& s : made.starts())
            for (u32 e = set.first; e < static_cast<u32>(set.first + set.entries); ++e)
                starts |= st::kEntries[e].structure == s.structure &&
                          std::find(rings.wanted.begin(), rings.wanted.end(), s.structure) != rings.wanted.end();
        rings.places.push_back({chunk.x, chunk.z, starts, of->set, {set.locate[0], set.locate[1], set.locate[2]}});
    }
    rings.done = rings.places.size() >= placements_.ring_count();
}

namespace {

// A chunk of the area that was begun.
void base_of(Work& w, const NoiseWorld& world, bool structures, i32 cx, i32 cz, const world::GenAround& around,
             world::GenChunk& out) {
    namespace wg = proto::gen::worldgen;
    namespace hm = world::heightmap;
    // (NoiseBasedChunkGenerator.createNoiseChunk: the terrain gives way to what stands in the chunk.)
    const Beard* beard = nullptr;
    if (structures) {
        w.references.collect(around, cx, cz);
        collect_beard(w.references, cx, cz, w.beard);
        beard = &w.beard;
    }
    const Terrain& t = make_terrain(w, world, cx, cz, beard);
    out.x = cx;
    out.z = cz;
    const u32 sections = t.sections;
    const i32 min_y = t.min_y;
    out.sections_count = static_cast<u8>(sections);
    out.version = 0;
    out.decorated = false;
    for (u32 si = 0; si < sections; ++si) out.sections[si].assign(out.alloc, &t.blocks[si * 4096]);
    out.biomes_present.clear(std::size(wg::kBiomeTemperature));
    upscale_biomes(w.grid, world.zoom_seed(), sections, out.arena, out.biome, out.several, &out.biomes_present);

    // The two heightmaps that features and structures go by are the terrain's (Terrain::finish); the four a chunk keeps are
    // counted now, each column from its highest block down to the first that counts for it.
    for (u32 i = 0; i < 256; ++i) {
        const i32 x = static_cast<i32>(i & 15), z = static_cast<i32>(i >> 4);
        out.height[hm::kWorldSurfaceWg][i] = static_cast<i16>(t.world_surface_wg[i] - min_y);
        out.height[hm::kOceanFloorWg][i] = static_cast<i16>(t.ocean_floor_wg[i] - min_y);
        u32 open = wg::kWorldSurface | wg::kOceanFloor | wg::kMotionBlocking | wg::kMotionBlockingNoLeaves;
        for (const u32 type : {hm::kWorldSurface, hm::kOceanFloor, hm::kMotionBlocking, hm::kMotionBlockingNoLeaves})
            out.height[type][i] = 0;
        for (i32 y = t.world_surface_wg[i] - 1; y >= min_y && open; --y) {
            const u32 found = wg::kHeightmaps[t.block(x, y, z)] & open;
            if (!found) continue;
            for (const u32 type : {hm::kWorldSurface, hm::kOceanFloor, hm::kMotionBlocking, hm::kMotionBlockingNoLeaves})
                if (found >> type & 1) out.height[type][i] = static_cast<i16>(y + 1 - min_y);
            open &= ~found;
        }
    }

    // What is to be let flow when the chunk first ticks, section by section.
    out.marks.clear();
    for (u32 si = 0; si < sections; ++si)
        for (const u16 mark : t.post_process[si]) out.marks.push_back(si << 12 | mark);
    out.block_ticks.clear();
    out.fluid_ticks.clear();
    out.block_entities.clear();
    out.tags.clear();
    out.notes.clear();
    out.entities.clear();
    out.entity_count = 0;
    out.structure_boxes.clear();
}

}  // namespace

void NoiseGenerator::take_the_quicker_way() {
    if (!world_.quick() || world_.cells().sampled.empty() || world_.height() <= 0) return;
    // (Two squares of four chunks far from each other, each way one ahead of the other once: whoever is first finds nothing in
    // the processor's memory.)
    static constexpr struct {
        i32 x, z;
        bool quick;
    } kTrials[] = {{0, 0, true}, {0, 0, false}, {-1500, 900, false}, {-1500, 900, true}};
    Work& w = work_for(world_);
    u64 took[2] = {};
    for (const auto& [x, z, quick] : kTrials) {
        world_.go(quick);
        const u64 began = base::thread_time();
        begin_area(w, world_, x, z, 2);
        for (i32 i = 0; i < 4; ++i) make_terrain(w, world_, x + (i & 1), z + (i >> 1), nullptr);
        took[quick] += base::thread_time() - began;
    }
    world_.go(took[true] <= took[false]);
}

void NoiseGenerator::make_base(i32 cx, i32 cz, const world::GenAround& around, world::GenChunk& out) {
    if (plain_) return plain_base(cx, cz, out);
    Work& w = work_for(world_);
    begin_area(w, world_, cx, cz, 1);
    base_of(w, world_, placements_.any(), cx, cz, around, out);
}

void NoiseGenerator::make_bases(i32 x0, i32 z0, const world::GenAround& around, world::GenChunk* const* area) {
    if (plain_) {
        for (i32 i = 0; i < 16; ++i) plain_base(x0 + (i & 3), z0 + (i >> 2), *area[i]);
        return;
    }
    Work& w = work_for(world_);
    begin_area(w, world_, x0, z0, 4);
    for (i32 i = 0; i < 16; ++i) base_of(w, world_, placements_.any(), x0 + (i & 3), z0 + (i >> 2), around, *area[i]);
}

void NoiseGenerator::decorate(world::GenChunk* const* area, i32 x0, i32 z0, u32 pass, const world::GenAround& around) {
    // What a thread decorates with: three megabytes of blocks spread out, kept from one area to the next.
    struct Decoration {
        RegionWork region;
        FeatureWork features;
        References starts;
        Decoration() {}  // (or making one would fill it all with noughts first, and most of it is room for taller worlds)
    };
    thread_local std::unique_ptr<Decoration> work;
    if (!work) work = std::make_unique<Decoration>();
    Region region(work->region, world_, area, x0, z0, 4, 4);
    for (i32 i = 0; i < 4; ++i) {
        const i32 cx = x0 + 1 + (i & 1), cz = z0 + 1 + (i >> 1);
        region.begin(cx, cz);
        if (UNLIKELY(plain_ && plain_->every_state)) {
            place_every_state(region);
            continue;
        }
        Decorator decorator(region, work->features);
        if (UNLIKELY(plain_ != nullptr)) decorator.set_fills(plain_->fills);
        if (placements_.any()) {
            // (The `structure_references` status: what the chunk refers to follows from what starts around it.)
            work->starts.collect(around, cx, cz);
            decorator.set_starts(&work->starts);
            region.set_references(&work->starts);
        }
        decorator.decorate();
        if (placements_.any()) {
            world::GenChunk& made = region.center();
            spawn_boxes(work->starts, made.notes, cx, cz, made.structure_boxes);
        }
    }
    region.commit();
    for (u32 i = 0; i < 16; ++i) {
        DCHECK(area[i]->version == pass - 1);
        area[i]->version = static_cast<u8>(pass);
    }
}

void NoiseGenerator::finalize_entities(const world::Chunk& c, std::span<const u8> records, base::ByteBuf& out) {
    Work& w = work_for(world_);
    w.starts.reset();
    StartClimate climate{w.starts, world_.generation()};
    WorldRandom random = world_.random(proto::gen::worldgen::random_name::kWorldgenRegionRandom).at(c.x * 16, 0, c.z * 16);
    base::ByteBuf made;
    for (const u8 *p = records.data(), *end = p + records.size(); p != end;) {  // (whole records: load_chunk made them)
        const u32 len = load_le<u32>(p);
        made.clear();
        finalize_kept(world_, random, climate, world::boxes_of(c), {p + 4, len}, made);
        u8* to = out.reserve(4 + made.len);
        store_le<u32>(to, made.len);
        copy_bytes(to + 4, made.data, made.len);
        out.commit(to + 4 + made.len);
        p += 4 + usize{len};
    }
}

namespace {

// Whether a set has a structure whose boxes chunks keep.
bool keeps_spawn_boxes_of(const st::Set& set) {
    for (u32 e = set.first; e < static_cast<u32>(set.first + set.entries); ++e)
        if (keeps_spawn_boxes(st::kEntries[e].structure)) return true;
    return false;
}

// Squares of starts as find_structure_boxes makes them, which a thread keeps for the chunks beside the one it was asked for: a
// chunk is in reach of four at the most, but the column by which a view of thirty-two chunks grows is in reach of twelve, and
// there are other players, and dimensions. (By calculation: a flight at that view over 9,384 chunks that were there, read by
// three workers, is over 68 squares. With eight kept it makes 8,403, with thirty-two 204, each once a worker.) By the world they
// are of, and not in its Work, which is made anew whenever the thread turns to another dimension.
//
// That every worker makes a square for itself is what the pipeline's squares are there to avoid (docs/architecture.md, "What
// starts around"). Here it does all the same: a chunk asks once in its life, and that it has to is known when its bytes have
// been read - to be handed squares that a task of their own had made, every chunk of an old world would have to go to a worker
// twice. And a square of these is less work: what starts in the one or two of its chunks where such a structure may.
struct BoxedSquares {
    struct Square {
        u64 used = 0;   // by which question last; 0: it is none
        u64 world = 0;  // NoiseWorld::number: a generator's own, and so its structures'
        std::unique_ptr<world::GenStarts> starts;
    };
    Square kept[64];
    u64 asked = 0;
};

// The starts of a square in whose chunks such a structure may start, with whatever starts in these chunks beside it (what
// starts in a chunk asks the climate in turn); of the other chunks none.
const world::GenStarts* boxed_starts(BoxedSquares& squares, const NoiseWorld& world, const Ground* ground,
                                     const StructurePlacements& placements, i32 sx, i32 sz) {
    BoxedSquares::Square* to = &squares.kept[0];
    for (BoxedSquares::Square& s : squares.kept) {
        if (s.used && s.starts->sx == sx && s.starts->sz == sz && s.world == world.number()) {
            s.used = squares.asked;
            return s.starts.get();
        }
        if (s.used < to->used) to = &s;
    }
    Work& w = work_for(world);
    StartsBuilder made;
    for (i32 x = 0; x < 1 << world::kStartsShift; ++x)
        for (i32 z = 0; z < 1 << world::kStartsShift; ++z) {
            const i32 cx = (sx << world::kStartsShift) + x, cz = (sz << world::kStartsShift) + z;
            bool may = false;
            for (u32 set = 0; set < std::size(st::kSets) && !may; ++set)
                may = keeps_spawn_boxes_of(st::kSets[set]) && placements.possible(set) &&
                      placements.is_structure_chunk(set, cx, cz, w.rings);
            if (may) chunk_starts(w, world, ground, placements, cx, cz, made);
        }
    *to = {squares.asked, world.number(), std::make_unique<world::GenStarts>(world::GenStarts{sx, sz, {}})};
    if (!made.empty()) to->starts->bytes = made.finish();
    return to->starts.get();
}

}  // namespace

// What a chunk knows already stays: it is of a file from before the pieces of more structures were kept (world/chunk_io.hpp: the
// flag `pieces`), and may be an import's, whose structures stand where its own files had them. The others are added to that - and
// none of one that it knows: a build from before, which writes no such flag, writes what boxes it has read.
bool NoiseGenerator::find_structure_boxes(const world::Chunk& c, std::vector<world::StructureBox>& out) {
    const std::span<const world::StructureBox> known = world::boxes_of(c);
    out.assign(known.begin(), known.end());
    if (!placements_.any()) return true;
    thread_local BoxedSquares squares;
    ++squares.asked;
    world::GenAround around;
    around.sx0 = (c.x - world::kStartsReach) >> world::kStartsShift;
    around.sz0 = (c.z - world::kStartsReach) >> world::kStartsShift;
    for (i32 sz = around.sz0; sz <= (c.z + world::kStartsReach) >> world::kStartsShift; ++sz)
        for (i32 sx = around.sx0; sx <= (c.x + world::kStartsReach) >> world::kStartsShift; ++sx)
            around.squares[(sx - around.sx0) + (sz - around.sz0) * 3] =
                boxed_starts(squares, world_, ground(), placements_, sx, sz);
    References references;
    references.collect(around, c.x, c.z);
    std::vector<world::GenNote> notes;
    for (const References::Of& of : references.list) {
        if (st::kStructures[of.start->structure].type != st::Type::kSwampHut || c.boxes_known) continue;
        world::GenNote note = note_key(*of.start, 0);  // (it is of one piece)
        // (Where nothing of it is left it is where it was planned.)
        const Box& planned = pieces_of(*of.start, of.base)->box;
        const i32 floor = hut_height(c, world_.level_min_y(), planned);
        note.words[kNoteFloor] = floor != kNoFloor ? floor : planned.y0;
        notes.push_back(note);
    }
    spawn_boxes(references, notes, c.x, c.z, out, false);
    if (c.boxes_known) {
        std::erase_if(out, [&](const world::StructureBox& b) {
            return says_what_spawns(b.structure()) || std::any_of(known.begin(), known.end(), [&](const world::StructureBox& k) {
                       return k.structure() == b.structure();
                   });
        });
        out.insert(out.end(), known.begin(), known.end());
        std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.structure() < b.structure(); });
    }
    return true;
}

bool NoiseGenerator::generate_whole(world::LoadedChunk& out) {
    DCHECK(out.chunk.sections_count == world_.level_sections());
    const std::unique_ptr<world::GenChunk> made(world::GenChunk::make(world_.level_sections()));
    make_base(out.chunk.x, out.chunk.z, world::GenAround{}, *made);
    world::finish_chunk(*made, out);
    return true;
}

}  // namespace worldgen
