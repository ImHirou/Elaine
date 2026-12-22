// SPDX-License-Identifier: GPL-3.0-or-later
// Maps by themselves: where a map lies, where a mark stands on it, what it shows of a place nobody
// has been to, what its file holds, how fast maps are made. The numbers are worked out from the jar's formulas
// (MapItemSavedData.createFresh, addDecoration, MapItem.renderBiomePreviewMap) - and the marks are the ones a vanilla
// server sent for the same map and the same player (tools/vanilla/map_probe.py).
#include <gtest/gtest.h>

#include <algorithm>
#include <limits>
#include <string>
#include <vector>

#include "phys/mth.hpp"
#include "server/dimensions.hpp"
#include "server/items/framed_line.hpp"
#include "server/items/maps.hpp"
#include "worldgen/locate.hpp"

using server::MapData;
namespace mc = server::map_color;

namespace {

u64 key(std::string_view name) { return MapData::key_of(name); }
i8 turned(double yrot) { return server::map_turn(yrot); }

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
    holder.marks = map.marks;
    // What a vanilla server showed on this map: its treasure at (-295, 57), and the bot at (-271.5, -15.5) facing south.
    map.add_decoration(cross, key("+"), -295.0, 57.0, turned(180.0));
    map.add_decoration(player, key("Bot"), -271.5, -15.5, turned(0.0));
    ASSERT_EQ(map.decorations.size(), 2u);
    EXPECT_EQ(map.decorations[0].shown.type, cross);
    EXPECT_EQ(map.decorations[0].shown.x, -102);
    EXPECT_EQ(map.decorations[0].shown.y, -6);
    EXPECT_EQ(map.decorations[0].shown.rot, 8);
    EXPECT_EQ(map.decorations[1].shown.type, player);
    EXPECT_EQ(map.decorations[1].shown.x, -79);
    EXPECT_EQ(map.decorations[1].shown.y, -79);
    EXPECT_EQ(map.decorations[1].shown.rot, 0);
    EXPECT_TRUE(map.marks_due(holder));
    // The same again changes nothing, and nobody is told.
    holder.marks = map.marks;
    map.add_decoration(player, key("Bot"), -271.5, -15.5, turned(0.0));
    EXPECT_FALSE(map.marks_due(holder));
    // calculateRotation: sixteenths of a turn, half a step added the way it turns; "(byte)(int)", and of that
    // MapDecoration keeps "rot & 15"
    map.add_decoration(player, key("Bot"), -271.5, -15.5, turned(-90.0));
    EXPECT_EQ(map.decorations[1].shown.rot, 12);  // (-98 * 16 / 360: -4)
    map.add_decoration(player, key("Bot"), -271.5, -15.5, turned(350.0));
    EXPECT_EQ(map.decorations[1].shown.rot, 15);
    EXPECT_TRUE(map.marks_due(holder));
    // Off the map it is a mark at the edge - near by, the small one; far off, on a map that tracks
    // without limit, the smallest; on another, none.
    map.add_decoration(player, key("Bot"), 0.0, 64.0, turned(0.0));  // 96 points east of the middle
    EXPECT_EQ(map.decorations[1].shown.type, off_map);
    EXPECT_EQ(map.decorations[1].shown.x, 127);
    EXPECT_EQ(map.decorations[1].shown.y, 0);
    map.add_decoration(player, key("Bot"), -192.0, -2000.0, turned(0.0));  // a thousand points north
    EXPECT_EQ(map.decorations[1].shown.type, off_limits);
    EXPECT_EQ(map.decorations[1].shown.y, -128);
    map.unlimited = false;
    map.add_decoration(player, key("Bot"), -192.0, -2000.0, turned(0.0));
    ASSERT_EQ(map.decorations.size(), 1u);
    EXPECT_TRUE(map.has(key("+")));
    EXPECT_FALSE(map.has(key("Bot")));
    // ...and a mark that is no player's is only on such a map where it is on the map.
    map.add_decoration(cross, key("far"), 5000.0, 64.0, turned(180.0));
    EXPECT_FALSE(map.has(key("far")));
    map.unlimited = true;
    map.add_decoration(cross, key("far"), 5000.0, 64.0, turned(180.0));
    ASSERT_TRUE(map.has(key("far")));
    EXPECT_EQ(map.decorations.back().shown.x, 127);
    // The order is that of a LinkedHashMap: who is put again keeps its place.
    map.add_decoration(cross, key("+"), -290.0, 57.0, turned(180.0));
    EXPECT_EQ(map.decorations[0].key, key("+"));
    EXPECT_EQ(map.decorations[0].shown.x, -97);  // "(byte)(int)(-98 + 0.5)": towards nought
    // Where a mark is found last it is looked for first - and found all the same where it is another's place by now.
    u32 at = 77;
    map.add_decoration(player, key("Bot"), -271.5, -15.5, turned(0.0), &at);
    EXPECT_EQ(at, 2u);
    map.remove_decoration(key("+"));
    map.add_decoration(player, key("Bot"), -271.5, -15.5, turned(90.0), &at);
    EXPECT_EQ(at, 1u);
    ASSERT_EQ(map.decorations.size(), 2u);
    EXPECT_EQ(map.decorations[1].shown.rot, 4);  // (98 * 16 / 360)
}

// A stack may say anything of its marks: where Java's casts have an answer, so has this.
TEST(Maps, AMarkAtNoPlaceAtAllIsStillAMark) {
    const u32 cross = server::map_decoration_type("minecraft:red_x");
    const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
    MapData map;
    const MapData::Mark nowhere = map.place(cross, nan, nan, turned(nan));
    EXPECT_EQ(nowhere, (MapData::Mark{static_cast<u8>(cross), 0, 0, 0}));  // "(int) NaN" is nought
    const MapData::Mark beyond = map.place(cross, inf, -1e300, turned(1e30));
    EXPECT_EQ(beyond, (MapData::Mark{static_cast<u8>(cross), 127, -128, 15}));  // "(byte)(int) 1e30 & 15": the int's highest
    EXPECT_EQ(turned(-inf), 0);
    map.unlimited = false;
    EXPECT_FALSE(map.place(cross, nan, 0.0, 0));  // (isInsideMap: no comparison holds of NaN)
}

