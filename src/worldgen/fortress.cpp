// SPDX-License-Identifier: GPL-3.0-or-later
// Nether fortresses (NetherFortressStructure and NetherFortressPieces of the 26.3 jar): a crossing of
// bridges two blocks into the chunk, and from every end of every piece another one - a bridge's piece
// or a castle's, drawn by weight among the kinds that may still come, where its box meets no piece and
// is not too low; where none comes, a bridge that breaks off. All of it is then moved to between y 48
// and 70.
//
// The pieces of a start are in the order they were made. A piece's ends are continued in an order of
// their own: of all the pieces that wait, one drawn at random is next.
#include <algorithm>
#include <cstdlib>

#include "worldgen/feature.hpp"
#include "worldgen/placing.hpp"

namespace worldgen {

namespace {

// Piece::own: what a piece's class keeps.
enum : u32 { kChest = 0 };  // a turn of the small corridor: isNeedingChest
enum : u32 { kSeed = 0 };   // a bridge that breaks off: selfSeed

// NetherFortressPieces.BRIDGE_PIECE_WEIGHTS and CASTLE_PIECE_WEIGHTS: a kind, its weight, how many of
// it there may be (0: any number), and whether one may follow another of its kind (allowInRow).
struct Weight {
    PieceType type;
    i32 weight, max;
    bool in_row;
};
constexpr i32 kBridgeRows = 6, kRows = 13;
constexpr Weight kWeights[kRows] = {
    {PieceType::kNetherFortressBridgeStraight, 30, 0, true},
    {PieceType::kNetherFortressBridgeCrossing, 10, 4, false},
    {PieceType::kNetherFortressRoomCrossing, 10, 4, false},
    {PieceType::kNetherFortressStairsRoom, 10, 3, false},
    {PieceType::kNetherFortressMonsterThrone, 5, 2, false},
    {PieceType::kNetherFortressCastleEntrance, 5, 1, false},
    // the castle's
    {PieceType::kNetherFortressCastleSmallCorridor, 25, 0, true},
    {PieceType::kNetherFortressCastleSmallCorridorCrossing, 15, 5, false},
    {PieceType::kNetherFortressCastleSmallCorridorRightTurn, 5, 10, false},
    {PieceType::kNetherFortressCastleSmallCorridorLeftTurn, 5, 10, false},
    {PieceType::kNetherFortressCastleCorridorStairs, 10, 3, true},
    {PieceType::kNetherFortressCastleCorridorTBalcony, 7, 2, false},
    {PieceType::kNetherFortressCastleStalkRoom, 5, 2, false},
};

// ---------------------------------------------------------------------------- how it starts

struct Building {
    StartRandom& random;
    PieceList list;
    std::vector<u32> pending;         // StartPiece.pendingChildren
    std::vector<i32> bridge, castle;  // StartPiece.availableBridgePieces, availableCastlePieces: rows of kWeights
    i32 placed[kRows] = {};           // PieceWeight.placeCount
    i32 previous = -1;                // StartPiece.previousPiece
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

// createPiece of a piece's class: its box at the end it is to continue, if that is not too low
// (isOkBox) and meets no piece - and what its constructor draws then.
bool create_piece(Building& b, PieceType type, i32 x, i32 y, i32 z, i32 direction, i32 depth, Piece& out) {
    Piece p{};
    p.type = static_cast<u8>(type);
    p.orientation = static_cast<i8>(direction);
    p.gen_depth = depth;
    const auto box = [&](i32 off_x, i32 off_y, i32 width, i32 height, i32 length) {
        p.box = orient_box(x, y, z, off_x, off_y, 0, width, height, length, direction);
        return p.box.y0 > 10 && !b.list.collides(p.box);
    };
    bool fits = false;
    switch (type) {
        case PieceType::kNetherFortressBridgeStraight: fits = box(-1, -3, 5, 10, 19); break;
        case PieceType::kNetherFortressBridgeEndFiller: fits = box(-1, -3, 5, 10, 8); break;
        case PieceType::kNetherFortressBridgeCrossing: fits = box(-8, -3, 19, 10, 19); break;
        case PieceType::kNetherFortressRoomCrossing: fits = box(-2, 0, 7, 9, 7); break;
        case PieceType::kNetherFortressStairsRoom: fits = box(-2, 0, 7, 11, 7); break;
        case PieceType::kNetherFortressMonsterThrone: fits = box(-2, 0, 7, 8, 9); break;
        case PieceType::kNetherFortressCastleEntrance:
        case PieceType::kNetherFortressCastleStalkRoom: fits = box(-5, -3, 13, 14, 13); break;
        case PieceType::kNetherFortressCastleSmallCorridor:
        case PieceType::kNetherFortressCastleSmallCorridorCrossing:
        case PieceType::kNetherFortressCastleSmallCorridorRightTurn:
        case PieceType::kNetherFortressCastleSmallCorridorLeftTurn: fits = box(-1, 0, 5, 7, 5); break;
        case PieceType::kNetherFortressCastleCorridorStairs: fits = box(-1, -7, 5, 14, 10); break;
        case PieceType::kNetherFortressCastleCorridorTBalcony: fits = box(-3, 0, 9, 7, 9); break;
        default: break;
    }
    if (!fits) return false;
    if (type == PieceType::kNetherFortressBridgeEndFiller)
        p.own[kSeed] = b.random.next_int();
    else if (type == PieceType::kNetherFortressCastleSmallCorridorRightTurn ||
             type == PieceType::kNetherFortressCastleSmallCorridorLeftTurn)
        p.own[kChest] = b.random.next_int(3) == 0;
    out = p;
    return true;
}

// NetherBridgePiece.generatePiece: a piece drawn by weight among `rows` - five draws at most, and none
// where no kind with a limit is still below it, or thirty pieces deep; a kind that came last and may
// not come twice ends a draw, one there is no room for hands the draw on to the kinds after it - or,
// where nothing came of that, a bridge that breaks off.
bool generate_piece(Building& b, std::vector<i32>& rows, i32 x, i32 y, i32 z, i32 direction, i32 depth, Piece& out) {
    // updatePieceWeight
    bool any = false;
    i32 total_weight = 0;
    for (const i32 row : rows) {
        if (kWeights[row].max > 0 && b.placed[row] < kWeights[row].max) any = true;
        total_weight += kWeights[row].weight;
    }
    if (any && total_weight > 0 && depth <= 30)
        for (i32 attempt = 0; attempt < 5; ++attempt) {
            i32 selection = b.random.next_int(total_weight);
            for (usize i = 0; i < rows.size(); ++i) {
                const i32 row = rows[i];
                const Weight& w = kWeights[row];
                selection -= w.weight;
                if (selection >= 0) continue;
                if (!(w.max == 0 || b.placed[row] < w.max)) break;  // PieceWeight.doPlace
                if (row == b.previous && !w.in_row) break;
                if (!create_piece(b, w.type, x, y, z, direction, depth, out)) continue;
                ++b.placed[row];
                b.previous = row;
                if (!(w.max == 0 || b.placed[row] < w.max)) rows.erase(rows.begin() + static_cast<std::ptrdiff_t>(i));  // isValid
                return true;
            }
        }
    return create_piece(b, PieceType::kNetherFortressBridgeEndFiller, x, y, z, direction, depth, out);
}

// NetherBridgePiece.generateAndAddPiece. (Too far from where the fortress began, a bridge that breaks
// off is made - its seed drawn - and thrown away: it is in no list.)
void generate_and_add(Building& b, i32 x, i32 y, i32 z, i32 direction, i32 depth, bool castle) {
    const Box& start = b.list.pieces[0].box;
    Piece made;
    if (std::abs(x - start.x0) > 112 || std::abs(z - start.z0) > 112) {
        create_piece(b, PieceType::kNetherFortressBridgeEndFiller, x, y, z, direction, depth, made);
        return;
    }
    if (!generate_piece(b, castle ? b.castle : b.bridge, x, y, z, direction, depth + 1, made)) return;
    b.pending.push_back(static_cast<u32>(b.list.pieces.size()));
    b.list.pieces.push_back(made);
}

// addChildren of a piece's class. (The list grows under it: the piece is a copy.)
void add_children(Building& b, const Piece piece) {
    const Box& box = piece.box;
    const i32 orientation = piece.orientation, depth = piece.gen_depth;
    // NetherBridgePiece.generateChildForward, ...Left, ...Right
    const auto forward = [&](i32 x_off, i32 y_off, bool castle) {
        switch (orientation) {
            case kNorth: return generate_and_add(b, box.x0 + x_off, box.y0 + y_off, box.z0 - 1, orientation, depth, castle);
            case kSouth: return generate_and_add(b, box.x0 + x_off, box.y0 + y_off, box.z1 + 1, orientation, depth, castle);
            case kWest: return generate_and_add(b, box.x0 - 1, box.y0 + y_off, box.z0 + x_off, orientation, depth, castle);
            case kEast: return generate_and_add(b, box.x1 + 1, box.y0 + y_off, box.z0 + x_off, orientation, depth, castle);
            default: return;
        }
    };
    const auto left = [&](i32 y_off, i32 z_off, bool castle) {
        if (orientation == kNorth || orientation == kSouth)
            generate_and_add(b, box.x0 - 1, box.y0 + y_off, box.z0 + z_off, kWest, depth, castle);
        else
            generate_and_add(b, box.x0 + z_off, box.y0 + y_off, box.z0 - 1, kNorth, depth, castle);
    };
    const auto right = [&](i32 y_off, i32 z_off, bool castle) {
        if (orientation == kNorth || orientation == kSouth)
            generate_and_add(b, box.x1 + 1, box.y0 + y_off, box.z0 + z_off, kEast, depth, castle);
        else
            generate_and_add(b, box.x0 + z_off, box.y0 + y_off, box.z1 + 1, kSouth, depth, castle);
    };
    switch (static_cast<PieceType>(piece.type)) {
        case PieceType::kNetherFortressBridgeStraight: forward(1, 3, false); break;
        case PieceType::kNetherFortressBridgeCrossing:
            forward(8, 3, false);
            left(3, 8, false);
            right(3, 8, false);
            break;
        case PieceType::kNetherFortressRoomCrossing:
            forward(2, 0, false);
            left(0, 2, false);
            right(0, 2, false);
            break;
        case PieceType::kNetherFortressStairsRoom: right(6, 2, false); break;
        case PieceType::kNetherFortressCastleEntrance: forward(5, 3, true); break;
        case PieceType::kNetherFortressCastleStalkRoom:
            forward(5, 3, true);
            forward(5, 11, true);
            break;
        case PieceType::kNetherFortressCastleSmallCorridor:
        case PieceType::kNetherFortressCastleCorridorStairs: forward(1, 0, true); break;
        case PieceType::kNetherFortressCastleSmallCorridorCrossing:
            forward(1, 0, true);
            left(0, 1, true);
            right(0, 1, true);
            break;
        case PieceType::kNetherFortressCastleSmallCorridorRightTurn: right(0, 1, true); break;
        case PieceType::kNetherFortressCastleSmallCorridorLeftTurn: left(0, 1, true); break;
        case PieceType::kNetherFortressCastleCorridorTBalcony: {
            // To either side a castle's piece, or one time in eight a bridge's.
            const i32 z_off = orientation == kWest || orientation == kNorth ? 5 : 1;
            const bool left_castle = b.random.next_int(8) > 0;
            left(0, z_off, left_castle);
            const bool right_castle = b.random.next_int(8) > 0;
            right(0, z_off, right_castle);
            break;
        }
        default: break;  // (a throne's room and a bridge that breaks off lead nowhere)
    }
}

}  // namespace

// NetherFortressStructure.findGenerationPoint and generatePieces.
bool start_fortress(StartContext& ctx, u32 structure, StartRandom& random) {
    // (Structure.findValidGenerationPoint: the biome at the chunk's corner, at y 64.)
    if (!valid_biome(ctx, ctx.placements.biomes(structure), ctx.cx * 16, 64, ctx.cz * 16)) return false;
    Building b{random, {}, {}, {}, {}};
    for (i32 row = 0; row < kRows; ++row) (row < kBridgeRows ? b.bridge : b.castle).push_back(row);
    // StartPiece: a crossing of bridges, turned some way (StructurePiece.makeBoundingBox: nineteen by
    // nineteen either way). It is saved as the crossing it is.
    Piece start{};
    start.type = static_cast<u8>(PieceType::kNetherFortressBridgeCrossing);
    start.orientation = static_cast<i8>(random_direction(random));
    const i32 west = ctx.cx * 16 + 2, north = ctx.cz * 16 + 2;
    start.box = {west, 64, north, west + 18, 73, north + 18};
    b.list.pieces.push_back(start);
    add_children(b, start);
    while (!b.pending.empty()) {
        const usize at = static_cast<usize>(random.next_int(static_cast<i32>(b.pending.size())));
        const u32 next = b.pending[at];
        b.pending.erase(b.pending.begin() + static_cast<std::ptrdiff_t>(at));
        add_children(b, b.list.pieces[next]);
    }
    // StructurePiecesBuilder.moveInsideHeights(random, 48, 70)
    const Box around = b.list.box();
    const i32 span = 70 - 48 + 1 - (around.y1 - around.y0 + 1);
    const i32 low = span > 1 ? 48 + random.next_int(span) : 48;
    const i32 dy = low - around.y0;
    for (Piece& piece : b.list.pieces) piece.box.y0 += dy, piece.box.y1 += dy;
    const std::vector<Piece>& pieces = b.list.pieces;
    ctx.out.add(ctx.cx, ctx.cz, structure, static_cast<u32>(pieces.size()), b.list.box(), pieces.data(),
                pieces.size() * sizeof(Piece));
    return true;
}

// ---------------------------------------------------------------------------- placing

namespace {

// A fence of nether bricks that joins to the sides named: north, south, west, east.
constexpr u16 kFenceNs = ps::kNetherBrickFenceNs, kFenceWe = ps::kNetherBrickFenceWe, kFenceNse = ps::kNetherBrickFenceNse,
              kFenceNsw = ps::kNetherBrickFenceNsw, kFenceW = ps::kNetherBrickFenceW, kFenceE = ps::kNetherBrickFenceE,
              kFenceNe = ps::kNetherBrickFenceNe, kFenceNw = ps::kNetherBrickFenceNw, kFenceSe = ps::kNetherBrickFenceSe,
              kFenceSw = ps::kNetherBrickFenceSw;

// BridgeEndFiller.postProcess: the stump of a bridge, each row of it as long as a source of the
// piece's own says (RandomSource.createThreadLocalInstance(selfSeed)) - the same in every chunk.
void place_end_filler(Placing& p, const Piece& piece) {
    LegacyRandom self(static_cast<i64>(piece.own[kSeed]));
    for (i32 x = 0; x <= 4; ++x)
        for (i32 y = 3; y <= 4; ++y) {
            const i32 z = self.next_int(8);
            p.generate_box(x, y, 0, x, y, z, ps::kNetherBricks);
        }
    const i32 left = self.next_int(8);
    p.generate_box(0, 5, 0, 0, 5, left, ps::kNetherBricks);
    const i32 right = self.next_int(8);
    p.generate_box(4, 5, 0, 4, 5, right, ps::kNetherBricks);
    for (i32 x = 0; x <= 4; ++x) {
        const i32 z = self.next_int(5);
        p.generate_box(x, 2, 0, x, 2, z, ps::kNetherBricks);
    }
    for (i32 x = 0; x <= 4; ++x)
        for (i32 y = 0; y <= 1; ++y) {
            const i32 z = self.next_int(3);
            p.generate_box(x, y, 0, x, y, z, ps::kNetherBricks);
        }
}

// BridgeStraight.postProcess
void place_bridge_straight(Placing& p) {
    p.generate_box(0, 3, 0, 4, 4, 18, ps::kNetherBricks);
    p.generate_box(1, 5, 0, 3, 7, 18, ps::kAir);
    p.generate_box(0, 5, 0, 0, 5, 18, ps::kNetherBricks);
    p.generate_box(4, 5, 0, 4, 5, 18, ps::kNetherBricks);
    p.generate_box(0, 2, 0, 4, 2, 5, ps::kNetherBricks);
    p.generate_box(0, 2, 13, 4, 2, 18, ps::kNetherBricks);
    p.generate_box(0, 0, 0, 4, 1, 3, ps::kNetherBricks);
    p.generate_box(0, 0, 15, 4, 1, 18, ps::kNetherBricks);
    for (i32 x = 0; x <= 4; ++x) {
        for (i32 z = 0; z <= 2; ++z) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
            p.fill_column_down(ps::kNetherBricks, x, -1, 18 - z);
        }
    }
    p.generate_box(0, 1, 1, 0, 4, 1, kFenceNse);
    p.generate_box(0, 3, 4, 0, 4, 4, kFenceNse);
    p.generate_box(0, 3, 14, 0, 4, 14, kFenceNse);
    p.generate_box(0, 1, 17, 0, 4, 17, kFenceNse);
    p.generate_box(4, 1, 1, 4, 4, 1, kFenceNsw);
    p.generate_box(4, 3, 4, 4, 4, 4, kFenceNsw);
    p.generate_box(4, 3, 14, 4, 4, 14, kFenceNsw);
    p.generate_box(4, 1, 17, 4, 4, 17, kFenceNsw);
}

// BridgeCrossing.postProcess
void place_bridge_crossing(Placing& p) {
    p.generate_box(7, 3, 0, 11, 4, 18, ps::kNetherBricks);
    p.generate_box(0, 3, 7, 18, 4, 11, ps::kNetherBricks);
    p.generate_box(8, 5, 0, 10, 7, 18, ps::kAir);
    p.generate_box(0, 5, 8, 18, 7, 10, ps::kAir);
    p.generate_box(7, 5, 0, 7, 5, 7, ps::kNetherBricks);
    p.generate_box(7, 5, 11, 7, 5, 18, ps::kNetherBricks);
    p.generate_box(11, 5, 0, 11, 5, 7, ps::kNetherBricks);
    p.generate_box(11, 5, 11, 11, 5, 18, ps::kNetherBricks);
    p.generate_box(0, 5, 7, 7, 5, 7, ps::kNetherBricks);
    p.generate_box(11, 5, 7, 18, 5, 7, ps::kNetherBricks);
    p.generate_box(0, 5, 11, 7, 5, 11, ps::kNetherBricks);
    p.generate_box(11, 5, 11, 18, 5, 11, ps::kNetherBricks);
    p.generate_box(7, 2, 0, 11, 2, 5, ps::kNetherBricks);
    p.generate_box(7, 2, 13, 11, 2, 18, ps::kNetherBricks);
    p.generate_box(7, 0, 0, 11, 1, 3, ps::kNetherBricks);
    p.generate_box(7, 0, 15, 11, 1, 18, ps::kNetherBricks);
    for (i32 x = 7; x <= 11; ++x) {
        for (i32 z = 0; z <= 2; ++z) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
            p.fill_column_down(ps::kNetherBricks, x, -1, 18 - z);
        }
    }
    p.generate_box(0, 2, 7, 5, 2, 11, ps::kNetherBricks);
    p.generate_box(13, 2, 7, 18, 2, 11, ps::kNetherBricks);
    p.generate_box(0, 0, 7, 3, 1, 11, ps::kNetherBricks);
    p.generate_box(15, 0, 7, 18, 1, 11, ps::kNetherBricks);
    for (i32 x = 0; x <= 2; ++x) {
        for (i32 z = 7; z <= 11; ++z) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
            p.fill_column_down(ps::kNetherBricks, 18 - x, -1, z);
        }
    }
}

