// SPDX-License-Identifier: GPL-3.0-or-later
// The components a stack goes by - what is eaten, worn, mined with - as a patch says them: the bytes of their StreamCodecs and
// the tags of their Codecs, written by hand from the classes of the 26.3 jar, and what a stack that has them answers.
#include <gtest/gtest.h>

#include <cfloat>
#include <cmath>
#include <limits>

#include "item/food.hpp"
#include "item/patched.hpp"
#include "item/using.hpp"
#include "server/items/food.hpp"
#include "stack_bytes.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace {

using namespace stack_bytes;
using item::ItemStack;
using item::Verdict;
namespace comp = proto::gen::component;
namespace fx = proto::gen::effect;
namespace it = proto::gen::item;
namespace sound = proto::gen::sound;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN(), kInf = std::numeric_limits<float>::infinity();

// ---------------------------------------------------------------------------- food, consumable, use_remainder

// Consumable.STREAM_CODEC: seconds, ItemUseAnimation, Holder<SoundEvent>, crumbs, a list of ConsumeEffects.
Bytes consumable(float seconds, u32 animation, const Bytes& heard, u8 crumbs, const Bytes& effects) {
    return f32(seconds) + vi(animation) + heard + Bytes{crumbs} + effects;
}
const Bytes kEatSound = vi(sound::kEntityGenericEat + 1);
// MobEffectInstance.STREAM_CODEC: the effect, amplifier, duration, ambient, particles, icon - and one hidden under it, or none.
Bytes effect(u32 id, u32 amplifier, u32 duration, const Bytes& hidden = {0}) {
    return vi(id) + vi(amplifier) + vi(duration) + Bytes{0, 1, 1} + hidden;
}

TEST(PatchedConsumable, AClientsBytes) {
    const Bytes plain = consumable(1.6f, 1, kEatSound, 1, vi(0));
    expect_kept(comp::kConsumable, plain, plain);
    // Every float it takes: none to the largest there is. (Float.compareTo: a NaN is over all, and -0.0 is under 0.0.)
    for (const float seconds : {0.0f, 0.001f, FLT_MAX}) {
        const Bytes b = consumable(seconds, 2, kEatSound, 0, vi(0));
        expect_kept(comp::kConsumable, b, b);
    }
    for (const float seconds : {-1.0f, -0.0f, kNaN, kInf})
        EXPECT_EQ(kept(comp::kConsumable, consumable(seconds, 1, kEatSound, 1, vi(0))).verdict, Verdict::kMalformed) << seconds;
    // An animation outside of the enum is its first (ByIdMap ... ZERO).
    expect_kept(comp::kConsumable, consumable(1.0f, 12, kEatSound, 7, vi(0)), consumable(1.0f, 0, kEatSound, 1, vi(0)));
    // A sound that is written out, with a range and without; one that there is not.
    const Bytes named = consumable(1.0f, 1, vi(0) + str("my:gulp") + Bytes{1} + f32(8.0f), 1, vi(0));
    expect_kept(comp::kConsumable, named, named);
    EXPECT_EQ(kept(comp::kConsumable, consumable(1.0f, 1, vi(sound::kCount + 1), 1, vi(0))).verdict, Verdict::kMalformed);
    // The five effects.
    const Bytes given = vi(0) + vi(2) + effect(fx::kSpeed, 1, 100) + effect(fx::kPoison, 0, 0xFFFFFFFF) + f32(0.25f),
                taken = vi(1) + vi(3) + vi(fx::kPoison) + vi(fx::kSpeed), cleared = vi(2), leaps = vi(3) + f32(4.0f) + Bytes{0},
                heard = vi(4) + vi(sound::kEntityPigAmbient + 1);
    const Bytes all = consumable(0.5f, 2, kEatSound, 1, vi(5) + given + taken + cleared + leaps + heard);
    expect_kept(comp::kConsumable, all, all);
    const auto with = [](const Bytes& one) {
        return kept(comp::kConsumable, consumable(1.0f, 1, kEatSound, 1, vi(1) + one)).verdict;
    };
    EXPECT_EQ(with(vi(5)), Verdict::kMalformed);                                                 // no such type
    EXPECT_EQ(with(vi(0) + vi(1) + effect(fx::kSpeed, 0, 1) + f32(1.5f)), Verdict::kMalformed);  // a chance over one
    EXPECT_EQ(with(vi(0) + vi(1) + effect(4000, 0, 1) + f32(1.0f)), Verdict::kMalformed);        // no such effect
    EXPECT_EQ(with(vi(0) + vi(5) + effect(fx::kSpeed, 0, 1) + f32(1.0f)), Verdict::kMalformed);  // five were promised
    for (const float far : {0.0f, -1.0f, kNaN, kInf}) EXPECT_EQ(with(vi(3) + f32(far) + Bytes{1}), Verdict::kMalformed) << far;
    EXPECT_EQ(with(vi(1) + vi(0) + str("minecraft:no_such_tag")), Verdict::kMalformed);
    // An effect twice in a set of forty-one: vanilla keeps that; nobody sane sends it, and it is not kept here.
    Bytes many = vi(1) + vi(fx::kCount + 2);
    for (u32 i = 0; i <= fx::kCount; ++i) many = many + vi(0);
    EXPECT_EQ(with(many), Verdict::kUnsupported);
    EXPECT_EQ(kept(comp::kConsumable, {}).verdict, Verdict::kMalformed);
}

