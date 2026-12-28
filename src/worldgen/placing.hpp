// SPDX-License-Identifier: GPL-3.0-or-later
// What the structures that are made by code are written with: StructurePiece's helpers, as its
// classes use them (net.minecraft.world.level.levelgen.structure.StructurePiece of the 26.3 jar),
// and what a structure may ask as it starts (Structure.GenerationContext). For the files that hold
// those structures - pieces.cpp, mineshaft.cpp - and nobody else: it brings the tables' names with it.
#pragma once

#include <algorithm>
#include <concepts>
#include <string_view>
#include <vector>

#include "base/buf.hpp"
#include "worldgen/mobs.hpp"
#include "worldgen/pieces.hpp"
#include "worldgen/props.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP
#include PROTO_GEN_WORLDGEN_TURNS_HPP

namespace worldgen {

namespace st = proto::gen::worldgen::structure;
namespace wg = proto::gen::worldgen;
namespace ps = st::ps;
namespace et = proto::gen::entity_type;
namespace hm = world::heightmap;
using st::PieceType;

// Direction, by its ordinal.
enum : i32 { kNoDirection = -1, kDown = 0, kUp = 1, kNorth = 2, kSouth = 3, kWest = 4, kEast = 5 };
// Direction.get2DDataValue: what a saved piece says of its orientation.
constexpr i32 kData2d[6] = {-1, -1, 2, 0, 1, 3};
// Direction.getClockWise, of the four that have one.
constexpr u32 kClockwise[6] = {0, 0, kEast, kWest, kNorth, kSouth};

inline bool in(const u64* set, u32 state) { return set[state >> 6] >> (state & 63) & 1; }
inline bool is_block(u16 state, u16 of) { return world::block_of(state) == world::block_of(of); }

// BlockState.rotate, BlockState.mirror
inline u16 turned(u16 state, st::Turn by) { return load_le<u16>(st::kTurnBytes + (usize{state} * st::kTurns + by) * 2); }

// ---------------------------------------------------------------------------- how a structure starts

// ChunkGenerator.getFirstFreeHeight, getBaseColumn: of the noise's terrain (terrain.hpp), or of the layers of a world without.
inline Filled filled_by(u16 layer) {  // FlatLevelSource.getBaseColumn: LiquidBlock is what water and lava are of
    return world::is_air(layer) ? Filled::kEmpty
           : world::block_of(layer) == world::block_of(static_cast<u16>(proto::gen::block_state::kWater)) ||
                   world::block_of(layer) == world::block_of(static_cast<u16>(proto::gen::block_state::kLava))
               ? Filled::kFluid
               : Filled::kSolid;
}
// NoiseColumn: from where up a column is, and how high - as far as the noise is, or all the layers of a world of them.
inline i32 column_min_y(const StartContext& ctx) { return ctx.ground ? ctx.world.level_min_y() : ctx.world.min_y(); }
inline i32 column_height(const StartContext& ctx) {
    return ctx.ground ? std::min(static_cast<i32>(ctx.ground->layers.size()), static_cast<i32>(world::kMostSections) * 16)
                      : std::max(ctx.world.height(), 0);
}
inline i32 base_height(StartContext& ctx, i32 x, i32 z, u8 heightmap) {
    if (LIKELY(!ctx.ground)) return base_height(ctx.world, ctx.column, x, z, heightmap);
    const Filled least = heightmap & (wg::kWorldSurfaceWg | wg::kWorldSurface) ? Filled::kFluid : Filled::kSolid;
    i32 i = column_height(ctx);
    while (i > 0 && filled_by(ctx.ground->layers[static_cast<usize>(i - 1)]) < least) --i;
    return column_min_y(ctx) + i;
}
// `out`: column_height(ctx) of them, kMostSections * 16 at the most.
inline void base_column(StartContext& ctx, i32 x, i32 z, Filled* out) {
    if (LIKELY(!ctx.ground)) return base_column(ctx.world, ctx.column, x, z, out);
    for (i32 i = 0; i < column_height(ctx); ++i) out[i] = filled_by(ctx.ground->layers[static_cast<usize>(i)]);
}
// ChunkGenerator.getMinY: FlatLevelSource's is nought, wherever its world begins; and of noise it is the settings' own, whatever
// of that lies in the level.
inline i32 generator_min_y(const StartContext& ctx) {
    return ctx.ground ? 0 : ctx.world.min_y() - ctx.world.preset().noise_under;
}

// WorldGenerationContext(generator, level): from where to where a structure draws a height.
inline const settings::Preset& counted_from(const StartContext& ctx) {
    return UNLIKELY(ctx.ground && ctx.ground->counted) ? *ctx.ground->counted : ctx.world.preset();
}

inline i32 sea_level(const StartContext& ctx) { return ctx.ground ? ctx.ground->sea : ctx.world.sea_level(); }

// ChunkGenerator.getFirstOccupiedHeight
inline i32 first_occupied(StartContext& ctx, i32 x, i32 z, u8 heightmap) { return base_height(ctx, x, z, heightmap) - 1; }

// Structure.GenerationContext.couldStructureExistInColumn
inline bool could_exist_in_column(StartContext& ctx, base::BitView biomes, i32 x, i32 z, i32 min_y, i32 max_y) {
    return ctx.any_biome || ctx.climate.could_exist_in_column(biomes, x, z, min_y, max_y);
}
// Structure.GenerationContext.couldValidBiomeExistOnTopOfChunkCenter
inline bool could_exist_on_chunk_centre(StartContext& ctx, base::BitView biomes) {
    return could_exist_in_column(ctx, biomes, ctx.cx * 16 + 8, ctx.cz * 16 + 8, ctx.world.level_min_y() - 1,
                                 ctx.world.level_min_y() + ctx.world.level_height() - 1);
}

// Structure.GenerationContext.isValidBiome: the biome of the cell the place is in.
inline bool valid_biome(StartContext& ctx, base::BitView biomes, i32 x, i32 y, i32 z) {
    return ctx.any_biome || biomes.has(ctx.climate.biome(x >> 2, y >> 2, z >> 2));
}

// StructurePiece.getRandomHorizontalDirection
inline i32 random_direction(StartRandom& random) {
    static constexpr i32 kHorizontal[4] = {kNorth, kEast, kSouth, kWest};  // Direction.Plane.HORIZONTAL
    return kHorizontal[random.next_int(4)];
}

// What a start is made of before it is a start: its pieces, and the box around them
// (StructurePiecesBuilder).
struct PieceList {
    std::vector<Piece> pieces;

