// SPDX-License-Identifier: GPL-3.0-or-later
// The plan of a woodland mansion (WoodlandMansionPieces.MansionGrid and MansionPiecePlacer of the
// 26.3 jar): a grid of eleven by eleven cells, eight blocks each, in which corridors are dug from
// the entrance hall and whatever they touch becomes rooms - of one, two or four cells, each with a
// door to a corridor where it has one; the same grid again for the floor above, and a smaller one
// from a staircase for the third. The placer walks the grids and names the templates: the outer
// walls cell by cell around the house, the roofs, the corridors' floors and carpets, the walls and
// doors between the rooms, and a room of the right size for every one - turned, and mirrored, to
// where its door is.
//
// What comes of it is a list of templates - which, where, turned and mirrored how - in the order
// vanilla makes its pieces; template_pieces.cpp makes the pieces of them.
#include <string>

#include "worldgen/placing.hpp"
#include "worldgen/template.hpp"

namespace worldgen {

namespace {

constexpr i32 kHorizontal[4] = {kNorth, kEast, kSouth, kWest};  // Direction.Plane.HORIZONTAL
constexpr i32 kBy2dValue[4] = {kSouth, kWest, kNorth, kEast};   // Direction.from2DDataValue

constexpr i32 step_x(i32 direction) { return direction == kWest ? -1 : direction == kEast ? 1 : 0; }
constexpr i32 step_z(i32 direction) { return direction == kNorth ? -1 : direction == kSouth ? 1 : 0; }
constexpr i32 clockwise(i32 direction) {
    return direction == kNorth ? kEast : direction == kEast ? kSouth : direction == kSouth ? kWest : kNorth;
}
constexpr i32 counter_clockwise(i32 direction) {
    return direction == kNorth ? kWest : direction == kWest ? kSouth : direction == kSouth ? kEast : kNorth;
}
constexpr i32 opposite(i32 direction) { return direction ^ 1; }
// Rotation.rotate(Direction), Rotation.getRotated(Rotation)
constexpr i32 turned(u32 rotation, i32 direction) {
    switch (rotation) {
        case kClockwise90: return clockwise(direction);
        case kClockwise180: return opposite(direction);
        case kCounterclockwise90: return counter_clockwise(direction);
        default: return direction;
    }
}
constexpr u32 rotated(u32 rotation, u32 by) { return (rotation + by) & 3; }

// A BlockPos, as far as the placer uses one.
struct At {
    i32 x, y, z;
    At relative(i32 direction, i32 steps) const { return {x + step_x(direction) * steps, y, z + step_z(direction) * steps}; }
    At above(i32 by = 1) const { return {x, y + by, z}; }
    At offset(i32 dx, i32 dy, i32 dz) const { return {x + dx, y + dy, z + dz}; }
    // BlockPos.rotate
    At rotate(u32 rotation) const {
        switch (rotation) {
            case kClockwise90: return {-z, y, x};
            case kClockwise180: return {-x, y, -z};
            case kCounterclockwise90: return {z, y, -x};
            default: return *this;
        }
    }
};

// StructureTemplate.getZeroPositionWithTransform, of a template that is not mirrored: where a place
// of it comes to lie once it is turned.
constexpr At zero_position(At zero, u32 rotation, i32 size_x, i32 size_z) {
    switch (rotation) {
        case kClockwise90: return {zero.x + size_z - 1, zero.y, zero.z};
        case kClockwise180: return {zero.x + size_x - 1, zero.y, zero.z + size_z - 1};
        case kCounterclockwise90: return {zero.x, zero.y, zero.z + size_x - 1};
        default: return zero;
    }
}

// WoodlandMansionPieces.SimpleGrid: eleven by eleven numbers, and 5 - "blocked" - beyond them.
struct Grid {
    static constexpr i32 width = 11, height = 11;
    i32 cell[11][11] = {};

    void set(i32 x, i32 y, i32 value) {
        if (x >= 0 && x < width && y >= 0 && y < height) cell[x][y] = value;
    }
    void set(i32 x0, i32 y0, i32 x1, i32 y1, i32 value) {
        for (i32 y = y0; y <= y1; ++y)
            for (i32 x = x0; x <= x1; ++x) set(x, y, value);
    }
    i32 get(i32 x, i32 y) const { return x >= 0 && x < width && y >= 0 && y < height ? cell[x][y] : 5; }
    void set_if(i32 x, i32 y, i32 if_value, i32 value) {
        if (get(x, y) == if_value) set(x, y, value);
    }
    bool edges_to(i32 x, i32 y, i32 if_value) const {
        return get(x - 1, y) == if_value || get(x + 1, y) == if_value || get(x, y + 1) == if_value || get(x, y - 1) == if_value;
    }
};

struct GridPos {
    i32 x, y;
};

// What a cell of a grid is (MansionGrid's constants): clear, a corridor, a room, the entrance
// hall, blocked - and of a floor's rooms: the room's number in the low word, its size, and whether
// the cell is the room's origin, has its door, its stairs, or is a corridor's.
enum : i32 { kClear = 0, kCorridor = 1, kRoom = 2, kStartRoom = 3, kBlocked = 5 };
enum : i32 {
    kRoom1x1 = 65536,
    kRoom1x2 = 131072,
    kRoom2x2 = 262144,
    kRoomOriginFlag = 1048576,
    kRoomDoorFlag = 2097152,
    kRoomStairsFlag = 4194304,
    kRoomCorridorFlag = 8388608,
    kRoomTypeMask = 983040,
    kRoomIdMask = 65535,
};

// MansionGrid.isHouse
bool is_house(const Grid& grid, i32 x, i32 y) {
    const i32 value = grid.get(x, y);
    return value == 1 || value == 2 || value == 3 || value == 4;
}

// FirstFloorRoomCollection, and SecondFloorRoomCollection - which the third floor has too: the
// templates of the rooms of a size, one drawn of each kind's.
struct Rooms {
    bool first;