// RoomCrossing.postProcess
void place_room_crossing(Placing& p) {
    p.generate_box(0, 0, 0, 6, 1, 6, ps::kNetherBricks);
    p.generate_box(0, 2, 0, 6, 7, 6, ps::kAir);
    p.generate_box(0, 2, 0, 1, 6, 0, ps::kNetherBricks);
    p.generate_box(0, 2, 6, 1, 6, 6, ps::kNetherBricks);
    p.generate_box(5, 2, 0, 6, 6, 0, ps::kNetherBricks);
    p.generate_box(5, 2, 6, 6, 6, 6, ps::kNetherBricks);
    p.generate_box(0, 2, 0, 0, 6, 1, ps::kNetherBricks);
    p.generate_box(0, 2, 5, 0, 6, 6, ps::kNetherBricks);
    p.generate_box(6, 2, 0, 6, 6, 1, ps::kNetherBricks);
    p.generate_box(6, 2, 5, 6, 6, 6, ps::kNetherBricks);
    p.generate_box(2, 6, 0, 4, 6, 0, ps::kNetherBricks);
    p.generate_box(2, 5, 0, 4, 5, 0, kFenceWe);
    p.generate_box(2, 6, 6, 4, 6, 6, ps::kNetherBricks);
    p.generate_box(2, 5, 6, 4, 5, 6, kFenceWe);
    p.generate_box(0, 6, 2, 0, 6, 4, ps::kNetherBricks);
    p.generate_box(0, 5, 2, 0, 5, 4, kFenceNs);
    p.generate_box(6, 6, 2, 6, 6, 4, ps::kNetherBricks);
    p.generate_box(6, 5, 2, 6, 5, 4, kFenceNs);
    for (i32 x = 0; x <= 6; ++x) {
        for (i32 z = 0; z <= 6; ++z) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
        }
    }
}

