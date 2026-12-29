// SPDX-License-Identifier: GPL-3.0-or-later
// Points of interest: the beds, workplaces, bells, hives, portals, lodestones and rods of a dimension, where each is and how
// many may still hold it - and from them where a village is. Vanilla's PoiManager, PoiSection, PoiRecord and PoiTypes
// (docs/conventions/villages.md).
//
// The whole dimension's, whether a chunk is in the world or not: vanilla reads a chunk's from its own region files when
// somebody asks near it, and here a search never waits. A record is four bytes, most chunks have none, and one that has none
// is one look into a table - or, as it comes into the world, one test of Chunk::poi_sections.
//
// What blocks there are is the chunks' to say (changed, adopt); who holds one is kept here and nowhere else.
// Owned by the thread that owns the world.
#pragma once

#include <algorithm>
#include <cstdlib>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "base/buf.hpp"
#include "proto/wire.hpp"
#include "world/chunk.hpp"

#include PROTO_GEN_POI_HPP

namespace world::poi {

// The types by name (kHome, kMeeting, ...), kMaxTickets, kValidRange, kNames; village_types(), job_site_types(), hive_types():
// what those tags have; kHeldJobSite and kAcquirableJobSite by a villager's profession.
using namespace proto::gen::poi;
using proto::BlockPos;

// "Predicate<Holder<PoiType>>": a set of types, a bit a type.
using Types = u32;
constexpr Types only(u32 type) { return 1u << type; }
inline constexpr Types kAllTypes = (1u << kCount) - 1;
inline constexpr u32 kNoType = 0xFF;
// The type of that name - "minecraft:home" -, or what a tag of that name has; nothing: there is none.
std::optional<Types> types_named(std::string_view id, bool tag);
// PoiTypes.forState: the type a block is, kNoType for nearly all.
ALWAYS_INLINE u32 type_of(BlockState s) { return kOfState[s] ? kOfState[s] - 1u : kNoType; }

// PoiManager.Occupancy. (A type nobody can hold - a hive, a portal: no tickets - neither has space nor is occupied.)
enum class Occupancy : u8 { kHasSpace, kOccupied, kAny };

// SectionPos.
struct SectionPos {
    i32 x, y, z;
    bool operator==(const SectionPos&) const = default;
};
constexpr SectionPos section_of(BlockPos p) { return {p.x >> 4, p.y >> 4, p.z >> 4}; }
constexpr BlockPos center_of(SectionPos s) { return {s.x * 16 + 8, s.y * 16 + 8, s.z * 16 + 8}; }  // SectionPos.center

// PoiRecord.
struct Record {
    BlockPos pos;
    u8 type;
    u8 free;  // getFreeTickets
};

// PoiManager.DistanceTracker, a SectionTracker of seven levels: a village is told to five sections - what stands at the last but
// one tells its neighbours nothing ("if (onlyDecrease && level >= this.levelCount - 2) return") -, and beyond that is no village.
// Six is what is left where one was: a section that is told no longer is set to the last level (runUpdates: "setLevel(node,
// this.levelCount - 1)"), and stays that until the server stops, or a village is near it again.
inline constexpr i32 kFarthestTold = 5;
inline constexpr i32 kWasVillage = 6;
inline constexpr i32 kNoVillage = 7;
inline constexpr i32 kMaxVillageDistance = 6;  // MAX_VILLAGE_DISTANCE: as far as isCloseToVillage may be asked for

class Index {
  public:
    // `unsaid`: where the lowest section is of a file that does not say so (version 1).
    static constexpr i32 kAlwaysSaid = INT32_MIN;
    Index(i32 min_section, u32 sections, i32 unsaid) : min_section_(min_section), sections_(sections), unsaid_(unsaid) {}
    Index(i32 min_section, u32 sections) : Index(min_section, sections, min_section) {}

    // ---- what the blocks say
    // ServerLevel.updatePOIOnBlockStateChange; for the caller to ask first: kOfState of the two differ.
    void changed(BlockPos pos, BlockState old, BlockState now);
    // PoiManager.checkConsistencyWithBlocks, of a chunk that enters the world: what it holds is what is known of it from here
    // on, and who held something that still stands holds it still.
    void adopt(const Chunk& c);
    // One as somebody else has it - an imported world's -: where it is, of which type, and how many may still hold it.
    void put(const Record& r);

