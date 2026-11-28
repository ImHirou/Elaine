// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/pieces.hpp"

#include <algorithm>
#include <concepts>
#include <initializer_list>

#include "base/buf.hpp"
#include "worldgen/props.hpp"

#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP
#include PROTO_GEN_WORLDGEN_TURNS_HPP

namespace worldgen {

namespace st = proto::gen::worldgen::structure;
namespace wg = proto::gen::worldgen;
namespace ps = st::ps;
namespace hm = world::heightmap;
using st::PieceType;

namespace {

// Direction, by its ordinal.
enum : i32 { kNoDirection = -1, kDown = 0, kUp = 1, kNorth = 2, kSouth = 3, kWest = 4, kEast = 5 };
// Direction.get2DDataValue: what a saved piece says of its orientation.
constexpr i32 kData2d[6] = {-1, -1, 2, 0, 1, 3};
// Direction.getClockWise, of the four that have one.
constexpr u32 kClockwise[6] = {0, 0, kEast, kWest, kNorth, kSouth};

// What a ScatteredFeaturePiece keeps (Piece::own): its size as it was asked for, and the height it
// found for itself - none until it is placed.
enum : u32 { kWidth, kHeight, kDepth, kHeightPosition };

bool in(const u64* set, u32 state) { return set[state >> 6] >> (state & 63) & 1; }
bool has(const u64 biomes[2], u32 biome) { return (biomes[biome >> 6] >> (biome & 63)) & 1; }
bool is_block(u16 state, u16 of) { return world::block_of(state) == world::block_of(of); }

// BlockState.rotate, BlockState.mirror
u16 turned(u16 state, st::Turn by) { return load_le<u16>(st::kTurnBytes + (usize{state} * st::kTurns + by) * 2); }

// ---------------------------------------------------------------------------- how a structure starts

// ChunkGenerator.getFirstOccupiedHeight
i32 first_occupied(StartContext& ctx, i32 x, i32 z, u8 heightmap) {
    return base_height(ctx.world, ctx.column, x, z, heightmap) - 1;
}

// Structure.GenerationContext.couldValidBiomeExistOnTopOfChunkCenter
bool could_exist_on_chunk_centre(StartContext& ctx, const u64* biomes) {
    return ctx.climate.could_exist_in_column(biomes, ctx.cx * 16 + 8, ctx.cz * 16 + 8, settings::kMinY - 1,
                                             settings::kMinY + settings::kHeight - 1);
}

// Structure.GenerationContext.isValidBiome: the biome of the cell the place is in.
bool valid_biome(StartContext& ctx, const u64* biomes, i32 x, i32 y, i32 z) {
    return has(biomes, ctx.climate.biome(x >> 2, y >> 2, z >> 2));
}

// StructurePiece.getRandomHorizontalDirection
i32 random_direction(StartRandom& random) {
    static constexpr i32 kHorizontal[4] = {kNorth, kEast, kSouth, kWest};  // Direction.Plane.HORIZONTAL
    return kHorizontal[random.next_int(4)];
}

// ScatteredFeaturePiece: a box at the chunk's corner, 64 high for now, turned one of four ways
// (StructurePiece.makeBoundingBox: its width lies along x when it looks north or south).
Piece scattered(PieceType type, i32 west, i32 north, i32 width, i32 height, i32 depth, i32 direction) {
    const bool along_z = direction == kNorth || direction == kSouth;
    Piece p{};
    p.box = along_z ? Box{west, 64, north, west + width - 1, 64 + height - 1, north + depth - 1}
                    : Box{west, 64, north, west + depth - 1, 64 + height - 1, north + width - 1};
    p.type = static_cast<u8>(type);
    p.orientation = static_cast<i8>(direction);
    p.own[kWidth] = width;
    p.own[kHeight] = height;
    p.own[kDepth] = depth;
    p.own[kHeightPosition] = -1;
    return p;
}

}  // namespace

bool make_start(StartContext& ctx, u32 structure) {
    const st::Structure& s = st::kStructures[structure];
    const u64* biomes = ctx.placements.biomes(structure);
    if (!s.ported || !(biomes[0] | biomes[1])) return false;
    // Structure.GenerationContext.makeRandom: a source of the structure's own, whatever was tried before it.
    StartRandom random{LegacyRandom(0)};
    random.set_large_feature_seed(ctx.world.seed(), ctx.cx, ctx.cz);
    const i32 min_x = ctx.cx * 16, min_z = ctx.cz * 16, mid_x = min_x + 8, mid_z = min_z + 8;
    Piece piece{};
    // Structure.findGenerationPoint of the class, then isValidBiome of the place it found, and only
    // then the pieces (GenerationStub.getPiecesBuilder): what they draw is drawn last.
    switch (s.type) {
        case st::Type::kBuriedTreasure: {
            // BuriedTreasureStructure: on the sea's floor at the middle of the chunk (onTopOfChunkCenter).
            if (!could_exist_on_chunk_centre(ctx, biomes)) return false;
            const i32 y = first_occupied(ctx, mid_x, mid_z, wg::kOceanFloorWg);
            if (!valid_biome(ctx, biomes, mid_x, y, mid_z)) return false;
            // One block, where the chest will be looked for a place under (BuriedTreasurePiece).
            piece.box = {min_x + 9, 90, min_z + 9, min_x + 9, 90, min_z + 9};
            piece.type = static_cast<u8>(PieceType::kBuriedTreasurePiece);
            piece.orientation = kNoDirection;
            break;
        }
        case st::Type::kSwampHut: {
            if (!could_exist_on_chunk_centre(ctx, biomes)) return false;
            const i32 y = first_occupied(ctx, mid_x, mid_z, wg::kWorldSurfaceWg);
            if (!valid_biome(ctx, biomes, mid_x, y, mid_z)) return false;
            const i32 direction = random_direction(random);
            piece = scattered(PieceType::kSwamplandHut, min_x, min_z, 7, 7, 9, direction);
            break;
        }
        case st::Type::kJungleTemple:
        case st::Type::kDesertPyramid: {
            // SinglePieceStructure: where one of its biomes can be over the chunk's middle, and no corner
            // of what it will stand on - twelve by fifteen blocks from the chunk's corner for a temple,
            // twenty-one square for a pyramid - lies under the sea.
            const bool temple = s.type == st::Type::kJungleTemple;
            const i32 width = temple ? 12 : 21, depth = temple ? 15 : 21;
            if (!could_exist_on_chunk_centre(ctx, biomes)) return false;
            const i32 a = first_occupied(ctx, min_x, min_z, wg::kWorldSurfaceWg);
            const i32 b = first_occupied(ctx, min_x, min_z + depth, wg::kWorldSurfaceWg);
            const i32 c = first_occupied(ctx, min_x + width, min_z, wg::kWorldSurfaceWg);
            const i32 d = first_occupied(ctx, min_x + width, min_z + depth, wg::kWorldSurfaceWg);
            if (std::min(std::min(a, b), std::min(c, d)) < settings::kSeaLevel) return false;
            const i32 y = first_occupied(ctx, mid_x, mid_z, wg::kWorldSurfaceWg);
            if (!valid_biome(ctx, biomes, mid_x, y, mid_z)) return false;
            const i32 direction = random_direction(random);
            piece = temple ? scattered(PieceType::kJunglePyramidPiece, min_x, min_z, 12, 10, 15, direction)
                           : scattered(PieceType::kDesertPyramidPiece, min_x, min_z, 21, 15, 21, direction);
            break;
        }
        default: return false;
    }
    // (StructureStart.getBoundingBox: around its pieces, and wider where the terrain gives way.)
    const Box around = s.adaptation == st::Adaptation::kNone ? piece.box : piece.box.inflated(12);
    ctx.out.add(ctx.cx, ctx.cz, structure, 1, around, &piece, sizeof piece);
    return true;
}

// ---------------------------------------------------------------------------- StructurePiece

namespace {

// A piece while it is placed in a chunk: what StructurePiece gives its classes to build with.
// Coordinates are the piece's own - x across, z into it, y up from its floor - and the piece's
// direction says where that is in the world; a state that is set is mirrored and turned to match.
struct Placing {
    Region& region;
    FeatureRandom& random;  // the decoration's source, seeded for the structure
    Box chunk;              // ChunkGenerator.getWritableArea: the chunk, from one block over the world's floor
    Box box;                // the piece's box, as it is by now
    i32 orientation;
    bool mirror, turn;  // Mirror.LEFT_RIGHT, Rotation.CLOCKWISE_90 (StructurePiece.setOrientation)