TEST(PatchedConsumable, FoodAndWhatIsLeftOfIt) {
    const Bytes bread = vi(5) + f32(6.0f) + Bytes{0};
    expect_kept(comp::kFood, bread, bread);
    // Any saturation: ByteBufCodecs.FLOAT under Codec.FLOAT.
    for (const float saturation : {-3.0f, kInf, FLT_MAX}) {
        const Bytes b = vi(0x7FFFFFFF) + f32(saturation) + Bytes{1};
        expect_kept(comp::kFood, b, b);
    }
    EXPECT_EQ(kept(comp::kFood, vi(0xFFFFFFFF) + f32(1.0f) + Bytes{0}).verdict, Verdict::kMalformed);  // NON_NEGATIVE_INT
    EXPECT_EQ(kept(comp::kFood, vi(1) + f32(1.0f)).verdict, Verdict::kMalformed);

    const Bytes bowls = vi(it::kBowl) + vi(3) + vi(0) + vi(0);
    expect_kept(comp::kUseRemainder, bowls, bowls);
    EXPECT_EQ(kept(comp::kUseRemainder, vi(it::kAir) + vi(1) + vi(0) + vi(0)).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kUseRemainder, vi(it::kBowl) + vi(100) + vi(0) + vi(0)).verdict, Verdict::kMalformed);
    // One in one in one: as deep as any other stack in a stack, and no deeper.
    const auto nested = [](u32 depth) {
        Bytes b = vi(it::kBowl) + vi(1) + vi(0) + vi(0);
        for (u32 i = 0; i < depth; ++i) b = vi(it::kBowl) + vi(1) + vi(1) + vi(0) + vi(comp::kUseRemainder) + b;
        return b;
    };
    EXPECT_EQ(kept(comp::kUseRemainder, nested(item::kMaxPatchDepth)).verdict, Verdict::kOk);
    EXPECT_EQ(kept(comp::kUseRemainder, nested(item::kMaxPatchDepth + 1)).verdict, Verdict::kUnsupported);
}