// StairsRoom.postProcess
void place_stairs_room(Placing& p) {
    p.generate_box(0, 0, 0, 6, 1, 6, ps::kNetherBricks);
    p.generate_box(0, 2, 0, 6, 10, 6, ps::kAir);
    p.generate_box(0, 2, 0, 1, 8, 0, ps::kNetherBricks);
    p.generate_box(5, 2, 0, 6, 8, 0, ps::kNetherBricks);
    p.generate_box(0, 2, 1, 0, 8, 6, ps::kNetherBricks);
    p.generate_box(6, 2, 1, 6, 8, 6, ps::kNetherBricks);
    p.generate_box(1, 2, 6, 5, 8, 6, ps::kNetherBricks);
    p.generate_box(0, 3, 2, 0, 5, 4, kFenceNs);
    p.generate_box(6, 3, 2, 6, 5, 2, kFenceNs);
    p.generate_box(6, 3, 4, 6, 5, 4, kFenceNs);
    p.place_block(ps::kNetherBricks, 5, 2, 5);
    p.generate_box(4, 2, 5, 4, 3, 5, ps::kNetherBricks);
    p.generate_box(3, 2, 5, 3, 4, 5, ps::kNetherBricks);
    p.generate_box(2, 2, 5, 2, 5, 5, ps::kNetherBricks);
    p.generate_box(1, 2, 5, 1, 6, 5, ps::kNetherBricks);
    p.generate_box(1, 7, 1, 5, 7, 4, ps::kNetherBricks);
    p.generate_box(6, 8, 2, 6, 8, 4, ps::kAir);
    p.generate_box(2, 6, 0, 4, 8, 0, ps::kNetherBricks);
    p.generate_box(2, 5, 0, 4, 5, 0, kFenceWe);
    for (i32 x = 0; x <= 6; ++x) {
        for (i32 z = 0; z <= 6; ++z) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
        }
    }
}

