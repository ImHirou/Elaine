// SPDX-License-Identifier: GPL-3.0-or-later
// FoodData (26.3), branch by branch: the numbers are what the methods' bytecode says of them
// (FoodData.add / eat / addExhaustion / tick, ServerPlayer.tickRegeneration), worked out by hand.
#include <gtest/gtest.h>

#include "item/food.hpp"
#include "proto/gen/current.hpp"
#include "server/items/food.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace {

using server::Difficulty;
using server::Food;
using server::FoodTick;

constexpr Difficulty kPeaceful = Difficulty::kPeaceful, kEasy = Difficulty::kEasy, kNormal = Difficulty::kNormal,
                     kHard = Difficulty::kHard;

TEST(Food, ANewOneIsFullWithALittleSaturation) {
    const Food f;
    EXPECT_EQ(f.level, 20);
    EXPECT_EQ(f.saturation, 5.0f);
    EXPECT_EQ(f.exhaustion, 0.0f);
    EXPECT_EQ(f.timer, 0);
    EXPECT_FALSE(f.needs_food());
}

TEST(Food, EatingFillsUpToTwentyAndSaturationUpToTheFood) {
    Food f{10, 0.0f, 0.0f, 0};
    server::food_add(f, 4, 2.4f);  // an apple
    EXPECT_EQ(f.level, 14);
    EXPECT_EQ(f.saturation, 2.4f);
    server::food_add(f, 8, 12.8f);  // a steak: 22 is 20, and 15.2 fits under that
    EXPECT_EQ(f.level, 20);
    EXPECT_EQ(f.saturation, 2.4f + 12.8f);
    server::food_add(f, 6, 14.400001f);  // a golden carrot: no more saturation than food
    EXPECT_EQ(f.saturation, 20.0f);
    Food g{3, 1.0f, 0.0f, 0};
    server::food_eat(g, 2, 0.1f);  // a slice of cake: "(float) 2 * 0.1f * 2.0f"
    EXPECT_EQ(g.level, 5);
    EXPECT_EQ(g.saturation, 1.0f + 2.0f * 0.1f * 2.0f);
    Food h{2, 0.0f, 0.0f, 0};
    server::food_add(h, 1, 6.0f);  // saturation is held to the food as it is afterwards
    EXPECT_EQ(h.saturation, 3.0f);
}

TEST(Food, ExhaustionStopsAtForty) {
    Food f;
    server::food_exhaust(f, 39.5f);
    server::food_exhaust(f, 6.0f);
    EXPECT_EQ(f.exhaustion, 40.0f);
}

TEST(Food, ExhaustionTakesSaturationFirstThenFood) {
    Food f{20, 1.5f, 4.0f, 0};
    server::food_tick(f, kNormal, true, false, 20.0f);  // not more than four: nothing
    EXPECT_EQ(f.exhaustion, 4.0f);
    EXPECT_EQ(f.saturation, 1.5f);
    f.exhaustion = 9.0f;
    server::food_tick(f, kNormal, true, false, 20.0f);
    EXPECT_EQ(f.exhaustion, 5.0f);
    EXPECT_EQ(f.saturation, 0.5f);
    server::food_tick(f, kNormal, true, false, 20.0f);
    EXPECT_EQ(f.exhaustion, 1.0f);
    EXPECT_EQ(f.saturation, 0.0f);
    EXPECT_EQ(f.level, 20);
    f.exhaustion = 4.5f;
    server::food_tick(f, kNormal, true, false, 20.0f);
    EXPECT_EQ(f.level, 19);
    f.exhaustion = 4.5f;
    server::food_tick(f, kPeaceful, true, false, 20.0f);  // a peaceful world takes no food
    EXPECT_EQ(f.level, 19);
    EXPECT_EQ(f.exhaustion, 0.5f);
    Food empty{0, 0.0f, 5.0f, 0};
    server::food_tick(empty, kHard, true, false, 20.0f);
    EXPECT_EQ(empty.level, 0);
}

