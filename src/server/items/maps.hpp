// SPDX-License-Identifier: GPL-3.0-or-later
// Maps: what a map shows, and who is told. From the 26.3 jar:
//   MapItemSavedData (createFresh, tickCarriedBy, addDecoration and what it asks,
//   HoldingPlayer.nextUpdatePacket, toggleBanner, checkBanners), MapBanner, MapItem.update and renderBiomePreviewMap, MapColor.
//
// A map is a square of 128 x 128 colours over a square of the world - a block a point at scale 0,
// two at 1, sixteen at 4 - and marks on it: whoever carries it, the banners it was used on, what the stack that names it
// brought along (the cross of a treasure map), and the frames it hangs in (server/items/map_frames.cpp). A map comes out of a
// loot table, of an empty map that is used, or of a cartography table, which makes one larger or locks it
// (server/items/maps.cpp).
//
// The pure half is here, so that it can be asked without a game; who carries what, the files and
// the packets are the game's (server/items/maps.cpp).
#pragma once

#include <algorithm>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "world/dimension.hpp"

namespace server {

// The 128 x 128 colours of a map (MapItemSavedData.colors). One that nothing was drawn on yet has none, and takes no room
// for them: it reads as nought everywhere.
class MapColors {
  public:
    static constexpr usize kCount = 128 * 128;

    MapColors() = default;
    MapColors(const MapColors& o) { *this = o; }
    MapColors& operator=(const MapColors& o) {
        if (this == &o) return *this;
        if (o.none())
            at_.reset();
        else
            std::copy_n(o.at_.get(), kCount, all());
        return *this;
    }
    bool none() const { return !at_; }
    u8 operator[](usize i) const { return at_ ? at_[i] : u8{0}; }
    void set(usize i, u8 color) { all()[i] = color; }
    // All of them, to be written: from here on it has some.
    u8* all() {
        if (UNLIKELY(!at_)) at_ = std::make_unique<u8[]>(kCount);
        return at_.get();
    }
    // `n` of them from `first` on.
    void copy(usize first, usize n, u8* out) const {
        if (at_)
            std::copy_n(at_.get() + first, n, out);
        else
            std::fill_n(out, n, u8{0});
    }

  private:
    std::unique_ptr<u8[]> at_;
};

struct MapData {
    static constexpr i32 kSide = 128;
    // So many marks a map takes of the stacks that name it, of all of them together (Decoration::brought). Vanilla has a
    // limit for what is put on a map by hand (kMostTracked: banners and frames) and none for a
    // stack's MAP_DECORATIONS, which stay on the map until the server stops and are told to everybody who carries it: a client
    // that writes its own stacks could bring any number. A treasure map brings one. The longest command a client can type (32500
    // characters, into a command block) names 930 - 35 characters is the shortest a mark can be written - and all of them are
    // shown. This many take as much memory as the map's colours.
    static constexpr u32 kMostBrought = 1024;