    // ---- one place
    u32 type_at(BlockPos pos) const;                                                  // getType; kNoType: none is there
    bool exists(BlockPos pos, Types types) const { return in(types, type_at(pos)); }  // exists, existsAtPosition
    i32 free_tickets(BlockPos pos) const;                                             // getFreeTickets; 0: none is there
    // take(types, (type, p) -> p.equals(pos), pos, 1): this one, if it is one of them and has room.
    bool take_at(BlockPos pos, Types types);
    // release: a ticket is given back. False: nobody held one - or there is nothing, which vanilla throws at: ask exists first.
    bool release(BlockPos pos);

    // ---- searches. In vanilla's order (villages.md, "Orders"), and of all that is known, in loaded chunks or not. `f` and
    // `filter` may ask the index anything and change nothing in it.
    // getInSquare: within `radius` on x and z, at any height. `f(const Record&)`: true ends the walk, and is the answer.
    template <class F>
    bool in_square(Types types, BlockPos center, i32 radius, Occupancy how, F&& f) const {
        if (columns_.empty()) return false;
        const i32 reach = (radius >> 4) + 1, cx = center.x >> 4, cz = center.z >> 4;
        for (i32 z = cz - reach; z <= cz + reach; ++z)
            for (i32 x = cx - reach; x <= cx + reach; ++x) {
                const u32 at = by_chunk_.find(key_of(x, z));
                if (at == kNone) continue;
                const Column& c = columns_[at];
                for (const Cell& cell : c.cells) {
                    if (!(cell.types & types)) continue;
                    for (const u32 r : cell.records) {
                        if (!in(types, type_in(r)) || !fits(r, how)) continue;
                        const Record found = record(c, cell, r);
                        if (std::abs(found.pos.x - center.x) > radius || std::abs(found.pos.z - center.z) > radius) continue;
                        if (f(found)) return true;
                    }
                }
            }
        return false;
    }
    // getInRange: ...and within it as the crow flies, from block to block.
    template <class F>
    bool in_range(Types types, BlockPos center, i32 radius, Occupancy how, F&& f) const {
        const i64 most = static_cast<i64>(radius) * radius;
        return in_square(types, center, radius, how,
                         [&](const Record& r) { return distance_sqr(r.pos, center) <= most && f(r); });
    }
    // getCountInRange.
    i64 count_in_range(Types types, BlockPos center, i32 radius, Occupancy how) const {
        i64 n = 0;
        in_range(types, center, radius, how, [&](const Record&) { return ++n, false; });
        return n;
    }
    // find: the first that `filter(BlockPos)` takes.
    template <class F>
    std::optional<BlockPos> find(Types types, BlockPos center, i32 radius, Occupancy how, F&& filter) const {
        std::optional<BlockPos> out;
        in_range(types, center, radius, how, [&](const Record& r) {
            if (!filter(r.pos)) return false;
            out = r.pos;
            return true;
        });
        return out;
    }
    // findClosest, findClosestWithType: the nearest of those - of two that are as near the first.
    template <class F>
    std::optional<Record> find_closest(Types types, BlockPos center, i32 radius, Occupancy how, F&& filter) const {
        std::optional<Record> out;
        i64 best = 0;
        in_range(types, center, radius, how, [&](const Record& r) {
            if (!filter(r.pos)) return false;
            if (const i64 d = distance_sqr(r.pos, center); !out || d < best) out = r, best = d;
            return false;
        });
        return out;
    }
    std::optional<Record> find_closest(Types types, BlockPos center, i32 radius, Occupancy how) const {
        return find_closest(types, center, radius, how, [](BlockPos) { return true; });
    }
    // findAllWithType, and findAllClosestFirstWithType: into `out`, which is emptied first (a buffer the caller keeps). Every
    // one in range is asked of `filter`, in the order of the walk, before any is sorted.
    template <class F>
    void find_all(Types types, BlockPos center, i32 radius, Occupancy how, std::vector<Record>& out, F&& filter) const {
        out.clear();
        in_range(types, center, radius, how, [&](const Record& r) {
            if (filter(r.pos)) out.push_back(r);
            return false;
        });
    }
    template <class F>
    void find_all_closest_first(Types types, BlockPos center, i32 radius, Occupancy how, std::vector<Record>& out,
                                F&& filter) const {
        find_all(types, center, radius, how, out, filter);
        std::stable_sort(out.begin(), out.end(), [&](const Record& a, const Record& b) {
            return distance_sqr(a.pos, center) < distance_sqr(b.pos, center);
        });
    }
    // getRandom: all in range are shuffled - `next_int(bound)`, one less than there are - and the first that `filter` takes.
    template <class F, class NextInt>
    std::optional<BlockPos> random(Types types, BlockPos center, i32 radius, Occupancy how, F&& filter, NextInt&& next_int) {
        find_all(types, center, radius, how, shuffled_, [](BlockPos) { return true; });
        for (usize i = shuffled_.size(); i > 1; --i)
            std::swap(shuffled_[i - 1], shuffled_[next_int(static_cast<u32>(i))]);  // Util.shuffle
        for (const Record& r : shuffled_)
            if (filter(r.pos)) return r.pos;
        return std::nullopt;
    }
    // take: the first with room that `filter(type, BlockPos)` takes, and it is held.
    template <class F>
    std::optional<BlockPos> take(Types types, BlockPos center, i32 radius, F&& filter) {
        std::optional<BlockPos> out;
        in_range(types, center, radius, Occupancy::kHasSpace, [&](const Record& r) {
            if (!filter(u32{r.type}, r.pos)) return false;
            out = r.pos;
            return true;
        });
        if (out) take_at(*out, types);
        return out;
    }

