// SPDX-License-Identifier: GPL-3.0-or-later
// Who has a UUID (entity/identity.hpp): Store::find and the index under it, held to a map of the same entities through
// all that makes rows move, slots change hands, and the index fill up, be made anew and be given up.
#include <gtest/gtest.h>

#include <map>
#include <random>
#include <utility>
#include <vector>

#include "entity/store.hpp"

using entity::kNone;
using entity::Store;
using entity::UuidIndex;
namespace et = proto::gen::entity_type;

namespace {

struct Table {
    Store s{8};  // seats 0..7: what is not a player has a slot from 8 up
    Store::Moves mv;
    u32 make(u32 type, const Uuid& id) { return s.create(type, false, id, 0, 0, 0, 0, 0, mv); }
    u32 sit(u32 seat, const Uuid& id) { return s.create(et::kPlayer, true, id, 0, 0, 0, 0, 0, mv, seat); }
    void go(u32 row) { s.destroy(row, mv); }
};

}  // namespace

TEST(EntityIdentity, WhoeverHasTheUuidIsFoundWhereItIsNow) {
    Table t;
    EXPECT_EQ(t.s.find(Uuid{1, 1}), kNone);  // nobody is there at all
    const Uuid pig{0xAAAA, 1}, item{0xAAAA, 2}, arrow{0xAAAA, 3}, steve{0xBBBB, 1}, nought{};
    t.make(et::kPig, pig);
    t.make(et::kItem, item);
    t.make(et::kArrow, arrow);
    EXPECT_EQ(t.s.find(pig), 0u);
    EXPECT_EQ(t.s.find(item), 1u);
    EXPECT_EQ(t.s.find(arrow), 2u);
    EXPECT_EQ(t.s.find(nought), kNone) << "a UUID of noughts is one like any other, and nobody's here";
    // A player takes the first row, and the pig's is another.
    EXPECT_EQ(t.sit(5, steve), 0u);
    EXPECT_EQ(t.s.find(steve), 0u);
    EXPECT_EQ(t.s.find(pig), 3u);
    // One that goes is found no more, and who fills its row is found there.
    t.go(t.s.find(item));
    EXPECT_EQ(t.s.find(item), kNone);
    EXPECT_EQ(t.s.type[t.s.find(pig)], et::kPig);
    EXPECT_EQ(t.s.type[t.s.find(arrow)], et::kArrow);
    t.go(0);
    EXPECT_EQ(t.s.find(steve), kNone);
    EXPECT_EQ(t.s.size(), 2u);
    t.make(et::kCow, nought);
    EXPECT_EQ(t.s.type[t.s.find(nought)], et::kCow);
}

TEST(EntityIdentity, ASlotThatIsAnothersIsNotWhoHadIt) {
    Table t;
    const Uuid zombie{7, 1}, cow{7, 2};
    const u32 slot = t.s.slot[t.make(et::kZombie, zombie)];
    ASSERT_EQ(t.s.slot[t.s.find(zombie)], slot);
    t.go(t.s.by_slot(slot));
    t.s.clock_ms += Store::kRestMs;
    ASSERT_EQ(t.s.slot[t.make(et::kCow, cow)], slot) << "the freed slot is the next one's, when it has rested";
    EXPECT_EQ(t.s.find(zombie), kNone);
    EXPECT_EQ(t.s.find(cow), t.s.by_slot(slot));
    // ...and back again: what left with its chunk comes with it, in the very slot, and the cow's is not the cow's.
    t.go(t.s.by_slot(slot));
    t.s.clock_ms += Store::kRestMs;
    ASSERT_EQ(t.s.slot[t.make(et::kZombie, zombie)], slot);
    EXPECT_EQ(t.s.find(zombie), t.s.by_slot(slot));
    EXPECT_EQ(t.s.find(cow), kNone);
}