    static std::string numbered(std::string_view stem, i32 number) { return std::string(stem) + std::to_string(number); }
    std::string get1x1(StartRandom& random) const { return numbered(first ? "1x1_a" : "1x1_b", random.next_int(5) + 1); }
    std::string get1x1_secret(StartRandom& random) const { return numbered("1x1_as", random.next_int(4) + 1); }
    std::string get1x2_side_entrance(StartRandom& random, bool stairs) const {
        if (first) return numbered("1x2_a", random.next_int(9) + 1);
        return stairs ? "1x2_c_stairs" : numbered("1x2_c", random.next_int(4) + 1);
    }
    std::string get1x2_front_entrance(StartRandom& random, bool stairs) const {
        if (first) return numbered("1x2_b", random.next_int(5) + 1);
        return stairs ? "1x2_d_stairs" : numbered("1x2_d", random.next_int(5) + 1);
    }
    std::string get1x2_secret(StartRandom& random) const {
        return first ? numbered("1x2_s", random.next_int(2) + 1) : numbered("1x2_se", random.next_int(1) + 1);
    }
    std::string get2x2(StartRandom& random) const {
        return numbered(first ? "2x2_a" : "2x2_b", random.next_int(first ? 4 : 5) + 1);
    }
    std::string get2x2_secret(StartRandom&) const { return "2x2_s1"; }
};

// MansionGrid: the plan of the three floors.
struct Plan {
    StartRandom& random;
    Grid base_grid, third_floor_grid, floor_rooms[3];
    static constexpr i32 entrance_x = 7, entrance_y = 4;

    explicit Plan(StartRandom& source) : random(source) {
        base_grid.set(entrance_x, entrance_y, entrance_x + 1, entrance_y + 1, 3);
        base_grid.set(entrance_x - 1, entrance_y, entrance_x - 1, entrance_y + 1, 2);
        base_grid.set(entrance_x + 2, entrance_y - 2, entrance_x + 3, entrance_y + 3, 5);
        base_grid.set(entrance_x + 1, entrance_y - 2, entrance_x + 1, entrance_y - 1, 1);
        base_grid.set(entrance_x + 1, entrance_y + 2, entrance_x + 1, entrance_y + 3, 1);
        base_grid.set(entrance_x - 1, entrance_y - 1, 1);
        base_grid.set(entrance_x - 1, entrance_y + 2, 1);
        base_grid.set(0, 0, 11, 1, 5);
        base_grid.set(0, 9, 11, 11, 5);
        recursive_corridor(base_grid, entrance_x, entrance_y - 2, kWest, 6);
        recursive_corridor(base_grid, entrance_x, entrance_y + 3, kWest, 6);
        recursive_corridor(base_grid, entrance_x - 2, entrance_y - 1, kWest, 3);
        recursive_corridor(base_grid, entrance_x - 2, entrance_y + 2, kWest, 3);
        while (clean_edges(base_grid)) {}
        identify_rooms(base_grid, floor_rooms[0]);
        identify_rooms(base_grid, floor_rooms[1]);
        floor_rooms[0].set(entrance_x + 1, entrance_y, entrance_x + 1, entrance_y + 1, kRoomCorridorFlag);
        floor_rooms[1].set(entrance_x + 1, entrance_y, entrance_x + 1, entrance_y + 1, kRoomCorridorFlag);
        setup_third_floor();
        identify_rooms(third_floor_grid, floor_rooms[2]);
    }

    bool is_room_id(i32 x, i32 y, i32 floor, i32 room_id) const {
        return (floor_rooms[floor].get(x, y) & kRoomIdMask) == room_id;
    }

    // MansionGrid.get1x2RoomDirection: where the other cell of a room of two lies.
    i32 get1x2_room_direction(i32 x, i32 y, i32 floor, i32 room_id) const {
        for (const i32 direction : kHorizontal)
            if (is_room_id(x + step_x(direction), y + step_z(direction), floor, room_id)) return direction;
        return kNoDirection;
    }

    // MansionGrid.recursiveCorridor
    void recursive_corridor(Grid& grid, i32 x, i32 y, i32 heading, i32 depth) {
        if (depth <= 0) {
            return;
        }
        grid.set(x, y, 1);
        grid.set_if(x + step_x(heading), y + step_z(heading), 0, 1);
        for (i32 attempts = 0; attempts < 8; ++attempts) {
            // A turn - not back, and to the east only half the time - where two cells that way are free.
            const i32 next_dir = kBy2dValue[random.next_int(4)];
            if (next_dir == opposite(heading)) continue;
            if (next_dir == kEast && random.next_boolean()) continue;
            const i32 nx = x + step_x(heading), ny = y + step_z(heading);
            if (grid.get(nx + step_x(next_dir), ny + step_z(next_dir)) == 0 &&
                grid.get(nx + step_x(next_dir) * 2, ny + step_z(next_dir) * 2) == 0) {
                recursive_corridor(grid, nx + step_x(next_dir), ny + step_z(next_dir), next_dir, depth - 1);
                break;
            }
        }
        i32 cw = clockwise(heading);
        i32 ccw = counter_clockwise(heading);
        grid.set_if(x + step_x(cw), y + step_z(cw), 0, 2);
        grid.set_if(x + step_x(ccw), y + step_z(ccw), 0, 2);
        grid.set_if((x + step_x(heading)) + step_x(cw), (y + step_z(heading)) + step_z(cw), 0, 2);
        grid.set_if((x + step_x(heading)) + step_x(ccw), (y + step_z(heading)) + step_z(ccw), 0, 2);
        grid.set_if(x + (step_x(heading) * 2), y + (step_z(heading) * 2), 0, 2);
        grid.set_if(x + (step_x(cw) * 2), y + (step_z(cw) * 2), 0, 2);
        grid.set_if(x + (step_x(ccw) * 2), y + (step_z(ccw) * 2), 0, 2);
    }

