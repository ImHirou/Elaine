// SPDX-License-Identifier: GPL-3.0-or-later
// The ocean monument (OceanMonumentStructure and OceanMonumentPieces of the 26.3 jar): one piece -
// the building, 58 blocks square - which is all a chunk saves of it, and the rooms within, which
// the building makes of its source again whenever it is read: a grid of five by five by three
// rooms, some walls between them closed at random while every room can still be reached from the
// entrance, and the rooms that are left dealt out to the kinds that fit - one that spans two or
// four of them where the openings allow, else a simple one.
//
// Here the rooms are made with the start and kept behind its one piece (Piece::own[kChildren]):
// each a Piece of its own, with the rooms of the grid it stands for as bits.
#include <bit>
#include <cstring>

#include "worldgen/placing.hpp"

namespace worldgen {

namespace {

// Piece::own of the building: where its rooms are - bytes from the start's pieces - and how many.
enum : u32 { kChildren, kChildCount };
// Piece::own of a room: its place in the grid, the design it drew, and the rooms of the grid it
// spans - the first its own - each as the bits of RoomDefinition: an opening on a side (the low six,
// by Direction's number), a room on a side (the next six).
enum : u32 { kIndex, kDesign, kRooms };
enum : u32 { kThisRoom = 0, kRoomAbove = 1 };
enum : u32 { kWestRoom = 0, kEastRoom = 1, kWestUpRoom = 2, kEastUpRoom = 3 };
enum : u32 { kSouthRoom = 0, kNorthRoom = 1, kSouthUpRoom = 2, kNorthUpRoom = 3 };

bool open(const Piece& piece, u32 room, i32 direction) { return (piece.own[kRooms + room] >> direction & 1) != 0; }
bool linked(const Piece& piece, u32 room, i32 direction) { return (piece.own[kRooms + room] >> (6 + direction) & 1) != 0; }

constexpr u16 kGray = ps::kPrismarine, kLight = ps::kPrismarineBricks, kBlack = ps::kDarkPrismarine, kLamp = ps::kSeaLantern;

// ---------------------------------------------------------------------------- how it starts

// OceanMonumentPieces.RoomDefinition
struct Room {
    i32 index = 0;
    Room* connections[6] = {};
    bool has_opening[6] = {};
    bool claimed = false, is_source = false;
    i32 scan_index = 0;

    void connect(i32 direction, Room& other) {
        connections[direction] = &other;
        other.connections[direction ^ 1] = this;  // (Direction.getOpposite: down and up, north and south, west and east)
    }
    void update_openings() {
        for (i32 i = 0; i < 6; ++i) has_opening[i] = connections[i] != nullptr;
    }
    // Whether the entrance can be reached from here through the openings that are left.
    bool find_source(i32 scan) {
        if (is_source) return true;
        scan_index = scan;
        for (i32 i = 0; i < 6; ++i)
            if (connections[i] && has_opening[i] && connections[i]->scan_index != scan && connections[i]->find_source(scan))
                return true;
        return false;
    }
    i32 bits() const {
        i32 made = 0;
        for (i32 i = 0; i < 6; ++i) made |= (has_opening[i] ? 1 : 0) << i | (connections[i] ? 1 : 0) << (6 + i);
        return made;
    }
};

constexpr i32 room_index(i32 x, i32 y, i32 z) { return y * 25 + z * 5 + x; }

// The building while it is made: MonumentBuilding's constructor.
struct Building {
    StartRandom& random;
    i32 orientation;
    Box box{};
    Room grid[75];
    bool exists[75] = {};
    Room roof, left_wing, right_wing;
    Room* source = nullptr;
    Room* core = nullptr;
    std::vector<Room*> rooms;
    std::vector<Piece> children;

    Building(StartRandom& source_of_it, i32 direction) : random(source_of_it), orientation(direction) {}

    // StructurePiece.getWorldPos, of the building.
    Region::Pos world_pos(i32 x, i32 y, i32 z) const {
        switch (orientation) {
            case kNorth: return {box.x0 + x, box.y0 + y, box.z1 - z};
            case kSouth: return {box.x0 + x, box.y0 + y, box.z0 + z};
            case kWest: return {box.x1 - z, box.y0 + y, box.z0 + x};
            default: return {box.x0 + z, box.y0 + y, box.z0 + x};
        }
    }
    Box from_corners(Region::Pos a, Region::Pos b) const {
        return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z),
                std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
    }

    // MonumentBuilding.generateRoomGraph
    void room_graph() {
        const auto make = [&](i32 x, i32 y, i32 z) {
            const i32 at = room_index(x, y, z);
            grid[at].index = at;
            exists[at] = true;
        };
        for (i32 x = 0; x < 5; ++x)
            for (i32 z = 0; z < 4; ++z) make(x, 0, z);
        for (i32 x = 0; x < 5; ++x)
            for (i32 z = 0; z < 4; ++z) make(x, 1, z);
        for (i32 x = 1; x < 4; ++x)
            for (i32 z = 0; z < 2; ++z) make(x, 2, z);
        source = &grid[room_index(2, 0, 0)];
        static constexpr i32 kStep[6][3] = {{0, -1, 0}, {0, 1, 0},  {0, 0, -1},
                                            {0, 0, 1},  {-1, 0, 0}, {1, 0, 0}};  // Direction.values()
        for (i32 x = 0; x < 5; ++x)
            for (i32 z = 0; z < 5; ++z)
                for (i32 y = 0; y < 3; ++y) {
                    const i32 at = room_index(x, y, z);
                    if (!exists[at]) continue;
                    for (i32 direction = 0; direction < 6; ++direction) {
                        const i32 nx = x + kStep[direction][0], ny = y + kStep[direction][1], nz = z + kStep[direction][2];
                        if (nx < 0 || nx >= 5 || nz < 0 || nz >= 5 || ny < 0 || ny >= 3) continue;
                        const i32 neighbour = room_index(nx, ny, nz);
                        if (!exists[neighbour]) continue;
                        // (The grid's z runs against the world's: north and south change places.)
                        grid[at].connect(nz == z ? direction : direction ^ 1, grid[neighbour]);
                    }
                }
        roof.index = 1003, left_wing.index = 1001, right_wing.index = 1002;
        grid[room_index(2, 2, 0)].connect(kUp, roof);
        grid[room_index(0, 1, 0)].connect(kSouth, left_wing);
        grid[room_index(4, 1, 0)].connect(kSouth, right_wing);
        roof.claimed = left_wing.claimed = right_wing.claimed = true;
        source->is_source = true;
        core = &grid[room_index(random.next_int(4), 0, 2)];
        core->claimed = true;
        core->connections[kEast]->claimed = true;
        core->connections[kNorth]->claimed = true;
        core->connections[kEast]->connections[kNorth]->claimed = true;
        core->connections[kUp]->claimed = true;
        core->connections[kEast]->connections[kUp]->claimed = true;
        core->connections[kNorth]->connections[kUp]->claimed = true;
        core->connections[kEast]->connections[kNorth]->connections[kUp]->claimed = true;
        for (i32 at = 0; at < 75; ++at) {
            if (!exists[at]) continue;
            grid[at].update_openings();
            rooms.push_back(&grid[at]);
        }
        roof.update_openings();
        // Util.shuffle
        for (usize i = rooms.size(); i > 1; --i)
            std::swap(rooms[i - 1], rooms[static_cast<usize>(random.next_int(static_cast<i32>(i)))]);
        // Walls: of every room up to two openings are closed, each one only if both its sides can
        // still be reached from the entrance.
        i32 scan = 1;
        for (Room* room : rooms) {
            for (i32 closed = 0, attempts = 0; closed < 2 && attempts < 5;) {
                ++attempts;
                const i32 f = random.next_int(6);
                if (!room->has_opening[f]) continue;
                Room& other = *room->connections[f];
                room->has_opening[f] = false;
                other.has_opening[f ^ 1] = false;
                if (room->find_source(++scan) && other.find_source(++scan)) {
                    ++closed;
                } else {
                    room->has_opening[f] = true;
                    other.has_opening[f ^ 1] = true;
                }
            }
        }
        rooms.push_back(&roof);
        rooms.push_back(&left_wing);
        rooms.push_back(&right_wing);
    }

    // OceanMonumentPiece's constructor for a piece of the grid: so many rooms wide, high and deep
    // from `room` - where that is in the building before the building's own place is added.
    Piece& add(PieceType type, const Room& room, i32 width, i32 height, i32 depth, std::initializer_list<const Room*> spans) {
        Piece p{};
        p.type = static_cast<u8>(type);
        p.orientation = static_cast<i8>(orientation);
        p.gen_depth = 1;
        const i32 x = room.index % 5, z = room.index / 5 % 5, y = room.index / 25;
        const bool along_z = orientation == kNorth || orientation == kSouth;
        Box b{0, 0, 0, (along_z ? width : depth) * 8 - 1, height * 4 - 1, (along_z ? depth : width) * 8 - 1};
        i32 dx = 0, dz = 0;
        switch (orientation) {
            case kNorth: dx = x * 8, dz = -(z + depth) * 8 + 1; break;
            case kSouth: dx = x * 8, dz = z * 8; break;
            case kWest: dx = -(z + depth) * 8 + 1, dz = x * 8; break;
            default: dx = z * 8, dz = x * 8; break;
        }
        p.box = {b.x0 + dx, b.y0 + y * 4, b.z0 + dz, b.x1 + dx, b.y1 + y * 4, b.z1 + dz};
        p.own[kIndex] = room.index;
        u32 slot = 0;
        for (const Room* of : spans) p.own[kRooms + slot++] = of->bits();
        children.push_back(p);
        return children.back();
    }