    Placing(Region& r, FeatureRandom& source, const Piece& piece)
        : region(r),
          random(source),
          chunk{r.center_x() * 16,
                Region::kMinY + 1,
                r.center_z() * 16,
                r.center_x() * 16 + 15,
                Region::kMinY + Region::kHeight - 1,
                r.center_z() * 16 + 15},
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
    // StructurePiece.fillColumnDown: the state as it is, down through whatever a structure may
    // replace (isReplaceableByStructures) to the ground.
    void fill_column_down(u16 state, i32 x, i32 start_y, i32 z) {
        Region::Pos at = world_pos(x, start_y, z);
        if (!chunk.contains(at.x, at.y, at.z)) return;
        for (;; --at.y) {
            const u16 there = region.block(at.x, at.y, at.z);
            const bool replaceable =
                world::is_air(there) || in_state_set(ft::kSetLiquid, there) || in(st::kSetReplaceablePlants, there);
            if (!replaceable || at.y <= Region::kMinY + 1) return;
            region.set_block(at.x, at.y, at.z, state, 2);
        }
    }
    // ScatteredFeaturePiece.updateHeightPositionToLowestGroundHeight: the piece comes to stand on the
    // lowest ground under any of it - in whichever chunk - the first time it is placed.
    bool update_height_position_to_lowest_ground_height(i32& height_position, i32 offset) {
        if (height_position >= 0) return true;
        i32 lowest = Region::kMinY + Region::kHeight;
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

bool solid_render(Region& region, i32 x, i32 y, i32 z) { return in_state_set(ft::kSetSolidRender, region.block(x, y, z)); }

// StructurePiece.reorient: a chest looks away from the one wall it stands at, or - with none, or
// several - the first way that is open of: as it is, behind it, to the left of that, to the right.
u16 reorient(Region& region, i32 x, i32 y, i32 z, u16 state) {
    static constexpr u32 kHorizontal[4] = {kNorth, kEast, kSouth, kWest};
    i32 solid = kNoDirection;
    for (const u32 d : kHorizontal) {
        const u16 beside = region.block(x + world::kStepX[d], y, z + world::kStepZ[d]);
        if (is_block(beside, ps::kChest)) return state;
        if (!in_state_set(ft::kSetSolidRender, beside)) continue;
        if (solid != kNoDirection) {
            solid = kNoDirection;
            break;
        }
        solid = static_cast<i32>(d);
    }
    if (solid != kNoDirection)
        return prop::with(state, prop::Prop::kHorizontalFacing, prop::facing_of(world::opposite(static_cast<u32>(solid))));
    u32 lock = prop::direction_of(prop::get(state, prop::Prop::kHorizontalFacing));
    const auto blocked = [&](u32 d) { return solid_render(region, x + world::kStepX[d], y, z + world::kStepZ[d]); };
    if (blocked(lock)) lock = world::opposite(lock);
    if (blocked(lock)) lock = kClockwise[lock];
    if (blocked(lock)) lock = world::opposite(lock);
    return prop::with(state, prop::Prop::kHorizontalFacing, prop::facing_of(lock));
}

// StructurePiece.createChest, at a block of the world: a chest - turned as reorient has it - that
// names its loot and the seed it will be drawn from (RandomizableContainer.setLootTable), where
// there is none yet. True: the chest was set.
bool create_chest(Placing& p, i32 x, i32 y, i32 z, std::string_view loot) {
    Region& region = p.region;
    if (!p.chunk.contains(x, y, z) || is_block(region.block(x, y, z), ps::kChest)) return false;
    region.set_block(x, y, z, reorient(region, x, y, z, ps::kChest), 2);
    if (region.block_entity(x, y, z)) {
        const i64 seed = p.random.next_long();
        base::ByteBuf tag;
        nbt::Writer w(tag);
        w.root(nbt::kCompound);
        w.put_string("LootTable", loot);
        if (seed != 0) w.put_long("LootTableSeed", seed);
        end_block_entity(w, "minecraft:chest", {x, y, z});
        region.set_block_entity_tag(x, y, z, {tag.data, tag.len});
    }
    return true;
}

// ...at a block of the piece (createChest(level, chunkBB, random, x, y, z, lootTable)).
bool create_chest_in(Placing& p, i32 x, i32 y, i32 z, std::string_view loot) {
    const Region::Pos at = p.world_pos(x, y, z);
    return create_chest(p, at.x, at.y, at.z, loot);
}

// StructurePiece.createDispenser: a dispenser that looks the way `state` says - as the piece is
// turned - and names its loot, where there is none yet.
bool create_dispenser(Placing& p, i32 x, i32 y, i32 z, u16 state, std::string_view loot) {
    Region& region = p.region;
    const Region::Pos at = p.world_pos(x, y, z);
    if (!p.chunk.contains(at.x, at.y, at.z) || is_block(region.block(at.x, at.y, at.z), ps::kDispenser)) return false;
    p.place_block(state, x, y, z);
    if (region.block_entity(at.x, at.y, at.z)) {
        const i64 seed = p.random.next_long();
        base::ByteBuf tag;
        nbt::Writer w(tag);
        w.root(nbt::kCompound);
        w.put_string("LootTable", loot);
        if (seed != 0) w.put_long("LootTableSeed", seed);
        end_block_entity(w, "minecraft:dispenser", at);
        region.set_block_entity_tag(at.x, at.y, at.z, {tag.data, tag.len});
    }
    return true;
}

// ---------------------------------------------------------------------------- entities

// A mob a piece makes (EntityType.create, setPersistenceRequired, snapTo the middle of a block,
// looking nowhere): the tag it is to be made of - what it is and where; all else of it is the
// mob's own, once there are mobs.
void add_mob(Region& region, std::string_view id, Region::Pos at) {
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    w.put_string("id", id);
    w.begin_list("Pos", nbt::kDouble, 3);
    w.put_double(static_cast<double>(at.x) + 0.5);
    w.put_double(static_cast<double>(at.y));
    w.put_double(static_cast<double>(at.z) + 0.5);
    w.begin_list("Rotation", nbt::kFloat, 2);
    w.put_float(0.0f);
    w.put_float(0.0f);
    w.put_byte("PersistenceRequired", 1);
    w.end_compound();
    region.add_entity(at.x, at.z, {tag.data, tag.len});
}

// Mob.finalizeSpawn, as far as the region's source goes - which the next thing in the chunk that
// asks it goes on from: how much further than its kind the mob follows (RandomSource.triangle:
// two doubles), and whether it is left-handed.
void finalize_mob(XoroshiroRandom& region_random) {
    region_random.next_double();
    region_random.next_double();
    region_random.next_float();
}

// ---------------------------------------------------------------------------- the pieces

// BuriedTreasurePieces.BuriedTreasurePiece.postProcess: down from the sea's floor to the first
// block that lies on stone or sandstone; the chest goes there, with sand wherever water or air is
// beside it - or what the chest stands on, where there is nothing under that side either.
void place_buried_treasure(Placing& p) {
    Region& region = p.region;
    const i32 x = p.box.x0, z = p.box.z0;
    for (i32 y = region.height(hm::kOceanFloorWg, x, z); y > Region::kMinY; --y) {
        const u16 current = region.block(x, y, z), below = region.block(x, y - 1, z);
        if (!in(st::kSetTreasureFloor, below)) continue;
        const auto open = [](u16 state) {
            return world::is_air(state) || is_block(state, ps::kWater) || is_block(state, ps::kLava);
        };
        const u16 soft = open(current) ? static_cast<u16>(ps::kSand) : current;
        for (u32 d = 0; d < 6; ++d) {  // (Direction.values(): down, up, north, south, west, east)
            const i32 rx = x + world::kStepX[d], ry = y + world::kStepY[d], rz = z + world::kStepZ[d];
            if (!open(region.block(rx, ry, rz))) continue;
            const bool hollow_under = open(region.block(rx, ry - 1, rz));
            region.set_block(rx, ry, rz, hollow_under && d != kUp ? below : soft, 3);
        }
        create_chest(p, x, y, z, st::loot::kBuriedTreasure);
        return;
    }
}

// SwampHutPiece.postProcess
void place_swamp_hut(Placing& p, const Piece& piece) {
    i32 height_position = piece.own[kHeightPosition];
    if (!p.update_average_ground_height(height_position, 0)) return;
    p.generate_box(1, 1, 1, 5, 1, 7, ps::kSprucePlanks);
    p.generate_box(1, 4, 2, 5, 4, 7, ps::kSprucePlanks);
    p.generate_box(2, 1, 0, 4, 1, 0, ps::kSprucePlanks);
    p.generate_box(2, 2, 2, 3, 3, 2, ps::kSprucePlanks);
    p.generate_box(1, 2, 3, 1, 3, 6, ps::kSprucePlanks);
    p.generate_box(5, 2, 3, 5, 3, 6, ps::kSprucePlanks);
    p.generate_box(2, 2, 7, 4, 3, 7, ps::kSprucePlanks);
    p.generate_box(1, 0, 2, 1, 3, 2, ps::kOakLog);
    p.generate_box(5, 0, 2, 5, 3, 2, ps::kOakLog);
    p.generate_box(1, 0, 7, 1, 3, 7, ps::kOakLog);
    p.generate_box(5, 0, 7, 5, 3, 7, ps::kOakLog);
    p.place_block(ps::kOakFence, 2, 3, 2);
    p.place_block(ps::kOakFence, 3, 3, 7);
    p.place_block(ps::kAir, 1, 3, 4);
    p.place_block(ps::kAir, 5, 3, 4);
    p.place_block(ps::kAir, 5, 3, 5);
    p.place_block(ps::kPottedRedMushroom, 1, 3, 5);
    p.place_block(ps::kCraftingTable, 3, 2, 6);
    p.place_block(ps::kCauldron, 4, 2, 6);
    p.place_block(ps::kOakFence, 1, 2, 1);
    p.place_block(ps::kOakFence, 5, 2, 1);
    p.generate_box(0, 4, 1, 6, 4, 1, ps::kSpruceStairsNorth);
    p.generate_box(0, 4, 2, 0, 4, 7, ps::kSpruceStairsEast);
    p.generate_box(6, 4, 2, 6, 4, 7, ps::kSpruceStairsWest);
    p.generate_box(0, 4, 8, 6, 4, 8, ps::kSpruceStairsSouth);
    p.place_block(ps::kSpruceStairsNorthOuterRight, 0, 4, 1);
    p.place_block(ps::kSpruceStairsNorthOuterLeft, 6, 4, 1);
    p.place_block(ps::kSpruceStairsSouthOuterLeft, 0, 4, 8);
    p.place_block(ps::kSpruceStairsSouthOuterRight, 6, 4, 8);
    for (i32 z = 2; z <= 7; z += 5)
        for (i32 x = 1; x <= 5; x += 4) p.fill_column_down(ps::kOakLog, x, -1, z);
    // The witch and her cat, where the hut's middle lies in the chunk. (A piece that reached into two
    // chunks would remember that they are there; this one stands in one.) What making them draws
    // from the region's source is drawn here: the cat's look - one of the variants a cat in a hut
    // can be - and its voice.
    const Region::Pos at = p.world_pos(2, 2, 5);
    if (!p.chunk.contains(at.x, at.y, at.z)) return;
    XoroshiroRandom& region_random = p.region.random();
    add_mob(p.region, "minecraft:witch", at);
    finalize_mob(region_random);
    add_mob(p.region, "minecraft:cat", at);
    finalize_mob(region_random);
    region_random.next_int(st::kHutCatVariants);
    region_random.next_int(st::kCatSoundVariants);
}

// JungleTemplePiece.postProcess. (It stands in one chunk: that its chests and traps are set, it
// need not remember.)
void place_jungle_temple(Placing& p, const Piece& piece) {
    i32 height_position = piece.own[kHeightPosition];
    if (!p.update_average_ground_height(height_position, 0)) return;
    const i32 width = piece.own[kWidth], depth = piece.own[kDepth];
    // JungleTemplePiece.MossStoneSelector
    const auto moss = [&](bool) { return p.random.next_float() < 0.4f ? ps::kCobblestone : ps::kMossyCobblestone; };
    p.generate_box(0, -4, 0, width - 1, 0, depth - 1, moss);
    p.generate_box(2, 1, 2, 9, 2, 2, moss);
    p.generate_box(2, 1, 12, 9, 2, 12, moss);
    p.generate_box(2, 1, 3, 2, 2, 11, moss);
    p.generate_box(9, 1, 3, 9, 2, 11, moss);
    p.generate_box(1, 3, 1, 10, 6, 1, moss);
    p.generate_box(1, 3, 13, 10, 6, 13, moss);
    p.generate_box(1, 3, 2, 1, 6, 12, moss);
    p.generate_box(10, 3, 2, 10, 6, 12, moss);
    p.generate_box(2, 3, 2, 9, 3, 12, moss);
    p.generate_box(2, 6, 2, 9, 6, 12, moss);
    p.generate_box(3, 7, 3, 8, 7, 11, moss);
    p.generate_box(4, 8, 4, 7, 8, 10, moss);
    p.generate_air_box(3, 1, 3, 8, 2, 11);
    p.generate_air_box(4, 3, 6, 7, 3, 9);
    p.generate_air_box(2, 4, 2, 9, 5, 12);
    p.generate_air_box(4, 6, 5, 7, 6, 9);
    p.generate_air_box(5, 7, 6, 6, 7, 8);
    p.generate_air_box(5, 1, 2, 6, 2, 2);
    p.generate_air_box(5, 2, 12, 6, 2, 12);
    p.generate_air_box(5, 5, 1, 6, 5, 1);
    p.generate_air_box(5, 5, 13, 6, 5, 13);
    p.place_block(ps::kAir, 1, 5, 5);
    p.place_block(ps::kAir, 10, 5, 5);
    p.place_block(ps::kAir, 1, 5, 9);
    p.place_block(ps::kAir, 10, 5, 9);
    for (i32 z = 0; z <= 14; z += 14) {
        p.generate_box(2, 4, z, 2, 5, z, moss);
        p.generate_box(4, 4, z, 4, 5, z, moss);
        p.generate_box(7, 4, z, 7, 5, z, moss);
        p.generate_box(9, 4, z, 9, 5, z, moss);
    }
    p.generate_box(5, 6, 0, 6, 6, 0, moss);
    for (i32 x = 0; x <= 11; x += 11) {
        for (i32 z = 2; z <= 12; z += 2) p.generate_box(x, 4, z, x, 5, z, moss);
        p.generate_box(x, 6, 5, x, 6, 5, moss);
        p.generate_box(x, 6, 9, x, 6, 9, moss);
    }
    p.generate_box(2, 7, 2, 2, 9, 2, moss);
    p.generate_box(9, 7, 2, 9, 9, 2, moss);
    p.generate_box(2, 7, 12, 2, 9, 12, moss);
    p.generate_box(9, 7, 12, 9, 9, 12, moss);
    p.generate_box(4, 9, 4, 4, 9, 4, moss);
    p.generate_box(7, 9, 4, 7, 9, 4, moss);
    p.generate_box(4, 9, 10, 4, 9, 10, moss);
    p.generate_box(7, 9, 10, 7, 9, 10, moss);
    p.generate_box(5, 9, 7, 6, 9, 7, moss);
    p.place_block(ps::kCobblestoneStairsFacingNorth, 5, 9, 6);
    p.place_block(ps::kCobblestoneStairsFacingNorth, 6, 9, 6);
    p.place_block(ps::kCobblestoneStairsFacingSouth, 5, 9, 8);
    p.place_block(ps::kCobblestoneStairsFacingSouth, 6, 9, 8);
    p.place_block(ps::kCobblestoneStairsFacingNorth, 4, 0, 0);
    p.place_block(ps::kCobblestoneStairsFacingNorth, 5, 0, 0);
    p.place_block(ps::kCobblestoneStairsFacingNorth, 6, 0, 0);
    p.place_block(ps::kCobblestoneStairsFacingNorth, 7, 0, 0);
    p.place_block(ps::kCobblestoneStairsFacingNorth, 4, 1, 8);
    p.place_block(ps::kCobblestoneStairsFacingNorth, 4, 2, 9);
    p.place_block(ps::kCobblestoneStairsFacingNorth, 4, 3, 10);
    p.place_block(ps::kCobblestoneStairsFacingNorth, 7, 1, 8);
    p.place_block(ps::kCobblestoneStairsFacingNorth, 7, 2, 9);
    p.place_block(ps::kCobblestoneStairsFacingNorth, 7, 3, 10);
    p.generate_box(4, 1, 9, 4, 1, 9, moss);
    p.generate_box(7, 1, 9, 7, 1, 9, moss);
    p.generate_box(4, 1, 10, 7, 2, 10, moss);
    p.generate_box(5, 4, 5, 6, 4, 5, moss);
    p.place_block(ps::kCobblestoneStairsFacingEast, 4, 4, 5);
    p.place_block(ps::kCobblestoneStairsFacingWest, 7, 4, 5);
    for (i32 i = 0; i < 4; ++i) {
        p.place_block(ps::kCobblestoneStairsFacingSouth, 5, 0 - i, 6 + i);
        p.place_block(ps::kCobblestoneStairsFacingSouth, 6, 0 - i, 6 + i);
        p.generate_air_box(5, 0 - i, 7 + i, 6, 0 - i, 9 + i);
    }
    p.generate_air_box(1, -3, 12, 10, -1, 13);
    p.generate_air_box(1, -3, 1, 3, -1, 13);
    p.generate_air_box(1, -3, 1, 9, -1, 5);
    for (i32 z = 1; z <= 13; z += 2) p.generate_box(1, -3, z, 1, -2, z, moss);
    for (i32 z = 2; z <= 12; z += 2) p.generate_box(1, -1, z, 3, -1, z, moss);
    p.generate_box(2, -2, 1, 5, -2, 1, moss);
    p.generate_box(7, -2, 1, 9, -2, 1, moss);
    p.generate_box(6, -3, 1, 6, -3, 1, moss);
    p.generate_box(6, -1, 1, 6, -1, 1, moss);
    p.place_block(ps::kTripwireHookFacingEastAttachedTrue, 1, -3, 8);
    p.place_block(ps::kTripwireHookFacingWestAttachedTrue, 4, -3, 8);
    p.place_block(ps::kTripwireEastTrueWestTrueAttachedTrue, 2, -3, 8);
    p.place_block(ps::kTripwireEastTrueWestTrueAttachedTrue, 3, -3, 8);
    p.place_block(ps::kRedstoneWireNorthSideSouthSide, 5, -3, 7);
    p.place_block(ps::kRedstoneWireNorthSideSouthSide, 5, -3, 6);
    p.place_block(ps::kRedstoneWireNorthSideSouthSide, 5, -3, 5);
    p.place_block(ps::kRedstoneWireNorthSideSouthSide, 5, -3, 4);
    p.place_block(ps::kRedstoneWireNorthSideSouthSide, 5, -3, 3);
    p.place_block(ps::kRedstoneWireNorthSideSouthSide, 5, -3, 2);
    p.place_block(ps::kRedstoneWireNorthSideWestSide, 5, -3, 1);
    p.place_block(ps::kRedstoneWireEastSideWestSide, 4, -3, 1);
    p.place_block(ps::kMossyCobblestone, 3, -3, 1);
    create_dispenser(p, 3, -2, 1, ps::kDispenserFacingNorth, st::loot::kJungleTempleDispenser);
    p.place_block(ps::kVineSouthTrue, 3, -2, 2);
    p.place_block(ps::kTripwireHookFacingNorthAttachedTrue, 7, -3, 1);
    p.place_block(ps::kTripwireHookFacingSouthAttachedTrue, 7, -3, 5);
    p.place_block(ps::kTripwireNorthTrueSouthTrueAttachedTrue, 7, -3, 2);
    p.place_block(ps::kTripwireNorthTrueSouthTrueAttachedTrue, 7, -3, 3);
    p.place_block(ps::kTripwireNorthTrueSouthTrueAttachedTrue, 7, -3, 4);
    p.place_block(ps::kRedstoneWireEastSideWestSide, 8, -3, 6);
    p.place_block(ps::kRedstoneWireWestSideSouthSide, 9, -3, 6);
    p.place_block(ps::kRedstoneWireNorthSideSouthUp, 9, -3, 5);
    p.place_block(ps::kMossyCobblestone, 9, -3, 4);
    p.place_block(ps::kRedstoneWireNorthSideSouthSide, 9, -2, 4);
    create_dispenser(p, 9, -2, 3, ps::kDispenserFacingWest, st::loot::kJungleTempleDispenser);
    p.place_block(ps::kVineEastTrue, 8, -1, 3);
    p.place_block(ps::kVineEastTrue, 8, -2, 3);
    create_chest_in(p, 8, -3, 3, st::loot::kJungleTemple);
    p.place_block(ps::kMossyCobblestone, 9, -3, 2);
    p.place_block(ps::kMossyCobblestone, 8, -3, 1);
    p.place_block(ps::kMossyCobblestone, 4, -3, 5);
    p.place_block(ps::kMossyCobblestone, 5, -2, 5);
    p.place_block(ps::kMossyCobblestone, 5, -1, 5);
    p.place_block(ps::kMossyCobblestone, 6, -3, 5);
    p.place_block(ps::kMossyCobblestone, 7, -2, 5);
    p.place_block(ps::kMossyCobblestone, 7, -1, 5);
    p.place_block(ps::kMossyCobblestone, 8, -3, 5);
    p.generate_box(9, -1, 1, 9, -1, 5, moss);
    p.generate_air_box(8, -3, 8, 10, -1, 10);
    p.place_block(ps::kChiseledStoneBricks, 8, -2, 11);
    p.place_block(ps::kChiseledStoneBricks, 9, -2, 11);
    p.place_block(ps::kChiseledStoneBricks, 10, -2, 11);
    p.place_block(ps::kLeverFacingNorthFaceWall, 8, -2, 12);
    p.place_block(ps::kLeverFacingNorthFaceWall, 9, -2, 12);
    p.place_block(ps::kLeverFacingNorthFaceWall, 10, -2, 12);
    p.generate_box(8, -3, 8, 8, -3, 10, moss);
    p.generate_box(10, -3, 8, 10, -3, 10, moss);
    p.place_block(ps::kMossyCobblestone, 10, -2, 9);
    p.place_block(ps::kRedstoneWireNorthSideSouthSide, 8, -2, 9);
    p.place_block(ps::kRedstoneWireNorthSideSouthSide, 8, -2, 10);
    p.place_block(ps::kRedstoneWireNorthSideSouthSideEastSideWestSide, 10, -1, 9);
    p.place_block(ps::kStickyPistonFacingUp, 9, -2, 8);
    p.place_block(ps::kStickyPistonFacingWest, 10, -2, 8);
    p.place_block(ps::kStickyPistonFacingWest, 10, -1, 8);
    p.place_block(ps::kRepeaterFacingNorth, 10, -2, 10);
    create_chest_in(p, 9, -3, 10, st::loot::kJungleTemple);
}

// What a desert pyramid knows once it was placed in a chunk, for the next of its four: the height
// it found, and where its box has come to stand (GenNote::words).
enum : u32 { kNoteHeight, kNoteFloor };

// DesertPyramidPiece.postProcess, and DesertPyramidStructure.afterPlace behind it: the sand of the
// cellar, some of it suspicious.
void place_desert_pyramid(Placing& p, const Piece& piece, const world::GenNote& key) {
    Region& region = p.region;
    // (The draw is made in every chunk; the first one's is the one that counts.)
    const i32 offset = -p.random.next_int(3);
    // The piece as the chunks it was placed in before left it. It reaches into four chunks: what the
    // first of them found is in every one of them that is among the nine around this one - all four.
    const i32 cx0 = piece.box.x0 >> 4, cz0 = piece.box.z0 >> 4, cx1 = piece.box.x1 >> 4, cz1 = piece.box.z1 >> 4;
    i32 height_position = piece.own[kHeightPosition];
    const world::GenNote* known = region.latest_note(key, cx0, cz0, cx1, cz1);
    if (known) {
        height_position = known->words[kNoteHeight];
        p.box.y1 += known->words[kNoteFloor] - p.box.y0;
        p.box.y0 = known->words[kNoteFloor];
    }
    // (A height under y 0 - a pyramid over a ravine that opens into the deep - is no height to vanilla, which
    // then looks for one again in every chunk: so does this, with what the chunk before left of the box.)
    const i32 height_before = height_position, floor_before = p.box.y0;
    if (!p.update_height_position_to_lowest_ground_height(height_position, offset)) return;
    if (!known || height_position != height_before || p.box.y0 != floor_before) {
        world::GenNote note = key;
        note.seq = (known ? known->seq : 0) + 1;
        note.words[kNoteHeight] = height_position;
        note.words[kNoteFloor] = p.box.y0;
        region.put_note(note, cx0, cz0, cx1, cz1);
    }
    const i32 width = piece.own[kWidth], depth = piece.own[kDepth];
    p.generate_box(0, -4, 0, width - 1, 0, depth - 1, ps::kSandstone);
    for (i32 pos = 1; pos <= 9; ++pos) {
        p.generate_box(pos, pos, pos, (width - 1) - pos, pos, (depth - 1) - pos, ps::kSandstone);
        p.generate_box(pos + 1, pos, pos + 1, (width - 2) - pos, pos, (depth - 2) - pos, ps::kAir);
    }
    for (i32 x = 0; x < width; ++x)
        for (i32 z = 0; z < depth; ++z) p.fill_column_down(ps::kSandstone, x, -5, z);
    p.generate_box(0, 0, 0, 4, 9, 4, ps::kSandstone, ps::kAir, false);
    p.generate_box(1, 10, 1, 3, 10, 3, ps::kSandstone);
    p.place_block(ps::kSandstoneStairsFacingNorth, 2, 10, 0);
    p.place_block(ps::kSandstoneStairsFacingSouth, 2, 10, 4);
    p.place_block(ps::kSandstoneStairsFacingEast, 0, 10, 2);
    p.place_block(ps::kSandstoneStairsFacingWest, 4, 10, 2);
    p.generate_box(width - 5, 0, 0, width - 1, 9, 4, ps::kSandstone, ps::kAir, false);
    p.generate_box(width - 4, 10, 1, width - 2, 10, 3, ps::kSandstone);
    p.place_block(ps::kSandstoneStairsFacingNorth, width - 3, 10, 0);
    p.place_block(ps::kSandstoneStairsFacingSouth, width - 3, 10, 4);
    p.place_block(ps::kSandstoneStairsFacingEast, width - 5, 10, 2);
    p.place_block(ps::kSandstoneStairsFacingWest, width - 1, 10, 2);
    p.generate_box(8, 0, 0, 12, 4, 4, ps::kSandstone, ps::kAir, false);
    p.generate_box(9, 1, 0, 11, 3, 4, ps::kAir);
    p.place_block(ps::kCutSandstone, 9, 1, 1);
    p.place_block(ps::kCutSandstone, 9, 2, 1);
    p.place_block(ps::kCutSandstone, 9, 3, 1);
    p.place_block(ps::kCutSandstone, 10, 3, 1);
    p.place_block(ps::kCutSandstone, 11, 3, 1);
    p.place_block(ps::kCutSandstone, 11, 2, 1);
    p.place_block(ps::kCutSandstone, 11, 1, 1);
    p.generate_box(4, 1, 1, 8, 3, 3, ps::kSandstone, ps::kAir, false);
    p.generate_box(4, 1, 2, 8, 2, 2, ps::kAir);
    p.generate_box(12, 1, 1, 16, 3, 3, ps::kSandstone, ps::kAir, false);
    p.generate_box(12, 1, 2, 16, 2, 2, ps::kAir);
    p.generate_box(5, 4, 5, width - 6, 4, depth - 6, ps::kSandstone);
    p.generate_box(9, 4, 9, 11, 4, 11, ps::kAir);
    p.generate_box(8, 1, 8, 8, 3, 8, ps::kCutSandstone);
    p.generate_box(12, 1, 8, 12, 3, 8, ps::kCutSandstone);
    p.generate_box(8, 1, 12, 8, 3, 12, ps::kCutSandstone);
    p.generate_box(12, 1, 12, 12, 3, 12, ps::kCutSandstone);
    p.generate_box(1, 1, 5, 4, 4, 11, ps::kSandstone);
    p.generate_box(width - 5, 1, 5, width - 2, 4, 11, ps::kSandstone);
    p.generate_box(6, 7, 9, 6, 7, 11, ps::kSandstone);
    p.generate_box(width - 7, 7, 9, width - 7, 7, 11, ps::kSandstone);
    p.generate_box(5, 5, 9, 5, 7, 11, ps::kCutSandstone);
    p.generate_box(width - 6, 5, 9, width - 6, 7, 11, ps::kCutSandstone);
    p.place_block(ps::kAir, 5, 5, 10);
    p.place_block(ps::kAir, 5, 6, 10);
    p.place_block(ps::kAir, 6, 6, 10);
    p.place_block(ps::kAir, width - 6, 5, 10);
    p.place_block(ps::kAir, width - 6, 6, 10);
    p.place_block(ps::kAir, width - 7, 6, 10);
    p.generate_box(2, 4, 4, 2, 6, 4, ps::kAir);
    p.generate_box(width - 3, 4, 4, width - 3, 6, 4, ps::kAir);
    p.place_block(ps::kSandstoneStairsFacingNorth, 2, 4, 5);
    p.place_block(ps::kSandstoneStairsFacingNorth, 2, 3, 4);
    p.place_block(ps::kSandstoneStairsFacingNorth, width - 3, 4, 5);
    p.place_block(ps::kSandstoneStairsFacingNorth, width - 3, 3, 4);
    p.generate_box(1, 1, 3, 2, 2, 3, ps::kSandstone);
    p.generate_box(width - 3, 1, 3, width - 2, 2, 3, ps::kSandstone);
    p.place_block(ps::kSandstone, 1, 1, 2);
    p.place_block(ps::kSandstone, width - 2, 1, 2);
    p.place_block(ps::kSandstoneSlab, 1, 2, 2);
    p.place_block(ps::kSandstoneSlab, width - 2, 2, 2);
    p.place_block(ps::kSandstoneStairsFacingWest, 2, 1, 2);
    p.place_block(ps::kSandstoneStairsFacingEast, width - 3, 1, 2);
    p.generate_box(4, 3, 5, 4, 3, 17, ps::kSandstone);
    p.generate_box(width - 5, 3, 5, width - 5, 3, 17, ps::kSandstone);
    p.generate_box(3, 1, 5, 4, 2, 16, ps::kAir);
    p.generate_box(width - 6, 1, 5, width - 5, 2, 16, ps::kAir);
    for (i32 z = 5; z <= 17; z += 2) {
        p.place_block(ps::kCutSandstone, 4, 1, z);
        p.place_block(ps::kChiseledSandstone, 4, 2, z);
        p.place_block(ps::kCutSandstone, width - 5, 1, z);
        p.place_block(ps::kChiseledSandstone, width - 5, 2, z);
    }
    p.place_block(ps::kOrangeTerracotta, 10, 0, 7);
    p.place_block(ps::kOrangeTerracotta, 10, 0, 8);
    p.place_block(ps::kOrangeTerracotta, 9, 0, 9);
    p.place_block(ps::kOrangeTerracotta, 11, 0, 9);
    p.place_block(ps::kOrangeTerracotta, 8, 0, 10);
    p.place_block(ps::kOrangeTerracotta, 12, 0, 10);
    p.place_block(ps::kOrangeTerracotta, 7, 0, 10);
    p.place_block(ps::kOrangeTerracotta, 13, 0, 10);
    p.place_block(ps::kOrangeTerracotta, 9, 0, 11);
    p.place_block(ps::kOrangeTerracotta, 11, 0, 11);
    p.place_block(ps::kOrangeTerracotta, 10, 0, 12);
    p.place_block(ps::kOrangeTerracotta, 10, 0, 13);
    p.place_block(ps::kBlueTerracotta, 10, 0, 10);
    for (i32 x = 0; x <= width - 1; x += width - 1) {
        p.place_block(ps::kCutSandstone, x, 2, 1);
        p.place_block(ps::kOrangeTerracotta, x, 2, 2);
        p.place_block(ps::kCutSandstone, x, 2, 3);
        p.place_block(ps::kCutSandstone, x, 3, 1);
        p.place_block(ps::kOrangeTerracotta, x, 3, 2);
        p.place_block(ps::kCutSandstone, x, 3, 3);
        p.place_block(ps::kOrangeTerracotta, x, 4, 1);
        p.place_block(ps::kChiseledSandstone, x, 4, 2);
        p.place_block(ps::kOrangeTerracotta, x, 4, 3);
        p.place_block(ps::kCutSandstone, x, 5, 1);
        p.place_block(ps::kOrangeTerracotta, x, 5, 2);
        p.place_block(ps::kCutSandstone, x, 5, 3);
        p.place_block(ps::kOrangeTerracotta, x, 6, 1);
        p.place_block(ps::kChiseledSandstone, x, 6, 2);
        p.place_block(ps::kOrangeTerracotta, x, 6, 3);
        p.place_block(ps::kOrangeTerracotta, x, 7, 1);
        p.place_block(ps::kOrangeTerracotta, x, 7, 2);
        p.place_block(ps::kOrangeTerracotta, x, 7, 3);
        p.place_block(ps::kCutSandstone, x, 8, 1);
        p.place_block(ps::kCutSandstone, x, 8, 2);
        p.place_block(ps::kCutSandstone, x, 8, 3);
    }
    for (i32 x = 2; x <= width - 3; x += width - 3 - 2) {
        p.place_block(ps::kCutSandstone, x - 1, 2, 0);
        p.place_block(ps::kOrangeTerracotta, x, 2, 0);
        p.place_block(ps::kCutSandstone, x + 1, 2, 0);
        p.place_block(ps::kCutSandstone, x - 1, 3, 0);
        p.place_block(ps::kOrangeTerracotta, x, 3, 0);
        p.place_block(ps::kCutSandstone, x + 1, 3, 0);
        p.place_block(ps::kOrangeTerracotta, x - 1, 4, 0);
        p.place_block(ps::kChiseledSandstone, x, 4, 0);
        p.place_block(ps::kOrangeTerracotta, x + 1, 4, 0);
        p.place_block(ps::kCutSandstone, x - 1, 5, 0);
        p.place_block(ps::kOrangeTerracotta, x, 5, 0);
        p.place_block(ps::kCutSandstone, x + 1, 5, 0);
        p.place_block(ps::kOrangeTerracotta, x - 1, 6, 0);
        p.place_block(ps::kChiseledSandstone, x, 6, 0);
        p.place_block(ps::kOrangeTerracotta, x + 1, 6, 0);
        p.place_block(ps::kOrangeTerracotta, x - 1, 7, 0);
        p.place_block(ps::kOrangeTerracotta, x, 7, 0);
        p.place_block(ps::kOrangeTerracotta, x + 1, 7, 0);
        p.place_block(ps::kCutSandstone, x - 1, 8, 0);
        p.place_block(ps::kCutSandstone, x, 8, 0);
        p.place_block(ps::kCutSandstone, x + 1, 8, 0);
    }
    p.generate_box(8, 4, 0, 12, 6, 0, ps::kCutSandstone);
    p.place_block(ps::kAir, 8, 6, 0);
    p.place_block(ps::kAir, 12, 6, 0);
    p.place_block(ps::kOrangeTerracotta, 9, 5, 0);
    p.place_block(ps::kChiseledSandstone, 10, 5, 0);
    p.place_block(ps::kOrangeTerracotta, 11, 5, 0);
    p.generate_box(8, -14, 8, 12, -11, 12, ps::kCutSandstone);
    p.generate_box(8, -10, 8, 12, -10, 12, ps::kChiseledSandstone);
    p.generate_box(8, -9, 8, 12, -9, 12, ps::kCutSandstone);
    p.generate_box(8, -8, 8, 12, -1, 12, ps::kSandstone);
    p.generate_box(9, -11, 9, 11, -1, 11, ps::kAir);
    p.place_block(ps::kStonePressurePlate, 10, -11, 10);
    p.generate_box(9, -13, 9, 11, -13, 11, ps::kTnt, ps::kAir, false);
    p.place_block(ps::kAir, 8, -11, 10);
    p.place_block(ps::kAir, 8, -10, 10);
    p.place_block(ps::kChiseledSandstone, 7, -10, 10);
    p.place_block(ps::kCutSandstone, 7, -11, 10);
    p.place_block(ps::kAir, 12, -11, 10);
    p.place_block(ps::kAir, 12, -10, 10);
    p.place_block(ps::kChiseledSandstone, 13, -10, 10);
    p.place_block(ps::kCutSandstone, 13, -11, 10);
    p.place_block(ps::kAir, 10, -11, 8);
    p.place_block(ps::kAir, 10, -10, 8);
    p.place_block(ps::kChiseledSandstone, 10, -10, 7);
    p.place_block(ps::kCutSandstone, 10, -11, 7);
    p.place_block(ps::kAir, 10, -11, 12);
    p.place_block(ps::kAir, 10, -10, 12);
    p.place_block(ps::kChiseledSandstone, 10, -10, 13);
    p.place_block(ps::kCutSandstone, 10, -11, 13);
    // A chest on each side of the pit, each where it lies in the chunk.
    static constexpr i32 kHorizontal[4] = {kNorth, kEast, kSouth, kWest};
    for (const i32 d : kHorizontal)
        create_chest_in(p, 10 + world::kStepX[d] * 2, -11, 10 + world::kStepZ[d] * 2, st::loot::kDesertPyramid);

    // addCellarStairs: the way down, under sand - which of two ways it is blocked, the region's source says.
    const i32 x = 16, y = -4, z = 13;  // (the room's middle)
    const u16 stairs = turned(ps::kSandstoneStairs, st::kCounterclockwise90);
    p.place_block(stairs, 13, -1, 17);
    p.place_block(stairs, 14, -2, 17);
    p.place_block(stairs, 15, -3, 17);
    const bool variant = region.random().next_boolean();
    p.place_block(ps::kSand, x - 4, y + 4, z + 4);
    p.place_block(ps::kSand, x - 3, y + 4, z + 4);
    p.place_block(ps::kSand, x - 2, y + 4, z + 4);
    p.place_block(ps::kSand, x - 1, y + 4, z + 4);
    p.place_block(ps::kSand, x, y + 4, z + 4);
    p.place_block(ps::kSand, x - 2, y + 3, z + 4);
    p.place_block(variant ? ps::kSand : ps::kSandstone, x - 1, y + 3, z + 4);
    p.place_block(variant ? ps::kSandstone : ps::kSand, x, y + 3, z + 4);
    p.place_block(ps::kSand, x - 1, y + 2, z + 4);
    p.place_block(ps::kSandstone, x, y + 2, z + 4);
    p.place_block(ps::kSand, x, y + 1, z + 4);

    // addCellarRoom. Where its sand will lie is only written down (placeSand): which of it is
    // suspicious is decided once the whole piece stands (afterPlace).
    Region::Pos sands[96];
    u32 sand_count = 0;
    const auto sand = [&](i32 sx, i32 sy, i32 sz) { sands[sand_count++] = p.world_pos(sx, sy, sz); };
    const auto sand_box = [&](i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1) {  // placeSandBox
        for (i32 sy = y0; sy <= y1; ++sy)
            for (i32 sx = x0; sx <= x1; ++sx)
                for (i32 sz = z0; sz <= z1; ++sz) sand(sx, sy, sz);
    };
    Region::Pos roof{};
    // placeCollapsedRoof: a roof of sand and sandstone, a block at a time by the region's source -
    // and one place in it, by where the roof is.
    const auto collapsed_roof = [&](i32 x0, i32 y0, i32 z0, i32 x1, i32 z1) {
        for (i32 rx = x0; rx <= x1; ++rx)
            for (i32 rz = z0; rz <= z1; ++rz)
                p.place_block(region.random().next_float() < 0.33f ? ps::kSandstone : ps::kSand, rx, y0, rz);
        const Region::Pos corner = p.world_pos(x0, y0, z0);
        LegacyRandom at = LegacyRandom(region.world().seed()).fork_positional().at(corner.x, corner.y, corner.z);
        const i32 roof_x = at.next_int(x1 - x0 + 1) + x0;
        const i32 roof_z = at.next_int(z1 - z0 + 1) + z0;
        roof = p.world_pos(roof_x, y0, roof_z);
    };
    p.generate_box(x - 3, y + 1, z - 3, x - 3, y + 1, z + 2, ps::kCutSandstone, ps::kCutSandstone, true);
    p.generate_box(x + 3, y + 1, z - 3, x + 3, y + 1, z + 2, ps::kCutSandstone, ps::kCutSandstone, true);
    p.generate_box(x - 3, y + 1, z - 3, x + 3, y + 1, z - 2, ps::kCutSandstone, ps::kCutSandstone, true);
    p.generate_box(x - 3, y + 1, z + 3, x + 3, y + 1, z + 3, ps::kCutSandstone, ps::kCutSandstone, true);
    p.generate_box(x - 3, y + 2, z - 3, x - 3, y + 2, z + 2, ps::kChiseledSandstone, ps::kChiseledSandstone, true);
    p.generate_box(x + 3, y + 2, z - 3, x + 3, y + 2, z + 2, ps::kChiseledSandstone, ps::kChiseledSandstone, true);
    p.generate_box(x - 3, y + 2, z - 3, x + 3, y + 2, z - 2, ps::kChiseledSandstone, ps::kChiseledSandstone, true);
    p.generate_box(x - 3, y + 2, z + 3, x + 3, y + 2, z + 3, ps::kChiseledSandstone, ps::kChiseledSandstone, true);
    p.generate_box(x - 3, -1, z - 3, x - 3, -1, z + 2, ps::kCutSandstone, ps::kCutSandstone, true);
    p.generate_box(x + 3, -1, z - 3, x + 3, -1, z + 2, ps::kCutSandstone, ps::kCutSandstone, true);
    p.generate_box(x - 3, -1, z - 3, x + 3, -1, z - 2, ps::kCutSandstone, ps::kCutSandstone, true);
    p.generate_box(x - 3, -1, z + 3, x + 3, -1, z + 3, ps::kCutSandstone, ps::kCutSandstone, true);
    sand_box(x - 2, y + 1, z - 2, x + 2, y + 3, z + 2);
    collapsed_roof(x - 2, y + 4, z - 2, x + 2, z + 2);
    p.place_block(ps::kBlueTerracotta, x, y, z);
    p.place_block(ps::kOrangeTerracotta, x + 1, y, z - 1);
    p.place_block(ps::kOrangeTerracotta, x + 1, y, z + 1);
    p.place_block(ps::kOrangeTerracotta, x - 1, y, z - 1);
    p.place_block(ps::kOrangeTerracotta, x - 1, y, z + 1);
    p.place_block(ps::kOrangeTerracotta, x + 2, y, z);
    p.place_block(ps::kOrangeTerracotta, x - 2, y, z);
    p.place_block(ps::kOrangeTerracotta, x, y, z + 2);
    p.place_block(ps::kOrangeTerracotta, x, y, z - 2);
    p.place_block(ps::kOrangeTerracotta, x + 3, y, z);
    sand(x + 3, y + 1, z);
    sand(x + 3, y + 2, z);
    p.place_block(ps::kCutSandstone, x + 4, y + 1, z);
    p.place_block(ps::kChiseledSandstone, x + 4, y + 2, z);
    p.place_block(ps::kOrangeTerracotta, x - 3, y, z);
    sand(x - 3, y + 1, z);
    sand(x - 3, y + 2, z);
    p.place_block(ps::kCutSandstone, x - 4, y + 1, z);
    p.place_block(ps::kChiseledSandstone, x - 4, y + 2, z);
    p.place_block(ps::kOrangeTerracotta, x, y, z + 3);
    sand(x, y + 1, z + 3);
    sand(x, y + 2, z + 3);
    p.place_block(ps::kOrangeTerracotta, x, y, z - 3);
    sand(x, y + 1, z - 3);
    sand(x, y + 2, z - 3);
    p.place_block(ps::kCutSandstone, x, y + 1, z - 4);
    p.place_block(ps::kChiseledSandstone, x, -2, z - 4);

    // DesertPyramidStructure.afterPlace: the roof's one place is suspicious sand; of the cellar's sand,
    // five to seven blocks drawn by where the pyramid stands, and the rest is sand.
    const auto suspicious = [&](const Region::Pos& at) {  // placeSuspiciousSand
        if (!p.chunk.contains(at.x, at.y, at.z)) return;
        region.set_block(at.x, at.y, at.z, ps::kSuspiciousSand, 2);
        if (!region.block_entity(at.x, at.y, at.z)) return;
        // BrushableBlockEntity.setLootTable: its seed is where it lies (BlockPos.asLong).
        const i64 seed =
            static_cast<i64>((static_cast<u64>(static_cast<u32>(at.x) & 0x3FFFFFFu) << 38) |
                             (static_cast<u64>(static_cast<u32>(at.z) & 0x3FFFFFFu) << 12) | (static_cast<u32>(at.y) & 0xFFFu));
        base::ByteBuf tag;
        nbt::Writer w(tag);
        w.root(nbt::kCompound);
        w.put_string("LootTable", st::loot::kDesertPyramidArchaeology);
        if (seed != 0) w.put_long("LootTableSeed", seed);
        end_block_entity(w, "minecraft:brushable_block", at);
        region.set_block_entity_tag(at.x, at.y, at.z, {tag.data, tag.len});
    };
    // (SortedArraySet by Vec3i.compareTo: by height, then z, then x - each place once.)
    std::sort(sands, sands + sand_count, [](const Region::Pos& a, const Region::Pos& b) {
        return a.y != b.y ? a.y < b.y : a.z != b.z ? a.z < b.z : a.x < b.x;
    });
    sand_count = static_cast<u32>(
        std::unique(sands, sands + sand_count,
                    [](const Region::Pos& a, const Region::Pos& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }) -
        sands);
    suspicious(roof);
    // (PiecesContainer.calculateBoundingBox().getCenter(): the middle of the piece as it stands.)
    LegacyRandom by_place = LegacyRandom(region.world().seed())
                                .fork_positional()
                                .at(p.box.x0 + (p.box.x1 - p.box.x0 + 1) / 2, p.box.y0 + (p.box.y1 - p.box.y0 + 1) / 2,
                                    p.box.z0 + (p.box.z1 - p.box.z0 + 1) / 2);
    for (u32 i = sand_count; i > 1; --i) std::swap(sands[i - 1], sands[by_place.next_int(static_cast<i32>(i))]);  // Util.shuffle
    i32 to_place = std::min(static_cast<i32>(sand_count), 5 + by_place.next_int(3));
    for (u32 i = 0; i < sand_count; ++i) {
        if (to_place > 0) {
            --to_place;
            suspicious(sands[i]);
        } else if (p.chunk.contains(sands[i].x, sands[i].y, sands[i].z)) {
            region.set_block(sands[i].x, sands[i].y, sands[i].z, ps::kSand, 2);
        }
    }
}

// StructureStart.placeInChunk: the pieces that reach into the chunk, in their order.
void place_start(Region& region, FeatureRandom& random, const References::Of& of) {
    const Piece* pieces = pieces_of(*of.start, of.base);
    for (u32 i = 0; i < of.start->pieces; ++i) {
        const Piece& piece = pieces[i];
        Placing p(region, random, piece);
        if (!piece.box.intersects(p.chunk)) continue;
        switch (static_cast<PieceType>(piece.type)) {
            case PieceType::kBuriedTreasurePiece: place_buried_treasure(p); break;
            case PieceType::kSwamplandHut: place_swamp_hut(p, piece); break;
            case PieceType::kJunglePyramidPiece: place_jungle_temple(p, piece); break;
            case PieceType::kDesertPyramidPiece: {
                world::GenNote key{};
                key.start_x = of.start->cx;
                key.start_z = of.start->cz;
                key.structure = of.start->structure;
                key.piece = static_cast<u16>(i);
                place_desert_pyramid(p, piece, key);
                break;
            }
            default: DCHECK(false); break;
        }
    }
}

}  // namespace

void place_structures(Region& region, FeatureRandom& random, i64 decoration_seed, u32 step, const References& starts) {
    if (starts.list.empty()) return;
    for (u32 at = st::kStepFirst[step]; at < st::kStepFirst[step + 1]; ++at) {
        const u32 structure = st::kStepStructures[at];
        // (A structure's place among those of its step - of every dimension - is its seed.)
        bool seeded = false;
        for (const References::Of& of : starts.list) {
            if (of.start->structure != structure) continue;
            if (!seeded) random.set_feature_seed(decoration_seed, st::kStructures[structure].index, static_cast<i32>(step));
            seeded = true;
            place_start(region, random, of);
        }
    }
}

// ---------------------------------------------------------------------------- what a start saves as

void write_start_tag(nbt::Writer& w, const Start& start, const u8* base) {
    std::string id = "minecraft:";
    id += st::kStructures[start.structure].name;
    w.put_string("id", id);
    w.put_int("ChunkX", start.cx);
    w.put_int("ChunkZ", start.cz);
    w.put_int("references", 0);  // (how many chunks refer to it: none knows of it when it is made)
    w.begin_list("Children", nbt::kCompound, start.pieces);
    const Piece* pieces = pieces_of(start, base);
    for (u32 i = 0; i < start.pieces; ++i) {
        // StructurePiece.createTag
        const Piece& p = pieces[i];
        w.begin_compound();
        w.put_string("id", st::kPieceIds[p.type]);
        const i32 box[6] = {p.box.x0, p.box.y0, p.box.z0, p.box.x1, p.box.y1, p.box.z1};
        w.put_int_array("BB", box);
        w.put_int("O", p.orientation == kNoDirection ? -1 : kData2d[p.orientation]);
        w.put_int("GD", p.gen_depth);
        // addAdditionalSaveData of the class.
        switch (static_cast<PieceType>(p.type)) {
            case PieceType::kSwamplandHut:
                w.put_int("Width", p.own[kWidth]);
                w.put_int("Height", p.own[kHeight]);
                w.put_int("Depth", p.own[kDepth]);
                w.put_int("HPos", p.own[kHeightPosition]);
                w.put_byte("Witch", 0);
                w.put_byte("Cat", 0);
                break;
            case PieceType::kJunglePyramidPiece:
            case PieceType::kDesertPyramidPiece:
                w.put_int("Width", p.own[kWidth]);
                w.put_int("Height", p.own[kHeight]);
                w.put_int("Depth", p.own[kDepth]);
                w.put_int("HPos", p.own[kHeightPosition]);
                for (const char* placed : static_cast<PieceType>(p.type) == PieceType::kJunglePyramidPiece
                                              ? std::initializer_list<const char*>{"placedMainChest", "placedHiddenChest",
                                                                                   "placedTrap1", "placedTrap2"}
                                              : std::initializer_list<const char*>{"hasPlacedChest0", "hasPlacedChest1",
                                                                                   "hasPlacedChest2", "hasPlacedChest3"})
                    w.put_byte(placed, 0);
                break;
            default: break;
        }
        w.end_compound();
    }
    w.end_compound();
}

}  // namespace worldgen