// The table itself refuses nobody - who makes an entity asks first (Game::read_entity, Game::summon) -, and with two of one
// UUID in it, it finds one of them for as long as there is one.
TEST(EntityIdentity, OfTwoWithOneUuidOneIsFound) {
    Table t;
    const Uuid both{9, 9};
    t.make(et::kPig, both);
    t.make(et::kPig, both);
    ASSERT_NE(t.s.find(both), kNone);
    t.go(t.s.find(both));
    ASSERT_NE(t.s.find(both), kNone);
    EXPECT_EQ(t.s.uuid[t.s.find(both)], both);
    t.go(t.s.find(both));
    EXPECT_EQ(t.s.find(both), kNone);
}

TEST(EntityIdentity, AnotherUuidIsTheOnlyOneItHas) {
    Table t;
    const Uuid drawn{3, 1}, given{3, 2};
    const u32 row = t.make(et::kPig, drawn);
    t.s.set_uuid(row, given);  // (nobody has asked yet)
    EXPECT_EQ(t.s.find(given), row);
    EXPECT_EQ(t.s.find(drawn), kNone);
    const u32 other = t.make(et::kPig, drawn);
    EXPECT_EQ(t.s.find(drawn), other);
    t.s.set_uuid(other, Uuid{3, 3});  // (and now somebody has)
    EXPECT_EQ(t.s.find(Uuid{3, 3}), other);
    EXPECT_EQ(t.s.find(drawn), kNone);
    EXPECT_EQ(t.s.find(given), row);
}

// Nobody pays for it who does not ask: there is no index before the first question, and none again when so many have been
// made since the last one that it has filled up twice.
TEST(EntityIdentity, TheIndexIsKeptWhileSomebodyAsks) {
    Table t;
    for (u64 i = 0; i < 100; ++i) t.make(et::kItem, Uuid{4, i});
    EXPECT_FALSE(t.s.keeps_uuids());
    EXPECT_EQ(t.s.find(Uuid{4, 42}), 42u);
    EXPECT_TRUE(t.s.keeps_uuids());
    // Items that are made and gone - there are never more than a hundred and one - fill it all the same.
    u64 made = 100;
    const auto come_and_go = [&](u32 times) {
        for (u32 i = 0; i < times; ++i) t.go(t.make(et::kItem, Uuid{4, made++}));
    };
    for (u32 round = 0; round < 40; ++round) {  // asked every hundredth: it stays, however often it is made anew
        come_and_go(100);
        ASSERT_TRUE(t.s.keeps_uuids()) << round;
        ASSERT_EQ(t.s.find(Uuid{4, round}), round);
        ASSERT_EQ(t.s.find(Uuid{4, made - 1}), kNone);
    }
    come_and_go(UuidIndex::kLeast);  // (half of its buckets once and once more, whatever stood in it)
    EXPECT_FALSE(t.s.keeps_uuids());
    EXPECT_EQ(t.s.find(Uuid{4, 99}), 99u);
    EXPECT_TRUE(t.s.keeps_uuids());
}

TEST(EntityIdentity, TheIndexIsAtMostHalfFull) {
    UuidIndex index;
    EXPECT_FALSE(index.kept());
    index.make(nullptr, nullptr, 0);
    ASSERT_EQ(index.buckets(), UuidIndex::kLeast);
    for (u32 i = 0; i < UuidIndex::kLeast / 2; ++i) ASSERT_TRUE(index.add(Uuid{0, i}, i)) << i;
    EXPECT_FALSE(index.add(Uuid{1, 1}, 5));
    // It is found by the UUID and by who has it, and what no slot has is not.
    EXPECT_FALSE(index.asked());
    EXPECT_EQ(index.find(Uuid{0, 77}, [](u32 slot) { return slot == 77; }), 77u);
    EXPECT_EQ(index.find(Uuid{0, 77}, [](u32) { return false; }), UuidIndex::kNoSlot);
    EXPECT_TRUE(index.asked());
    // Four buckets for each there is: a quarter full when it is made.
    std::vector<Uuid> ids;
    std::vector<u32> slots;
    for (u32 i = 0; i <= UuidIndex::kLeast; ++i) ids.push_back(Uuid{2, i}), slots.push_back(i);
    index.make(ids.data(), slots.data(), UuidIndex::kLeast);
    EXPECT_EQ(index.buckets(), 4 * UuidIndex::kLeast);
    EXPECT_FALSE(index.asked());
    index.make(ids.data(), slots.data(), UuidIndex::kLeast + 1);
    EXPECT_EQ(index.buckets(), 8 * UuidIndex::kLeast);
    index.give_up();
    EXPECT_FALSE(index.kept());
}