// MonsterThrone.postProcess
void place_monster_throne(Placing& p) {
    p.generate_box(0, 2, 0, 6, 7, 7, ps::kAir);
    p.generate_box(1, 0, 0, 5, 1, 7, ps::kNetherBricks);
    p.generate_box(1, 2, 1, 5, 2, 7, ps::kNetherBricks);
    p.generate_box(1, 3, 2, 5, 3, 7, ps::kNetherBricks);
    p.generate_box(1, 4, 3, 5, 4, 7, ps::kNetherBricks);
    p.generate_box(1, 2, 0, 1, 4, 2, ps::kNetherBricks);
    p.generate_box(5, 2, 0, 5, 4, 2, ps::kNetherBricks);
    p.generate_box(1, 5, 2, 1, 5, 3, ps::kNetherBricks);
    p.generate_box(5, 5, 2, 5, 5, 3, ps::kNetherBricks);
    p.generate_box(0, 5, 3, 0, 5, 8, ps::kNetherBricks);
    p.generate_box(6, 5, 3, 6, 5, 8, ps::kNetherBricks);
    p.generate_box(1, 5, 8, 5, 5, 8, ps::kNetherBricks);
    p.place_block(kFenceW, 1, 6, 3);
    p.place_block(kFenceE, 5, 6, 3);
    p.place_block(kFenceNe, 0, 6, 3);
    p.place_block(kFenceNw, 6, 6, 3);
    p.generate_box(0, 6, 4, 0, 6, 7, kFenceNs);
    p.generate_box(6, 6, 4, 6, 6, 7, kFenceNs);
    p.place_block(kFenceSe, 0, 6, 8);
    p.place_block(kFenceSw, 6, 6, 8);
    p.generate_box(1, 6, 8, 5, 6, 8, kFenceWe);
    p.place_block(kFenceE, 1, 7, 8);
    p.generate_box(2, 7, 8, 4, 7, 8, kFenceWe);
    p.place_block(kFenceW, 5, 7, 8);
    p.place_block(kFenceE, 2, 8, 8);
    p.place_block(kFenceWe, 3, 8, 8);
    p.place_block(kFenceW, 4, 8, 8);
    // (hasPlacedSpawner: the spawner's block lies in one chunk.)
    const Region::Pos at = p.world_pos(3, 5, 5);
    if (p.chunk.contains(at.x, at.y, at.z)) {
        p.region.set_block(at.x, at.y, at.z, ps::kSpawner, 2);
        set_spawner(p.region, at, "minecraft:blaze");
    }
    for (i32 x = 0; x <= 6; ++x) {
        for (i32 z = 0; z <= 6; ++z) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
        }
    }
}