TEST(PatchedConsumable, AsTags) {
    // What is as it is by default is left out (Codec.optionalFieldOf).
    EXPECT_EQ(through(comp::kConsumable, "{}"), "{}");
    EXPECT_EQ(
        through(
            comp::kConsumable,
            "{consume_seconds:1.6f,animation:eat,sound:\"entity.generic.eat\",has_consume_particles:1b,on_consume_effects:[]}"),
        "{}");
    EXPECT_EQ(
        through(comp::kConsumable, "{consume_seconds:2,animation:bow,sound:{sound_id:gulp,range:8},has_consume_particles:0b}"),
        "{animation:\"bow\",consume_seconds:2.0f,has_consume_particles:0b,sound:{range:8.0f,sound_id:\"minecraft:gulp\"}}");
    EXPECT_EQ(
        through(comp::kConsumable,
                "{on_consume_effects:[{type:apply_effects,effects:[{id:speed,duration:5}]},{type:"
                "\"minecraft:remove_effects\",effects:poison},{type:remove_effects,effects:[poison,speed]},{type:"
                "remove_effects,effects:[]},{type:clear_all_effects},{type:teleport_randomly},{type:"
                "teleport_randomly,diameter:3,directional_particles:false},{type:play_sound,sound:\"entity.pig.ambient\"}]}"),
        "{on_consume_effects:[{effects:[{duration:5,id:\"minecraft:speed\",show_icon:1b}],type:\"minecraft:apply_effects\"},"
        "{effects:\"minecraft:poison\",type:\"minecraft:remove_effects\"},"
        "{effects:[\"minecraft:poison\",\"minecraft:speed\"],type:\"minecraft:remove_effects\"},"
        "{effects:[],type:\"minecraft:remove_effects\"},{type:\"minecraft:clear_all_effects\"},"
        "{type:\"minecraft:teleport_randomly\"},{diameter:3.0f,directional_particles:0b,type:\"minecraft:teleport_randomly\"},"
        "{sound:\"minecraft:entity.pig.ambient\",type:\"minecraft:play_sound\"}]}");
    for (const char* wrong :
         {"5", "{consume_seconds:-1}", "{consume_seconds:x}", "{animation:chew}", "{sound:\"no.such.sound\"}", "{sound:5}",
          "{has_consume_particles:x}", "{on_consume_effects:{}}", "{on_consume_effects:[{}]}",
          "{on_consume_effects:[{type:explode}]}", "{on_consume_effects:[{type:apply_effects}]}",
          "{on_consume_effects:[{type:apply_effects,effects:[],probability:2}]}", "{on_consume_effects:[{type:remove_effects}]}",
          "{on_consume_effects:[{type:remove_effects,effects:\"#none\"}]}",
          "{on_consume_effects:[{type:teleport_randomly,diameter:0}]}", "{on_consume_effects:[{type:play_sound}]}"})
        EXPECT_EQ(through(comp::kConsumable, wrong), "malformed") << wrong;

    EXPECT_EQ(through(comp::kFood, "{nutrition:4,saturation:2.4}"), "{nutrition:4,saturation:2.4f}");
    EXPECT_EQ(through(comp::kFood, "{nutrition:4,saturation:2.4,can_always_eat:1b}"),
              "{can_always_eat:1b,nutrition:4,saturation:2.4f}");
    for (const char* wrong : {"{}", "{nutrition:4}", "{saturation:1f}", "{nutrition:-1,saturation:1f}", "[]"})
        EXPECT_EQ(through(comp::kFood, wrong), "malformed") << wrong;

    EXPECT_EQ(through(comp::kUseRemainder, "bowl"), "{id:\"minecraft:bowl\"}");
    EXPECT_EQ(through(comp::kUseRemainder, "{id:bowl,count:2,components:{damage:3}}"),
              "{components:{\"minecraft:damage\":3},count:2,id:\"minecraft:bowl\"}");
    EXPECT_EQ(through(comp::kUseRemainder, "{id:air}"), "malformed");

    // The hashes of a click: mcproto.py's hash_ops of what the Codec encodes.
    EXPECT_EQ(hash_of(comp::kFood, "{nutrition:4,saturation:2.5f,can_always_eat:1b}"), 0x5822ca6cu);
    EXPECT_EQ(hash_of(comp::kConsumable, "{}"), 0xc574b4c8u);
    EXPECT_EQ(hash_of(comp::kConsumable,
                      "{consume_seconds:0.5f,animation:drink,sound:{sound_id:\"my:gulp\",range:8f},has_consume_particles:0b,"
                      "on_consume_effects:[{type:apply_effects,effects:[{id:speed,amplifier:1b,duration:100}],probability:0.25f},"
                      "{type:remove_effects,effects:poison},{type:clear_all_effects},{type:teleport_randomly,diameter:4f,"
                      "directional_particles:0b},{type:play_sound,sound:\"entity.pig.ambient\"}]}"),
              0x13bab221u);
    EXPECT_EQ(hash_of(comp::kUseRemainder, "{id:bowl,count:2,components:{damage:3}}"), 0x67144ec4u);
}

