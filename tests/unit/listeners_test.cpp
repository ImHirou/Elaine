// SPDX-License-Identifier: GPL-3.0-or-later
// Who listens and what is listened for: server::Listeners (the map of chunks that every step anybody takes is asked of), and the
// generated rows of the game events (gen_events.py) against numbers read in the 26.3 jar by hand.
#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <vector>

#include "server/game_events.hpp"
#include "world/block.hpp"

#include "states.hpp"

#include PROTO_GEN_GAME_EVENTS_HPP
#include PROTO_GEN_ITEMS_HPP

using namespace server;

namespace {

// Who listens near enough to a block that is told of `r` blocks about: gadgets, by their number.
std::vector<u32> heard(Listeners& l, Listeners::Kind kind, i32 x, i32 y, i32 z, i32 r = 16, bool ever = false) {
    std::vector<u32> out;
    l.sections(kind, x, y, z, r, [&](Listeners::Section& s, const i32(&at)[3]) {
        for (u32 i = 0; i < s.n; i += Listeners::kLanes)
            for (u32 near = Listeners::near(s, i, at, ever); near != 0; near &= near - 1)
                out.push_back(s.gadget[i + static_cast<u32>(std::countr_zero(near))]);
        return true;
    });
    std::sort(out.begin(), out.end());
    return out;
}
using Found = std::vector<u32>;
constexpr auto kSensors = Listeners::kSensors;

}  // namespace

TEST(Listeners, AreFoundByTheirChunkAndLeaveIt) {
    Listeners l;
    EXPECT_FALSE(l.any());
    l.remove(kSensors, 7, 0, 0, 0);  // (none was ever there)
    EXPECT_FALSE(l.about(kSensors, -32, -32, 31, 31));
    l.add(kSensors, 7, -1, 64, 17, 8, 64);  // chunk (-1, 1)
    EXPECT_TRUE(l.any());
    EXPECT_EQ(l.count(kSensors), 1u);
    EXPECT_TRUE(l.about(kSensors, -1, 1, -1, 1));
    EXPECT_TRUE(l.about(kSensors, -3, -1, 0, 1));
    EXPECT_FALSE(l.about(kSensors, 0, 1, 3, 1));
    EXPECT_FALSE(l.about(kSensors, -1, 2, -1, 4));
    EXPECT_FALSE(l.about(kSensors, -1, -3, -1, 0));
    EXPECT_FALSE(l.about(Listeners::kShriekers, -1, 1, -1, 1)) << "each kind for itself";
    EXPECT_EQ(heard(l, kSensors, -1, 64, 17), Found{7});
    EXPECT_EQ(heard(l, Listeners::kShriekers, -1, 64, 17), Found{});
    l.remove(kSensors, 8, -1, 64, 17);  // (another's)
    EXPECT_EQ(l.count(kSensors), 1u);
    l.remove(kSensors, 7, -1, 64, 17);
    EXPECT_FALSE(l.any());
    EXPECT_FALSE(l.about(kSensors, -1, 1, -1, 1));
}

TEST(Listeners, TheMapIsFoldedOverTheWorld) {
    Listeners l;
    l.add(kSensors, 1, 64 * 16 * 3 + 5, 0, -64 * 16 * 2 + 5, 8, 64);  // chunk (192, -128): the place of (0, 0)
    EXPECT_TRUE(l.about(kSensors, 192, -128, 192, -128));
    EXPECT_TRUE(l.about(kSensors, 0, 0, 0, 0)) << "folded: a bit says that somebody may be there";
    EXPECT_EQ(heard(l, kSensors, 5, 0, 5), Found{}) << "...and it is another chunk's";
    EXPECT_EQ(heard(l, kSensors, 64 * 16 * 3 + 5, 0, -64 * 16 * 2 + 5), Found{1});
    EXPECT_FALSE(l.about(kSensors, 1, 0, 62, 0));
    EXPECT_TRUE(l.about(kSensors, 63, 63, 64, 64)) << "a look over the edge of the map";
    EXPECT_FALSE(l.about(kSensors, -3, -3, -1, -1));
    EXPECT_TRUE(l.about(kSensors, -3, -3, 0, 0));
    EXPECT_TRUE(l.about(kSensors, -32, -32, 31, 31)) << "all of it: sixty-four each way";
}