    // MansionGrid.cleanEdges
    bool clean_edges(Grid& grid) {
        bool touched = false;
        i32 direct_neighbors = 0, diagonal_neighbors = 0;
        for (i32 y = 0; y < grid.height; ++y) {
            for (i32 x = 0; x < grid.width; ++x) {
                if (grid.get(x, y) == 0) {
                    direct_neighbors = 0;
                    direct_neighbors = direct_neighbors + (is_house(grid, x + 1, y) ? 1 : 0);
                    direct_neighbors = direct_neighbors + (is_house(grid, x - 1, y) ? 1 : 0);
                    direct_neighbors = direct_neighbors + (is_house(grid, x, y + 1) ? 1 : 0);
                    direct_neighbors = direct_neighbors + (is_house(grid, x, y - 1) ? 1 : 0);
                    if (direct_neighbors >= 3) {
                        grid.set(x, y, 2);
                        touched = true;
                    } else if (direct_neighbors == 2) {
                        diagonal_neighbors = 0;
                        diagonal_neighbors = diagonal_neighbors + (is_house(grid, x + 1, y + 1) ? 1 : 0);
                        diagonal_neighbors = diagonal_neighbors + (is_house(grid, x - 1, y + 1) ? 1 : 0);
                        diagonal_neighbors = diagonal_neighbors + (is_house(grid, x + 1, y - 1) ? 1 : 0);
                        diagonal_neighbors = diagonal_neighbors + (is_house(grid, x - 1, y - 1) ? 1 : 0);
                        if (diagonal_neighbors <= 1) {
                            grid.set(x, y, 2);
                            touched = true;
                        }
                    }
                }
            }
        }
        return touched;
    }

    // MansionGrid.setupThirdFloor
    void setup_third_floor() {
        i32 room_dir = 0;
        i32 room_data = 0;
        i32 room_type = 0;
        std::vector<GridPos> potential_rooms = {};
        Grid& floor = floor_rooms[1];
        for (i32 y = 0; y < third_floor_grid.height; ++y) {
            for (i32 x = 0; x < third_floor_grid.width; ++x) {
                room_data = floor.get(x, y);
                room_type = room_data & kRoomTypeMask;
                if (room_type == kRoom1x2 && (room_data & kRoomDoorFlag) == kRoomDoorFlag) {
                    potential_rooms.push_back(GridPos{x, y});
                }
            }
        }
        if (potential_rooms.empty()) {
            third_floor_grid.set(0, 0, third_floor_grid.width, third_floor_grid.height, 5);
            return;
        }
        const GridPos room_pos = potential_rooms[static_cast<usize>(random.next_int(static_cast<i32>(potential_rooms.size())))];
        room_data = floor.get(room_pos.x, room_pos.y);
        floor.set(room_pos.x, room_pos.y, room_data | kRoomStairsFlag);
        room_dir = get1x2_room_direction(room_pos.x, room_pos.y, 1, room_data & kRoomIdMask);
        i32 room_end_x = room_pos.x + step_x(room_dir);
        i32 room_end_y = room_pos.y + step_z(room_dir);
        for (i32 y = 0; y < third_floor_grid.height; ++y) {
            for (i32 x = 0; x < third_floor_grid.width; ++x) {
                if (!(is_house(base_grid, x, y))) {
                    third_floor_grid.set(x, y, 5);
                } else if (x == room_pos.x && y == room_pos.y) {
                    third_floor_grid.set(x, y, 3);
                } else if (x == room_end_x && y == room_end_y) {
                    third_floor_grid.set(x, y, 3);
                    floor_rooms[2].set(x, y, kRoomCorridorFlag);
                }
            }
        }
        std::vector<i32> potential_corridors = {};
        for (const i32 direction : kHorizontal) {
            if (third_floor_grid.get(room_end_x + step_x(direction), room_end_y + step_z(direction)) == 0) {
                potential_corridors.push_back(direction);
            }
        }
        if (potential_corridors.empty()) {
            third_floor_grid.set(0, 0, third_floor_grid.width, third_floor_grid.height, 5);
            floor.set(room_pos.x, room_pos.y, room_data);
            return;
        }
        i32 corridor_dir = potential_corridors[static_cast<usize>(random.next_int(static_cast<i32>(potential_corridors.size())))];
        recursive_corridor(third_floor_grid, room_end_x + step_x(corridor_dir), room_end_y + step_z(corridor_dir), corridor_dir,
                           4);
        while (clean_edges(third_floor_grid)) {}
    }

