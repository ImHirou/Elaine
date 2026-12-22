// SPDX-License-Identifier: GPL-3.0-or-later
// Mining: what a tool says of a block, and how long a block takes. The numbers are the game's
// own as players know them - how many ticks a block is held down for - worked out by hand from
// BlockBehaviour.getDestroyProgress and Player.getDestroySpeed in the 26.3 jar.
#include <gtest/gtest.h>

#include <cfloat>
#include <cmath>
#include <vector>

#include "item/components.hpp"
#include "item/stack.hpp"
#include "item/tool.hpp"
#include "server/blocks/mining.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ITEMS_HPP

using item::ItemStack;
namespace it = proto::gen::item;
namespace bl = proto::gen::block;
namespace comp = proto::gen::component;

namespace {

u32 block(u32 state) { return world::block_of(static_cast<world::BlockState>(state)); }

// The ticks a client holds the block down for: it adds a tick's share every tick and is done at one.
i32 ticks(u32 state, const ItemStack& hand, const server::mining::Miner& m = {}) {
    const u32 b = block(state);
    const bool correct = !item::requires_tool(b) || item::correct_for_drops(hand, b);
    const float p = server::mining::destroy_progress(item::destroy_time(b),
                                                     server::mining::destroy_speed(item::mining_speed(hand, b), m), correct);
    // (A share that is 1/150 as a float may be a hair to either side of it: the client's sum is what counts,
    // and it gets there in the same tick.)
    return p <= 0.0f ? -1 : static_cast<i32>(std::ceil(1.0 / static_cast<double>(p) - 1e-4));
}

}  // namespace

TEST(Mining, ABlocksDestroyTimeAndNeedOfATool) {
    EXPECT_EQ(item::destroy_time(block(bl::kStone)), 1.5f);
    EXPECT_EQ(item::destroy_time(block(bl::kObsidian)), 50.0f);
    EXPECT_EQ(item::destroy_time(block(bl::kBedrock)), -1.0f);
    EXPECT_EQ(item::destroy_time(block(bl::kTorch)), 0.0f);
    EXPECT_TRUE(item::requires_tool(block(bl::kStone)));
    EXPECT_TRUE(item::requires_tool(block(bl::kIronOre)));
    EXPECT_FALSE(item::requires_tool(block(bl::kDirt)));
    EXPECT_FALSE(item::requires_tool(block(bl::kOakLog)));
}

TEST(Mining, AToolsRulesInTheirOrder) {
    const ItemStack hand, iron(it::kIronPickaxe, 1), wood(it::kWoodenPickaxe, 1), diamond(it::kDiamondPickaxe, 1);
    const ItemStack sword(it::kIronSword, 1), shears(it::kShears, 1), stick(it::kStick, 1);
    EXPECT_FALSE(item::has_tool(hand));
    EXPECT_FALSE(item::has_tool(stick));
    EXPECT_TRUE(item::has_tool(iron));
    // Nothing in the hand, or no tool: Item.getDestroySpeed is 1, and nothing is the right tool.
    EXPECT_EQ(item::mining_speed(hand, block(bl::kStone)), 1.0f);
    EXPECT_FALSE(item::correct_for_drops(stick, block(bl::kStone)));
    // The speed is the first rule's that has one, the answer about drops the first rule's that
    // gives one: an iron pickaxe is as fast on obsidian as on stone, and not the tool for it.
    EXPECT_EQ(item::mining_speed(iron, block(bl::kStone)), 6.0f);
    EXPECT_TRUE(item::correct_for_drops(iron, block(bl::kStone)));
    EXPECT_EQ(item::mining_speed(iron, block(bl::kObsidian)), 6.0f);
    EXPECT_FALSE(item::correct_for_drops(iron, block(bl::kObsidian)));
    EXPECT_TRUE(item::correct_for_drops(diamond, block(bl::kObsidian)));
    EXPECT_EQ(item::mining_speed(wood, block(bl::kIronOre)), 2.0f);
    EXPECT_FALSE(item::correct_for_drops(wood, block(bl::kIronOre)));
    // What a pickaxe is not for: its default speed, and no word about drops.
    EXPECT_EQ(item::mining_speed(iron, block(bl::kOakLog)), 1.0f);
    EXPECT_FALSE(item::correct_for_drops(iron, block(bl::kOakLog)));
    // A sword: cobweb, bamboo at once, leaves a little faster.
    EXPECT_EQ(item::mining_speed(sword, block(bl::kCobweb)), 15.0f);
    EXPECT_TRUE(item::correct_for_drops(sword, block(bl::kCobweb)));
    EXPECT_EQ(item::mining_speed(sword, block(bl::kBamboo)), FLT_MAX);
    EXPECT_EQ(item::mining_speed(sword, block(bl::kOakLeaves)), 1.5f);
    EXPECT_EQ(item::mining_speed(shears, block(bl::kOakLeaves)), 15.0f);
    EXPECT_EQ(item::mining_speed(shears, block(bl::kWhiteWool)), 5.0f);
    EXPECT_EQ(item::mining_speed(shears, block(bl::kVine)), 2.0f);

    // Item.canDestroyBlock: a weapon breaks nothing for who breaks blocks at once; the debug stick for nobody.
    EXPECT_TRUE(item::can_destroy_block(hand, true));
    EXPECT_TRUE(item::can_destroy_block(iron, true));
    EXPECT_FALSE(item::can_destroy_block(sword, true));
    EXPECT_TRUE(item::can_destroy_block(sword, false));
    EXPECT_FALSE(item::can_destroy_block(ItemStack(it::kTrident, 1), true));
    EXPECT_FALSE(item::can_destroy_block(ItemStack(it::kDebugStick, 1), false));

    // Item.mineBlock: a tool wears by its damage_per_block - but not on what breaks at once;
    // ShearsItem.mineBlock: on anything but fire.
    EXPECT_EQ(item::mining_wear(iron, block(bl::kStone)), 1u);
    EXPECT_EQ(item::mining_wear(iron, block(bl::kTorch)), 0u);
    EXPECT_EQ(item::mining_wear(sword, block(bl::kStone)), 2u);
    EXPECT_EQ(item::mining_wear(stick, block(bl::kStone)), 0u);
    EXPECT_EQ(item::mining_wear(shears, block(bl::kTorch)), 1u);
    EXPECT_EQ(item::mining_wear(shears, block(bl::kFire)), 0u);

    // A patch that takes the component away leaves a stick of iron.
    item::PatchBuilder b;
    b.remove(comp::kTool);
    item::PatchId bare = 0;
    ASSERT_EQ(b.build(bare), item::Verdict::kOk);
    const ItemStack blunt(it::kIronPickaxe, 1, bare);
    EXPECT_FALSE(item::has_tool(blunt));
    EXPECT_EQ(item::mining_speed(blunt, block(bl::kStone)), 1.0f);
    EXPECT_FALSE(item::correct_for_drops(blunt, block(bl::kStone)));
    EXPECT_EQ(item::mining_wear(blunt, block(bl::kStone)), 0u);
    item::patches().retain(bare);
    const ItemStack soft(it::kIronSword, 1, bare);
    EXPECT_TRUE(item::can_destroy_block(soft, true));
}

