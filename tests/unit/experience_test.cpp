// SPDX-License-Identifier: GPL-3.0-or-later
// A player's experience (26.3), branch by branch: the numbers are what the methods' bytecode says of
// them (Player.getXpNeededForNextLevel / giveExperiencePoints / giveExperienceLevels,
// ServerPlayer.setExperiencePoints / setExperienceLevels, ExperienceOrb.getExperienceValue), worked
// out by hand - and what an enchantment makes of a block's experience and of an orb's points
// (EnchantmentHelper.processBlockExperience, modifyDurabilityToRepairFromXp, getRandomItemWith).
#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include "item/components.hpp"
#include "item/recipes.hpp"
#include "item/tool.hpp"
#include "proto/gen/current.hpp"
#include "proto/varint.hpp"
#include "server/entities/experience.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace {

using server::Experience;
using server::LevelUp;

TEST(Experience, ALevelTakesMoreTheHigherItIs) {
    // "level >= 30: 112 + (level - 30) * 9; level >= 15: 37 + (level - 15) * 5; else 7 + level * 2"
    EXPECT_EQ(server::xp_needed(0), 7);
    EXPECT_EQ(server::xp_needed(1), 9);
    EXPECT_EQ(server::xp_needed(14), 35);
    EXPECT_EQ(server::xp_needed(15), 37);
    EXPECT_EQ(server::xp_needed(16), 42);
    EXPECT_EQ(server::xp_needed(29), 107);
    EXPECT_EQ(server::xp_needed(30), 112);
    EXPECT_EQ(server::xp_needed(31), 121);
}

TEST(Experience, PointsFillTheBarAndTheBarFillsLevels) {
    Experience e;
    LevelUp heard;
    server::xp_give_points(e, 3, 500, heard);
    EXPECT_EQ(e.level, 0);
    EXPECT_EQ(e.progress, 3.0f / 7.0f);
    EXPECT_EQ(e.total, 3);
    server::xp_give_points(e, 4, 500, heard);  // 7 of 7: a level, and nothing into the next
    EXPECT_EQ(e.level, 1);
    EXPECT_EQ(e.progress, 0.0f);
    EXPECT_EQ(e.total, 7);
    EXPECT_FALSE(heard.play);  // the first level is no fifth
    // 9 for the second level, 11 for the third, and 5 of the 13 the fourth takes.
    server::xp_give_points(e, 9 + 11 + 5, 500, heard);
    EXPECT_EQ(e.level, 3);
    EXPECT_NEAR(e.progress, 5.0f / 13.0f, 1e-6f);  // (a float's sums: not to the bit by hand)
    EXPECT_EQ(e.total, 32);
}

TEST(Experience, PointsTakenAwayTakeLevelsWithThem) {
    Experience e{1, 0.0f, 7, 0};
    LevelUp heard;
    server::xp_give_points(e, -1, 500, heard);  // one short of the level: six of the seven before it
    EXPECT_EQ(e.level, 0);
    EXPECT_NEAR(e.progress, 6.0f / 7.0f, 1e-6f);
    EXPECT_EQ(e.total, 6);
    server::xp_give_points(e, -100, 500, heard);  // below nothing: nothing ("giveExperienceLevels(-1)" of level 0)
    EXPECT_EQ(e.level, 0);
    EXPECT_EQ(e.progress, 0.0f);
    EXPECT_EQ(e.total, 0);
}

TEST(Experience, TheTotalStopsAtAnIntsEnd) {
    Experience e{0, 0.0f, std::numeric_limits<i32>::max() - 2, 0};
    LevelUp heard;
    server::xp_give_points(e, 5, 500, heard);  // the int's sum wraps, and what is below nought is nought: Math.clamp
    EXPECT_EQ(e.total, 0);
    Experience f{0, 0.0f, 10, 0};
    server::xp_give_points(f, -50, 500, heard);
    EXPECT_EQ(f.total, 0);
}

TEST(Experience, LevelsAreGivenAndTakenWhole) {
    Experience e{3, 0.5f, 40, 0};
    LevelUp heard;
    server::xp_give_levels(e, 4, 500, heard);
    EXPECT_EQ(e.level, 7);
    EXPECT_EQ(e.progress, 0.5f);  // how far into the level stays
    EXPECT_EQ(e.total, 40);       // ...and so does the total: levels are not points
    EXPECT_FALSE(heard.play);
    server::xp_give_levels(e, -8, 500, heard);  // below nought: everything is gone
    EXPECT_EQ(e, (Experience{0, 0.0f, 0, 0}));
    Experience top{std::numeric_limits<i32>::max() - 1, 0.0f, 0, 0};
    server::xp_give_levels(top, 5, 0, heard);  // IntMath.saturatedAdd
    EXPECT_EQ(top.level, std::numeric_limits<i32>::max());
}

