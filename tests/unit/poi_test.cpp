// SPDX-License-Identifier: GPL-3.0-or-later
// Points of interest (world/poi.hpp): what the jar's tables say, the orders of a search, tickets, villages, a chunk that comes,
// the file. The oracles are written from vanilla's rules and not from the code: Java's HashSet as a table that is walked, and
// how far a village is by looking at every section about.
#include <gtest/gtest.h>

#include <map>
#include <random>
#include <set>

#include "world/poi.hpp"

namespace {

using namespace world;
namespace b = proto::gen::block;
using poi::BlockPos;
using poi::Index;
using poi::Occupancy;
using poi::Record;
using poi::SectionPos;

constexpr i32 kMinSection = -4;
constexpr u32 kSections = 24;

BlockState st(u32 s) { return static_cast<BlockState>(s); }
const BlockState kBell = st(b::kBell), kHive = st(b::kBeehive), kLoom = st(b::kLoom), kStone = st(b::kStone);
// white_bed: facing 4, occupied 2 (true, false), part 1 (head, foot) - its first state is the head of one that looks north.
BlockState bed(bool head) { return static_cast<BlockState>(block_info_of(st(b::kWhiteBed)).first_state + (head ? 0 : 1)); }

void put(Index& p, BlockPos at, BlockState s) { p.changed(at, kAir, s); }
std::vector<BlockPos> all(const Index& p, poi::Types types, BlockPos center, i32 radius, Occupancy how) {
    std::vector<BlockPos> out;
    p.in_range(types, center, radius, how, [&](const Record& r) { return out.push_back(r.pos), false; });
    return out;
}

TEST(Poi, WhatABlockIs) {
    EXPECT_EQ(poi::kCount, 21u);
    EXPECT_EQ(poi::type_of(kStone), poi::kNoType);
    EXPECT_EQ(poi::type_of(kBell), poi::kMeeting);
    // PoiTypes.BEDS: "state.getValue(BedBlock.PART) == BedPart.HEAD"
    EXPECT_EQ(poi::type_of(bed(true)), poi::kHome);
    EXPECT_EQ(poi::type_of(bed(false)), poi::kNoType);
    // CAULDRONS: with and without something in it
    for (const u32 s : {b::kCauldron, b::kWaterCauldron, b::kLavaCauldron, b::kPowderSnowCauldron})
        EXPECT_EQ(poi::type_of(st(s)), poi::kLeatherworker);
    // register(registry, MEETING, ..., 32, 6), HOME 1, 1; BEEHIVE 0, 1
    EXPECT_EQ(poi::kMaxTickets[poi::kMeeting], 32);
    EXPECT_EQ(poi::kValidRange[poi::kMeeting], 6);
    EXPECT_EQ(poi::kMaxTickets[poi::kHome], 1);
    EXPECT_EQ(poi::kMaxTickets[poi::kBeehive], 0);
    EXPECT_EQ(poi::hive_types(), poi::only(poi::kBeehive) | poi::only(poi::kBeeNest));
    EXPECT_EQ(poi::village_types(), poi::job_site_types() | poi::only(poi::kHome) | poi::only(poi::kMeeting));
    // VillagerProfession: NONE holds nothing and may take any, NITWIT neither, a farmer its composter.
    EXPECT_EQ(poi::kHeldJobSite[0], 0u);
    EXPECT_EQ(poi::kAcquirableJobSite[0], poi::kAnyJob);  // (job_site_types(), which a data pack may change)
    EXPECT_EQ(poi::kHeldJobSite[11], 0u);
    EXPECT_EQ(poi::kAcquirableJobSite[11], 0u);
    EXPECT_EQ(poi::kHeldJobSite[5], poi::only(poi::kFarmer));
}

TEST(Poi, TicketsAreTakenAndGivenBack) {
    Index p(kMinSection, kSections);
    const BlockPos bell{5, 64, -3}, bed_at{20, 64, 0}, hive{2, 70, 2};
    put(p, bell, kBell), put(p, bed_at, bed(true)), put(p, hive, kHive);
    EXPECT_EQ(p.type_at(bell), poi::kMeeting);
    EXPECT_EQ(p.type_at({5, 65, -3}), poi::kNoType);
    EXPECT_TRUE(p.exists(bed_at, poi::only(poi::kHome)));
    EXPECT_FALSE(p.exists(bed_at, poi::only(poi::kMeeting)));
    EXPECT_EQ(p.free_tickets(bell), 32);
    EXPECT_FALSE(p.release(bell));  // nobody holds one
    for (i32 i = 0; i < 32; ++i) EXPECT_TRUE(p.take_at(bell, poi::kAllTypes));
    EXPECT_FALSE(p.take_at(bell, poi::kAllTypes));  // "if (this.freeTickets <= 0) return false"
    EXPECT_EQ(p.free_tickets(bell), 0);
    EXPECT_TRUE(p.release(bell));
    EXPECT_EQ(p.free_tickets(bell), 1);
    EXPECT_FALSE(p.take_at(bed_at, poi::only(poi::kMeeting)));  // of another type
    // take: the first with room that the filter takes
    EXPECT_EQ(p.take(poi::only(poi::kHome), {0, 64, 0}, 48, [](u32, BlockPos) { return false; }), std::nullopt);
    EXPECT_EQ(p.take(poi::only(poi::kHome), {0, 64, 0}, 48, [](u32 t, BlockPos) { return t == poi::kHome; }), bed_at);
    EXPECT_EQ(p.take(poi::only(poi::kHome), {0, 64, 0}, 48, [](u32, BlockPos) { return true; }), std::nullopt);
    // a hive has no tickets: it neither has space nor is it occupied
    EXPECT_FALSE(p.take_at(hive, poi::kAllTypes));
    EXPECT_TRUE(all(p, poi::hive_types(), hive, 5, Occupancy::kHasSpace).empty());
    EXPECT_TRUE(all(p, poi::hive_types(), hive, 5, Occupancy::kOccupied).empty());
    EXPECT_EQ(all(p, poi::hive_types(), hive, 5, Occupancy::kAny).size(), 1u);
    // a block that goes takes what was held of it along; what comes in its place is held by nobody
    p.changed(bell, kBell, kAir);
    EXPECT_EQ(p.type_at(bell), poi::kNoType);
    EXPECT_FALSE(p.release(bell));
    put(p, bell, kBell);
    EXPECT_EQ(p.free_tickets(bell), 32);
    p.changed(bell, kBell, kLoom);
    EXPECT_EQ(p.type_at(bell), poi::kShepherd);
}

// PoiSection.byType's HashSet<PoiRecord>, as java.util.HashMap keeps it: a table of lists, by "h ^ (h >>> 16)" of
// "(y + z * 31) * 31 + x", that doubles when more than three quarters are in it.
struct JavaSet {
    std::vector<std::vector<BlockPos>> table = std::vector<std::vector<BlockPos>>(16);
    usize size = 0;
    static u32 hash(BlockPos p) {
        const u32 h = static_cast<u32>((i64{p.y} + i64{p.z} * 31) * 31 + p.x);
        return h ^ (h >> 16);
    }
    void add(BlockPos p) {
        table[hash(p) % table.size()].push_back(p);
        if (++size * 4 <= table.size() * 3) return;
        std::vector<std::vector<BlockPos>> wider(table.size() * 2);
        for (const auto& list : table)
            for (const BlockPos& q : list) wider[hash(q) % wider.size()].push_back(q);
        table.swap(wider);
    }
    std::vector<BlockPos> walk() const {
        std::vector<BlockPos> out;
        for (const auto& list : table) out.insert(out.end(), list.begin(), list.end());
        return out;
    }
};

TEST(Poi, ASectionIsWalkedAsVanillasSetIs) {
    std::mt19937 rng(7);
    for (const i32 count : {3, 12, 13, 24, 25, 60, 400}) {
        Index p(kMinSection, kSections);
        JavaSet java;
        const i32 bx = -33 * 16, by = 4 * 16, bz = 1200 * 16;
        std::set<u32> used;
        while (java.size < static_cast<usize>(count)) {
            const u32 at = rng() & 0xFFF;
            if (!used.insert(at).second) continue;
            const BlockPos pos{bx + static_cast<i32>(at & 15), by + static_cast<i32>(at >> 8),
                               bz + static_cast<i32>(at >> 4 & 15)};
            put(p, pos, bed(true));
            java.add(pos);
        }
        EXPECT_EQ(all(p, poi::only(poi::kHome), {bx + 8, by + 8, bz + 8}, 64, Occupancy::kAny), java.walk()) << count;
    }
}

TEST(Poi, ASearchGoesChunkByChunkAndUpwards) {
    Index p(kMinSection, kSections);
    // ChunkPos.rangeClosed: x runs faster than z; of a chunk the sections from the lowest
    const BlockPos east{20, 64, 5}, south{5, 64, 20}, here_low{3, -20, 3}, here_high{3, 80, 3}, west{-5, 64, 5};
    for (const BlockPos& at : {south, here_high, east, west, here_low}) put(p, at, kLoom);
    EXPECT_EQ(all(p, poi::kAllTypes, {4, 64, 4}, 90, Occupancy::kAny),
              (std::vector<BlockPos>{west, here_low, here_high, east, south}));
    EXPECT_EQ(p.find(poi::kAllTypes, {4, 64, 4}, 90, Occupancy::kAny, [&](BlockPos q) { return q.x > 0; }), here_low);
    // getInRange: "distSqr(center) <= radius * radius" - eleven off is within eleven, and a little more is not
    EXPECT_EQ(all(p, poi::kAllTypes, {9, 64, 5}, 11, Occupancy::kAny), std::vector<BlockPos>{east});
    EXPECT_TRUE(all(p, poi::kAllTypes, {9, 63, 5}, 11, Occupancy::kAny).empty());
    // getInSquare asks x and z alone
    u32 n = 0;
    p.in_square(poi::kAllTypes, {3, 300, 3}, 1, Occupancy::kAny, [&](const Record&) { return ++n, false; });
    EXPECT_EQ(n, 2u);
    EXPECT_EQ(p.find_closest(poi::kAllTypes, {4, 64, 4}, 90, Occupancy::kAny)->pos, west);
    std::vector<Record> sorted;
    p.find_all_closest_first(poi::kAllTypes, {4, 64, 4}, 90, Occupancy::kAny, sorted, [&](BlockPos q) { return !(q == west); });
    ASSERT_EQ(sorted.size(), 4u);
    EXPECT_EQ(sorted[0].pos, east);  // 16 * 16 + 1, as `south` is: the one the walk came to first
    EXPECT_EQ(sorted[1].pos, south);
    EXPECT_EQ(sorted[2].pos, here_high);  // 1 + 16 * 16 + 1
    EXPECT_EQ(sorted[3].pos, here_low);
}

TEST(Poi, ARandomOneIsDrawnByAShuffleOfAll) {
    Index p(kMinSection, kSections);
    for (i32 i = 0; i < 6; ++i) put(p, {i, 64, 0}, bed(true));
    std::vector<BlockPos> list = all(p, poi::kAllTypes, {0, 64, 0}, 48, Occupancy::kAny);
    // Util.shuffle: "for (i = size; i > 1; --i) list.set(i - 1, list.set(random.nextInt(i), list.get(i - 1)))"
    std::vector<u32> bounds;
    const auto draw = [&](u32 bound) { return bounds.push_back(bound), bound / 2; };
    for (u32 i = 6; i > 1; --i) std::swap(list[i - 1], list[i / 2]);
    EXPECT_EQ(p.random(poi::kAllTypes, {0, 64, 0}, 48, Occupancy::kAny, [](BlockPos) { return true; }, draw), list[0]);
    EXPECT_EQ(bounds, (std::vector<u32>{6, 5, 4, 3, 2}));
    EXPECT_EQ(p.random(poi::kAllTypes, {0, 64, 0}, 48, Occupancy::kAny, [&](BlockPos q) { return q == list[4]; }, draw), list[4]);
}

TEST(Poi, AVillageIsWhereSomethingIsHeld) {
    Index p(kMinSection, kSections);
    std::mt19937 rng(3);
    std::vector<BlockPos> beds;
    std::set<std::tuple<i32, i32, i32>> held, ever;  // the middles, and all that ever was one
    for (i32 i = 0; i < 60; ++i) {
        const BlockPos at{static_cast<i32>(rng() % 640) - 320, static_cast<i32>(rng() % 384) - 64,
                          static_cast<i32>(rng() % 640) - 320};
        if (p.type_at(at) != poi::kNoType) continue;
        put(p, at, i % 3 ? bed(true) : kHive);
        beds.push_back(at);
    }
    EXPECT_EQ(p.sections_to_village({0, 4, 0}), poi::kNoVillage);  // a bed nobody sleeps in is no village
    const auto check = [&] {
        // PoiManager.DistanceTracker: a middle is told five sections far ("if (onlyDecrease && level >= levelCount - 2) return",
        // of seven levels); what was told once and is no longer says 6, "levelCount - 1"; what never was, defaultReturnValue(7).
        const auto far = [&](SectionPos s) {
            const auto nearest = [&](const std::set<std::tuple<i32, i32, i32>>& of) {
                i32 best = 100;
                for (const auto& [x, y, z] : of)
                    best = std::min(best, std::max({std::abs(s.x - x), std::abs(s.y - y), std::abs(s.z - z)}));
                return best;
            };
            if (const i32 now = nearest(held); now <= 5) return now;
            return nearest(ever) <= 5 ? 6 : 7;
        };
        for (i32 k = 0; k < 60; ++k) {
            const SectionPos s{static_cast<i32>(rng() % 60) - 30, static_cast<i32>(rng() % 30) - 8,
                               static_cast<i32>(rng() % 60) - 30};
            ASSERT_EQ(p.sections_to_village(s), far(s));
            // BehaviorUtils.findSectionClosestToVillage, as it is written: the cube, the filter, the first of the least
            SectionPos best = s;
            i32 least = far(s);
            std::vector<SectionPos> middles, found;
            for (i32 z = s.z - 2; z <= s.z + 2; ++z)
                for (i32 y = s.y - 2; y <= s.y + 2; ++y)
                    for (i32 x = s.x - 2; x <= s.x + 2; ++x) {
                        if (far({x, y, z}) < least) best = {x, y, z}, least = far(best);
                        if (far({x, y, z}) == 0) middles.push_back({x, y, z});
                    }
            ASSERT_EQ(p.closest_to_village(s, 2), best);
            p.villages_in(s, 2, found);
            ASSERT_EQ(found, middles);
        }
    };
    const auto middle = [&](BlockPos at) {
        const SectionPos s = poi::section_of(at);
        return std::tuple(s.x, s.y, s.z);
    };
    for (const BlockPos& at : beds) {
        const bool is_bed = p.type_at(at) == poi::kHome;
        EXPECT_EQ(p.take_at(at, poi::kAllTypes), is_bed);
        if (is_bed) held.insert(middle(at)), ever.insert(middle(at));
        check();
    }
    std::set<std::tuple<i32, i32, i32>> all_held = held;
    // ...and no more once it is given back, or gone.
    for (usize i = 0; i < beds.size(); ++i) {
        if (p.type_at(beds[i]) != poi::kHome) continue;
        if (i % 2)
            EXPECT_TRUE(p.release(beds[i]));
        else
            p.changed(beds[i], bed(true), kAir);
        held.clear();
        for (usize k = i + 1; k < beds.size(); ++k)
            if (p.type_at(beds[k]) == poi::kHome) held.insert(middle(beds[k]));
        check();
    }
    ASSERT_FALSE(all_held.empty());
    for (const auto& [x, y, z] : all_held) EXPECT_EQ(p.sections_to_village({x, y, z}), poi::kWasVillage);
}

// One bed in the section (0, 4, 0), and what stands in a row beside it: as vanilla's tracker, run by hand, has it.
TEST(Poi, AVillageIsToldFiveSectionsFar) {
    Index p(kMinSection, kSections);
    const BlockPos at{3, 70, 5};
    const auto row = [&] {
        std::vector<i32> out;
        for (i32 x = 0; x < 9; ++x) out.push_back(p.sections_to_village({x, 4, 0}));
        return out;
    };
    put(p, at, bed(true));
    EXPECT_EQ(row(), std::vector<i32>(9, 7));
    EXPECT_EQ(p.closest_to_village({7, 4, 0}, 2), (SectionPos{7, 4, 0}));
    ASSERT_TRUE(p.take_at(at, poi::kAllTypes));
    EXPECT_EQ(row(), (std::vector<i32>{0, 1, 2, 3, 4, 5, 7, 7, 7}));
    // From seven off the cube of two reaches what says five: the first of those, z and y before x. From eight it reaches none.
    EXPECT_EQ(p.closest_to_village({7, 4, 0}, 2), (SectionPos{5, 2, -2}));
    EXPECT_EQ(p.closest_to_village({8, 4, 0}, 2), (SectionPos{8, 4, 0}));
    // Given back: it is no village, and the places it was told in say 6 - which is nearer than 7 is.
    ASSERT_TRUE(p.release(at));
    EXPECT_EQ(row(), (std::vector<i32>{6, 6, 6, 6, 6, 6, 7, 7, 7}));
    EXPECT_EQ(p.closest_to_village({7, 4, 0}, 2), (SectionPos{5, 2, -2}));
    EXPECT_EQ(p.closest_to_village({2, 4, 0}, 2), (SectionPos{2, 4, 0}));
    std::vector<SectionPos> found{{1, 1, 1}};
    p.villages_in({0, 4, 0}, 2, found);
    EXPECT_TRUE(found.empty());
    // ...and one again.
    ASSERT_TRUE(p.take_at(at, poi::kAllTypes));
    EXPECT_EQ(row(), (std::vector<i32>{0, 1, 2, 3, 4, 5, 7, 7, 7}));
    // It is of this run: a file says nothing of it.
    ASSERT_TRUE(p.release(at));
    base::ByteBuf out;
    p.write(out);
    Index q(kMinSection, kSections);
    ASSERT_TRUE(q.read({out.data, out.len}));
    EXPECT_EQ(q.sections_to_village({0, 4, 0}), poi::kNoVillage);
}

struct TestChunk {
    SectionAllocator alloc;
    Chunk c;
    TestChunk(i32 x, i32 z) {
        c.x = x, c.z = z;
        c.sections_count = kSections;
    }
    ~TestChunk() {
        for (u32 si = 0; si < kMaxSections; ++si) c.sections[si].release(alloc);
    }
    void set(BlockPos p, BlockState s) {
        c.sections[(p.y >> 4) - kMinSection].set(
            alloc, Section::index(static_cast<u32>(p.x & 15), static_cast<u32>(p.y & 15), static_cast<u32>(p.z & 15)), s);
        fill_section_masks(c);
    }
};

TEST(Poi, AChunkSaysWhatThereIs) {
    Index p(kMinSection, kSections);
    TestChunk t(3, -2);
    const BlockPos bell{3 * 16 + 1, 70, -2 * 16 + 5}, bed_at{3 * 16 + 9, 71, -2 * 16}, late{3 * 16, -64, -2 * 16 + 15};
    p.adopt(t.c);
    EXPECT_EQ(p.columns(), 0u);
    EXPECT_FALSE(p.unsaved());
    t.set(bell, kBell), t.set(bed_at, bed(true));
    EXPECT_NE(t.c.poi_sections, 0u);
    p.adopt(t.c);
    EXPECT_TRUE(p.unsaved());
    EXPECT_EQ(p.free_tickets(bell), 32);
    EXPECT_TRUE(p.take_at(bell, poi::kAllTypes) && p.take_at(bed_at, poi::kAllTypes));
    // It goes and comes back as it was: nothing changes.
    p.begin_file();
    while (!p.write_some(1)) {}
    EXPECT_FALSE(p.unsaved());
    p.adopt(t.c);
    EXPECT_FALSE(p.unsaved());
    EXPECT_EQ(p.free_tickets(bell), 31);
    // It comes back otherwise - older than what is known, say: a block that is new, one that is gone; who held the bell holds it.
    t.set(late, kLoom), t.set(bed_at, kStone);
    p.adopt(t.c);
    EXPECT_TRUE(p.unsaved());
    EXPECT_EQ(p.free_tickets(bell), 31);
    EXPECT_EQ(p.free_tickets(late), 1);
    EXPECT_EQ(p.type_at(bed_at), poi::kNoType);
    EXPECT_EQ(p.sections_to_village(poi::section_of(bell)), 0);
    // ...as another type at the same place
    t.set(bell, kLoom);
    p.adopt(t.c);
    EXPECT_EQ(p.type_at(bell), poi::kShepherd);
    EXPECT_EQ(p.free_tickets(bell), 1);
    EXPECT_EQ(p.sections_to_village(poi::section_of(bell)), poi::kWasVillage);
    t.set(bell, kAir), t.set(late, kAir);
    p.adopt(t.c);
    EXPECT_EQ(p.columns(), 0u);
}

// SectionPos.blocksInside goes through a section by z, then y, then x: of two beds in one place of the set, "(y + z * 31) * 31 +
// x" the same in its last four bits, the first is the one with the lesser z, though it lies higher.
TEST(Poi, AChunkIsWalkedAsVanillaWalksIt) {
    Index p(kMinSection, kSections);
    TestChunk t(0, 0);
    // 31 * 73 + 961 * 1 + 4 = 3228, 31 * 65 + 961 * 9 + 4 = 10668: both 12 of sixteen
    const BlockPos high{4, 73, 1}, low{4, 65, 9};
    t.set(low, bed(true)), t.set(high, bed(true));
    p.adopt(t.c);
    EXPECT_EQ(all(p, poi::kAllTypes, {4, 70, 4}, 16, Occupancy::kAny), (std::vector<BlockPos>{high, low}));
}

TEST(Poi, ItsFileHoldsEverything) {
    Index p(kMinSection, kSections), q(kMinSection, kSections);
    std::mt19937 rng(11);
    std::vector<BlockPos> places;
    for (i32 i = 0; i < 500; ++i) {
        const BlockPos at{static_cast<i32>(rng() % 900) - 450, static_cast<i32>(rng() % 384) - 64,
                          static_cast<i32>(rng() % 900) - 450};
        if (p.type_at(at) != poi::kNoType) continue;
        put(p, at, i % 3 == 0 ? kBell : i % 3 == 1 ? bed(true) : kHive);
        if (i % 2) p.take_at(at, poi::kAllTypes);
        places.push_back(at);
    }
    for (usize i = 0; i < places.size(); i += 5) p.changed(places[i], st(b::kBell), kAir);
    base::ByteBuf out;
    p.write(out);
    ASSERT_TRUE(q.read({out.data, out.len}));
    EXPECT_FALSE(q.unsaved());
    EXPECT_EQ(q.columns(), p.columns());
    for (const BlockPos& at : places) {
        EXPECT_EQ(q.type_at(at), p.type_at(at));
        EXPECT_EQ(q.free_tickets(at), p.free_tickets(at));
        // (Where a village was is known for the run it was in: to whoever reads the file it is none.)
        const i32 told = p.sections_to_village(poi::section_of(at));
        EXPECT_EQ(q.sections_to_village(poi::section_of(at)), told == poi::kWasVillage ? poi::kNoVillage : told);
    }
    EXPECT_EQ(all(q, poi::kAllTypes, {0, 64, 0}, 60, Occupancy::kAny), all(p, poi::kAllTypes, {0, 64, 0}, 60, Occupancy::kAny));
}

// The file by and by, while places come and go: whatever chunk was there from the first of it to the last is in it once and as it
// was at one moment between; and when nothing changes, it is what is written all at once.
TEST(Poi, ItsFileIsWrittenByAndBy) {
    std::mt19937 rng(23);
    for (u32 round = 0; round < 40; ++round) {
        Index p(kMinSection, kSections);
        const auto place = [&](i32 chunk) { return BlockPos{chunk * 16 + 3, 70, 5}; };
        std::set<i32> there;
        for (i32 i = 0; i < 40; ++i) put(p, place(i), bed(true)), there.insert(i);
        std::set<i32> stayed = there;
        p.begin_file();
        EXPECT_FALSE(p.unsaved());
        for (i32 fresh = 40; !p.write_some(3);) {
            for (u32 k = rng() % 4; k && !there.empty(); --k) {
                const i32 gone = *std::next(there.begin(), rng() % there.size());
                p.changed(place(gone), bed(true), kAir);
                there.erase(gone), stayed.erase(gone);
                EXPECT_TRUE(p.unsaved());
            }
            if (rng() % 2) put(p, place(fresh), bed(true)), there.insert(fresh++);
        }
        EXPECT_FALSE(p.writing());
        Index q(kMinSection, kSections);
        ASSERT_TRUE(q.read({p.file().data, p.file().len}));  // (whole: as many as it says there are)
        for (const i32 chunk : stayed) EXPECT_EQ(q.type_at(place(chunk)), poi::kHome) << chunk;
        p.begin_file();
        while (!p.write_some(7)) {}
        EXPECT_FALSE(p.unsaved());
        Index r(kMinSection, kSections);
        ASSERT_TRUE(r.read({p.file().data, p.file().len}));
        EXPECT_EQ(r.columns(), there.size());
        for (const i32 chunk : there) EXPECT_EQ(r.type_at(place(chunk)), poi::kHome) << chunk;
    }
    Index none(kMinSection, kSections), read(kMinSection, kSections);
    none.begin_file();
    ASSERT_TRUE(none.write_some(5));
    EXPECT_TRUE(read.read({none.file().data, none.file().len}));
    EXPECT_EQ(read.columns(), 0u);
}

TEST(Poi, AFileThatIsNoneIsRefused) {
    const auto reads = [](std::vector<u8> bytes, usize columns) {
        Index p(kMinSection, kSections);
        const bool ok = p.read(bytes);
        EXPECT_EQ(p.columns(), columns);
        return ok;
    };
    EXPECT_FALSE(reads({}, 0));
    constexpr u8 kHigh = proto::gen::kWorldVersion >> 8, kLow = proto::gen::kWorldVersion & 0xFF;
    EXPECT_FALSE(reads({4, kHigh, kLow, 0, 0}, 0));  // another version
    EXPECT_FALSE(reads({3, 0x7F, 0xFF, 0, 0}, 0));   // of a version of the game that is to come
    EXPECT_TRUE(reads({3, kHigh, kLow, 0, 0}, 0));
    EXPECT_TRUE(reads({2, 0, 0}, 0));
    EXPECT_TRUE(reads({1, 0}, 0));
    // As version 1 had it, whose types are 26.3's: one chunk (0, 0), one section (5), one record: place 0x123, type 13 (home),
    // one ticket free
    const u32 record = 0x123 | 13u << 12 | 1u << 17;
    const auto file = [&](u8 section, u32 r) {
        return std::vector<u8>{
            1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, section, 1, static_cast<u8>(r), static_cast<u8>(r >> 8), static_cast<u8>(r >> 16)};
    };
    EXPECT_TRUE(reads(file(5, record), 1));
    EXPECT_TRUE(reads(file(24, record), 0));              // a section the world does not have
    EXPECT_TRUE(reads(file(5, record + (1u << 17)), 0));  // more tickets than a bed has
    EXPECT_TRUE(reads(file(5, 0x123 | 21u << 12), 0));    // a type there is not
    std::vector<u8> cut = file(5, record);
    cut.pop_back();
    EXPECT_FALSE(reads(cut, 0));
    EXPECT_FALSE(reads({1, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F}, 0));  // four thousand million chunks, and none of them there
    std::vector<u8> far = file(5, record);
    far[2] = 0x7F;  // x: 2 130 706 432
    EXPECT_TRUE(reads(far, 0));
}

// 26.4 has the lightning rod ahead of the test instance: in a file of before they are the other way round, and in both the places
// are what they were.
TEST(Poi, AFileOfTwentySixThreeHasItsTypes) {
    const auto type_at = [](std::vector<u8> bytes) {
        Index p(kMinSection, kSections);
        EXPECT_TRUE(p.read(bytes));
        return p.type_at({3, kMinSection * 16 + 5 * 16 + 1, 2});
    };
    // one chunk (0, 0), one section (5), one record: place y 1, z 2, x 3, no ticket free
    const auto file = [](std::vector<u8> head, u32 type) {
        const u32 r = 0x123 | type << 12;
        const u8 rest[] = {
            1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 5, 1, static_cast<u8>(r), static_cast<u8>(r >> 8), static_cast<u8>(r >> 16)};
        head.insert(head.end(), std::begin(rest), std::end(rest));
        return head;
    };
    const u8 lowest = static_cast<u8>(static_cast<i8>(kMinSection));
    const std::vector<u8> now = {3, proto::gen::kWorldVersion >> 8, proto::gen::kWorldVersion & 0xFF, lowest};
    EXPECT_EQ(type_at(file(now, poi::kLightningRod)), poi::kLightningRod);
    EXPECT_EQ(type_at(file(now, poi::kTestInstance)), poi::kTestInstance);
    for (const std::vector<u8>& head :
         {std::vector<u8>{1}, std::vector<u8>{2, lowest}, std::vector<u8>{3, 5023 >> 8, 5023 & 0xFF, lowest}}) {
        EXPECT_EQ(type_at(file(head, 20)), poi::kLightningRod);
        EXPECT_EQ(type_at(file(head, 19)), poi::kTestInstance);
        EXPECT_EQ(type_at(file(head, 13)), poi::kHome);
    }
    // ...and what is written of it again is in the numbers of now.
    Index p(kMinSection, kSections);
    ASSERT_TRUE(p.read(file({1}, 20)));
    base::ByteBuf out;
    p.write(out);
    EXPECT_EQ(std::vector<u8>(out.data, out.data + out.len), file(now, poi::kLightningRod));
}

}  // namespace