TEST(PatchedConsumable, WhatAStackSaysOfItself) {
    // A stone that is eaten: Consumable's defaults, and no food.
    const ItemStack stone = stack("{id:stone,components:{consumable:{}}}");
    item::Edible e = item::edible_of(stone);
    EXPECT_TRUE(e.consumed() && !e.food && !e.drink && !e.potion && e.effects.empty());
    EXPECT_EQ(e.ticks, 32);
    EXPECT_EQ(e.sound.id, sound::kEntityGenericEat);
    // consumeTicks: "(int) (consumeSeconds * 20.0f)", which saturates.
    EXPECT_EQ(item::edible_of(stack("{id:stone,components:{consumable:{consume_seconds:0.04f}}}")).ticks, 0);
    EXPECT_EQ(item::edible_of(stack("{id:stone,components:{consumable:{consume_seconds:3.4e38f}}}")).ticks, INT32_MAX);
    // Of an item that is eaten, one thing changed: the rest is its own.
    e = item::edible_of(stack("{id:apple,components:{food:{nutrition:1000,saturation:-2f,can_always_eat:1b}}}"));
    EXPECT_TRUE(e.consumed() && e.food && e.always);
    EXPECT_EQ(e.nutrition, 1000);
    EXPECT_EQ(e.saturation, -2.0f);
    EXPECT_EQ(e.ticks, 32);
    e = item::edible_of(stack("{id:golden_apple,components:{consumable:{animation:drink}}}"));
    EXPECT_TRUE(e.drink && e.food && e.always && e.effects.empty());
    EXPECT_FALSE(item::edible_of(stack("{id:apple,components:{\"!consumable\":{}}}")).consumed());
    EXPECT_FALSE(item::edible_of(stack("{id:apple,components:{\"!food\":{}}}")).food);
    e = item::edible_of(stack("{id:golden_apple,components:{damage:1}}"));  // (a patch that has nothing to do with it)
    EXPECT_TRUE(e.consumed() && e.food && e.always && !e.effects.empty());
    // Food that nobody eats, and is eaten: all of its item's own.
    e = item::edible_of(stack("{id:cod_bucket,components:{consumable:{}}}"));
    EXPECT_TRUE(e.food);
    EXPECT_EQ(e.nutrition, 2);
    EXPECT_EQ(e.saturation, 0.4f);
    // What hears of it is asked of the stack, whatever the item is.
    e = item::edible_of(stack(
        "{id:apple,components:{potion_contents:{potion:swiftness},suspicious_stew_effects:[],ominous_bottle_amplifier:2}}"));
    EXPECT_TRUE(e.potion && e.stew && e.ominous);

    i32 nutrition = 0;
    EXPECT_TRUE(item::food_of(stack("{id:stone,components:{food:{nutrition:7,saturation:0f}}}"), nutrition));
    EXPECT_EQ(nutrition, 7);
    EXPECT_FALSE(item::food_of(stack("{id:cod_bucket,components:{\"!food\":{}}}"), nutrition));
    EXPECT_TRUE(item::food_of(ItemStack(it::kCodBucket, 1), nutrition));
    EXPECT_EQ(nutrition, 2);

    const ItemStack left =
        item::remainder_of(stack("{id:stone,components:{use_remainder:{id:diamond_sword,components:{damage:3}}}}"));
    EXPECT_TRUE(item::matches(left, stack("{id:diamond_sword,components:{damage:3}}")));
    EXPECT_EQ(item::remainder_of(stack("{id:mushroom_stew,components:{damage:1}}")).item(), it::kBowl);
    EXPECT_TRUE(item::remainder_of(stack("{id:mushroom_stew,components:{\"!use_remainder\":{}}}")).empty());
    EXPECT_EQ(item::remainder_of(ItemStack(it::kMushroomStew, 1)).item(), it::kBowl);
    EXPECT_TRUE(item::remainder_of(ItemStack(it::kStone, 1)).empty());
    EXPECT_TRUE(item::remainder_of(ItemStack()).empty());
    // What no stack may be is none (ItemStackTemplate.validate): two swords in one.
    EXPECT_TRUE(item::remainder_of(stack("{id:stone,components:{use_remainder:{id:diamond_sword,count:2}}}")).empty());
}