// CastleEntrance.postProcess
void place_castle_entrance(Placing& p) {
    p.generate_box(0, 3, 0, 12, 4, 12, ps::kNetherBricks);
    p.generate_box(0, 5, 0, 12, 13, 12, ps::kAir);
    p.generate_box(0, 5, 0, 1, 12, 12, ps::kNetherBricks);
    p.generate_box(11, 5, 0, 12, 12, 12, ps::kNetherBricks);
    p.generate_box(2, 5, 11, 4, 12, 12, ps::kNetherBricks);
    p.generate_box(8, 5, 11, 10, 12, 12, ps::kNetherBricks);
    p.generate_box(5, 9, 11, 7, 12, 12, ps::kNetherBricks);
    p.generate_box(2, 5, 0, 4, 12, 1, ps::kNetherBricks);
    p.generate_box(8, 5, 0, 10, 12, 1, ps::kNetherBricks);
    p.generate_box(5, 9, 0, 7, 12, 1, ps::kNetherBricks);
    p.generate_box(2, 11, 2, 10, 12, 10, ps::kNetherBricks);
    p.generate_box(5, 8, 0, 7, 8, 0, ps::kNetherBrickFence);
    for (i32 i = 1; i <= 11; i += 2) {
        p.generate_box(i, 10, 0, i, 11, 0, kFenceWe);
        p.generate_box(i, 10, 12, i, 11, 12, kFenceWe);
        p.generate_box(0, 10, i, 0, 11, i, kFenceNs);
        p.generate_box(12, 10, i, 12, 11, i, kFenceNs);
        p.place_block(ps::kNetherBricks, i, 13, 0);
        p.place_block(ps::kNetherBricks, i, 13, 12);
        p.place_block(ps::kNetherBricks, 0, 13, i);
        p.place_block(ps::kNetherBricks, 12, 13, i);
        if (i != 11) {
            p.place_block(kFenceWe, i + 1, 13, 0);
            p.place_block(kFenceWe, i + 1, 13, 12);
            p.place_block(kFenceNs, 0, 13, i + 1);
            p.place_block(kFenceNs, 12, 13, i + 1);
        }
    }
    p.place_block(kFenceNe, 0, 13, 0);
    p.place_block(kFenceSe, 0, 13, 12);
    p.place_block(kFenceSw, 12, 13, 12);
    p.place_block(kFenceNw, 12, 13, 0);
    for (i32 z = 3; z <= 9; z += 2) {
        p.generate_box(1, 7, z, 1, 8, z, kFenceNsw);
        p.generate_box(11, 7, z, 11, 8, z, kFenceNse);
    }
    p.generate_box(4, 2, 0, 8, 2, 12, ps::kNetherBricks);
    p.generate_box(0, 2, 4, 12, 2, 8, ps::kNetherBricks);
    p.generate_box(4, 0, 0, 8, 1, 3, ps::kNetherBricks);
    p.generate_box(4, 0, 9, 8, 1, 12, ps::kNetherBricks);
    p.generate_box(0, 0, 4, 3, 1, 8, ps::kNetherBricks);
    p.generate_box(9, 0, 4, 12, 1, 8, ps::kNetherBricks);
    for (i32 x = 4; x <= 8; ++x) {
        for (i32 z = 0; z <= 2; ++z) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
            p.fill_column_down(ps::kNetherBricks, x, -1, 12 - z);
        }
    }
    for (i32 x = 0; x <= 2; ++x) {
        for (i32 z = 4; z <= 8; ++z) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
            p.fill_column_down(ps::kNetherBricks, 12 - x, -1, z);
        }
    }
    p.generate_box(5, 5, 5, 7, 5, 7, ps::kNetherBricks);
    p.generate_box(6, 1, 6, 6, 4, 6, ps::kAir);
    p.place_block(ps::kNetherBricks, 6, 0, 6);
    p.place_block(ps::kLava, 6, 5, 6);
    // (The lava is then told to run, "level.scheduleTick(pos, Fluids.LAVA, 0)": placeBlock did that.)
}

