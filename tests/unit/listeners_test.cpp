// SPDX-License-Identifier: GPL-3.0-or-later
// Who listens and what is listened for: server::Listeners (the map of chunks that every step anybody takes is asked of), and the
// generated rows of the game events (gen_events.py) against numbers read in the 26.3 jar by hand.
#include <gtest/gtest.h>

#include <vector>

#include "server/game_events.hpp"
#include "world/block.hpp"

#include "states.hpp"

#include PROTO_GEN_GAME_EVENTS_HPP
#include PROTO_GEN_ITEMS_HPP

using namespace server;

namespace {

// The gadgets a look into one column of chunks finds.
std::vector<u32> column(const Listeners& l, i32 cx, i32 cz) {
    std::vector<u32> out;
    for (const Listeners::One& one : l.column(cx, cz)) out.push_back(one.gadget);
    return out;
}
using Found = std::vector<u32>;

}  // namespace

TEST(Listeners, AreFoundByTheirChunkAndLeaveIt) {
    Listeners l;
    EXPECT_FALSE(l.any());
    l.remove(7, 0, 0);  // (none was ever there)
    EXPECT_FALSE(l.about(-32, -32, 31, 31));
    l.add({7, -1, 64, 17, 8, false});  // chunk (-1, 1)
    EXPECT_TRUE(l.any());
    EXPECT_EQ(l.count(), 1u);
    EXPECT_TRUE(l.about(-1, 1, -1, 1));
    EXPECT_TRUE(l.about(-3, -1, 0, 1));
    EXPECT_FALSE(l.about(0, 1, 3, 1));
    EXPECT_FALSE(l.about(-1, 2, -1, 4));
    EXPECT_FALSE(l.about(-1, -3, -1, 0));
    EXPECT_EQ(column(l, -1, 1), Found{7});
    EXPECT_EQ(column(l, 0, 1), Found{});
    l.remove(8, -1, 17);  // (another's)
    EXPECT_EQ(l.count(), 1u);
    l.remove(7, -1, 17);
    EXPECT_FALSE(l.any());
    EXPECT_FALSE(l.about(-1, 1, -1, 1));
}

TEST(Listeners, OfAColumnComeFromBelowAndAsTheyCame) {
    Listeners l;
    l.add({1, 3, 70, 3, 8, false});
    l.add({2, 3, -60, 3, 16, false});
    l.add({3, 4, 65, 3, 8, true});  // (the section of the first)
    l.add({4, 5, -64, 3, 8, false});
    EXPECT_EQ(column(l, 0, 0), (Found{2, 4, 1, 3}));
    l.remove(4, 5, 3);
    EXPECT_EQ(column(l, 0, 0), (Found{2, 1, 3}));
    EXPECT_TRUE(l.about(0, 0, 0, 0));
}

TEST(Listeners, TheMapIsFoldedOverTheWorld) {
    Listeners l;
    l.add({1, 64 * 16 * 3 + 5, 0, -64 * 16 * 2 + 5, 8, false});  // chunk (192, -128): the place of (0, 0)
    EXPECT_TRUE(l.about(192, -128, 192, -128));
    EXPECT_TRUE(l.about(0, 0, 0, 0)) << "folded: whoever finds it asks how far it is";
    EXPECT_FALSE(l.about(1, 0, 62, 0));
    EXPECT_TRUE(l.about(63, 63, 64, 64)) << "a look over the edge of the map";
    EXPECT_FALSE(l.about(-3, -3, -1, -1));
    EXPECT_TRUE(l.about(-3, -3, 0, 0));
    EXPECT_TRUE(l.about(-32, -32, 31, 31)) << "all of it: sixty-four each way";
}

// GameEvent (notificationRadius: 16 but for a few), VibrationSystem.VIBRATION_FREQUENCY_FOR_EVENT, and the tags.
TEST(GameEvents, RowsAreTheJars) {
    const auto row = [](u32 event) -> const events::Row& { return events::kRows[event]; };
    EXPECT_EQ(row(events::kStep).radius, 16);
    EXPECT_EQ(row(events::kExplode).frequency, 15);
    EXPECT_EQ(row(events::kBlockPlace).frequency, 13);
    EXPECT_EQ(row(events::kBlockDestroy).frequency, 12);
    EXPECT_EQ(row(events::kStep).frequency, 1);
    EXPECT_EQ(row(events::kStep).flags, events::kVibration | events::kIgnoredSneaking);
    EXPECT_EQ(row(events::kBlockPlace).flags, events::kVibration);
    // What a sensor's click is to a shrieker, and what a sensor does not hear: another one, a jukebox, a shriek.
    EXPECT_EQ(row(events::kSculkSensorTendrilsClicking).flags, events::kShriekerHears);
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
        EXPECT_TRUE(events::in(events::kDampens, block(name))) << name;
        EXPECT_TRUE(events::in(events::kOccludes, block(name))) << name;
    }
    EXPECT_TRUE(events::in(events::kDampens, block("minecraft:red_carpet")));
    EXPECT_FALSE(events::in(events::kOccludes, block("minecraft:red_carpet")));
    EXPECT_FALSE(events::in(events::kDampens, block("minecraft:stone")));
    EXPECT_TRUE(events::in(events::kResonates, block("minecraft:amethyst_block")));
    EXPECT_FALSE(events::in(events::kResonates, block("minecraft:budding_amethyst")));
    EXPECT_TRUE(events::in(events::kDampensItem, proto::gen::item::kWhiteWool));
    EXPECT_FALSE(events::in(events::kDampensItem, proto::gen::item::kStone));
}
