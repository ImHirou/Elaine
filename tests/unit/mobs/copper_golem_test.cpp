// SPDX-License-Identifier: GPL-3.0-or-later
// What of a copper golem needs no game: what it takes out of a chest and how it puts it into one (server/mobs/transport.hpp:
// TransportItemsBetweenContainers of the 26.3 jar), the chest that each block of copper becomes under it, what it sounds like,
// and its brain's rows. What it does in a game is the scenarios' (tests/integration/scenarios/copper_golem.py).
#include "server/mobs/transport.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "item/components.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP
#include PROTO_GEN_STEPS_HPP

using item::ItemStack;
namespace transport = server::transport;
namespace comp = proto::gen::component;
namespace entity_type = proto::gen::entity_type;
namespace it = proto::gen::item;
namespace mobs = proto::gen::mobs;
namespace steps = proto::gen::steps;

namespace {

ItemStack named(u32 item, u32 count) {
    const std::vector<u8> name{8, 0, 1, 'A'};
    item::PatchBuilder b;
    b.set(comp::kCustomName, {name.data(), name.size()});
    item::PatchId id = 0;
    EXPECT_EQ(b.build(id), item::Verdict::kOk);
    return ItemStack(item, count, id);
}

// A container of three slots.
struct Three {
    ItemStack slots[3];
    auto at() {
        return [this](u32 i) -> ItemStack& { return slots[i]; };
    }
};

std::string_view sound(u32 id) { return proto::gen::static_registry::kSoundEventNames[id]; }

}  // namespace

TEST(CopperGolem, TakesSixteenOfTheFirstStackThereIs) {
    Three chest{{{}, ItemStack(it::kStone, 20), ItemStack(it::kDirt, 64)}};
    EXPECT_TRUE(transport::has_any(3, chest.at()));
    ItemStack got = transport::pick_up(3, chest.at());
    EXPECT_EQ(got.item(), it::kStone);
    EXPECT_EQ(got.count(), 16u);
    EXPECT_EQ(chest.slots[1].count(), 4u);
    got = transport::pick_up(3, chest.at());  // what is left of it, and no other with it
    EXPECT_EQ(got.count(), 4u);
    EXPECT_TRUE(chest.slots[1].empty());
    got = transport::pick_up(3, chest.at());
    EXPECT_EQ(got.item(), it::kDirt);
    EXPECT_EQ(chest.slots[2].count(), 48u);

    Three none;
    EXPECT_FALSE(transport::has_any(3, none.at()));
    EXPECT_TRUE(transport::pick_up(3, none.at()).empty());
}

TEST(CopperGolem, LeavesItWhereSomeOfItIsOrNothing) {
    const ItemStack stone(it::kStone, 5);
    Three empty, other{{ItemStack(it::kDirt, 1), {}, {}}},
        full{{ItemStack(it::kDirt, 1), ItemStack(it::kStone, 64), ItemStack(it::kDirt, 1)}};
    EXPECT_TRUE(transport::takes(3, empty.at(), stone));
    EXPECT_FALSE(transport::takes(3, other.at(), stone));  // (though there is room)
    EXPECT_TRUE(transport::takes(3, full.at(), stone));    // (though there is none)
    Three with_name{{named(it::kStone, 1), {}, {}}};
    EXPECT_TRUE(transport::takes(3, with_name.at(), stone));  // isSameItem: whatever is on it
}

TEST(CopperGolem, PutsItOntoWhatThereIsAndIntoTheFirstEmptySlot) {
    Three chest{{ItemStack(it::kStone, 60), {}, ItemStack(it::kStone, 1)}};
    EXPECT_TRUE(transport::put_down(3, chest.at(), ItemStack(it::kStone, 16)).empty());
    EXPECT_EQ(chest.slots[0].count(), 64u);
    EXPECT_EQ(chest.slots[1].count(), 12u);  // (before the stack behind it is looked at)
    EXPECT_EQ(chest.slots[2].count(), 1u);

    // No room for all of it: the rest stays in the hand.
    Three close{{ItemStack(it::kStone, 60), ItemStack(it::kDirt, 1), ItemStack(it::kStone, 63)}};
    const ItemStack left = transport::put_down(3, close.at(), ItemStack(it::kStone, 16));
    EXPECT_EQ(left.item(), it::kStone);
    EXPECT_EQ(left.count(), 11u);
    EXPECT_EQ(close.slots[2].count(), 64u);

    // What is not the same to the last component is beside it.
    Three with_name{{named(it::kStone, 1), {}, {}}};
    EXPECT_TRUE(transport::put_down(3, with_name.at(), ItemStack(it::kStone, 2)).empty());
    EXPECT_EQ(with_name.slots[0].count(), 1u);
    EXPECT_EQ(with_name.slots[1].count(), 2u);

    // Exactly as much as there is room for: nothing is left, and no slot more is taken.
    Three just{{ItemStack(it::kStone, 48), {}, {}}};
    EXPECT_TRUE(transport::put_down(3, just.at(), ItemStack(it::kStone, 16)).empty());
    EXPECT_EQ(just.slots[0].count(), 64u);
    EXPECT_TRUE(just.slots[1].empty());

    // A hand that a command gave more than a stack of it: what is over a stack is gone (setItem: limitSize).
    Three none;
    EXPECT_TRUE(transport::put_down(3, none.at(), ItemStack(it::kStone, 99)).empty());
    EXPECT_EQ(none.slots[0].count(), 64u);
}