    // ---- villages: a section where something of #village is held is the middle of one
    // sectionsToVillage: how many sections off, the farthest of the three axes, the nearest such section is, up to kFarthestTold;
    // else kWasVillage where one was as near in this run, and kNoVillage where none was.
    i32 sections_to_village(SectionPos s) const;
    // BehaviorUtils.findSectionClosestToVillage: of the sections within `radius` on every axis the one nearest to a village,
    // `center` itself where none is nearer than it.
    SectionPos closest_to_village(SectionPos center, i32 radius) const;
    // "SectionPos.cube(center, radius).filter(s -> sectionsToVillage(s) == 0)", in the cube's order; `out` is emptied first.
    void villages_in(SectionPos center, i32 radius, std::vector<SectionPos>& out) const;

    // ---- its file (`poi.bin`)
    bool unsaved() const { return unsaved_; }
    void touch() { unsaved_ = true; }      // (its file is not what it was read from any more)
    void write(base::ByteBuf& out) const;  // all at once
    // The same by and by: begin_file, then write_some until it says that file() is whole. Of a chunk that changes meanwhile the
    // file has what it was or what it is, and unsaved() says that there is more to write.
    void begin_file();
    bool writing() const { return file_at_ != kNone; }
    bool write_some(u32 chunks);
    const base::ByteBuf& file() const { return file_; }
    // Into an index that is empty. False: not such a file, or it ends too early; what was read of it stays.
    bool read(std::span<const u8> bytes);

    usize columns() const { return columns_.size(); }

  private:
    static constexpr u32 kNone = ~0u;
    // A record: the place in its section as a section counts (y << 8 | z << 4 | x), the type, the tickets that are free.
    static constexpr u32 kTypeShift = 12, kFreeShift = 17;
    static u32 type_in(u32 r) { return r >> kTypeShift & 31; }
    static u32 free_in(u32 r) { return r >> kFreeShift; }
    static bool in(Types types, u32 type) { return type < kCount && (types >> type & 1) != 0; }
    static bool occupied(u32 r) { return free_in(r) != kMaxTickets[type_in(r)]; }  // PoiRecord.isOccupied
    static bool fits(u32 r, Occupancy how) {
        return how == Occupancy::kAny || (how == Occupancy::kHasSpace ? free_in(r) > 0 : occupied(r));
    }
    static i64 distance_sqr(BlockPos a, BlockPos b) {  // Vec3i.distSqr: whole numbers, and small ones
        const i64 dx = i64{a.x} - b.x, dy = i64{a.y} - b.y, dz = i64{a.z} - b.z;
        return dx * dx + dy * dy + dz * dz;
    }