    // MansionGrid.identifyRooms
    void identify_rooms(const Grid& from_grid, Grid& room_grid) {
        std::vector<GridPos> room_pos = {};
        for (i32 y = 0; y < from_grid.height; ++y) {
            for (i32 x = 0; x < from_grid.width; ++x) {
                if (from_grid.get(x, y) == 2) {
                    room_pos.push_back(GridPos{x, y});
                }
            }
        }
        for (usize i = room_pos.size(); i > 1; --i)  // Util.shuffle
            std::swap(room_pos[i - 1], room_pos[static_cast<usize>(random.next_int(static_cast<i32>(i)))]);
        i32 room_id = 10;
        for (const GridPos pos : room_pos) {
            const i32 x = pos.x, y = pos.y;
            if (room_grid.get(x, y) == 0) {
                i32 x0 = x;
                i32 x1 = x;
                i32 y0 = y;
                i32 y1 = y;
                i32 type = kRoom1x1;
                if (room_grid.get(x + 1, y) == 0 && room_grid.get(x, y + 1) == 0 && room_grid.get(x + 1, y + 1) == 0 &&
                    from_grid.get(x + 1, y) == 2 && from_grid.get(x, y + 1) == 2 && from_grid.get(x + 1, y + 1) == 2) {
                    x1 += 1;
                    y1 += 1;
                    type = kRoom2x2;
                } else if (room_grid.get(x - 1, y) == 0 && room_grid.get(x, y + 1) == 0 && room_grid.get(x - 1, y + 1) == 0 &&
                           from_grid.get(x - 1, y) == 2 && from_grid.get(x, y + 1) == 2 && from_grid.get(x - 1, y + 1) == 2) {
                    x0 -= 1;
                    y1 += 1;
                    type = kRoom2x2;
                } else if (room_grid.get(x - 1, y) == 0 && room_grid.get(x, y - 1) == 0 && room_grid.get(x - 1, y - 1) == 0 &&
                           from_grid.get(x - 1, y) == 2 && from_grid.get(x, y - 1) == 2 && from_grid.get(x - 1, y - 1) == 2) {
                    x0 -= 1;
                    y0 -= 1;
                    type = kRoom2x2;
                } else if (room_grid.get(x + 1, y) == 0 && from_grid.get(x + 1, y) == 2) {
                    x1 += 1;
                    type = kRoom1x2;
                } else if (room_grid.get(x, y + 1) == 0 && from_grid.get(x, y + 1) == 2) {
                    y1 += 1;
                    type = kRoom1x2;
                } else if (room_grid.get(x - 1, y) == 0 && from_grid.get(x - 1, y) == 2) {
                    x0 -= 1;
                    type = kRoom1x2;
                } else if (room_grid.get(x, y - 1) == 0 && from_grid.get(x, y - 1) == 2) {
                    y0 -= 1;
                    type = kRoom1x2;
                }
                i32 door_x = (random.next_boolean() ? x0 : x1);
                i32 door_y = (random.next_boolean() ? y0 : y1);
                i32 door_flag = kRoomDoorFlag;
                if (!(from_grid.edges_to(door_x, door_y, 1))) {
                    door_x = (door_x == x0 ? x1 : x0);
                    door_y = (door_y == y0 ? y1 : y0);
                    if (!(from_grid.edges_to(door_x, door_y, 1))) {
                        door_y = (door_y == y0 ? y1 : y0);
                        if (!(from_grid.edges_to(door_x, door_y, 1))) {
                            door_x = (door_x == x0 ? x1 : x0);
                            door_y = (door_y == y0 ? y1 : y0);
                            if (!(from_grid.edges_to(door_x, door_y, 1))) {
                                door_flag = 0;
                                door_x = x0;
                                door_y = y0;
                            }
                        }
                    }
                }
                for (i32 ry = y0; ry <= y1; ++ry) {
                    for (i32 rx = x0; rx <= x1; ++rx) {
                        if (rx == door_x && ry == door_y) {
                            room_grid.set(rx, ry, ((kRoomOriginFlag | door_flag) | type) | room_id);
                        } else {
                            room_grid.set(rx, ry, type | room_id);
                        }
                    }
                }
                room_id += 1;
            }
        }
    }
};

// WoodlandMansionPieces.PlacementData: where the placer stands as it walks a wall, which way it
// looks, and which wall it sets.
struct Placement {
    u32 rotation = kRotationNone;
    At position{};
    std::string_view wall_type;
};

// MansionPiecePlacer
struct Placer {
    StartRandom& random;
    std::vector<MansionPart>& pieces;
    i32 start_x = 0, start_y = 0;

    // new WoodlandMansionPiece(...)
    void add(std::string_view name, At at, u32 rotation, u32 mirror = kMirrorNone) {
        pieces.push_back({mansion_template(name), static_cast<u8>(rotation), static_cast<u8>(mirror), {at.x, at.y, at.z}});
    }