    // MapDecoration, as a client is told of it.
    struct Mark {
        static constexpr u8 kNoType = 0xFF;
        u8 type = kNoType;  // map_decoration_type; kNoType: no mark
        i8 x = 0, y = 0;    // from the middle, in half points
        i8 rot = 0;         // sixteenths of a turn, 0..15
        explicit operator bool() const { return type != kNoType; }
        bool operator==(const Mark&) const = default;
    };
    // ...and by the name the map keeps it under, a player's or the stack's own ("+"): of which there is what tells it
    // from the others (key_of) - no client is told a name, and one out of a stack may be 64 KB long.
    struct Decoration {
        u64 key;
        Mark shown;
        // What a stack brought under that name; none: it is a player's alone. Another than `shown` while a player of that
        // name is on the map: the stack's is there again when the player is off it (remove_decoration).
        Mark brought;
    };
    static_assert(sizeof(Decoration) == 16);
    // MapBanner: a banner the map was used on, which is a mark under the key of its place (banner_key) for as long as it is found
    // there as it was - its colour, and its name, the tag of a text as a client reads it (type and payload; empty: none).
    struct Banner {
        i32 x = 0, y = 0, z = 0;
        u8 color = 0;  // DyeColor
        // The name by what tells it from others (0: it has none): one that is too long to be told is known by that alone.
        u64 named = 0;
        std::vector<u8> name;
        u64 key = 0;  // of its mark
        // What its block entity kept when it was found to be this one last (Game::banner_stands): the same bytes are the same
        // name.
        u64 seen = 0;
        bool same_as(const Banner& o) const { return x == o.x && y == o.y && z == o.z && color == o.color && named == o.named; }
    };
    static constexpr u32 kColors = 16;
    // TRACKED_DECORATION_LIMIT: with more marks than this that count (map_mark_counts) no banner is put on a map, and it is hung
    // in no frame.
    static constexpr u32 kMostTracked = 256;
    // So many bytes the names of a map's banners may be, of all of them together: with every change of its marks all of them are
    // told to everybody who carries it. As many banners as a map takes, each with a name as long as an anvil gives - fifty
    // characters, of three bytes -, are 40 KB. A banner beyond that is on the map, and its name is not.
    static constexpr usize kMostNames = 48 << 10;
    static u64 key_of(std::string_view name) {
        u64 h = 0xCBF29CE484222325ull;  // FNV-1a
        for (const char c : name) h = (h ^ static_cast<u8>(c)) * 0x100000001B3ull;
        return h;
    }
    // MapItemSavedData.HoldingPlayer: what one who carries it has still to be told, and where its
    // drawing stands.
    struct Holder {
        Uuid who;
        u64 key = 0;   // key_of(the name by which it is on the map: Player.getPlainTextName)
        u64 life = 0;  // which ServerPlayer of that name (Player::listed_ns): who died, or left, and is back is another
        // Where its row among the players and its mark were found last: looked at first (Game::row_of, add_decoration).
        u32 row = 0, mark = 0;
        u64 ticked = 0;          // the loop it carried the map in last (Game::tick_maps)
        bool dirty_data = true;  // (who begins to carry it is told all of it)
        i32 min_x = 0, min_y = 0, max_x = kSide - 1, max_y = kSide - 1;
        u64 marks = 0;    // MapData::marks when it was told them last: another by now is dirtyDecorations
        u64 banners = 0;  // ...and MapData::banner_changes, of a game that watches
        i32 tick = 0;
        i32 step = 0;
        bool hides = false;  // of a copy's: it wears what hides one from maps, as of its last tick
        void all_of_it() {   // ...is what it has to be told
            dirty_data = true, marks = banners = 0;
            min_x = min_y = 0, max_x = max_y = kSide - 1;
        }
        // No player but another dimension's game, which has players that carry this map (hear_word): what changes on it is
        // that game's to be told as a holder is (the same marks). Those players are among `absent`.
        static constexpr u8 kPlayer = 0xFF;
        // ...or all who see it in a frame here: one for them all (Game::FramedMap).
        static constexpr u8 kFrames = 0xFE;
        u8 game = kPlayer;
        bool watches() const { return game < kFrames; }
    };
    // One of a game's players, as that says it to the game whose map it is (Note::kMapWatch).
    struct Said {
        enum What : u64 {
            kCarries,
            kHides,   // ...and wears what hides one from maps
            kGoneOn,  // it has taken the map on to a third dimension
            kFramed,  // nobody: the map hangs in a frame there
        };
        u64 key = 0, life = 0;  // (Holder)
        u64 what = kCarries;    // (as wide as the others: nothing of it is a gap)
        bool operator==(const Said&) const = default;
    };
    // A holder that is in no level of this game's. In vanilla there is one list of who holds a map, and whoever carries it -
    // wherever - looks at all of them (tickCarriedBy): who carries it no more is dropped then, with its mark, and not before.
    // While a map lies on the ground, or is on a cursor, nobody looks: who is the first to take it again is on it as it was.
    struct Absent {
        static constexpr u32 kOnItsWay = 1u << 31;  // (no dimension's: kMostDimensions)
        static constexpr u64 kWait = 100;           // (loops: a word takes two or three)
        u64 key = 0, life = 0;
        // Where it carries the map: a bit for each dimension whose game says so - two for a loop or so, of one who goes from
        // the one to the other, for what they say comes in no order - or kOnItsWay, to where nobody has said so yet: it is
        // waited for until that loop. 0: it carries it no more, and nobody that does has looked since.
        u32 there = 0;
        u32 hiding = 0;  // ...and by which of them it wears what hides one from maps
        u64 until = 0;
        bool hides() const { return (there & hiding) != 0; }
    };