    // Of one section: its records by type, and those of a type as vanilla's HashSet of them has them (order_in).
    struct Cell {
        u8 section = 0;        // from the world's lowest
        bool village = false;  // something of #village is held in it: PoiManager.isVillageCenter
        Types types = 0;
        std::vector<u32> records;
    };
    struct Column {
        i32 x = 0, z = 0;
        std::vector<Cell> cells;  // from the lowest up; none is empty
    };
    // A key to an index: open addressing, a power of two long, at most half full, no marks of what was erased.
    class Table {
      public:
        u32 find(u64 key) const {
            if (slots_.empty()) return kNone;
            for (usize i = home(key);; i = (i + 1) & (slots_.size() - 1)) {
                if (slots_[i].at == kNone || slots_[i].key == key) return slots_[i].at;
            }
        }
        void put(u64 key, u32 at);  // a new one, or another index for one that is there
        void erase(u64 key);

      private:
        struct Slot {
            u64 key = 0;
            u32 at = kNone;
        };
        usize home(u64 key) const { return static_cast<usize>((key * 0x9E3779B97F4A7C15ull) >> 32) & (slots_.size() - 1); }
        std::vector<Slot> slots_;
        usize count_ = 0;
    };

    static u64 key_of(i32 x, i32 z) { return static_cast<u64>(static_cast<u32>(x)) << 32 | static_cast<u32>(z); }
    BlockPos pos_of(const Column& c, const Cell& cell, u32 r) const {
        return {c.x * 16 + static_cast<i32>(r & 15), (min_section_ + cell.section) * 16 + static_cast<i32>(r >> 8 & 15),
                c.z * 16 + static_cast<i32>(r >> 4 & 15)};
    }
    Record record(const Column& c, const Cell& cell, u32 r) const {
        return {pos_of(c, cell, r), static_cast<u8>(type_in(r)), static_cast<u8>(free_in(r))};
    }
    static u32 local_of(BlockPos p) {
        return static_cast<u32>(p.y & 15) << 8 | static_cast<u32>(p.z & 15) << 4 | static_cast<u32>(p.x & 15);
    }
    // Where the record of a block is; column kNone: there is none.
    struct Place {
        u32 column = kNone, cell = 0, record = 0;
    };
    Place place_of(BlockPos pos) const;
    const u32* record_at(BlockPos pos) const;
    void add(BlockPos pos, u32 type);
    void remove(BlockPos pos);
    void set_free(const Place& at, u32 free);
    void drop_column(u32 at);
    void put_file_head(base::ByteBuf& out) const;
    static void write_column(const Column& c, base::ByteBuf& out);
    static u32 places_for(u32 of_type);
    u32 order_in(const Column& c, const Cell& cell, u32 r, u32 of_type) const;
    void sort(const Column& c, Cell& cell) const;
    void set_village(const Column& c, Cell& cell, bool on);

    i32 min_section_;
    u32 sections_;
    i32 unsaid_;
    bool unsaved_ = false;
    base::ByteBuf file_;    // begin_file
    u32 file_at_ = kNone;   // the first column that is not in it yet
    u32 file_columns_ = 0;  // how many are
    std::vector<Column> columns_;
    Table by_chunk_;
    // The middles of villages, by squares of 16 x 16 chunks: what is asked of them reaches seven sections - four squares. `were`:
    // those that one ceased to be in this run, each once (it may be one again).
    struct Square {
        u64 key;
        std::vector<SectionPos> at, were;
    };
    std::vector<Square> squares_;
    Table by_square_;
    std::vector<Record> shuffled_;  // (random)

    // f(SectionPos), of the squares about: some are farther.
    template <class F>
    void villages_near(SectionPos s, i32 reach, const std::vector<SectionPos> Square::* which, F&& f) const {
        if (squares_.empty()) return;
        for (i32 z = (s.z - reach) >> 4; z <= (s.z + reach) >> 4; ++z)
            for (i32 x = (s.x - reach) >> 4; x <= (s.x + reach) >> 4; ++x)
                if (const u32 at = by_square_.find(key_of(x, z)); at != kNone)
                    for (const SectionPos& v : squares_[at].*which) f(v);
    }
};

}  // namespace world::poi