    // MansionPiecePlacer.createMansion
    void create_mansion(At origin, u32 rotation, Plan& mansion) {
        At pos{};
        i32 room_dir = 0;
        i32 room_data = 0;
        i32 room_type = 0;
        Placement data = {};
        data.position = origin;
        data.rotation = rotation;
        data.wall_type = "wall_flat";
        Placement second_data = {};
        entrance(data);
        second_data.position = data.position.above(8);
        second_data.rotation = data.rotation;
        second_data.wall_type = "wall_window";
        const Grid& base_grid = mansion.base_grid;
        const Grid& third_grid = mansion.third_floor_grid;
        start_x = mansion.entrance_x + 1;
        start_y = mansion.entrance_y + 1;
        i32 end_x = mansion.entrance_x + 1;
        i32 end_y = mansion.entrance_y;
        traverse_outer_walls(data, base_grid, kSouth, start_x, start_y, end_x, end_y);
        traverse_outer_walls(second_data, base_grid, kSouth, start_x, start_y, end_x, end_y);
        Placement third_data = {};
        third_data.position = data.position.above(19);
        third_data.rotation = data.rotation;
        third_data.wall_type = "wall_window";
        bool done = 0;
        for (i32 y = 0; y < third_grid.height; ++y) {
            if (done) break;
            for (i32 x = third_grid.width - 1; x >= 0; x -= 1) {
                if (done) break;
                if (is_house(third_grid, x, y)) {
                    third_data.position = third_data.position.relative(turned(rotation, kSouth), 8 + ((y - start_y) * 8));
                    third_data.position = third_data.position.relative(turned(rotation, kEast), (x - start_x) * 8);
                    traverse_wall_piece(third_data);
                    traverse_outer_walls(third_data, third_grid, kSouth, x, y, x, y);
                    done = 1;
                }
            }
        }
        create_roof(origin.above(16), rotation, base_grid, &third_grid);
        create_roof(origin.above(27), rotation, third_grid, nullptr);
        for (i32 floor_num = 0; floor_num < 3; ++floor_num) {
            const At floor_origin = origin.above((8 * floor_num) + (floor_num == 2 ? 3 : 0));
            const Grid& rooms = mansion.floor_rooms[floor_num];
            const Grid& grid = (floor_num == 2 ? third_grid : base_grid);
            const std::string_view south_piece = (floor_num == 0 ? "carpet_south_1" : "carpet_south_2");
            const std::string_view west_piece = (floor_num == 0 ? "carpet_west_1" : "carpet_west_2");
            for (i32 y = 0; y < grid.height; ++y) {
                for (i32 x = 0; x < grid.width; ++x) {
                    if (grid.get(x, y) == 1) {
                        pos = floor_origin.relative(turned(rotation, kSouth), 8 + ((y - start_y) * 8));
                        pos = pos.relative(turned(rotation, kEast), (x - start_x) * 8);
                        add("corridor_floor", pos, rotation);
                        if (grid.get(x, y - 1) == 1 || (rooms.get(x, y - 1) & kRoomCorridorFlag) == kRoomCorridorFlag) {
                            add("carpet_north", pos.relative(turned(rotation, kEast), 1).above(), rotation);
                        }
                        if (grid.get(x + 1, y) == 1 || (rooms.get(x + 1, y) & kRoomCorridorFlag) == kRoomCorridorFlag) {
                            add("carpet_east",
                                pos.relative(turned(rotation, kSouth), 1).relative(turned(rotation, kEast), 5).above(), rotation);
                        }
                        if (grid.get(x, y + 1) == 1 || (rooms.get(x, y + 1) & kRoomCorridorFlag) == kRoomCorridorFlag) {
                            add(south_piece, pos.relative(turned(rotation, kSouth), 5).relative(turned(rotation, kWest), 1),
                                rotation);
                        }
                        if (grid.get(x - 1, y) == 1 || (rooms.get(x - 1, y) & kRoomCorridorFlag) == kRoomCorridorFlag) {
                            add(west_piece, pos.relative(turned(rotation, kWest), 1).relative(turned(rotation, kNorth), 1),
                                rotation);
                        }
                    }
                }
            }
            const std::string_view wall_piece = (floor_num == 0 ? "indoors_wall_1" : "indoors_wall_2");
            const std::string_view door_piece = (floor_num == 0 ? "indoors_door_1" : "indoors_door_2");
            std::vector<i32> door_dirs = {};
            for (i32 y = 0; y < grid.height; ++y) {
                for (i32 x = 0; x < grid.width; ++x) {
                    bool third_floor_start_room = (floor_num == 2 && grid.get(x, y) == 3 ? 1 : 0);
                    if (grid.get(x, y) == 2 || third_floor_start_room) {
                        room_data = rooms.get(x, y);
                        room_type = room_data & kRoomTypeMask;
                        i32 room_id = room_data & kRoomIdMask;
                        third_floor_start_room =
                            (third_floor_start_room && (room_data & kRoomCorridorFlag) == kRoomCorridorFlag ? 1 : 0);
                        door_dirs.clear();
                        if ((room_data & kRoomDoorFlag) == kRoomDoorFlag) {
                            for (const i32 direction : kHorizontal) {
                                if (grid.get(x + step_x(direction), y + step_z(direction)) == 1) {
                                    door_dirs.push_back(direction);
                                }
                            }
                        }
                        i32 door_dir = kNoDirection;
                        if (!(door_dirs.empty())) {
                            door_dir = door_dirs[static_cast<usize>(random.next_int(static_cast<i32>(door_dirs.size())))];
                        } else if ((room_data & kRoomOriginFlag) == kRoomOriginFlag) {
                            door_dir = kUp;
                        }
                        At room_pos = floor_origin.relative(turned(rotation, kSouth), 8 + ((y - start_y) * 8));
                        room_pos = room_pos.relative(turned(rotation, kEast), -1 + ((x - start_x) * 8));
                        if (is_house(grid, x - 1, y) && !(mansion.is_room_id(x - 1, y, floor_num, room_id))) {
                            add((door_dir == kWest ? door_piece : wall_piece), room_pos, rotation);
                        }
                        if (grid.get(x + 1, y) == 1 && !(third_floor_start_room)) {
                            pos = room_pos.relative(turned(rotation, kEast), 8);
                            add((door_dir == kEast ? door_piece : wall_piece), pos, rotation);
                        }
                        if (is_house(grid, x, y + 1) && !(mansion.is_room_id(x, y + 1, floor_num, room_id))) {
                            pos = room_pos.relative(turned(rotation, kSouth), 7);
                            pos = pos.relative(turned(rotation, kEast), 7);
                            add((door_dir == kSouth ? door_piece : wall_piece), pos, rotated(rotation, kClockwise90));
                        }
                        if (grid.get(x, y - 1) == 1 && !(third_floor_start_room)) {
                            pos = room_pos.relative(turned(rotation, kNorth), 1);
                            pos = pos.relative(turned(rotation, kEast), 7);
                            add((door_dir == kNorth ? door_piece : wall_piece), pos, rotated(rotation, kClockwise90));
                        }
                        if (room_type == kRoom1x1) {
                            add_room1x1(room_pos, rotation, door_dir, Rooms{floor_num == 0});
                        } else if (room_type == kRoom1x2 && door_dir != kNoDirection) {
                            room_dir = mansion.get1x2_room_direction(x, y, floor_num, room_id);
                            const bool is_stairs_room = ((room_data & kRoomStairsFlag) == kRoomStairsFlag ? 1 : 0);
                            add_room1x2(room_pos, rotation, room_dir, door_dir, Rooms{floor_num == 0}, is_stairs_room);
                        } else if (room_type == kRoom2x2 && door_dir != kNoDirection && door_dir != kUp) {
                            room_dir = clockwise(door_dir);
                            if (!(mansion.is_room_id(x + step_x(room_dir), y + step_z(room_dir), floor_num, room_id))) {
                                room_dir = opposite(room_dir);
                            }
                            add_room2x2(room_pos, rotation, room_dir, door_dir, Rooms{floor_num == 0});
                        } else if (room_type == kRoom2x2 && door_dir == kUp) {
                            add_room2x2_secret(room_pos, rotation, Rooms{floor_num == 0});
                        }
                    }
                }
            }
        }
    }