// EuclideanGameEventListenerRegistry.getPostableListenerPosition: "distSqr > radius * radius" is too far, from block to block.
TEST(Listeners, HearFromBlockToBlock) {
    Listeners l;
    l.add(kSensors, 1, 0, 0, 0, 8, 64);
    l.add(kSensors, 2, 0, 0, 0 + 20, 16, 256);  // (a calibrated one)
    EXPECT_EQ(heard(l, kSensors, 8, 0, 0), Found{1});
    EXPECT_EQ(heard(l, kSensors, 9, 0, 0), (Found{}));
    EXPECT_EQ(heard(l, kSensors, -8, 0, 0), Found{1});
    EXPECT_EQ(heard(l, kSensors, 5, 6, 1), Found{1});  // 62
    EXPECT_EQ(heard(l, kSensors, 5, -6, 2), Found{});  // 65
    EXPECT_EQ(heard(l, kSensors, 0, 16, 20), Found{2});
    EXPECT_EQ(heard(l, kSensors, 0, 17, 20), Found{});
    EXPECT_EQ(heard(l, kSensors, 0, 0, 8), (Found{1, 2}));
    // Told ten blocks about, which is by sections: one in a section beyond is not asked, though it could hear that far.
    EXPECT_EQ(heard(l, kSensors, 0, -10, 20, 10), Found{2});
    EXPECT_EQ(heard(l, kSensors, 0, -11, 20, 10), Found{});
    EXPECT_EQ(heard(l, kSensors, 0, 15, 20, 10), Found{2});
    l.add(kSensors, 3, INT32_MAX, 0, 0, 8, 64);  // the edge of every int
    EXPECT_EQ(heard(l, kSensors, INT32_MAX, 0, 0), Found{}) << "a place whose surroundings are no ints is nobody's near";
}

// Against the plain question, of a cube of them and of what is told all about it: as one after another is busy, chooses, and
// goes.
TEST(Listeners, AFieldOfThemIsAskedAsEachWouldBe) {
    Listeners l;
    struct One {
        i32 x, y, z, reach;
        bool there = true;
    };
    std::vector<One> all;
    for (i32 x = -5; x < 7; ++x)
        for (i32 y = -7; y < 5; ++y)
            for (i32 z = 10; z < 22; ++z) {
                const u32 id = static_cast<u32>(all.size());
                all.push_back({x, y, z, 64});
                l.add(kSensors, id, x, y, z, 8, 64);
            }
    u32 seed = 1;
    const auto draw = [&](u32 n) { return (seed = seed * 1664525u + 1013904223u) / 65536 % n; };
    for (u32 round = 0; round < 400; ++round) {
        for (u32 k = 0; k < 8; ++k) {
            const u32 id = draw(static_cast<u32>(all.size()));
            One& one = all[id];
            if (one.there && draw(3) == 0) {
                l.remove(kSensors, id, one.x, one.y, one.z);
                one.there = false;
            } else if (!one.there) {
                l.add(kSensors, id, one.x, one.y, one.z, 8, one.reach = 64);
                one.there = true;
            } else {
                one.reach = static_cast<i32>(draw(66)) - 1;
                l.set_reach(kSensors, id, one.x, one.y, one.z, one.reach);
                ASSERT_EQ(l.reach(kSensors, id, one.x, one.y, one.z), one.reach);
            }
        }
        const i32 x = static_cast<i32>(draw(40)) - 20, y = static_cast<i32>(draw(40)) - 20, z = static_cast<i32>(draw(40));
        Found now, ever;
        for (u32 id = 0; id < all.size(); ++id) {
            const One& one = all[id];
            const i32 d2 = (one.x - x) * (one.x - x) + (one.y - y) * (one.y - y) + (one.z - z) * (one.z - z);
            if (one.there && d2 <= one.reach) now.push_back(id);
            if (one.there && d2 <= 64) ever.push_back(id);
        }
        ASSERT_EQ(heard(l, kSensors, x, y, z), now) << round;
        ASSERT_EQ(heard(l, kSensors, x, y, z, 16, true), ever) << round;
    }
}

