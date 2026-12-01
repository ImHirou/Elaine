// SPDX-License-Identifier: GPL-3.0-or-later
// What blocks drop: the jar's loot tables, run with draws a test writes down. What a table should
// give for which tool is the table's own text in data/minecraft/loot_table/blocks - read there,
// not asked of the code under test.
#include <gtest/gtest.h>

#include <initializer_list>
#include <string_view>
#include <vector>

#include "item/components.hpp"
#include "item/stack.hpp"
#include "proto/varint.hpp"
#include "server/loot.hpp"
#include "states.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ITEMS_HPP

using item::ItemStack;
using server::loot::Drop;
namespace it = proto::gen::item;
namespace comp = proto::gen::component;
namespace ench = proto::gen::reg::enchantment;

namespace {

// The draws of one run, in the order they are asked for: a test that says three and is asked for
// four has read the table wrong - and so has one that is asked for two.
struct World {
    std::vector<float> floats;
    std::vector<u32> ints;  // what nextInt(bound) answers; checked against the bound
    world::BlockState above = world::kAir, below = world::kAir;
    usize float_at = 0, int_at = 0;
    std::vector<u32> bounds;
};

float next_float(void* user) {
    World& w = *static_cast<World*>(user);
    if (w.float_at >= w.floats.size()) {
        ADD_FAILURE() << "a float draw nobody expected, number " << w.float_at + 1;
        return 0.0f;
    }
    return w.floats[w.float_at++];
}
u32 next_int(void* user, u32 bound) {
    World& w = *static_cast<World*>(user);
    w.bounds.push_back(bound);
    if (w.int_at >= w.ints.size()) {
        ADD_FAILURE() << "an int draw nobody expected, below " << bound;
        return 0;
    }
    EXPECT_LT(w.ints[w.int_at], bound);
    return w.ints[w.int_at++];
}
world::BlockState block_above(void* user, i32 dy) {
    const World& w = *static_cast<World*>(user);
    return dy > 0 ? w.above : w.below;
}

struct Got {
    std::vector<std::pair<u32, i32>> drops;  // (item, count), the ones of a count below one left out
    bool named = false;
    bool operator==(const std::vector<std::pair<u32, i32>>& want) const { return drops == want; }
};

Got loot(std::string_view state, const ItemStack& tool, World w = {}, bool entity = true) {
    const server::loot::Context ctx{state_of(state), &tool, entity, &w, block_above, next_float, next_int};
    Drop out[server::loot::kMaxDrops];
    const u32 n = server::loot::block_loot(ctx, out);
    Got got;
    for (u32 i = 0; i < n; ++i) {
        if (out[i].count > 0) got.drops.emplace_back(out[i].item, out[i].count);
        got.named |= out[i].named;
    }
    EXPECT_EQ(w.float_at, w.floats.size()) << state << ": float draws that were not made";
    EXPECT_EQ(w.int_at, w.ints.size()) << state << ": int draws that were not made";
    return got;
}

// ItemEnchantments as a patch holds them: the count, then (enchantment, level) by enchantment.
ItemStack enchanted(u32 item, std::initializer_list<std::pair<u32, u32>> levels) {
    u8 buf[64];
    u8* p = proto::put_varint(buf, static_cast<u32>(levels.size()));
    for (const auto& [id, level] : levels) p = proto::put_varint(proto::put_varint(p, id), level);
    item::PatchBuilder b;
    b.set(comp::kEnchantments, {buf, static_cast<usize>(p - buf)});
    item::PatchId id = 0;
    EXPECT_EQ(b.build(id), item::Verdict::kOk);
    return ItemStack(item, 1, id);
}

using Drops = std::vector<std::pair<u32, i32>>;

}  // namespace