TEST(Food, TheFullHealFastOfTheirSaturation) {
    Food f{20, 5.0f, 0.0f, 0};
    for (int i = 0; i < 9; ++i) {
        const FoodTick t = server::food_tick(f, kNormal, true, true, 10.0f);
        EXPECT_EQ(t.heal, 0.0f);
        EXPECT_FALSE(t.starve);
    }
    EXPECT_EQ(f.timer, 9);
    FoodTick t = server::food_tick(f, kNormal, true, true, 10.0f);
    EXPECT_EQ(t.heal, 5.0f / 6.0f);  // "Math.min(saturation, 6.0f) / 6.0f", and as much exhaustion
    EXPECT_EQ(f.exhaustion, 5.0f);
    EXPECT_EQ(f.timer, 0);
    // The next tick that exhaustion takes a point of saturation.
    server::food_tick(f, kNormal, true, true, 10.0f);
    EXPECT_EQ(f.saturation, 4.0f);
    EXPECT_EQ(f.exhaustion, 1.0f);
    Food rich{20, 14.0f, 0.0f, 9};
    t = server::food_tick(rich, kNormal, true, true, 10.0f);
    EXPECT_EQ(t.heal, 1.0f);
    EXPECT_EQ(rich.exhaustion, 6.0f);
    // Not when the rule says no, and not one that is whole: the timer goes back to nothing.
    Food off{20, 5.0f, 0.0f, 9};
    t = server::food_tick(off, kNormal, false, true, 10.0f);
    EXPECT_EQ(t.heal, 0.0f);
    EXPECT_EQ(off.timer, 0);
    Food whole{20, 5.0f, 0.0f, 9};
    t = server::food_tick(whole, kNormal, true, false, 20.0f);
    EXPECT_EQ(t.heal, 0.0f);
    EXPECT_EQ(whole.timer, 0);
}

TEST(Food, TheFedHealSlowly) {
    Food f{18, 0.0f, 0.0f, 0};
    for (int i = 0; i < 79; ++i) EXPECT_EQ(server::food_tick(f, kNormal, true, true, 10.0f).heal, 0.0f);
    const FoodTick t = server::food_tick(f, kNormal, true, true, 10.0f);
    EXPECT_EQ(t.heal, 1.0f);
    EXPECT_EQ(f.exhaustion, 6.0f);
    EXPECT_EQ(f.timer, 0);
    // Twenty of food and no saturation is this branch too; seventeen is none.
    Food full{20, 0.0f, 0.0f, 79};
    EXPECT_EQ(server::food_tick(full, kNormal, true, true, 10.0f).heal, 1.0f);
    Food hungry{17, 0.0f, 0.0f, 79};
    EXPECT_EQ(server::food_tick(hungry, kNormal, true, true, 10.0f).heal, 0.0f);
    EXPECT_EQ(hungry.timer, 0);
}

TEST(Food, TheEmptyStarveDownToWhatTheDifficultyLeaves) {
    const auto starves = [](Difficulty difficulty, float health) {
        Food f{0, 0.0f, 0.0f, 79};
        const FoodTick t = server::food_tick(f, difficulty, true, health < 20.0f, health);
        EXPECT_EQ(f.timer, 0);
        EXPECT_EQ(t.heal, 0.0f);
        return t.starve;
    };
    EXPECT_TRUE(starves(kEasy, 10.5f));
    EXPECT_FALSE(starves(kEasy, 10.0f));
    EXPECT_TRUE(starves(kPeaceful, 11.0f));
    EXPECT_FALSE(starves(kPeaceful, 10.0f));
    EXPECT_TRUE(starves(kNormal, 10.0f));
    EXPECT_TRUE(starves(kNormal, 1.5f));
    EXPECT_FALSE(starves(kNormal, 1.0f));
    EXPECT_TRUE(starves(kHard, 1.0f));
    EXPECT_TRUE(starves(kHard, 0.5f));
    Food f{0, 0.0f, 0.0f, 0};
    for (int i = 0; i < 79; ++i) EXPECT_FALSE(server::food_tick(f, kHard, true, false, 20.0f).starve);
    EXPECT_TRUE(server::food_tick(f, kHard, true, false, 20.0f).starve);
}

TEST(Food, APeacefulWorldFeeds) {
    Food f{17, 19.5f, 0.0f, 0};
    EXPECT_FALSE(server::food_peaceful(f, 7));
    EXPECT_EQ(f.level, 17);
    EXPECT_FALSE(server::food_peaceful(f, 10));  // every tenth tick a point of food
    EXPECT_EQ(f.level, 18);
    EXPECT_EQ(f.saturation, 19.5f);
    EXPECT_TRUE(
        server::food_peaceful(f, 20));  // every twentieth a point of saturation (set, not held to the food), and of health
    EXPECT_EQ(f.level, 19);
    EXPECT_EQ(f.saturation, 20.5f);
    EXPECT_TRUE(server::food_peaceful(f, 40));
    EXPECT_EQ(f.level, 20);
    EXPECT_EQ(f.saturation, 20.5f);
    EXPECT_TRUE(server::food_peaceful(f, 60));
    EXPECT_EQ(f.level, 20);
}