namespace {

// The mobs of a kind in the columns of chunks that something at a block reaches, `r` blocks about: by their slots.
std::vector<u32> columns(const Listeners& l, Listeners::Kind kind, i32 x, i32 z, i32 r = 16) {
    std::vector<u32> out;
    l.mobs(kind, x, z, r, [&](u32 slot) { return out.push_back(slot), true; });
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace

// DynamicGameEventListener: one that goes about with a mob is listed by its column, each kind for itself, taken out of one and
// put into the next - and whoever fills its place is told of it.
TEST(Listeners, WhoGoesAboutIsListedByItsColumn) {
    constexpr auto kWardens = Listeners::kWardens, kAllays = Listeners::kAllays;
    Listeners l;
    EXPECT_EQ(columns(l, kWardens, 0, 0), Found{});  // (none was ever there)
    const u32 a = l.add_mob(kWardens, 40, 0, 0), b = l.add_mob(kWardens, 41, 0, 0), c = l.add_mob(kWardens, 42, 0, 0);
    const u32 d = l.add_mob(kAllays, 50, -1, 2);
    EXPECT_TRUE(l.any());
    EXPECT_EQ(l.count(kWardens), 3u);
    EXPECT_EQ(l.count(kSensors), 0u);
    EXPECT_EQ(columns(l, kWardens, 8, 8), (Found{40, 41, 42}));
    EXPECT_EQ(columns(l, kWardens, 31, 8), (Found{40, 41, 42})) << "from the next chunk, sixteen blocks about";
    EXPECT_EQ(columns(l, kWardens, 32, 8), Found{}) << "a block further, and nothing of theirs is within sixteen";
    EXPECT_EQ(columns(l, kWardens, 24, 8, 8), Found{});
    EXPECT_EQ(columns(l, kAllays, 8, 8), Found{});
    EXPECT_EQ(columns(l, kAllays, -1, 40), Found{50});
    // The first goes over the border: the last of them has its place now.
    EXPECT_EQ(l.remove_mob(kWardens, 0, 0, a), 42u);
    EXPECT_EQ(c, 2u);
    EXPECT_EQ(l.add_mob(kWardens, 40, 1, 0), 0u);
    EXPECT_EQ(columns(l, kWardens, -8, 8), (Found{41, 42}));
    EXPECT_EQ(columns(l, kWardens, 8, 8), (Found{40, 41, 42}));
    // Sixty-four chunks on it is the same cell of the map, and not the same column.
    EXPECT_EQ(columns(l, kWardens, 64 * 16 + 8, 8), Found{});
    const u32 far = l.add_mob(kWardens, 60, 64, 0);
    EXPECT_EQ(columns(l, kWardens, 64 * 16 + 8, 8), Found{60});
    EXPECT_EQ(columns(l, kWardens, 8, 8), (Found{40, 41, 42}));
    EXPECT_EQ(l.remove_mob(kWardens, 64, 0, far), ~0u) << "it was the last of its cell";
    // One that says no is the last that is asked.
    u32 asked = 0;
    l.mobs(kWardens, 8, 8, 16, [&](u32) { return ++asked, false; });
    EXPECT_EQ(asked, 1u);
    EXPECT_EQ(l.remove_mob(kWardens, 1, 0, 0), ~0u);
    EXPECT_EQ(l.remove_mob(kWardens, 0, 0, b), ~0u);
    EXPECT_EQ(l.remove_mob(kWardens, 0, 0, a), ~0u);
    EXPECT_FALSE(l.about(kWardens, -32, -32, 31, 31));
    EXPECT_TRUE(l.any());
    EXPECT_EQ(l.remove_mob(kAllays, -1, 2, d), ~0u);
    EXPECT_FALSE(l.any());
    // A place beyond every int is near nobody.
    l.add_mob(kWardens, 1, INT32_MAX >> 4, 0);
    EXPECT_EQ(columns(l, kWardens, INT32_MAX, 0), Found{});
}

// EntityPositionSource, and when a listener is moved: where its ears are is looked at as its mob comes into another section -
// what a step up does to them within one is not seen before that.
TEST(Listeners, EarsAreOnRecordWhereTheyWereAsTheMobCameThere) {
    MobEar ear;
    EXPECT_FALSE(ear.heard.now.any() || ear.heard.next.any()) << "as it is made it has heard nothing";
    ear.goes(3, 3);
    EXPECT_EQ(ear.listed, 3);
    ear.goes(3, 4);  // (its eyes are over the border, its feet are not)
    EXPECT_EQ(ear.listed, 3);
    ear.goes(4, 4);
    EXPECT_EQ(ear.listed, 4);
    ear.goes(3, 4);
    EXPECT_EQ(ear.listed, 4);
    EXPECT_EQ(mob_listener(proto::gen::entity_type::kWarden), Listeners::kWardens);
    EXPECT_EQ(mob_listener(proto::gen::entity_type::kAllay), Listeners::kAllays);
    EXPECT_EQ(mob_listener(proto::gen::entity_type::kCow), Listeners::kKinds);
}

// GameEvent (notificationRadius: 16 but for a few), VibrationSystem.VIBRATION_FREQUENCY_FOR_EVENT, and the tags.
TEST(GameEvents, RowsAreTheJars) {
    const auto row = [](u32 event) -> const events::Row& { return events::kRows[event]; };
    EXPECT_EQ(row(events::kStep).radius, 16);
    EXPECT_EQ(row(events::kExplode).frequency, 15);
    EXPECT_EQ(row(events::kBlockPlace).frequency, 13);
    EXPECT_EQ(row(events::kBlockDestroy).frequency, 12);
    EXPECT_EQ(row(events::kStep).frequency, 1);
    EXPECT_EQ(row(events::kStep).flags, events::kVibration | events::kIgnoredSneaking | events::kWardenHears);
    EXPECT_EQ(row(events::kBlockPlace).flags, events::kVibration | events::kWardenHears);
    // What a sensor's click is to a shrieker, and what a sensor does not hear: another one, a jukebox, a shriek.
    EXPECT_EQ(row(events::kSculkSensorTendrilsClicking).flags, events::kShriekerHears | events::kWardenHears);
    // What a warden hears that no sensor does, and what a sensor hears that no warden does (#warden_can_listen, #vibrations).
    EXPECT_EQ(row(events::kShriek).flags, events::kWardenHears);
    EXPECT_EQ(row(events::kFlap).flags, events::kVibration);
    // An allay hears a note block as a vibration (#allay_can_listen), and nothing else so.
    for (u32 e = 0; e < events::kCount; ++e)
        EXPECT_EQ((row(e).flags & events::kAllayHears) != 0, e == events::kNoteBlockPlay) << events::kNames[e];
    // Its other listener is told of a jukebox no further off than that is told at all.
    EXPECT_EQ(kMobListeners[Listeners::kAllays - Listeners::kFirstMob].told_radius, row(events::kJukeboxPlay).radius);
    EXPECT_EQ(row(events::kShriek).flags & events::kVibration, 0);
    EXPECT_EQ(row(events::kJukeboxPlay).flags & events::kVibration, 0);
    for (u32 f = 1; f < 16; ++f) {
        EXPECT_EQ(row(events::kResonance[f]).frequency, f);
        EXPECT_NE(row(events::kResonance[f]).flags & events::kVibration, 0) << f;
    }
}

TEST(GameEvents, WoolMufflesAndStopsAndAmethystAnswers) {
    const auto block = [](const char* name) { return world::block_of(state_of(name)); };
    for (const char* name : {"minecraft:white_wool", "minecraft:black_wool"}) {
        EXPECT_TRUE(base::among(events::kDampens, block(name))) << name;
        EXPECT_TRUE(base::among(events::kOccludes, block(name))) << name;
    }
    EXPECT_TRUE(base::among(events::kDampens, block("minecraft:red_carpet")));
    EXPECT_FALSE(base::among(events::kOccludes, block("minecraft:red_carpet")));
    EXPECT_FALSE(base::among(events::kDampens, block("minecraft:stone")));
    EXPECT_TRUE(base::among(events::kResonates, block("minecraft:amethyst_block")));
    EXPECT_FALSE(base::among(events::kResonates, block("minecraft:budding_amethyst")));
    EXPECT_TRUE(base::among(events::kDampensItem, proto::gen::item::kWhiteWool));
    EXPECT_FALSE(base::among(events::kDampensItem, proto::gen::item::kStone));
}