    // MapFrame: a frame it hangs in, by the block that is in, and which way that faces (degrees). The map's file keeps it.
    struct Frame {
        i32 x = 0, y = 0, z = 0, turned = 0;
        bool operator==(const Frame&) const = default;
    };
    static u64 frame_key(i32 x, i32 y, i32 z);

    i32 center_x = 0, center_z = 0;
    u8 scale = 0;  // 0..4: a point is 1 << scale blocks
    bool tracking = true, unlimited = true, locked = false;
    bool unsaved = true;  // its colours are not what its file holds
    // A copy of a map that is another dimension's (docs/conventions/dimensions.md, "A map held where it is not
    // drawn"): nobody draws on it here and it is no file of this game's; what it shows is what the game that
    // owns it sends (MapPart) for as long as somebody here carries it. `known`: something came.
    bool foreign = false, known = false;
    // The dimension it shows, of a map that this game keeps for one the server leaves out (elaine.json: the overworld's game
    // does): it is as it was, whoever carries it - nobody draws on it, and nobody is on it, for nobody is there. kHere: this
    // game's own.
    static constexpr u8 kHere = 0xFF;
    u8 shows = kHere;
    bool listed = false;  // on the list of the maps that somebody carries (Game::carried_maps_)
    // The last look at everybody who carries it, if it found all of them there (Game::carry_map): in which loop - and who
    // of them wears what hides one from maps, two of them at most, by their keys (0: there is no more). Such a one is on
    // the map in its own turn and in nobody else's: `shown`, if it was its turn last.
    struct Look {
        u64 tick = ~0ull;
        u64 hidden[2] = {}, shown = 0;
        void hide(u64 key) {
            if (!hidden[0] || hidden[0] == key)
                hidden[0] = key;
            else
                hidden[1] = key;
        }
        bool hides_another(u64 key) const { return (hidden[0] && hidden[0] != key) || (hidden[1] && hidden[1] != key); }
    };
    Look look;
    // A copy: whose the map is (its dimension; `known`), and what that game was told last of who carries it here - and of
    // whom it has still to hear that they went on with it.
    u8 owner = 0;
    std::vector<Said> told, gone;
    std::vector<Absent> absent;           // who holds a map of this game's in other dimensions
    u64 left_out = 0;                     // whom the games that watch were not told of last: Look::shown
    u64 marks = 1;                        // how often its marks have changed: setDecorationsDirty
    std::vector<Decoration> decorations;  // a LinkedHashMap: in the order they first came
    std::vector<Frame> frames;            // frameMarkers
    u32 framed = ~0u;                     // where among the maps in frames it is (Game::framed_); ~0u: in none that is loaded
    std::vector<Holder> carried_by;
    std::vector<Banner> banners;  // bannerMarkers: in the order they came (of a copy: their colours and names)
    u64 banner_changes = 1;       // how often those have changed
    MapColors colors;