// The items' own components, as the data generator's report has them (reports/item_components):
// consumable {consume_seconds 1.6, animation eat, sound entity.generic.eat} unless it says otherwise.
TEST(Food, WhatIsEatenIsTheItemsOwnComponents) {
    namespace it = proto::gen::item;
    const auto of = [](u32 item) { return item::edible_of(item::ItemStack(item, 1)); };
    const item::Edible apple = of(it::kApple);
    EXPECT_EQ(apple.ticks, 32);
    EXPECT_TRUE(apple.food);
    EXPECT_FALSE(apple.always);
    EXPECT_FALSE(apple.drink);
    EXPECT_EQ(apple.nutrition, 4);
    EXPECT_EQ(apple.saturation, 2.4f);
    const auto left = [](u32 item) { return item::remainder_of(item::ItemStack(item, 1)).item(); };
    const auto wait = [](u32 item) { return item::use_cooldown(item::ItemStack(item, 1)); };
    EXPECT_EQ(left(it::kApple), 0u);
    EXPECT_EQ(wait(it::kApple), item::kNoCooldown);
    EXPECT_EQ(of(it::kDriedKelp).ticks, 16);  // consume_seconds 0.8
    const item::Edible honey = of(it::kHoneyBottle);
    EXPECT_EQ(honey.ticks, 40);
    EXPECT_TRUE(honey.drink && honey.always);
    EXPECT_EQ(left(it::kHoneyBottle), static_cast<u32>(it::kGlassBottle));
    EXPECT_NE(honey.sound.id, apple.sound.id);
    const item::Edible stew = of(it::kRabbitStew);
    EXPECT_EQ(stew.nutrition, 10);
    EXPECT_EQ(stew.saturation, 12.0f);
    EXPECT_EQ(left(it::kRabbitStew), static_cast<u32>(it::kBowl));
    const item::Edible chorus = of(it::kChorusFruit);
    EXPECT_TRUE(chorus.always);
    EXPECT_FALSE(chorus.effects.empty());
    EXPECT_EQ(wait(it::kChorusFruit), 20);
    EXPECT_EQ(wait(it::kEnderPearl), 20);  // (of what is not eaten, too)
    EXPECT_EQ(wait(it::kWindCharge), 10);
    const item::Edible milk = of(it::kMilkBucket);  // consumed, and no food
    EXPECT_TRUE(milk.consumed() && milk.drink);
    EXPECT_FALSE(milk.food);
    EXPECT_EQ(left(it::kMilkBucket), static_cast<u32>(it::kBucket));
    // Not consumed: what has no such component, and a bucket of fish - which has food and nothing to eat it by.
    for (const u32 item : {it::kStone, it::kSplashPotion, it::kCodBucket}) EXPECT_FALSE(of(item).consumed()) << item;
    EXPECT_FALSE(item::edible_of(item::ItemStack()).consumed());

    // What it gives of effects. Its own, as rows in their order (Consumable.onConsumeEffects): a golden apple's
    // regeneration II and absorption, always; rotten flesh's hunger four times in five; honey takes poison off,
    // milk everything.
    namespace gf = proto::gen::food;
    namespace fx = proto::gen::effect;
    // (`first`: the first of them, whatever stands behind it)
    std::vector<item::EffectInstance> room;
    const auto first = [&](item::Edible e) {
        item::ConsumeEffect c;
        EXPECT_TRUE(e.effects.next(c, room));
        return c;
    };
    item::ConsumeEffect gives = first(of(it::kGoldenApple));
    EXPECT_EQ(gives.kind, gf::kApplyEffects);
    EXPECT_EQ(gives.amount, 1.0f);
    ASSERT_EQ(gives.given.size(), 2u);
    EXPECT_EQ(gives.given[0].effect, fx::kRegeneration);
    EXPECT_EQ(gives.given[0].amplifier, 1);
    EXPECT_EQ(gives.given[0].duration, 100);
    EXPECT_EQ(gives.given[0].flags, 2 | 4);  // not ambient, with its particles and its icon
    EXPECT_EQ(gives.given[1].effect, fx::kAbsorption);
    EXPECT_EQ(gives.given[1].duration, 2400);
    EXPECT_EQ(first(of(it::kEnchantedGoldenApple)).given.size(), 4u);
    EXPECT_EQ(first(of(it::kRottenFlesh)).amount, 0.8f);
    EXPECT_EQ(first(honey).kind, gf::kRemoveEffects);
    EXPECT_EQ(first(honey).removes, 1ull << fx::kPoison);
    EXPECT_EQ(first(milk).kind, gf::kClearAllEffects);
    EXPECT_TRUE(apple.effects.empty() && !apple.potion && !apple.stew && !apple.ominous);
    // By what the stack holds: a potion's contents (the potion of the registry, then its custom effects), a
    // stew's effects, an ominous bottle's strength - and nothing where the stack says nothing.
    const item::Edible potion = of(it::kPotion), bottle = of(it::kOminousBottle);
    EXPECT_TRUE(potion.consumed() && potion.drink && potion.potion && !potion.food && potion.effects.empty());
    EXPECT_EQ(left(it::kPotion), static_cast<u32>(it::kGlassBottle));
    EXPECT_TRUE(of(it::kSuspiciousStew).stew);
    EXPECT_TRUE(bottle.ominous);
    EXPECT_EQ(first(bottle).kind, gf::kPlaySound);
    std::vector<item::EffectInstance> held;
    item::potion_effects(item::ItemStack(it::kPotion, 1), held);
    item::stew_effects(item::ItemStack(it::kSuspiciousStew, 1), held);
    EXPECT_TRUE(held.empty());
    EXPECT_EQ(item::ominous_amplifier(item::ItemStack(it::kOminousBottle, 1)), 0u);
    EXPECT_EQ(item::potion_duration_scale(item::ItemStack(it::kPotion, 1)), 1.0f);
    {  // potion_contents as it is kept: the potion of slowness IV (id 18: 400 ticks), no colour, one custom effect, no name
        const u8 contents[] = {1, 18, 0, 1, static_cast<u8>(fx::kJumpBoost), 2, 0x90, 0x03, 0, 1, 1, 0, 0};
        const u8 scale[] = {0x3E, 0x80, 0x00, 0x00};  // 0.25f
        item::PatchBuilder patch(0);
        patch.set(proto::gen::component::kPotionContents, contents);
        patch.set(proto::gen::component::kPotionDurationScale, scale);
        item::PatchId id = 0;
        ASSERT_EQ(patch.build(id), item::Verdict::kOk);
        const item::ItemStack stack(it::kPotion, 1, id);
        EXPECT_TRUE(item::patch_sets(stack, proto::gen::component::kPotionContents));
        item::potion_effects(stack, held);
        ASSERT_EQ(held.size(), 2u);
        EXPECT_EQ(held[0].effect, fx::kSlowness);
        EXPECT_EQ(held[0].amplifier, 3);
        EXPECT_EQ(held[0].duration, 400);
        EXPECT_EQ(held[1].effect, fx::kJumpBoost);
        EXPECT_EQ(held[1].amplifier, 2);
        EXPECT_EQ(held[1].duration, 400);
        EXPECT_EQ(held[1].flags, 2 | 4);
        EXPECT_EQ(item::potion_duration_scale(stack), 0.25f);
    }
    {  // PotionContents.withEffectAdded - what a stray puts on an arrow: of none, EMPTY with the one effect; of a potion,
       // the effect behind the custom ones it had
        const item::ItemStack plain = item::with_effect_added(
            item::ItemStack(it::kArrow, 1), item::EffectInstance{static_cast<u8>(fx::kSlowness), 0, 2 | 4, 600});
        ASSERT_TRUE(item::patch_sets(plain, proto::gen::component::kPotionContents));
        std::vector<item::EffectInstance> carried;
        item::potion_effects(plain, carried);
        ASSERT_EQ(carried.size(), 1u);
        EXPECT_EQ(carried[0].effect, fx::kSlowness);
        EXPECT_EQ(carried[0].duration, 600);
        EXPECT_EQ(carried[0].flags, 2 | 4);
        EXPECT_NE(item::potion_color(plain), -1);
        const u8 contents[] = {1, 18, 0, 1, static_cast<u8>(fx::kJumpBoost), 2, 0x90, 0x03, 0, 1, 1, 0, 0};
        item::PatchBuilder patch(0);
        patch.set(proto::gen::component::kPotionContents, contents);
        item::PatchId id = 0;
        ASSERT_EQ(patch.build(id), item::Verdict::kOk);
        const item::ItemStack tipped = item::with_effect_added(item::ItemStack(it::kTippedArrow, 1, id),
                                                               item::EffectInstance{static_cast<u8>(fx::kPoison), 0, 6, 100});
        carried.clear();
        item::potion_effects(tipped, carried);
        ASSERT_EQ(carried.size(), 3u);  // (the potion's, its custom one, the new one)
        EXPECT_EQ(carried[1].effect, fx::kJumpBoost);
        EXPECT_EQ(carried[2].effect, fx::kPoison);
        EXPECT_EQ(carried[2].duration, 100);
    }
    // A totem keeps its holder from dying, and gives what its component says: every effect off, then three.
    item::ConsumeEffects death;
    ASSERT_TRUE(item::death_protection(item::ItemStack(it::kTotemOfUndying, 1), death));
    item::ConsumeEffect c;
    ASSERT_TRUE(death.next(c, room));
    EXPECT_EQ(c.kind, gf::kClearAllEffects);
    ASSERT_TRUE(death.next(c, room));
    EXPECT_EQ(c.given.size(), 3u);
    EXPECT_FALSE(death.next(c, room));
    EXPECT_FALSE(item::death_protection(item::ItemStack(it::kStone, 1), death));
}

}  // namespace