// CastleStalkRoom.postProcess
void place_stalk_room(Placing& p) {
    p.generate_box(0, 3, 0, 12, 4, 12, ps::kNetherBricks);
    p.generate_box(0, 5, 0, 12, 13, 12, ps::kAir);
    p.generate_box(0, 5, 0, 1, 12, 12, ps::kNetherBricks);
    p.generate_box(11, 5, 0, 12, 12, 12, ps::kNetherBricks);
    p.generate_box(2, 5, 11, 4, 12, 12, ps::kNetherBricks);
    p.generate_box(8, 5, 11, 10, 12, 12, ps::kNetherBricks);
    p.generate_box(5, 9, 11, 7, 12, 12, ps::kNetherBricks);
    p.generate_box(2, 5, 0, 4, 12, 1, ps::kNetherBricks);
    p.generate_box(8, 5, 0, 10, 12, 1, ps::kNetherBricks);
    p.generate_box(5, 9, 0, 7, 12, 1, ps::kNetherBricks);
    p.generate_box(2, 11, 2, 10, 12, 10, ps::kNetherBricks);
    for (i32 i = 1; i <= 11; i += 2) {
        p.generate_box(i, 10, 0, i, 11, 0, kFenceWe);
        p.generate_box(i, 10, 12, i, 11, 12, kFenceWe);
        p.generate_box(0, 10, i, 0, 11, i, kFenceNs);
        p.generate_box(12, 10, i, 12, 11, i, kFenceNs);
        p.place_block(ps::kNetherBricks, i, 13, 0);
        p.place_block(ps::kNetherBricks, i, 13, 12);
        p.place_block(ps::kNetherBricks, 0, 13, i);
        p.place_block(ps::kNetherBricks, 12, 13, i);
        if (i != 11) {
            p.place_block(kFenceWe, i + 1, 13, 0);
            p.place_block(kFenceWe, i + 1, 13, 12);
            p.place_block(kFenceNs, 0, 13, i + 1);
            p.place_block(kFenceNs, 12, 13, i + 1);
        }
    }
    p.place_block(kFenceNe, 0, 13, 0);
    p.place_block(kFenceSe, 0, 13, 12);
    p.place_block(kFenceSw, 12, 13, 12);
    p.place_block(kFenceNw, 12, 13, 0);
    for (i32 z = 3; z <= 9; z += 2) {
        p.generate_box(1, 7, z, 1, 8, z, kFenceNsw);
        p.generate_box(11, 7, z, 11, 8, z, kFenceNse);
    }
    for (i32 i = 0; i <= 6; ++i) {
        const i32 z = i + 4;
        for (i32 x = 5; x <= 7; ++x) {
            p.place_block(ps::kNetherBrickStairsNorth, x, 5 + i, z);
        }
        if (z >= 5 && z <= 8) {
            p.generate_box(5, 5, z, 7, i + 4, z, ps::kNetherBricks);
        } else if (z >= 9 && z <= 10) {
            p.generate_box(5, 8, z, 7, i + 4, z, ps::kNetherBricks);
        }
        if (i >= 1) {
            p.generate_box(5, 6 + i, z, 7, 9 + i, z, ps::kAir);
        }
    }
    for (i32 x = 5; x <= 7; ++x) {
        p.place_block(ps::kNetherBrickStairsNorth, x, 12, 11);
    }
    p.generate_box(5, 6, 7, 5, 7, 7, kFenceNse);
    p.generate_box(7, 6, 7, 7, 7, 7, kFenceNsw);
    p.generate_box(5, 13, 12, 7, 13, 12, ps::kAir);
    p.generate_box(2, 5, 2, 3, 5, 3, ps::kNetherBricks);
    p.generate_box(2, 5, 9, 3, 5, 10, ps::kNetherBricks);
    p.generate_box(2, 5, 4, 2, 5, 8, ps::kNetherBricks);
    p.generate_box(9, 5, 2, 10, 5, 3, ps::kNetherBricks);
    p.generate_box(9, 5, 9, 10, 5, 10, ps::kNetherBricks);
    p.generate_box(10, 5, 4, 10, 5, 8, ps::kNetherBricks);
    p.place_block(ps::kNetherBrickStairsWest, 4, 5, 2);
    p.place_block(ps::kNetherBrickStairsWest, 4, 5, 3);
    p.place_block(ps::kNetherBrickStairsWest, 4, 5, 9);
    p.place_block(ps::kNetherBrickStairsWest, 4, 5, 10);
    p.place_block(ps::kNetherBrickStairsEast, 8, 5, 2);
    p.place_block(ps::kNetherBrickStairsEast, 8, 5, 3);
    p.place_block(ps::kNetherBrickStairsEast, 8, 5, 9);
    p.place_block(ps::kNetherBrickStairsEast, 8, 5, 10);
    p.generate_box(3, 4, 4, 4, 4, 8, ps::kSoulSand);
    p.generate_box(8, 4, 4, 9, 4, 8, ps::kSoulSand);
    p.generate_box(3, 5, 4, 4, 5, 8, ps::kNetherWart);
    p.generate_box(8, 5, 4, 9, 5, 8, ps::kNetherWart);
    p.generate_box(4, 2, 0, 8, 2, 12, ps::kNetherBricks);
    p.generate_box(0, 2, 4, 12, 2, 8, ps::kNetherBricks);
    p.generate_box(4, 0, 0, 8, 1, 3, ps::kNetherBricks);
    p.generate_box(4, 0, 9, 8, 1, 12, ps::kNetherBricks);
    p.generate_box(0, 0, 4, 3, 1, 8, ps::kNetherBricks);
    p.generate_box(9, 0, 4, 12, 1, 8, ps::kNetherBricks);
    for (i32 x = 4; x <= 8; ++x) {
        for (i32 z = 0; z <= 2; ++z) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
            p.fill_column_down(ps::kNetherBricks, x, -1, 12 - z);
        }
    }
    for (i32 x = 0; x <= 2; ++x) {
        for (i32 z = 4; z <= 8; ++z) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
            p.fill_column_down(ps::kNetherBricks, 12 - x, -1, z);
        }
    }
}

