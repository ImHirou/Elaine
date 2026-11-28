// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/pieces.hpp"

#include <algorithm>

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
            default: break;
        }
        w.end_compound();
    }
    w.end_compound();
}

}  // namespace worldgen