TEST(PatchedConsumable, TheEffectsAreWalkedInTheirOrderAndToABound) {
    std::vector<item::EffectInstance> room;
    item::ConsumeEffect c;
    const ItemStack all = stack(
        "{id:stone,components:{consumable:{on_consume_effects:[{type:play_sound,sound:{sound_id:\"a:b\",range:3f}},{type:"
        "apply_effects,effects:[{id:speed,amplifier:2b,duration:9},{id:poison,duration:-1,show_particles:0b}],probability:0.5f},{"
        "type:"
        "remove_effects,effects:[speed,poison]},{type:clear_all_effects},{type:teleport_randomly,directional_particles:0b}]}}}");
    item::ConsumeEffects walk = item::edible_of(all).effects;
    ASSERT_TRUE(walk.next(c, room));
    EXPECT_EQ(c.kind, item::consume_effect::kPlaySound);
    EXPECT_EQ(c.sound.id, item::Sound::kNone);
    EXPECT_EQ(c.sound.name, "a:b");
    EXPECT_TRUE(c.sound && c.sound.fixed && c.sound.range == 3.0f);
    ASSERT_TRUE(walk.next(c, room));
    EXPECT_EQ(c.kind, item::consume_effect::kApplyEffects);
    EXPECT_EQ(c.amount, 0.5f);
    ASSERT_EQ(c.given.size(), 2u);
    EXPECT_TRUE(c.given[0].effect == fx::kSpeed && c.given[0].amplifier == 2 && c.given[0].duration == 9 &&
                c.given[0].flags == 6);
    EXPECT_TRUE(c.given[1].effect == fx::kPoison && c.given[1].duration == -1 && c.given[1].flags == 0);
    ASSERT_TRUE(walk.next(c, room));
    EXPECT_EQ(c.removes, 1ull << fx::kSpeed | 1ull << fx::kPoison);
    ASSERT_TRUE(walk.next(c, room));
    EXPECT_EQ(c.kind, item::consume_effect::kClearAllEffects);
    ASSERT_TRUE(walk.next(c, room));
    EXPECT_EQ(c.kind, item::consume_effect::kTeleportRandomly);
    EXPECT_TRUE(c.amount == 16.0f && !c.trail);
    EXPECT_FALSE(walk.next(c, room));
    EXPECT_FALSE(walk.next(c, room));

    // An item's own are rows: a chorus fruit's leap, a golden apple's two effects.
    walk = item::edible_of(ItemStack(it::kChorusFruit, 1)).effects;
    ASSERT_TRUE(walk.next(c, room));
    EXPECT_TRUE(c.kind == item::consume_effect::kTeleportRandomly && c.amount == 16.0f && c.trail);
    EXPECT_FALSE(walk.next(c, room));

    // Somebody writes a thousand of each: so many are done, and no more.
    Bytes leaps, lots;
    for (u32 i = 0; i < 1000; ++i) leaps = leaps + vi(3) + f32(1.0f) + Bytes{1} + vi(2);
    for (u32 i = 0; i < 1000; ++i) lots = lots + effect(fx::kSpeed, 0, i);
    const auto made = [](const Bytes& list) {
        item::PatchBuilder b;
        b.set(comp::kConsumable, consumable(1.0f, 1, kEatSound, 1, list));
        item::PatchId id = 0;
        EXPECT_EQ(b.build(id), Verdict::kOk);
        return ItemStack(it::kStone, 1, id);
    };
    const ItemStack leaper = made(vi(2000) + leaps), giver = made(vi(2) + vi(0) + vi(1000) + lots + f32(1.0f) + vi(2));
    u32 leapt = 0, done = 0;
    for (walk = item::edible_of(leaper).effects; walk.next(c, room); ++done)
        leapt += c.kind == item::consume_effect::kTeleportRandomly;
    EXPECT_EQ(leapt, item::kMostLeaps);
    EXPECT_LE(done, item::kMostConsumeEffects);
    walk = item::edible_of(giver).effects;
    ASSERT_TRUE(walk.next(c, room));
    EXPECT_EQ(c.given.size(), item::kMostGiven);
    ASSERT_TRUE(walk.next(c, room));  // ...and what stands behind them is still found
    EXPECT_EQ(c.kind, item::consume_effect::kClearAllEffects);
}