TEST(Loot, TheToolDecidesWhatABlockGives) {
    const ItemStack hand, pick(it::kIronPickaxe, 1), shears(it::kShears, 1);
    const ItemStack silk = enchanted(it::kIronPickaxe, {{ench::kSilkTouch, 1}});
    EXPECT_EQ(silk.enchantment_level(ench::kSilkTouch), 1u);
    EXPECT_EQ(silk.enchantment_level(ench::kFortune), 0u);
    EXPECT_EQ(pick.enchantment_level(ench::kSilkTouch), 0u);
    // Stone: itself to silk touch, cobblestone to anything else. (Whether it drops at all is
    // Player.hasCorrectToolForDrops, asked before the table.)
    EXPECT_EQ(loot("minecraft:stone", pick), (Drops{{it::kCobblestone, 1}}));
    EXPECT_EQ(loot("minecraft:stone", hand), (Drops{{it::kCobblestone, 1}}));
    EXPECT_EQ(loot("minecraft:stone", silk), (Drops{{it::kStone, 1}}));
    // Glass: to silk touch alone.
    EXPECT_EQ(loot("minecraft:glass", pick), Drops{});
    EXPECT_EQ(loot("minecraft:glass", silk), (Drops{{it::kGlass, 1}}));
    // What has no table, or one without pools.
    EXPECT_EQ(loot("minecraft:air", pick), Drops{});
    EXPECT_EQ(loot("minecraft:bedrock", pick), Drops{});
    EXPECT_EQ(loot("minecraft:spawner", silk), Drops{});
    // A plain block: itself, no draw.
    EXPECT_EQ(loot("minecraft:dirt", hand), (Drops{{it::kDirt, 1}}));
    EXPECT_EQ(loot("minecraft:grass_block", hand), (Drops{{it::kDirt, 1}}));
    EXPECT_EQ(loot("minecraft:grass_block", silk), (Drops{{it::kGrassBlock, 1}}));

    // Leaves: themselves to shears or silk touch, and then nothing else is rolled. To a hand,
    // three draws - a sapling at one in twenty, sticks (one or two) at one in fifty, an apple at
    // one in two hundred.
    EXPECT_EQ(loot("minecraft:oak_leaves", shears), (Drops{{it::kOakLeaves, 1}}));
    EXPECT_EQ(loot("minecraft:oak_leaves", silk), (Drops{{it::kOakLeaves, 1}}));
    EXPECT_EQ(loot("minecraft:oak_leaves", hand, {{0.9f, 0.9f, 0.9f}, {}}), Drops{});
    EXPECT_EQ(loot("minecraft:oak_leaves", hand, {{0.049f, 0.019f, 0.0049f}, {1}}),
              (Drops{{it::kOakSapling, 1}, {it::kStick, 2}, {it::kApple, 1}}));
    EXPECT_EQ(loot("minecraft:oak_leaves", hand, {{0.051f, 0.021f, 0.0051f}, {}}), Drops{});
    // ...and fortune moves the chances along their table: a sapling at one in ten with fortune III.
    const ItemStack lucky = enchanted(it::kIronPickaxe, {{ench::kFortune, 3}});
    EXPECT_EQ(loot("minecraft:oak_leaves", lucky, {{0.099f, 0.9f, 0.9f}, {}}), (Drops{{it::kOakSapling, 1}}));
    // (A level past the end of the table is its last chance.)
    const ItemStack luckier = enchanted(it::kIronPickaxe, {{ench::kFortune, 9}});
    EXPECT_EQ(loot("minecraft:oak_leaves", luckier, {{0.099f, 0.099f, 0.0249f}, {0}}),
              (Drops{{it::kOakSapling, 1}, {it::kStick, 1}, {it::kApple, 1}}));
}

TEST(Loot, FortuneCountsAndRanges) {
    const ItemStack pick(it::kIronPickaxe, 1);
    const ItemStack silk = enchanted(it::kIronPickaxe, {{ench::kSilkTouch, 1}});
    const ItemStack lucky = enchanted(it::kIronPickaxe, {{ench::kFortune, 3}});
    // An ore (ApplyBonusCount.OreDrops): one without fortune and no draw; with fortune III a draw
    // below five, less one, and that many more times the count.
    EXPECT_EQ(loot("minecraft:diamond_ore", pick), (Drops{{it::kDiamond, 1}}));
    EXPECT_EQ(loot("minecraft:diamond_ore", silk), (Drops{{it::kDiamondOre, 1}}));
    EXPECT_EQ(loot("minecraft:diamond_ore", lucky, {{}, {0}}), (Drops{{it::kDiamond, 1}}));
    EXPECT_EQ(loot("minecraft:diamond_ore", lucky, {{}, {1}}), (Drops{{it::kDiamond, 1}}));
    EXPECT_EQ(loot("minecraft:diamond_ore", lucky, {{}, {4}}), (Drops{{it::kDiamond, 4}}));
    // Gravel: flint at one in ten, at every time with fortune III.
    EXPECT_EQ(loot("minecraft:gravel", pick, {{0.5f}, {}}), (Drops{{it::kGravel, 1}}));
    EXPECT_EQ(loot("minecraft:gravel", pick, {{0.09f}, {}}), (Drops{{it::kFlint, 1}}));
    EXPECT_EQ(loot("minecraft:gravel", lucky, {{0.999f}, {}}), (Drops{{it::kFlint, 1}}));
    EXPECT_EQ(loot("minecraft:gravel", silk), (Drops{{it::kGravel, 1}}));
    // Glowstone: two to four dust, fortune adds up to its level (a draw even without it:
    // UniformBonusCount), four at most.
    {
        World w{{}, {2, 0}};
        EXPECT_EQ(loot("minecraft:glowstone", pick, w), (Drops{{it::kGlowstoneDust, 4}}));
        World lucky_draws{{}, {1, 3}};
        EXPECT_EQ(loot("minecraft:glowstone", lucky, lucky_draws), (Drops{{it::kGlowstoneDust, 4}}));  // 3 + 3, cut to 4
        EXPECT_EQ(loot("minecraft:glowstone", silk), (Drops{{it::kGlowstone, 1}}));
    }
    // A mushroom block: from six too few to two, and nothing below one.
    EXPECT_EQ(loot("minecraft:brown_mushroom_block", pick, {{}, {0}}), Drops{});
    EXPECT_EQ(loot("minecraft:brown_mushroom_block", pick, {{}, {6}}), Drops{});
    EXPECT_EQ(loot("minecraft:brown_mushroom_block", pick, {{}, {8}}), (Drops{{it::kBrownMushroom, 2}}));
    // Wheat: seeds while it grows; grown, the wheat, a seed, and three more draws at four in seven for seeds.
    EXPECT_EQ(loot("minecraft:wheat[age=3]", pick), (Drops{{it::kWheatSeeds, 1}}));
    EXPECT_EQ(loot("minecraft:wheat[age=7]", pick, {{0.1f, 0.9f, 0.5f}, {}}), (Drops{{it::kWheat, 1}, {it::kWheatSeeds, 3}}));
    EXPECT_EQ(loot("minecraft:wheat[age=7]", lucky, {{0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f}, {}}),
              (Drops{{it::kWheat, 1}, {it::kWheatSeeds, 1}}));
}