    Holder* find_holder(const Uuid& who, u32 near = 0);                 // (`near`: looked at first)
    Holder* watcher(u8 game);                                           // the Holder that is that game
    bool marks_due(const Holder& h) const { return h.marks != marks; }  // HoldingPlayer.dirtyDecorations
    bool holds(u64 key) const;                                          // a player here is a holder, and on the map by that key
    bool carried_since(u64 tick) const;                                 // a player here has carried it in that loop, or since
    bool carried_elsewhere() const;  // somebody does in another dimension, or on the way to one
    bool tended() const;             // there is something to do for it with every loop (Game::tend_watched)

    // ---- a map that is carried in another dimension: what its game says of that to the map's (Note::kMapWatch)
    // The copy's side: who carries it here, and who has just gone on with it. Is there anything to say? What was said last
    // is said again if nothing has come of it yet (`again`).
    bool has_word(bool again) const;
    std::vector<Said> take_word();  // ...and that is said now
    // The map's side, in loop `now`: game `from` is a holder of the map for as long as it says of anybody that it carries it,
    // and is told all of it if it has nothing (`whole`). Of those it had and says nothing of the map is on the ground.
    void hear_word(u8 from, std::span<const Said> said, bool whole, u64 now);
    // tickCarriedBy, of somebody who carries the map, at those who hold it in other dimensions: who does not carry it any
    // more is dropped, and its mark with it; and who wears what hides it is taken off the map for anybody but itself - for
    // good: nothing puts on it who is not in its dimension. `here`: somebody carries it in this one. (If nobody does
    // anywhere, nobody looks.)
    void look_at_absent(bool here);
    void stop_waiting(u64 now);  // ...for who is not heard of from where it went by now
    // A holder here goes: to another dimension with what it has (`on`; `hides`: it wears what hides it), or it is one no more,
    // for it left the server or is another ServerPlayer from now on. False: it was none.
    bool leaves(const Uuid& who, bool on, bool hides, u64 now);
    // getHoldingPlayer: the one there is, or a new one, which is on the map by `name`.
    Holder& holder(const Uuid& who, std::string_view name = {}, u64 life = 0);
    // updateColor / setColor: the point is that colour, and whoever carries the map is to be told.
    bool update_color(i32 x, i32 y, u8 color);
    // Where in `decorations` the mark of that key is (`near`: looked at first); their number: nowhere.
    u32 find_decoration(u64 key, u32 near = 0) const;
    bool has(u64 key) const { return find_decoration(key) < decorations.size(); }
    // calculateDecorationLocationAndType: the mark of that kind for what stands at (x, z) in the world, turned so
    // (map_turn, map_spin); none, where the map has no room for it.
    Mark place(u32 type, double x, double z, i8 rot) const;
    // addDecoration: that mark under that key, or no mark. `at`: where it was found last, and is now.
    void add_decoration(u32 type, u64 key, double x, double z, i8 rot, u32* at = nullptr);
    void remove_decoration(u64 key);
    // tickCarriedBy, of a frame it hangs in (there are no more than kMostTracked + 1); removedFromFrame.
    // put_frame: the key its mark is on the map by; 0: it is not, for there are too many or it hangs beyond the map's edge.
    u64 put_frame(const Frame& frame, i8 rot);
    // The mark by that key, of a frame in the block at (x, z), is turned so: on a map of the nether it spins. (`at`: as above.)
    void turn_frame(u64 key, i32 x, i32 z, i8 rot, u32* at);
    void take_frame(i32 x, i32 y, i32 z);
    bool full_of_marks() const;  // isTrackedCountOverLimit(256)
    // tickCarriedBy, of a mark of the stack's: put on where the map has none of that key. True: it is one more that
    // stacks brought (kMostBrought are taken: Game::bring_marks).
    bool bring_decoration(u32 type, u64 key, double x, double z, i8 rot);