    // MansionPiecePlacer.traverseOuterWalls
    void traverse_outer_walls(Placement& data, const Grid& grid, i32 grid_direction, i32 from_x, i32 from_y, i32 end_x,
                              i32 end_y) {
        i32 grid_x = from_x, grid_y = from_y;
        const i32 start_direction = grid_direction;
        const auto back = [&] { return grid_x == end_x && grid_y == end_y && start_direction == grid_direction; };
        do {
            const i32 ahead_x = grid_x + step_x(grid_direction), ahead_y = grid_y + step_z(grid_direction);
            if (!is_house(grid, ahead_x, ahead_y)) {
                traverse_turn(data);
                grid_direction = clockwise(grid_direction);
                if (!back()) traverse_wall_piece(data);
            } else if (is_house(grid, ahead_x + step_x(counter_clockwise(grid_direction)),
                                ahead_y + step_z(counter_clockwise(grid_direction)))) {
                traverse_inner_turn(data);
                grid_x = ahead_x;
                grid_y = ahead_y;
                grid_direction = counter_clockwise(grid_direction);
            } else {
                grid_x = ahead_x;
                grid_y = ahead_y;
                if (!back()) traverse_wall_piece(data);
            }
        } while (!back());
    }

    // MansionPiecePlacer.createRoof
    void create_roof(At roof_origin, u32 rotation, const Grid& grid, const Grid* above_grid) {
        At p2{};
        At p3{};
        At position{};
        for (i32 y = 0; y < grid.height; ++y) {
            for (i32 x = 0; x < grid.width; ++x) {
                position = roof_origin;
                position = position.relative(turned(rotation, kSouth), 8 + ((y - start_y) * 8));
                position = position.relative(turned(rotation, kEast), (x - start_x) * 8);
                const bool is_above = (above_grid && is_house(*above_grid, x, y) ? 1 : 0);
                if (is_house(grid, x, y) && !(is_above)) {
                    add("roof", position.above(3), rotation);
                    if (!(is_house(grid, x + 1, y))) {
                        p2 = position.relative(turned(rotation, kEast), 6);
                        add("roof_front", p2, rotation);
                    }
                    if (!(is_house(grid, x - 1, y))) {
                        p2 = position.relative(turned(rotation, kEast), 0);
                        p2 = p2.relative(turned(rotation, kSouth), 7);
                        add("roof_front", p2, rotated(rotation, kClockwise180));
                    }
                    if (!(is_house(grid, x, y - 1))) {
                        p2 = position.relative(turned(rotation, kWest), 1);
                        add("roof_front", p2, rotated(rotation, kCounterclockwise90));
                    }
                    if (!(is_house(grid, x, y + 1))) {
                        p2 = position.relative(turned(rotation, kEast), 6);
                        p2 = p2.relative(turned(rotation, kSouth), 6);
                        add("roof_front", p2, rotated(rotation, kClockwise90));
                    }
                }
            }
        }
        if (above_grid) {
            for (i32 y = 0; y < grid.height; ++y) {
                for (i32 x = 0; x < grid.width; ++x) {
                    position = roof_origin;
                    position = position.relative(turned(rotation, kSouth), 8 + ((y - start_y) * 8));
                    position = position.relative(turned(rotation, kEast), (x - start_x) * 8);
                    const bool is_above = is_house(*above_grid, x, y);
                    if (is_house(grid, x, y) && is_above) {
                        if (!(is_house(grid, x + 1, y))) {
                            p2 = position.relative(turned(rotation, kEast), 7);
                            add("small_wall", p2, rotation);
                        }
                        if (!(is_house(grid, x - 1, y))) {
                            p2 = position.relative(turned(rotation, kWest), 1);
                            p2 = p2.relative(turned(rotation, kSouth), 6);
                            add("small_wall", p2, rotated(rotation, kClockwise180));
                        }
                        if (!(is_house(grid, x, y - 1))) {
                            p2 = position.relative(turned(rotation, kWest), 0);
                            p2 = p2.relative(turned(rotation, kNorth), 1);
                            add("small_wall", p2, rotated(rotation, kCounterclockwise90));
                        }
                        if (!(is_house(grid, x, y + 1))) {
                            p2 = position.relative(turned(rotation, kEast), 6);
                            p2 = p2.relative(turned(rotation, kSouth), 7);
                            add("small_wall", p2, rotated(rotation, kClockwise90));
                        }
                        if (!(is_house(grid, x + 1, y))) {
                            if (!(is_house(grid, x, y - 1))) {
                                p2 = position.relative(turned(rotation, kEast), 7);
                                p2 = p2.relative(turned(rotation, kNorth), 2);
                                add("small_wall_corner", p2, rotation);
                            }
                            if (!(is_house(grid, x, y + 1))) {
                                p2 = position.relative(turned(rotation, kEast), 8);
                                p2 = p2.relative(turned(rotation, kSouth), 7);
                                add("small_wall_corner", p2, rotated(rotation, kClockwise90));
                            }
                        }
                        if (!(is_house(grid, x - 1, y))) {
                            if (!(is_house(grid, x, y - 1))) {
                                p2 = position.relative(turned(rotation, kWest), 2);
                                p2 = p2.relative(turned(rotation, kNorth), 1);
                                add("small_wall_corner", p2, rotated(rotation, kCounterclockwise90));
                            }
                            if (!(is_house(grid, x, y + 1))) {
                                p2 = position.relative(turned(rotation, kWest), 1);
                                p2 = p2.relative(turned(rotation, kSouth), 8);
                                add("small_wall_corner", p2, rotated(rotation, kClockwise180));
                            }
                        }
                    }
                }
            }
        }
        for (i32 y = 0; y < grid.height; ++y) {
            for (i32 x = 0; x < grid.width; ++x) {
                position = roof_origin;
                position = position.relative(turned(rotation, kSouth), 8 + ((y - start_y) * 8));
                position = position.relative(turned(rotation, kEast), (x - start_x) * 8);
                const bool is_above = (above_grid && is_house(*above_grid, x, y) ? 1 : 0);
                if (is_house(grid, x, y) && !(is_above)) {
                    if (!(is_house(grid, x + 1, y))) {
                        p2 = position.relative(turned(rotation, kEast), 6);
                        if (!(is_house(grid, x, y + 1))) {
                            p3 = p2.relative(turned(rotation, kSouth), 6);
                            add("roof_corner", p3, rotation);
                        } else if (is_house(grid, x + 1, y + 1)) {
                            p3 = p2.relative(turned(rotation, kSouth), 5);
                            add("roof_inner_corner", p3, rotation);
                        }
                        if (!(is_house(grid, x, y - 1))) {
                            add("roof_corner", p2, rotated(rotation, kCounterclockwise90));
                        } else if (is_house(grid, x + 1, y - 1)) {
                            p3 = position.relative(turned(rotation, kEast), 9);
                            p3 = p3.relative(turned(rotation, kNorth), 2);
                            add("roof_inner_corner", p3, rotated(rotation, kClockwise90));
                        }
                    }
                    if (!(is_house(grid, x - 1, y))) {
                        p2 = position.relative(turned(rotation, kEast), 0);
                        p2 = p2.relative(turned(rotation, kSouth), 0);
                        if (!(is_house(grid, x, y + 1))) {
                            p3 = p2.relative(turned(rotation, kSouth), 6);
                            add("roof_corner", p3, rotated(rotation, kClockwise90));
                        } else if (is_house(grid, x - 1, y + 1)) {
                            p3 = p2.relative(turned(rotation, kSouth), 8);
                            p3 = p3.relative(turned(rotation, kWest), 3);
                            add("roof_inner_corner", p3, rotated(rotation, kCounterclockwise90));
                        }
                        if (!(is_house(grid, x, y - 1))) {
                            add("roof_corner", p2, rotated(rotation, kClockwise180));
                        } else if (is_house(grid, x - 1, y - 1)) {
                            p3 = p2.relative(turned(rotation, kSouth), 1);
                            add("roof_inner_corner", p3, rotated(rotation, kClockwise180));
                        }
                    }
                }
            }
        }
    }

