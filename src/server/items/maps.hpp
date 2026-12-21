// SPDX-License-Identifier: GPL-3.0-or-later
// Maps: what a map shows, and who is told. From the 26.3 jar:
//   MapItemSavedData (createFresh, tickCarriedBy, addDecoration and what it asks,
//   HoldingPlayer.nextUpdatePacket), MapItem.update and renderBiomePreviewMap, MapColor.
//
// A map is a square of 128 x 128 colours over a square of the world - a block a point at scale 0,
// two at 1, sixteen at 4 - and marks on it: whoever carries it, and what the stack that names it
// brought along (the cross of a treasure map). A map comes out of a loot table, of an empty map
// that is used, or of a cartography table, which makes one larger or locks it (server/items/maps.cpp).
// Nothing marks a map with a banner or hangs one in a frame.
//
// The pure half is here, so that it can be asked without a game; who carries what, the files and
// the packets are the game's (server/items/maps.cpp).
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "item/components.hpp"
#include "world/dimension.hpp"

namespace server {

struct MapData {
    static constexpr i32 kSide = 128;

    // MapDecoration, by the name the map keeps it under: a player's, or the stack's own ("+").
    struct Decoration {
        std::string key;
        u8 type;  // map_decoration_type
        i8 x, y;  // from the middle, in half points
        i8 rot;   // sixteenths of a turn
        bool same(const Decoration& o) const { return type == o.type && x == o.x && y == o.y && rot == o.rot; }
    };
    // MapItemSavedData.HoldingPlayer: what one who carries it has still to be told, and where its
    // drawing stands.
    struct Holder {
        Uuid who;
        std::string name;        // ...by which it is on the map (Player.getPlainTextName)
        bool dirty_data = true;  // (who begins to carry it is told all of it)
        i32 min_x = 0, min_y = 0, max_x = kSide - 1, max_y = kSide - 1;
        bool dirty_decorations = true;
        i32 tick = 0;
        i32 step = 0;
        // No player but another dimension's game, which has players that carry this map (Game::map_watched): what
        // changes on it is that game's to be told as a holder is (the same marks), and `away` are the names its
        // holders are on the map by - a mark of theirs stays as it was when they left this dimension
        // (tickCarriedBy adds one only for who is in the map's own).
        static constexpr u8 kPlayer = 0xFF;
        u8 game = kPlayer;
        std::vector<std::string> away;
    };

    i32 center_x = 0, center_z = 0;
    u8 scale = 0;  // 0..4: a point is 1 << scale blocks
    bool tracking = true, unlimited = true, locked = false;
    bool unsaved = true;  // its colours are not what its file holds
    // A copy of a map that is another dimension's (docs/conventions/dimensions.md, "A map held where it is not
    // drawn"): nobody draws on it here and it is no file of this game's; what it shows is what the game that
    // owns it sends (MapPart) for as long as somebody here carries it. `known`: something came.
    bool foreign = false, known = false;
    std::string told;                     // a copy: the names of its holders as the other games were told them last
    item::PatchId statics = 0;            // the stack's patch whose MAP_DECORATIONS were put on last (0: none yet)
    std::vector<Decoration> decorations;  // a LinkedHashMap: in the order they first came
    std::vector<Holder> carried_by;
    u8 colors[kSide * kSide] = {};

    Holder* find_holder(const Uuid& who);
    Holder* watcher(u8 game);                   // the Holder that is that game
    bool vouched(std::string_view name) const;  // a holder here, or one of a game that watches, is on the map by it
    Holder& holder(const Uuid& who);            // getHoldingPlayer: the one there is, or a new one
    // updateColor / setColor: the point is that colour, and whoever carries the map is to be told.
    bool update_color(i32 x, i32 y, u8 color);
    bool has(std::string_view key) const;
    // addDecoration: a mark of that kind for what stands at (x, z) in the world, turned `yrot`
    // degrees - where the map has room for it, and no mark where it has none.
    void add_decoration(u32 type, std::string_view key, double x, double z, double yrot);
    void remove_decoration(std::string_view key);
};

// MapColor.getPackedId: a colour and one of its four shades, as a map holds a point.
namespace map_color {
inline constexpr u32 kNone = 0, kWater = 12, kOrange = 15, kBrown = 26;  // MapColor.NONE, WATER, COLOR_ORANGE, COLOR_BROWN, by id
inline constexpr u32 kLow = 0, kNormal = 1, kHigh = 2, kLowest = 3;      // MapColor.Brightness, by id
constexpr u8 packed(u32 color, u32 brightness) { return static_cast<u8>(color << 2 | (brightness & 3)); }
}  // namespace map_color

// Note::kMapPart begins with this (behind the Note): what a map is, the rectangle of its colours that follows
// (`width` * `height` bytes; none: 0), and then - `has_marks` - its marks, `marks` of them: a type, x, y, a
// rotation (a byte each) and the key, ended by a 0.
struct MapPart {
    i32 center_x = 0, center_z = 0;
    u8 scale = 0, flags = 0;  // flags: 1 tracking, 2 unlimited, 4 locked
    u8 x = 0, y = 0;
    u16 width = 0, height = 0;
    u8 has_marks = 0, pad = 0;
    u16 marks = 0;
};

// The id of a map_decoration_type by its name ("minecraft:player"); 0xFF: there is none.
u32 map_decoration_type(std::string_view name);

// MapItem.renderBiomePreviewMap, once the biomes are known: `watery` says of each of the map's
// 128 x 128 points whether its biome is one maps draw as water - the shores come out brown, the
// water orange and striped. (Only the points that get a colour are set.)
void map_preview(const u8* watery, MapData& map);

// MapItem.update: what the world looks like from above around (x, z), drawn onto the map - a
// sixteenth of its columns a call, more where the last column changed. A point whose chunk is not
// loaded stays as it is (vanilla loads the chunk).
void map_draw(MapData& map, MapData::Holder& holder, const world::Dimension& world, double x, double z);

}  // namespace server