    // ---- banners
    static u64 banner_key(i32 x, i32 y, i32 z);  // key_of(MapBanner.getId)
    // toggleBanner: is what stands there on the map at all - and then: the mark of that banner is taken off, if it is on it as it
    // is now, or put on, `rot` round. False: the map has no room for it.
    bool reaches(i32 x, i32 z) const;
    bool toggle_banner(Banner banner, i8 rot);
    void remove_banner(u32 at);  // checkBanners, of one that is not there any more
    // Which of the banners a mark is of, and its name (their number, and none: it is of none); `near`: which of them is looked at
    // first - they are in the order of their marks, but for a few.
    u32 banner_of(const Decoration& d, u32& near) const;
    std::span<const u8> name_of(const Decoration& d, u32& near) const;
};

// MapDecorationType.trackCount, of a type by its id: it counts against kMostTracked.
bool map_mark_counts(u32 type);

// MapItemSavedData.calculateRotation, in sixteenths of a turn: of what is turned `yrot` degrees - and, whichever way it
// is turned, on a map of the nether: there every mark spins with the game's time.
i8 map_turn(double yrot);
i8 map_spin(u64 game_time);

// MapColor.getPackedId: a colour and one of its four shades, as a map holds a point.
namespace map_color {
inline constexpr u32 kNone = 0, kWater = 12, kOrange = 15, kBrown = 26;  // MapColor.NONE, WATER, COLOR_ORANGE, COLOR_BROWN, by id
inline constexpr u32 kLow = 0, kNormal = 1, kHigh = 2, kLowest = 3;      // MapColor.Brightness, by id
constexpr u8 packed(u32 color, u32 brightness) { return static_cast<u8>(color << 2 | (brightness & 3)); }
}  // namespace map_color

// How fast maps are made: a TickThrottler (net.minecraft.util), such as vanilla has for the stacks a creative player drops
// out of nothing. It has none for maps, each of which is there for good - a number, a file, 16 KiB once something is drawn
// on it - and which a client could ask for with every packet. `count` is what was made of late, as of the tick `as_of`: a
// step for each, one less a tick.
struct MapThrottle {
    static constexpr u32 kLimit = 7400;
    // What one player makes - of empty maps, on tables, out of the loot tables of what it opens and breaks: 370 at once,
    // and one a second from there on. A client uses an empty map every fourth tick while the key is held down
    // (Minecraft.rightClickDelay): it would have to be held for a minute and a half, and make 460, before one is refused.
    static constexpr u32 kPlayer = 20;
    // What is no player's - what the crafters of a dimension make; the loot tables that its hoppers, comparators and
    // explosions ask for: 1850 at once, and five a second.
    static constexpr u32 kWorld = 4;
    // ...and how fast one player begins to carry maps: 128 at once, and one a tick from there on. With each it is told all
    // of the map - 16 KiB, deflated and enciphered, and if it is another dimension's mailed twice - for a packet of a dozen
    // bytes that says what is in a slot. An inventory holds 37, which is what comes at once with a player, and what a
    // player moves by hand is a few a second. A map that it does not begin to carry yet, it does a tick later.
    // (It is of inventories. Who comes to a wall of maps in frames begins to see hundreds at once, and rightly: those have a
    // measure of their own, FramedLine.)
    static constexpr u32 kCarry = 1, kCarryLimit = 128;

    u32 count = 0;
    u64 as_of = 0;