    // MansionPiecePlacer.entrance
    void entrance(Placement& data) {
        const i32 west = turned(data.rotation, kWest);
        add("entrance", data.position.relative(west, 9), data.rotation);
        data.position = data.position.relative(turned(data.rotation, kSouth), 16);
    }

    // MansionPiecePlacer.traverseWallPiece
    void traverse_wall_piece(Placement& data) {
        add(data.wall_type, data.position.relative(turned(data.rotation, kEast), 7), data.rotation);
        data.position = data.position.relative(turned(data.rotation, kSouth), 8);
    }

    // MansionPiecePlacer.traverseTurn
    void traverse_turn(Placement& data) {
        data.position = data.position.relative(turned(data.rotation, kSouth), -1);
        add("wall_corner", data.position, data.rotation);
        data.position = data.position.relative(turned(data.rotation, kSouth), -7);
        data.position = data.position.relative(turned(data.rotation, kWest), -6);
        data.rotation = rotated(data.rotation, kClockwise90);
    }

    // MansionPiecePlacer.traverseInnerTurn
    void traverse_inner_turn(Placement& data) {
        data.position = data.position.relative(turned(data.rotation, kSouth), 6);
        data.position = data.position.relative(turned(data.rotation, kEast), 8);
        data.rotation = rotated(data.rotation, kCounterclockwise90);
    }

    // MansionPiecePlacer.addRoom1x1
    void add_room1x1(At room_pos, u32 rotation, i32 door_dir, const Rooms& rooms) {
        u32 piece_rot = kRotationNone;
        std::string room_type = rooms.get1x1(random);
        if (door_dir == kEast) {
        } else if (door_dir == kNorth) {
            piece_rot = rotated(piece_rot, kCounterclockwise90);
        } else if (door_dir == kWest) {
            piece_rot = rotated(piece_rot, kClockwise180);
        } else if (door_dir == kSouth) {
            piece_rot = rotated(piece_rot, kClockwise90);
        } else {
            room_type = rooms.get1x1_secret(random);
        }
        At orientation = zero_position({1, 0, 0}, piece_rot, 7, 7);
        piece_rot = rotated(piece_rot, rotation);
        orientation = orientation.rotate(rotation);
        At pos = room_pos.offset(orientation.x, 0, orientation.z);
        add(room_type, pos, piece_rot);
    }

