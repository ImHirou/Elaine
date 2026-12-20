// SPDX-License-Identifier: GPL-3.0-or-later
// The plan of an end city (EndCityPieces of the 26.3 jar): a house of three floors, and from its
// roof a tower; from a tower, bridges - or a fat tower, which has bridges of its own; at the far end
// of a bridge another house, or once in a city the ship. Each part is made by a generator
// (EndCityPieces.SectionGenerator: HOUSE_TOWER, TOWER, TOWER_BRIDGE, FAT_TOWER) whose pieces are kept
// only when none of them runs into a piece made before - recursiveChildren - eight deep at most.
//
// What comes of it is a list of templates - which, where, turned how, whether air in them is set -
// in the order vanilla makes its pieces, and the genDepth each is left with (the tag of the last
// generator that kept it); template_pieces.cpp makes the pieces of them.
#include <optional>
#include <string_view>

#include "worldgen/placing.hpp"
#include "worldgen/template.hpp"

namespace worldgen {

namespace {

using Pos = Region::Pos;

// The rotation a bridge is turned by from its tower's, and where it starts on the tower's piece:
// EndCityPieces.TOWER_BRIDGES and FAT_TOWER_BRIDGES.
struct Bridge {
    u32 rotation;
    Pos at;
};
constexpr Bridge kTowerBridges[4] = {
    {kRotationNone, {1, -1, 0}}, {kClockwise90, {6, -1, 1}}, {kCounterclockwise90, {0, -1, 5}}, {kClockwise180, {5, -1, 6}}};
constexpr Bridge kFatTowerBridges[4] = {
    {kRotationNone, {4, -1, 0}}, {kClockwise90, {12, -1, 4}}, {kCounterclockwise90, {0, -1, 8}}, {kClockwise180, {8, -1, 12}}};

enum class Section : u8 { kHouseTower, kTower, kTowerBridge, kFatTower };

// Rotation.getRotated
constexpr u32 rotated(u32 rotation, u32 by) { return (rotation + by) & 3; }

// A list of pieces, as indices into City::made: vanilla's lists hold the same pieces (one object
// each) and a genDepth set through one is set for all.
using List = std::vector<u32>;

struct City {
    StartRandom& random;
    std::vector<EndCityPart> made;  // every piece made, kept or not
    bool ship_created = false;      // TOWER_BRIDGE_GENERATOR.shipCreated, which init() clears for a city

    // new EndCityPiece(templateName, position, rotation, overwrite): genDepth 0.
    u32 piece(std::string_view name, Pos at, u32 rotation, bool overwrite) {
        const u16 tmpl = end_city_template(name);
        made.push_back(
            {tmpl, static_cast<u8>(rotation), overwrite, 0, at, template_box(tmpl, at, rotation, {0, 0, 0}, kMirrorNone)});
        return static_cast<u32>(made.size() - 1);
    }
    // EndCityPieces.addPiece: a piece at its parent's place, moved by where `offset` of the parent comes
    // to lie as the parent is turned (StructureTemplate.calculateConnectedPosition, to the child's zero).
    u32 add_piece(u32 parent, Pos offset, std::string_view name, u32 rotation, bool overwrite) {
        const EndCityPart of = made[parent];
        const Pos moved = transform(offset, kMirrorNone, of.rotation, {0, 0, 0});
        return piece(name, {of.at.x + moved.x, of.at.y + moved.y, of.at.z + moved.z}, rotation, overwrite);
    }
    // EndCityPieces.addHelper
    static u32 add(List& list, u32 piece) {
        list.push_back(piece);
        return piece;
    }