    // So much was made of late that there is to be no more for now.
    bool spent(u64 tick, u32 limit = kLimit) {
        count -= static_cast<u32>(std::min<u64>(count, tick - as_of));
        as_of = tick;
        return count >= limit;
    }
    // One more is made in this tick - or as many as `step` says; false: it is not to be.
    bool take(u64 tick, u32 step, u32 limit = kLimit) {
        if (spent(tick, limit)) return false;
        count += step;
        return true;
    }
};

// A map's file (<world>/maps/<number>.bin): its version; where its middle is (i32 x 2); its scale; its flags; the
// dimension it shows, by its number in a file (dimension_in_file; not in version 1: the overworld) - and its colours, of a map
// that has any (since version 3; since version 4 a flag says so) - and, since version 4, the frames it hangs in, of one that
// hangs in any (a flag says so, too): how many (u32), and of each i32 x 4 (MapData::Frame) - and its banners, of one that has
// any: how many (u32), and of each its place (i32 x 3), its colour (u8), what its name is known by (u64), and the name behind its
// length (u32).
inline constexpr usize kMapHead = 12, kMapFileSize = kMapHead + MapColors::kCount;
inline constexpr usize kFrameBytes = 4 * 4, kBannerBytes = 4 * 3 + 1 + 8 + 4;
inline constexpr usize kLargestMapFile = kMapFileSize + 4 + (MapData::kMostTracked + 1) * kFrameBytes + 4 +
                                         (MapData::kMostTracked + 1) * kBannerBytes + MapData::kMostNames;
void write_map(const MapData& map, u32 dimension, std::vector<u8>& out);
// Whose map it is, by the first kMapHead bytes of its file; kNoDimension (server/dimensions.hpp): they are no map's.
u32 map_dimension(std::span<const u8> head);
bool read_map(std::span<const u8> file, MapData& map);  // false: it is not such a file, whole

// Note::kMapPart begins with this (behind the Note): what a map is, the rectangle of its colours that follows
// (`width` * `height` bytes; none: 0) - or does not follow: `blank`, nothing is drawn there. Then - `has_banners` - its banners,
// `banners` of them, a colour (u8) and a name behind its length (u32) each: with a map's first piece and when they have changed,
// and not with every step of who is on it, for they may be 48 KiB. And then - `has_marks` - its marks, `marks` of them: a
// MapData::Mark, and which of the banners it is of (u32, from one on; none: 0).
struct MapPart {
    i32 center_x = 0, center_z = 0;
    u8 scale = 0, flags = 0;  // flags: 1 tracking, 2 unlimited, 4 locked
    u8 x = 0, y = 0;
    u16 width = 0, height = 0;
    u8 blank = 0, has_marks = 0, has_banners = 0;
    u8 pad[1] = {};
    u32 marks = 0, banners = 0;
};
// The marks and the banners that `h`, a game that watches, has still to be told, behind what `tail` has; `hidden`: whose mark is
// not for it (MapData::left_out). And a copy's, out of what is behind its colours.
void put_marks(const MapData& map, MapData::Holder& h, u64 hidden, MapPart& part, std::vector<u8>& tail);
void take_marks(MapData& map, const MapPart& part, std::span<const u8> tail);

// Note::kMapBanner is this (behind the Note) and a banner's name: a map of another dimension was used on it. The game whose map
// it is does the rest (toggleBanner asks nothing of where the banner stands but its place).
struct MapBannerSaid {
    u64 named = 0;
    i32 x = 0, y = 0, z = 0;
    u32 color = 0;
};

// The id of a map_decoration_type by its name ("minecraft:player"); 0xFF: there is none.
u32 map_decoration_type(std::string_view name);

// MapItem.renderBiomePreviewMap, once the biomes are known: `watery` says of each of the map's
// 128 x 128 points whether its biome is one maps draw as water - the shores come out brown, the
// water orange and striped. (Only the points that get a colour are set.)
void map_preview(const u8* watery, MapData& map);

// MapItem.update: what the world looks like from above around (x, z), drawn onto the map - a
// sixteenth of its columns a call, more where the last column changed. A point whose chunk is not
// loaded stays as it is (vanilla loads the chunk). `ceiling`: the world has one (DimensionType.hasCeiling) - half as far
// is drawn, and what is drawn is not the world but ceiling_color. `passed`: the map's banners (their places in MapData::banners,
// in no order) that stand in a column it looked at: checkBanners is to be asked of them.
void map_draw(MapData& map, MapData::Holder& holder, const world::Dimension& world, bool ceiling, double x, double z,
              std::vector<u32>& passed);
// ...what a map shows of the block at (x, z) where the sky is stone: dirt or stone, whatever is there.
u32 ceiling_color(i32 x, i32 z);

}  // namespace server
