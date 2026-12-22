// SPDX-License-Identifier: GPL-3.0-or-later
// Strongholds (StrongholdStructure and StrongholdPieces of the 26.3 jar): stairs down from a place
// two blocks into the chunk, a crossing after them, and from every door of every piece another one -
// drawn by weight among the kinds that may still come, where its box meets no piece and is not too
// low - until nothing is left to go on from. One with no portal room is thrown away and made again
// from the next seed.
//
// The pieces of a start are in the order they were made. A piece's doors are continued in an order
// of their own: of all the pieces that wait, one drawn at random is next.
#include <cstdlib>
#include <cstring>

#include "worldgen/placing.hpp"

namespace worldgen {

namespace {

// Piece::own: the door it is entered by (StrongholdPiece.SmallDoorType), then what its class keeps.
enum : u32 { kDoor, kOwn };
enum : i32 { kOpening, kWoodDoor, kGrates, kIronDoor };
constexpr std::string_view kDoorNames[4] = {"OPENING", "WOOD_DOOR", "GRATES", "IRON_DOOR"};
enum : u32 { kSteps = kOwn };                                      // a filler corridor
enum : u32 { kLeftLow = kOwn, kLeftHigh, kRightLow, kRightHigh };  // a five-way crossing
enum : u32 { kTall = kOwn };                                       // a library
enum : u32 { kRoomType = kOwn };                                   // a room crossing
enum : u32 { kSource = kOwn };                                     // stairs down
enum : u32 { kLeft = kOwn, kRight };                               // a straight corridor

// StrongholdPieces.STRONGHOLD_PIECE_WEIGHTS: a kind, its weight, how many of it there may be (0: any
// number), and how deep in the stronghold it begins to come (PieceWeight.doPlace of the library and
// of the portal room).
struct Weight {
    PieceType type;
    i32 weight, max, deeper_than;
};
constexpr Weight kWeights[11] = {
    {PieceType::kStrongholdStraight, 40, 0, 0},     {PieceType::kStrongholdPrisonHall, 5, 5, 0},
    {PieceType::kStrongholdLeftTurn, 20, 0, 0},     {PieceType::kStrongholdRightTurn, 20, 0, 0},
    {PieceType::kStrongholdRoomCrossing, 10, 6, 0}, {PieceType::kStrongholdStraightStairsDown, 5, 5, 0},
    {PieceType::kStrongholdStairsDown, 5, 5, 0},    {PieceType::kStrongholdFiveCrossing, 5, 4, 0},
    {PieceType::kStrongholdChestCorridor, 5, 4, 0}, {PieceType::kStrongholdLibrary, 10, 2, 4},
    {PieceType::kStrongholdPortalRoom, 20, 1, 5},
};
constexpr i32 kFiveCrossing = 7;  // (of kWeights)

// ---------------------------------------------------------------------------- how it starts

struct Building {
    StartRandom& random;
    PieceList list;
    std::vector<u32> pending;  // StartPiece.pendingChildren
    std::vector<i32> current;  // StrongholdPieces.currentPieces: rows of kWeights
    i32 placed[11] = {};       // PieceWeight.placeCount
    i32 imposed = -1;          // imposedPiece
    i32 previous = -1;         // StartPiece.previousPiece
    i32 total_weight = 0;
    bool portal_room = false;  // StartPiece.portalRoomPiece
};

// BoundingBox.orientBox
Box orient_box(i32 x, i32 y, i32 z, i32 off_x, i32 off_y, i32 off_z, i32 width, i32 height, i32 depth, i32 direction) {
    switch (direction) {
        default: return {x + off_x, y + off_y, z + off_z, x + width - 1 + off_x, y + height - 1 + off_y, z + depth - 1 + off_z};
        case kNorth:
            return {x + off_x, y + off_y, z - depth + 1 + off_z, x + width - 1 + off_x, y + height - 1 + off_y, z + off_z};
        case kWest:
            return {x - depth + 1 + off_z, y + off_y, z + off_x, x + off_z, y + height - 1 + off_y, z + width - 1 + off_x};
        case kEast:
            return {x + off_z, y + off_y, z + off_x, x + depth - 1 + off_z, y + height - 1 + off_y, z + width - 1 + off_x};
    }
}

// StrongholdPiece.randomSmallDoor
i32 random_door(StartRandom& random) {
    switch (random.next_int(5)) {
        case 2: return kWoodDoor;
        case 3: return kGrates;
        case 4: return kIronDoor;
        default: return kOpening;
    }
}

// StrongholdPieces.findAndCreatePieceFactory: a piece of the kind at a door, if there is room for
// it (createPiece of its class, and what its constructor draws). False: there is none.
bool create_piece(Building& b, PieceType type, i32 x, i32 y, i32 z, i32 direction, i32 depth, Piece& out) {
    StartRandom& random = b.random;
    const auto fits = [&](const Box& box) { return box.y0 > 10 && !b.list.collides(box); };  // (isOkBox, findCollisionPiece)
    Piece p{};
    p.type = static_cast<u8>(type);
    p.orientation = static_cast<i8>(direction);
    p.gen_depth = depth;
    const auto box = [&](i32 off_x, i32 off_y, i32 width, i32 height, i32 length) {
        p.box = orient_box(x, y, z, off_x, off_y, 0, width, height, length, direction);
        return fits(p.box);
    };
    switch (type) {
        case PieceType::kStrongholdStraight:
            if (!box(-1, -1, 5, 5, 7)) return false;
            p.own[kDoor] = random_door(random);
            p.own[kLeft] = random.next_int(2) == 0;
            p.own[kRight] = random.next_int(2) == 0;
            break;
        case PieceType::kStrongholdPrisonHall:
            if (!box(-1, -1, 9, 5, 11)) return false;
            p.own[kDoor] = random_door(random);
            break;
        case PieceType::kStrongholdLeftTurn:
        case PieceType::kStrongholdRightTurn:
            if (!box(-1, -1, 5, 5, 5)) return false;
            p.own[kDoor] = random_door(random);
            break;
        case PieceType::kStrongholdRoomCrossing:
            if (!box(-4, -1, 11, 7, 11)) return false;
            p.own[kDoor] = random_door(random);
            p.own[kRoomType] = random.next_int(5);
            break;
        case PieceType::kStrongholdStraightStairsDown:
            if (!box(-1, -7, 5, 11, 8)) return false;
            p.own[kDoor] = random_door(random);
            break;
        case PieceType::kStrongholdStairsDown:
            if (!box(-1, -7, 5, 11, 5)) return false;
            p.own[kDoor] = random_door(random);
            break;
        case PieceType::kStrongholdFiveCrossing:
            if (!box(-4, -3, 10, 9, 11)) return false;
            p.own[kDoor] = random_door(random);
            p.own[kLeftLow] = random.next_boolean();
            p.own[kLeftHigh] = random.next_boolean();
            p.own[kRightLow] = random.next_boolean();
            p.own[kRightHigh] = random.next_int(3) > 0;
            break;
        case PieceType::kStrongholdChestCorridor:
            if (!box(-1, -1, 5, 5, 7)) return false;
            p.own[kDoor] = random_door(random);
            break;
        case PieceType::kStrongholdLibrary:
            // A tall one where there is room for it, a low one where there is for that.
            if (!box(-4, -1, 14, 11, 15) && !box(-4, -1, 14, 6, 15)) return false;
            p.own[kDoor] = random_door(random);
            p.own[kTall] = p.box.y1 - p.box.y0 + 1 > 6;
            break;
        case PieceType::kStrongholdPortalRoom:
            if (!box(-4, -1, 11, 8, 16)) return false;
            break;
        default: return false;
    }
    out = p;
    return true;
}

// StrongholdPieces.generatePieceFromSmallDoor: the piece the stronghold must have next, or one
// drawn by weight - five draws at most; a kind that may not come yet, or that came last, ends a
// draw, one there is no room for hands the draw on to the kinds after it - or, where nothing came
// of that, a corridor that fills the gap to the piece in the way.
bool piece_from_door(Building& b, i32 x, i32 y, i32 z, i32 direction, i32 depth, Piece& out) {
    // updatePieceWeight
    bool any = false;
    b.total_weight = 0;
    for (const i32 row : b.current) {
        if (kWeights[row].max > 0 && b.placed[row] < kWeights[row].max) any = true;
        b.total_weight += kWeights[row].weight;
    }
    if (!any) return false;
    if (b.imposed >= 0) {
        const i32 row = b.imposed;
        b.imposed = -1;
        if (create_piece(b, kWeights[row].type, x, y, z, direction, depth, out)) return true;
    }
    for (i32 attempt = 0; attempt < 5; ++attempt) {
        i32 selection = b.random.next_int(b.total_weight);
        for (usize i = 0; i < b.current.size(); ++i) {
            const i32 row = b.current[i];
            const Weight& w = kWeights[row];
            selection -= w.weight;
            if (selection >= 0) continue;
            const bool may = (w.max == 0 || b.placed[row] < w.max) && depth > w.deeper_than;  // PieceWeight.doPlace
            if (!may || row == b.previous) break;
            if (!create_piece(b, w.type, x, y, z, direction, depth, out)) continue;
            ++b.placed[row];
            b.previous = row;
            if (!(w.max == 0 || b.placed[row] < w.max)) b.current.erase(b.current.begin() + static_cast<std::ptrdiff_t>(i));
            return true;
        }
    }
    // FillerCorridor.findPieceBox: up to the piece that is in the way, if that stands on the same floor.
    const Box probe = orient_box(x, y, z, -1, -1, 0, 5, 5, 4, direction);
    const Piece* in_the_way = nullptr;
    for (const Piece& piece : b.list.pieces)
        if (piece.box.intersects(probe)) {
            in_the_way = &piece;
            break;
        }
    if (!in_the_way || in_the_way->box.y0 != probe.y0) return false;
    for (i32 length = 2; length >= 1; --length) {
        if (in_the_way->box.intersects(orient_box(x, y, z, -1, -1, 0, 5, 5, length, direction))) continue;
        const Box box = orient_box(x, y, z, -1, -1, 0, 5, 5, length + 1, direction);
        if (box.y0 <= 1) return false;
        Piece p{};
        p.type = static_cast<u8>(PieceType::kStrongholdFillerCorridor);
        p.orientation = static_cast<i8>(direction);
        p.gen_depth = depth;
        p.box = box;
        p.own[kDoor] = kOpening;
        p.own[kSteps] = direction == kNorth || direction == kSouth ? box.z1 - box.z0 + 1 : box.x1 - box.x0 + 1;
        out = p;
        return true;
    }
    return false;
}

// StrongholdPieces.generateAndAddPiece
void generate_and_add(Building& b, i32 x, i32 y, i32 z, i32 direction, i32 depth) {
    if (depth > 50) return;
    const Box& start = b.list.pieces[0].box;
    if (std::abs(x - start.x0) > 112 || std::abs(z - start.z0) > 112) return;
    Piece made;
    if (!piece_from_door(b, x, y, z, direction, depth + 1, made)) return;
    b.pending.push_back(static_cast<u32>(b.list.pieces.size()));
    b.list.pieces.push_back(made);
}

// addChildren of a piece's class. (The list grows under it: the piece is a copy.)
void add_children(Building& b, const Piece piece) {
    const Box& box = piece.box;
    const i32 orientation = piece.orientation, depth = piece.gen_depth;
    // StrongholdPiece.generateSmallDoorChildForward, ...Left, ...Right
    const auto forward = [&](i32 x_off, i32 y_off) {
        switch (orientation) {
            case kNorth: return generate_and_add(b, box.x0 + x_off, box.y0 + y_off, box.z0 - 1, orientation, depth);
            case kSouth: return generate_and_add(b, box.x0 + x_off, box.y0 + y_off, box.z1 + 1, orientation, depth);
            case kWest: return generate_and_add(b, box.x0 - 1, box.y0 + y_off, box.z0 + x_off, orientation, depth);
            case kEast: return generate_and_add(b, box.x1 + 1, box.y0 + y_off, box.z0 + x_off, orientation, depth);
            default: return;
        }
    };
    const auto left = [&](i32 y_off, i32 z_off) {
        if (orientation == kNorth || orientation == kSouth)
            generate_and_add(b, box.x0 - 1, box.y0 + y_off, box.z0 + z_off, kWest, depth);
        else
            generate_and_add(b, box.x0 + z_off, box.y0 + y_off, box.z0 - 1, kNorth, depth);
    };
    const auto right = [&](i32 y_off, i32 z_off) {
        if (orientation == kNorth || orientation == kSouth)
            generate_and_add(b, box.x1 + 1, box.y0 + y_off, box.z0 + z_off, kEast, depth);
        else
            generate_and_add(b, box.x0 + z_off, box.y0 + y_off, box.z1 + 1, kSouth, depth);
    };
    const bool north_or_east = orientation == kNorth || orientation == kEast;
    switch (static_cast<PieceType>(piece.type)) {
        case PieceType::kStrongholdStart:
        case PieceType::kStrongholdStairsDown:
            if (piece.own[kSource]) b.imposed = kFiveCrossing;
            forward(1, 1);
            break;
        case PieceType::kStrongholdStraight:
            forward(1, 1);
            if (piece.own[kLeft]) left(1, 2);
            if (piece.own[kRight]) right(1, 2);
            break;
        case PieceType::kStrongholdPrisonHall:
        case PieceType::kStrongholdStraightStairsDown:
        case PieceType::kStrongholdChestCorridor: forward(1, 1); break;
        case PieceType::kStrongholdLeftTurn: north_or_east ? left(1, 1) : right(1, 1); break;
        case PieceType::kStrongholdRightTurn: north_or_east ? right(1, 1) : left(1, 1); break;
        case PieceType::kStrongholdRoomCrossing:
            forward(4, 1);
            left(1, 4);
            right(1, 4);
            break;
        case PieceType::kStrongholdFiveCrossing: {
            i32 a = 3, c = 5;
            if (orientation == kWest || orientation == kNorth) a = 8 - a, c = 8 - c;
            forward(5, 1);
            if (piece.own[kLeftLow]) left(a, 1);
            if (piece.own[kLeftHigh]) left(c, 7);
            if (piece.own[kRightLow]) right(a, 1);
            if (piece.own[kRightHigh]) right(c, 7);
            break;
        }
        case PieceType::kStrongholdPortalRoom: b.portal_room = true; break;
        default: break;
    }
}

}  // namespace

// StrongholdStructure.findGenerationPoint and generatePieces.
bool start_stronghold(StartContext& ctx, u32 structure, StartRandom& random) {
    // (Structure.findValidGenerationPoint: the biome at the chunk's corner, at the height of nothing.)
    if (!valid_biome(ctx, ctx.placements.biomes(structure), ctx.cx * 16, 0, ctx.cz * 16)) return false;
    Building b{random, {}, {}, {}};
    for (i64 tries = 0;; ++tries) {  // (the first from the world's seed itself, the next from one more)
        b.list.pieces.clear();
        b.pending.clear();
        random.set_large_feature_seed(static_cast<i64>(static_cast<u64>(ctx.world.seed()) + static_cast<u64>(tries)), ctx.cx,
                                      ctx.cz);
        // StrongholdPieces.resetPieces
        b.current.clear();
        for (i32 row = 0; row < 11; ++row) b.current.push_back(row), b.placed[row] = 0;
        b.imposed = -1;
        b.previous = -1;
        b.portal_room = false;
        // StartPiece: stairs down, turned some way (StructurePiece.makeBoundingBox: five by five either way).
        Piece start{};
        start.type = static_cast<u8>(PieceType::kStrongholdStart);
        start.orientation = static_cast<i8>(random_direction(random));
        const i32 west = ctx.cx * 16 + 2, north = ctx.cz * 16 + 2;
        start.box = {west, 64, north, west + 4, 74, north + 4};
        start.own[kDoor] = kOpening;
        start.own[kSource] = 1;
        b.list.pieces.push_back(start);
        add_children(b, start);
        while (!b.pending.empty()) {
            const usize at = static_cast<usize>(random.next_int(static_cast<i32>(b.pending.size())));
            const u32 next = b.pending[at];
            b.pending.erase(b.pending.begin() + static_cast<std::ptrdiff_t>(at));
            add_children(b, b.list.pieces[next]);
        }
        // StructurePiecesBuilder.moveBelowSeaLevel, ten blocks under the sea.
        const Box around = b.list.box();
        const i32 max_y = ctx.world.sea_level() - 10;
        i32 top = (around.y1 - around.y0 + 1) + ctx.world.min_y() + 1;
        if (top < max_y) top += random.next_int(max_y - top);
        const i32 dy = top - around.y1;
        for (Piece& piece : b.list.pieces) piece.box.y0 += dy, piece.box.y1 += dy;
        if (b.portal_room) break;
    }
    const std::vector<Piece>& pieces = b.list.pieces;
    // (Structure.adjustBoundingBox: the terrain gives way to a stronghold, twelve blocks around it.)
    ctx.out.add(ctx.cx, ctx.cz, structure, static_cast<u32>(pieces.size()), b.list.box().inflated(12), pieces.data(),
                pieces.size() * sizeof(Piece));
    return true;
}

// ---------------------------------------------------------------------------- placing

namespace {

// StructurePiece.generateBox with StrongholdPieces.SMOOTH_STONE_SELECTOR: stone bricks on the faces
// of the box - cracked, mossy or infested ones by a draw a block - and cave air within. Where air
// is left alone, a block of air - and one outside the chunk is taken for air - draws nothing.
void stone_box(Placing& p, i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1, bool skip_air) {
    for (i32 y = y0; y <= y1; ++y)
        for (i32 x = x0; x <= x1; ++x)
            for (i32 z = z0; z <= z1; ++z) {
                if (skip_air && world::is_air(p.get_block(x, y, z))) continue;
                u16 state = ps::kCaveAir;
                if (y == y0 || y == y1 || x == x0 || x == x1 || z == z0 || z == z1) {
                    const float selection = p.random.next_float();
                    state = selection < 0.2f    ? ps::kCrackedStoneBricks
                            : selection < 0.5f  ? ps::kMossyStoneBricks
                            : selection < 0.55f ? ps::kInfestedStoneBricks
                                                : ps::kStoneBricks;
                }
                p.place_block(state, x, y, z);
            }
}

void cave_air(Placing& p, i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1) {
    p.generate_box(x0, y0, z0, x1, y1, z1, ps::kCaveAir);
}

// StrongholdPiece.generateSmallDoor
void small_door(Placing& p, i32 door, i32 x, i32 y, i32 z) {
    const auto frame = [&] {
        for (const auto& [dx, dy] : {std::pair{0, 0}, {0, 1}, {0, 2}, {1, 2}, {2, 2}, {2, 1}, {2, 0}})
            p.place_block(ps::kStoneBricks, x + dx, y + dy, z);
    };
    switch (door) {
        case kOpening: cave_air(p, x, y, z, x + 2, y + 2, z); break;
        case kWoodDoor:
            frame();
            p.place_block(ps::kOakDoor, x + 1, y, z);
            p.place_block(ps::kOakDoorUpper, x + 1, y + 1, z);
            break;
        case kGrates:
            p.place_block(ps::kCaveAir, x + 1, y, z);
            p.place_block(ps::kCaveAir, x + 1, y + 1, z);
            p.place_block(ps::kIronBarsWest, x, y, z);
            p.place_block(ps::kIronBarsWest, x, y + 1, z);
            p.place_block(ps::kIronBarsWestEast, x, y + 2, z);
            p.place_block(ps::kIronBarsWestEast, x + 1, y + 2, z);
            p.place_block(ps::kIronBarsWestEast, x + 2, y + 2, z);
            p.place_block(ps::kIronBarsEast, x + 2, y + 1, z);
            p.place_block(ps::kIronBarsEast, x + 2, y, z);
            break;
        case kIronDoor:
            frame();
            p.place_block(ps::kIronDoor, x + 1, y, z);
            p.place_block(ps::kIronDoorUpper, x + 1, y + 1, z);
            p.place_block(ps::kStoneButtonFacingNorth, x + 2, y + 1, z + 1);
            p.place_block(ps::kStoneButtonFacingSouth, x + 2, y + 1, z - 1);
            break;
        default: break;
    }
}

void place_chest_corridor(Placing& p, i32 door) {
    stone_box(p, 0, 0, 0, 4, 4, 6, true);
    small_door(p, door, 1, 1, 0);
    small_door(p, kOpening, 1, 1, 6);
    p.generate_box(3, 1, 2, 3, 1, 4, ps::kStoneBricks);
    p.place_block(ps::kStoneBrickSlab, 3, 1, 1);
    p.place_block(ps::kStoneBrickSlab, 3, 1, 5);
    p.place_block(ps::kStoneBrickSlab, 3, 2, 2);
    p.place_block(ps::kStoneBrickSlab, 3, 2, 4);
    for (i32 z = 2; z <= 4; ++z) p.place_block(ps::kStoneBrickSlab, 2, 1, z);
    // (hasPlacedChest: the chest's block lies in one chunk, which is decorated once.)
    create_chest_in(p, 3, 2, 3, st::loot::kStrongholdCorridor);
}

void place_filler_corridor(Placing& p, i32 steps) {
    for (i32 i = 0; i < steps; ++i) {
        for (i32 x = 0; x <= 4; ++x) p.place_block(ps::kStoneBricks, x, 0, i);
        for (i32 y = 1; y <= 3; ++y) {
            p.place_block(ps::kStoneBricks, 0, y, i);
            p.place_block(ps::kCaveAir, 1, y, i);
            p.place_block(ps::kCaveAir, 2, y, i);
            p.place_block(ps::kCaveAir, 3, y, i);
            p.place_block(ps::kStoneBricks, 4, y, i);
        }
        for (i32 x = 0; x <= 4; ++x) p.place_block(ps::kStoneBricks, x, 4, i);
    }
}

void place_five_crossing(Placing& p, const Piece& piece) {
    stone_box(p, 0, 0, 0, 9, 8, 10, true);
    small_door(p, piece.own[kDoor], 4, 3, 0);
    if (piece.own[kLeftLow]) cave_air(p, 0, 3, 1, 0, 5, 3);
    if (piece.own[kRightLow]) cave_air(p, 9, 3, 1, 9, 5, 3);
    if (piece.own[kLeftHigh]) cave_air(p, 0, 5, 7, 0, 7, 9);
    if (piece.own[kRightHigh]) cave_air(p, 9, 5, 7, 9, 7, 9);
    cave_air(p, 5, 1, 10, 7, 3, 10);
    stone_box(p, 1, 2, 1, 8, 2, 6, false);
    stone_box(p, 4, 1, 5, 4, 4, 9, false);
    stone_box(p, 8, 1, 5, 8, 4, 9, false);
    stone_box(p, 1, 4, 7, 3, 4, 9, false);
    stone_box(p, 1, 3, 5, 3, 3, 6, false);
    p.generate_box(1, 3, 4, 3, 3, 4, ps::kSmoothStoneSlab);
    p.generate_box(1, 4, 6, 3, 4, 6, ps::kSmoothStoneSlab);
    stone_box(p, 5, 1, 7, 7, 1, 8, false);
    p.generate_box(5, 1, 9, 7, 1, 9, ps::kSmoothStoneSlab);
    p.generate_box(5, 2, 7, 7, 2, 7, ps::kSmoothStoneSlab);
    p.generate_box(4, 5, 7, 4, 5, 9, ps::kSmoothStoneSlab);
    p.generate_box(8, 5, 7, 8, 5, 9, ps::kSmoothStoneSlab);
    p.generate_box(5, 5, 7, 7, 5, 9, ps::kSmoothStoneSlabDouble);
    p.place_block(ps::kWallTorchFacingSouth, 6, 5, 6);
}

// LeftTurn.postProcess, RightTurn.postProcess: the opening on the side it turns to.
void place_turn(Placing& p, const Piece& piece, bool left) {
    stone_box(p, 0, 0, 0, 4, 4, 4, true);
    small_door(p, piece.own[kDoor], 1, 1, 0);
    const bool north_or_east = piece.orientation == kNorth || piece.orientation == kEast;
    if (north_or_east == left)
        cave_air(p, 0, 1, 1, 0, 3, 3);
    else
        cave_air(p, 4, 1, 1, 4, 3, 3);
}

void place_library(Placing& p, const Piece& piece) {
    const bool tall = piece.own[kTall] != 0;
    stone_box(p, 0, 0, 0, 13, (tall ? 11 : 6) - 1, 14, true);
    small_door(p, piece.own[kDoor], 4, 1, 0);
    p.generate_maybe_box(0.07f, 2, 1, 1, 11, 4, 13, ps::kCobweb, ps::kCobweb, false, false);
    for (i32 d = 1; d <= 13; ++d) {
        if ((d - 1) % 4 == 0) {
            p.generate_box(1, 1, d, 1, 4, d, ps::kOakPlanks);
            p.generate_box(12, 1, d, 12, 4, d, ps::kOakPlanks);
            p.place_block(ps::kWallTorchFacingEast, 2, 3, d);
            p.place_block(ps::kWallTorchFacingWest, 11, 3, d);
            if (tall) {
                p.generate_box(1, 6, d, 1, 9, d, ps::kOakPlanks);
                p.generate_box(12, 6, d, 12, 9, d, ps::kOakPlanks);
            }
        } else {
            p.generate_box(1, 1, d, 1, 4, d, ps::kBookshelf);
            p.generate_box(12, 1, d, 12, 4, d, ps::kBookshelf);
            if (tall) {
                p.generate_box(1, 6, d, 1, 9, d, ps::kBookshelf);
                p.generate_box(12, 6, d, 12, 9, d, ps::kBookshelf);
            }
        }
    }
    for (i32 d = 3; d < 12; d += 2) {
        p.generate_box(3, 1, d, 4, 3, d, ps::kBookshelf);
        p.generate_box(6, 1, d, 7, 3, d, ps::kBookshelf);
        p.generate_box(9, 1, d, 10, 3, d, ps::kBookshelf);
    }
    if (tall) {
        p.generate_box(1, 5, 1, 3, 5, 13, ps::kOakPlanks);
        p.generate_box(10, 5, 1, 12, 5, 13, ps::kOakPlanks);
        p.generate_box(4, 5, 1, 9, 5, 2, ps::kOakPlanks);
        p.generate_box(4, 5, 12, 9, 5, 13, ps::kOakPlanks);
        p.place_block(ps::kOakPlanks, 9, 5, 11);
        p.place_block(ps::kOakPlanks, 8, 5, 11);
        p.place_block(ps::kOakPlanks, 9, 5, 10);
        p.generate_box(3, 6, 3, 3, 6, 11, ps::kOakFenceNorthSouth);
        p.generate_box(10, 6, 3, 10, 6, 9, ps::kOakFenceNorthSouth);
        p.generate_box(4, 6, 2, 9, 6, 2, ps::kOakFenceWestEast);
        p.generate_box(4, 6, 12, 7, 6, 12, ps::kOakFenceWestEast);
        p.place_block(ps::kOakFenceNorthEast, 3, 6, 2);
        p.place_block(ps::kOakFenceSouthEast, 3, 6, 12);
        p.place_block(ps::kOakFenceNorthWest, 10, 6, 2);
        for (i32 i = 0; i <= 2; ++i) {
            p.place_block(ps::kOakFenceSouthWest, 8 + i, 6, 12 - i);
            if (i != 2) p.place_block(ps::kOakFenceNorthEast, 8 + i, 6, 11 - i);
        }
        for (i32 y = 1; y <= 7; ++y) p.place_block(ps::kLadderFacingSouth, 10, y, 13);
        // The lamp that hangs from the ceiling.
        p.place_block(ps::kOakFenceEastTrue, 6, 9, 7);
        p.place_block(ps::kOakFenceWestTrue, 7, 9, 7);
        p.place_block(ps::kOakFenceEastTrue, 6, 8, 7);
        p.place_block(ps::kOakFenceWestTrue, 7, 8, 7);
        p.place_block(ps::kOakFenceAll, 6, 7, 7);
        p.place_block(ps::kOakFenceAll, 7, 7, 7);
        p.place_block(ps::kOakFenceEastTrue, 5, 7, 7);
        p.place_block(ps::kOakFenceWestTrue, 8, 7, 7);
        p.place_block(ps::kOakFenceNorthEast, 6, 7, 6);
        p.place_block(ps::kOakFenceSouthEast, 6, 7, 8);
        p.place_block(ps::kOakFenceNorthWest, 7, 7, 6);
        p.place_block(ps::kOakFenceSouthWest, 7, 7, 8);
        p.place_block(ps::kTorch, 5, 8, 7);
        p.place_block(ps::kTorch, 8, 8, 7);
        p.place_block(ps::kTorch, 6, 8, 6);
        p.place_block(ps::kTorch, 6, 8, 8);
        p.place_block(ps::kTorch, 7, 8, 6);
        p.place_block(ps::kTorch, 7, 8, 8);
    }
    create_chest_in(p, 3, 3, 5, st::loot::kStrongholdLibrary);
    if (tall) {
        p.place_block(ps::kCaveAir, 12, 9, 1);
        create_chest_in(p, 12, 8, 1, st::loot::kStrongholdLibrary);
    }
}

void place_portal_room(Placing& p) {
    stone_box(p, 0, 0, 0, 10, 7, 15, false);
    small_door(p, kGrates, 4, 1, 0);
    stone_box(p, 1, 6, 1, 1, 6, 14, false);
    stone_box(p, 9, 6, 1, 9, 6, 14, false);
    stone_box(p, 2, 6, 1, 8, 6, 2, false);
    stone_box(p, 2, 6, 14, 8, 6, 14, false);
    stone_box(p, 1, 1, 1, 2, 1, 4, false);
    stone_box(p, 8, 1, 1, 9, 1, 4, false);
    p.generate_box(1, 1, 1, 1, 1, 3, ps::kLava);
    p.generate_box(9, 1, 1, 9, 1, 3, ps::kLava);
    stone_box(p, 3, 1, 8, 7, 1, 12, false);
    p.generate_box(4, 1, 9, 6, 1, 11, ps::kLava);
    for (i32 z = 3; z < 14; z += 2) {
        p.generate_box(0, 3, z, 0, 4, z, ps::kIronBarsNorthSouth);
        p.generate_box(10, 3, z, 10, 4, z, ps::kIronBarsNorthSouth);
    }
    for (i32 x = 2; x < 9; x += 2) p.generate_box(x, 3, 15, x, 4, 15, ps::kIronBarsWestEast);
    stone_box(p, 4, 1, 5, 6, 1, 7, false);
    stone_box(p, 4, 2, 6, 6, 2, 7, false);
    stone_box(p, 4, 3, 7, 6, 3, 7, false);
    for (i32 x = 4; x <= 6; ++x) {
        p.place_block(ps::kStoneBrickStairsFacingNorth, x, 1, 4);
        p.place_block(ps::kStoneBrickStairsFacingNorth, x, 2, 5);
        p.place_block(ps::kStoneBrickStairsFacingNorth, x, 3, 6);
    }
    // The frame, each block with an eye one time in ten - drawn anew in every chunk the room lies
    // in - and the portal itself where all twelve have theirs.
    bool eyes[12];
    bool all = true;
    for (bool& eye : eyes) {
        eye = p.random.next_float() > 0.9f;
        all = all && eye;
    }
    const auto frame = [&](u16 without, u16 with, i32 eye, i32 x, i32 z) { p.place_block(eyes[eye] ? with : without, x, 3, z); };
    frame(ps::kEndPortalFrameNorth, ps::kEndPortalFrameNorthEye, 0, 4, 8);
    frame(ps::kEndPortalFrameNorth, ps::kEndPortalFrameNorthEye, 1, 5, 8);
    frame(ps::kEndPortalFrameNorth, ps::kEndPortalFrameNorthEye, 2, 6, 8);
    frame(ps::kEndPortalFrameSouth, ps::kEndPortalFrameSouthEye, 3, 4, 12);
    frame(ps::kEndPortalFrameSouth, ps::kEndPortalFrameSouthEye, 4, 5, 12);
    frame(ps::kEndPortalFrameSouth, ps::kEndPortalFrameSouthEye, 5, 6, 12);
    frame(ps::kEndPortalFrameEast, ps::kEndPortalFrameEastEye, 6, 3, 9);
    frame(ps::kEndPortalFrameEast, ps::kEndPortalFrameEastEye, 7, 3, 10);
    frame(ps::kEndPortalFrameEast, ps::kEndPortalFrameEastEye, 8, 3, 11);
    frame(ps::kEndPortalFrameWest, ps::kEndPortalFrameWestEye, 9, 7, 9);
    frame(ps::kEndPortalFrameWest, ps::kEndPortalFrameWestEye, 10, 7, 10);
    frame(ps::kEndPortalFrameWest, ps::kEndPortalFrameWestEye, 11, 7, 11);
    if (all)
        for (i32 z = 9; z <= 11; ++z)
            for (i32 x = 4; x <= 6; ++x) p.place_block(ps::kEndPortal, x, 3, z);
    // (hasPlacedSpawner: the spawner's block lies in one chunk.)
    const Region::Pos at = p.world_pos(5, 3, 6);
    if (!p.chunk.contains(at.x, at.y, at.z)) return;
    p.region.set_block(at.x, at.y, at.z, ps::kSpawner, 2);
    set_spawner(p.region, at, "minecraft:silverfish");
}

void place_prison_hall(Placing& p, i32 door) {
    stone_box(p, 0, 0, 0, 8, 4, 10, true);
    small_door(p, door, 1, 1, 0);
    cave_air(p, 1, 1, 10, 3, 3, 10);
    stone_box(p, 4, 1, 1, 4, 3, 1, false);
    stone_box(p, 4, 1, 3, 4, 3, 3, false);
    stone_box(p, 4, 1, 7, 4, 3, 7, false);
    stone_box(p, 4, 1, 9, 4, 3, 9, false);
    for (i32 y = 1; y <= 3; ++y) {
        p.place_block(ps::kIronBarsNorthSouth, 4, y, 4);
        p.place_block(ps::kIronBarsNorthSouthEast, 4, y, 5);
        p.place_block(ps::kIronBarsNorthSouth, 4, y, 6);
        p.place_block(ps::kIronBarsWestEast, 5, y, 5);
        p.place_block(ps::kIronBarsWestEast, 6, y, 5);
        p.place_block(ps::kIronBarsWestEast, 7, y, 5);
    }
    p.place_block(ps::kIronBarsNorthSouth, 4, 3, 2);
    p.place_block(ps::kIronBarsNorthSouth, 4, 3, 8);
    p.place_block(ps::kIronDoorFacingWest, 4, 1, 2);
    p.place_block(ps::kIronDoorFacingWestUpper, 4, 2, 2);
    p.place_block(ps::kIronDoorFacingWest, 4, 1, 8);
    p.place_block(ps::kIronDoorFacingWestUpper, 4, 2, 8);
}

void place_room_crossing(Placing& p, const Piece& piece) {
    stone_box(p, 0, 0, 0, 10, 6, 10, true);
    small_door(p, piece.own[kDoor], 4, 1, 0);
    cave_air(p, 4, 1, 10, 6, 3, 10);
    cave_air(p, 0, 1, 4, 0, 3, 6);
    cave_air(p, 10, 1, 4, 10, 3, 6);
    switch (piece.own[kRoomType]) {
        case 0:  // a pillar with torches
            p.place_block(ps::kStoneBricks, 5, 1, 5);
            p.place_block(ps::kStoneBricks, 5, 2, 5);
            p.place_block(ps::kStoneBricks, 5, 3, 5);
            p.place_block(ps::kWallTorchFacingWest, 4, 3, 5);
            p.place_block(ps::kWallTorchFacingEast, 6, 3, 5);
            p.place_block(ps::kWallTorchFacingSouth, 5, 3, 4);
            p.place_block(ps::kWallTorchFacingNorth, 5, 3, 6);
            p.place_block(ps::kSmoothStoneSlab, 4, 1, 4);
            p.place_block(ps::kSmoothStoneSlab, 4, 1, 5);
            p.place_block(ps::kSmoothStoneSlab, 4, 1, 6);
            p.place_block(ps::kSmoothStoneSlab, 6, 1, 4);
            p.place_block(ps::kSmoothStoneSlab, 6, 1, 5);
            p.place_block(ps::kSmoothStoneSlab, 6, 1, 6);
            p.place_block(ps::kSmoothStoneSlab, 5, 1, 4);
            p.place_block(ps::kSmoothStoneSlab, 5, 1, 6);
            break;
        case 1:  // a fountain
            for (i32 i = 0; i < 5; ++i) {
                p.place_block(ps::kStoneBricks, 3, 1, 3 + i);
                p.place_block(ps::kStoneBricks, 7, 1, 3 + i);
                p.place_block(ps::kStoneBricks, 3 + i, 1, 3);
                p.place_block(ps::kStoneBricks, 3 + i, 1, 7);
            }
            p.place_block(ps::kStoneBricks, 5, 1, 5);
            p.place_block(ps::kStoneBricks, 5, 2, 5);
            p.place_block(ps::kStoneBricks, 5, 3, 5);
            p.place_block(ps::kWater, 5, 4, 5);
            break;
        case 2:  // a store room, with a floor above
            for (i32 z = 1; z <= 9; ++z) {
                p.place_block(ps::kCobblestone, 1, 3, z);
                p.place_block(ps::kCobblestone, 9, 3, z);
            }
            for (i32 x = 1; x <= 9; ++x) {
                p.place_block(ps::kCobblestone, x, 3, 1);
                p.place_block(ps::kCobblestone, x, 3, 9);
            }
            p.place_block(ps::kCobblestone, 5, 1, 4);
            p.place_block(ps::kCobblestone, 5, 1, 6);
            p.place_block(ps::kCobblestone, 5, 3, 4);
            p.place_block(ps::kCobblestone, 5, 3, 6);
            p.place_block(ps::kCobblestone, 4, 1, 5);
            p.place_block(ps::kCobblestone, 6, 1, 5);
            p.place_block(ps::kCobblestone, 4, 3, 5);
            p.place_block(ps::kCobblestone, 6, 3, 5);
            for (i32 y = 1; y <= 3; ++y) {
                p.place_block(ps::kCobblestone, 4, y, 4);
                p.place_block(ps::kCobblestone, 6, y, 4);
                p.place_block(ps::kCobblestone, 4, y, 6);
                p.place_block(ps::kCobblestone, 6, y, 6);
            }
            p.place_block(ps::kWallTorchFacingNorth, 5, 3, 5);
            for (i32 z = 2; z <= 8; ++z) {
                p.place_block(ps::kOakPlanks, 2, 3, z);
                p.place_block(ps::kOakPlanks, 3, 3, z);
                if (z <= 3 || z >= 7) {
                    p.place_block(ps::kOakPlanks, 4, 3, z);
                    p.place_block(ps::kOakPlanks, 5, 3, z);
                    p.place_block(ps::kOakPlanks, 6, 3, z);
                }
                p.place_block(ps::kOakPlanks, 7, 3, z);
                p.place_block(ps::kOakPlanks, 8, 3, z);
            }
            p.place_block(ps::kLadderFacingWest, 9, 1, 3);
            p.place_block(ps::kLadderFacingWest, 9, 2, 3);
            p.place_block(ps::kLadderFacingWest, 9, 3, 3);
            create_chest_in(p, 3, 4, 8, st::loot::kStrongholdCrossing);
            break;
        default: break;
    }
}

void place_stairs_down(Placing& p, i32 door) {
    stone_box(p, 0, 0, 0, 4, 10, 4, true);
    small_door(p, door, 1, 7, 0);
    small_door(p, kOpening, 1, 1, 4);
    p.place_block(ps::kStoneBricks, 2, 6, 1);
    p.place_block(ps::kStoneBricks, 1, 5, 1);
    p.place_block(ps::kSmoothStoneSlab, 1, 6, 1);
    p.place_block(ps::kStoneBricks, 1, 5, 2);
    p.place_block(ps::kStoneBricks, 1, 4, 3);
    p.place_block(ps::kSmoothStoneSlab, 1, 5, 3);
    p.place_block(ps::kStoneBricks, 2, 4, 3);
    p.place_block(ps::kStoneBricks, 3, 3, 3);
    p.place_block(ps::kSmoothStoneSlab, 3, 4, 3);
    p.place_block(ps::kStoneBricks, 3, 3, 2);
    p.place_block(ps::kStoneBricks, 3, 2, 1);
    p.place_block(ps::kSmoothStoneSlab, 3, 3, 1);
    p.place_block(ps::kStoneBricks, 2, 2, 1);
    p.place_block(ps::kStoneBricks, 1, 1, 1);
    p.place_block(ps::kSmoothStoneSlab, 1, 2, 1);
    p.place_block(ps::kStoneBricks, 1, 1, 2);
    p.place_block(ps::kSmoothStoneSlab, 1, 1, 3);
}

void place_straight(Placing& p, const Piece& piece) {
    stone_box(p, 0, 0, 0, 4, 4, 6, true);
    small_door(p, piece.own[kDoor], 1, 1, 0);
    small_door(p, kOpening, 1, 1, 6);
    p.maybe_generate_block(0.1f, 1, 2, 1, ps::kWallTorchFacingEast);
    p.maybe_generate_block(0.1f, 3, 2, 1, ps::kWallTorchFacingWest);
    p.maybe_generate_block(0.1f, 1, 2, 5, ps::kWallTorchFacingEast);
    p.maybe_generate_block(0.1f, 3, 2, 5, ps::kWallTorchFacingWest);
    if (piece.own[kLeft]) cave_air(p, 0, 1, 2, 0, 3, 4);
    if (piece.own[kRight]) cave_air(p, 4, 1, 2, 4, 3, 4);
}

void place_straight_stairs_down(Placing& p, i32 door) {
    stone_box(p, 0, 0, 0, 4, 10, 7, true);
    small_door(p, door, 1, 7, 0);
    small_door(p, kOpening, 1, 1, 7);
    for (i32 i = 0; i < 6; ++i) {
        p.place_block(ps::kCobblestoneStairsFacingSouth, 1, 6 - i, 1 + i);
        p.place_block(ps::kCobblestoneStairsFacingSouth, 2, 6 - i, 1 + i);
        p.place_block(ps::kCobblestoneStairsFacingSouth, 3, 6 - i, 1 + i);
        if (i >= 5) continue;
        p.place_block(ps::kStoneBricks, 1, 5 - i, 1 + i);
        p.place_block(ps::kStoneBricks, 2, 5 - i, 1 + i);
        p.place_block(ps::kStoneBricks, 3, 5 - i, 1 + i);
    }
}

}  // namespace

void place_stronghold(Placing& p, const Piece& piece) {
    const i32 door = piece.own[kDoor];
    switch (static_cast<PieceType>(piece.type)) {
        case PieceType::kStrongholdChestCorridor: place_chest_corridor(p, door); break;
        case PieceType::kStrongholdFillerCorridor: place_filler_corridor(p, piece.own[kSteps]); break;
        case PieceType::kStrongholdFiveCrossing: place_five_crossing(p, piece); break;
        case PieceType::kStrongholdLeftTurn: place_turn(p, piece, true); break;
        case PieceType::kStrongholdRightTurn: place_turn(p, piece, false); break;
        case PieceType::kStrongholdLibrary: place_library(p, piece); break;
        case PieceType::kStrongholdPortalRoom: place_portal_room(p); break;
        case PieceType::kStrongholdPrisonHall: place_prison_hall(p, door); break;
        case PieceType::kStrongholdRoomCrossing: place_room_crossing(p, piece); break;
        case PieceType::kStrongholdStart:
        case PieceType::kStrongholdStairsDown: place_stairs_down(p, door); break;
        case PieceType::kStrongholdStraight: place_straight(p, piece); break;
        case PieceType::kStrongholdStraightStairsDown: place_straight_stairs_down(p, door); break;
        default: break;
    }
}

// addAdditionalSaveData of a stronghold's piece: the door, then what its class keeps.
void write_stronghold(nbt::Writer& w, const Piece& piece) {
    w.put_string("EntryDoor", kDoorNames[piece.own[kDoor]]);
    switch (static_cast<PieceType>(piece.type)) {
        case PieceType::kStrongholdChestCorridor: w.put_byte("Chest", 0); break;
        case PieceType::kStrongholdFillerCorridor: w.put_int("Steps", piece.own[kSteps]); break;
        case PieceType::kStrongholdFiveCrossing:
            w.put_byte("leftLow", piece.own[kLeftLow] ? 1 : 0);
            w.put_byte("leftHigh", piece.own[kLeftHigh] ? 1 : 0);
            w.put_byte("rightLow", piece.own[kRightLow] ? 1 : 0);
            w.put_byte("rightHigh", piece.own[kRightHigh] ? 1 : 0);
            break;
        case PieceType::kStrongholdLibrary: w.put_byte("Tall", piece.own[kTall] ? 1 : 0); break;
        case PieceType::kStrongholdPortalRoom: w.put_byte("Mob", 0); break;
        case PieceType::kStrongholdRoomCrossing: w.put_int("Type", piece.own[kRoomType]); break;
        case PieceType::kStrongholdStart:
        case PieceType::kStrongholdStairsDown: w.put_byte("Source", piece.own[kSource] ? 1 : 0); break;
        case PieceType::kStrongholdStraight:
            w.put_byte("Left", piece.own[kLeft] ? 1 : 0);
            w.put_byte("Right", piece.own[kRight] ? 1 : 0);
            break;
        default: break;
    }
}

}  // namespace worldgen