TEST(Experience, EveryFifthLevelIsHeardButNotTwiceInAHundredTicks) {
    Experience e{4, 0.0f, 0, 0};
    LevelUp heard;
    server::xp_give_levels(e, 1, 100, heard);  // "(float) lastLevelUpTime < (float) tickCount - 100": 0 < 0 is not
    EXPECT_FALSE(heard.play);
    e.level = 4;
    server::xp_give_levels(e, 1, 101, heard);
    EXPECT_TRUE(heard.play);
    EXPECT_EQ(heard.volume, 5.0f / 30.0f * 0.75f);
    EXPECT_EQ(e.last_level_up, 101);
    heard = {};
    e.level = 9;
    server::xp_give_levels(e, 1, 201, heard);  // a hundred ticks later, to the tick: not yet
    EXPECT_FALSE(heard.play);
    e.level = 34;
    server::xp_give_levels(e, 1, 202, heard);
    EXPECT_TRUE(heard.play);
    EXPECT_EQ(heard.volume, 0.75f);  // past thirty levels: as loud as it gets
    heard = {};
    e.level = 6;
    e.last_level_up = 0;
    server::xp_give_levels(e, -1, 5000, heard);  // down to a fifth: nothing to hear
    EXPECT_FALSE(heard.play);
}

TEST(Experience, SetPointsStaysWithinTheLevel) {
    Experience e{0, 0.0f, 0, 0};
    EXPECT_TRUE(server::xp_set_points(e, 6));
    EXPECT_EQ(e.progress, 6.0f / 7.0f);
    EXPECT_EQ(e.total, 0);  // setExperiencePoints leaves the total alone
    EXPECT_FALSE(server::xp_set_points(e, 6));
    EXPECT_FALSE(server::xp_set_points(e, 100));  // clamped to (limit - 1) / limit: where it is
    EXPECT_TRUE(server::xp_set_points(e, -3));
    EXPECT_EQ(e.progress, 0.0f);
    EXPECT_TRUE(server::xp_set_levels(e, 12));
    EXPECT_FALSE(server::xp_set_levels(e, 12));
    EXPECT_EQ(e.level, 12);
    // What `/experience query ... points` answers: "Mth.floor(progress * needed)".
    EXPECT_TRUE(server::xp_set_points(e, 30));  // level 12 takes 31
    EXPECT_EQ(server::xp_points(e), 30);
}

// `/experience set ... 477218606 levels`: "112 + (level - 30) * 9" is 2^32 there, which is nought to an int. Points by nought
// are without end, and how far into the next level that is no number - Mth.floor of which is nought.
TEST(Experience, ALevelThatTakesNothing) {
    EXPECT_EQ(server::xp_needed(477218606), 0);
    Experience e{477218606, 0.0f, 0, 0};
    LevelUp heard;
    EXPECT_EQ(server::xp_points(e), 0);
    server::xp_give_points(e, 5, 500, heard);
    EXPECT_EQ(e.level, 477218607);
    EXPECT_EQ(e.total, 5);
    EXPECT_TRUE(std::isnan(e.progress));
    EXPECT_EQ(server::xp_points(e), 0);
}

TEST(Experience, ADeadPlayerLeavesSevenPointsALevelUpToAHundred) {
    EXPECT_EQ(server::xp_death_reward(0), 0);
    EXPECT_EQ(server::xp_death_reward(5), 35);
    EXPECT_EQ(server::xp_death_reward(14), 98);
    EXPECT_EQ(server::xp_death_reward(15), 100);
    EXPECT_EQ(server::xp_death_reward(30), 100);
}

TEST(Experience, AnOrbIsOfOneOfElevenSizes) {
    // ExperienceOrb.getExperienceValue: the largest of 2477, 1237, 617, 307, 149, 73, 37, 17, 7, 3, 1 that fits.
    const std::pair<i32, i32> kWant[] = {{1, 1},       {2, 1},       {3, 3},       {6, 3},        {7, 7},     {16, 7},
                                         {17, 17},     {36, 17},     {37, 37},     {72, 37},      {73, 73},   {148, 73},
                                         {149, 149},   {306, 149},   {307, 307},   {616, 307},    {617, 617}, {1236, 617},
                                         {1237, 1237}, {2476, 1237}, {2477, 2477}, {100000, 2477}};
    for (const auto& [amount, value] : kWant) EXPECT_EQ(server::orb_value(amount), value) << amount;
    // ExperienceOrb.award: a hundred points are orbs of 73, 17, 7 and 3.
    std::vector<i32> orbs;
    for (i32 left = 100; left > 0;) {
        orbs.push_back(server::orb_value(left));
        left -= orbs.back();
    }
    EXPECT_EQ(orbs, (std::vector<i32>{73, 17, 7, 3}));
}