    // MansionPiecePlacer.addRoom1x2
    void add_room1x2(At room_pos, u32 rotation, i32 room_dir, i32 door_dir, const Rooms& rooms, bool is_stairs_room) {
        At pos{};
        if (door_dir == kEast && room_dir == kSouth) {
            pos = room_pos.relative(turned(rotation, kEast), 1);
            add(rooms.get1x2_side_entrance(random, is_stairs_room), pos, rotation);
        } else if (door_dir == kEast && room_dir == kNorth) {
            pos = room_pos.relative(turned(rotation, kEast), 1);
            pos = pos.relative(turned(rotation, kSouth), 6);
            add(rooms.get1x2_side_entrance(random, is_stairs_room), pos, rotation, kMirrorLeftRight);
        } else if (door_dir == kWest && room_dir == kNorth) {
            pos = room_pos.relative(turned(rotation, kEast), 7);
            pos = pos.relative(turned(rotation, kSouth), 6);
            add(rooms.get1x2_side_entrance(random, is_stairs_room), pos, rotated(rotation, kClockwise180));
        } else if (door_dir == kWest && room_dir == kSouth) {
            pos = room_pos.relative(turned(rotation, kEast), 7);
            add(rooms.get1x2_side_entrance(random, is_stairs_room), pos, rotation, kMirrorFrontBack);
        } else if (door_dir == kSouth && room_dir == kEast) {
            pos = room_pos.relative(turned(rotation, kEast), 1);
            add(rooms.get1x2_side_entrance(random, is_stairs_room), pos, rotated(rotation, kClockwise90), kMirrorLeftRight);
        } else if (door_dir == kSouth && room_dir == kWest) {
            pos = room_pos.relative(turned(rotation, kEast), 7);
            add(rooms.get1x2_side_entrance(random, is_stairs_room), pos, rotated(rotation, kClockwise90));
        } else if (door_dir == kNorth && room_dir == kWest) {
            pos = room_pos.relative(turned(rotation, kEast), 7);
            pos = pos.relative(turned(rotation, kSouth), 6);
            add(rooms.get1x2_side_entrance(random, is_stairs_room), pos, rotated(rotation, kClockwise90), kMirrorFrontBack);
        } else if (door_dir == kNorth && room_dir == kEast) {
            pos = room_pos.relative(turned(rotation, kEast), 1);
            pos = pos.relative(turned(rotation, kSouth), 6);
            add(rooms.get1x2_side_entrance(random, is_stairs_room), pos, rotated(rotation, kCounterclockwise90));
        } else if (door_dir == kSouth && room_dir == kNorth) {
            pos = room_pos.relative(turned(rotation, kEast), 1);
            pos = pos.relative(turned(rotation, kNorth), 8);
            add(rooms.get1x2_front_entrance(random, is_stairs_room), pos, rotation);
        } else if (door_dir == kNorth && room_dir == kSouth) {
            pos = room_pos.relative(turned(rotation, kEast), 7);
            pos = pos.relative(turned(rotation, kSouth), 14);
            add(rooms.get1x2_front_entrance(random, is_stairs_room), pos, rotated(rotation, kClockwise180));
        } else if (door_dir == kWest && room_dir == kEast) {
            pos = room_pos.relative(turned(rotation, kEast), 15);
            add(rooms.get1x2_front_entrance(random, is_stairs_room), pos, rotated(rotation, kClockwise90));
        } else if (door_dir == kEast && room_dir == kWest) {
            pos = room_pos.relative(turned(rotation, kWest), 7);
            pos = pos.relative(turned(rotation, kSouth), 6);
            add(rooms.get1x2_front_entrance(random, is_stairs_room), pos, rotated(rotation, kCounterclockwise90));
        } else if (door_dir == kUp && room_dir == kEast) {
            pos = room_pos.relative(turned(rotation, kEast), 15);
            add(rooms.get1x2_secret(random), pos, rotated(rotation, kClockwise90));
        } else if (door_dir == kUp && room_dir == kSouth) {
            pos = room_pos.relative(turned(rotation, kEast), 1);
            pos = pos.relative(turned(rotation, kNorth), 0);
            add(rooms.get1x2_secret(random), pos, rotation);
        }
    }

    // MansionPiecePlacer.addRoom2x2
    void add_room2x2(At room_pos, u32 rotation, i32 room_dir, i32 door_dir, const Rooms& rooms) {
        i32 east = 0;
        i32 south = 0;
        u32 rot = rotation;
        u32 mirror = kMirrorNone;
        if (door_dir == kEast && room_dir == kSouth) {
            east = -7;
        } else if (door_dir == kEast && room_dir == kNorth) {
            east = -7;
            south = 6;
            mirror = kMirrorLeftRight;
        } else if (door_dir == kNorth && room_dir == kEast) {
            east = 1;
            south = 14;
            rot = rotated(rotation, kCounterclockwise90);
        } else if (door_dir == kNorth && room_dir == kWest) {
            east = 7;
            south = 14;
            rot = rotated(rotation, kCounterclockwise90);
            mirror = kMirrorLeftRight;
        } else if (door_dir == kSouth && room_dir == kWest) {
            east = 7;
            south = -8;
            rot = rotated(rotation, kClockwise90);
        } else if (door_dir == kSouth && room_dir == kEast) {
            east = 1;
            south = -8;
            rot = rotated(rotation, kClockwise90);
            mirror = kMirrorLeftRight;
        } else if (door_dir == kWest && room_dir == kNorth) {
            east = 15;
            south = 6;
            rot = rotated(rotation, kClockwise180);
        } else if (door_dir == kWest && room_dir == kSouth) {
            east = 15;
            mirror = kMirrorFrontBack;
        }
        At pos = room_pos.relative(turned(rotation, kEast), east);
        pos = pos.relative(turned(rotation, kSouth), south);
        add(rooms.get2x2(random), pos, rot, mirror);
    }

    // MansionPiecePlacer.addRoom2x2Secret
    void add_room2x2_secret(At room_pos, u32 rotation, const Rooms& rooms) {
        At pos = room_pos.relative(turned(rotation, kEast), 1);
        add(rooms.get2x2_secret(random), pos, rotation, kMirrorNone);
    }
};

}  // namespace

// WoodlandMansionPieces.generateMansion
void generate_mansion(StartRandom& random, Region::Pos origin, u32 rotation, std::vector<MansionPart>& out) {
    Plan plan(random);
    Placer placer{random, out};
    placer.create_mansion({origin.x, origin.y, origin.z}, rotation, plan);
}

}  // namespace worldgen