// tickCarriedBy's last: a stack's marks are put on where the map has none of that name - and the one of a player who
// has the name of a mark lies over it for as long as that player is on the map.
TEST(Maps, WhatAStackBringsStaysOnTheMap) {
    const u32 player = server::map_decoration_type("minecraft:player"), cross = server::map_decoration_type("minecraft:red_x"),
              mansion = server::map_decoration_type("minecraft:mansion");
    MapData map;
    MapData::Holder& holder = map.holder(Uuid{1, 2}, "Bot");
    EXPECT_EQ(holder.key, key("Bot"));
    holder.marks = map.marks;
    EXPECT_TRUE(map.bring_decoration(cross, key("+"), 10.0, 10.0, turned(0.0)));
    EXPECT_TRUE(map.marks_due(holder));
    holder.marks = map.marks;
    EXPECT_FALSE(map.bring_decoration(mansion, key("+"), 20.0, 20.0, turned(0.0)));  // "if (!this.decorations.containsKey(id))"
    EXPECT_FALSE(map.marks_due(holder));
    EXPECT_EQ(map.decorations[0].shown.type, cross);
    // A mark that a stack calls "Bot", and Bot himself.
    EXPECT_TRUE(map.bring_decoration(mansion, key("Bot"), -10.0, 0.0, turned(0.0)));
    map.add_decoration(player, key("Bot"), 30.0, 0.0, turned(0.0));
    ASSERT_EQ(map.decorations.size(), 2u);
    EXPECT_EQ(map.decorations[1].shown.type, player);
    EXPECT_FALSE(map.bring_decoration(cross, key("Bot"), 0.0, 0.0, turned(0.0)));
    map.remove_decoration(key("Bot"));
    ASSERT_EQ(map.decorations.size(), 2u);
    EXPECT_EQ(map.decorations[1].shown, (MapData::Mark{static_cast<u8>(mansion), -19, 0, 0}));  // "(byte)(int)(-20 + 0.5)"
    // The other way about: he was there first.
    map.add_decoration(player, key("Eve"), 30.0, 0.0, turned(0.0));
    EXPECT_TRUE(map.bring_decoration(cross, key("Eve"), 0.0, 0.0, turned(0.0)));
    EXPECT_EQ(map.decorations.back().shown.type, player);
    map.remove_decoration(key("Eve"));
    EXPECT_EQ(map.decorations.back().shown.type, cross);
    // ...and a player who brought none is off the map when he is.
    map.add_decoration(player, key("Zoe"), 30.0, 0.0, turned(0.0));
    map.remove_decoration(key("Zoe"));
    EXPECT_FALSE(map.has(key("Zoe")));
    EXPECT_EQ(map.decorations.size(), 3u);
    // One that lies beyond the edge of a map that shows nothing there is none.
    map.unlimited = false;
    EXPECT_FALSE(map.bring_decoration(cross, key("far"), 5000.0, 0.0, turned(0.0)));
    EXPECT_FALSE(map.has(key("far")));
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

// The nether's maps: calculateRotation there asks for the game's time and not which way something is turned - "s =
// (int)(level.getGameTime() / 10L); (byte)(s * s * 34187121 + s * 121 >> 15 & 15)", ints that wrap.
TEST(Maps, EveryMarkSpinsInTheNether) {
    EXPECT_EQ(server::map_spin(0), 0);
    EXPECT_EQ(server::map_spin(9), 0);
    EXPECT_EQ(server::map_spin(10), 3);   // 34187121 + 121 = 34187242, which is 1043 * 2^15 and more: 1043 = 65 * 16 + 3
    EXPECT_EQ(server::map_spin(19), 3);   // (ten ticks long)
    EXPECT_EQ(server::map_spin(20), 13);  // 4 * 34187121 + 2 * 121 = 136748726: 4173 = 260 * 16 + 13
    EXPECT_EQ(server::map_spin(30), 13);  // 9 * 34187121 + 3 * 121 = 307684452: 9389 = 586 * 16 + 13
    EXPECT_EQ(server::map_spin(80), 3);   // 64 * 34187121 + 8 * 121 = 2187976712, as an int -2106990584: -64301 = -4019 * 16 + 3
    EXPECT_EQ(server::map_spin(24000), 8);
    EXPECT_EQ(server::map_spin(21474836470), 3);  // (the largest int there is, and the next: "(int)" takes the low half)
    EXPECT_EQ(server::map_spin(21474836480), 0);
}

// ...and what is drawn on them, for the sky is stone: MapItem.update, where dimensionType().hasCeiling() - "noise = x + z *
// 231871; noise = noise * noise * 31287121 + noise * 11", dirt where bit 20 of that is 0, stone where it is 1.
TEST(Maps, UnderACeilingAMapShowsDirtAndStoneByChance) {
    constexpr u32 dirt = 10, stone = 11;  // MapColor.DIRT, STONE
    EXPECT_EQ(server::ceiling_color(0, 0), dirt);
    EXPECT_EQ(server::ceiling_color(1, 0), stone);   // 31287121 + 11 = 31287132, which is 29 * 2^20 and more: odd
    EXPECT_EQ(server::ceiling_color(2, 0), stone);   // 4 * 31287121 + 22 = 125148506: 119
    EXPECT_EQ(server::ceiling_color(3, 0), dirt);    // 9 * 31287121 + 33 = 281584122: 268
    EXPECT_EQ(server::ceiling_color(-1, 0), stone);  // 31287121 - 11 = 31287110: 29
    // (From here on they wrap: 231871 squared is 53764160641 already.)
    EXPECT_EQ(server::ceiling_color(0, 1), stone);
    EXPECT_EQ(server::ceiling_color(0, -1), dirt);
    EXPECT_EQ(server::ceiling_color(1, 1), dirt);
    EXPECT_EQ(server::ceiling_color(-64, -64), dirt);
    EXPECT_EQ(server::ceiling_color(100, -100), stone);
    EXPECT_EQ(server::ceiling_color(12345, 6789), stone);
    EXPECT_EQ(server::ceiling_color(29999999, -29999999), stone);
    u32 stones = 0;
    for (i32 z = -64; z < 64; ++z)
        for (i32 x = -64; x < 64; ++x) stones += server::ceiling_color(x, z) == stone;
    EXPECT_EQ(stones, 8184u);  // (of 16384)
}

// ---------------------------------------------------------------------------- carried in another dimension

namespace {

constexpr u8 kNether = server::kNetherDimension, kEnd = server::kEndDimension;
using Said = MapData::Said;
using Word = std::vector<Said>;

// What a game says of one of its players: which ServerPlayer of that name it is, and what of it.
Said said(std::string_view name, u64 what = Said::kCarries, u64 life = 1) { return {key(name), life, what}; }
Uuid uuid(std::string_view name) { return {1, key(name)}; }

// A map in its dimension's game: Ann, Ben and Eve have stood on it.
struct Carried {
    MapData map;
    u64 now = 1000;

    // `name` carries it here, in this loop: a holder, whose look puts it on (Game::carry_map).
    void here(std::string_view name, u64 life = 1) {
        MapData::Holder& h = map.holder(uuid(name), name, life);
        h.ticked = now;
        map.look_at_absent(true);
        map.add_decoration(server::map_decoration_type("minecraft:player"), h.key, 0.0, 0.0, 0);
    }
    // ...and goes to another dimension with this loop's end - with the map, for it carried it.
    void goes(std::string_view name, bool hides = false) { EXPECT_TRUE(map.leaves(uuid(name), true, hides, now + 1)); }
    void hears(u8 from, const Word& word, bool whole = false) { map.hear_word(from, word, whole, ++now); }
    bool shows(std::string_view name) const { return map.has(key(name)); }
};

}  // namespace

// Two games have players that carry a map: when nobody does in the one any more, the other is told as before.
TEST(Maps, EachGameThatWatchesIsAHolderByItself) {
    Carried c;
    for (const std::string_view name : {"Ann", "Ben", "Eve"}) c.here(name), c.goes(name);
    c.hears(kNether, {said("Ann"), said("Ben")}, true);
    c.hears(kEnd, {said("Eve")}, true);
    ASSERT_TRUE(c.map.watcher(kNether) && c.map.watcher(kEnd));
    EXPECT_TRUE(c.map.watcher(kEnd)->dirty_data && c.map.marks_due(*c.map.watcher(kEnd)));  // (all of it, to begin with)
    EXPECT_TRUE(c.shows("Ann") && c.shows("Ben") && c.shows("Eve"));
    // Ben puts it away, and the others look: he is off the map, and nobody else is.
    c.hears(kNether, {said("Ann")});
    EXPECT_TRUE(c.shows("Ann") && c.shows("Eve"));
    EXPECT_FALSE(c.shows("Ben"));
    // Nobody in the nether has it any more. The end's game still watches, and is told of that.
    c.map.watcher(kEnd)->marks = c.map.marks;
    c.hears(kNether, {});
    EXPECT_EQ(c.map.watcher(kNether), nullptr);
    ASSERT_NE(c.map.watcher(kEnd), nullptr);
    EXPECT_TRUE(c.map.marks_due(*c.map.watcher(kEnd)));
    EXPECT_FALSE(c.shows("Ann"));
    EXPECT_TRUE(c.shows("Eve") && c.map.carried_elsewhere() && c.map.tended());
    c.hears(kEnd, {});
    EXPECT_FALSE(c.map.carried_elsewhere() || c.map.tended());
}

// tickCarriedBy is the one place that drops a holder, and somebody has to carry the map for it: one who throws it down in
// another dimension and takes it up again stands on it where it left - if nobody else has had it in the meantime.
TEST(Maps, AMapThatLiesOnTheGroundForgetsNobody) {
    Carried c;
    c.here("Ann"), c.goes("Ann");
    c.hears(kNether, {said("Ann")}, true);
    c.hears(kNether, {});
    EXPECT_TRUE(c.shows("Ann"));
    c.now += 5000;
    c.hears(kNether, {said("Ann")}, true);
    EXPECT_TRUE(c.shows("Ann"));
    // Ben takes it up: he looks, wherever he is.
    c.hears(kNether, {});
    c.hears(kNether, {said("Ben")}, true);
    EXPECT_FALSE(c.shows("Ann") || c.shows("Ben"));
    c.hears(kNether, {said("Ann"), said("Ben")});
    EXPECT_FALSE(c.shows("Ann"));
    // The same of one who takes it up in the map's own dimension.
    for (const std::string_view other : {"Ben", "Ann"}) {
        Carried d;
        d.here("Ann"), d.goes("Ann");
        d.hears(kEnd, {said("Ann")}, true);
        d.hears(kEnd, {});
        EXPECT_TRUE(d.shows("Ann"));
        d.here(other);
        EXPECT_EQ(d.shows("Ann"), other == "Ann");
        EXPECT_TRUE(d.map.absent.empty());
    }
}

// Who takes the map from one dimension to another holds it all the way (vanilla: it is the same ServerPlayer): its mark
// waits for the word of the game it went to - or does not have to, if that came first.
TEST(Maps, WhoGoesOnWithAMapStaysOnIt) {
    Carried c;
    for (const std::string_view name : {"Ann", "Ben", "Eve"}) c.here(name), c.goes(name);
    EXPECT_TRUE(c.map.carried_elsewhere() && c.map.tended());  // (they are on their way)
    c.hears(kNether, {said("Ann"), said("Ben"), said("Eve")}, true);
    c.hears(kNether, {said("Eve"), said("Ann", Said::kGoneOn)});  // (Ben has put it away)
    EXPECT_TRUE(c.shows("Ann") && c.shows("Eve"));
    EXPECT_FALSE(c.shows("Ben"));
    c.hears(kEnd, {said("Ann")}, true);
    c.now += 200;
    c.map.stop_waiting(c.now);
    EXPECT_TRUE(c.shows("Ann"));
    // Back again, and the nether's word is the first to come: before the end's last but one, even. (Each game's words come
    // in order, and those of two in any.)
    c.hears(kNether, {said("Eve"), said("Ann")});
    c.hears(kEnd, {said("Ann")});
    c.hears(kEnd, {said("Ann", Said::kGoneOn)});
    c.now += 200;
    c.map.stop_waiting(c.now);
    EXPECT_TRUE(c.shows("Ann"));
    // On to where nobody ever says that it has it: it is waited for, and then it is one who does not carry it.
    c.hears(kNether, {said("Eve"), said("Ann", Said::kGoneOn)});
    c.map.stop_waiting(c.now + 99);
    EXPECT_TRUE(c.shows("Ann"));
    c.map.stop_waiting(c.now + 100);
    EXPECT_FALSE(c.shows("Ann"));
    // Home: it is this game's to see from here on, and what is still said of it there is of before.
    c.here("Eve");
    c.hears(kNether, {said("Eve")});
    c.hears(kNether, {said("Eve", Said::kGoneOn)});
    EXPECT_TRUE(c.shows("Eve") && c.map.holds(key("Eve")));
    EXPECT_TRUE(c.map.absent.empty());
}

// hasMapInvisibilityItemEquipped: who wears a carved pumpkin in another dimension is on the map for itself alone - and when
// anybody else has looked, for nobody: nothing puts on it who is not in its dimension.
TEST(Maps, WhoHidesInAnotherDimensionIsOffTheMapWhenSomebodyElseLooks) {
    Carried c;
    c.here("Ann"), c.goes("Ann");
    c.hears(kNether, {said("Ann", Said::kHides)}, true);
    EXPECT_TRUE(c.shows("Ann"));  // (nobody else carries it)
    c.hears(kEnd, {said("Ben")}, true);
    EXPECT_FALSE(c.shows("Ann"));
    c.hears(kNether, {said("Ann")});  // (she takes it off again)
    EXPECT_FALSE(c.shows("Ann"));
    // Who carries it in the map's own dimension looks, too - and two who hide are off the map for each other.
    Carried d;
    d.here("Ann"), d.goes("Ann");
    d.hears(kNether, {said("Ann", Said::kHides)}, true);
    d.here("Ben");
    EXPECT_FALSE(d.shows("Ann"));
    d.goes("Ben");
    d.hears(kNether, {said("Ann", Said::kHides), said("Ben")});
    EXPECT_TRUE(d.shows("Ben"));
    d.hears(kNether, {said("Ann", Said::kHides), said("Ben", Said::kHides)});
    EXPECT_FALSE(d.shows("Ben"));
    // Who leaves wearing it takes its mark along, if somebody else has the map; else it stays where it left.
    for (const bool alone : {true, false}) {
        Carried e;
        if (!alone) e.here("Ben");
        e.here("Ann");
        e.goes("Ann", true);
        EXPECT_EQ(e.shows("Ann"), alone);
    }
}

// "if (otherPlayer.isRemoved() || ...)": who died, or left the server, and is back is another ServerPlayer, and no holder of
// what that one held.
TEST(Maps, AnotherServerPlayerOfTheNameIsAnother) {
    Carried c;
    c.here("Ann", 1), c.goes("Ann");
    c.hears(kNether, {said("Ann", Said::kCarries, 1)}, true);
    c.hears(kNether, {said("Ann", Said::kCarries, 2)});  // (with what she had: the game rule that keeps an inventory)
    EXPECT_FALSE(c.shows("Ann"));
    // The map lies there while she leaves the server and is back.
    Carried d;
    d.here("Ann", 1), d.goes("Ann");
    d.hears(kNether, {said("Ann", Said::kCarries, 1)}, true);
    d.hears(kNether, {});
    EXPECT_TRUE(d.shows("Ann"));
    d.hears(kNether, {said("Ann", Said::kCarries, 2)}, true);
    EXPECT_FALSE(d.shows("Ann"));
    // In the map's own dimension she is put on it anew: the last of all, as who begins to carry it.
    Carried e;
    e.here("Ann", 1), e.goes("Ann"), e.here("Ben");
    e.hears(kNether, {said("Ann", Said::kCarries, 1)}, true);
    e.here("Ann", 2);
    ASSERT_EQ(e.map.decorations.size(), 2u);
    EXPECT_EQ(e.map.decorations[1].key, key("Ann"));
    // Who leaves the server from here is off it at once.
    EXPECT_TRUE(e.map.leaves(uuid("Ann"), false, false, e.now + 1));
    EXPECT_FALSE(e.shows("Ann") || e.map.leaves(uuid("Ann"), false, false, e.now + 1));
    EXPECT_TRUE(e.shows("Ben"));
}

// A game that says it has nothing of the map is told all of it - one that is a holder already, too: what it had been told
// was for a copy that it has let go of since.
TEST(Maps, AGameThatHasNothingOfTheMapIsToldAllOfIt) {
    Carried c;
    c.hears(kNether, {said("Ann")}, true);
    MapData::Holder& h = *c.map.watcher(kNether);
    h.dirty_data = false, h.marks = c.map.marks;
    c.hears(kNether, {said("Ann"), said("Ben")});  // (it has it: one more of its players carries it)
    EXPECT_FALSE(c.map.watcher(kNether)->dirty_data || c.map.marks_due(*c.map.watcher(kNether)));
    c.map.update_color(3, 4, 9);
    EXPECT_EQ(c.map.watcher(kNether)->max_x, 3);
    c.hears(kNether, {said("Ann"), said("Ben")}, true);
    const MapData::Holder& now = *c.map.watcher(kNether);
    EXPECT_TRUE(now.dirty_data && c.map.marks_due(now));
    EXPECT_TRUE(now.min_x == 0 && now.min_y == 0 && now.max_x == 127 && now.max_y == 127);
}

// The other end: when a copy's game has something to say, and what.
TEST(Maps, WhoCarriesACopyIsSaidWhenItChanges) {
    MapData copy;
    copy.foreign = true;
    EXPECT_FALSE(copy.has_word(false));
    copy.holder(uuid("Ann"), "Ann", 1);
    EXPECT_TRUE(copy.has_word(false));
    EXPECT_EQ(copy.take_word(), Word{said("Ann")});
    EXPECT_FALSE(copy.has_word(false));
    // Nothing has come of it yet: it is said again when it is asked for again. (Once something has, it is not.)
    EXPECT_TRUE(copy.has_word(true));
    EXPECT_EQ(copy.take_word(), Word{said("Ann")});
    copy.known = true;
    EXPECT_FALSE(copy.has_word(true));
    copy.holder(uuid("Ben"), "Ben", 1);
    EXPECT_TRUE(copy.has_word(false));
    EXPECT_EQ(copy.take_word(), (Word{said("Ann"), said("Ben")}));
    // Ben puts a pumpkin on.
    copy.find_holder(uuid("Ben"))->hides = true;
    EXPECT_TRUE(copy.has_word(false));
    EXPECT_EQ(copy.take_word(), (Word{said("Ann"), said("Ben", Said::kHides)}));
    // Ann leaves for a third dimension: that is said once, and who is still here with it.
    EXPECT_TRUE(copy.leaves(uuid("Ann"), true, false, 1));
    EXPECT_TRUE(copy.has_word(false));
    EXPECT_EQ(copy.take_word(), (Word{said("Ben", Said::kHides), said("Ann", Said::kGoneOn)}));
    EXPECT_FALSE(copy.has_word(false));
    // He leaves the server: nobody has it - the map's game is told that, too.
    EXPECT_TRUE(copy.leaves(uuid("Ben"), false, false, 1));
    EXPECT_TRUE(copy.has_word(false));
    EXPECT_TRUE(copy.take_word().empty());
}

// Whom a look at the holders finds hidden: two are remembered, which is as many as it takes to know of anybody whether
// there is another.
TEST(Maps, ALookKnowsWhetherSomebodyElseIsHidden) {
    MapData::Look look;
    EXPECT_FALSE(look.hides_another(1));
    look.hide(1), look.hide(1);
    EXPECT_FALSE(look.hides_another(1));
    EXPECT_TRUE(look.hides_another(2));
    for (const u64 k : {2u, 3u, 1u, 4u}) look.hide(k);
    for (u64 k = 1; k <= 5; ++k) EXPECT_TRUE(look.hides_another(k)) << k;
}

// A map that nothing was drawn on has no colours to hold - and is told, copied and asked as one that shows nothing.
TEST(Maps, AMapHasNoColoursUntilSomethingIsDrawn) {
    MapData map;
    EXPECT_TRUE(map.colors.none());
    EXPECT_FALSE(map.update_color(5, 6, 0));
    EXPECT_TRUE(map.colors.none());
    EXPECT_EQ(map.colors[127 + 127 * 128], 0);
    std::vector<u8> row(128, 9);
    map.colors.copy(128, 128, row.data());
    EXPECT_EQ(row, std::vector<u8>(128, 0));
    MapData locked;
    locked.colors.set(1, 7);
    locked.colors = map.colors;  // (MapItemSavedData.locked of a map that shows nothing)
    EXPECT_TRUE(locked.colors.none());
    EXPECT_TRUE(map.update_color(5, 6, 61));
    EXPECT_FALSE(map.colors.none());
    locked.colors = map.colors;
    EXPECT_TRUE(map.update_color(5, 6, 62));  // ...a picture of its own, not the same one
    EXPECT_EQ(locked.colors[5 + 6 * 128], 61);
    locked.colors.copy(4 + 6 * 128, 3, row.data());
    EXPECT_EQ(row[0], 0);
    EXPECT_EQ(row[1], 61);
    EXPECT_EQ(row[2], 0);
}

TEST(Maps, AMapsFileHoldsWhatItIs) {
    MapData map;
    map.center_x = -192, map.center_z = 64, map.scale = 1;
    map.unlimited = false;
    // Nothing on it: where it lies, and no more.
    std::vector<u8> file;
    server::write_map(map, server::kNetherDimension, file);
    EXPECT_EQ(file, (std::vector<u8>{4, 0xFF, 0xFF, 0xFF, 0x40, 0, 0, 0, 64, 1, 1, 1}));
    EXPECT_EQ(server::map_dimension(file), server::kNetherDimension);
    MapData back;
    ASSERT_TRUE(server::read_map(file, back));
    EXPECT_EQ(back.center_x, -192);
    EXPECT_EQ(back.center_z, 64);
    EXPECT_EQ(back.scale, 1);
    EXPECT_TRUE(back.tracking);
    EXPECT_FALSE(back.unlimited || back.locked || back.unsaved);
    EXPECT_TRUE(back.colors.none());
    // Something on it: all of its colours, row by row.
    map.locked = true;
    map.update_color(3, 2, 99);
    server::write_map(map, server::kEndDimension, file);
    ASSERT_EQ(file.size(), 12u + 128 * 128);
    EXPECT_EQ(file[10], 1 | 4 | 8);  // (it has colours)
    EXPECT_EQ(file[12 + 3 + 2 * 128], 99);
    EXPECT_EQ(std::count(file.begin() + 12, file.end(), 0), 128 * 128 - 1);
    MapData drawn;
    ASSERT_TRUE(server::read_map(file, drawn));
    EXPECT_TRUE(drawn.locked);
    EXPECT_EQ(drawn.colors[3 + 2 * 128], 99);

    // What earlier versions wrote. 3: the same, but for the flag that says there are colours; 2: always all the colours; 1: the
    // same without the dimension, which was the overworld.
    std::vector<u8> third = file;
    third[0] = 3, third[10] = 1 | 4;
    MapData old;
    ASSERT_TRUE(server::read_map(third, old));
    EXPECT_TRUE(old.locked);
    EXPECT_EQ(old.colors[3 + 2 * 128], 99);
    third.resize(12);
    MapData old_blank;
    ASSERT_TRUE(server::read_map(third, old_blank));
    EXPECT_TRUE(old_blank.colors.none());
    std::vector<u8> second{2, 0, 0, 0, 128, 0, 0, 1, 0, 0, 3, 1}, first{1, 0, 0, 0, 128, 0, 0, 1, 0, 0, 3};
    second.resize(12 + 128 * 128), first.resize(11 + 128 * 128);
    MapData blank;
    ASSERT_TRUE(server::read_map(second, blank));
    EXPECT_EQ(server::map_dimension(second), server::kNetherDimension);
    EXPECT_EQ(blank.center_x, 128);
    EXPECT_EQ(blank.center_z, 256);
    EXPECT_TRUE(blank.colors.none());  // (nothing but noughts: nothing was drawn on it)
    first[11] = 5, second[12] = 5;
    MapData a, b;
    ASSERT_TRUE(server::read_map(first, a) && server::read_map(second, b));
    EXPECT_EQ(server::map_dimension(first), server::kOverworldDimension);
    EXPECT_EQ(a.colors[0], 5);
    EXPECT_EQ(b.colors[0], 5);

    // What is none: cut short, too long, of a version or a dimension there is not, of no scale, of a place where nobody was -
    // and without colours before version 3.
    const auto refused = [](std::vector<u8> bytes, auto&& spoil) {
        spoil(bytes);
        MapData none;
        return !server::read_map(bytes, none);
    };
    EXPECT_TRUE(refused(file, [](auto& f) { f.pop_back(); }));
    EXPECT_TRUE(refused(file, [](auto& f) { f.push_back(0); }));
    EXPECT_TRUE(refused(file, [](auto& f) { f[0] = 5; }));
    EXPECT_TRUE(refused(file, [](auto& f) { f[10] = 1; }));  // (...which it says it has not)
    EXPECT_TRUE(refused(file, [](auto& f) { f[0] = 0; }));
    EXPECT_TRUE(refused(file, [](auto& f) { f[9] = 5; }));
    EXPECT_TRUE(refused(file, [](auto& f) { f[11] = server::kDimensionCount; }));
    EXPECT_TRUE(refused(file, [](auto& f) { f[1] = 0x7F; }));  // (its middle is two thousand million blocks out)
    EXPECT_TRUE(refused(file, [](auto& f) { f[5] = 0x80; }));
    EXPECT_TRUE(refused(second, [](auto& f) { f.resize(12); }));
    EXPECT_TRUE(refused(first, [](auto& f) { f.resize(12); }));
    EXPECT_TRUE(refused(file, [](auto& f) { f.resize(11); }));
    EXPECT_TRUE(refused({}, [](auto&) {}));
    EXPECT_EQ(server::map_dimension({}), server::kDimensionCount);
}

// The frames a map hangs in are in its file (MapItemSavedData's "frames"), behind its colours or where there are none, and each
// is on the map again: at the corner of its block, turned as it faces.
TEST(Maps, AMapsFileHoldsItsFrames) {
    const u32 kFrame = server::map_decoration_type("minecraft:frame");
    MapData map;
    map.unsaved = false;
    map.put_frame({10, -60, 20, 180}, server::map_turn(180.0));
    ASSERT_EQ(map.decorations.size(), 1u);
    EXPECT_EQ(map.decorations[0].shown, (MapData::Mark{static_cast<u8>(kFrame), 20, 40, 8}));
    EXPECT_TRUE(map.unsaved);
    // The same again is nothing new; turned another way it is.
    const u64 marks = map.marks;
    map.unsaved = false;
    map.put_frame({10, -60, 20, 180}, server::map_turn(180.0));
    EXPECT_EQ(map.marks, marks);
    EXPECT_FALSE(map.unsaved);
    map.put_frame({10, -60, 20, 90}, server::map_turn(90.0));
    EXPECT_EQ(map.decorations[0].shown.rot, 4);
    EXPECT_TRUE(map.unsaved);
    map.put_frame({-3, 70, 5, 0}, 0);

    std::vector<u8> file;
    server::write_map(map, server::kOverworldDimension, file);
    ASSERT_EQ(file.size(), 12u + 4 + 2 * 16);
    EXPECT_EQ(file[10], 1 | 2 | 16);
    EXPECT_EQ(std::vector<u8>(file.begin() + 12, file.begin() + 32),
              (std::vector<u8>{0, 0, 0, 2, 0, 0, 0, 10, 0xFF, 0xFF, 0xFF, 0xC4, 0, 0, 0, 20, 0, 0, 0, 90}));
    MapData back;
    ASSERT_TRUE(server::read_map(file, back));
    EXPECT_EQ(back.frames, map.frames);
    ASSERT_EQ(back.decorations.size(), 2u);
    // (clampMapCoordinate: "(byte)(int)((double)(deltaFromCenter * 2) + 0.5d)" - minus five and a half is minus five)
    EXPECT_EQ(back.decorations[1].shown, (MapData::Mark{static_cast<u8>(kFrame), -5, 10, 0}));
    EXPECT_FALSE(back.unsaved);
    // ...and behind colours
    map.update_color(0, 0, 7);
    server::write_map(map, server::kOverworldDimension, file);
    ASSERT_EQ(file.size(), 12u + 128 * 128 + 4 + 2 * 16);
    MapData drawn;
    ASSERT_TRUE(server::read_map(file, drawn));
    EXPECT_EQ(drawn.frames, map.frames);
    EXPECT_EQ(drawn.colors[0], 7);

    for (const usize cut : {1u, 16u, 32u, 36u}) {
        const std::vector<u8> less(file.begin(), file.end() - static_cast<std::ptrdiff_t>(cut));
        MapData none;
        EXPECT_FALSE(server::read_map(less, none)) << cut;
    }
    file.push_back(0);
    MapData none;
    EXPECT_FALSE(server::read_map(file, none));

    // removedFromFrame: that one is off the map.
    map.take_frame(10, -60, 20);
    ASSERT_EQ(map.frames.size(), 1u);
    ASSERT_EQ(map.decorations.size(), 1u);
    EXPECT_EQ(map.decorations[0].key, MapData::frame_key(-3, 70, 5));
}

// isTrackedCountOverLimit(256): of the marks that are counted - who carries it and the frames it hangs in, not a treasure's
// cross - more than so many. And no more frames than one more leave a mark.
TEST(Maps, AMapIsFullOfMarks) {
    MapData map;
    map.add_decoration(server::map_decoration_type("minecraft:red_x"), 1, 0, 0, 0);
    for (i32 i = 0; i < 256; ++i) map.put_frame({i % 64, i, i / 64, 0}, 0);
    EXPECT_FALSE(map.full_of_marks());
    map.put_frame({0, 1000, 0, 0}, 0);
    EXPECT_TRUE(map.full_of_marks());
    map.put_frame({0, 1001, 0, 0}, 0);
    EXPECT_EQ(map.frames.size(), 257u);
    EXPECT_EQ(map.decorations.size(), 258u);
}

// A frame's mark is found again by its key without its name being made anew, and turned: on a map of the nether they all spin.
// One that hangs beyond the edge of a map that ends there has none, nor has one that is one too many.
TEST(Maps, AFramesMarkIsTurnedByItsKey) {
    MapData map;
    map.unlimited = false;
    const u64 key = map.put_frame({10, -60, 20, 0}, 0);
    EXPECT_EQ(key, MapData::frame_key(10, -60, 20));
    EXPECT_EQ(map.put_frame({1000, -60, 20, 0}, 0), 0u);
    ASSERT_EQ(map.decorations.size(), 1u);
    const u64 marks = map.marks;
    u32 at = 7;  // (wherever it was looked for last)
    map.unsaved = false;
    map.turn_frame(key, 10, 20, 5, &at);
    EXPECT_EQ(at, 0u);
    EXPECT_EQ(map.decorations[0].shown.rot, 5);
    EXPECT_EQ(map.marks, marks + 1);
    map.turn_frame(key, 10, 20, 5, &at);
    EXPECT_EQ(map.marks, marks + 1);  // (as it is: nobody is told)
    EXPECT_FALSE(map.unsaved);        // (nor is that in its file: which way a frame faces is)
    for (i32 i = 0; map.frames.size() <= MapData::kMostTracked; ++i) EXPECT_NE(map.put_frame({i % 60, i, i / 60, 0}, 0), 0u);
    EXPECT_EQ(map.put_frame({0, 1001, 0, 0}, 0), 0u);
}

// ---- who is told all of which map next (server/items/framed_line.hpp)

using server::FramedLine;

// A wall of two hundred maps but four, before one player: eight a loop, in the order it came to see them.
TEST(FramedLine, EightAreToldToOneInALoop) {
    FramedLine line;
    EXPECT_TRUE(line.empty());
    for (u32 map = 0; map < 196; ++map) line.ask(3, map);
    std::vector<u32> told, loops;
    while (!line.empty() && loops.size() < 100) {
        const usize before = told.size();
        line.serve([&](u32 seat, u32 map, usize& bytes) {
            EXPECT_EQ(seat, 3u);
            told.push_back(map);
            bytes = 100;
            return FramedLine::Answer::kTold;
        });
        loops.push_back(static_cast<u32>(told.size() - before));
    }
    std::vector<u32> want(24, 8);
    want.push_back(4);
    EXPECT_EQ(loops, want);
    ASSERT_EQ(told.size(), 196u);
    for (u32 map = 0; map < 196; ++map) EXPECT_EQ(told[map], map);
}

// A crowd before a wall of maps that do not compress: no loop has more to tell than there is room for in one, and at no time has
// anybody been told two maps more than anybody else.
TEST(FramedLine, ACrowdIsToldInTurn) {
    constexpr u32 kSeats = 100, kMaps = 5;
    constexpr usize kWhole = 16u << 10;
    FramedLine line;
    for (u32 seat = 0; seat < kSeats; ++seat)
        for (u32 map = 0; map < kMaps; ++map) line.ask(seat, map);
    std::vector<u32> had(kSeats, 0);
    u32 loops = 0;
    while (!line.empty() && loops < 100) {
        usize gone = 0;
        line.serve([&](u32 seat, u32 map, usize& bytes) {
            EXPECT_EQ(map, had[seat]) << seat;
            ++had[seat];
            EXPECT_LE(had[seat], *std::min_element(had.begin(), had.end()) + 1) << seat;
            gone += bytes = kWhole;
            return FramedLine::Answer::kTold;
        });
        EXPECT_LE(gone, FramedLine::kBytes);
        ++loops;
    }
    EXPECT_EQ(had, std::vector<u32>(kSeats, kMaps));
    EXPECT_EQ(loops, (kSeats * kMaps * kWhole + FramedLine::kBytes - 1) / FramedLine::kBytes);
}

// A map that nothing is known of yet - another dimension's - holds up neither the others of who asks for it nor anybody else, and
// is asked about in every loop until something is. What is not to be told any more is passed over, and costs nobody a turn.
TEST(FramedLine, WhatIsNotKnownYetHoldsNobodyUp) {
    using enum FramedLine::Answer;
    FramedLine line;
    for (const u32 map : {7u, 5u, 8u}) line.ask(1, map);
    line.ask(2, 9);
    bool known = false;
    std::vector<std::pair<u32, u32>> told;
    const auto tell = [&](u32 seat, u32 map, usize& bytes) {
        if (map == 5) return kGone;
        if (map == 7 && !known) return kWaits;
        told.emplace_back(seat, map);
        bytes = 10;
        return kTold;
    };
    line.serve(tell);
    EXPECT_EQ(told, (std::vector<std::pair<u32, u32>>{{1, 8}, {2, 9}}));
    line.serve(tell);
    EXPECT_EQ(told.size(), 2u);
    EXPECT_FALSE(line.empty());
    known = true;
    line.serve(tell);
    EXPECT_EQ(told.back(), (std::pair<u32, u32>{1, 7}));
    EXPECT_TRUE(line.empty());
}

// Who left asked for what whoever sits there next did not.
TEST(FramedLine, WhoLeftStandsInLineNoMore) {
    FramedLine line;
    line.ask(1, 10), line.ask(1, 11), line.ask(2, 12);
    line.forget(1);
    line.forget(1), line.forget(99);
    line.ask(1, 13);
    std::vector<std::pair<u32, u32>> told;
    const auto tell = [&](u32 seat, u32 map, usize&) {
        told.emplace_back(seat, map);
        return FramedLine::Answer::kTold;
    };
    line.serve(tell);
    EXPECT_EQ(told, (std::vector<std::pair<u32, u32>>{{2, 12}, {1, 13}}));
    line.ask(2, 14);
    line.forget(2);
    EXPECT_TRUE(line.empty());
}

// Every map in a frame has one turn in ten loops, however many there are; and where there is room for one alone in each loop,
// another has it each time round.
TEST(FramedLine, EveryMapHasItsTurn) {
    for (const usize maps : {0u, 1u, 9u, 10u, 11u, 25u, 100u}) {
        std::vector<u32> had(maps, 0);
        for (u64 tick = 1230; tick < 1240; ++tick)
            for (usize k = 0; k < server::framed_turns(tick, maps); ++k) {
                const usize which = server::framed_turn(tick, maps, k);
                ASSERT_LT(which, maps);
                ++had[which];
            }
        EXPECT_EQ(had, std::vector<u32>(maps, 1)) << maps;
    }
    std::vector<u32> first(100, 0);
    for (u64 tick = 0; tick < 100; ++tick) ++first[server::framed_turn(tick, 100, 0)];
    EXPECT_EQ(first, std::vector<u32>(100, 1));
}

// All who see a map in a frame are one holder of it: what changes is gathered for them as for a player, and no game is told of
// it - but the game of another dimension, where a copy hangs, is told what changes on the map (Said::kFramed), of nobody.
TEST(Maps, AMapInAFrameIsHeldByNobody) {
    using Holder = MapData::Holder;
    MapData copy;
    copy.foreign = true;
    Holder& all = copy.carried_by.emplace_back();
    all.game = Holder::kFrames;
    EXPECT_FALSE(all.watches());
    EXPECT_TRUE(copy.has_word(false));
    const std::vector<MapData::Said> word = copy.take_word();
    ASSERT_EQ(word.size(), 1u);
    EXPECT_EQ(word[0], (MapData::Said{0, 0, MapData::Said::kFramed}));

    MapData map;
    map.carried_by.emplace_back().game = Holder::kFrames;
    EXPECT_FALSE(map.tended());  // (no other game's to look after)
    map.hear_word(1, word, false, 10);
    EXPECT_TRUE(map.watcher(1));
    EXPECT_TRUE(map.absent.empty());
    EXPECT_TRUE(map.decorations.empty());
    EXPECT_TRUE(map.tended());
    map.hear_word(1, {}, false, 11);
    EXPECT_FALSE(map.watcher(1));
    Holder& frames = *map.watcher(Holder::kFrames);
    frames.dirty_data = false;
    map.update_color(3, 4, 9);
    EXPECT_TRUE(frames.dirty_data);
    EXPECT_EQ(frames.min_x, 3);
    EXPECT_EQ(frames.max_y, 4);
}

// What a client that is not modified can bring is made, whatever it does with the key: held down (a use every fourth
// tick: Minecraft.rightClickDelay), or a second of it that comes in one loop of the server.
TEST(Maps, MapsAreMadeAsFastAsAClientAsksAndNoFaster) {
    constexpr u32 step = server::MapThrottle::kPlayer;
    server::MapThrottle held;
    u32 made = 0;
    for (u64 tick = 1000; tick < 1000 + 20 * 90; tick += 4) made += held.take(tick, step);
    EXPECT_EQ(made, 20u * 90 / 4);  // a minute and a half: all of them
    server::MapThrottle late;
    made = 0;
    for (u32 i = 0; i < 100; ++i) made += late.take(5, step);  // (twenty seconds of the key, in one loop)
    EXPECT_EQ(made, 100u);
    // A packet for each: 370, and then one a second.
    server::MapThrottle flood;
    made = 0;
    for (u32 i = 0; i < 5000; ++i) made += flood.take(1, step);
    EXPECT_EQ(made, 370u);
    for (u64 tick = 2; tick <= 1 + 20 * 60; ++tick)
        for (u32 i = 0; i < 50; ++i) made += flood.take(tick, step);
    EXPECT_EQ(made, 370u + 60);
    // ...and who has rested for as long as that took is where he began.
    made = 0;
    for (u32 i = 0; i < 5000; ++i) made += flood.take(1'000'000, step);
    EXPECT_EQ(made, 370u);
    EXPECT_TRUE(flood.spent(1'000'000));  // (asked beforehand, and nothing taken)
    EXPECT_FALSE(flood.spent(1'000'001));
}

// How fast a player begins to carry them. All that an inventory holds comes at once with a player - and again with each
// dimension it goes to; what is moved by hand is a few a second. A client that changes what every slot names with every
// tick begins to carry one of them a tick.
TEST(Maps, AnInventoryOfMapsIsCarriedAtOnce) {
    using Throttle = server::MapThrottle;
    Throttle carried;
    const auto begun = [&](u64 tick, u32 asked) {
        u32 n = 0;
        for (u32 i = 0; i < asked; ++i) n += carried.take(tick, Throttle::kCarry, Throttle::kCarryLimit);
        return n;
    };
    for (const u64 tick : {1000u, 1020u, 1040u}) EXPECT_EQ(begun(tick, 37), 37u);  // (three dimensions in three seconds)
    EXPECT_EQ(begun(2000, 41), 41u);
    u32 more = 0;
    for (u64 tick = 2001; tick <= 2200; ++tick) more += begun(tick, 41);
    EXPECT_EQ(more, 128u - 41 + 200);
    EXPECT_EQ(begun(2400, 41), 41u);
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

namespace {

MapData::Banner banner(i32 x, i32 y, i32 z, u8 color = 0, std::string_view name = {}) {
    MapData::Banner b;
    b.x = x, b.y = y, b.z = z, b.color = color;
    if (!name.empty()) {
        b.name = {8, 0, static_cast<u8>(name.size())};  // (a string tag without a name)
        b.name.insert(b.name.end(), name.begin(), name.end());
        b.named = MapData::key_of(name);
    }
    return b;
}
std::string name_of(const MapData& map, usize i) {
    u32 near = static_cast<u32>(i);
    const std::span<const u8> name = map.name_of(map.decorations[i], near);
    return name.empty() ? std::string() : std::string(name.begin() + 3, name.end());
}

}  // namespace

// MapItemSavedData.toggleBanner: on with the first use, off with the second; another colour or another name at the same place is
// another banner, which takes the place of the first.
TEST(Maps, ABannerIsAMarkOnTheMap) {
    const u32 white = server::map_decoration_type("minecraft:banner_white"),
              red = server::map_decoration_type("minecraft:banner_red");
    MapData map;  // (its middle at 0, 0: a block a point)
    map.unsaved = false;
    ASSERT_TRUE(map.toggle_banner(banner(10, 64, -5, 0, "Home"), 8));
    EXPECT_TRUE(map.unsaved);
    ASSERT_EQ(map.decorations.size(), 1u);
    // "xPos = pos.getX() + 0.5": (10.5, -4.5), in half points, rounded as clampMapCoordinate does
    EXPECT_EQ(map.decorations[0].shown, (MapData::Mark{static_cast<u8>(white), 21, -8, 8}));
    EXPECT_EQ(map.decorations[0].key, MapData::key_of("banner-10,64,-5"));
    EXPECT_EQ(name_of(map, 0), "Home");
    // The same place, with another name, then another colour: one mark, and each time there is something to tell.
    u64 marks = map.marks;
    ASSERT_TRUE(map.toggle_banner(banner(10, 64, -5, 0, "Away"), 8));
    EXPECT_NE(map.marks, marks);
    EXPECT_EQ(name_of(map, 0), "Away");
    ASSERT_TRUE(map.toggle_banner(banner(10, 64, -5, 14), 8));
    ASSERT_EQ(map.decorations.size(), 1u);
    EXPECT_EQ(map.decorations[0].shown.type, red);
    EXPECT_EQ(name_of(map, 0), "");
    // Another place, then the first one off.
    ASSERT_TRUE(map.toggle_banner(banner(10, 65, -5, 14), 8));
    EXPECT_EQ(map.decorations.size(), 2u);
    marks = map.marks;
    ASSERT_TRUE(map.toggle_banner(banner(10, 64, -5, 14), 8));
    EXPECT_NE(map.marks, marks);
    ASSERT_EQ(map.decorations.size(), 1u);
    EXPECT_EQ(map.decorations[0].key, MapData::banner_key(10, 65, -5));
    map.remove_banner(0);
    EXPECT_TRUE(map.banners.empty() && map.decorations.empty());
}

// "xd >= -63.0 && yd >= -63.0 && xd <= 63.0 && yd <= 63.0", of the middle of the block, whatever the map tracks without limit.
TEST(Maps, ABannerHasToBeOnTheMap) {
    MapData map;
    EXPECT_TRUE(map.toggle_banner(banner(62, 0, -63), 8));
    EXPECT_FALSE(map.toggle_banner(banner(63, 0, 0), 8));
    EXPECT_FALSE(map.toggle_banner(banner(0, 0, -64), 8));
    EXPECT_FALSE(map.toggle_banner(banner(INT32_MAX, 0, INT32_MIN), 8));
    EXPECT_FALSE(map.toggle_banner(banner(0, 0, 0, 16), 8));  // (no colour there is)
    map.scale = 4, map.center_x = 960, map.center_z = -1088;
    EXPECT_TRUE(map.toggle_banner(banner(960 + 1007, 0, -1088 - 1008), 8));
    EXPECT_FALSE(map.toggle_banner(banner(960 + 1008, 0, -1088), 8));
    EXPECT_EQ(map.banners.size(), 2u);
}

// isTrackedCountOverLimit(256): more than so many marks of the kinds that count, and no other is put on - one that is there still
// goes.
TEST(Maps, SoManyBannersAreOnAMap) {
    MapData map;
    map.bring_decoration(server::map_decoration_type("minecraft:red_x"), 1, 0, 0, 8);  // (does not count)
    map.add_decoration(server::map_decoration_type("minecraft:player"), 2, 0, 0, 0);   // (does)
    for (i32 i = 0; i < 256; ++i) ASSERT_TRUE(map.toggle_banner(banner(i % 50, i, 0, static_cast<u8>(i % 16), "a name"), 8)) << i;
    EXPECT_FALSE(map.toggle_banner(banner(0, 300, 0), 8));
    EXPECT_FALSE(map.toggle_banner(banner(0, 0, 0, 5), 8)) << "of another colour it is another";
    ASSERT_TRUE(map.toggle_banner(banner(0, 0, 0, 0, "a name"), 8));
    EXPECT_TRUE(map.toggle_banner(banner(0, 300, 0), 8));
    EXPECT_FALSE(map.toggle_banner(banner(0, 301, 0), 8));
    map.remove_decoration(2);
    EXPECT_TRUE(map.toggle_banner(banner(0, 301, 0), 8));
    u32 counted = 0;
    for (u32 i = 0; i < 256; ++i) counted += server::map_mark_counts(i);
    EXPECT_EQ(counted, 6u + 16u);
    EXPECT_FALSE(server::map_mark_counts(server::map_decoration_type("minecraft:target_x")));
}

// The names of a map's banners are so many bytes at the most: a banner beyond that is on it without one, and is known by it
// still.
TEST(Maps, TheNamesOnAMapHaveABound) {
    MapData map;
    MapData::Banner loud = banner(1, 0, 0, 3, "x"), louder = banner(2, 0, 0, 3, "y");
    loud.name.resize(MapData::kMostNames - 10), louder.name.resize(11);
    ASSERT_TRUE(map.toggle_banner(loud, 8) && map.toggle_banner(louder, 8));
    EXPECT_EQ(map.banners[0].name.size(), MapData::kMostNames - 10);
    EXPECT_TRUE(map.banners[1].name.empty());
    ASSERT_TRUE(map.toggle_banner(louder, 8));
    EXPECT_EQ(map.banners.size(), 1u) << "the same one again: off";
    louder.name.resize(10);
    ASSERT_TRUE(map.toggle_banner(louder, 8));
    EXPECT_EQ(map.banners[1].name.size(), 10u);
}

// What a stack brought by the name of a banner's place is there again when the banner is off; and a thousand marks that look like
// banners have no names.
TEST(Maps, AStacksMarkBesideABanners) {
    const u32 white = server::map_decoration_type("minecraft:banner_white");
    MapData map;
    ASSERT_TRUE(map.bring_decoration(white, MapData::key_of("banner-1,2,3"), 40, 40, 8));
    ASSERT_TRUE(map.bring_decoration(white, 77, 41, 41, 8));
    ASSERT_TRUE(map.toggle_banner(banner(1, 2, 3, 0, "Mine"), 8));
    ASSERT_EQ(map.decorations.size(), 2u);
    EXPECT_EQ(name_of(map, 0), "Mine");
    EXPECT_EQ(name_of(map, 1), "");
    ASSERT_TRUE(map.toggle_banner(banner(1, 2, 3, 0, "Mine"), 8));
    ASSERT_EQ(map.decorations.size(), 2u);
    EXPECT_EQ(map.decorations[1].shown.x, 80);
    EXPECT_EQ(name_of(map, 1), "");
}

// Note::kMapPart: what a game that watches a map is told of its marks - all of them whenever one has moved, the names of its
// banners once and when those have changed.
TEST(Maps, WhoWatchesAMapIsToldItsNamesOnce) {
    const u32 player = server::map_decoration_type("minecraft:player");
    MapData map, copy;
    MapData::Holder game;
    const auto told = [&](u64 hidden = 0) {
        server::MapPart part;
        std::vector<u8> tail;
        server::put_marks(map, game, hidden, part, tail);
        EXPECT_FALSE(map.marks_due(game));
        server::take_marks(copy, part, tail);
        return tail.size();
    };
    const auto same = [&] {
        ASSERT_EQ(copy.decorations.size(), map.decorations.size());
        for (usize i = 0; i < map.decorations.size(); ++i) {
            EXPECT_EQ(copy.decorations[i].shown, map.decorations[i].shown) << i;
            EXPECT_EQ(name_of(copy, i), name_of(map, i)) << i;
        }
    };
    map.add_decoration(player, 5, 0, 0, 0);
    ASSERT_TRUE(map.toggle_banner(banner(1, 2, 3, 4, std::string(200, 'n')), 8) && map.toggle_banner(banner(4, 5, 6, 7), 8) &&
                map.toggle_banner(banner(7, 8, 9, 7, "third"), 8));
    EXPECT_GT(told(), 200u);
    same();
    EXPECT_EQ(name_of(copy, 1), std::string(200, 'n'));
    // Somebody goes a step: four marks, eight bytes each.
    map.add_decoration(player, 5, 3, 0, 0);
    ASSERT_TRUE(map.marks_due(game));
    EXPECT_EQ(told(), 4u * 8);
    same();
    // The first banner goes: the names are others', and told anew. So they are to a game that has let go of its copy.
    ASSERT_TRUE(map.toggle_banner(banner(1, 2, 3, 4, std::string(200, 'n')), 8));
    EXPECT_EQ(told(), 3u * 8 + (1 + 4) + (1 + 4 + 3 + 5));
    same();
    game.all_of_it();
    copy = MapData();
    EXPECT_EQ(told(), 3u * 8 + (1 + 4) + (1 + 4 + 3 + 5));
    same();
    map.remove_banner(1);
    EXPECT_EQ(told(), 2u * 8 + (1 + 4));
    same();
    // Whose mark is not for that game: it is left out, and the banners are whose they were.
    ASSERT_TRUE(map.toggle_banner(banner(7, 8, 9, 7, "third"), 8));
    told(5);
    ASSERT_EQ(copy.decorations.size(), 2u);
    EXPECT_EQ(name_of(copy, 1), "third");
    // A piece that is cut short is taken as far as it goes.
    server::MapPart part;
    std::vector<u8> tail;
    game.all_of_it();
    server::put_marks(map, game, 0, part, tail);
    for (usize n = 0; n <= tail.size(); ++n) server::take_marks(copy, part, std::span<const u8>(tail).first(n));
    same();
}

TEST(Maps, AMapsFileHoldsItsBanners) {
    const u32 white = server::map_decoration_type("minecraft:banner_white");
    MapData map;
    ASSERT_TRUE(map.toggle_banner(banner(-3, 70, 4, 2, "Hi"), 8));
    ASSERT_TRUE(map.toggle_banner(banner(5, -60, 6, 15), 8));
    const u64 named = map.banners[0].named;
    std::vector<u8> file;
    server::write_map(map, server::kOverworldDimension, file);
    std::vector<u8> want{4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0, 2, 0xFF, 0xFF, 0xFF, 0xFD, 0, 0, 0, 70, 0, 0, 0, 4, 2};
    for (i32 i = 7; i >= 0; --i) want.push_back(static_cast<u8>(named >> (8 * i)));
    want.insert(want.end(), {0, 0, 0, 5, 8, 0, 2, 'H', 'i'});
    want.insert(want.end(), {0, 0, 0, 5, 0xFF, 0xFF, 0xFF, 0xC4, 0, 0, 0, 6, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    EXPECT_EQ(file, want);
    MapData back;
    ASSERT_TRUE(server::read_map(file, back));
    EXPECT_FALSE(back.unsaved);
    ASSERT_EQ(back.banners.size(), 2u);
    EXPECT_TRUE(back.banners[0].same_as(map.banners[0]) && back.banners[1].same_as(map.banners[1]));
    EXPECT_EQ(name_of(back, 0), "Hi");
    // (MapItemSavedData's constructor: at the corner of the block, where it was put on in its middle - half a block, a half
    // point)
    ASSERT_EQ(back.decorations.size(), 2u);
    EXPECT_EQ(back.decorations[0].shown, (MapData::Mark{static_cast<u8>(white + 2), -5, 8, 8}));
    EXPECT_EQ(map.decorations[0].shown, (MapData::Mark{static_cast<u8>(white + 2), -4, 9, 8}));
    // ...and behind its colours.
    map.update_color(3, 2, 99);
    server::write_map(map, server::kOverworldDimension, file);
    EXPECT_EQ(file.size(), want.size() + 128 * 128);
    MapData drawn;
    ASSERT_TRUE(server::read_map(file, drawn));
    EXPECT_EQ(drawn.colors[3 + 2 * 128], 99);
    EXPECT_EQ(drawn.banners.size(), 2u);
    const auto refused = [&](auto&& spoil) {
        std::vector<u8> bytes = want;
        spoil(bytes);
        MapData none;
        return !server::read_map(bytes, none);
    };
    EXPECT_FALSE(refused([](auto&) {}));
    for (usize n = 13; n < want.size(); ++n) EXPECT_TRUE(refused([&](auto& f) { f.resize(n); })) << n;
    EXPECT_TRUE(refused([](auto& f) { f.push_back(0); }));
    EXPECT_TRUE(refused([](auto& f) { f[15] = 3; }));
    EXPECT_TRUE(refused([](auto& f) { f[12] = 0x80; }));
    EXPECT_TRUE(refused([](auto& f) { f[16] = 0x40; }));  // (a banner that is nowhere on the map)
    EXPECT_TRUE(refused([](auto& f) { f[28] = 16; }));    // (a colour there is not)
    EXPECT_TRUE(refused([](auto& f) { f[37] = 0x7F; }));  // (a name of two thousand million bytes)
    EXPECT_TRUE(refused([](auto& f) { f[43] = 9; }));     // (a name that is no whole tag)
}

// A map that hangs in a frame and was used on a banner: its file has the frames between the colours and the banners, and it has
// the banners' marks first again (MapItemSavedData's constructor: "banners", then "frames"). Frames and banners count together
// against what a map takes.
TEST(Maps, AMapsFileHoldsFramesAndBanners) {
    const u8 blue = static_cast<u8>(server::map_decoration_type("minecraft:banner_blue")),
             frame = static_cast<u8>(server::map_decoration_type("minecraft:frame"));
    MapData map;
    map.put_frame({10, -60, 20, 180}, server::map_turn(180.0));
    ASSERT_TRUE(map.toggle_banner(banner(5, -60, 6, 11, "Hi"), 8));
    EXPECT_EQ(map.decorations[0].shown.type, frame);
    for (const bool drawn : {false, true}) {
        if (drawn) map.update_color(3, 2, 99);
        std::vector<u8> file;
        server::write_map(map, server::kOverworldDimension, file);
        const usize head = drawn ? 12 + 128 * 128 : 12;
        ASSERT_EQ(file.size(), head + (4 + 16) + (4 + 25 + 5));
        EXPECT_LE(file.size(), server::kLargestMapFile);
        EXPECT_EQ(file[10], 1 | 2 | 16 | (drawn ? 8 : 0));
        EXPECT_EQ(std::vector<u8>(file.begin() + static_cast<std::ptrdiff_t>(head),
                                  file.begin() + static_cast<std::ptrdiff_t>(head) + 40),
                  (std::vector<u8>{0,
                                   0,
                                   0,
                                   1,
                                   0,
                                   0,
                                   0,
                                   10,
                                   0xFF,
                                   0xFF,
                                   0xFF,
                                   0xC4,
                                   0,
                                   0,
                                   0,
                                   20,
                                   0,
                                   0,
                                   0,
                                   180,
                                   0,
                                   0,
                                   0,
                                   1,
                                   0,
                                   0,
                                   0,
                                   5,
                                   0xFF,
                                   0xFF,
                                   0xFF,
                                   0xC4,
                                   0,
                                   0,
                                   0,
                                   6,
                                   11,
                                   file[head + 37],
                                   file[head + 38],
                                   file[head + 39]}));  // (what its name is known by)
        MapData back;
        ASSERT_TRUE(server::read_map(file, back));
        EXPECT_FALSE(back.unsaved);
        EXPECT_EQ(back.frames, map.frames);
        ASSERT_EQ(back.banners.size(), 1u);
        EXPECT_TRUE(back.banners[0].same_as(map.banners[0]));
        ASSERT_EQ(back.decorations.size(), 2u);
        EXPECT_EQ(back.decorations[0].shown, (MapData::Mark{blue, 10, 12, 8}));
        EXPECT_EQ(name_of(back, 0), "Hi");
        EXPECT_EQ(back.decorations[1].shown, (MapData::Mark{frame, 20, 40, 8}));
        EXPECT_EQ(name_of(back, 1), "");
        for (usize cut = 1; cut <= file.size() - head; ++cut) {
            MapData none;  // (without the whole of its banners it is the file of a map that has none)
            EXPECT_EQ(server::read_map(std::span<const u8>(file).first(file.size() - cut), none), cut == 4 + 25 + 5) << cut;
        }
    }
    for (i32 i = 0; i < 255; ++i) map.put_frame({i % 60, i, i / 60, 0}, 0);
    EXPECT_TRUE(map.full_of_marks());
    EXPECT_FALSE(map.toggle_banner(banner(0, 300, 0), 8));
    map.take_frame(10, -60, 20);
    EXPECT_TRUE(map.toggle_banner(banner(0, 300, 0), 8));
}

// AbstractBannerBlock's colours: two blocks each, in the order of DyeColor - which Game::banner_at counts on.
TEST(Maps, ABannersColourIsItsBlocks) {
    static constexpr std::string_view kColors[] = {"white", "orange", "magenta",    "light_blue", "yellow", "lime",
                                                   "pink",  "gray",   "light_gray", "cyan",       "purple", "blue",
                                                   "brown", "green",  "red",        "black"};
    const u32 standing = world::find_block("minecraft:white_banner"), wall = world::find_block("minecraft:white_wall_banner");
    const u32 mark = server::map_decoration_type("minecraft:banner_white");
    ASSERT_LT(standing, wall);
    for (u32 c = 0; c < 16; ++c) {
        const std::string color(kColors[c]);
        EXPECT_EQ(world::find_block("minecraft:" + color + "_banner"), standing + c);
        EXPECT_EQ(world::find_block("minecraft:" + color + "_wall_banner"), wall + c);
        EXPECT_EQ(server::map_decoration_type("minecraft:banner_" + color), mark + c);
    }
}