// CastleSmallCorridorPiece.postProcess
void place_small_corridor(Placing& p) {
    p.generate_box(0, 0, 0, 4, 1, 4, ps::kNetherBricks);
    p.generate_box(0, 2, 0, 4, 5, 4, ps::kAir);
    p.generate_box(0, 2, 0, 0, 5, 4, ps::kNetherBricks);
    p.generate_box(4, 2, 0, 4, 5, 4, ps::kNetherBricks);
    p.generate_box(0, 3, 1, 0, 4, 1, kFenceNs);
    p.generate_box(0, 3, 3, 0, 4, 3, kFenceNs);
    p.generate_box(4, 3, 1, 4, 4, 1, kFenceNs);
    p.generate_box(4, 3, 3, 4, 4, 3, kFenceNs);
    p.generate_box(0, 6, 0, 4, 6, 4, ps::kNetherBricks);
    for (i32 x = 0; x <= 4; ++x) {
        for (i32 z = 0; z <= 4; ++z) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
        }
    }
}

// CastleSmallCorridorCrossingPiece.postProcess
void place_small_crossing(Placing& p) {
    p.generate_box(0, 0, 0, 4, 1, 4, ps::kNetherBricks);
    p.generate_box(0, 2, 0, 4, 5, 4, ps::kAir);
    p.generate_box(0, 2, 0, 0, 5, 0, ps::kNetherBricks);
    p.generate_box(4, 2, 0, 4, 5, 0, ps::kNetherBricks);
    p.generate_box(0, 2, 4, 0, 5, 4, ps::kNetherBricks);
    p.generate_box(4, 2, 4, 4, 5, 4, ps::kNetherBricks);
    p.generate_box(0, 6, 0, 4, 6, 4, ps::kNetherBricks);
    for (i32 x = 0; x <= 4; ++x) {
        for (i32 z = 0; z <= 4; ++z) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
        }
    }
}

// CastleSmallCorridorRightTurnPiece.postProcess
void place_right_turn(Placing& p, const Piece& piece) {
    p.generate_box(0, 0, 0, 4, 1, 4, ps::kNetherBricks);
    p.generate_box(0, 2, 0, 4, 5, 4, ps::kAir);
    p.generate_box(0, 2, 0, 0, 5, 4, ps::kNetherBricks);
    p.generate_box(0, 3, 1, 0, 4, 1, kFenceNs);
    p.generate_box(0, 3, 3, 0, 4, 3, kFenceNs);
    p.generate_box(4, 2, 0, 4, 5, 0, ps::kNetherBricks);
    p.generate_box(1, 2, 4, 4, 5, 4, ps::kNetherBricks);
    p.generate_box(1, 3, 4, 1, 4, 4, kFenceWe);
    p.generate_box(3, 3, 4, 3, 4, 4, kFenceWe);
    // (isNeedingChest: the chest's block lies in one chunk.)
    if (piece.own[kChest]) create_chest_in(p, 1, 2, 3, st::loot::kNetherBridge);
    p.generate_box(0, 6, 0, 4, 6, 4, ps::kNetherBricks);
    for (i32 x = 0; x <= 4; ++x) {
        for (i32 z = 0; z <= 4; ++z) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
        }
    }
}

// CastleSmallCorridorLeftTurnPiece.postProcess
void place_left_turn(Placing& p, const Piece& piece) {
    p.generate_box(0, 0, 0, 4, 1, 4, ps::kNetherBricks);
    p.generate_box(0, 2, 0, 4, 5, 4, ps::kAir);
    p.generate_box(4, 2, 0, 4, 5, 4, ps::kNetherBricks);
    p.generate_box(4, 3, 1, 4, 4, 1, kFenceNs);
    p.generate_box(4, 3, 3, 4, 4, 3, kFenceNs);
    p.generate_box(0, 2, 0, 0, 5, 0, ps::kNetherBricks);
    p.generate_box(0, 2, 4, 3, 5, 4, ps::kNetherBricks);
    p.generate_box(1, 3, 4, 1, 4, 4, kFenceWe);
    p.generate_box(3, 3, 4, 3, 4, 4, kFenceWe);
    // (isNeedingChest: the chest's block lies in one chunk.)
    if (piece.own[kChest]) create_chest_in(p, 3, 2, 3, st::loot::kNetherBridge);
    p.generate_box(0, 6, 0, 4, 6, 4, ps::kNetherBricks);
    for (i32 x = 0; x <= 4; ++x) {
        for (i32 z = 0; z <= 4; ++z) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
        }
    }
}