// EnchantmentHelper.processDurabilityChange: unbreaking lets a point of wear off at level / (level + 1) -
// armour at (2 + 2 (level - 1)) / (10 + 5 (level - 1)) - a draw a point, and none without it.
TEST(Mining, UnbreakingLetsSomeWearOff) {
    struct Draws {
        std::vector<float> floats;
        usize at = 0;
    };
    const auto next = [](void* user) {
        Draws& d = *static_cast<Draws*>(user);
        EXPECT_LT(d.at, d.floats.size()) << "a draw nobody expected";
        return d.at < d.floats.size() ? d.floats[d.at++] : 0.0f;
    };
    const auto wear = [&](const ItemStack& stack, i32 amount, std::vector<float> floats) {
        Draws d{std::move(floats)};
        const i32 got = item::wear_after_enchantments(stack, amount, next, &d);
        EXPECT_EQ(d.at, d.floats.size()) << "draws that were not made";
        return got;
    };
    const auto enchanted = [](u32 what, u32 enchantment, u32 level) {
        const u8 value[3] = {1, static_cast<u8>(enchantment), static_cast<u8>(level)};
        item::PatchBuilder b;
        b.set(comp::kEnchantments, value);
        item::PatchId id = 0;
        EXPECT_EQ(b.build(id), item::Verdict::kOk);
        return ItemStack(what, 1, id);
    };
    namespace ench = proto::gen::reg::enchantment;
    EXPECT_EQ(wear(ItemStack(it::kIronPickaxe, 1), 2, {}), 2);
    EXPECT_EQ(wear(enchanted(it::kIronPickaxe, ench::kSilkTouch, 1), 1, {}), 1);
    const ItemStack lasting = enchanted(it::kIronPickaxe, ench::kUnbreaking, 3);  // three in four
    EXPECT_EQ(wear(lasting, 1, {0.74f}), 0);
    EXPECT_EQ(wear(lasting, 1, {0.76f}), 1);
    EXPECT_EQ(wear(lasting, 2, {0.1f, 0.9f}), 1);
    EXPECT_EQ(wear(enchanted(it::kIronPickaxe, ench::kUnbreaking, 1), 1, {0.49f}), 0);  // one in two
    EXPECT_EQ(wear(enchanted(it::kIronPickaxe, ench::kUnbreaking, 1), 1, {0.51f}), 1);
    const ItemStack plate = enchanted(it::kIronChestplate, ench::kUnbreaking, 1);  // two in ten
    EXPECT_EQ(wear(plate, 1, {0.19f}), 0);
    EXPECT_EQ(wear(plate, 1, {0.21f}), 1);
    EXPECT_EQ(wear(enchanted(it::kIronChestplate, ench::kUnbreaking, 3), 1, {0.29f}), 0);  // six in twenty
    EXPECT_EQ(wear(enchanted(it::kIronChestplate, ench::kUnbreaking, 3), 1, {0.31f}), 1);
    // Of more than a hundred and twenty-eight points one draw for them all (RemoveBinomial.process: nextGaussian). 0.75 and 0.5
    // are the point (0.5, 0) of a circle, which is 1.66511 of the normal distribution: of two hundred a hundred and fifty are
    // let off and 1.66511 * sqrt(200 * 3/4 * 1/4) = 10.2 more, or as many less. The middle of the circle, and what lies outside
    // it, is drawn again.
    EXPECT_EQ(wear(lasting, 200, {0.75f, 0.5f}), 40);
    EXPECT_EQ(wear(lasting, 200, {0.5f, 0.5f, 0.0f, 0.0f, 0.25f, 0.5f}), 60);
    EXPECT_EQ(wear(lasting, 128, std::vector<float>(128, 0.9f)), 128);
    // ...but a draw a point where fewer than twenty are let off, or are left: a hundred and twenty-nine at ten in eleven.
    EXPECT_EQ(wear(enchanted(it::kIronPickaxe, ench::kUnbreaking, 10), 129, std::vector<float>(129, 0.9f)), 0);
    // The most that an arrow's tag wears off a shield (2^31 of damage, by four): 2^29 as a float, 402669890 let off - which as
    // a float are two fewer.
    EXPECT_EQ(wear(lasting, 536870911, {0.75f, 0.5f}), 536870912 - 402669888);
}