TEST(Loot, WhatAStateSaysAndWhatIsAround) {
    const ItemStack hand, shears(it::kShears, 1);
    const ItemStack silk = enchanted(it::kIronPickaxe, {{ench::kSilkTouch, 1}});
    // A slab: two for the double one. Petals: one for each.
    EXPECT_EQ(loot("minecraft:stone_slab[type=bottom]", hand), (Drops{{it::kStoneSlab, 1}}));
    EXPECT_EQ(loot("minecraft:stone_slab[type=double]", hand), (Drops{{it::kStoneSlab, 2}}));
    EXPECT_EQ(loot("minecraft:pink_petals[flower_amount=3]", hand), (Drops{{it::kPinkPetals, 3}}));
    // Snow: a snowball a layer to whoever broke it - somebody has to have - and to silk touch the layers themselves.
    EXPECT_EQ(loot("minecraft:snow[layers=3]", hand), (Drops{{it::kSnowball, 3}}));
    EXPECT_EQ(loot("minecraft:snow[layers=3]", hand, {}, false), Drops{});
    EXPECT_EQ(loot("minecraft:snow[layers=3]", silk), (Drops{{it::kSnow, 3}}));
    EXPECT_EQ(loot("minecraft:snow[layers=8]", silk), (Drops{{it::kSnowBlock, 1}}));
    // Tall grass: a half drops if the other half is there (LocationCheck) - seeds at one in eight, two short grass to shears.
    World whole;
    whole.above = state_of("minecraft:tall_grass[half=upper]");
    EXPECT_EQ(loot("minecraft:tall_grass[half=lower]", shears, whole), (Drops{{it::kShortGrass, 2}}));
    whole.floats = {0.1f};
    EXPECT_EQ(loot("minecraft:tall_grass[half=lower]", hand, whole), (Drops{{it::kWheatSeeds, 1}}));
    EXPECT_EQ(loot("minecraft:tall_grass[half=lower]", shears), Drops{});  // nothing above it
    World other;
    other.above = state_of("minecraft:large_fern[half=upper]");
    EXPECT_EQ(loot("minecraft:tall_grass[half=lower]", shears, other), Drops{});
    World upper;
    upper.below = state_of("minecraft:tall_grass[half=lower]");
    EXPECT_EQ(loot("minecraft:tall_grass[half=upper]", shears, upper), (Drops{{it::kShortGrass, 2}}));
    // A chest drops as itself, with its block entity's name; a stone does not ask for one.
    const Got chest = loot("minecraft:chest", hand);
    EXPECT_EQ(chest, (Drops{{it::kChest, 1}}));
    EXPECT_TRUE(chest.named);
    EXPECT_FALSE(loot("minecraft:stone", hand).named);
    // What a block entity the game does not read would add is left out, and the block drops plain:
    // a shulker box. A cracked pot would drop its sherds, which are its block entity's to make.
    EXPECT_EQ(loot("minecraft:shulker_box", hand), (Drops{{it::kShulkerBox, 1}}));
    EXPECT_EQ(loot("minecraft:decorated_pot[cracked=true]", hand), Drops{});
    EXPECT_EQ(loot("minecraft:decorated_pot[cracked=false]", hand), (Drops{{it::kDecoratedPot, 1}}));
}