    // The rooms that are left, each to the first kind that fits it (MonumentRoomFitter, in the
    // order the building tries them).
    void fit(Room& room) {
        const auto free_on = [](const Room& r, i32 direction) {
            return r.has_opening[direction] && !r.connections[direction]->claimed;
        };
        if (free_on(room, kEast) && free_on(room, kUp) && free_on(*room.connections[kEast], kUp)) {  // FitDoubleXYRoom
            Room& east = *room.connections[kEast];
            Room& up = *room.connections[kUp];
            Room& east_up = *east.connections[kUp];
            room.claimed = east.claimed = up.claimed = east_up.claimed = true;
            add(PieceType::kOceanMonumentDoubleXyRoom, room, 2, 2, 1, {&room, &east, &up, &east_up});
        } else if (free_on(room, kNorth) && free_on(room, kUp) && free_on(*room.connections[kNorth], kUp)) {  // FitDoubleYZRoom
            Room& north = *room.connections[kNorth];
            Room& up = *room.connections[kUp];
            Room& north_up = *north.connections[kUp];
            room.claimed = north.claimed = up.claimed = north_up.claimed = true;
            add(PieceType::kOceanMonumentDoubleYzRoom, room, 1, 2, 2, {&room, &north, &up, &north_up});
        } else if (free_on(room, kNorth)) {  // FitDoubleZRoom
            Room& north = *room.connections[kNorth];
            room.claimed = north.claimed = true;
            add(PieceType::kOceanMonumentDoubleZRoom, room, 1, 1, 2, {&room, &north});
        } else if (free_on(room, kEast)) {  // FitDoubleXRoom
            Room& east = *room.connections[kEast];
            room.claimed = east.claimed = true;
            add(PieceType::kOceanMonumentDoubleXRoom, room, 2, 1, 1, {&room, &east});
        } else if (free_on(room, kUp)) {  // FitDoubleYRoom
            Room& up = *room.connections[kUp];
            room.claimed = up.claimed = true;
            add(PieceType::kOceanMonumentDoubleYRoom, room, 1, 2, 1, {&room, &up});
        } else if (!room.has_opening[kWest] && !room.has_opening[kEast] && !room.has_opening[kNorth] &&
                   !room.has_opening[kSouth] && !room.has_opening[kUp]) {  // FitSimpleTopRoom
            room.claimed = true;
            add(PieceType::kOceanMonumentSimpleTopRoom, room, 1, 1, 1, {&room});
        } else {  // FitSimpleRoom
            room.claimed = true;
            add(PieceType::kOceanMonumentSimpleRoom, room, 1, 1, 1, {&room}).own[kDesign] = random.next_int(3);
        }
    }

    void build() {
        room_graph();
        source->claimed = true;
        add(PieceType::kOceanMonumentEntryRoom, *source, 1, 1, 1, {source});
        add(PieceType::kOceanMonumentCoreRoom, *core, 2, 2, 2, {core});
        for (Room* room : rooms)
            if (!room->claimed && room->index < 75) fit(*room);
        const Region::Pos offset = world_pos(9, 0, 22);
        for (Piece& child : children) {
            child.box.x0 += offset.x, child.box.x1 += offset.x;
            child.box.y0 += offset.y, child.box.y1 += offset.y;
            child.box.z0 += offset.z, child.box.z1 += offset.z;
        }
        const auto apart = [&](PieceType type, Region::Pos a, Region::Pos b, i32 design) {
            Piece p{};
            p.type = static_cast<u8>(type);
            p.orientation = static_cast<i8>(orientation);
            p.gen_depth = 1;
            p.box = from_corners(a, b);
            p.own[kDesign] = design;
            children.push_back(p);
        };
        const i32 wing_random = random.next_int();
        apart(PieceType::kOceanMonumentWingRoom, world_pos(1, 1, 1), world_pos(23, 8, 21), wing_random & 1);
        apart(PieceType::kOceanMonumentWingRoom, world_pos(34, 1, 1), world_pos(56, 8, 21),
              static_cast<i32>(static_cast<u32>(wing_random) + 1u) & 1);
        apart(PieceType::kOceanMonumentPenthouse, world_pos(22, 13, 22), world_pos(35, 17, 35), 0);
    }
};

}  // namespace

// OceanMonumentStructure.findGenerationPoint: where every biome within 29 blocks of the chunk's
// middle - at the height of the sea, cell by cell - is one a monument may have around it.
bool start_monument(StartContext& ctx, u32 structure, StartRandom& random) {
    const i32 x = ctx.cx * 16 + 9, z = ctx.cz * 16 + 9, y = ctx.world.sea_level();
    for (i32 qz = (z - 29) >> 2; qz <= (z + 29) >> 2; ++qz)
        for (i32 qx = (x - 29) >> 2; qx <= (x + 29) >> 2; ++qx)
            for (i32 qy = (y - 29) >> 2; qy <= (y + 29) >> 2; ++qy)
                if (!has(st::kMonumentSurrounding, ctx.climate.biome(qx, qy, qz))) return false;
    // Structure.onTopOfChunkCenter, on the sea's floor.
    const u64* biomes = ctx.placements.biomes(structure);
    if (!could_exist_on_chunk_centre(ctx, biomes)) return false;
    const i32 mid_x = ctx.cx * 16 + 8, mid_z = ctx.cz * 16 + 8;
    if (!valid_biome(ctx, biomes, mid_x, first_occupied(ctx, mid_x, mid_z, wg::kOceanFloorWg), mid_z)) return false;

    // OceanMonumentStructure.createTopPiece
    Building b(random, random_direction(random));
    const i32 west = ctx.cx * 16 - 29, north = ctx.cz * 16 - 29;
    b.box = {west, 39, north, west + 57, 61, north + 57};
    b.build();
    Piece top{};
    top.type = static_cast<u8>(PieceType::kOceanMonumentBuilding);
    top.orientation = static_cast<i8>(b.orientation);
    top.box = b.box;
    top.own[kChildren] = static_cast<i32>(sizeof(Piece));
    top.own[kChildCount] = static_cast<i32>(b.children.size());
    std::vector<u8> held(sizeof(Piece) * (1 + b.children.size()));
    std::memcpy(held.data(), &top, sizeof top);
    std::memcpy(held.data() + sizeof top, b.children.data(), b.children.size() * sizeof(Piece));
    ctx.out.add(ctx.cx, ctx.cz, structure, 1, top.box, held.data(), held.size());
    return true;
}

// ---------------------------------------------------------------------------- placing