// Thousands of entities come and go - players among them, so that rows move twice -, by UUIDs that are drawn and by such as
// a command makes up; and whoever is asked for is where the map says, whether many ask or nobody has for a long time.
TEST(EntityIdentity, HoldsWhateverComesAndGoes) {
    std::mt19937_64 rng(20261222);
    Table t;
    std::map<std::pair<u64, u64>, entity::Handle> here;
    std::vector<Uuid> known;
    u32 seats = 0;  // bit: somebody sits there
    u64 count = 0;
    const auto handle_of = [&](const Uuid& id) {
        const auto it = here.find({id.hi, id.lo});
        return it == here.end() ? entity::Handle{0} : it->second;
    };
    const auto look = [&](const Uuid& id) {
        const u32 row = t.s.find(id);
        ASSERT_EQ(row == kNone ? entity::Handle{0} : t.s.handle(row), handle_of(id)) << id.hi << ' ' << id.lo;
        if (row != kNone) {
            ASSERT_EQ(t.s.uuid[row], id);
        }
    };
    for (u32 step = 0; step < 60000; ++step) {
        // They become some thousands, and nearly none, and thousands again.
        const bool growing = step / 12000 % 2 == 0;
        const u32 what = static_cast<u32>(rng() % 100);
        if (what < 2) {
            const u32 seat = static_cast<u32>(rng() % 8);
            if (const u32 row = t.s.by_slot(seat); row != kNone) {
                here.erase({t.s.uuid[row].hi, t.s.uuid[row].lo});
                t.go(row);
                seats &= ~(1u << seat);
            } else {
                const Uuid id{rng(), rng()};
                known.push_back(id);
                here[{id.hi, id.lo}] = t.s.handle(t.sit(seat, id));
                seats |= 1u << seat;
            }
        } else if (what < (growing ? 75 : 25)) {
            // One in four comes back that has been here before (its chunk was unloaded).
            Uuid id = rng() % 4 == 0 && !known.empty() ? known[rng() % known.size()]
                      : rng() % 2                      ? Uuid{rng(), rng()}
                                                       : Uuid{0, ++count};
            if (handle_of(id) != 0) continue;
            known.push_back(id);
            here[{id.hi, id.lo}] = t.s.handle(t.make(rng() % 2 ? et::kItem : et::kPig, id));
        } else if (t.s.size() > t.s.players()) {
            const u32 row = t.s.players() + static_cast<u32>(rng() % (t.s.size() - t.s.players()));
            here.erase({t.s.uuid[row].hi, t.s.uuid[row].lo});
            t.go(row);
        }
        ASSERT_EQ(t.s.size(), here.size());
        // Asked often in the first of three stretches, now and then in the second, never in the third.
        const u32 stretch = step / 5000 % 3;
        if (known.empty() || stretch == 2 || (stretch == 1 && step % 977 != 0)) continue;
        for (u32 i = 0; i < 3; ++i) ASSERT_NO_FATAL_FAILURE(look(known[rng() % known.size()]));
        ASSERT_NO_FATAL_FAILURE(look(Uuid{rng(), rng()}));
    }
    EXPECT_EQ(static_cast<u32>(__builtin_popcount(seats)), t.s.players());
    for (const Uuid& id : known) ASSERT_NO_FATAL_FAILURE(look(id));
}