    bool recursive_children(Section section, i32 depth, u32 parent, std::optional<Pos> offset, List& pieces);
    bool generate(Section section, i32 depth, u32 parent, std::optional<Pos> offset, List& pieces);
    bool house_tower(i32 depth, u32 parent, Pos offset, List& pieces);
    bool tower(i32 depth, u32 parent, List& pieces);
    bool tower_bridge(i32 depth, u32 parent, List& pieces);
    bool fat_tower(i32 depth, u32 parent, List& pieces);
};

// EndCityPieces.recursiveChildren: what a generator makes, kept - and its genDepth all one number
// drawn for it - unless a piece of it runs into one of `pieces` that is not of its parent's depth.
bool City::recursive_children(Section section, i32 depth, u32 parent, std::optional<Pos> offset, List& pieces) {
    if (depth > 8) return false;
    List children;
    if (!generate(section, depth, parent, offset, children)) return false;
    const i32 tag = random.next_int();
    for (u32 child : children) {
        made[child].gen_depth = tag;
        const Box& box = made[child].box;
        for (u32 other : pieces)  // StructurePiece.findCollisionPiece: the first there is
            if (made[other].box.intersects(box)) {
                if (made[other].gen_depth != made[parent].gen_depth) return false;
                break;
            }
    }
    pieces.insert(pieces.end(), children.begin(), children.end());
    return true;
}

bool City::generate(Section section, i32 depth, u32 parent, std::optional<Pos> offset, List& pieces) {
    switch (section) {
        // (Only a bridge asks for a house, and it says where.)
        case Section::kHouseTower: return house_tower(depth, parent, *offset, pieces);
        case Section::kTower: return tower(depth, parent, pieces);
        case Section::kTowerBridge: return tower_bridge(depth, parent, pieces);
        case Section::kFatTower: return fat_tower(depth, parent, pieces);
    }
    return false;
}

// EndCityPieces.HOUSE_TOWER_GENERATOR: a house of one, two or three floors, and on the higher two a tower.
bool City::house_tower(i32 depth, u32 parent, Pos offset, List& pieces) {
    if (depth > 8) return false;
    const u32 rotation = made[parent].rotation;
    u32 last = add(pieces, add_piece(parent, offset, "base_floor", rotation, true));
    const i32 floors = random.next_int(3);
    if (floors == 0) {
        add(pieces, add_piece(last, {-1, 4, -1}, "base_roof", rotation, true));
    } else if (floors == 1) {
        last = add(pieces, add_piece(last, {-1, 0, -1}, "second_floor_2", rotation, false));
        last = add(pieces, add_piece(last, {-1, 8, -1}, "second_roof", rotation, false));
        recursive_children(Section::kTower, depth + 1, last, std::nullopt, pieces);
    } else {
        last = add(pieces, add_piece(last, {-1, 0, -1}, "second_floor_2", rotation, false));
        last = add(pieces, add_piece(last, {-1, 4, -1}, "third_floor_2", rotation, false));
        last = add(pieces, add_piece(last, {-1, 8, -1}, "third_roof", rotation, true));
        recursive_children(Section::kTower, depth + 1, last, std::nullopt, pieces);
    }
    return true;
}

// EndCityPieces.TOWER_GENERATOR: a tower of two to four pieces; from one of them bridges, under its top -
// or, where there is no piece to have them, a fat tower on it (or at the deepest, only the top).
bool City::tower(i32 depth, u32 parent, List& pieces) {
    const u32 rotation = made[parent].rotation;
    const i32 x = 3 + random.next_int(2);
    const i32 z = 3 + random.next_int(2);
    u32 last = add(pieces, add_piece(parent, {x, -3, z}, "tower_base", rotation, true));
    last = add(pieces, add_piece(last, {0, 7, 0}, "tower_piece", rotation, true));
    std::optional<u32> bridge_piece;
    if (random.next_int(3) == 0) bridge_piece = last;
    const i32 height = 1 + random.next_int(3);
    for (i32 i = 0; i < height; ++i) {
        last = add(pieces, add_piece(last, {0, 4, 0}, "tower_piece", rotation, true));
        if (i < height - 1 && random.next_boolean()) bridge_piece = last;
    }
    if (bridge_piece) {
        for (const Bridge& bridge : kTowerBridges)
            if (random.next_boolean()) {
                const u32 start =
                    add(pieces, add_piece(*bridge_piece, bridge.at, "bridge_end", rotated(rotation, bridge.rotation), true));
                recursive_children(Section::kTowerBridge, depth + 1, start, std::nullopt, pieces);
            }
        add(pieces, add_piece(last, {-1, 4, -1}, "tower_top", rotation, true));
    } else if (depth == 7) {
        add(pieces, add_piece(last, {-1, 4, -1}, "tower_top", rotation, true));
    } else {
        return recursive_children(Section::kFatTower, depth + 1, last, std::nullopt, pieces);
    }
    return true;
}

// EndCityPieces.TOWER_BRIDGE_GENERATOR: one to four lengths of bridge, flat or stairs up; at the end
// the ship - once in a city, by a chance that grows with the depth - or else a house, without which
// there is no bridge; and the bridge's end, turned back.
bool City::tower_bridge(i32 depth, u32 parent, List& pieces) {
    const u32 rotation = made[parent].rotation;
    const i32 length = random.next_int(4) + 1;
    u32 last = add(pieces, add_piece(parent, {0, 0, -4}, "bridge_piece", rotation, true));
    made[last].gen_depth = -1;
    i32 next_y = 0;
    for (i32 i = 0; i < length; ++i) {
        if (random.next_boolean()) {
            last = add(pieces, add_piece(last, {0, next_y, -4}, "bridge_piece", rotation, true));
            next_y = 0;
        } else {
            if (random.next_boolean())
                last = add(pieces, add_piece(last, {0, next_y, -4}, "bridge_steep_stairs", rotation, true));
            else
                last = add(pieces, add_piece(last, {0, next_y, -8}, "bridge_gentle_stairs", rotation, true));
            next_y = 4;
        }
    }
    if (!ship_created && random.next_int(10 - depth) == 0) {
        const i32 x = -8 + random.next_int(8);
        const i32 z = -70 + random.next_int(10);
        add(pieces, add_piece(last, {x, next_y, z}, "ship", rotation, true));
        ship_created = true;
    } else if (!recursive_children(Section::kHouseTower, depth + 1, last, Pos{-3, next_y + 1, -11}, pieces)) {
        return false;
    }
    last = add(pieces, add_piece(last, {4, next_y, 0}, "bridge_end", rotated(rotation, kClockwise180), true));
    made[last].gen_depth = -1;
    return true;
}

// EndCityPieces.FAT_TOWER_GENERATOR: a fat tower of one to three middles, the higher ones with
// bridges, and its top.
bool City::fat_tower(i32 depth, u32 parent, List& pieces) {
    const u32 rotation = made[parent].rotation;
    u32 last = add(pieces, add_piece(parent, {-3, 4, -3}, "fat_tower_base", rotation, true));
    last = add(pieces, add_piece(last, {0, 4, 0}, "fat_tower_middle", rotation, true));
    for (i32 i = 0; i < 2 && random.next_int(3) != 0; ++i) {
        last = add(pieces, add_piece(last, {0, 8, 0}, "fat_tower_middle", rotation, true));
        for (const Bridge& bridge : kFatTowerBridges)
            if (random.next_boolean()) {
                const u32 start = add(pieces, add_piece(last, bridge.at, "bridge_end", rotated(rotation, bridge.rotation), true));
                recursive_children(Section::kTowerBridge, depth + 1, start, std::nullopt, pieces);
            }
    }
    add(pieces, add_piece(last, {-2, 8, -2}, "fat_tower_top", rotation, true));
    return true;
}

}  // namespace

// The template of an end city's piece, by the name EndCityPieces gives it.
u16 end_city_template(std::string_view name) {
    for (const st::MansionTemplate& t : st::kEndCityTemplates)
        if (t.name == name) return t.id;
    DCHECK(false);  // (the names are the game's, and its templates are all in the tables)
    return st::kEndCityTemplates[0].id;
}

// EndCityPieces.startHouseTower: the first house, and the tower on its roof.
void generate_end_city(StartRandom& random, Pos origin, u32 rotation, std::vector<EndCityPart>& out) {
    City city{random, {}, false};
    List pieces;
    u32 last = City::add(pieces, city.piece("base_floor", origin, rotation, true));
    last = City::add(pieces, city.add_piece(last, {-1, 0, -1}, "second_floor_1", rotation, false));
    last = City::add(pieces, city.add_piece(last, {-1, 4, -1}, "third_floor_1", rotation, false));
    last = City::add(pieces, city.add_piece(last, {-1, 8, -1}, "third_roof", rotation, true));
    city.recursive_children(Section::kTower, 1, last, std::nullopt, pieces);
    out.reserve(pieces.size());
    for (u32 piece : pieces) out.push_back(city.made[piece]);
}

}  // namespace worldgen