    // StructurePiecesBuilder.findCollisionPiece
    bool collides(const Box& box) const {
        for (const Piece& piece : pieces)
            if (piece.box.intersects(box)) return true;
        return false;
    }
    // StructurePiecesBuilder.getBoundingBox
    Box box() const {
        Box around = pieces[0].box;
        for (const Piece& piece : pieces) around.take_in(piece.box);
        return around;
    }
};

// ---------------------------------------------------------------------------- StructurePiece

// A piece while it is placed in a chunk: what StructurePiece gives its classes to build with.
// Coordinates are the piece's own - x across, z into it, y up from its floor - and the piece's
// direction says where that is in the world; a state that is set is mirrored and turned to match.
struct Placing {
    Region& region;
    FeatureWork& work;      // the thread's, for what places a template
    FeatureRandom& random;  // the decoration's source, seeded for the structure
    Box chunk;              // ChunkGenerator.getWritableArea: the chunk, from one block over the world's floor
    Box box;                // the piece's box, as it is by now
    i32 orientation;
    bool mirror, turn;  // Mirror.LEFT_RIGHT, Rotation.CLOCKWISE_90 (StructurePiece.setOrientation)
    // StructurePiece.canBeReplaced, for a class that has a say: the states a block of the piece does
    // not take the place of (a bit a state), or null.
    const u64* keep = nullptr;
    // What is placed here a chunk at a time and is one thing in vanilla (`/place jigsaw`: "BoundingBox.infinite()"): what does
    // not go by the chunk - a pool's feature - is placed in the chunk it is in, and in no other.
    bool once = false;