TEST(Mining, HowLongABlockTakes) {
    const ItemStack hand, iron(it::kIronPickaxe, 1), diamond(it::kDiamondPickaxe, 1), shovel(it::kIronShovel, 1);
    // By hand: stone 7.5 s and nothing for it, dirt 0.75 s, a log 3 s.
    EXPECT_EQ(ticks(bl::kStone, hand), 150);
    EXPECT_EQ(ticks(bl::kDirt, hand), 15);
    EXPECT_EQ(ticks(bl::kOakLog, hand), 60);
    // With the tool: stone 0.4 s by an iron pickaxe, obsidian 9.4 s by a diamond one - and
    // 41.7 s by an iron one, which is fast and wrong.
    EXPECT_EQ(ticks(bl::kStone, iron), 8);
    EXPECT_EQ(ticks(bl::kObsidian, diamond), 188);
    EXPECT_EQ(ticks(bl::kObsidian, iron), 834);
    EXPECT_EQ(ticks(bl::kDirt, shovel), 3);
    // What breaks at once, and what never does.
    EXPECT_EQ(server::mining::destroy_progress(0.0f, 1.0f, true), INFINITY);
    EXPECT_EQ(ticks(bl::kBedrock, diamond), -1);
    // Off the ground a fifth, with the eyes under water a fifth again; efficiency V adds 26 to a
    // tool that is for the block and nothing to a hand.
    server::mining::Miner m;
    m.on_ground = false;
    EXPECT_EQ(ticks(bl::kStone, iron, m), 38);
    m.eyes_in_water = true;
    EXPECT_EQ(ticks(bl::kStone, iron, m), 188);
    m = {};
    m.mining_efficiency = 26.0;
    EXPECT_EQ(ticks(bl::kStone, iron, m), 2);
    EXPECT_EQ(ticks(bl::kStone, hand, m), 150);
    m = {};
    m.block_break_speed = 2.0;
    EXPECT_EQ(ticks(bl::kStone, hand, m), 75);
    // Haste (or conduit power) is a fifth more a level - after efficiency, which it multiplies -
    // and mining fatigue leaves "(float) Math.pow(0.3, level)" of it: both, where it has both.
    m = {};
    m.dig_speed = 4;
    EXPECT_EQ(ticks(bl::kStone, hand, m), 75);
    EXPECT_EQ(server::mining::destroy_speed(6.0f, m), 12.0f);
    m.mining_efficiency = 26.0;
    EXPECT_EQ(server::mining::destroy_speed(6.0f, m), 64.0f);
    m = {};
    m.fatigue = 0;
    EXPECT_EQ(server::mining::destroy_speed(1.0f, m), 0.3f);
    EXPECT_EQ(ticks(bl::kOakLog, hand, m), 200);
    m.fatigue = 3;
    EXPECT_EQ(server::mining::destroy_speed(1.0f, m), 0.0081f);  // (1.21 had a table here, and 8.1E-4 in it)
    m.dig_speed = 1;
    EXPECT_EQ(server::mining::destroy_speed(1.0f, m), 1.4f * 0.0081f);
    m.fatigue = 255;
    EXPECT_EQ(server::mining::destroy_speed(1.0f, m), 0.0f);  // 0.3^256 is no float any more: the block never gives
}