// Item.getUseDuration, and which classes have a `use` of their own.
TEST(PatchedConsumable, AClassGoesBeforeTheComponents) {
    EXPECT_FALSE(item::uses_itself(ItemStack(it::kStone, 1)) || item::uses_itself(ItemStack(it::kPotion, 1)) ||
                 item::uses_itself(ItemStack(it::kShears, 1)) || item::uses_itself(ItemStack(it::kShield, 1)));
    for (const u32 own :
         {it::kSnowball, it::kBow, it::kBucket, it::kWaterBucket, it::kWrittenBook, it::kWritableBook, it::kSplashPotion,
          it::kPigSpawnEgg, it::kLilyPad, it::kGoatHorn, it::kSpyglass, it::kTrident, it::kBundle})
        EXPECT_TRUE(item::uses_itself(ItemStack(own, 1))) << own;
    EXPECT_EQ(item::use_duration(ItemStack(it::kStone, 1)), 0);
    EXPECT_EQ(item::use_duration(ItemStack(it::kApple, 1)), 32);
    EXPECT_EQ(item::use_duration(ItemStack(it::kShield, 1)), 72000);
    EXPECT_EQ(item::use_duration(ItemStack(it::kIronSpear, 1)), 72000);
    EXPECT_EQ(item::use_duration(ItemStack(it::kSpyglass, 1)), 1200);
    EXPECT_EQ(item::use_duration(ItemStack(it::kEnderEye, 1)), 0);
    EXPECT_EQ(item::use_duration(stack("{id:bow,components:{consumable:{}}}")), 72000);    // BowItem's own
    EXPECT_EQ(item::use_duration(stack("{id:shield,components:{consumable:{}}}")), 32);    // Item's: the first of the three
    EXPECT_EQ(item::use_duration(stack("{id:snowball,components:{consumable:{}}}")), 32);  // it is thrown, and that takes time
}

// FoodData.add of what a stack may say: a sum that wraps, and what is no number.
TEST(PatchedConsumable, NoFoodLeavesAPlayerWithNonsense) {
    server::Food f{10, 1.0f, 0.0f, 0};
    server::food_add(f, INT32_MAX, 5.0f);
    EXPECT_EQ(f.level, 0);  // "Mth.clamp(food + foodLevel, 0, 20)", in ints that wrap
    EXPECT_EQ(f.saturation, 0.0f);
    f = {10, 1.0f, 0.0f, 0};
    server::food_add(f, 1, kNaN);
    EXPECT_EQ(f.saturation, 1.0f);
    server::food_add(f, 1, kInf);
    EXPECT_EQ(f.saturation, 12.0f);
    server::food_add(f, 0, -kInf);
    EXPECT_EQ(f.saturation, 0.0f);
}

}  // namespace