    Placing(Region& r, FeatureWork& thread, FeatureRandom& source, const Piece& piece)
        : region(r),
          work(thread),
          random(source),
          chunk{r.center_x() * 16,
                // (PlaceCommand's box begins at the world's floor.)
                region.min_y() + (thread.edge_is_callers ? 0 : 1), r.center_z() * 16, r.center_x() * 16 + 15,
                region.min_y() + region.world_height() - 1, r.center_z() * 16 + 15},
          box(piece.box),
          orientation(piece.orientation),
          mirror(piece.orientation == kSouth || piece.orientation == kWest),
          turn(piece.orientation == kWest || piece.orientation == kEast) {}

    i32 world_x(i32 x, i32 z) const {
        switch (orientation) {
            case kNorth:
            case kSouth: return box.x0 + x;
            case kWest: return box.x1 - z;
            case kEast: return box.x0 + z;
            default: return x;
        }
    }
    i32 world_y(i32 y) const { return orientation == kNoDirection ? y : y + box.y0; }
    i32 world_z(i32 x, i32 z) const {
        switch (orientation) {
            case kNorth: return box.z1 - z;
            case kSouth: return box.z0 + z;
            case kWest:
            case kEast: return box.z0 + x;
            default: return z;
        }
    }
    Region::Pos world_pos(i32 x, i32 y, i32 z) const { return {world_x(x, z), world_y(y), world_z(x, z)}; }

