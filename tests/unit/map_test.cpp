// SPDX-License-Identifier: GPL-3.0-or-later
// Maps by themselves: where a map lies, where a mark stands on it, what it shows of a place nobody
// has been to. The numbers are worked out from the jar's formulas (MapItemSavedData.createFresh,
// addDecoration, MapItem.renderBiomePreviewMap) - and the marks are the ones a vanilla server sent
// for the same map and the same player (tools/vanilla/map_probe.py).
#include <gtest/gtest.h>

#include <vector>

#include "phys/mth.hpp"
#include "server/items/maps.hpp"
#include "worldgen/locate.hpp"

using server::MapData;
namespace mc = server::map_color;

namespace {

TEST(Maps, AMapLiesOnTheGridOfItsScale) {
    // createFresh: "size = 128 << scale; area = floor((origin + 64) / size); centre = area * size + size / 2 - 64"
    EXPECT_EQ(worldgen::map_center(0, 0), 0);
    EXPECT_EQ(worldgen::map_center(63, 0), 0);
    EXPECT_EQ(worldgen::map_center(64, 0), 128);
    EXPECT_EQ(worldgen::map_center(-64, 0), 0);
    EXPECT_EQ(worldgen::map_center(-65, 0), -128);
    EXPECT_EQ(worldgen::map_center(-295, 1), -192);  // a treasure map: two blocks a point
    EXPECT_EQ(worldgen::map_center(57, 1), 64);
    EXPECT_EQ(worldgen::map_center(0, 2), 192);  // an explorer's map: four
    EXPECT_EQ(worldgen::map_center(-1000, 2), -832);
    EXPECT_EQ(worldgen::map_center(100000, 4), 99264);
}

TEST(Maps, MarksStandWhereVanillaPutsThem) {
    const u32 player = server::map_decoration_type("minecraft:player"), cross = server::map_decoration_type("minecraft:red_x");
    const u32 off_map = server::map_decoration_type("minecraft:player_off_map"),
              off_limits = server::map_decoration_type("minecraft:player_off_limits");
    ASSERT_NE(player, 0xFFu);
    ASSERT_NE(cross, 0xFFu);
    EXPECT_EQ(server::map_decoration_type("minecraft:nothing"), 0xFFu);
    MapData map;
    map.center_x = -192, map.center_z = 64, map.scale = 1;
    MapData::Holder& holder = map.holder(Uuid{1, 2});
    holder.dirty_decorations = false;
    // What a vanilla server showed on this map: its treasure at (-295, 57), and the bot at (-271.5, -15.5) facing south.
    map.add_decoration(cross, "+", -295.0, 57.0, 180.0);
    map.add_decoration(player, "Bot", -271.5, -15.5, 0.0);
    ASSERT_EQ(map.decorations.size(), 2u);
    EXPECT_EQ(map.decorations[0].type, cross);
    EXPECT_EQ(map.decorations[0].x, -102);
    EXPECT_EQ(map.decorations[0].y, -6);
    EXPECT_EQ(map.decorations[0].rot, 8);
    EXPECT_EQ(map.decorations[1].type, player);
    EXPECT_EQ(map.decorations[1].x, -79);
    EXPECT_EQ(map.decorations[1].y, -79);
    EXPECT_EQ(map.decorations[1].rot, 0);
    EXPECT_TRUE(holder.dirty_decorations);
    // The same again changes nothing, and nobody is told.
    holder.dirty_decorations = false;
    map.add_decoration(player, "Bot", -271.5, -15.5, 0.0);
    EXPECT_FALSE(holder.dirty_decorations);
    // calculateRotation: sixteenths of a turn, half a step added the way it turns; "(byte)(int)"
    map.add_decoration(player, "Bot", -271.5, -15.5, -90.0);
    EXPECT_EQ(map.decorations[1].rot, -4);
    map.add_decoration(player, "Bot", -271.5, -15.5, 350.0);
    EXPECT_EQ(map.decorations[1].rot, 15);
    EXPECT_TRUE(holder.dirty_decorations);
    // Off the map it is a mark at the edge - near by, the small one; far off, on a map that tracks
    // without limit, the smallest; on another, none.
    map.add_decoration(player, "Bot", 0.0, 64.0, 0.0);  // 96 points east of the middle
    EXPECT_EQ(map.decorations[1].type, off_map);
    EXPECT_EQ(map.decorations[1].x, 127);
    EXPECT_EQ(map.decorations[1].y, 0);
    map.add_decoration(player, "Bot", -192.0, -2000.0, 0.0);  // a thousand points north
    EXPECT_EQ(map.decorations[1].type, off_limits);
    EXPECT_EQ(map.decorations[1].y, -128);
    map.unlimited = false;
    map.add_decoration(player, "Bot", -192.0, -2000.0, 0.0);
    ASSERT_EQ(map.decorations.size(), 1u);
    EXPECT_TRUE(map.has("+"));
    EXPECT_FALSE(map.has("Bot"));
    // ...and a mark that is no player's is only on such a map where it is on the map.
    map.add_decoration(cross, "far", 5000.0, 64.0, 180.0);
    EXPECT_FALSE(map.has("far"));
    map.unlimited = true;
    map.add_decoration(cross, "far", 5000.0, 64.0, 180.0);
    ASSERT_TRUE(map.has("far"));
    EXPECT_EQ(map.decorations.back().x, 127);
    // The order is that of a LinkedHashMap: who is put again keeps its place.
    map.add_decoration(cross, "+", -290.0, 57.0, 180.0);
    EXPECT_EQ(map.decorations[0].key, "+");
    EXPECT_EQ(map.decorations[0].x, -97);  // "(byte)(int)(-98 + 0.5)": towards nought
}

TEST(Maps, WhoCarriesAMapIsToldWhatChanged) {
    MapData map;
    MapData::Holder& a = map.holder(Uuid{1, 1});
    // A new holder is told everything.
    EXPECT_TRUE(a.dirty_data);
    EXPECT_EQ(a.min_x, 0);
    EXPECT_EQ(a.max_x, 127);
    EXPECT_EQ(a.max_y, 127);
    a.dirty_data = false;
    EXPECT_FALSE(map.update_color(5, 6, 0));  // (it is that colour)
    EXPECT_FALSE(a.dirty_data);
    EXPECT_TRUE(map.update_color(5, 6, 61));
    EXPECT_TRUE(map.update_color(9, 2, 33));
    EXPECT_TRUE(a.dirty_data);
    EXPECT_EQ(a.min_x, 5);
    EXPECT_EQ(a.max_x, 9);
    EXPECT_EQ(a.min_y, 2);
    EXPECT_EQ(a.max_y, 6);
    EXPECT_EQ(map.colors[5 + 6 * 128], 61);
    EXPECT_EQ(&map.holder(Uuid{1, 1}), &a);
    EXPECT_EQ(map.find_holder(Uuid{9, 9}), nullptr);
}

TEST(Maps, AMapOfAPlaceNobodyHasBeenToShowsItsWaters) {
    // renderBiomePreviewMap. All water: every other row is striped orange - the shade by
    // "(mx + (int)(Mth.sin(mz) * 7)) / 8 % 5": low, normal, high, normal, low - and the rows between
    // are left alone. The outermost points are never set.
    std::vector<u8> water(128 * 128, 1);
    MapData sea;
    server::map_preview(water.data(), sea);
    const auto at = [](const MapData& m, i32 x, i32 z) { return m.colors[x + z * 128]; };
    EXPECT_EQ(static_cast<i32>(phys::mth_sin(2.0) * 7.0f), 6);
    EXPECT_EQ(at(sea, 1, 2), mc::packed(mc::kOrange, mc::kLow));      // (1 + 6) / 8 = 0
    EXPECT_EQ(at(sea, 2, 2), mc::packed(mc::kOrange, mc::kNormal));   // 1
    EXPECT_EQ(at(sea, 10, 2), mc::packed(mc::kOrange, mc::kHigh));    // 2
    EXPECT_EQ(at(sea, 18, 2), mc::packed(mc::kOrange, mc::kNormal));  // 3
    EXPECT_EQ(at(sea, 26, 2), mc::packed(mc::kOrange, mc::kLow));     // 4
    EXPECT_EQ(at(sea, 34, 2), mc::packed(mc::kOrange, mc::kLow));     // 5 % 5 = 0
    EXPECT_EQ(at(sea, 10, 3), 0);
    EXPECT_EQ(at(sea, 0, 2), 0);
    EXPECT_EQ(at(sea, 127, 2), 0);
    EXPECT_EQ(at(sea, 10, 0), 0);
    // One point of water in land: the point orange and dark (no water around it), the eight
    // around it brown - the darkest, with one point of water beside each.
    std::vector<u8> pond(128 * 128, 0);
    pond[40 + 50 * 128] = 1;
    MapData land;
    server::map_preview(pond.data(), land);
    EXPECT_EQ(at(land, 40, 50), mc::packed(mc::kOrange, mc::kLowest));
    EXPECT_EQ(at(land, 39, 49), mc::packed(mc::kBrown, mc::kLowest));
    EXPECT_EQ(at(land, 41, 50), mc::packed(mc::kBrown, mc::kLowest));
    EXPECT_EQ(at(land, 42, 50), 0);
    // A shore: land with more than three points of water around it is the lighter brown, and
    // water with land beside it gets lighter the more water there is.
    std::vector<u8> shore(128 * 128, 0);
    for (i32 z = 0; z < 128; ++z)
        for (i32 x = 64; x < 128; ++x) shore[static_cast<usize>(x + z * 128)] = 1;
    shore[63 + 20 * 128] = 1;  // a bay of one point
    MapData coast;
    server::map_preview(shore.data(), coast);
    EXPECT_EQ(at(coast, 63, 60), mc::packed(mc::kBrown, mc::kLowest));  // three of water to its east
    EXPECT_EQ(at(coast, 62, 60), 0);
    EXPECT_EQ(at(coast, 64, 60), mc::packed(mc::kOrange, mc::kLow));     // five around it
    EXPECT_EQ(at(coast, 63, 19), mc::packed(mc::kBrown, mc::kNormal));   // the bay to its south, and three east: four
    EXPECT_EQ(at(coast, 64, 20), mc::packed(mc::kOrange, mc::kNormal));  // six
}

}  // namespace