// CopperChestBlock.COPPER_TO_COPPER_CHEST_MAPPING and CarvedPumpkinBlock.getWeatherStateFromPattern, by name.
TEST(CopperGolem, IsAsGreenAsWhatItIsBuiltOf) {
    constexpr struct {
        std::string_view copper, chest;
        u32 weather;
    } kSays[] = {
        {"minecraft:copper_block", "minecraft:copper_chest", 0},
        {"minecraft:exposed_copper", "minecraft:exposed_copper_chest", 1},
        {"minecraft:weathered_copper", "minecraft:weathered_copper_chest", 2},
        {"minecraft:oxidized_copper", "minecraft:oxidized_copper_chest", 3},
        {"minecraft:waxed_copper_block", "minecraft:waxed_copper_chest", 0},
        {"minecraft:waxed_exposed_copper", "minecraft:waxed_exposed_copper_chest", 1},
        {"minecraft:waxed_weathered_copper", "minecraft:waxed_weathered_copper_chest", 2},
        {"minecraft:waxed_oxidized_copper", "minecraft:waxed_oxidized_copper_chest", 3},
    };
    ASSERT_EQ(std::size(mobs::copper_golem::kBuilt), std::size(kSays));
    for (usize i = 0; i < std::size(kSays); ++i) {
        const auto& built = mobs::copper_golem::kBuilt[i];
        EXPECT_EQ(world::block_name(built.copper), kSays[i].copper);
        EXPECT_EQ(world::block_name(built.chest), kSays[i].chest);
        EXPECT_EQ(built.weather, kSays[i].weather) << kSays[i].copper;
    }
}

// CopperGolemOxidationLevels: one that is exposed sounds as one that is new.
TEST(CopperGolem, SoundsByHowGreenItIs) {
    const std::string_view of[4] = {"copper_golem", "copper_golem", "copper_golem_weathered", "copper_golem_oxidized"};
    for (u32 i = 0; i < 4; ++i) {
        const std::string before = "minecraft:entity." + std::string(of[i]);
        EXPECT_EQ(sound(mobs::copper_golem::kHurtSound[i]), before + ".hurt");
        EXPECT_EQ(sound(mobs::copper_golem::kDeathSound[i]), before + ".death");
        EXPECT_EQ(sound(steps::kCopperGolem[i]), before + ".step");
    }
    const steps::Row& row = steps::kRows[entity_type::kCopperGolem];
    EXPECT_EQ(row.how, steps::kSound);
    EXPECT_EQ(row.when, steps::kGreen);
    EXPECT_EQ(row.volume, 1.0f);
}

// Its brain, as a mind is made of it: what it goes about by, and that nothing of it is asked while it waits.
TEST(CopperGolem, ItsBrainCarriesUnlessItWaits) {
    const u32 mob = mobs::kMobOf[entity_type::kCopperGolem];
    ASSERT_NE(mob, u32{mobs::kNoMob});
    ASSERT_NE(mobs::kMobs[mob].brain, u32{mobs::kNoBrain});
    const mobs::Brain& brain = mobs::kBrains[mobs::kMobs[mob].brain];
    u32 found = 0;
    for (const mobs::BehaviorRow& row : mobs::kBehaviorRows) {
        if (row.kind != mobs::kBehaviorTransportItemsBetweenContainers) continue;
        ++found;
        EXPECT_EQ(row.f[0], 1.0f);
        EXPECT_EQ(row.n[0], 32);
        EXPECT_EQ(row.n[1], 8);
        EXPECT_TRUE(row.bits & mobs::kRowNoTimeout);
    }
    EXPECT_EQ(found, 1u);
    for (const u32 memory : {u32{mobs::kMemoryVisitedBlockPositions}, u32{mobs::kMemoryUnreachableTransportBlockPositions},
                             u32{mobs::kMemoryTransportItemsCooldownTicks}, u32{mobs::kMemoryIsPanicking}})
        EXPECT_NE(brain.slot_of[memory], mobs::kNoSlot) << memory;
    // How long it waits is no part of its tag (MemoryModuleType: no codec) - one that is read is off at once.
    EXPECT_EQ(
        std::count(std::begin(mobs::kSavedMemories), std::end(mobs::kSavedMemories), mobs::kMemoryTransportItemsCooldownTicks),
        0);
    EXPECT_EQ(std::count(std::begin(mobs::kSavedMemories), std::end(mobs::kSavedMemories), mobs::kMemoryVisitedBlockPositions),
              1);
}