    // StructurePiece.placeBlock
    void place_block(u16 state, i32 x, i32 y, i32 z) {
        const Region::Pos at = world_pos(x, y, z);
        if (!chunk.contains(at.x, at.y, at.z)) return;
        if (keep && in(keep, region.block(at.x, at.y, at.z))) return;
        if (mirror) state = turned(state, st::kMirrorLeftRight);
        if (turn) state = turned(state, st::kClockwise90);
        region.set_block(at.x, at.y, at.z, state, 2);
        // (Whatever is there now, were the block refused: a fluid is let run.)
        const world::FluidState fluid = world::fluid_of(region.block(at.x, at.y, at.z));
        if (world::fluid_type(fluid) != world::fluid::kEmpty)
            region.schedule_tick(at.x, at.y, at.z, world::fluid_type(fluid), true);
        if (in(st::kSetShapeCheck, state)) region.mark_post_process(at.x, at.y, at.z);
    }
    // StructurePiece.getBlock: air, for a block beyond the chunk that is decorated.
    u16 get_block(i32 x, i32 y, i32 z) {
        const Region::Pos at = world_pos(x, y, z);
        return chunk.contains(at.x, at.y, at.z) ? region.block(at.x, at.y, at.z) : world::kAir;
    }
    // StructurePiece.generateBox: `edge` on the faces of the box, `fill` within.
    void generate_box(i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1, u16 edge, u16 fill, bool skip_air) {
        for (i32 y = y0; y <= y1; ++y)
            for (i32 x = x0; x <= x1; ++x)
                for (i32 z = z0; z <= z1; ++z) {
                    if (skip_air && world::is_air(get_block(x, y, z))) continue;
                    const bool on_edge = y == y0 || y == y1 || x == x0 || x == x1 || z == z0 || z == z1;
                    place_block(on_edge ? edge : fill, x, y, z);
                }
    }
    void generate_box(i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1, u16 state) {
        generate_box(x0, y0, z0, x1, y1, z1, state, state, false);
    }
    // ...and with a BlockSelector: `next(edge)` says what each block is - asked for every block of
    // the box, whether it lies in the chunk or not, so that what it draws does not depend on the chunk.
    template <class Selector>
        requires std::invocable<Selector&, bool>
    void generate_box(i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1, Selector&& next) {
        for (i32 y = y0; y <= y1; ++y)
            for (i32 x = x0; x <= x1; ++x)
                for (i32 z = z0; z <= z1; ++z) {
                    const u16 state = next(y == y0 || y == y1 || x == x0 || x == x1 || z == z0 || z == z1);
                    place_block(state, x, y, z);
                }
    }
    // StructurePiece.generateAirBox
    void generate_air_box(i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1) {
        for (i32 y = y0; y <= y1; ++y)
            for (i32 x = x0; x <= x1; ++x)
                for (i32 z = z0; z <= z1; ++z) place_block(ps::kAir, x, y, z);
    }
    // StructurePiece.isInterior: under the ground the terrain was made with - the sea's floor - and
    // in the chunk.
    bool is_interior(i32 x, i32 y, i32 z) {
        const Region::Pos at = world_pos(x, y + 1, z);
        if (!chunk.contains(at.x, at.y, at.z)) return false;
        return at.y < region.height(hm::kOceanFloorWg, at.x, at.z);
    }
    // StructurePiece.generateMaybeBox: each block of the box by a draw of its own - made for every
    // block, wherever it lies - and, with `inside`, only under the ground.
    void generate_maybe_box(float probability, i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1, u16 edge, u16 fill, bool skip_air,
                            bool inside) {
        for (i32 y = y0; y <= y1; ++y)
            for (i32 x = x0; x <= x1; ++x)
                for (i32 z = z0; z <= z1; ++z) {
                    if (random.next_float() > probability) continue;
                    if (skip_air && world::is_air(get_block(x, y, z))) continue;
                    if (inside && !is_interior(x, y, z)) continue;
                    const bool on_edge = y == y0 || y == y1 || x == x0 || x == x1 || z == z0 || z == z1;
                    place_block(on_edge ? edge : fill, x, y, z);
                }
    }
    // StructurePiece.maybeGenerateBlock
    void maybe_generate_block(float probability, i32 x, i32 y, i32 z, u16 state) {
        if (random.next_float() < probability) place_block(state, x, y, z);
    }
    // StructurePiece.generateUpperHalfSphere: the upper half of the ellipsoid the box holds, a little
    // more than it (floats, as vanilla has them).
    void generate_upper_half_sphere(i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1, u16 fill, bool skip_air) {
        const float diag_x = static_cast<float>(x1 - x0 + 1);
        const float diag_y = static_cast<float>(y1 - y0 + 1);
        const float diag_z = static_cast<float>(z1 - z0 + 1);
        const float cx = static_cast<float>(x0) + diag_x / 2.0f;
        const float cz = static_cast<float>(z0) + diag_z / 2.0f;
        for (i32 y = y0; y <= y1; ++y) {
            const float ny = static_cast<float>(y - y0) / diag_y;
            for (i32 x = x0; x <= x1; ++x) {
                const float nx = (static_cast<float>(x) - cx) / (diag_x * 0.5f);
                for (i32 z = z0; z <= z1; ++z) {
                    const float nz = (static_cast<float>(z) - cz) / (diag_z * 0.5f);
                    if (skip_air && world::is_air(get_block(x, y, z))) continue;
                    const float dist = nx * nx + ny * ny + nz * nz;
                    if (dist <= 1.05f) place_block(fill, x, y, z);
                }
            }
        }
    }
    // StructurePiece.isReplaceableByStructures
    static bool replaceable_by_structures(u16 state) {
        return world::is_air(state) || in_state_set(ft::kSetLiquid, state) || in(st::kSetReplaceablePlants, state);
    }
    // StructurePiece.fillColumnDown: the state as it is, down through whatever a structure may
    // replace to the ground.
    void fill_column_down(u16 state, i32 x, i32 start_y, i32 z) {
        Region::Pos at = world_pos(x, start_y, z);
        if (!chunk.contains(at.x, at.y, at.z)) return;
        for (;; --at.y) {
            if (!replaceable_by_structures(region.block(at.x, at.y, at.z)) || at.y <= region.min_y() + 1) return;
            region.set_block(at.x, at.y, at.z, state, 2);
        }
    }
    // The piece has found its ground, and its box is there from now on: whoever asks in which structure something is goes by it -
    // a mob that is made in it, and all that ask a chunk later (worldgen/spawn_boxes.cpp). What it says in every chunk it is
    // placed in is what holds there. (It is no wider than put_note asks.)
    void stands_at(const world::GenNote& key, const Box& planned, i32 floor) {
        const i32 cx0 = planned.x0 >> 4, cz0 = planned.z0 >> 4, cx1 = planned.x1 >> 4, cz1 = planned.z1 >> 4;
        const world::GenNote* const known = region.latest_note(key, cx0, cz0, cx1, cz1);
        world::GenNote note = key;
        note.seq = known ? known->seq + 1 : 1;
        note.words[kNoteFloor] = floor;
        region.put_note(note, cx0, cz0, cx1, cz1);
    }
    // ScatteredFeaturePiece.updateHeightPositionToLowestGroundHeight: the piece comes to stand on the
    // lowest ground under any of it - in whichever chunk - the first time it is placed.
    bool update_height_position_to_lowest_ground_height(i32& height_position, i32 offset) {
        if (height_position >= 0) return true;
        i32 lowest = region.min_y() + region.world_height();
        for (i32 z = box.z0; z <= box.z1; ++z)
            for (i32 x = box.x0; x <= box.x1; ++x) lowest = std::min(lowest, region.height(hm::kMotionBlockingNoLeaves, x, z));
        height_position = lowest;
        const i32 up = height_position - box.y0 + offset;
        box.y0 += up;
        box.y1 += up;
        return true;
    }
    // ScatteredFeaturePiece.updateAverageGroundHeight: the piece comes to stand at the mean height
    // of the ground under the part of it that lies in the chunk - the first time it is placed.
    bool update_average_ground_height(i32& height_position, i32 offset) {
        if (height_position >= 0) return true;
        i32 total = 0, count = 0;
        for (i32 z = box.z0; z <= box.z1; ++z)
            for (i32 x = box.x0; x <= box.x1; ++x) {
                if (!chunk.contains(x, 64, z)) continue;
                total += region.height(hm::kMotionBlockingNoLeaves, x, z);
                ++count;
            }
        if (count == 0) return false;
        height_position = total / count;
        const i32 up = height_position - box.y0 + offset;
        box.y0 += up;
        box.y1 += up;
        return true;
    }
};

inline bool solid_render(Region& region, i32 x, i32 y, i32 z) { return in_state_set(ft::kSetSolidRender, region.block(x, y, z)); }

// StructurePiece.reorient
u16 reorient(Region& region, i32 x, i32 y, i32 z, u16 state);
// StructurePiece.createChest, at a block of the world; and at a block of the piece.
bool create_chest(Placing& p, i32 x, i32 y, i32 z, std::string_view loot);
bool create_chest_in(Placing& p, i32 x, i32 y, i32 z, std::string_view loot);
// StructurePiece.createDispenser
bool create_dispenser(Placing& p, i32 x, i32 y, i32 z, u16 state, std::string_view loot);
// RandomizableContainerBlockEntity.setLootTable, of a chest that stands: what it saves from then on.
void set_chest_loot(Region& region, Region::Pos at, std::string_view loot, i64 seed);

// ---------------------------------------------------------------------------- stronghold.cpp

// StrongholdStructure.findGenerationPoint, and the start it comes to.
bool start_stronghold(StartContext& ctx, u32 structure, StartRandom& random);
// postProcess of a stronghold's piece, and its addAdditionalSaveData.
void place_stronghold(Placing& p, const Piece& piece);
void write_stronghold(nbt::Writer& w, const Piece& piece);

// ---------------------------------------------------------------------------- fortress.cpp

// NetherFortressStructure.findGenerationPoint, and the start it comes to.
bool start_fortress(StartContext& ctx, u32 structure, StartRandom& random);
// postProcess of a fortress's piece, and its addAdditionalSaveData.
void place_fortress(Placing& p, const Piece& piece);
void write_fortress(nbt::Writer& w, const Piece& piece);

// ---------------------------------------------------------------------------- monument.cpp

// OceanMonumentStructure.findGenerationPoint, and the start it comes to.
bool start_monument(StartContext& ctx, u32 structure, StartRandom& random);
// postProcess of the monument's one piece - and of the rooms it holds.
void place_monument(Placing& p, const Piece& piece, const References::Of& of);

// ---------------------------------------------------------------------------- mansion.cpp

// A piece of a woodland mansion as its plan names it: a template (tpl::kTemplates), turned and
// mirrored, at a place.
struct MansionPart {
    u16 tmpl;
    u8 rotation, mirror;
    Region::Pos at;
};
// WoodlandMansionPieces.generateMansion: the mansion's pieces, in vanilla's order.
void generate_mansion(StartRandom& random, Region::Pos origin, u32 rotation, std::vector<MansionPart>& out);
// (template_pieces.cpp) The template a name stands for; the mansion's start; and what is done once
// its pieces are placed in a chunk (WoodlandMansionStructure.afterPlace).
u16 mansion_template(std::string_view name);
bool start_mansion(StartContext& ctx, u32 structure, StartRandom& random);
void after_mansion(Region& region, const References::Of& of);

// ---------------------------------------------------------------------------- end_city.cpp

// A piece of an end city as its plan names it: a template (tpl::kTemplates), turned, whether air in
// it is set (overwrite: BlockIgnoreProcessor.STRUCTURE_BLOCK, else STRUCTURE_AND_AIR), the genDepth
// it is left with, where it lies, and its box.
struct EndCityPart {
    u16 tmpl;
    u8 rotation;
    bool overwrite;
    i32 gen_depth;
    Region::Pos at;
    Box box;
};
// EndCityPieces.startHouseTower: the city's pieces, in vanilla's order.
void generate_end_city(StartRandom& random, Region::Pos origin, u32 rotation, std::vector<EndCityPart>& out);
// The template a name stands for. (template_pieces.cpp) The city's start.
u16 end_city_template(std::string_view name);
bool start_end_city(StartContext& ctx, u32 structure, StartRandom& random);

// ---------------------------------------------------------------------------- mineshaft.cpp

// MineshaftStructure.findGenerationPoint, and the start it comes to.
bool start_mineshaft(StartContext& ctx, u32 structure, StartRandom& random);
// postProcess of a mineshaft's piece - the `index`th of its start.
void place_mineshaft(Placing& p, const Piece& piece, const References::Of& of, u32 index);
// addAdditionalSaveData of a mineshaft's piece.
void write_mineshaft(nbt::Writer& w, const Start& start, const Piece& piece, const u8* base);

// ---------------------------------------------------------------------------- template_pieces.cpp

// findGenerationPoint of the structures that are made of templates, and the start each comes to.
bool start_igloo(StartContext& ctx, u32 structure, StartRandom& random);
bool start_shipwreck(StartContext& ctx, u32 structure, StartRandom& random);
bool start_nether_fossil(StartContext& ctx, u32 structure, StartRandom& random);
bool start_ocean_ruin(StartContext& ctx, u32 structure, StartRandom& random);
bool start_ruined_portal(StartContext& ctx, u32 structure, StartRandom& random);
// postProcess of a piece that is a template - the `index`th of its start.
void place_template_piece(Placing& p, const Piece& piece, const References::Of& of, u32 index);
// addAdditionalSaveData of such a piece.
void write_template_piece(nbt::Writer& w, const Start& start, const Piece& piece);

// ---------------------------------------------------------------------------- jigsaw.cpp

// JigsawStructure.findGenerationPoint, and the start it comes to.
bool start_jigsaw(StartContext& ctx, u32 structure, StartRandom& random);
// PoolElementStructurePiece.postProcess, and what the piece saves.
void place_jigsaw(Placing& p, const Piece& piece, const References::Of& of);
void write_jigsaw(nbt::Writer& w, const Start& start, const Piece& piece, const u8* base);

}  // namespace worldgen
