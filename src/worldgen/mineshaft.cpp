// SPDX-License-Identifier: GPL-3.0-or-later
// Mineshafts (MineshaftStructure and MineshaftPieces of the 26.3 jar): a room, and from its walls
// corridors, crossings and stairs, each of which draws what comes after it - a piece is added where
// its box meets none of those before it, no further than eighty blocks from the room and no more
// than eight pieces deep.
//
// The pieces of a start are in the order they were made: a piece, then all that came of it. A
// room's entrances - where its children begin - are boxes kept behind the pieces
// (Piece::own[kEntrances]).
#include <cstdlib>
#include <cstring>

#include "worldgen/placing.hpp"

namespace worldgen {

namespace {

// Piece::own, of a room, a crossing, a corridor. (Stairs have nothing of their own.)
enum : u32 { kEntrances, kEntranceCount };  // where its entrances are - bytes from the start's pieces - and how many
enum : u32 { kDirection, kTwoFloored };     // the way it was come to, and whether it has an upper floor
enum : u32 { kRails, kSpider, kSections };  // hasRails, spiderCorridor, numSections

// MineshaftStructure.Type: the wood a mineshaft is made of, by Structure::param.
struct Kind {
    u16 wood, planks, fence, fence_west, fence_east;
    const u64* keep;  // MineShaftPiece.canBeReplaced: what is left as it is
};
constexpr Kind kKinds[2] = {
    {ps::kOakLog, ps::kOakPlanks, ps::kOakFence, ps::kOakFenceWestTrue, ps::kOakFenceEastTrue, st::kSetMineshaftWood},
    {ps::kDarkOakLog, ps::kDarkOakPlanks, ps::kDarkOakFence, ps::kDarkOakFenceWestTrue, ps::kDarkOakFenceEastTrue,
     st::kSetMineshaftMesaWood},
};

// ---------------------------------------------------------------------------- how it starts

struct Building {
    StartRandom& random;
    PieceList list;
    std::vector<Box> entrances;  // of the room: the first piece
};

Box at_foot(Box box, i32 x, i32 y, i32 z) { return {box.x0 + x, box.y0 + y, box.z0 + z, box.x1 + x, box.y1 + y, box.z1 + z}; }

i32 generate_and_add(Building& b, i32 x, i32 y, i32 z, i32 direction, i32 depth);

// MineshaftPieces.createRandomShaftPiece: a crossing, stairs or - seven times in ten - a corridor,
// if there is room for it. The piece's place in the list, or -1.
i32 create_piece(Building& b, i32 x, i32 y, i32 z, i32 direction, i32 gen_depth) {
    StartRandom& random = b.random;
    const i32 selection = random.next_int(100);
    Piece p{};
    p.gen_depth = gen_depth;
    if (selection >= 80) {
        // MineShaftCrossing.findCrossing
        const i32 y1 = random.next_int(4) == 0 ? 6 : 2;
        Box box{};
        switch (direction) {
            default: box = {-1, 0, -4, 3, y1, 0}; break;  // north
            case kSouth: box = {-1, 0, 0, 3, y1, 4}; break;
            case kWest: box = {-4, 0, -1, 0, y1, 3}; break;
            case kEast: box = {0, 0, -1, 4, y1, 3}; break;
        }
        box = at_foot(box, x, y, z);
        if (b.list.collides(box)) return -1;
        p.box = box;
        p.type = static_cast<u8>(PieceType::kMineShaftCrossing);
        p.orientation = kNoDirection;  // (a crossing is not turned: it only knows which way it was come to)
        p.own[kDirection] = direction;
        p.own[kTwoFloored] = box.y1 - box.y0 + 1 > 3;
    } else if (selection >= 70) {
        // MineShaftStairs.findStairs
        Box box{};
        switch (direction) {
            default: box = {0, -5, -8, 2, 2, 0}; break;
            case kSouth: box = {0, -5, 0, 2, 2, 8}; break;
            case kWest: box = {-8, -5, 0, 0, 2, 2}; break;
            case kEast: box = {0, -5, 0, 8, 2, 2}; break;
        }
        box = at_foot(box, x, y, z);
        if (b.list.collides(box)) return -1;
        p.box = box;
        p.type = static_cast<u8>(PieceType::kMineShaftStairs);
        p.orientation = static_cast<i8>(direction);
    } else {
        // MineShaftCorridor.findCorridorSize: two to four sections of five blocks, or as many fewer as there is room for.
        i32 sections = random.next_int(3) + 2;
        Box box{};
        for (;; --sections) {
            if (sections <= 0) return -1;
            const i32 length = sections * 5;
            switch (direction) {
                default: box = {0, 0, -(length - 1), 2, 2, 0}; break;
                case kSouth: box = {0, 0, 0, 2, 2, length - 1}; break;
                case kWest: box = {-(length - 1), 0, 0, 0, 2, 2}; break;
                case kEast: box = {0, 0, 0, length - 1, 2, 2}; break;
            }
            box = at_foot(box, x, y, z);
            if (!b.list.collides(box)) break;
        }
        p.box = box;
        p.type = static_cast<u8>(PieceType::kMineShaftCorridor);
        p.orientation = static_cast<i8>(direction);
        const bool rails = random.next_int(3) == 0;
        p.own[kRails] = rails;
        p.own[kSpider] = !rails && random.next_int(23) == 0;
        p.own[kSections] = sections;
    }
    b.list.pieces.push_back(p);
    return static_cast<i32>(b.list.pieces.size() - 1);
}

// MineShaftCorridor.addChildren: one piece at its end - straight on, or to a side - and, unless it is
// the eighth of its line, branches to the sides between its sections.
void corridor_children(Building& b, const Box box, i32 orientation, i32 depth) {
    StartRandom& random = b.random;
    const i32 end = random.next_int(4);
    const i32 y = box.y0 - 1 + random.next_int(3);
    switch (orientation) {
        default:
            if (end <= 1)
                generate_and_add(b, box.x0, y, box.z0 - 1, orientation, depth);
            else if (end == 2)
                generate_and_add(b, box.x0 - 1, y, box.z0, kWest, depth);
            else
                generate_and_add(b, box.x1 + 1, y, box.z0, kEast, depth);
            break;
        case kSouth:
            if (end <= 1)
                generate_and_add(b, box.x0, y, box.z1 + 1, orientation, depth);
            else if (end == 2)
                generate_and_add(b, box.x0 - 1, y, box.z1 - 3, kWest, depth);
            else
                generate_and_add(b, box.x1 + 1, y, box.z1 - 3, kEast, depth);
            break;
        case kWest:
            if (end <= 1)
                generate_and_add(b, box.x0 - 1, y, box.z0, orientation, depth);
            else if (end == 2)
                generate_and_add(b, box.x0, y, box.z0 - 1, kNorth, depth);
            else
                generate_and_add(b, box.x0, y, box.z1 + 1, kSouth, depth);
            break;
        case kEast:
            if (end <= 1)
                generate_and_add(b, box.x1 + 1, y, box.z0, orientation, depth);
            else if (end == 2)
                generate_and_add(b, box.x1 - 3, y, box.z0 - 1, kNorth, depth);
            else
                generate_and_add(b, box.x1 - 3, y, box.z1 + 1, kSouth, depth);
            break;
    }
    if (depth >= 8) return;
    if (orientation == kNorth || orientation == kSouth) {
        for (i32 z = box.z0 + 3; z + 3 <= box.z1; z += 5) {
            const i32 selection = random.next_int(5);
            if (selection == 0)
                generate_and_add(b, box.x0 - 1, box.y0, z, kWest, depth + 1);
            else if (selection == 1)
                generate_and_add(b, box.x1 + 1, box.y0, z, kEast, depth + 1);
        }
    } else {
        for (i32 x = box.x0 + 3; x + 3 <= box.x1; x += 5) {
            const i32 selection = random.next_int(5);
            if (selection == 0)
                generate_and_add(b, x, box.y0, box.z0 - 1, kNorth, depth + 1);
            else if (selection == 1)
                generate_and_add(b, x, box.y0, box.z1 + 1, kSouth, depth + 1);
        }
    }
}

// MineShaftCrossing.addChildren: every way but back - and from an upper floor, each of the four by a draw.
void crossing_children(Building& b, const Box box, i32 direction, bool two_floored, i32 depth) {
    StartRandom& random = b.random;
    const auto north = [&](i32 y) { generate_and_add(b, box.x0 + 1, y, box.z0 - 1, kNorth, depth); };
    const auto south = [&](i32 y) { generate_and_add(b, box.x0 + 1, y, box.z1 + 1, kSouth, depth); };
    const auto west = [&](i32 y) { generate_and_add(b, box.x0 - 1, y, box.z0 + 1, kWest, depth); };
    const auto east = [&](i32 y) { generate_and_add(b, box.x1 + 1, y, box.z0 + 1, kEast, depth); };
    switch (direction) {
        default: north(box.y0), west(box.y0), east(box.y0); break;
        case kSouth: south(box.y0), west(box.y0), east(box.y0); break;
        case kWest: north(box.y0), south(box.y0), west(box.y0); break;
        case kEast: north(box.y0), south(box.y0), east(box.y0); break;
    }
    if (!two_floored) return;
    if (random.next_boolean()) north(box.y0 + 3 + 1);
    if (random.next_boolean()) west(box.y0 + 3 + 1);
    if (random.next_boolean()) east(box.y0 + 3 + 1);
    if (random.next_boolean()) south(box.y0 + 3 + 1);
}

// MineShaftStairs.addChildren: on, the way it goes.
void stairs_children(Building& b, const Box box, i32 orientation, i32 depth) {
    switch (orientation) {
        default: generate_and_add(b, box.x0, box.y0, box.z0 - 1, kNorth, depth); break;
        case kSouth: generate_and_add(b, box.x0, box.y0, box.z1 + 1, kSouth, depth); break;
        case kWest: generate_and_add(b, box.x0 - 1, box.y0, box.z0, kWest, depth); break;
        case kEast: generate_and_add(b, box.x1 + 1, box.y0, box.z0, kEast, depth); break;
    }
}

// MineshaftPieces.generateAndAddPiece. (The list grows under whoever holds a piece of it: what a
// piece's children are made from is copied first.)
i32 generate_and_add(Building& b, i32 x, i32 y, i32 z, i32 direction, i32 depth) {
    if (depth > 8) return -1;
    const Box& room = b.list.pieces[0].box;
    if (std::abs(x - room.x0) > 80 || std::abs(z - room.z0) > 80) return -1;
    const i32 made = create_piece(b, x, y, z, direction, depth + 1);
    if (made < 0) return -1;
    const Piece piece = b.list.pieces[static_cast<usize>(made)];
    switch (static_cast<PieceType>(piece.type)) {
        case PieceType::kMineShaftCorridor: corridor_children(b, piece.box, piece.orientation, piece.gen_depth); break;
        case PieceType::kMineShaftCrossing:
            crossing_children(b, piece.box, piece.own[kDirection], piece.own[kTwoFloored] != 0, piece.gen_depth);
            break;
        default: stairs_children(b, piece.box, piece.orientation, piece.gen_depth); break;
    }
    return made;
}

// MineShaftRoom.addChildren: along each of its four walls, pieces at places drawn one after the
// other - and where one came to be, an entrance in the wall.
void room_children(Building& b) {
    StartRandom& random = b.random;
    const Box box = b.list.pieces[0].box;
    const i32 depth = b.list.pieces[0].gen_depth;
    const i32 span_x = box.x1 - box.x0 + 1, span_z = box.z1 - box.z0 + 1;
    const i32 height_space = std::max((box.y1 - box.y0 + 1) - 3 - 1, 1);
    for (i32 side = 0; side < 4; ++side) {  // north, south, west, east
        const i32 span = side < 2 ? span_x : span_z;
        for (i32 pos = 0; pos < span; pos += 4) {
            pos += random.next_int(span);
            if (pos + 3 > span) break;
            const i32 y = box.y0 + random.next_int(height_space) + 1;
            i32 child = -1;
            switch (side) {
                case 0: child = generate_and_add(b, box.x0 + pos, y, box.z0 - 1, kNorth, depth); break;
                case 1: child = generate_and_add(b, box.x0 + pos, y, box.z1 + 1, kSouth, depth); break;
                case 2: child = generate_and_add(b, box.x0 - 1, y, box.z0 + pos, kWest, depth); break;
                default: child = generate_and_add(b, box.x1 + 1, y, box.z0 + pos, kEast, depth); break;
            }
            if (child < 0) continue;
            const Box c = b.list.pieces[static_cast<usize>(child)].box;
            switch (side) {
                case 0: b.entrances.push_back({c.x0, c.y0, box.z0, c.x1, c.y1, box.z0 + 1}); break;
                case 1: b.entrances.push_back({c.x0, c.y0, box.z1 - 1, c.x1, c.y1, box.z1}); break;
                case 2: b.entrances.push_back({box.x0, c.y0, c.z0, box.x0 + 1, c.y1, c.z1}); break;
                default: b.entrances.push_back({box.x1 - 1, c.y0, c.z0, box.x1, c.y1, c.z1}); break;
            }
        }
    }
}

}  // namespace

bool start_mineshaft(StartContext& ctx, u32 structure, StartRandom& random) {
    const st::Structure& s = st::kStructures[structure];
    const bool mesa = s.param == 1;
    random.next_double();
    Building b{random, {}, {}};
    // MineShaftRoom: seven to twelve blocks a side, from two blocks into the chunk.
    const i32 west = ctx.cx * 16 + 2, north = ctx.cz * 16 + 2;
    const i32 wide = random.next_int(6);
    const i32 high = random.next_int(6);
    const i32 deep = random.next_int(6);
    Piece room{};
    room.box = {west, 50, north, west + 7 + wide, 54 + high, north + 7 + deep};
    room.type = static_cast<u8>(PieceType::kMineShaftRoom);
    room.orientation = kNoDirection;
    b.list.pieces.push_back(room);
    room_children(b);

    // MineshaftStructure.generatePiecesAndAdjust: all of it up or down - in the badlands to between
    // the sea and the ground over its middle, elsewhere to under the sea (StructurePiecesBuilder.moveBelowSeaLevel).
    const Box around = b.list.box();
    i32 dy = 0;
    if (mesa) {
        const i32 mid_x = around.x0 + (around.x1 - around.x0 + 1) / 2, mid_y = around.y0 + (around.y1 - around.y0 + 1) / 2,
                  mid_z = around.z0 + (around.z1 - around.z0 + 1) / 2;
        const i32 surface = base_height(ctx.world, ctx.column, mid_x, mid_z, wg::kWorldSurfaceWg);
        const i32 target = surface <= settings::kSeaLevel
                               ? settings::kSeaLevel
                               : random.next_int(surface - settings::kSeaLevel + 1) + settings::kSeaLevel;
        dy = target - mid_y;
    } else {
        const i32 max_y = settings::kSeaLevel - 10;
        i32 top = (around.y1 - around.y0 + 1) + settings::kMinY + 1;
        if (top < max_y) top += random.next_int(max_y - top);
        dy = top - around.y1;
    }
    for (Piece& piece : b.list.pieces) piece.box.y0 += dy, piece.box.y1 += dy;
    for (Box& entrance : b.entrances) entrance.y0 += dy, entrance.y1 += dy;  // (MineShaftRoom.move)

    // (Structure.findValidGenerationPoint: the biome of the place the structure names - the middle of
    // the chunk's north edge, as far up as the pieces went.)
    if (!valid_biome(ctx, ctx.placements.biomes(structure), ctx.cx * 16 + 8, 50 + dy, ctx.cz * 16)) return false;

    std::vector<Piece>& pieces = b.list.pieces;
    pieces[0].own[kEntrances] = static_cast<i32>(pieces.size() * sizeof(Piece));
    pieces[0].own[kEntranceCount] = static_cast<i32>(b.entrances.size());
    std::vector<u8> held(pieces.size() * sizeof(Piece) + b.entrances.size() * sizeof(Box));
    std::memcpy(held.data(), pieces.data(), pieces.size() * sizeof(Piece));
    if (!b.entrances.empty())
        std::memcpy(held.data() + pieces.size() * sizeof(Piece), b.entrances.data(), b.entrances.size() * sizeof(Box));
    Box box = around;
    box.y0 += dy, box.y1 += dy;
    ctx.out.add(ctx.cx, ctx.cz, structure, static_cast<u32>(pieces.size()), box, held.data(), held.size());
    return true;
}

// ---------------------------------------------------------------------------- placing

namespace {

// MineShaftPiece.isInInvalidLocation: a piece is left out of a chunk where the middle of what it
// has there lies in a biome that keeps mineshafts out, or a liquid stands at the faces of the box
// one block around it.
bool in_invalid_location(Placing& p) {
    Region& region = p.region;
    const i32 x0 = std::max(p.box.x0 - 1, p.chunk.x0), y0 = std::max(p.box.y0 - 1, p.chunk.y0),
              z0 = std::max(p.box.z0 - 1, p.chunk.z0);
    const i32 x1 = std::min(p.box.x1 + 1, p.chunk.x1), y1 = std::min(p.box.y1 + 1, p.chunk.y1),
              z1 = std::min(p.box.z1 + 1, p.chunk.z1);
    const u32 biome = region.biome((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2);
    if (has(st::kMineshaftBlocking, biome)) return true;
    const auto liquid = [&](i32 x, i32 y, i32 z) { return in_state_set(ft::kSetLiquid, region.block(x, y, z)); };
    for (i32 x = x0; x <= x1; ++x)
        for (i32 z = z0; z <= z1; ++z)
            if (liquid(x, y0, z) || liquid(x, y1, z)) return true;
    for (i32 x = x0; x <= x1; ++x)
        for (i32 y = y0; y <= y1; ++y)
            if (liquid(x, y, z0) || liquid(x, y, z1)) return true;
    for (i32 z = z0; z <= z1; ++z)
        for (i32 y = y0; y <= y1; ++y)
            if (liquid(x0, y, z) || liquid(x1, y, z)) return true;
    return false;
}

void cave_air(Placing& p, i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1) {
    p.generate_box(x0, y0, z0, x1, y1, z1, ps::kCaveAir, ps::kCaveAir, false);
}

// MineShaftPiece.setPlanksBlock: a floor where there is none to stand on.
void set_planks(Placing& p, u16 planks, i32 x, i32 y, i32 z) {
    if (!p.is_interior(x, y, z)) return;
    const Region::Pos at = p.world_pos(x, y, z);
    if (!in_state_set(ft::kSetSturdy[kUp], p.region.block(at.x, at.y, at.z))) p.region.set_block(at.x, at.y, at.z, planks, 2);
}

// MineShaftRoom.postProcess
void place_room(Placing& p, const Piece& piece, const u8* held) {
    const Box& b = p.box;
    cave_air(p, b.x0, b.y0 + 1, b.z0, b.x1, std::min(b.y0 + 3, b.y1), b.z1);
    for (i32 i = 0; i < piece.own[kEntranceCount]; ++i) {
        Box e;
        std::memcpy(&e, held + piece.own[kEntrances] + static_cast<usize>(i) * sizeof(Box), sizeof e);
        cave_air(p, e.x0, e.y1 - 2, e.z0, e.x1, e.y1, e.z1);
    }
    p.generate_upper_half_sphere(b.x0, b.y0 + 4, b.z0, b.x1, b.y1, b.z1, ps::kCaveAir, false);
}

// MineShaftStairs.postProcess
void place_stairs(Placing& p) {
    cave_air(p, 0, 5, 0, 2, 7, 1);
    cave_air(p, 0, 0, 7, 2, 2, 8);
    for (i32 i = 0; i < 5; ++i) cave_air(p, 0, 5 - i - (i < 4 ? 1 : 0), 2 + i, 2, 7 - i, 2 + i);
}

// MineShaftCrossing.postProcess
void place_crossing(Placing& p, const Piece& piece, const Kind& kind) {
    const Box& b = p.box;
    if (piece.own[kTwoFloored]) {
        cave_air(p, b.x0 + 1, b.y0, b.z0, b.x1 - 1, b.y0 + 3 - 1, b.z1);
        cave_air(p, b.x0, b.y0, b.z0 + 1, b.x1, b.y0 + 3 - 1, b.z1 - 1);
        cave_air(p, b.x0 + 1, b.y1 - 2, b.z0, b.x1 - 1, b.y1, b.z1);
        cave_air(p, b.x0, b.y1 - 2, b.z0 + 1, b.x1, b.y1, b.z1 - 1);
        cave_air(p, b.x0 + 1, b.y0 + 3, b.z0 + 1, b.x1 - 1, b.y0 + 3, b.z1 - 1);
    } else {
        cave_air(p, b.x0 + 1, b.y0, b.z0, b.x1 - 1, b.y1, b.z1);
        cave_air(p, b.x0, b.y0, b.z0 + 1, b.x1, b.y1, b.z1 - 1);
    }
    // placeSupportPillar: a pillar in each corner that has a roof to hold.
    const auto pillar = [&](i32 x, i32 z) {
        if (!world::is_air(p.get_block(x, b.y1 + 1, z))) p.generate_box(x, b.y0, z, x, b.y1, z, kind.planks, ps::kCaveAir, false);
    };
    pillar(b.x0 + 1, b.z0 + 1);
    pillar(b.x0 + 1, b.z1 - 1);
    pillar(b.x1 - 1, b.z0 + 1);
    pillar(b.x1 - 1, b.z1 - 1);
    for (i32 x = b.x0; x <= b.x1; ++x)
        for (i32 z = b.z0; z <= b.z1; ++z) set_planks(p, kind.planks, x, b.y0 - 1, z);
}

// MineShaftCorridor.hasSturdyNeighbours: `count` of the six blocks around - those in the chunk - turn a whole face to it.
bool sturdy_neighbours(Placing& p, i32 x, i32 y, i32 z, i32 count) {
    const Region::Pos at = p.world_pos(x, y, z);
    i32 sturdy = 0;
    for (u32 d = 0; d < 6; ++d) {
        const i32 nx = at.x + world::kStepX[d], ny = at.y + world::kStepY[d], nz = at.z + world::kStepZ[d];
        if (!p.chunk.contains(nx, ny, nz)) continue;
        if (!in_state_set(ft::kSetSturdy[world::opposite(d)], p.region.block(nx, ny, nz))) continue;
        if (++sturdy >= count) return true;
    }
    return false;
}

// MineShaftCorridor.maybePlaceCobWeb
void maybe_cobweb(Placing& p, float probability, i32 x, i32 y, i32 z) {
    if (!p.is_interior(x, y, z)) return;
    if (!(p.random.next_float() < probability)) return;
    if (sturdy_neighbours(p, x, y, z, 2)) p.place_block(ps::kCobweb, x, y, z);
}

// MineShaftCorridor.placeSupport: two posts and a beam - whole or, one time in four, broken - under a roof.
void place_support(Placing& p, const Kind& kind, i32 x0, i32 y0, i32 z, i32 y1, i32 x1) {
    for (i32 x = x0; x <= x1; ++x)  // (isSupportingBox)
        if (world::is_air(p.get_block(x, y1 + 1, z))) return;
    p.generate_box(x0, y0, z, x0, y1 - 1, z, kind.fence_west, ps::kCaveAir, false);
    p.generate_box(x1, y0, z, x1, y1 - 1, z, kind.fence_east, ps::kCaveAir, false);
    if (p.random.next_int(4) == 0) {
        p.generate_box(x0, y1, z, x0, y1, z, kind.planks, ps::kCaveAir, false);
        p.generate_box(x1, y1, z, x1, y1, z, kind.planks, ps::kCaveAir, false);
    } else {
        p.generate_box(x0, y1, z, x1, y1, z, kind.planks, ps::kCaveAir, false);
        p.maybe_generate_block(0.05f, x0 + 1, y1, z - 1, ps::kWallTorchFacingSouth);
        p.maybe_generate_block(0.05f, x0 + 1, y1, z + 1, ps::kWallTorchFacingNorth);
    }
}

// MineShaftCorridor.createChest: a rail on the floor and on it a minecart with a chest, which names
// its loot. The cart is the tag it is to be made of - what it is, where, and the loot.
void create_minecart(Placing& p, i32 x, i32 y, i32 z) {
    Region& region = p.region;
    const Region::Pos at = p.world_pos(x, y, z);
    if (!p.chunk.contains(at.x, at.y, at.z) || !world::is_air(region.block(at.x, at.y, at.z)) ||
        world::is_air(region.block(at.x, at.y - 1, at.z)))
        return;
    const u16 rail = p.random.next_boolean() ? ps::kRailNorthSouth : ps::kRailEastWest;
    p.place_block(rail, x, y, z);
    const i64 seed = p.random.next_long();
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    w.put_string("id", "minecraft:chest_minecart");
    w.begin_list("Pos", nbt::kDouble, 3);
    w.put_double(static_cast<double>(at.x) + 0.5);
    w.put_double(static_cast<double>(at.y) + 0.5);
    w.put_double(static_cast<double>(at.z) + 0.5);
    w.begin_list("Rotation", nbt::kFloat, 2);
    w.put_float(0.0f);
    w.put_float(0.0f);
    w.put_string("LootTable", st::loot::kAbandonedMineshaft);
    if (seed != 0) w.put_long("LootTableSeed", seed);
    w.end_compound();
    region.add_entity(at.x, at.z, {tag.data, tag.len});
}

// MineShaftCorridor.fillPillarDownOrChainUp: under a floor of planks that hangs in the air, a
// pillar down to what will carry it - within twenty blocks, and not into lava - or else a post
// and a chain up to what it can hang from, within fifty: whichever is found first, looking a block
// further each way in turn.
void pillar_or_chain(Placing& p, const Kind& kind, i32 x, i32 y, i32 z) {
    Region& region = p.region;
    const Region::Pos at = p.world_pos(x, y, z);
    if (!p.chunk.contains(at.x, at.y, at.z)) return;
    const auto fill = [&](u16 state, i32 from, i32 to) {  // fillColumnBetween
        for (i32 py = from; py < to; ++py) region.set_block(at.x, py, at.z, state, 2);
    };
    bool below = true, above = true;
    for (i32 distance = 1; below || above; ++distance) {
        if (below) {
            const i32 py = at.y - distance;
            const u16 state = region.block(at.x, py, at.z);
            const bool empty = Placing::replaceable_by_structures(state) && !is_block(state, ps::kLava);
            if (!empty && in_state_set(ft::kSetSturdy[kUp], state)) {  // (canPlaceColumnOnTopOf)
                fill(kind.wood, py + 1, at.y);
                return;
            }
            below = distance <= 20 && empty && py > Region::kMinY + 1;
        }
        if (above) {
            const i32 py = at.y + distance;
            const u16 state = region.block(at.x, py, at.z);
            const bool empty = Placing::replaceable_by_structures(state);
            if (!empty && in_state_set(ft::kSetHangsChain, state)) {  // (canHangChainBelow)
                region.set_block(at.x, at.y + 1, at.z, kind.fence, 2);
                fill(ps::kIronChain, at.y + 2, py);
                return;
            }
            above = distance <= 50 && empty && py < Region::kMinY + Region::kHeight - 1;
        }
    }
}

// MineShaftCorridor.placeDoubleLowerOrUpperSupport
void double_support(Placing& p, const Kind& kind, i32 x, i32 y, i32 z) {
    if (is_block(p.get_block(x, y, z), kind.planks)) pillar_or_chain(p, kind, x, y, z);
    if (is_block(p.get_block(x + 2, y, z), kind.planks)) pillar_or_chain(p, kind, x + 2, y, z);
}

// MineShaftCorridor.postProcess
void place_corridor(Placing& p, const Piece& piece, const Kind& kind, const world::GenNote& key) {
    Region& region = p.region;
    const i32 sections = piece.own[kSections], length = sections * 5 - 1;
    const bool spider = piece.own[kSpider] != 0;
    cave_air(p, 0, 0, 0, 2, 1, length);
    p.generate_maybe_box(0.8f, 0, 2, 0, 2, 2, length, ps::kCaveAir, ps::kCaveAir, false, false);
    if (spider) p.generate_maybe_box(0.6f, 0, 0, 0, 2, 1, length, ps::kCobweb, ps::kCaveAir, false, true);
    // hasPlacedSpider: a corridor of spiders has one spawner, in whichever chunk of its two or four
    // first has a place for it - which the chunks it was placed in before say (world::GenNote).
    const i32 cx0 = piece.box.x0 >> 4, cz0 = piece.box.z0 >> 4, cx1 = piece.box.x1 >> 4, cz1 = piece.box.z1 >> 4;
    bool placed_spider = spider && region.latest_note(key, cx0, cz0, cx1, cz1) != nullptr;
    for (i32 section = 0; section < sections; ++section) {
        const i32 z = 2 + section * 5;
        place_support(p, kind, 0, 0, z, 2, 2);
        maybe_cobweb(p, 0.1f, 0, 2, z - 1);
        maybe_cobweb(p, 0.1f, 2, 2, z - 1);
        maybe_cobweb(p, 0.1f, 0, 2, z + 1);
        maybe_cobweb(p, 0.1f, 2, 2, z + 1);
        maybe_cobweb(p, 0.05f, 0, 2, z - 2);
        maybe_cobweb(p, 0.05f, 2, 2, z - 2);
        maybe_cobweb(p, 0.05f, 0, 2, z + 2);
        maybe_cobweb(p, 0.05f, 2, 2, z + 2);
        if (p.random.next_int(100) == 0) create_minecart(p, 2, 0, z - 1);
        if (p.random.next_int(100) == 0) create_minecart(p, 0, 0, z + 1);
        if (!spider || placed_spider) continue;
        const i32 spawner_z = z - 1 + p.random.next_int(3);
        const Region::Pos at = p.world_pos(1, 0, spawner_z);
        if (!p.chunk.contains(at.x, at.y, at.z) || !p.is_interior(1, 0, spawner_z)) continue;
        placed_spider = true;
        world::GenNote note = key;
        note.seq = 1;
        note.words[0] = 1;
        region.put_note(note, cx0, cz0, cx1, cz1);
        region.set_block(at.x, at.y, at.z, ps::kSpawner, 2);
        set_spawner(region, at, "minecraft:cave_spider");
    }
    for (i32 x = 0; x <= 2; ++x)
        for (i32 z = 0; z <= length; ++z) set_planks(p, kind.planks, x, -1, z);
    double_support(p, kind, 0, -1, 2);
    if (sections > 1) double_support(p, kind, 0, -1, length - 2);
    if (!piece.own[kRails]) return;
    for (i32 z = 0; z <= length; ++z) {
        const u16 floor = p.get_block(1, -1, z);
        if (world::is_air(floor) || !in_state_set(ft::kSetSolidRender, floor)) continue;
        const float probability = p.is_interior(1, 0, z) ? 0.7f : 0.9f;
        p.maybe_generate_block(probability, 1, 0, z, ps::kRailNorthSouth);
    }
}

}  // namespace

void place_mineshaft(Placing& p, const Piece& piece, const References::Of& of, u32 index) {
    const Kind& kind = kKinds[st::kStructures[of.start->structure].param];
    p.keep = kind.keep;
    if (in_invalid_location(p)) return;
    switch (static_cast<PieceType>(piece.type)) {
        case PieceType::kMineShaftRoom: place_room(p, piece, of.base + of.start->data); break;
        case PieceType::kMineShaftStairs: place_stairs(p); break;
        case PieceType::kMineShaftCrossing: place_crossing(p, piece, kind); break;
        default: place_corridor(p, piece, kind, note_key(*of.start, index)); break;
    }
}

void write_mineshaft(nbt::Writer& w, const Start& start, const Piece& piece, const u8* base) {
    w.put_int("MST", st::kStructures[start.structure].param);
    switch (static_cast<PieceType>(piece.type)) {
        case PieceType::kMineShaftRoom: {
            const u32 count = static_cast<u32>(piece.own[kEntranceCount]);
            w.begin_list("Entrances", count ? nbt::kIntArray : nbt::kEnd, count);
            for (u32 i = 0; i < count; ++i) {
                Box e;
                std::memcpy(&e, base + start.data + piece.own[kEntrances] + usize{i} * sizeof(Box), sizeof e);
                w.put_int(6);  // (an array of ints as a list holds it: how many, and they)
                for (const i32 v : {e.x0, e.y0, e.z0, e.x1, e.y1, e.z1}) w.put_int(v);
            }
            break;
        }
        case PieceType::kMineShaftCrossing:
            w.put_byte("tf", piece.own[kTwoFloored] ? 1 : 0);
            w.put_byte("D", static_cast<i8>(kData2d[piece.own[kDirection]]));
            break;
        case PieceType::kMineShaftCorridor:
            w.put_byte("hr", piece.own[kRails] ? 1 : 0);
            w.put_byte("sc", piece.own[kSpider] ? 1 : 0);
            w.put_byte("hps", 0);
            w.put_int("Num", piece.own[kSections]);
            break;
        default: break;
    }
}

}  // namespace worldgen