namespace {

// OceanMonumentPiece.generateWaterBox: water under the sea's level and air from there up, but for
// what is ice or water already.
void water_box(Placing& p, i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1) {
    for (i32 y = y0; y <= y1; ++y)
        for (i32 x = x0; x <= x1; ++x)
            for (i32 z = z0; z <= z1; ++z) {
                if (in(st::kSetMonumentKeeps, p.get_block(x, y, z))) continue;
                p.place_block(p.world_y(y) >= p.region.world().sea_level() ? ps::kAir : ps::kWater, x, y, z);
            }
}

// OceanMonumentPiece.generateBoxOnFillOnly
void box_on_fill(Placing& p, i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1, u16 state) {
    for (i32 y = y0; y <= y1; ++y)
        for (i32 x = x0; x <= x1; ++x)
            for (i32 z = z0; z <= z1; ++z)
                if (p.get_block(x, y, z) == ps::kWater) p.place_block(state, x, y, z);
}

// OceanMonumentPiece.generateDefaultFloor
void default_floor(Placing& p, i32 x_off, i32 z_off, bool down_opening) {
    if (down_opening) {
        p.generate_box(x_off + 0, 0, z_off + 0, x_off + 2, 0, (z_off + 8) - 1, kGray, kGray, false);
        p.generate_box(x_off + 5, 0, z_off + 0, (x_off + 8) - 1, 0, (z_off + 8) - 1, kGray, kGray, false);
        p.generate_box(x_off + 3, 0, z_off + 0, x_off + 4, 0, z_off + 2, kGray, kGray, false);
        p.generate_box(x_off + 3, 0, z_off + 5, x_off + 4, 0, (z_off + 8) - 1, kGray, kGray, false);
        p.generate_box(x_off + 3, 0, z_off + 2, x_off + 4, 0, z_off + 2, kLight, kLight, false);
        p.generate_box(x_off + 3, 0, z_off + 5, x_off + 4, 0, z_off + 5, kLight, kLight, false);
        p.generate_box(x_off + 2, 0, z_off + 3, x_off + 2, 0, z_off + 4, kLight, kLight, false);
        p.generate_box(x_off + 5, 0, z_off + 3, x_off + 5, 0, z_off + 4, kLight, kLight, false);
    } else {
        p.generate_box(x_off + 0, 0, z_off + 0, (x_off + 8) - 1, 0, (z_off + 8) - 1, kGray, kGray, false);
    }
}

// OceanMonumentPiece.chunkIntersects: whether a part of the piece's floor lies in the chunk.
bool chunk_intersects(Placing& p, i32 x0, i32 z0, i32 x1, i32 z1) {
    const i32 wx0 = p.world_x(x0, z0), wz0 = p.world_z(x0, z0), wx1 = p.world_x(x1, z1), wz1 = p.world_z(x1, z1);
    return p.chunk.x1 >= std::min(wx0, wx1) && p.chunk.x0 <= std::max(wx0, wx1) && p.chunk.z1 >= std::min(wz0, wz1) &&
           p.chunk.z0 <= std::max(wz0, wz1);
}

// OceanMonumentPiece.spawnElder: an elder guardian, as the tag it is to be made of - and what
// Mob.finalizeSpawn draws for it from the region's source.
void spawn_elder(Placing& p, i32 x, i32 y, i32 z) {
    const Region::Pos at = p.world_pos(x, y, z);
    if (!p.chunk.contains(at.x, at.y, at.z)) return;
    add_mob(p.region, "minecraft:elder_guardian", at);
    finalize_mob(p.region.random());
}

// MonumentBuilding.generateWing
void wing(Placing& p, bool is_flipped, i32 xoff) {
    if (chunk_intersects(p, xoff, 0, xoff + 23, 20)) {
        p.generate_box(xoff + 0, 0, 0, xoff + 24, 0, 20, kGray, kGray, false);
        water_box(p, xoff + 0, 1, 0, xoff + 24, 10, 20);
        for (i32 i = 0; i < 4; ++i) {
            p.generate_box(xoff + i, i + 1, i, xoff + i, i + 1, 20, kLight, kLight, false);
            p.generate_box((xoff + i) + 7, i + 5, i + 7, (xoff + i) + 7, i + 5, 20, kLight, kLight, false);
            p.generate_box((xoff + 17) - i, i + 5, i + 7, (xoff + 17) - i, i + 5, 20, kLight, kLight, false);
            p.generate_box((xoff + 24) - i, i + 1, i, (xoff + 24) - i, i + 1, 20, kLight, kLight, false);
            p.generate_box((xoff + i) + 1, i + 1, i, (xoff + 23) - i, i + 1, i, kLight, kLight, false);
            p.generate_box((xoff + i) + 8, i + 5, i + 7, (xoff + 16) - i, i + 5, i + 7, kLight, kLight, false);
        }
        p.generate_box(xoff + 4, 4, 4, xoff + 6, 4, 20, kGray, kGray, false);
        p.generate_box(xoff + 7, 4, 4, xoff + 17, 4, 6, kGray, kGray, false);
        p.generate_box(xoff + 18, 4, 4, xoff + 20, 4, 20, kGray, kGray, false);
        p.generate_box(xoff + 11, 8, 11, xoff + 13, 8, 20, kGray, kGray, false);
        p.place_block(kLight, xoff + 12, 9, 12);
        p.place_block(kLight, xoff + 12, 9, 15);
        p.place_block(kLight, xoff + 12, 9, 18);
        i32 left_pos = xoff + (is_flipped ? 19 : 5);
        i32 right_pos = xoff + (is_flipped ? 5 : 19);
        for (i32 z = 20; z >= 5; z -= 3) {
            p.place_block(kLight, left_pos, 5, z);
        }
        for (i32 z = 19; z >= 7; z -= 3) {
            p.place_block(kLight, right_pos, 5, z);
        }
        for (i32 i = 0; i < 4; ++i) {
            i32 pos = (is_flipped ? (xoff + 24) - (17 - (i * 3)) : (xoff + 17) - (i * 3));
            p.place_block(kLight, pos, 5, 5);
        }
        p.place_block(kLight, right_pos, 5, 5);
        p.generate_box(xoff + 11, 1, 12, xoff + 13, 7, 12, kGray, kGray, false);
        p.generate_box(xoff + 12, 1, 11, xoff + 12, 7, 13, kGray, kGray, false);
    }
}

// MonumentBuilding.generateEntranceArchs
void entrance_archs(Placing& p) {
    if (chunk_intersects(p, 22, 5, 35, 17)) {
        water_box(p, 25, 0, 0, 32, 8, 20);
        for (i32 i = 0; i < 4; ++i) {
            p.generate_box(24, 2, 5 + (i * 4), 24, 4, 5 + (i * 4), kLight, kLight, false);
            p.generate_box(22, 4, 5 + (i * 4), 23, 4, 5 + (i * 4), kLight, kLight, false);
            p.place_block(kLight, 25, 5, 5 + (i * 4));
            p.place_block(kLight, 26, 6, 5 + (i * 4));
            p.place_block(kLamp, 26, 5, 5 + (i * 4));
            p.generate_box(33, 2, 5 + (i * 4), 33, 4, 5 + (i * 4), kLight, kLight, false);
            p.generate_box(34, 4, 5 + (i * 4), 35, 4, 5 + (i * 4), kLight, kLight, false);
            p.place_block(kLight, 32, 5, 5 + (i * 4));
            p.place_block(kLight, 31, 6, 5 + (i * 4));
            p.place_block(kLamp, 31, 5, 5 + (i * 4));
            p.generate_box(27, 6, 5 + (i * 4), 30, 6, 5 + (i * 4), kGray, kGray, false);
        }
    }
}

// MonumentBuilding.generateEntranceWall
void entrance_wall(Placing& p) {
    if (chunk_intersects(p, 15, 20, 42, 21)) {
        p.generate_box(15, 0, 21, 42, 0, 21, kGray, kGray, false);
        water_box(p, 26, 1, 21, 31, 3, 21);
        p.generate_box(21, 12, 21, 36, 12, 21, kGray, kGray, false);
        p.generate_box(17, 11, 21, 40, 11, 21, kGray, kGray, false);
        p.generate_box(16, 10, 21, 41, 10, 21, kGray, kGray, false);
        p.generate_box(15, 7, 21, 42, 9, 21, kGray, kGray, false);
        p.generate_box(16, 6, 21, 41, 6, 21, kGray, kGray, false);
        p.generate_box(17, 5, 21, 40, 5, 21, kGray, kGray, false);
        p.generate_box(21, 4, 21, 36, 4, 21, kGray, kGray, false);
        p.generate_box(22, 3, 21, 26, 3, 21, kGray, kGray, false);
        p.generate_box(31, 3, 21, 35, 3, 21, kGray, kGray, false);
        p.generate_box(23, 2, 21, 25, 2, 21, kGray, kGray, false);
        p.generate_box(32, 2, 21, 34, 2, 21, kGray, kGray, false);
        p.generate_box(28, 4, 20, 29, 4, 21, kLight, kLight, false);
        p.place_block(kLight, 27, 3, 21);
        p.place_block(kLight, 30, 3, 21);
        p.place_block(kLight, 26, 2, 21);
        p.place_block(kLight, 31, 2, 21);
        p.place_block(kLight, 25, 1, 21);
        p.place_block(kLight, 32, 1, 21);
        for (i32 i = 0; i < 7; ++i) {
            p.place_block(kBlack, 28 - i, 6 + i, 21);
            p.place_block(kBlack, 29 + i, 6 + i, 21);
        }
        for (i32 i = 0; i < 4; ++i) {
            p.place_block(kBlack, 28 - i, 9 + i, 21);
            p.place_block(kBlack, 29 + i, 9 + i, 21);
        }
        p.place_block(kBlack, 28, 12, 21);
        p.place_block(kBlack, 29, 12, 21);
        for (i32 i = 0; i < 3; ++i) {
            p.place_block(kBlack, 22 - (i * 2), 8, 21);
            p.place_block(kBlack, 22 - (i * 2), 9, 21);
            p.place_block(kBlack, 35 + (i * 2), 8, 21);
            p.place_block(kBlack, 35 + (i * 2), 9, 21);
        }
        water_box(p, 15, 13, 21, 42, 15, 21);
        water_box(p, 15, 1, 21, 15, 6, 21);
        water_box(p, 16, 1, 21, 16, 5, 21);
        water_box(p, 17, 1, 21, 20, 4, 21);
        water_box(p, 21, 1, 21, 21, 3, 21);
        water_box(p, 22, 1, 21, 22, 2, 21);
        water_box(p, 23, 1, 21, 24, 1, 21);
        water_box(p, 42, 1, 21, 42, 6, 21);
        water_box(p, 41, 1, 21, 41, 5, 21);
        water_box(p, 37, 1, 21, 40, 4, 21);
        water_box(p, 36, 1, 21, 36, 3, 21);
        water_box(p, 33, 1, 21, 34, 1, 21);
        water_box(p, 35, 1, 21, 35, 2, 21);
    }
}

// MonumentBuilding.generateRoofPiece
void roof_piece(Placing& p) {
    if (chunk_intersects(p, 21, 21, 36, 36)) {
        p.generate_box(21, 0, 22, 36, 0, 36, kGray, kGray, false);
        water_box(p, 21, 1, 22, 36, 23, 36);
        for (i32 i = 0; i < 4; ++i) {
            p.generate_box(21 + i, 13 + i, 21 + i, 36 - i, 13 + i, 21 + i, kLight, kLight, false);
            p.generate_box(21 + i, 13 + i, 36 - i, 36 - i, 13 + i, 36 - i, kLight, kLight, false);
            p.generate_box(21 + i, 13 + i, 22 + i, 21 + i, 13 + i, 35 - i, kLight, kLight, false);
            p.generate_box(36 - i, 13 + i, 22 + i, 36 - i, 13 + i, 35 - i, kLight, kLight, false);
        }
        p.generate_box(25, 16, 25, 32, 16, 32, kGray, kGray, false);
        p.generate_box(25, 17, 25, 25, 19, 25, kLight, kLight, false);
        p.generate_box(32, 17, 25, 32, 19, 25, kLight, kLight, false);
        p.generate_box(25, 17, 32, 25, 19, 32, kLight, kLight, false);
        p.generate_box(32, 17, 32, 32, 19, 32, kLight, kLight, false);
        p.place_block(kLight, 26, 20, 26);
        p.place_block(kLight, 27, 21, 27);
        p.place_block(kLamp, 27, 20, 27);
        p.place_block(kLight, 26, 20, 31);
        p.place_block(kLight, 27, 21, 30);
        p.place_block(kLamp, 27, 20, 30);
        p.place_block(kLight, 31, 20, 31);
        p.place_block(kLight, 30, 21, 30);
        p.place_block(kLamp, 30, 20, 30);
        p.place_block(kLight, 31, 20, 26);
        p.place_block(kLight, 30, 21, 27);
        p.place_block(kLamp, 30, 20, 27);
        p.generate_box(28, 21, 27, 29, 21, 27, kGray, kGray, false);
        p.generate_box(27, 21, 28, 27, 21, 29, kGray, kGray, false);
        p.generate_box(28, 21, 30, 29, 21, 30, kGray, kGray, false);
        p.generate_box(30, 21, 28, 30, 21, 29, kGray, kGray, false);
    }
}

// MonumentBuilding.generateLowerWall
void lower_wall(Placing& p) {
    if (chunk_intersects(p, 0, 21, 6, 58)) {
        p.generate_box(0, 0, 21, 6, 0, 57, kGray, kGray, false);
        water_box(p, 0, 1, 21, 6, 7, 57);
        p.generate_box(4, 4, 21, 6, 4, 53, kGray, kGray, false);
        for (i32 i = 0; i < 4; ++i) {
            p.generate_box(i, i + 1, 21, i, i + 1, 57 - i, kLight, kLight, false);
        }
        for (i32 z = 23; z < 53; z += 3) {
            p.place_block(kLight, 5, 5, z);
        }
        p.place_block(kLight, 5, 5, 52);
        for (i32 i = 0; i < 4; ++i) {
            p.generate_box(i, i + 1, 21, i, i + 1, 57 - i, kLight, kLight, false);
        }
        p.generate_box(4, 1, 52, 6, 3, 52, kGray, kGray, false);
        p.generate_box(5, 1, 51, 5, 3, 53, kGray, kGray, false);
    }
    if (chunk_intersects(p, 51, 21, 58, 58)) {
        p.generate_box(51, 0, 21, 57, 0, 57, kGray, kGray, false);
        water_box(p, 51, 1, 21, 57, 7, 57);
        p.generate_box(51, 4, 21, 53, 4, 53, kGray, kGray, false);
        for (i32 i = 0; i < 4; ++i) {
            p.generate_box(57 - i, i + 1, 21, 57 - i, i + 1, 57 - i, kLight, kLight, false);
        }
        for (i32 z = 23; z < 53; z += 3) {
            p.place_block(kLight, 52, 5, z);
        }
        p.place_block(kLight, 52, 5, 52);
        p.generate_box(51, 1, 52, 53, 3, 52, kGray, kGray, false);
        p.generate_box(52, 1, 51, 52, 3, 53, kGray, kGray, false);
    }
    if (chunk_intersects(p, 0, 51, 57, 57)) {
        p.generate_box(7, 0, 51, 50, 0, 57, kGray, kGray, false);
        water_box(p, 7, 1, 51, 50, 10, 57);
        for (i32 i = 0; i < 4; ++i) {
            p.generate_box(i + 1, i + 1, 57 - i, 56 - i, i + 1, 57 - i, kLight, kLight, false);
        }
    }
}

// MonumentBuilding.generateMiddleWall
void middle_wall(Placing& p) {
    if (chunk_intersects(p, 7, 21, 13, 50)) {
        p.generate_box(7, 0, 21, 13, 0, 50, kGray, kGray, false);
        water_box(p, 7, 1, 21, 13, 10, 50);
        p.generate_box(11, 8, 21, 13, 8, 53, kGray, kGray, false);
        for (i32 i = 0; i < 4; ++i) {
            p.generate_box(i + 7, i + 5, 21, i + 7, i + 5, 54, kLight, kLight, false);
        }
        for (i32 z = 21; z <= 45; z += 3) {
            p.place_block(kLight, 12, 9, z);
        }
    }
    if (chunk_intersects(p, 44, 21, 50, 54)) {
        p.generate_box(44, 0, 21, 50, 0, 50, kGray, kGray, false);
        water_box(p, 44, 1, 21, 50, 10, 50);
        p.generate_box(44, 8, 21, 46, 8, 53, kGray, kGray, false);
        for (i32 i = 0; i < 4; ++i) {
            p.generate_box(50 - i, i + 5, 21, 50 - i, i + 5, 54, kLight, kLight, false);
        }
        for (i32 z = 21; z <= 45; z += 3) {
            p.place_block(kLight, 45, 9, z);
        }
    }
    if (chunk_intersects(p, 8, 44, 49, 54)) {
        p.generate_box(14, 0, 44, 43, 0, 50, kGray, kGray, false);
        water_box(p, 14, 1, 44, 43, 10, 50);
        for (i32 x = 12; x <= 45; x += 3) {
            p.place_block(kLight, x, 9, 45);
            p.place_block(kLight, x, 9, 52);
            if (x != 12 && x != 18 && x != 24 && x != 33 && x != 39 && x != 45) continue;
            p.place_block(kLight, x, 9, 47);
            p.place_block(kLight, x, 9, 50);
            p.place_block(kLight, x, 10, 45);
            p.place_block(kLight, x, 10, 46);
            p.place_block(kLight, x, 10, 51);
            p.place_block(kLight, x, 10, 52);
            p.place_block(kLight, x, 11, 47);
            p.place_block(kLight, x, 11, 50);
            p.place_block(kLight, x, 12, 48);
            p.place_block(kLight, x, 12, 49);
        }
        for (i32 i = 0; i < 3; ++i) {
            p.generate_box(8 + i, 5 + i, 54, 49 - i, 5 + i, 54, kGray, kGray, false);
        }
        p.generate_box(11, 8, 54, 46, 8, 54, kLight, kLight, false);
        p.generate_box(14, 8, 44, 43, 8, 53, kGray, kGray, false);
    }
}

// MonumentBuilding.generateUpperWall
void upper_wall(Placing& p) {
    if (chunk_intersects(p, 14, 21, 20, 43)) {
        p.generate_box(14, 0, 21, 20, 0, 43, kGray, kGray, false);
        water_box(p, 14, 1, 22, 20, 14, 43);
        p.generate_box(18, 12, 22, 20, 12, 39, kGray, kGray, false);
        p.generate_box(18, 12, 21, 20, 12, 21, kLight, kLight, false);
        for (i32 i = 0; i < 4; ++i) {
            p.generate_box(i + 14, i + 9, 21, i + 14, i + 9, 43 - i, kLight, kLight, false);
        }
        for (i32 z = 23; z <= 39; z += 3) {
            p.place_block(kLight, 19, 13, z);
        }
    }
    if (chunk_intersects(p, 37, 21, 43, 43)) {
        p.generate_box(37, 0, 21, 43, 0, 43, kGray, kGray, false);
        water_box(p, 37, 1, 22, 43, 14, 43);
        p.generate_box(37, 12, 22, 39, 12, 39, kGray, kGray, false);
        p.generate_box(37, 12, 21, 39, 12, 21, kLight, kLight, false);
        for (i32 i = 0; i < 4; ++i) {
            p.generate_box(43 - i, i + 9, 21, 43 - i, i + 9, 43 - i, kLight, kLight, false);
        }
        for (i32 z = 23; z <= 39; z += 3) {
            p.place_block(kLight, 38, 13, z);
        }
    }
    if (chunk_intersects(p, 15, 37, 42, 43)) {
        p.generate_box(21, 0, 37, 36, 0, 43, kGray, kGray, false);
        water_box(p, 21, 1, 37, 36, 14, 43);
        p.generate_box(21, 12, 37, 36, 12, 39, kGray, kGray, false);
        for (i32 i = 0; i < 4; ++i) {
            p.generate_box(15 + i, i + 9, 43 - i, 42 - i, i + 9, 43 - i, kLight, kLight, false);
        }
        for (i32 x = 21; x <= 36; x += 3) {
            p.place_block(kLight, x, 13, 38);
        }
    }
}

// OceanMonumentEntryRoom.postProcess
void place_entry_room(Placing& p, const Piece& piece) {
    p.generate_box(0, 3, 0, 2, 3, 7, kLight, kLight, false);
    p.generate_box(5, 3, 0, 7, 3, 7, kLight, kLight, false);
    p.generate_box(0, 2, 0, 1, 2, 7, kLight, kLight, false);
    p.generate_box(6, 2, 0, 7, 2, 7, kLight, kLight, false);
    p.generate_box(0, 1, 0, 0, 1, 7, kLight, kLight, false);
    p.generate_box(7, 1, 0, 7, 1, 7, kLight, kLight, false);
    p.generate_box(0, 1, 7, 7, 3, 7, kLight, kLight, false);
    p.generate_box(1, 1, 0, 2, 3, 0, kLight, kLight, false);
    p.generate_box(5, 1, 0, 6, 3, 0, kLight, kLight, false);
    if (open(piece, kThisRoom, kNorth)) {
        water_box(p, 3, 1, 7, 4, 2, 7);
    }
    if (open(piece, kThisRoom, kWest)) {
        water_box(p, 0, 1, 3, 1, 2, 4);
    }
    if (open(piece, kThisRoom, kEast)) {
        water_box(p, 6, 1, 3, 7, 2, 4);
    }
}

// OceanMonumentCoreRoom.postProcess
void place_core_room(Placing& p, const Piece& piece) {
    box_on_fill(p, 1, 8, 0, 14, 8, 14, kGray);
    u16 block = kLight;
    p.generate_box(0, 7, 0, 0, 7, 15, block, block, false);
    p.generate_box(15, 7, 0, 15, 7, 15, block, block, false);
    p.generate_box(1, 7, 0, 15, 7, 0, block, block, false);
    p.generate_box(1, 7, 15, 14, 7, 15, block, block, false);
    for (i32 y = 1; y <= 6; ++y) {
        block = y == 2 || y == 6 ? kGray : kLight;
        for (i32 x = 0; x <= 15; x += 15) {
            p.generate_box(x, y, 0, x, y, 1, block, block, false);
            p.generate_box(x, y, 6, x, y, 9, block, block, false);
            p.generate_box(x, y, 14, x, y, 15, block, block, false);
        }
        p.generate_box(1, y, 0, 1, y, 0, block, block, false);
        p.generate_box(6, y, 0, 9, y, 0, block, block, false);
        p.generate_box(14, y, 0, 14, y, 0, block, block, false);
        p.generate_box(1, y, 15, 14, y, 15, block, block, false);
    }
    p.generate_box(6, 3, 6, 9, 6, 9, kBlack, kBlack, false);
    p.generate_box(7, 4, 7, 8, 5, 8, ps::kGoldBlock, ps::kGoldBlock, false);
    for (i32 y = 3; y <= 6; y += 3) {
        for (i32 x = 6; x <= 9; x += 3) {
            p.place_block(kLamp, x, y, 6);
            p.place_block(kLamp, x, y, 9);
        }
    }
    p.generate_box(5, 1, 6, 5, 2, 6, kLight, kLight, false);
    p.generate_box(5, 1, 9, 5, 2, 9, kLight, kLight, false);
    p.generate_box(10, 1, 6, 10, 2, 6, kLight, kLight, false);
    p.generate_box(10, 1, 9, 10, 2, 9, kLight, kLight, false);
    p.generate_box(6, 1, 5, 6, 2, 5, kLight, kLight, false);
    p.generate_box(9, 1, 5, 9, 2, 5, kLight, kLight, false);
    p.generate_box(6, 1, 10, 6, 2, 10, kLight, kLight, false);
    p.generate_box(9, 1, 10, 9, 2, 10, kLight, kLight, false);
    p.generate_box(5, 2, 5, 5, 6, 5, kLight, kLight, false);
    p.generate_box(5, 2, 10, 5, 6, 10, kLight, kLight, false);
    p.generate_box(10, 2, 5, 10, 6, 5, kLight, kLight, false);
    p.generate_box(10, 2, 10, 10, 6, 10, kLight, kLight, false);
    p.generate_box(5, 7, 1, 5, 7, 6, kLight, kLight, false);
    p.generate_box(10, 7, 1, 10, 7, 6, kLight, kLight, false);
    p.generate_box(5, 7, 9, 5, 7, 14, kLight, kLight, false);
    p.generate_box(10, 7, 9, 10, 7, 14, kLight, kLight, false);
    p.generate_box(1, 7, 5, 6, 7, 5, kLight, kLight, false);
    p.generate_box(1, 7, 10, 6, 7, 10, kLight, kLight, false);
    p.generate_box(9, 7, 5, 14, 7, 5, kLight, kLight, false);
    p.generate_box(9, 7, 10, 14, 7, 10, kLight, kLight, false);
    p.generate_box(2, 1, 2, 2, 1, 3, kLight, kLight, false);
    p.generate_box(3, 1, 2, 3, 1, 2, kLight, kLight, false);
    p.generate_box(13, 1, 2, 13, 1, 3, kLight, kLight, false);
    p.generate_box(12, 1, 2, 12, 1, 2, kLight, kLight, false);
    p.generate_box(2, 1, 12, 2, 1, 13, kLight, kLight, false);
    p.generate_box(3, 1, 13, 3, 1, 13, kLight, kLight, false);
    p.generate_box(13, 1, 12, 13, 1, 13, kLight, kLight, false);
    p.generate_box(12, 1, 13, 12, 1, 13, kLight, kLight, false);
}

// OceanMonumentDoubleXRoom.postProcess
void place_double_x_room(Placing& p, const Piece& piece) {
    if (piece.own[kIndex] / 25 > 0) {
        default_floor(p, 8, 0, open(piece, kEastRoom, kDown));
        default_floor(p, 0, 0, open(piece, kWestRoom, kDown));
    }
    if (!linked(piece, kWestRoom, kUp)) {
        box_on_fill(p, 1, 4, 1, 7, 4, 6, kGray);
    }
    if (!linked(piece, kEastRoom, kUp)) {
        box_on_fill(p, 8, 4, 1, 14, 4, 6, kGray);
    }
    p.generate_box(0, 3, 0, 0, 3, 7, kLight, kLight, false);
    p.generate_box(15, 3, 0, 15, 3, 7, kLight, kLight, false);
    p.generate_box(1, 3, 0, 15, 3, 0, kLight, kLight, false);
    p.generate_box(1, 3, 7, 14, 3, 7, kLight, kLight, false);
    p.generate_box(0, 2, 0, 0, 2, 7, kGray, kGray, false);
    p.generate_box(15, 2, 0, 15, 2, 7, kGray, kGray, false);
    p.generate_box(1, 2, 0, 15, 2, 0, kGray, kGray, false);
    p.generate_box(1, 2, 7, 14, 2, 7, kGray, kGray, false);
    p.generate_box(0, 1, 0, 0, 1, 7, kLight, kLight, false);
    p.generate_box(15, 1, 0, 15, 1, 7, kLight, kLight, false);
    p.generate_box(1, 1, 0, 15, 1, 0, kLight, kLight, false);
    p.generate_box(1, 1, 7, 14, 1, 7, kLight, kLight, false);
    p.generate_box(5, 1, 0, 10, 1, 4, kLight, kLight, false);
    p.generate_box(6, 2, 0, 9, 2, 3, kGray, kGray, false);
    p.generate_box(5, 3, 0, 10, 3, 4, kLight, kLight, false);
    p.place_block(kLamp, 6, 2, 3);
    p.place_block(kLamp, 9, 2, 3);
    if (open(piece, kWestRoom, kSouth)) {
        water_box(p, 3, 1, 0, 4, 2, 0);
    }
    if (open(piece, kWestRoom, kNorth)) {
        water_box(p, 3, 1, 7, 4, 2, 7);
    }
    if (open(piece, kWestRoom, kWest)) {
        water_box(p, 0, 1, 3, 0, 2, 4);
    }
    if (open(piece, kEastRoom, kSouth)) {
        water_box(p, 11, 1, 0, 12, 2, 0);
    }
    if (open(piece, kEastRoom, kNorth)) {
        water_box(p, 11, 1, 7, 12, 2, 7);
    }
    if (open(piece, kEastRoom, kEast)) {
        water_box(p, 15, 1, 3, 15, 2, 4);
    }
}

// OceanMonumentDoubleXYRoom.postProcess
void place_double_xy_room(Placing& p, const Piece& piece) {
    if (piece.own[kIndex] / 25 > 0) {
        default_floor(p, 8, 0, open(piece, kEastRoom, kDown));
        default_floor(p, 0, 0, open(piece, kWestRoom, kDown));
    }
    if (!linked(piece, kWestUpRoom, kUp)) {
        box_on_fill(p, 1, 8, 1, 7, 8, 6, kGray);
    }
    if (!linked(piece, kEastUpRoom, kUp)) {
        box_on_fill(p, 8, 8, 1, 14, 8, 6, kGray);
    }
    for (i32 y = 1; y <= 7; ++y) {
        const u16 block = y == 2 || y == 6 ? kGray : kLight;
        p.generate_box(0, y, 0, 0, y, 7, block, block, false);
        p.generate_box(15, y, 0, 15, y, 7, block, block, false);
        p.generate_box(1, y, 0, 15, y, 0, block, block, false);
        p.generate_box(1, y, 7, 14, y, 7, block, block, false);
    }
    p.generate_box(2, 1, 3, 2, 7, 4, kLight, kLight, false);
    p.generate_box(3, 1, 2, 4, 7, 2, kLight, kLight, false);
    p.generate_box(3, 1, 5, 4, 7, 5, kLight, kLight, false);
    p.generate_box(13, 1, 3, 13, 7, 4, kLight, kLight, false);
    p.generate_box(11, 1, 2, 12, 7, 2, kLight, kLight, false);
    p.generate_box(11, 1, 5, 12, 7, 5, kLight, kLight, false);
    p.generate_box(5, 1, 3, 5, 3, 4, kLight, kLight, false);
    p.generate_box(10, 1, 3, 10, 3, 4, kLight, kLight, false);
    p.generate_box(5, 7, 2, 10, 7, 5, kLight, kLight, false);
    p.generate_box(5, 5, 2, 5, 7, 2, kLight, kLight, false);
    p.generate_box(10, 5, 2, 10, 7, 2, kLight, kLight, false);
    p.generate_box(5, 5, 5, 5, 7, 5, kLight, kLight, false);
    p.generate_box(10, 5, 5, 10, 7, 5, kLight, kLight, false);
    p.place_block(kLight, 6, 6, 2);
    p.place_block(kLight, 9, 6, 2);
    p.place_block(kLight, 6, 6, 5);
    p.place_block(kLight, 9, 6, 5);
    p.generate_box(5, 4, 3, 6, 4, 4, kLight, kLight, false);
    p.generate_box(9, 4, 3, 10, 4, 4, kLight, kLight, false);
    p.place_block(kLamp, 5, 4, 2);
    p.place_block(kLamp, 5, 4, 5);
    p.place_block(kLamp, 10, 4, 2);
    p.place_block(kLamp, 10, 4, 5);
    if (open(piece, kWestRoom, kSouth)) {
        water_box(p, 3, 1, 0, 4, 2, 0);
    }
    if (open(piece, kWestRoom, kNorth)) {
        water_box(p, 3, 1, 7, 4, 2, 7);
    }
    if (open(piece, kWestRoom, kWest)) {
        water_box(p, 0, 1, 3, 0, 2, 4);
    }
    if (open(piece, kEastRoom, kSouth)) {
        water_box(p, 11, 1, 0, 12, 2, 0);
    }
    if (open(piece, kEastRoom, kNorth)) {
        water_box(p, 11, 1, 7, 12, 2, 7);
    }
    if (open(piece, kEastRoom, kEast)) {
        water_box(p, 15, 1, 3, 15, 2, 4);
    }
    if (open(piece, kWestUpRoom, kSouth)) {
        water_box(p, 3, 5, 0, 4, 6, 0);
    }
    if (open(piece, kWestUpRoom, kNorth)) {
        water_box(p, 3, 5, 7, 4, 6, 7);
    }
    if (open(piece, kWestUpRoom, kWest)) {
        water_box(p, 0, 5, 3, 0, 6, 4);
    }
    if (open(piece, kEastUpRoom, kSouth)) {
        water_box(p, 11, 5, 0, 12, 6, 0);
    }
    if (open(piece, kEastUpRoom, kNorth)) {
        water_box(p, 11, 5, 7, 12, 6, 7);
    }
    if (open(piece, kEastUpRoom, kEast)) {
        water_box(p, 15, 5, 3, 15, 6, 4);
    }
}

// OceanMonumentDoubleYRoom.postProcess
void place_double_y_room(Placing& p, const Piece& piece) {
    if (piece.own[kIndex] / 25 > 0) {
        default_floor(p, 0, 0, open(piece, kThisRoom, kDown));
    }
    if (!linked(piece, kRoomAbove, kUp)) {
        box_on_fill(p, 1, 8, 1, 6, 8, 6, kGray);
    }
    p.generate_box(0, 4, 0, 0, 4, 7, kLight, kLight, false);
    p.generate_box(7, 4, 0, 7, 4, 7, kLight, kLight, false);
    p.generate_box(1, 4, 0, 6, 4, 0, kLight, kLight, false);
    p.generate_box(1, 4, 7, 6, 4, 7, kLight, kLight, false);
    p.generate_box(2, 4, 1, 2, 4, 2, kLight, kLight, false);
    p.generate_box(1, 4, 2, 1, 4, 2, kLight, kLight, false);
    p.generate_box(5, 4, 1, 5, 4, 2, kLight, kLight, false);
    p.generate_box(6, 4, 2, 6, 4, 2, kLight, kLight, false);
    p.generate_box(2, 4, 5, 2, 4, 6, kLight, kLight, false);
    p.generate_box(1, 4, 5, 1, 4, 5, kLight, kLight, false);
    p.generate_box(5, 4, 5, 5, 4, 6, kLight, kLight, false);
    p.generate_box(6, 4, 5, 6, 4, 5, kLight, kLight, false);
    // The lower room, then the one above it.
    u32 room = kThisRoom;
    for (i32 y = 1; y <= 5; y += 4) {
        i32 z = 0;
        if (open(piece, room, kSouth)) {
            p.generate_box(2, y, z, 2, y + 2, z, kLight, kLight, false);
            p.generate_box(5, y, z, 5, y + 2, z, kLight, kLight, false);
            p.generate_box(3, y + 2, z, 4, y + 2, z, kLight, kLight, false);
        } else {
            p.generate_box(0, y, z, 7, y + 2, z, kLight, kLight, false);
            p.generate_box(0, y + 1, z, 7, y + 1, z, kGray, kGray, false);
        }
        z = 7;
        if (open(piece, room, kNorth)) {
            p.generate_box(2, y, z, 2, y + 2, z, kLight, kLight, false);
            p.generate_box(5, y, z, 5, y + 2, z, kLight, kLight, false);
            p.generate_box(3, y + 2, z, 4, y + 2, z, kLight, kLight, false);
        } else {
            p.generate_box(0, y, z, 7, y + 2, z, kLight, kLight, false);
            p.generate_box(0, y + 1, z, 7, y + 1, z, kGray, kGray, false);
        }
        i32 x = 0;
        if (open(piece, room, kWest)) {
            p.generate_box(x, y, 2, x, y + 2, 2, kLight, kLight, false);
            p.generate_box(x, y, 5, x, y + 2, 5, kLight, kLight, false);
            p.generate_box(x, y + 2, 3, x, y + 2, 4, kLight, kLight, false);
        } else {
            p.generate_box(x, y, 0, x, y + 2, 7, kLight, kLight, false);
            p.generate_box(x, y + 1, 0, x, y + 1, 7, kGray, kGray, false);
        }
        x = 7;
        if (open(piece, room, kEast)) {
            p.generate_box(x, y, 2, x, y + 2, 2, kLight, kLight, false);
            p.generate_box(x, y, 5, x, y + 2, 5, kLight, kLight, false);
            p.generate_box(x, y + 2, 3, x, y + 2, 4, kLight, kLight, false);
        } else {
            p.generate_box(x, y, 0, x, y + 2, 7, kLight, kLight, false);
            p.generate_box(x, y + 1, 0, x, y + 1, 7, kGray, kGray, false);
        }
        room = kRoomAbove;
    }
}

// OceanMonumentDoubleYZRoom.postProcess
void place_double_yz_room(Placing& p, const Piece& piece) {
    if (piece.own[kIndex] / 25 > 0) {
        default_floor(p, 0, 8, open(piece, kNorthRoom, kDown));
        default_floor(p, 0, 0, open(piece, kSouthRoom, kDown));
    }
    if (!linked(piece, kSouthUpRoom, kUp)) {
        box_on_fill(p, 1, 8, 1, 6, 8, 7, kGray);
    }
    if (!linked(piece, kNorthUpRoom, kUp)) {
        box_on_fill(p, 1, 8, 8, 6, 8, 14, kGray);
    }
    for (i32 y = 1; y <= 7; ++y) {
        const u16 block = y == 2 || y == 6 ? kGray : kLight;
        p.generate_box(0, y, 0, 0, y, 15, block, block, false);
        p.generate_box(7, y, 0, 7, y, 15, block, block, false);
        p.generate_box(1, y, 0, 6, y, 0, block, block, false);
        p.generate_box(1, y, 15, 6, y, 15, block, block, false);
    }
    for (i32 y = 1; y <= 7; ++y) {
        const u16 block = y == 2 || y == 6 ? kLamp : kBlack;
        p.generate_box(3, y, 7, 4, y, 8, block, block, false);
    }
    if (open(piece, kSouthRoom, kSouth)) {
        water_box(p, 3, 1, 0, 4, 2, 0);
    }
    if (open(piece, kSouthRoom, kEast)) {
        water_box(p, 7, 1, 3, 7, 2, 4);
    }
    if (open(piece, kSouthRoom, kWest)) {
        water_box(p, 0, 1, 3, 0, 2, 4);
    }
    if (open(piece, kNorthRoom, kNorth)) {
        water_box(p, 3, 1, 15, 4, 2, 15);
    }
    if (open(piece, kNorthRoom, kWest)) {
        water_box(p, 0, 1, 11, 0, 2, 12);
    }
    if (open(piece, kNorthRoom, kEast)) {
        water_box(p, 7, 1, 11, 7, 2, 12);
    }
    if (open(piece, kSouthUpRoom, kSouth)) {
        water_box(p, 3, 5, 0, 4, 6, 0);
    }
    if (open(piece, kSouthUpRoom, kEast)) {
        water_box(p, 7, 5, 3, 7, 6, 4);
        p.generate_box(5, 4, 2, 6, 4, 5, kLight, kLight, false);
        p.generate_box(6, 1, 2, 6, 3, 2, kLight, kLight, false);
        p.generate_box(6, 1, 5, 6, 3, 5, kLight, kLight, false);
    }
    if (open(piece, kSouthUpRoom, kWest)) {
        water_box(p, 0, 5, 3, 0, 6, 4);
        p.generate_box(1, 4, 2, 2, 4, 5, kLight, kLight, false);
        p.generate_box(1, 1, 2, 1, 3, 2, kLight, kLight, false);
        p.generate_box(1, 1, 5, 1, 3, 5, kLight, kLight, false);
    }
    if (open(piece, kNorthUpRoom, kNorth)) {
        water_box(p, 3, 5, 15, 4, 6, 15);
    }
    if (open(piece, kNorthUpRoom, kWest)) {
        water_box(p, 0, 5, 11, 0, 6, 12);
        p.generate_box(1, 4, 10, 2, 4, 13, kLight, kLight, false);
        p.generate_box(1, 1, 10, 1, 3, 10, kLight, kLight, false);
        p.generate_box(1, 1, 13, 1, 3, 13, kLight, kLight, false);
    }
    if (open(piece, kNorthUpRoom, kEast)) {
        water_box(p, 7, 5, 11, 7, 6, 12);
        p.generate_box(5, 4, 10, 6, 4, 13, kLight, kLight, false);
        p.generate_box(6, 1, 10, 6, 3, 10, kLight, kLight, false);
        p.generate_box(6, 1, 13, 6, 3, 13, kLight, kLight, false);
    }
}

// OceanMonumentDoubleZRoom.postProcess
void place_double_z_room(Placing& p, const Piece& piece) {
    if (piece.own[kIndex] / 25 > 0) {
        default_floor(p, 0, 8, open(piece, kNorthRoom, kDown));
        default_floor(p, 0, 0, open(piece, kSouthRoom, kDown));
    }
    if (!linked(piece, kSouthRoom, kUp)) {
        box_on_fill(p, 1, 4, 1, 6, 4, 7, kGray);
    }
    if (!linked(piece, kNorthRoom, kUp)) {
        box_on_fill(p, 1, 4, 8, 6, 4, 14, kGray);
    }
    p.generate_box(0, 3, 0, 0, 3, 15, kLight, kLight, false);
    p.generate_box(7, 3, 0, 7, 3, 15, kLight, kLight, false);
    p.generate_box(1, 3, 0, 7, 3, 0, kLight, kLight, false);
    p.generate_box(1, 3, 15, 6, 3, 15, kLight, kLight, false);
    p.generate_box(0, 2, 0, 0, 2, 15, kGray, kGray, false);
    p.generate_box(7, 2, 0, 7, 2, 15, kGray, kGray, false);
    p.generate_box(1, 2, 0, 7, 2, 0, kGray, kGray, false);
    p.generate_box(1, 2, 15, 6, 2, 15, kGray, kGray, false);
    p.generate_box(0, 1, 0, 0, 1, 15, kLight, kLight, false);
    p.generate_box(7, 1, 0, 7, 1, 15, kLight, kLight, false);
    p.generate_box(1, 1, 0, 7, 1, 0, kLight, kLight, false);
    p.generate_box(1, 1, 15, 6, 1, 15, kLight, kLight, false);
    p.generate_box(1, 1, 1, 1, 1, 2, kLight, kLight, false);
    p.generate_box(6, 1, 1, 6, 1, 2, kLight, kLight, false);
    p.generate_box(1, 3, 1, 1, 3, 2, kLight, kLight, false);
    p.generate_box(6, 3, 1, 6, 3, 2, kLight, kLight, false);
    p.generate_box(1, 1, 13, 1, 1, 14, kLight, kLight, false);
    p.generate_box(6, 1, 13, 6, 1, 14, kLight, kLight, false);
    p.generate_box(1, 3, 13, 1, 3, 14, kLight, kLight, false);
    p.generate_box(6, 3, 13, 6, 3, 14, kLight, kLight, false);
    p.generate_box(2, 1, 6, 2, 3, 6, kLight, kLight, false);
    p.generate_box(5, 1, 6, 5, 3, 6, kLight, kLight, false);
    p.generate_box(2, 1, 9, 2, 3, 9, kLight, kLight, false);
    p.generate_box(5, 1, 9, 5, 3, 9, kLight, kLight, false);
    p.generate_box(3, 2, 6, 4, 2, 6, kLight, kLight, false);
    p.generate_box(3, 2, 9, 4, 2, 9, kLight, kLight, false);
    p.generate_box(2, 2, 7, 2, 2, 8, kLight, kLight, false);
    p.generate_box(5, 2, 7, 5, 2, 8, kLight, kLight, false);
    p.place_block(kLamp, 2, 2, 5);
    p.place_block(kLamp, 5, 2, 5);
    p.place_block(kLamp, 2, 2, 10);
    p.place_block(kLamp, 5, 2, 10);
    p.place_block(kLight, 2, 3, 5);
    p.place_block(kLight, 5, 3, 5);
    p.place_block(kLight, 2, 3, 10);
    p.place_block(kLight, 5, 3, 10);
    if (open(piece, kSouthRoom, kSouth)) {
        water_box(p, 3, 1, 0, 4, 2, 0);
    }
    if (open(piece, kSouthRoom, kEast)) {
        water_box(p, 7, 1, 3, 7, 2, 4);
    }
    if (open(piece, kSouthRoom, kWest)) {
        water_box(p, 0, 1, 3, 0, 2, 4);
    }
    if (open(piece, kNorthRoom, kNorth)) {
        water_box(p, 3, 1, 15, 4, 2, 15);
    }
    if (open(piece, kNorthRoom, kWest)) {
        water_box(p, 0, 1, 11, 0, 2, 12);
    }
    if (open(piece, kNorthRoom, kEast)) {
        water_box(p, 7, 1, 11, 7, 2, 12);
    }
}

// OceanMonumentPenthouse.postProcess
void place_penthouse(Placing& p, const Piece& piece) {
    p.generate_box(2, -1, 2, 11, -1, 11, kLight, kLight, false);
    p.generate_box(0, -1, 0, 1, -1, 11, kGray, kGray, false);
    p.generate_box(12, -1, 0, 13, -1, 11, kGray, kGray, false);
    p.generate_box(2, -1, 0, 11, -1, 1, kGray, kGray, false);
    p.generate_box(2, -1, 12, 11, -1, 13, kGray, kGray, false);
    p.generate_box(0, 0, 0, 0, 0, 13, kLight, kLight, false);
    p.generate_box(13, 0, 0, 13, 0, 13, kLight, kLight, false);
    p.generate_box(1, 0, 0, 12, 0, 0, kLight, kLight, false);
    p.generate_box(1, 0, 13, 12, 0, 13, kLight, kLight, false);
    for (i32 i = 2; i <= 11; i += 3) {
        p.place_block(kLamp, 0, 0, i);
        p.place_block(kLamp, 13, 0, i);
        p.place_block(kLamp, i, 0, 0);
    }
    p.generate_box(2, 0, 3, 4, 0, 9, kLight, kLight, false);
    p.generate_box(9, 0, 3, 11, 0, 9, kLight, kLight, false);
    p.generate_box(4, 0, 9, 9, 0, 11, kLight, kLight, false);
    p.place_block(kLight, 5, 0, 8);
    p.place_block(kLight, 8, 0, 8);
    p.place_block(kLight, 10, 0, 10);
    p.place_block(kLight, 3, 0, 10);
    p.generate_box(3, 0, 3, 3, 0, 7, kBlack, kBlack, false);
    p.generate_box(10, 0, 3, 10, 0, 7, kBlack, kBlack, false);
    p.generate_box(6, 0, 10, 7, 0, 10, kBlack, kBlack, false);
    i32 x = 3;
    for (i32 i = 0; i < 2; ++i) {
        for (i32 z = 2; z <= 8; z += 3) {
            p.generate_box(x, 0, z, x, 2, z, kLight, kLight, false);
        }
        x = 10;
    }
    p.generate_box(5, 0, 10, 5, 2, 10, kLight, kLight, false);
    p.generate_box(8, 0, 10, 8, 2, 10, kLight, kLight, false);
    p.generate_box(6, -1, 7, 7, -1, 8, kBlack, kBlack, false);
    water_box(p, 6, -1, 3, 7, -1, 4);
    spawn_elder(p, 6, 1, 6);
}

// OceanMonumentSimpleRoom.postProcess
void place_simple_room(Placing& p, const Piece& piece) {
    if (piece.own[kIndex] / 25 > 0) {
        default_floor(p, 0, 0, open(piece, kThisRoom, kDown));
    }
    if (!linked(piece, kThisRoom, kUp)) {
        box_on_fill(p, 1, 4, 1, 6, 4, 6, kGray);
    }
    bool center_pillar = (piece.own[kDesign] != 0 && p.random.next_boolean() && !open(piece, kThisRoom, kDown) &&
                          !open(piece, kThisRoom, kUp) && std::popcount(static_cast<u32>(piece.own[kRooms]) & 63u) > 1);
    if (piece.own[kDesign] == 0) {
        p.generate_box(0, 1, 0, 2, 1, 2, kLight, kLight, false);
        p.generate_box(0, 3, 0, 2, 3, 2, kLight, kLight, false);
        p.generate_box(0, 2, 0, 0, 2, 2, kGray, kGray, false);
        p.generate_box(1, 2, 0, 2, 2, 0, kGray, kGray, false);
        p.place_block(kLamp, 1, 2, 1);
        p.generate_box(5, 1, 0, 7, 1, 2, kLight, kLight, false);
        p.generate_box(5, 3, 0, 7, 3, 2, kLight, kLight, false);
        p.generate_box(7, 2, 0, 7, 2, 2, kGray, kGray, false);
        p.generate_box(5, 2, 0, 6, 2, 0, kGray, kGray, false);
        p.place_block(kLamp, 6, 2, 1);
        p.generate_box(0, 1, 5, 2, 1, 7, kLight, kLight, false);
        p.generate_box(0, 3, 5, 2, 3, 7, kLight, kLight, false);
        p.generate_box(0, 2, 5, 0, 2, 7, kGray, kGray, false);
        p.generate_box(1, 2, 7, 2, 2, 7, kGray, kGray, false);
        p.place_block(kLamp, 1, 2, 6);
        p.generate_box(5, 1, 5, 7, 1, 7, kLight, kLight, false);
        p.generate_box(5, 3, 5, 7, 3, 7, kLight, kLight, false);
        p.generate_box(7, 2, 5, 7, 2, 7, kGray, kGray, false);
        p.generate_box(5, 2, 7, 6, 2, 7, kGray, kGray, false);
        p.place_block(kLamp, 6, 2, 6);
        if (open(piece, kThisRoom, kSouth)) {
            p.generate_box(3, 3, 0, 4, 3, 0, kLight, kLight, false);
        } else {
            p.generate_box(3, 3, 0, 4, 3, 1, kLight, kLight, false);
            p.generate_box(3, 2, 0, 4, 2, 0, kGray, kGray, false);
            p.generate_box(3, 1, 0, 4, 1, 1, kLight, kLight, false);
        }
        if (open(piece, kThisRoom, kNorth)) {
            p.generate_box(3, 3, 7, 4, 3, 7, kLight, kLight, false);
        } else {
            p.generate_box(3, 3, 6, 4, 3, 7, kLight, kLight, false);
            p.generate_box(3, 2, 7, 4, 2, 7, kGray, kGray, false);
            p.generate_box(3, 1, 6, 4, 1, 7, kLight, kLight, false);
        }
        if (open(piece, kThisRoom, kWest)) {
            p.generate_box(0, 3, 3, 0, 3, 4, kLight, kLight, false);
        } else {
            p.generate_box(0, 3, 3, 1, 3, 4, kLight, kLight, false);
            p.generate_box(0, 2, 3, 0, 2, 4, kGray, kGray, false);
            p.generate_box(0, 1, 3, 1, 1, 4, kLight, kLight, false);
        }
        if (open(piece, kThisRoom, kEast)) {
            p.generate_box(7, 3, 3, 7, 3, 4, kLight, kLight, false);
        } else {
            p.generate_box(6, 3, 3, 7, 3, 4, kLight, kLight, false);
            p.generate_box(7, 2, 3, 7, 2, 4, kGray, kGray, false);
            p.generate_box(6, 1, 3, 7, 1, 4, kLight, kLight, false);
        }
    } else if (piece.own[kDesign] == 1) {
        p.generate_box(2, 1, 2, 2, 3, 2, kLight, kLight, false);
        p.generate_box(2, 1, 5, 2, 3, 5, kLight, kLight, false);
        p.generate_box(5, 1, 5, 5, 3, 5, kLight, kLight, false);
        p.generate_box(5, 1, 2, 5, 3, 2, kLight, kLight, false);
        p.place_block(kLamp, 2, 2, 2);
        p.place_block(kLamp, 2, 2, 5);
        p.place_block(kLamp, 5, 2, 5);
        p.place_block(kLamp, 5, 2, 2);
        p.generate_box(0, 1, 0, 1, 3, 0, kLight, kLight, false);
        p.generate_box(0, 1, 1, 0, 3, 1, kLight, kLight, false);
        p.generate_box(0, 1, 7, 1, 3, 7, kLight, kLight, false);
        p.generate_box(0, 1, 6, 0, 3, 6, kLight, kLight, false);
        p.generate_box(6, 1, 7, 7, 3, 7, kLight, kLight, false);
        p.generate_box(7, 1, 6, 7, 3, 6, kLight, kLight, false);
        p.generate_box(6, 1, 0, 7, 3, 0, kLight, kLight, false);
        p.generate_box(7, 1, 1, 7, 3, 1, kLight, kLight, false);
        p.place_block(kGray, 1, 2, 0);
        p.place_block(kGray, 0, 2, 1);
        p.place_block(kGray, 1, 2, 7);
        p.place_block(kGray, 0, 2, 6);
        p.place_block(kGray, 6, 2, 7);
        p.place_block(kGray, 7, 2, 6);
        p.place_block(kGray, 6, 2, 0);
        p.place_block(kGray, 7, 2, 1);
        if (!open(piece, kThisRoom, kSouth)) {
            p.generate_box(1, 3, 0, 6, 3, 0, kLight, kLight, false);
            p.generate_box(1, 2, 0, 6, 2, 0, kGray, kGray, false);
            p.generate_box(1, 1, 0, 6, 1, 0, kLight, kLight, false);
        }
        if (!open(piece, kThisRoom, kNorth)) {
            p.generate_box(1, 3, 7, 6, 3, 7, kLight, kLight, false);
            p.generate_box(1, 2, 7, 6, 2, 7, kGray, kGray, false);
            p.generate_box(1, 1, 7, 6, 1, 7, kLight, kLight, false);
        }
        if (!open(piece, kThisRoom, kWest)) {
            p.generate_box(0, 3, 1, 0, 3, 6, kLight, kLight, false);
            p.generate_box(0, 2, 1, 0, 2, 6, kGray, kGray, false);
            p.generate_box(0, 1, 1, 0, 1, 6, kLight, kLight, false);
        }
        if (!open(piece, kThisRoom, kEast)) {
            p.generate_box(7, 3, 1, 7, 3, 6, kLight, kLight, false);
            p.generate_box(7, 2, 1, 7, 2, 6, kGray, kGray, false);
            p.generate_box(7, 1, 1, 7, 1, 6, kLight, kLight, false);
        }
    } else if (piece.own[kDesign] == 2) {
        p.generate_box(0, 1, 0, 0, 1, 7, kLight, kLight, false);
        p.generate_box(7, 1, 0, 7, 1, 7, kLight, kLight, false);
        p.generate_box(1, 1, 0, 6, 1, 0, kLight, kLight, false);
        p.generate_box(1, 1, 7, 6, 1, 7, kLight, kLight, false);
        p.generate_box(0, 2, 0, 0, 2, 7, kBlack, kBlack, false);
        p.generate_box(7, 2, 0, 7, 2, 7, kBlack, kBlack, false);
        p.generate_box(1, 2, 0, 6, 2, 0, kBlack, kBlack, false);
        p.generate_box(1, 2, 7, 6, 2, 7, kBlack, kBlack, false);
        p.generate_box(0, 3, 0, 0, 3, 7, kLight, kLight, false);
        p.generate_box(7, 3, 0, 7, 3, 7, kLight, kLight, false);
        p.generate_box(1, 3, 0, 6, 3, 0, kLight, kLight, false);
        p.generate_box(1, 3, 7, 6, 3, 7, kLight, kLight, false);
        p.generate_box(0, 1, 3, 0, 2, 4, kBlack, kBlack, false);
        p.generate_box(7, 1, 3, 7, 2, 4, kBlack, kBlack, false);
        p.generate_box(3, 1, 0, 4, 2, 0, kBlack, kBlack, false);
        p.generate_box(3, 1, 7, 4, 2, 7, kBlack, kBlack, false);
        if (open(piece, kThisRoom, kSouth)) {
            water_box(p, 3, 1, 0, 4, 2, 0);
        }
        if (open(piece, kThisRoom, kNorth)) {
            water_box(p, 3, 1, 7, 4, 2, 7);
        }
        if (open(piece, kThisRoom, kWest)) {
            water_box(p, 0, 1, 3, 0, 2, 4);
        }
        if (open(piece, kThisRoom, kEast)) {
            water_box(p, 7, 1, 3, 7, 2, 4);
        }
    }
    if (center_pillar) {
        p.generate_box(3, 1, 3, 4, 1, 4, kLight, kLight, false);
        p.generate_box(3, 2, 3, 4, 2, 4, kGray, kGray, false);
        p.generate_box(3, 3, 3, 4, 3, 4, kLight, kLight, false);
    }
}

// OceanMonumentSimpleTopRoom.postProcess
void place_simple_top_room(Placing& p, const Piece& piece) {
    if (piece.own[kIndex] / 25 > 0) {
        default_floor(p, 0, 0, open(piece, kThisRoom, kDown));
    }
    if (!linked(piece, kThisRoom, kUp)) {
        box_on_fill(p, 1, 4, 1, 6, 4, 6, kGray);
    }
    for (i32 x = 1; x <= 6; ++x) {
        for (i32 z = 1; z <= 6; ++z) {
            if (p.random.next_int(3) != 0) {
                i32 y0 = 2 + (p.random.next_int(4) == 0 ? 0 : 1);
                u16 wet_sponge = ps::kWetSponge;
                p.generate_box(x, y0, z, x, 3, z, wet_sponge, wet_sponge, false);
            }
        }
    }
    p.generate_box(0, 1, 0, 0, 1, 7, kLight, kLight, false);
    p.generate_box(7, 1, 0, 7, 1, 7, kLight, kLight, false);
    p.generate_box(1, 1, 0, 6, 1, 0, kLight, kLight, false);
    p.generate_box(1, 1, 7, 6, 1, 7, kLight, kLight, false);
    p.generate_box(0, 2, 0, 0, 2, 7, kBlack, kBlack, false);
    p.generate_box(7, 2, 0, 7, 2, 7, kBlack, kBlack, false);
    p.generate_box(1, 2, 0, 6, 2, 0, kBlack, kBlack, false);
    p.generate_box(1, 2, 7, 6, 2, 7, kBlack, kBlack, false);
    p.generate_box(0, 3, 0, 0, 3, 7, kLight, kLight, false);
    p.generate_box(7, 3, 0, 7, 3, 7, kLight, kLight, false);
    p.generate_box(1, 3, 0, 6, 3, 0, kLight, kLight, false);
    p.generate_box(1, 3, 7, 6, 3, 7, kLight, kLight, false);
    p.generate_box(0, 1, 3, 0, 2, 4, kBlack, kBlack, false);
    p.generate_box(7, 1, 3, 7, 2, 4, kBlack, kBlack, false);
    p.generate_box(3, 1, 0, 4, 2, 0, kBlack, kBlack, false);
    p.generate_box(3, 1, 7, 4, 2, 7, kBlack, kBlack, false);
    if (open(piece, kThisRoom, kSouth)) {
        water_box(p, 3, 1, 0, 4, 2, 0);
    }
}

// OceanMonumentWingRoom.postProcess
void place_wing_room(Placing& p, const Piece& piece) {
    if (piece.own[kDesign] == 0) {
        for (i32 i = 0; i < 4; ++i) {
            p.generate_box(10 - i, 3 - i, 20 - i, 12 + i, 3 - i, 20, kLight, kLight, false);
        }
        p.generate_box(7, 0, 6, 15, 0, 16, kLight, kLight, false);
        p.generate_box(6, 0, 6, 6, 3, 20, kLight, kLight, false);
        p.generate_box(16, 0, 6, 16, 3, 20, kLight, kLight, false);
        p.generate_box(7, 1, 7, 7, 1, 20, kLight, kLight, false);
        p.generate_box(15, 1, 7, 15, 1, 20, kLight, kLight, false);
        p.generate_box(7, 1, 6, 9, 3, 6, kLight, kLight, false);
        p.generate_box(13, 1, 6, 15, 3, 6, kLight, kLight, false);
        p.generate_box(8, 1, 7, 9, 1, 7, kLight, kLight, false);
        p.generate_box(13, 1, 7, 14, 1, 7, kLight, kLight, false);
        p.generate_box(9, 0, 5, 13, 0, 5, kLight, kLight, false);
        p.generate_box(10, 0, 7, 12, 0, 7, kBlack, kBlack, false);
        p.generate_box(8, 0, 10, 8, 0, 12, kBlack, kBlack, false);
        p.generate_box(14, 0, 10, 14, 0, 12, kBlack, kBlack, false);
        for (i32 z = 18; z >= 7; z -= 3) {
            p.place_block(kLamp, 6, 3, z);
            p.place_block(kLamp, 16, 3, z);
        }
        p.place_block(kLamp, 10, 0, 10);
        p.place_block(kLamp, 12, 0, 10);
        p.place_block(kLamp, 10, 0, 12);
        p.place_block(kLamp, 12, 0, 12);
        p.place_block(kLamp, 8, 3, 6);
        p.place_block(kLamp, 14, 3, 6);
        p.place_block(kLight, 4, 2, 4);
        p.place_block(kLamp, 4, 1, 4);
        p.place_block(kLight, 4, 0, 4);
        p.place_block(kLight, 18, 2, 4);
        p.place_block(kLamp, 18, 1, 4);
        p.place_block(kLight, 18, 0, 4);
        p.place_block(kLight, 4, 2, 18);
        p.place_block(kLamp, 4, 1, 18);
        p.place_block(kLight, 4, 0, 18);
        p.place_block(kLight, 18, 2, 18);
        p.place_block(kLamp, 18, 1, 18);
        p.place_block(kLight, 18, 0, 18);
        p.place_block(kLight, 9, 7, 20);
        p.place_block(kLight, 13, 7, 20);
        p.generate_box(6, 0, 21, 7, 4, 21, kLight, kLight, false);
        p.generate_box(15, 0, 21, 16, 4, 21, kLight, kLight, false);
        spawn_elder(p, 11, 2, 16);
    } else if (piece.own[kDesign] == 1) {
        p.generate_box(9, 3, 18, 13, 3, 20, kLight, kLight, false);
        p.generate_box(9, 0, 18, 9, 2, 18, kLight, kLight, false);
        p.generate_box(13, 0, 18, 13, 2, 18, kLight, kLight, false);
        i32 x = 9;
        for (i32 i = 0; i < 2; ++i) {
            p.place_block(kLight, x, 6, 20);
            p.place_block(kLamp, x, 5, 20);
            p.place_block(kLight, x, 4, 20);
            x = 13;
        }
        p.generate_box(7, 3, 7, 15, 3, 14, kLight, kLight, false);
        x = 10;
        for (i32 i = 0; i < 2; ++i) {
            p.generate_box(x, 0, 10, x, 6, 10, kLight, kLight, false);
            p.generate_box(x, 0, 12, x, 6, 12, kLight, kLight, false);
            p.place_block(kLamp, x, 0, 10);
            p.place_block(kLamp, x, 0, 12);
            p.place_block(kLamp, x, 4, 10);
            p.place_block(kLamp, x, 4, 12);
            x = 12;
        }
        x = 8;
        for (i32 i = 0; i < 2; ++i) {
            p.generate_box(x, 0, 7, x, 2, 7, kLight, kLight, false);
            p.generate_box(x, 0, 14, x, 2, 14, kLight, kLight, false);
            x = 14;
        }
        p.generate_box(8, 3, 8, 8, 3, 13, kBlack, kBlack, false);
        p.generate_box(14, 3, 8, 14, 3, 13, kBlack, kBlack, false);
        spawn_elder(p, 11, 5, 13);
    }
}

// MonumentBuilding.postProcess
void place_building(Placing& p, const Piece& piece, const References::Of& of) {
    const i32 water_height = std::max(p.region.world().sea_level(), 64) - p.box.y0;
    water_box(p, 0, 0, 0, 58, water_height, 58);
    wing(p, false, 0);
    wing(p, true, 33);
    entrance_archs(p);
    entrance_wall(p);
    roof_piece(p);
    lower_wall(p);
    middle_wall(p);
    upper_wall(p);
    for (i32 pillar_x = 0; pillar_x < 7; ++pillar_x) {
        i32 pillar_z = 0;
        while (pillar_z < 7) {
            if (pillar_z == 0 && pillar_x == 3) pillar_z = 6;  // (none in the way of the entrance)
            i32 bx = pillar_x * 9;
            i32 bz = pillar_z * 9;
            for (i32 w = 0; w < 4; ++w) {
                for (i32 d = 0; d < 4; ++d) {
                    p.place_block(kLight, bx + w, 0, bz + d);
                    p.fill_column_down(kLight, bx + w, -1, bz + d);
                }
            }
            pillar_z += pillar_x == 0 || pillar_x == 6 ? 1 : 6;
        }
    }
    for (i32 i = 0; i < 5; ++i) {
        water_box(p, -1 - i, 0 + (i * 2), -1 - i, -1 - i, 23, 58 + i);
        water_box(p, 58 + i, 0 + (i * 2), -1 - i, 58 + i, 23, 58 + i);
        water_box(p, 0 - i, 0 + (i * 2), -1 - i, 57 + i, 23, -1 - i);
        water_box(p, 0 - i, 0 + (i * 2), 58 + i, 57 + i, 23, 58 + i);
    }
    // The rooms, each as a piece of its own.
    const u8* children = of.base + of.start->data + piece.own[kChildren];
    for (i32 i = 0; i < piece.own[kChildCount]; ++i) {
        Piece child;
        std::memcpy(&child, children + static_cast<usize>(i) * sizeof(Piece), sizeof child);
        if (!child.box.intersects(p.chunk)) continue;
        Placing room(p.region, p.work, p.random, child);
        switch (static_cast<PieceType>(child.type)) {
            case PieceType::kOceanMonumentEntryRoom: place_entry_room(room, child); break;
            case PieceType::kOceanMonumentCoreRoom: place_core_room(room, child); break;
            case PieceType::kOceanMonumentDoubleXRoom: place_double_x_room(room, child); break;
            case PieceType::kOceanMonumentDoubleXyRoom: place_double_xy_room(room, child); break;
            case PieceType::kOceanMonumentDoubleYRoom: place_double_y_room(room, child); break;
            case PieceType::kOceanMonumentDoubleYzRoom: place_double_yz_room(room, child); break;
            case PieceType::kOceanMonumentDoubleZRoom: place_double_z_room(room, child); break;
            case PieceType::kOceanMonumentPenthouse: place_penthouse(room, child); break;
            case PieceType::kOceanMonumentSimpleRoom: place_simple_room(room, child); break;
            case PieceType::kOceanMonumentSimpleTopRoom: place_simple_top_room(room, child); break;
            case PieceType::kOceanMonumentWingRoom: place_wing_room(room, child); break;
            default: break;
        }
    }
}

}  // namespace

void place_monument(Placing& p, const Piece& piece, const References::Of& of) { place_building(p, piece, of); }

}  // namespace worldgen