// CastleCorridorStairsPiece.postProcess
void place_corridor_stairs(Placing& p) {
    for (i32 step = 0; step <= 9; ++step) {
        const i32 floor = std::max(1, 7 - step);
        const i32 roof = std::min(std::max(floor + 5, 14 - step), 13);
        const i32 z = step;
        p.generate_box(0, 0, z, 4, floor, z, ps::kNetherBricks);
        p.generate_box(1, floor + 1, z, 3, roof - 1, z, ps::kAir);
        if (step <= 6) {
            p.place_block(ps::kNetherBrickStairsSouth, 1, floor + 1, z);
            p.place_block(ps::kNetherBrickStairsSouth, 2, floor + 1, z);
            p.place_block(ps::kNetherBrickStairsSouth, 3, floor + 1, z);
        }
        p.generate_box(0, roof, z, 4, roof, z, ps::kNetherBricks);
        p.generate_box(0, floor + 1, z, 0, roof - 1, z, ps::kNetherBricks);
        p.generate_box(4, floor + 1, z, 4, roof - 1, z, ps::kNetherBricks);
        if ((step & 1) == 0) {
            p.generate_box(0, floor + 2, z, 0, floor + 3, z, kFenceNs);
            p.generate_box(4, floor + 2, z, 4, floor + 3, z, kFenceNs);
        }
        for (i32 x = 0; x <= 4; ++x) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
        }
    }
}

// CastleCorridorTBalconyPiece.postProcess
void place_balcony(Placing& p) {
    p.generate_box(0, 0, 0, 8, 1, 8, ps::kNetherBricks);
    p.generate_box(0, 2, 0, 8, 5, 8, ps::kAir);
    p.generate_box(0, 6, 0, 8, 6, 5, ps::kNetherBricks);
    p.generate_box(0, 2, 0, 2, 5, 0, ps::kNetherBricks);
    p.generate_box(6, 2, 0, 8, 5, 0, ps::kNetherBricks);
    p.generate_box(1, 3, 0, 1, 4, 0, kFenceWe);
    p.generate_box(7, 3, 0, 7, 4, 0, kFenceWe);
    p.generate_box(0, 2, 4, 8, 2, 8, ps::kNetherBricks);
    p.generate_box(1, 1, 4, 2, 2, 4, ps::kAir);
    p.generate_box(6, 1, 4, 7, 2, 4, ps::kAir);
    p.generate_box(1, 3, 8, 7, 3, 8, kFenceWe);
    p.place_block(kFenceSe, 0, 3, 8);
    p.place_block(kFenceSw, 8, 3, 8);
    p.generate_box(0, 3, 6, 0, 3, 7, kFenceNs);
    p.generate_box(8, 3, 6, 8, 3, 7, kFenceNs);
    p.generate_box(0, 3, 4, 0, 5, 5, ps::kNetherBricks);
    p.generate_box(8, 3, 4, 8, 5, 5, ps::kNetherBricks);
    p.generate_box(1, 3, 5, 2, 5, 5, ps::kNetherBricks);
    p.generate_box(6, 3, 5, 7, 5, 5, ps::kNetherBricks);
    p.generate_box(1, 4, 5, 1, 5, 5, kFenceWe);
    p.generate_box(7, 4, 5, 7, 5, 5, kFenceWe);
    for (i32 z = 0; z <= 5; ++z) {
        for (i32 x = 0; x <= 8; ++x) {
            p.fill_column_down(ps::kNetherBricks, x, -1, z);
        }
    }
}

}  // namespace

void place_fortress(Placing& p, const Piece& piece) {
    switch (static_cast<PieceType>(piece.type)) {
        case PieceType::kNetherFortressBridgeStraight: place_bridge_straight(p); break;
        case PieceType::kNetherFortressBridgeEndFiller: place_end_filler(p, piece); break;
        case PieceType::kNetherFortressStart:
        case PieceType::kNetherFortressBridgeCrossing: place_bridge_crossing(p); break;
        case PieceType::kNetherFortressRoomCrossing: place_room_crossing(p); break;
        case PieceType::kNetherFortressStairsRoom: place_stairs_room(p); break;
        case PieceType::kNetherFortressMonsterThrone: place_monster_throne(p); break;
        case PieceType::kNetherFortressCastleEntrance: place_castle_entrance(p); break;
        case PieceType::kNetherFortressCastleStalkRoom: place_stalk_room(p); break;
        case PieceType::kNetherFortressCastleSmallCorridor: place_small_corridor(p); break;
        case PieceType::kNetherFortressCastleSmallCorridorCrossing: place_small_crossing(p); break;
        case PieceType::kNetherFortressCastleSmallCorridorRightTurn: place_right_turn(p, piece); break;
        case PieceType::kNetherFortressCastleSmallCorridorLeftTurn: place_left_turn(p, piece); break;
        case PieceType::kNetherFortressCastleCorridorStairs: place_corridor_stairs(p); break;
        case PieceType::kNetherFortressCastleCorridorTBalcony: place_balcony(p); break;
        default: break;
    }
}

// addAdditionalSaveData of a fortress's piece, as it is when the fortress is made.
void write_fortress(nbt::Writer& w, const Piece& piece) {
    switch (static_cast<PieceType>(piece.type)) {
        case PieceType::kNetherFortressBridgeEndFiller: w.put_int("Seed", piece.own[kSeed]); break;
        case PieceType::kNetherFortressMonsterThrone: w.put_byte("Mob", 0); break;
        case PieceType::kNetherFortressCastleSmallCorridorRightTurn:
        case PieceType::kNetherFortressCastleSmallCorridorLeftTurn: w.put_byte("Chest", piece.own[kChest] ? 1 : 0); break;
        default: break;
    }
}

}  // namespace worldgen