// How many orbs an award makes, without making them: by that a furnace's payout is made one by one or in lots
// (Game::pop_furnace_experience).
TEST(Experience, HowManyOrbsAnAwardIs) {
    const auto made = [](i32 amount) {
        u32 n = 0;
        for (; amount > 0; ++n) amount -= server::orb_value(amount);
        return n;
    };
    EXPECT_EQ(server::kLargestOrb, 2477);
    for (i32 amount = -3; amount < 8000; ++amount) ASSERT_EQ(server::orbs_in(amount), made(amount)) << amount;
    EXPECT_EQ(server::orbs_in(100), 4u);
    EXPECT_EQ(server::orbs_in(12'614'400), 5098u);  // two points of each piece that a blast furnace makes in a year
    EXPECT_EQ(server::orbs_in(2147483647), made(2147483647));
}

// A stack with these enchantments (ItemEnchantments.STREAM_CODEC: a count, then id and level each).
item::ItemStack enchanted(u32 item, std::initializer_list<std::pair<u32, u32>> enchantments, u32 damage = 0) {
    item::PatchBuilder patch(0);
    u8 bytes[64];
    u8* p = proto::put_varint(bytes, static_cast<u32>(enchantments.size()));
    for (const auto& [id, level] : enchantments) p = proto::put_varint(proto::put_varint(p, id), level);
    if (enchantments.size()) patch.set(item::component::kEnchantments, {bytes, static_cast<usize>(p - bytes)});
    u8 worn[8];
    if (damage) patch.set(item::component::kDamage, {worn, static_cast<usize>(proto::put_varint(worn, damage) - worn)});
    item::PatchId id = 0;
    EXPECT_EQ(patch.build(id), item::Verdict::kOk);
    return item::ItemStack(item, 1, id);
}

TEST(Experience, SilkTouchLeavesABlockNoExperience) {
    namespace gi = proto::gen::item;
    namespace ge = proto::gen::reg::enchantment;
    EXPECT_EQ(item::block_experience(item::ItemStack(gi::kDiamondPickaxe, 1), 5), 5);
    EXPECT_EQ(item::block_experience({}, 5), 5);
    EXPECT_EQ(item::block_experience(enchanted(gi::kDiamondPickaxe, {{ge::kFortune, 3}}), 5), 5);
    // data/minecraft/enchantment/silk_touch.json: "minecraft:block_experience": [{effect: {type: set, value: 0.0}}]
    EXPECT_EQ(item::block_experience(enchanted(gi::kDiamondPickaxe, {{ge::kSilkTouch, 1}}), 5), 0);
}

TEST(Experience, MendingGivesTwoPointsOfDurabilityAPoint) {
    namespace gi = proto::gen::item;
    namespace ge = proto::gen::reg::enchantment;
    const item::ItemStack plain(gi::kDiamondPickaxe, 1);
    const item::ItemStack mending = enchanted(gi::kDiamondPickaxe, {{ge::kMending, 1}}, 10);
    // mending.json: slots ["any"], "minecraft:repair_with_xp": [{effect: {type: multiply, factor: 2.0}}]
    for (u32 slot = 0; slot < item::equip::kCount; ++slot) {
        EXPECT_EQ(item::repairs_with_xp(mending, slot), 1u) << slot;
        EXPECT_EQ(item::repairs_with_xp(plain, slot), 0u) << slot;
    }
    EXPECT_EQ(item::durability_from_xp(mending, 3), 6);
    EXPECT_EQ(item::durability_from_xp(plain, 3), 3);  // (asked of nothing that mends: the points as they are)
    EXPECT_TRUE(mending.damaged());
}

TEST(Experience, ACookingRecipeHasANameAndItsExperience) {
    namespace gi = proto::gen::item;
    // data/minecraft/recipe/iron_ingot_from_smelting_iron_ore.json: experience 0.7; baked_potato.json: 0.35
    const item::Smelting iron = item::smelting(gi::kIronOre);
    ASSERT_NE(iron.result, 0);
    EXPECT_EQ(item::cooking_name(iron.recipe), "minecraft:iron_ingot_from_smelting_iron_ore");
    float experience = 0.0f;
    EXPECT_TRUE(item::cooking_experience("minecraft:iron_ingot_from_smelting_iron_ore", experience) && experience == 0.7f);
    EXPECT_TRUE(item::cooking_experience("minecraft:baked_potato", experience) && experience == 0.35f);
    EXPECT_FALSE(item::cooking_experience("minecraft:no_such_recipe", experience));
    // The same ore in a blast furnace is another recipe.
    const item::Smelting blasted = item::cooking(item::Cooker::kBlasting, gi::kIronOre);
    EXPECT_EQ(item::cooking_name(blasted.recipe), "minecraft:iron_ingot_from_blasting_iron_ore");
}

}  // namespace
