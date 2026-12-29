// SPDX-License-Identifier: GPL-3.0-or-later
// The components a stack goes by - what is eaten, worn, mined with - as a patch says them: the bytes of their StreamCodecs and
// the tags of their Codecs, written by hand from the classes of the 26.4 jar, and what a stack that has them answers.
#include <gtest/gtest.h>

#include <cfloat>
#include <cmath>
#include <limits>

#include "item/combat.hpp"
#include "item/equippable.hpp"
#include "item/food.hpp"
#include "item/patched.hpp"
#include "item/recipes.hpp"
#include "item/tool.hpp"
#include "item/using.hpp"
#include "proto/tags.hpp"
#include "server/items/food.hpp"
#include "server/items/loot.hpp"
#include "server/mobs/pickup.hpp"
#include "stack_bytes.hpp"

#include PROTO_GEN_DAMAGE_HPP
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
namespace loot = server::loot;
namespace sound = proto::gen::sound;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN(), kInf = std::numeric_limits<float>::infinity();

// ---------------------------------------------------------------------------- food, consumable, use_remainder

// Consumable.STREAM_CODEC: seconds, ItemUseAnimation, Holder<SoundEvent> or none (a bool ahead of it), crumbs, a list of
// ConsumeEffects.
Bytes consumable(float seconds, u32 animation, const Bytes& heard, u8 crumbs, const Bytes& effects) {
    return f32(seconds) + vi(animation) + heard + Bytes{crumbs} + effects;
}
const Bytes kEatSound = Bytes{1} + vi(sound::kEntityGenericEat + 1), kSilent = {0};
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
    const Bytes named = consumable(1.0f, 1, Bytes{1} + vi(0) + str("my:gulp") + Bytes{1} + f32(8.0f), 1, vi(0));
    expect_kept(comp::kConsumable, named, named);
    EXPECT_EQ(kept(comp::kConsumable, consumable(1.0f, 1, Bytes{1} + vi(sound::kCount + 1), 1, vi(0))).verdict,
              Verdict::kMalformed);
    // None: it is eaten in silence.
    const Bytes silent = consumable(1.6f, 1, kSilent, 1, vi(0));
    expect_kept(comp::kConsumable, silent, silent);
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

// An effect with another hidden under it, and one under that: kept as they came, unlike a potion's; who eats it has the first.
TEST(PatchedConsumable, WhatIsHiddenUnderAnEffect) {
    const Bytes third = Bytes{1} + vi(0) + vi(900) + Bytes{0, 1, 1, 0},
                second = Bytes{1} + vi(1) + vi(500) + Bytes{0, 1, 1} + third;
    const auto gives = [](const Bytes& hidden) {
        return consumable(1.0f, 1, kEatSound, 1,
                          vi(1) + vi(0) + vi(2) + effect(fx::kSpeed, 2, 10, hidden) + effect(fx::kPoison, 0, 7) + f32(1.0f));
    };
    for (const Bytes& hidden : {second, third}) expect_kept(comp::kConsumable, gives(hidden), gives(hidden));
    Bytes deep = {0};
    for (u32 i = 0; i < 20; ++i) deep = Bytes{1} + vi(1) + vi(500) + Bytes{0, 1, 1} + deep;
    EXPECT_EQ(kept(comp::kConsumable, gives(deep)).verdict, Verdict::kUnsupported);
    const char* const said =
        "{on_consume_effects:[{type:apply_effects,effects:[{id:speed,duration:10,amplifier:2,hidden_effect:{duration:500}},{id:"
        "poison,duration:7}]}]}";
    EXPECT_NE(through(comp::kConsumable, said).find("hidden_effect:{duration:500"), std::string::npos)
        << through(comp::kConsumable, said);
    item::ConsumeEffects effects = item::edible_of(stack(std::string("{id:stone,components:{consumable:") + said + "}}")).effects;
    item::ConsumeEffect one;
    std::vector<item::EffectInstance> room;
    ASSERT_TRUE(effects.next(one, room));
    ASSERT_EQ(one.given.size(), 2u);
    EXPECT_TRUE(one.given[0].effect == fx::kSpeed && one.given[0].duration == 10 && one.given[1].effect == fx::kPoison &&
                one.given[1].duration == 7);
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
        "{sound:\"minecraft:entity.generic.eat\"}");  // (a sound that is not said is none)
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
    EXPECT_EQ(hash_of(comp::kConsumable, "{sound:\"entity.generic.eat\"}"), 0xa4579321u);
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
    EXPECT_FALSE(e.sound);
    EXPECT_EQ(item::edible_of(stack("{id:stone,components:{consumable:{sound:\"entity.pig.ambient\"}}}")).sound.id,
              sound::kEntityPigAmbient);
    EXPECT_EQ(item::edible_of(ItemStack(it::kApple, 1)).sound.id, sound::kEntityGenericEat);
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
    EXPECT_EQ(f.level, 0);  // "Math.clamp(food + foodLevel, 0, 20)", in ints that wrap
    EXPECT_EQ(f.saturation, 0.0f);
    f = {10, 1.0f, 0.0f, 0};
    server::food_add(f, 1, kNaN);
    EXPECT_EQ(f.saturation, 1.0f);
    server::food_add(f, 1, kInf);
    EXPECT_EQ(f.saturation, 12.0f);
    server::food_add(f, 0, -kInf);
    EXPECT_EQ(f.saturation, 0.0f);
}

// ---------------------------------------------------------------------------- equippable

namespace equip = item::equip;
namespace et = proto::gen::entity_type;

// Equippable.STREAM_CODEC. `slot`: EquipmentSlot.getId, which is not its ordinal: 5 is the off hand, 4 the head.
Bytes equippable(u32 slot, const Bytes& heard, const Bytes& look, const Bytes& eyes, const Bytes& whom, const Bytes& five,
                 const Bytes& shorn) {
    return vi(slot) + heard + look + eyes + whom + five + shorn;
}
// Both sounds are optional: a bool ahead of each.
const Bytes kNone = {0}, kGeneric = Bytes{1} + vi(sound::kItemArmorEquipGeneric + 1),
            kSnip = Bytes{1} + vi(sound::kItemShearsSnip + 1);

TEST(PatchedEquippable, AClientsBytes) {
    const Bytes plain = equippable(4, kGeneric, kNone, kNone, kNone, {1, 1, 1, 0, 0}, kSnip);
    expect_kept(comp::kEquippable, plain, plain);
    const Bytes all = equippable(6, Bytes{1} + vi(0) + str("my:clink") + Bytes{0}, Bytes{1} + str("my:look"),
                                 Bytes{1} + str("my:eyes"), Bytes{1} + vi(3) + vi(et::kPig) + vi(et::kPlayer), {0, 0, 0, 1, 1},
                                 Bytes{1} + vi(0) + str("a:b") + Bytes{1} + f32(2.0f));
    expect_kept(comp::kEquippable, all, all);
    const Bytes silent = equippable(4, kNone, kNone, kNone, kNone, {1, 1, 1, 0, 0}, kNone);
    expect_kept(comp::kEquippable, silent, silent);
    const Bytes tagged =
        equippable(7, kGeneric, kNone, kNone, Bytes{1} + vi(0) + str("minecraft:can_equip_saddle"), {1, 1, 1, 0, 0}, kSnip);
    expect_kept(comp::kEquippable, tagged, tagged);
    // A slot that is none is the first (ByIdMap ... ZERO); a flag is one whatever it says.
    expect_kept(comp::kEquippable, equippable(8, kGeneric, kNone, kNone, kNone, {9, 1, 1, 0, 0}, kSnip),
                equippable(0, kGeneric, kNone, kNone, kNone, {1, 1, 1, 0, 0}, kSnip));
    EXPECT_EQ(kept(comp::kEquippable, equippable(4, kGeneric, Bytes{1} + str("Not An Id"), kNone, kNone, {1, 1, 1, 0, 0}, kSnip))
                  .verdict,
              Verdict::kMalformed);
    EXPECT_EQ(
        kept(comp::kEquippable, equippable(4, kGeneric, kNone, kNone, Bytes{1} + vi(2) + vi(et::kCount), {1, 1, 1, 0, 0}, kSnip))
            .verdict,
        Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kEquippable,
                   equippable(4, kGeneric, kNone, kNone, Bytes{1} + vi(0) + str("minecraft:none"), {1, 1, 1, 0, 0}, kSnip))
                  .verdict,
              Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kEquippable, equippable(4, kGeneric, kNone, kNone, kNone, {1, 1, 1, 0, 0}, {})).verdict,
              Verdict::kMalformed);
}

TEST(PatchedEquippable, AsTags) {
    EXPECT_EQ(through(comp::kEquippable, "{slot:head}"), "{slot:\"head\"}");
    EXPECT_EQ(
        through(comp::kEquippable,
                "{slot:offhand,equip_sound:\"item.armor.equip_generic\",dispensable:1b,swappable:1b,damage_on_hurt:1b,"
                "equip_on_interact:0b,can_be_sheared:0b,shearing_sound:\"item.shears.snip\"}"),
        "{equip_sound:\"minecraft:item.armor.equip_generic\",shearing_sound:\"minecraft:item.shears.snip\",slot:\"offhand\"}");
    EXPECT_EQ(through(comp::kEquippable,
                      "{slot:body,equip_sound:{sound_id:x},asset_id:look,camera_overlay:\"a:eyes\",allowed_entities:pig,"
                      "dispensable:0b,swappable:0b,damage_on_hurt:0b,equip_on_interact:1b,can_be_sheared:1b,"
                      "shearing_sound:\"entity.pig.ambient\"}"),
              "{allowed_entities:\"minecraft:pig\",asset_id:\"minecraft:look\",camera_overlay:\"a:eyes\",can_be_sheared:1b,"
              "damage_on_hurt:0b,"
              "dispensable:0b,equip_on_interact:1b,equip_sound:{sound_id:\"minecraft:x\"},shearing_sound:\"minecraft:entity.pig."
              "ambient\","
              "slot:\"body\",swappable:0b}");
    EXPECT_EQ(through(comp::kEquippable, "{slot:saddle,allowed_entities:\"#can_equip_saddle\"}"),
              "{allowed_entities:\"#minecraft:can_equip_saddle\",slot:\"saddle\"}");
    for (const char* wrong :
         {"{}", "{slot:hat}", "{slot:0}", "{slot:head,asset_id:\"No No\"}", "{slot:head,allowed_entities:nobody}",
          "{slot:head,allowed_entities:\"#nobodies\"}", "{slot:head,swappable:x}", "{slot:head,equip_sound:\"no.sound\"}"})
        EXPECT_EQ(through(comp::kEquippable, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kEquippable,
                      "{slot:body,equip_sound:{sound_id:\"my:clink\"},asset_id:\"my:look\",camera_overlay:\"my:eyes\","
                      "allowed_entities:[pig,player],dispensable:0b,can_be_sheared:1b,shearing_sound:\"entity.pig.ambient\"}"),
              0x38b7e9e9u);
}

TEST(PatchedEquippable, WhereAStackIsWornAndByWhom) {
    // A stone on the head, a helmet on the feet, a sword in the off hand: every slot by its id.
    static constexpr std::pair<const char*, u32> kSlots[] = {
        {"mainhand", equip::kMainhand}, {"offhand", equip::kOffhand}, {"feet", equip::kFeet}, {"legs", equip::kLegs},
        {"chest", equip::kChest},       {"head", equip::kHead},       {"body", equip::kBody}, {"saddle", equip::kSaddle}};
    for (const auto& [name, slot] : kSlots) {
        const ItemStack worn = stack(std::string("{id:stone,components:{equippable:{slot:") + name + "}}}");
        EXPECT_EQ(worn.equip_slot(), slot) << name;
        // As it is where it says nothing else.
        EXPECT_TRUE(item::swappable(worn) && item::wears_when_hurt(worn) && item::dispensable(worn) && worn.players_may_wear());
        EXPECT_FALSE(item::put_on_others(worn) || item::shorn_off(worn));
        EXPECT_FALSE(item::equip_sound(worn) || item::shearing_sound(worn));  // (what says none is put on in silence)
        EXPECT_TRUE(fits(worn, et::kPlayer) && fits(worn, et::kCow));
    }
    const ItemStack odd = stack(
        "{id:saddle,components:{equippable:{slot:head,equip_sound:{sound_id:\"my:clink\"},allowed_entities:[player,cow],"
        "dispensable:0b,swappable:0b,damage_on_hurt:0b,equip_on_interact:1b,can_be_sheared:1b,shearing_sound:{sound_id:\"my:"
        "off\"}}}}");
    EXPECT_EQ(odd.equip_slot(), equip::kHead);
    EXPECT_FALSE(item::swappable(odd) || item::wears_when_hurt(odd) || item::dispensable(odd));
    EXPECT_TRUE(item::put_on_others(odd) && item::shorn_off(odd));
    EXPECT_TRUE(odd.players_may_wear() && fits(odd, et::kPlayer) && fits(odd, et::kCow) &&
                !fits(odd, et::kPig));  // (a saddle fits a pig)
    EXPECT_EQ(item::equip_sound(odd).name, "my:clink");
    EXPECT_EQ(item::shearing_sound(odd).name, "my:off");
    const ItemStack saddled = stack("{id:stone,components:{equippable:{slot:saddle,allowed_entities:\"#can_equip_saddle\"}}}");
    EXPECT_TRUE(fits(saddled, et::kPig) && fits(saddled, et::kStrider) && !fits(saddled, et::kCow) &&
                !saddled.players_may_wear());
    // Another patch leaves the item's own; one that takes it away leaves nothing.
    const ItemStack worn = stack("{id:diamond_helmet,components:{damage:5}}"),
                    bare = stack("{id:saddle,components:{\"!equippable\":{}}}");
    EXPECT_EQ(worn.equip_slot(), equip::kHead);
    EXPECT_EQ(item::equip_sound(worn).id, world::item_info(it::kDiamondHelmet).equip_sound);
    EXPECT_TRUE(item::wears_when_hurt(worn));
    EXPECT_EQ(bare.equip_slot(), item::kNoEquipSlot);
    EXPECT_FALSE(item::put_on_others(bare) || item::shorn_off(bare));
    // An elytra is glided with where it is worn (LivingEntity.canGlideUsing) - as anything is that says so.
    const ItemStack kite = stack("{id:stone,components:{glider:{},equippable:{slot:legs}}}");
    EXPECT_TRUE(item::can_glide_with(kite, equip::kLegs) && !item::can_glide_with(kite, equip::kChest));
}

// ---------------------------------------------------------------------------- tool

u32 block_named(const char* name) { return world::find_block(name); }

TEST(PatchedTool, AClientsBytes) {
    const u32 stone = block_named("minecraft:stone"), dirt = block_named("minecraft:dirt");
    const Bytes tail = f32(1.0f) + vi(1) + Bytes{1};
    // Tool.Rule: a set of blocks, perhaps a speed, perhaps whether they drop.
    const Bytes tagged = vi(0) + str("minecraft:mineable/pickaxe") + Bytes{1} + f32(8.0f) + Bytes{1, 1};
    const Bytes two = vi(3) + vi(stone) + vi(dirt) + Bytes{0, 1, 0}, none = vi(1) + Bytes{1} + f32(FLT_MAX) + Bytes{0};
    const Bytes all = vi(3) + tagged + two + none + f32(-2.5f) + vi(0x7FFFFFFF) + Bytes{0};
    expect_kept(comp::kTool, all, all);
    expect_kept(comp::kTool, vi(0) + tail, vi(0) + tail);
    // The speed of what no rule names is any float.
    const Bytes odd = vi(0) + f32(kInf) + vi(0) + Bytes{1};
    expect_kept(comp::kTool, odd, odd);
    const auto rule = [&](const Bytes& r) { return kept(comp::kTool, vi(1) + r + tail).verdict; };
    for (const float speed : {0.0f, -1.0f, kNaN, kInf})
        EXPECT_EQ(rule(vi(1) + Bytes{1} + f32(speed) + Bytes{0}), Verdict::kMalformed) << speed;
    EXPECT_EQ(rule(vi(2) + vi(world::state::kBlockCount) + Bytes{0, 0}), Verdict::kMalformed);
    EXPECT_EQ(rule(vi(0) + str("minecraft:no_such_tag") + Bytes{0, 0}), Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kTool, vi(0) + f32(1.0f) + vi(0xFFFFFFFF) + Bytes{1}).verdict, Verdict::kMalformed);  // NON_NEGATIVE_INT
    EXPECT_EQ(kept(comp::kTool, vi(2) + tagged).verdict, Verdict::kMalformed);
    // More of them than a stack is kept with (kMostToolBytes): whoever digs has them compared every tick.
    const auto rules = [&](u32 n) {
        Bytes b = vi(n);
        for (u32 i = 0; i < n; ++i) b.insert(b.end(), {1, 0, 0});
        return b + tail;
    };
    EXPECT_EQ(kept(comp::kTool, rules(20000)).verdict, Verdict::kOk);
    EXPECT_EQ(kept(comp::kTool, rules(30000)).verdict, Verdict::kUnsupported);
}

TEST(PatchedTool, AsTags) {
    EXPECT_EQ(through(comp::kTool, "{rules:[]}"), "{rules:[]}");
    EXPECT_EQ(through(comp::kTool, "{rules:[],default_mining_speed:1f,damage_per_block:1,can_destroy_blocks_in_creative:1b}"),
              "{rules:[]}");
    EXPECT_EQ(
        through(comp::kTool,
                "{rules:[{blocks:\"#mineable/pickaxe\",speed:8,correct_for_drops:1b},{blocks:stone,correct_for_drops:0b},"
                "{blocks:[stone,dirt],speed:2.5}],default_mining_speed:-2,damage_per_block:0,can_destroy_blocks_in_creative:0b}"),
        "{can_destroy_blocks_in_creative:0b,damage_per_block:0,default_mining_speed:-2.0f,rules:[{blocks:\"#minecraft:mineable/"
        "pickaxe\","
        "correct_for_drops:1b,speed:8.0f},{blocks:\"minecraft:stone\",correct_for_drops:0b},{blocks:[\"minecraft:stone\","
        "\"minecraft:dirt\"],speed:2.5f}]}");
    for (const char* wrong :
         {"{}", "{rules:{}}", "{rules:[{}]}", "{rules:[{blocks:nothing}]}", "{rules:[{blocks:stone,speed:0}]}",
          "{rules:[{blocks:stone,speed:x}]}", "{rules:[],damage_per_block:-1}", "{rules:[],default_mining_speed:x}", "5"})
        EXPECT_EQ(through(comp::kTool, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kTool, "{rules:[]}"), 0x37de0062u);
    EXPECT_EQ(hash_of(comp::kTool,
                      "{rules:[{blocks:\"#mineable/pickaxe\",speed:8f,correct_for_drops:1b},{blocks:cobweb,speed:15f},"
                      "{blocks:[stone,dirt],correct_for_drops:0b}],default_mining_speed:2f,damage_per_block:3,"
                      "can_destroy_blocks_in_creative:0b}"),
              0xf6885611u);
}

TEST(PatchedTool, WhatItMinesAndHowItWears) {
    const u32 stone = block_named("minecraft:stone"), dirt = block_named("minecraft:dirt"),
              cobweb = block_named("minecraft:cobweb"), obsidian = block_named("minecraft:obsidian"),
              torch = block_named("minecraft:torch"), fire = block_named("minecraft:fire");
    // The first rule that has a speed says it, the first that says whether it drops says that; what none names is the tool's.
    const ItemStack stick = stack(
        "{id:stick,components:{tool:{rules:[{blocks:[obsidian],correct_for_drops:0b},{blocks:\"#mineable/pickaxe\",speed:8f,"
        "correct_for_drops:1b},{blocks:[stone,dirt],speed:2f},{blocks:cobweb,speed:0.5f}],default_mining_speed:3f,damage_per_"
        "block:7}}}");
    EXPECT_TRUE(item::has_tool(stick));
    EXPECT_EQ(item::mining_speed(stick, stone), 8.0f);
    EXPECT_EQ(item::mining_speed(stick, dirt), 2.0f);
    EXPECT_EQ(item::mining_speed(stick, cobweb), 0.5f);
    EXPECT_EQ(item::mining_speed(stick, torch), 3.0f);
    EXPECT_EQ(item::mining_speed(stick, obsidian), 8.0f);
    EXPECT_TRUE(item::correct_for_drops(stick, stone));
    EXPECT_FALSE(item::correct_for_drops(stick, obsidian) || item::correct_for_drops(stick, dirt) ||
                 item::correct_for_drops(stick, torch));
    EXPECT_TRUE(item::can_destroy_block(stick, true));
    EXPECT_EQ(item::mining_wear(stick, stone), 7);
    EXPECT_EQ(item::mining_wear(stick, torch), 0);  // "state.getDestroySpeed(level, pos) != 0.0f"
    // Worn, it is another patch and the same tool.
    const ItemStack worn = stack(
        "{id:stick,components:{damage:1,max_damage:9,max_stack_size:1,tool:{rules:[],default_mining_speed:5f,"
        "damage_per_block:0,can_destroy_blocks_in_creative:0b}}}");
    EXPECT_EQ(item::mining_speed(worn, stone), 5.0f);
    EXPECT_EQ(item::mining_wear(worn, stone), 0);
    EXPECT_FALSE(item::correct_for_drops(worn, stone) || item::can_destroy_block(worn, true));
    EXPECT_TRUE(item::can_destroy_block(worn, false));
    // An item's own under another patch, taken away, and set over: shears wear by their class, whatever tool they have.
    const ItemStack pickaxe = stack("{id:iron_pickaxe,components:{damage:5}}"),
                    blunt = stack("{id:iron_pickaxe,components:{\"!tool\":{}}}"),
                    shears = stack("{id:shears,components:{tool:{rules:[],damage_per_block:2}}}");
    EXPECT_EQ(item::mining_speed(pickaxe, stone), 6.0f);
    EXPECT_TRUE(item::correct_for_drops(pickaxe, stone));
    EXPECT_FALSE(item::has_tool(blunt));
    EXPECT_EQ(item::mining_speed(blunt, stone), 1.0f);
    EXPECT_EQ(item::mining_wear(shears, torch), 2);
    EXPECT_EQ(item::mining_wear(shears, fire), 0);
}

// Of a hundred tools each is its own, asked in turn: what is made of one is kept by all that it says, and by nothing less.
TEST(PatchedTool, ManyToolsAreNotMistakenForEachOther) {
    const u32 stone = block_named("minecraft:stone"), dirt = block_named("minecraft:dirt");
    std::vector<ItemStack> tools;
    for (u32 i = 0; i < 200; ++i)
        tools.push_back(stack("{id:stick,components:{tool:{rules:[{blocks:stone,speed:" + std::to_string(i + 1) +
                              "f}],default_mining_speed:" + std::to_string(i + 1000) + "f}}}"));
    for (u32 round = 0; round < 3; ++round)
        for (u32 i = 0; i < tools.size(); ++i) {
            EXPECT_EQ(item::mining_speed(tools[i], stone), static_cast<float>(i + 1));
            EXPECT_EQ(item::mining_speed(tools[i], dirt), static_cast<float>(i + 1000));
        }
}

// Tags are read anew (/reload), and the new ones may lie where the old ones did: a tool goes by those there are.
TEST(PatchedTool, ItsTagsAreThoseOfNow) {
    const u32 stone = block_named("minecraft:stone"), dirt = block_named("minecraft:dirt");
    const ItemStack stick = stack("{id:stick,components:{tool:{rules:[{blocks:\"#mineable/pickaxe\",speed:7}]}}}");
    EXPECT_EQ(item::mining_speed(stick, stone), 7.0f);
    EXPECT_EQ(item::mining_speed(stick, dirt), 1.0f);
    alignas(proto::Tags) unsigned char place[sizeof(proto::Tags)];
    u64 number = proto::tags().number();
    EXPECT_EQ(number, 0u) << "the jar's";
    for (const u32 block : {dirt, stone, dirt}) {
        std::vector<proto::Tags::Registry> all(1);
        all[0] = {"minecraft:block", {{"minecraft:mineable/pickaxe", {block}}}};
        auto* const tags = new (place) proto::Tags(std::move(all));
        proto::t_tags = tags;
        EXPECT_GT(tags->number(), number);
        number = tags->number();
        EXPECT_EQ(item::mining_speed(stick, block), 7.0f);
        EXPECT_EQ(item::mining_speed(stick, block == dirt ? stone : dirt), 1.0f);
        proto::t_tags = nullptr;
        tags->~Tags();
    }
    EXPECT_EQ(item::mining_speed(stick, stone), 7.0f);
}

// ---------------------------------------------------------------------------- damage_resistant

TEST(PatchedResistance, ByATagByAListAndByNothing) {
    namespace dmg = proto::gen::damage;
    const Bytes tagged = vi(0) + str("minecraft:is_fire"), two = vi(3) + vi(dmg::kFall) + vi(dmg::kLava), none = vi(1);
    for (const Bytes& b : {tagged, two, none}) expect_kept(comp::kDamageResistant, b, b);
    EXPECT_EQ(kept(comp::kDamageResistant, vi(0) + str("minecraft:is_nothing")).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kDamageResistant, vi(2) + vi(dmg::kCount)).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kDamageResistant, {}).verdict, Verdict::kMalformed);
    EXPECT_EQ(through(comp::kDamageResistant, "{types:\"#is_fire\"}"), "{types:\"#minecraft:is_fire\"}");
    EXPECT_EQ(through(comp::kDamageResistant, "{types:[fall]}"), "{types:\"minecraft:fall\"}");
    EXPECT_EQ(through(comp::kDamageResistant, "{types:[]}"), "{types:[]}");
    for (const char* wrong : {"{}", "{types:hunger}", "{types:\"#is_nothing\"}", "{types:5}", "\"#is_fire\""})
        EXPECT_EQ(through(comp::kDamageResistant, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kDamageResistant, "{types:\"#is_fire\"}"), 0x61ffe01cu);
    EXPECT_EQ(hash_of(comp::kDamageResistant, "{types:[fall,lava]}"), 0x69d01cadu);

    const auto resists = [](const ItemStack& s, std::initializer_list<u32> what) {
        for (const u32 type :
             {dmg::kFall, dmg::kLava, dmg::kInFire, dmg::kOnFire, dmg::kExplosion, dmg::kPlayerExplosion, dmg::kCactus})
            EXPECT_EQ(item::resists(s, type), std::find(what.begin(), what.end(), type) != what.end()) << dmg::kTypes[type].name;
    };
    resists(ItemStack(it::kStone, 1), {});
    resists(ItemStack(), {});
    resists(ItemStack(it::kNetheriteIngot, 1), {dmg::kLava, dmg::kInFire, dmg::kOnFire});
    resists(ItemStack(it::kNetherStar, 1), {dmg::kExplosion, dmg::kPlayerExplosion});
    resists(stack("{id:netherite_ingot,components:{damage:1}}"), {dmg::kLava, dmg::kInFire, dmg::kOnFire});
    resists(stack("{id:netherite_ingot,components:{\"!damage_resistant\":{}}}"), {});
    resists(stack("{id:netherite_ingot,components:{damage_resistant:{types:[cactus,fall]}}}"), {dmg::kCactus, dmg::kFall});
    resists(stack("{id:stone,components:{damage_resistant:{types:\"#is_explosion\"}}}"),
            {dmg::kExplosion, dmg::kPlayerExplosion});
}

// ---------------------------------------------------------------------------- use_cooldown

TEST(PatchedCooldown, HowLongAndOfWhichGroup) {
    const Bytes alone = f32(1.5f) + Bytes{0}, shared = f32(0.001f) + Bytes{1} + str("my:group");
    expect_kept(comp::kUseCooldown, alone, alone);
    expect_kept(comp::kUseCooldown, shared, shared);
    for (const float seconds : {0.0f, -1.0f, kNaN, kInf})
        EXPECT_EQ(kept(comp::kUseCooldown, f32(seconds) + Bytes{0}).verdict, Verdict::kMalformed) << seconds;
    EXPECT_EQ(kept(comp::kUseCooldown, f32(1.0f) + Bytes{1} + str("No Name")).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kUseCooldown, f32(1.0f)).verdict, Verdict::kMalformed);
    EXPECT_EQ(through(comp::kUseCooldown, "{seconds:2}"), "{seconds:2.0f}");
    EXPECT_EQ(through(comp::kUseCooldown, "{seconds:2,cooldown_group:pearls}"),
              "{cooldown_group:\"minecraft:pearls\",seconds:2.0f}");
    for (const char* wrong : {"{}", "{seconds:0}", "{seconds:x}", "{seconds:1,cooldown_group:\"A B\"}", "3"})
        EXPECT_EQ(through(comp::kUseCooldown, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kUseCooldown, "{seconds:1.5f,cooldown_group:\"my:group\"}"), 0xbe50cf44u);

    // "(int) (seconds * 20.0f)": of a stack that says it, whatever is made of the item.
    EXPECT_EQ(item::use_cooldown(stack("{id:stone,components:{use_cooldown:{seconds:1.5f}}}")), 30);
    EXPECT_EQ(item::use_cooldown(stack("{id:ender_pearl,components:{use_cooldown:{seconds:0.01f}}}")), 0);
    EXPECT_EQ(item::use_cooldown(stack("{id:ender_pearl,components:{use_cooldown:{seconds:3e38f}}}")), INT32_MAX);
    EXPECT_EQ(item::use_cooldown(stack("{id:ender_pearl,components:{\"!use_cooldown\":{}}}")), item::kNoCooldown);
    EXPECT_EQ(item::use_cooldown(stack("{id:ender_pearl,components:{damage:1}}")), 20);
    EXPECT_EQ(item::use_cooldown(ItemStack(it::kStone, 1)), item::kNoCooldown);
    EXPECT_EQ(item::use_cooldown(ItemStack()), item::kNoCooldown);
    // ItemCooldowns.getCooldownGroup: the item, or what the stack says - which may be another item's.
    const ItemStack shares = stack("{id:stone,components:{use_cooldown:{seconds:1f,cooldown_group:\"my:group\"}}}"),
                    pearly = stack("{id:stone,components:{use_cooldown:{seconds:1f,cooldown_group:\"ender_pearl\"}}}"),
                    plain = stack("{id:stone,components:{use_cooldown:{seconds:1f}}}");
    EXPECT_EQ(item::cooldown_group(shares).id(), "my:group");
    EXPECT_EQ(item::cooldown_group(pearly).item, it::kEnderPearl);
    EXPECT_EQ(item::cooldown_group(pearly).id(), "minecraft:ender_pearl");
    EXPECT_TRUE(item::cooldown_group(pearly).name.empty());
    EXPECT_EQ(item::cooldown_group(plain).id(), "minecraft:stone");
    EXPECT_EQ(item::cooldown_group(ItemStack(it::kEnderPearl, 1)).id(), "minecraft:ender_pearl");
}

// ---------------------------------------------------------------------------- weapon

TEST(PatchedWeapon, WhatAHitWearsAndForHowLongAShieldIsDown) {
    const Bytes both = vi(7) + f32(2.5f), none = vi(0) + f32(0.0f), most = vi(0x7FFFFFFF) + f32(FLT_MAX);
    for (const Bytes& b : {both, none, most}) expect_kept(comp::kWeapon, b, b);
    EXPECT_EQ(kept(comp::kWeapon, vi(0xFFFFFFFF) + f32(0.0f)).verdict, Verdict::kMalformed);  // NON_NEGATIVE_INT
    for (const float seconds : {-1.0f, kNaN, kInf})
        EXPECT_EQ(kept(comp::kWeapon, vi(1) + f32(seconds)).verdict, Verdict::kMalformed) << seconds;
    EXPECT_EQ(kept(comp::kWeapon, vi(1)).verdict, Verdict::kMalformed);
    EXPECT_EQ(through(comp::kWeapon, "{}"), "{}");
    EXPECT_EQ(through(comp::kWeapon, "{item_damage_per_attack:1,disable_blocking_for_seconds:0f}"), "{}");
    EXPECT_EQ(through(comp::kWeapon, "{item_damage_per_attack:0,disable_blocking_for_seconds:5}"),
              "{disable_blocking_for_seconds:5.0f,item_damage_per_attack:0}");
    for (const char* wrong :
         {"{item_damage_per_attack:-1}", "{disable_blocking_for_seconds:-1f}", "{item_damage_per_attack:x}", "5"})
        EXPECT_EQ(through(comp::kWeapon, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kWeapon, "{}"), 0xc574b4c8u);
    EXPECT_EQ(hash_of(comp::kWeapon, "{item_damage_per_attack:3,disable_blocking_for_seconds:1.5f}"), 0xc14ffaa3u);

    const item::Weapon stick =
        item::weapon_of(stack("{id:stick,components:{weapon:{item_damage_per_attack:4,disable_blocking_for_seconds:2f}}}"));
    EXPECT_TRUE(stick.is);
    EXPECT_EQ(stick.wear_per_attack, 4);
    EXPECT_EQ(stick.disables_blocking, 2.0f);
    EXPECT_TRUE(item::weapon_of(stack("{id:iron_axe,components:{damage:1}}")).is);
    EXPECT_EQ(item::weapon_of(stack("{id:iron_axe,components:{damage:1}}")).disables_blocking, 5.0f);
    EXPECT_EQ(item::weapon_of(stack("{id:iron_axe,components:{weapon:{}}}")).disables_blocking, 0.0f);
    EXPECT_FALSE(item::weapon_of(stack("{id:iron_axe,components:{\"!weapon\":{}}}")).is);
}

// ---------------------------------------------------------------------------- damage_type

TEST(PatchedDamageType, ByItsNumberAndItsName) {
    namespace dmg = proto::gen::damage;
    expect_kept(comp::kDamageType, vi(dmg::kCactus), vi(dmg::kCactus));
    EXPECT_EQ(kept(comp::kDamageType, vi(dmg::kCount)).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kDamageType, {}).verdict, Verdict::kMalformed);
    EXPECT_EQ(through(comp::kDamageType, "cactus"), "\"minecraft:cactus\"");
    for (const char* wrong : {"nothing_there", "3", "{message_id:x,scaling:never,exhaustion:0}", "\"#is_fire\""})
        EXPECT_EQ(through(comp::kDamageType, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kDamageType, "cactus"), 0x124e9fc4u);
    EXPECT_EQ(item::damage_type_of(stack("{id:stick,components:{damage_type:in_fire}}")), dmg::kInFire);
    EXPECT_EQ(item::damage_type_of(stack("{id:iron_spear,components:{damage:1}}")), dmg::kSpear);
    EXPECT_EQ(item::damage_type_of(stack("{id:iron_spear,components:{damage_type:generic}}")), dmg::kGeneric);
    EXPECT_EQ(item::damage_type_of(stack("{id:iron_spear,components:{\"!damage_type\":{}}}")), item::kHoldersOwn);
}

// ---------------------------------------------------------------------------- attack_range

TEST(PatchedReach, SixNumbersEachToItsMost) {
    const auto reach = [](std::initializer_list<float> v) {
        Bytes b;
        for (const float f : v) b = b + f32(f);
        return b;
    };
    const Bytes all = reach({1.0f, 64.0f, 2.0f, 63.5f, 1.0f, 2.0f}), none = reach({0, 0, 0, 0, 0, 0});
    for (const Bytes& b : {all, none}) expect_kept(comp::kAttackRange, b, b);
    // A least that is over the most is nobody's to refuse: it reaches nothing.
    const Bytes backwards = reach({5, 1, 5, 1, 0, 1});
    expect_kept(comp::kAttackRange, backwards, backwards);
    for (u32 i = 0; i < 6; ++i)
        for (const float wrong : {-0.5f, i < 4 ? 64.5f : i == 4 ? 1.5f : 2.5f, kNaN, kInf}) {
            float v[6] = {0, 3, 0, 5, 0.3f, 1};
            v[i] = wrong;
            EXPECT_EQ(kept(comp::kAttackRange, reach({v[0], v[1], v[2], v[3], v[4], v[5]})).verdict, Verdict::kMalformed)
                << i << ' ' << wrong;
        }
    EXPECT_EQ(kept(comp::kAttackRange, reach({0, 3, 0, 5, 0.3f})).verdict, Verdict::kMalformed);
    EXPECT_EQ(through(comp::kAttackRange, "{}"), "{}");
    EXPECT_EQ(through(comp::kAttackRange,
                      "{min_reach:0f,max_reach:3,min_creative_reach:0,max_creative_reach:5,hitbox_margin:0.3f,mob_factor:1}"),
              "{}");
    EXPECT_EQ(through(comp::kAttackRange, "{min_reach:1,max_reach:20,mob_factor:0.5f}"),
              "{max_reach:20.0f,min_reach:1.0f,mob_factor:0.5f}");
    for (const char* wrong : {"{max_reach:65}", "{min_reach:-1}", "{hitbox_margin:2}", "{mob_factor:3}", "{max_reach:far}", "7"})
        EXPECT_EQ(through(comp::kAttackRange, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kAttackRange, "{max_reach:20f,mob_factor:0.5f}"), 0x901ec1e6u);

    item::combat::Range own;
    const auto of = [&](const char* snbt) { return item::attack_range_of(stack(snbt), own); };
    const item::combat::Range* const far =
        of("{id:stick,components:{attack_range:{min_reach:1f,max_reach:20f,mob_factor:0.5f}}}");
    ASSERT_NE(far, nullptr);
    EXPECT_EQ(far->min_reach, 1.0f);
    EXPECT_EQ(far->max_reach, 20.0f);
    EXPECT_EQ(far->min_creative_reach, 0.0f);
    EXPECT_EQ(far->max_creative_reach, 5.0f);
    EXPECT_EQ(far->hitbox_margin, 0.3f);
    EXPECT_EQ(far->mob_factor, 0.5f);
    EXPECT_EQ(of("{id:stick,components:{damage:1}}"), nullptr);
    EXPECT_EQ(of("{id:iron_spear,components:{\"!attack_range\":{}}}"), nullptr);
    ASSERT_NE(of("{id:iron_spear,components:{damage:1}}"), nullptr);
    EXPECT_EQ(of("{id:iron_spear,components:{damage:1}}")->min_reach, 2.0f);
}

// ---------------------------------------------------------------------------- piercing_weapon

TEST(PatchedStab, WhatItDoesAndHowItSounds) {
    const Bytes own = vi(0) + str("my:swish") + Bytes{1} + f32(4.0f), known = vi(sound::kEntityPigAmbient + 1);
    const Bytes full = Bytes{0, 1, 1} + own + Bytes{1} + known, bare = {1, 0, 0, 0};
    for (const Bytes& b : {full, bare}) expect_kept(comp::kPiercingWeapon, b, b);
    EXPECT_EQ(kept(comp::kPiercingWeapon, {1, 0, 0}).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kPiercingWeapon, Bytes{1, 0, 1} + vi(sound::kCount + 1) + Bytes{0}).verdict, Verdict::kMalformed);
    EXPECT_EQ(through(comp::kPiercingWeapon, "{}"), "{}");
    EXPECT_EQ(through(comp::kPiercingWeapon, "{deals_knockback:1b,dismounts:0b}"), "{}");
    EXPECT_EQ(through(comp::kPiercingWeapon,
                      "{deals_knockback:0b,dismounts:1b,sound:\"entity.pig.ambient\",hit_sound:{sound_id:\"my:swish\"}}"),
              "{deals_knockback:0b,dismounts:1b,hit_sound:{sound_id:\"my:swish\"},sound:\"minecraft:entity.pig.ambient\"}");
    for (const char* wrong : {"{sound:\"no.such\"}", "{dismounts:x}", "{hit_sound:5}", "1"})
        EXPECT_EQ(through(comp::kPiercingWeapon, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kPiercingWeapon, "{dismounts:1b,sound:\"entity.pig.ambient\"}"), 0xdc3d7a11u);

    item::Piercing p;
    const ItemStack stick =
        stack("{id:stick,components:{piercing_weapon:{deals_knockback:0b,dismounts:1b,sound:{sound_id:\"my:swish\",range:4f}}}}");
    ASSERT_TRUE(item::is_piercing(stick) && item::piercing_of(stick, p));
    EXPECT_FALSE(p.deals_knockback);
    EXPECT_TRUE(p.dismounts);
    EXPECT_EQ(p.sound.name, "my:swish");
    EXPECT_TRUE(p.sound.fixed && p.sound.range == 4.0f && !p.hit_sound);
    // Of an item's own; one that a patch took it away from; one whose patch says other things.
    ASSERT_TRUE(item::piercing_of(ItemStack(it::kIronSpear, 1), p));
    EXPECT_TRUE(p.deals_knockback && !p.dismounts && p.sound.id == sound::kItemSpearAttack &&
                p.hit_sound.id == sound::kItemSpearHit);
    const ItemStack none = stack("{id:iron_spear,components:{\"!piercing_weapon\":{}}}"),
                    worn = stack("{id:iron_spear,components:{damage:1}}");
    EXPECT_FALSE(item::is_piercing(none) || item::piercing_of(none, p) || item::is_piercing(ItemStack()) ||
                 item::piercing_of(ItemStack(), p));
    EXPECT_TRUE(item::is_piercing(worn) && item::piercing_of(worn, p));
}

// ---------------------------------------------------------------------------- kinetic_weapon

TEST(PatchedCharge, WhenItTouchesAndWhatItDoes) {
    const auto condition = [](u32 ticks, float speed, float relative) {
        return Bytes{1} + vi(ticks) + f32(speed) + f32(relative);
    };
    const Bytes own = Bytes{1} + vi(0) + str("my:hum") + Bytes{0};
    const Bytes full = vi(5) + vi(3) + condition(7, 1.5f, -2.0f) + Bytes{0} + condition(0x7FFFFFFF, kInf, 0.0f) + f32(0.5f) +
                       f32(-3.0f) + own + Bytes{0};
    const Bytes bare = vi(10) + vi(0) + Bytes{0, 0, 0} + f32(0.0f) + f32(1.0f) + Bytes{0, 0};
    for (const Bytes& b : {full, bare}) expect_kept(comp::kKineticWeapon, b, b);
    const Bytes tail = f32(0.0f) + f32(1.0f) + Bytes{0, 0};
    EXPECT_EQ(kept(comp::kKineticWeapon, vi(0xFFFFFFFF) + vi(0) + Bytes{0, 0, 0} + tail).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kKineticWeapon, vi(0) + vi(0x80000000) + Bytes{0, 0, 0} + tail).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kKineticWeapon, vi(0) + vi(0) + condition(0xFFFFFFFF, 0, 0) + Bytes{0, 0} + tail).verdict,
              Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kKineticWeapon, vi(0) + vi(0) + Bytes{0, 0, 1} + tail).verdict, Verdict::kMalformed);
    EXPECT_EQ(through(comp::kKineticWeapon, "{}"), "{}");
    EXPECT_EQ(through(comp::kKineticWeapon, "{contact_cooldown_ticks:10,delay_ticks:0,forward_movement:0f,damage_multiplier:1f}"),
              "{}");
    EXPECT_EQ(through(comp::kKineticWeapon,
                      "{delay_ticks:4,damage_conditions:{max_duration_ticks:9,min_speed:0,min_relative_speed:2},forward_movement:"
                      "-1,sound:\"entity.pig.ambient\"}"),
              "{damage_conditions:{max_duration_ticks:9,min_relative_speed:2.0f},delay_ticks:4,forward_movement:-1.0f,sound:"
              "\"minecraft:entity.pig.ambient\"}");
    for (const char* wrong : {"{delay_ticks:-1}", "{damage_conditions:{}}", "{damage_conditions:{max_duration_ticks:-1}}",
                              "{dismount_conditions:5}", "{sound:\"no.such\"}", "[]"})
        EXPECT_EQ(through(comp::kKineticWeapon, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kKineticWeapon, "{delay_ticks:4,knockback_conditions:{max_duration_ticks:9,min_speed:2f}}"),
              0x8682427bu);

    item::Kinetic k;
    const ItemStack stick = stack(
        "{id:stick,components:{kinetic_weapon:{contact_cooldown_ticks:2,delay_ticks:4,knockback_conditions:{max_duration_ticks:9,"
        "min_speed:2f},damage_multiplier:3f,sound:{sound_id:\"my:hum\"}}}}");
    ASSERT_TRUE(item::is_kinetic(stick) && item::kinetic_of(stick, k));
    EXPECT_TRUE(k.contact_cooldown_ticks == 2 && k.delay_ticks == 4 && k.damage_multiplier == 3.0f && k.sound.name == "my:hum");
    EXPECT_TRUE(k.knockback.max_duration_ticks == 9 && k.knockback.min_speed == 2.0f && k.dismount.max_duration_ticks == -1 &&
                k.damage.max_duration_ticks == -1);
    EXPECT_EQ(item::use_duration(stick), item::kHeldUp);
    // An item's own - into what another stack's was read into before.
    ASSERT_TRUE(item::kinetic_of(ItemStack(it::kIronSpear, 1), k));
    EXPECT_TRUE(k.contact_cooldown_ticks == 10 && k.delay_ticks == 12 && k.damage.max_duration_ticks == 225 &&
                k.damage_multiplier == 0.95f);
    const ItemStack none = stack("{id:iron_spear,components:{\"!kinetic_weapon\":{}}}");
    EXPECT_FALSE(item::is_kinetic(none) || item::kinetic_of(none, k) || item::is_kinetic(ItemStack()));
    EXPECT_EQ(item::use_duration(none), 0);
}

// ---------------------------------------------------------------------------- blocks_attacks

TEST(PatchedShield, WhatItKeepsOff) {
    namespace dmg = proto::gen::damage;
    const auto reduction = [](float angle, const Bytes& type, float base, float factor) {
        return f32(angle) + type + f32(base) + f32(factor);
    };
    const Bytes head = f32(0.0f) + f32(1.0f), any = {0}, wear = f32(1.0f) + f32(0.0f) + f32(1.0f), none = {0, 0, 0};
    const Bytes full = f32(0.5f) + f32(2.0f) + vi(2) +
                       reduction(180.0f, Bytes{1} + vi(0) + str("minecraft:is_fire"), -1.0f, 0.5f) +
                       reduction(45.0f, Bytes{1} + vi(2) + vi(dmg::kFall), 2.0f, kInf) + f32(3.0f) + f32(-1.0f) + f32(2.0f) +
                       Bytes{1} + vi(3) + vi(dmg::kMagic) + vi(dmg::kCactus) + Bytes{1} + vi(0) + str("my:clang") + Bytes{0} +
                       Bytes{1} + vi(sound::kEntityPigAmbient + 1);
    const Bytes bare = head + vi(1) + reduction(90.0f, any, 0.0f, 1.0f) + wear + none, nothing = head + vi(0) + wear + none;
    for (const Bytes& b : {full, bare, nothing}) expect_kept(comp::kBlocksAttacks, b, b);
    for (const float wrong : {-1.0f, kNaN, kInf}) {
        EXPECT_EQ(kept(comp::kBlocksAttacks, f32(wrong) + f32(1.0f) + vi(0) + wear + none).verdict, Verdict::kMalformed) << wrong;
        EXPECT_EQ(kept(comp::kBlocksAttacks, f32(0.0f) + f32(wrong) + vi(0) + wear + none).verdict, Verdict::kMalformed) << wrong;
        EXPECT_EQ(kept(comp::kBlocksAttacks, head + vi(1) + reduction(wrong, any, 0.0f, 1.0f) + wear + none).verdict,
                  Verdict::kMalformed)
            << wrong;
        EXPECT_EQ(kept(comp::kBlocksAttacks, head + vi(0) + f32(wrong) + f32(0.0f) + f32(1.0f) + none).verdict,
                  Verdict::kMalformed)
            << wrong;
    }
    EXPECT_EQ(kept(comp::kBlocksAttacks, head + vi(1) + reduction(0.0f, any, 0.0f, 1.0f) + wear + none).verdict,
              Verdict::kMalformed);
    EXPECT_EQ(
        kept(comp::kBlocksAttacks, head + vi(1) + reduction(90.0f, Bytes{1} + vi(2) + vi(dmg::kCount), 0.0f, 1.0f) + wear + none)
            .verdict,
        Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kBlocksAttacks, head + vi(5) + reduction(90.0f, any, 0.0f, 1.0f)).verdict, Verdict::kMalformed);
    // Every hit goes through them all: so many are kept, more are refused (kMostReductionBytes).
    const auto many = [&](u32 n) {
        Bytes b = head + vi(n);
        for (u32 i = 0; i < n; ++i) b = b + reduction(90.0f, any, 0.0f, 0.0f);
        return b + wear + none;
    };
    EXPECT_EQ(kept(comp::kBlocksAttacks, many(600)).verdict, Verdict::kOk);
    EXPECT_EQ(kept(comp::kBlocksAttacks, many(700)).verdict, Verdict::kUnsupported);

    EXPECT_EQ(through(comp::kBlocksAttacks, "{}"), "{}");
    EXPECT_EQ(through(comp::kBlocksAttacks,
                      "{damage_reductions:[{horizontal_blocking_angle:90f,base:0,factor:1}],item_damage:{threshold:1,base:0,"
                      "factor:1},block_delay_seconds:0}"),
              "{}");
    EXPECT_EQ(through(comp::kBlocksAttacks, "{damage_reductions:[]}"), "{damage_reductions:[]}");
    EXPECT_EQ(through(comp::kBlocksAttacks,
                      "{block_delay_seconds:0.5f,damage_reductions:[{type:\"#is_fire\",base:-1,factor:0.5f}],item_damage:{"
                      "threshold:3,base:-1,factor:2},bypassed_by:[magic],"
                      "block_sound:{sound_id:\"my:clang\"},disabled_sound:\"entity.pig.ambient\",disable_cooldown_scale:2}"),
              "{block_delay_seconds:0.5f,block_sound:{sound_id:\"my:clang\"},bypassed_by:\"minecraft:magic\",damage_reductions:[{"
              "base:-1.0f,factor:0.5f,type:\"#minecraft:is_fire\"}],"
              "disable_cooldown_scale:2.0f,disabled_sound:\"minecraft:entity.pig.ambient\",item_damage:{base:-1.0f,factor:2.0f,"
              "threshold:3.0f}}");
    for (const char* wrong :
         {"{damage_reductions:[{base:1}]}", "{damage_reductions:[{base:1,factor:1,horizontal_blocking_angle:0}]}",
          "{damage_reductions:5}", "{item_damage:{base:1,factor:1}}", "{bypassed_by:hunger}", "{block_delay_seconds:-1}",
          "{block_sound:\"no.such\"}", "7"})
        EXPECT_EQ(through(comp::kBlocksAttacks, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kBlocksAttacks, "{}"), 0xc574b4c8u);
    EXPECT_EQ(hash_of(comp::kBlocksAttacks, "{damage_reductions:[{type:fall,base:2f,factor:0f}],bypassed_by:\"#is_fire\"}"),
              0x55e5bea9u);

    item::Blocks b;
    const ItemStack stick = stack(
        "{id:stick,components:{blocks_attacks:{block_delay_seconds:0.5f,damage_reductions:[{type:\"#is_fire\",base:-1,factor:0."
        "5f},{horizontal_blocking_angle:180,base:1,factor:0}],"
        "item_damage:{threshold:3,base:-1,factor:2},bypassed_by:[magic],block_sound:{sound_id:\"my:clang\"}}}}");
    ASSERT_TRUE(item::blocks_attacks(stick) && item::blocks_of(stick, b));
    EXPECT_EQ(item::use_duration(stick), item::kHeldUp);
    EXPECT_TRUE(b.block_delay_seconds == 0.5f && b.disable_cooldown_scale == 1.0f && b.block_sound.name == "my:clang" &&
                !b.disabled_sound);
    EXPECT_TRUE(b.bypassed(dmg::kMagic) && !b.bypassed(dmg::kLava));
    // (10 / 2 - 1) + 1 of fire from before it; the one alone from behind, and of anything else; never more than there is, nor
    // less than none.
    EXPECT_EQ(b.keeps_off(dmg::kLava, 10.0f, 0.5), 5.0f);
    EXPECT_EQ(b.keeps_off(dmg::kLava, 10.0f, 3.0), 1.0f);
    EXPECT_EQ(b.keeps_off(dmg::kFall, 10.0f, 0.5), 1.0f);
    EXPECT_EQ(b.keeps_off(dmg::kLava, 0.5f, 0.5), 0.5f);
    EXPECT_EQ(b.worn_by(2.9f), 0);
    EXPECT_EQ(b.worn_by(5.0f), 9);
    ASSERT_TRUE(item::blocks_of(ItemStack(it::kShield, 1), b));  // an item's own, into the same
    EXPECT_EQ(b.keeps_off(dmg::kFall, 10.0f, 0.5), 10.0f);
    EXPECT_TRUE(b.bypassed(dmg::kLava) && !b.bypassed(dmg::kMobAttack));
    const ItemStack bared = stack("{id:shield,components:{\"!blocks_attacks\":{}}}"),
                    huge = stack("{id:stick,components:{blocks_attacks:{item_damage:{threshold:0,base:3e38f,factor:3e38f}}}}");
    EXPECT_FALSE(item::blocks_attacks(bared) || item::blocks_of(bared, b));
    ASSERT_TRUE(item::blocks_of(huge, b));
    EXPECT_EQ(b.worn_by(10.0f), INT32_MAX);
}

// ---------------------------------------------------------------------------- death_protection

TEST(PatchedProtection, WhatItGives) {
    const Bytes gives = vi(2) + vi(2) + vi(0) + vi(1) + effect(fx::kSpeed, 0, 100) + f32(1.0f), none = vi(0);
    for (const Bytes& b : {gives, none}) expect_kept(comp::kDeathProtection, b, b);
    EXPECT_EQ(kept(comp::kDeathProtection, vi(1) + vi(5)).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kDeathProtection, vi(3) + vi(2)).verdict, Verdict::kMalformed);
    EXPECT_EQ(through(comp::kDeathProtection, "{}"), "{}");
    EXPECT_EQ(through(comp::kDeathProtection, "{death_effects:[]}"), "{}");
    EXPECT_EQ(through(comp::kDeathProtection, "{death_effects:[{type:clear_all_effects}]}"),
              "{death_effects:[{type:\"minecraft:clear_all_effects\"}]}");
    for (const char* wrong : {"{death_effects:5}", "{death_effects:[{type:nothing}]}", "[]"})
        EXPECT_EQ(through(comp::kDeathProtection, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kDeathProtection, "{death_effects:[{type:clear_all_effects}]}"), 0x41c517abu);

    item::ConsumeEffects effects;
    item::ConsumeEffect e;
    std::vector<item::EffectInstance> room;
    ASSERT_TRUE(item::death_protection(
        stack("{id:stone,components:{death_protection:{death_effects:[{type:clear_all_effects}]}}}"), effects));
    ASSERT_TRUE(effects.next(e, room));
    EXPECT_FALSE(effects.next(e, room));
    // One that gives nothing protects all the same; one that a patch took it away from does not, whatever its item is.
    ASSERT_TRUE(item::death_protection(stack("{id:stone,components:{death_protection:{}}}"), effects));
    EXPECT_TRUE(effects.empty());
    EXPECT_FALSE(item::death_protection(stack("{id:totem_of_undying,components:{\"!death_protection\":{}}}"), effects));
    EXPECT_FALSE(item::death_protection(ItemStack(it::kStone, 1), effects));
    ASSERT_TRUE(item::death_protection(ItemStack(it::kTotemOfUndying, 1), effects));
    EXPECT_FALSE(effects.empty());
}

// ---------------------------------------------------------------------------- repairable

TEST(PatchedMending, WhatMendsIt) {
    const Bytes tagged = vi(0) + str("minecraft:planks"), two = vi(3) + vi(it::kStick) + vi(it::kDirt), none = vi(1);
    for (const Bytes& b : {tagged, two, none}) expect_kept(comp::kRepairable, b, b);
    EXPECT_EQ(kept(comp::kRepairable, vi(2) + vi(60000)).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kRepairable, vi(0) + str("minecraft:nothing")).verdict, Verdict::kMalformed);
    EXPECT_EQ(through(comp::kRepairable, "{items:[stick]}"), "{items:\"minecraft:stick\"}");
    EXPECT_EQ(through(comp::kRepairable, "{items:\"#planks\"}"), "{items:\"#minecraft:planks\"}");
    for (const char* wrong : {"{}", "{items:nothing_there}", "{items:3}", "stick"})
        EXPECT_EQ(through(comp::kRepairable, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kRepairable, "{items:[stick,dirt]}"), 0x901cbfe7u);

    const ItemStack stick(it::kStick, 1), dirt(it::kDirt, 1), iron(it::kIronIngot, 1), oak(it::kOakPlanks, 1);
    const ItemStack by_two = stack("{id:diamond_sword,components:{repairable:{items:[stick,dirt]}}}"),
                    by_tag = stack("{id:stone,components:{repairable:{items:\"#planks\"}}}");
    EXPECT_TRUE(loot::mends(by_two, stick) && loot::mends(by_two, dirt) && !loot::mends(by_two, ItemStack(it::kDiamond, 1)));
    EXPECT_TRUE(loot::mends(by_tag, oak) && !loot::mends(by_tag, stick) && !loot::mends(by_tag, ItemStack()));
    EXPECT_TRUE(loot::mends(stack("{id:iron_sword,components:{damage:1}}"), iron));
    EXPECT_FALSE(loot::mends(stack("{id:iron_sword,components:{\"!repairable\":{}}}"), iron));
}

// ---------------------------------------------------------------------------- what cannot be read of what is kept

// A stack out of a file of the world's (Out::partial): an element that is wrong is not in its list, a field that need not be
// there is not there - and the rest of it stands. Of a command's it is all wrong.
TEST(PatchedPartly, WhatIsWrongTakesNothingElseWithIt) {
    const auto read = [](std::string_view snbt, u32 type) {
        return with_tag(snbt, [&](nbt::Tag t) -> std::string {
            base::ByteBuf strict, partly, back;
            EXPECT_EQ(item::value_from_nbt(type, t, strict), Verdict::kMalformed) << snbt;
            if (item::value_from_nbt(type, t, partly, true) != Verdict::kOk) return "nothing";
            nbt::Writer w(back);
            w.root(nbt::kCompound);
            item::value_to_nbt(type, {partly.data, partly.len}, w, "v");
            w.end_compound();
            nbt::Doc out;
            EXPECT_EQ(out.parse({back.data, back.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
            std::string text;
            nbt::print_snbt(out.root().get("v"), text);
            return text;
        });
    };
    EXPECT_EQ(read("{damage_reductions:[{base:1,factor:0},{base:1}],bypassed_by:\"#nothing_there\",block_sound:\"no.such\"}",
                   comp::kBlocksAttacks),
              "{damage_reductions:[{base:1.0f,factor:0.0f}]}");
    EXPECT_EQ(read("{delay_ticks:4,damage_conditions:{min_speed:2},sound:5}", comp::kKineticWeapon), "{delay_ticks:4}");
    EXPECT_EQ(read("{dismounts:1b,hit_sound:\"no.such\"}", comp::kPiercingWeapon), "{dismounts:1b}");
    EXPECT_EQ(read("{items:[stick,nothing_there]}", comp::kRepairable), "{items:\"minecraft:stick\"}");
    EXPECT_EQ(read("nothing_there", comp::kDamageType), "nothing");
}

// ---------------------------------------------------------------------------- mob_visibility

TEST(PatchedVisibility, WhoSeesItsWearerFromHowFar) {
    namespace type = proto::gen::entity_type;
    const Bytes one = vi(2) + vi(type::kZombie) + f32(0.25f), tagged = vi(0) + str("minecraft:skeletons") + f32(10.0f),
                none = vi(1) + f32(0.0f);
    for (const Bytes& b : {one, tagged, none}) expect_kept(comp::kMobVisibility, b, b);
    for (const float wrong : {-0.1f, 10.5f, kNaN})
        EXPECT_EQ(kept(comp::kMobVisibility, vi(1) + f32(wrong)).verdict, Verdict::kMalformed) << wrong;
    EXPECT_EQ(kept(comp::kMobVisibility, vi(2) + vi(type::kCount) + f32(1.0f)).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kMobVisibility, vi(1)).verdict, Verdict::kMalformed);
    EXPECT_EQ(through(comp::kMobVisibility, "{targeting_entity_types:[zombie],visibility:0.5f}"),
              "{targeting_entity_types:\"minecraft:zombie\",visibility:0.5f}");
    for (const char* wrong : {"{}", "{visibility:1}", "{targeting_entity_types:zombie}",
                              "{targeting_entity_types:nobody,visibility:1}", "{targeting_entity_types:zombie,visibility:11}"})
        EXPECT_EQ(through(comp::kMobVisibility, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kMobVisibility, "{targeting_entity_types:\"#skeletons\",visibility:0f}"), 0xf6f2e7b1u);

    namespace eq = item::equip;
    const ItemStack hat = stack(
        "{id:stick,components:{equippable:{slot:feet},mob_visibility:{targeting_entity_types:[zombie,husk],visibility:0.25f}}}");
    EXPECT_EQ(item::seen_over(hat, eq::kFeet, type::kHusk), 0.25);
    EXPECT_EQ(item::seen_over(hat, eq::kFeet, type::kSkeleton), 1.0);
    EXPECT_EQ(item::seen_over(hat, eq::kMainhand, type::kHusk), 1.0) << "it lies in another slot than it is worn in";
    EXPECT_EQ(item::seen_over(stack("{id:stick,components:{mob_visibility:{targeting_entity_types:zombie,visibility:0.25f}}}"),
                              eq::kMainhand, type::kZombie),
              1.0)
        << "it is worn nowhere";
    // The jar's four heads, and what a patch makes of one.
    const struct {
        u32 item, seen_less_by;
    } heads[] = {{it::kSkeletonSkull, type::kSkeleton},
                 {it::kZombieHead, type::kZombie},
                 {it::kCreeperHead, type::kCreeper},
                 {it::kPiglinHead, type::kPiglin},
                 {it::kPiglinHead, type::kPiglinBrute}};
    for (const auto& h : heads) {
        EXPECT_EQ(item::seen_over(ItemStack(h.item, 1), eq::kHead, h.seen_less_by), 0.5);
        EXPECT_EQ(item::seen_over(ItemStack(h.item, 1), eq::kHead, type::kPig), 1.0);
        EXPECT_EQ(item::seen_over(ItemStack(h.item, 1), eq::kMainhand, h.seen_less_by), 1.0);
    }
    EXPECT_EQ(item::seen_over(stack("{id:zombie_head,components:{rarity:epic}}"), eq::kHead, type::kZombie), 0.5);
    EXPECT_EQ(item::seen_over(stack("{id:zombie_head,components:{\"!mob_visibility\":{}}}"), eq::kHead, type::kZombie), 1.0);
    EXPECT_EQ(item::seen_over(stack("{id:zombie_head,components:{equippable:{slot:chest}}}"), eq::kChest, type::kZombie), 0.5);
    EXPECT_EQ(item::seen_over(ItemStack(it::kCarvedPumpkin, 1), eq::kHead, type::kEnderman), 1.0);
}

// ---------------------------------------------------------------------------- use_effects

TEST(PatchedUse, IsHeardOrNot) {
    const Bytes loud = Bytes{1, 1} + f32(1.0f), quiet = Bytes{0, 0} + f32(0.0f);
    for (const Bytes& b : {loud, quiet}) expect_kept(comp::kUseEffects, b, b);
    for (const float wrong : {-0.1f, 1.1f, kNaN})
        EXPECT_EQ(kept(comp::kUseEffects, Bytes{0, 1} + f32(wrong)).verdict, Verdict::kMalformed) << wrong;
    EXPECT_EQ(kept(comp::kUseEffects, {0, 1}).verdict, Verdict::kMalformed);
    EXPECT_EQ(through(comp::kUseEffects, "{}"), "{}");
    EXPECT_EQ(through(comp::kUseEffects, "{can_sprint:0b,interact_vibrations:1b,speed_multiplier:0.2f}"), "{}");
    EXPECT_EQ(through(comp::kUseEffects, "{can_sprint:1b,interact_vibrations:0b,speed_multiplier:1}"),
              "{can_sprint:1b,interact_vibrations:0b,speed_multiplier:1.0f}");
    for (const char* wrong : {"{speed_multiplier:2}", "{can_sprint:x}", "1"})
        EXPECT_EQ(through(comp::kUseEffects, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kUseEffects, "{interact_vibrations:0b}"), 0xae658404u);

    const auto of = [](const ItemStack& s) {
        const item::UseEffects u = item::use_effects_of(s);
        return std::pair(u.is, u.vibrates);
    };
    EXPECT_EQ(of(ItemStack(it::kApple, 1)), std::pair(true, true));
    EXPECT_EQ(of(ItemStack(it::kIronSpear, 1)), std::pair(true, false));
    EXPECT_EQ(of(ItemStack()), std::pair(false, false));
    EXPECT_EQ(of(stack("{id:apple,components:{use_effects:{interact_vibrations:0b}}}")), std::pair(true, false));
    EXPECT_EQ(of(stack("{id:iron_spear,components:{use_effects:{}}}")), std::pair(true, true));
    EXPECT_EQ(of(stack("{id:iron_spear,components:{damage:1}}")), std::pair(true, false));
    EXPECT_EQ(of(stack("{id:apple,components:{\"!use_effects\":{}}}")), std::pair(false, false));
}

// ---------------------------------------------------------------------------- attack_animation, interact_animation

TEST(PatchedSwing, HowTheArmGoes) {
    for (const u32 type : {comp::kAttackAnimation, comp::kInteractAnimation}) {
        for (const Bytes& b : {vi(0) + vi(0), vi(1) + vi(6), vi(2) + vi(0x7FFFFFFF)}) expect_kept(type, b, b);
        expect_kept(type, vi(9) + vi(4), vi(0) + vi(4));  // (ByIdMap ... ZERO)
        EXPECT_EQ(kept(type, vi(1) + vi(0xFFFFFFFF)).verdict, Verdict::kMalformed);
        EXPECT_EQ(kept(type, vi(1)).verdict, Verdict::kMalformed);
        EXPECT_EQ(through(type, "{}"), "{}");
        EXPECT_EQ(through(type, "{type:whack,duration:6}"), "{}");
        EXPECT_EQ(through(type, "{type:stab,duration:20}"), "{duration:20,type:\"stab\"}");
        for (const char* wrong : {"{type:punch}", "{duration:-1}", "{type:\"minecraft:stab\"}", "stab"})
            EXPECT_EQ(through(type, wrong), "malformed") << wrong;
        EXPECT_EQ(hash_of(type, "{type:none}"), 0xf55e7c13u);
    }
    const proto::Swing usual{}, own{2, 9};
    EXPECT_EQ(stack("{id:stick,components:{attack_animation:{type:stab,duration:9}}}").attack_swing(), own);
    EXPECT_EQ(stack("{id:stick,components:{attack_animation:{type:stab,duration:9}}}").interact_swing(), usual);
    EXPECT_EQ(stack("{id:stick,components:{interact_animation:{type:stab,duration:9}}}").interact_swing(), own);
    EXPECT_EQ(stack("{id:stick,components:{interact_animation:{type:stab,duration:9}}}").attack_swing(), usual);
    const proto::Swing spears = ItemStack(it::kIronSpear, 1).attack_swing();
    EXPECT_NE(spears, usual);
    EXPECT_EQ(stack("{id:iron_spear,components:{damage:1}}").attack_swing(), spears);
    EXPECT_EQ(stack("{id:iron_spear,components:{\"!attack_animation\":{}}}").attack_swing(), usual);
    EXPECT_EQ(ItemStack().attack_swing(), usual);
    EXPECT_EQ(ItemStack().interact_swing(), usual);
}

// ---------------------------------------------------------------------------- compostable, cooking_fuel, brewing_fuel

Bytes be32(u32 v) { return {static_cast<u8>(v >> 24), static_cast<u8>(v >> 16), static_cast<u8>(v >> 8), static_cast<u8>(v)}; }

TEST(PatchedFuel, LayersOfACompost) {
    const Bytes number = Bytes{1} + be32(3), below = Bytes{1} + be32(static_cast<u32>(-2)), named = Bytes{0} + str("my:layers");
    for (const Bytes& b : {number, below, named}) expect_kept(comp::kCompostable, b, b);
    EXPECT_EQ(kept(comp::kCompostable, Bytes{0} + str("No Name")).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kCompostable, {1, 0, 0}).verdict, Verdict::kMalformed);
    EXPECT_EQ(through(comp::kCompostable, "{layers:3}"), "{layers:3}");
    EXPECT_EQ(through(comp::kCompostable, "{layers:\"compostable/low\"}"), "{layers:\"minecraft:compostable/low\"}");
    for (const char* wrong : {"{}", "{layers:\"No Name\"}", "{layers:{type:constant,value:1}}", "3"})
        EXPECT_EQ(through(comp::kCompostable, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kCompostable, "{layers:3}"), 0xa17976d1u);

    item::Resolvable n;
    EXPECT_TRUE(item::compostable(ItemStack(it::kWheatSeeds, 1)) && !item::said_compostable(ItemStack(it::kWheatSeeds, 1), n));
    EXPECT_FALSE(item::compostable(ItemStack(it::kStone, 1)) || item::compostable(ItemStack()));
    const ItemStack three = stack("{id:stone,components:{compostable:{layers:3}}}"),
                    low = stack("{id:stone,components:{compostable:{layers:\"compostable/low\"}}}");
    ASSERT_TRUE(item::compostable(three) && item::said_compostable(three, n));
    EXPECT_TRUE(n.bits == 3 && n.name.empty());
    ASSERT_TRUE(item::said_compostable(low, n));
    EXPECT_EQ(n.name, "minecraft:compostable/low");
    EXPECT_FALSE(item::compostable(stack("{id:wheat_seeds,components:{\"!compostable\":{}}}")));
}

TEST(PatchedFuel, HowLongItBurnsAndHowFastItCooks) {
    const Bytes numbers = Bytes{1} + be32(40) + Bytes{1} + f32(2.5f),
                named = Bytes{0} + str("minecraft:cooking/time_coal") + Bytes{0} + str("my:speed"),
                odd = Bytes{1} + be32(static_cast<u32>(-1)) + Bytes{1} + f32(-kInf);
    for (const Bytes& b : {numbers, named, odd}) expect_kept(comp::kCookingFuel, b, b);
    EXPECT_EQ(kept(comp::kCookingFuel, Bytes{1} + be32(40)).verdict, Verdict::kMalformed);
    EXPECT_EQ(through(comp::kCookingFuel, "{burn_time:40,speed_multiplier:2}"), "{burn_time:40,speed_multiplier:2.0f}");
    EXPECT_EQ(through(comp::kCookingFuel, "{burn_time:\"cooking/time_coal\",speed_multiplier:1.5f}"),
              "{burn_time:\"minecraft:cooking/time_coal\",speed_multiplier:1.5f}");
    for (const char* wrong : {"{}", "{burn_time:40}", "{speed_multiplier:1}", "{burn_time:[],speed_multiplier:1}"})
        EXPECT_EQ(through(comp::kCookingFuel, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kCookingFuel, "{burn_time:40,speed_multiplier:2f}"), 0x94239f5fu);

    item::Resolvable burns, speed;
    const ItemStack stone = stack("{id:stone,components:{cooking_fuel:{burn_time:40,speed_multiplier:\"my:speed\"}}}"),
                    none = stack("{id:coal,components:{\"!cooking_fuel\":{}}}");
    ASSERT_TRUE(item::is_fuel(stone) && item::said_fuel(stone, burns, speed));
    EXPECT_TRUE(burns.bits == 40 && burns.name.empty() && speed.name == "my:speed");
    EXPECT_FALSE(item::is_fuel(none) || item::said_fuel(none, burns, speed) || item::is_fuel(ItemStack()));
    EXPECT_TRUE(item::is_fuel(ItemStack(it::kCoal, 1)) && item::is_fuel(stack("{id:coal,components:{rarity:epic}}")));
    EXPECT_EQ(item::fuel_ticks(stack("{id:coal,components:{rarity:epic}}")), 1600u);
}

TEST(PatchedFuel, HowManyBrewsAndHowFast) {
    const Bytes numbers = Bytes{1} + be32(3) + Bytes{1} + f32(4.0f),
                named = Bytes{0} + str("minecraft:brewing/uses_default") + Bytes{1} + f32(kInf);
    for (const Bytes& b : {numbers, named}) expect_kept(comp::kBrewingFuel, b, b);
    EXPECT_EQ(kept(comp::kBrewingFuel, Bytes{1} + be32(3) + Bytes{1, 0}).verdict, Verdict::kMalformed);
    EXPECT_EQ(through(comp::kBrewingFuel, "{uses:3,speed_multiplier:\"brewing/speed_default\"}"),
              "{speed_multiplier:\"minecraft:brewing/speed_default\",uses:3}");
    for (const char* wrong : {"{}", "{uses:3}", "{burn_time:3,speed_multiplier:1}"})
        EXPECT_EQ(through(comp::kBrewingFuel, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kBrewingFuel, "{uses:3,speed_multiplier:4f}"), 0x9dec41f8u);

    item::Resolvable uses, speed;
    const ItemStack stone = stack("{id:stone,components:{brewing_fuel:{uses:0,speed_multiplier:4f}}}");
    ASSERT_TRUE(item::is_brewing_fuel(stone) && item::said_brewing_fuel(stone, uses, speed))
        << "that it is good for nothing does not make it none";
    EXPECT_TRUE(uses.bits == 0 && uses.name.empty() && speed.bits == std::bit_cast<u32>(4.0f));
    EXPECT_FALSE(item::is_brewing_fuel(stack("{id:blaze_powder,components:{\"!brewing_fuel\":{}}}")) ||
                 item::is_brewing_fuel(ItemStack(it::kStone, 1)) || item::is_brewing_fuel(ItemStack()));
    EXPECT_TRUE(item::is_brewing_fuel(ItemStack(it::kBlazePowder, 1)));
    EXPECT_EQ(item::brewing_fuel(stack("{id:blaze_powder,components:{rarity:epic}}")), 20u);
}

// ---------------------------------------------------------------------------- can_break, can_place_on

TEST(PatchedAdventure, WhichBlocks) {
    const u32 stone = block_named("minecraft:stone"), log = block_named("minecraft:oak_log");
    const Bytes nothing_else = {0, 0};  // no components as they are, no tests of some
    // Blocks alone; blocks and a property as it is; a property between two; a tag; a component.
    const Bytes blocks = Bytes{1} + vi(2) + vi(stone) + Bytes{0, 0} + nothing_else;
    const Bytes exact =
        Bytes{1} + vi(2) + vi(log) + Bytes{1} + vi(1) + str("axis") + Bytes{1} + str("x") + Bytes{0} + nothing_else;
    const Bytes ranged = Bytes{0, 1} + vi(1) + str("age") + Bytes{0, 1} + str("2") + Bytes{0} + Bytes{0} + nothing_else;
    const Bytes tagged = Bytes{0, 0, 1} + Bytes{10, 1, 0, 1, 'a', 5, 0} + nothing_else;
    const Bytes with = Bytes{0, 0, 0} + vi(1) + vi(comp::kDamage) + vi(3) + vi(0);
    for (const u32 type : {comp::kCanBreak, comp::kCanPlaceOn}) {
        const Bytes all = vi(5) + blocks + exact + ranged + tagged + with;
        expect_kept(type, all, all);
        expect_kept(type, vi(1) + blocks, vi(1) + blocks);
        EXPECT_EQ(kept(type, vi(0)).verdict, Verdict::kMalformed) << "nonEmptyList";
        EXPECT_EQ(kept(type, vi(2) + blocks).verdict, Verdict::kMalformed);
        EXPECT_EQ(kept(type, vi(1) + Bytes{1} + vi(2) + vi(world::state::kBlockCount) + Bytes{0, 0} + nothing_else).verdict,
                  Verdict::kMalformed);
        // A test of a component (DataComponentPredicate) is not read; nor is what is longer than anybody means.
        EXPECT_EQ(kept(type, vi(1) + Bytes{0, 0, 0, 0} + vi(1) + vi(0)).verdict, Verdict::kUnsupported);
        Bytes many = vi(4000);
        for (u32 i = 0; i < 4000; ++i) many = many + Bytes{0, 0, 0, 0, 0};
        EXPECT_EQ(kept(type, many).verdict, Verdict::kUnsupported);
        // One in a component of one, and so on: to an end (kMaxPatchDepth), whatever stack there is to go down.
        Bytes deep = blocks;
        for (u32 i = 0; i < 3000; ++i) deep = Bytes{0, 0, 0} + vi(1) + vi(type) + vi(1) + deep + vi(0);
        EXPECT_NE(kept(type, vi(1) + deep).verdict, Verdict::kOk);
    }
    EXPECT_EQ(through(comp::kCanBreak, "{blocks:stone}"), "{blocks:\"minecraft:stone\"}");
    EXPECT_EQ(through(comp::kCanBreak, "[{blocks:stone}]"), "{blocks:\"minecraft:stone\"}");
    EXPECT_EQ(through(comp::kCanBreak, "{}"), "{}");
    EXPECT_EQ(through(comp::kCanBreak,
                      "[{blocks:\"#logs\",state:{axis:x}},{state:{age:{min:\"2\"}},nbt:{a:5b},components:{damage:3}}]"),
              "[{blocks:\"#minecraft:logs\",state:{axis:\"x\"}},{components:{\"minecraft:damage\":3},nbt:{a:5b},state:{age:{min:"
              "\"2\"}}}]");
    EXPECT_EQ(through(comp::kCanBreak, "{nbt:\"{a:5b}\"}"), "{nbt:{a:5b}}");
    EXPECT_EQ(through(comp::kCanBreak, "{predicates:{damage:{}}}"), "unsupported");
    for (const char* wrong :
         {"[]", "{blocks:nothing_there}", "{state:{axis:5}}", "{state:3}", "{components:{nothing:1}}", "stone", "[stone]"})
        EXPECT_EQ(through(comp::kCanBreak, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kCanPlaceOn, "{blocks:\"#logs\",state:{axis:x}}"), 0xe768ec7fu);
}

// ---------------------------------------------------------------------------- block_transformer

TEST(PatchedTransformer, ByItsNumberAndItsName) {
    namespace bt = proto::reg::block_transformer;
    for (const u32 which : {bt::kAxe, bt::kHoe, bt::kHoneycomb, bt::kShovel})
        expect_kept(comp::kBlockTransformer, vi(which), vi(which));
    EXPECT_EQ(kept(comp::kBlockTransformer, vi(bt::kCount)).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kBlockTransformer, {}).verdict, Verdict::kMalformed);
    EXPECT_EQ(through(comp::kBlockTransformer, "hoe"), "\"minecraft:hoe\"");
    for (const char* wrong : {"sword", "3", "[]", "{}"}) EXPECT_EQ(through(comp::kBlockTransformer, wrong), "malformed") << wrong;
    EXPECT_EQ(hash_of(comp::kBlockTransformer, "axe"), 0x73a63d13u);
    EXPECT_EQ(hash_of(comp::kBlockTransformer, "honeycomb"), 0x8d11b655u);
    // The rows of block_tables.hpp stand in the order of the registry: a stack's own says the same as an item's.
    const auto of = [](const char* snbt) { return item::transformer_of(stack(snbt)); };
    EXPECT_EQ(of("{id:stick,components:{block_transformer:axe}}"), item::transformer_of(ItemStack(it::kIronAxe, 1)));
    EXPECT_EQ(of("{id:stick,components:{block_transformer:hoe}}"), item::transformer_of(ItemStack(it::kIronHoe, 1)));
    EXPECT_EQ(of("{id:stick,components:{block_transformer:shovel}}"), item::transformer_of(ItemStack(it::kIronShovel, 1)));
    // (Honeycomb has none of its own: a player waxes by HoneycombItem.useOn, and the file is there for what a dispenser does.)
    EXPECT_EQ(of("{id:stick,components:{block_transformer:honeycomb}}"), bt::kHoneycomb + 1);
    EXPECT_EQ(item::transformer_of(ItemStack(it::kHoneycomb, 1)), 0u);
    EXPECT_NE(item::transformer_of(ItemStack(it::kIronAxe, 1)), item::transformer_of(ItemStack(it::kIronHoe, 1)));
    EXPECT_EQ(of("{id:iron_axe,components:{damage:1}}"), item::transformer_of(ItemStack(it::kIronAxe, 1)));
    EXPECT_EQ(of("{id:iron_axe,components:{\"!block_transformer\":{}}}"), 0u);
    EXPECT_EQ(item::transformer_of(ItemStack(it::kStick, 1)), 0u);
    EXPECT_EQ(item::transformer_of(ItemStack()), 0u);
}

// ---------------------------------------------------------------------------- what has no Codec, in a component of a component

// A client may name a component that has none in what a block predicate asks (the stream codec takes it), and in a stack in a
// stack. It is kept as it came, and no part of the tag or of the hash - and whatever stands behind it is what it was.
TEST(PatchedNoCodec, IsSteppedOverOnTheWayIntoATag) {
    const auto asks = [](const Bytes& components) { return vi(1) + Bytes{0, 0, 0} + components + vi(0); };
    const Bytes lone = asks(vi(1) + vi(comp::kUnbreakable));
    u32 want = 0;
    ASSERT_TRUE(item::value_hash(comp::kCanBreak, lone, want));
    const Bytes none[] = {vi(comp::kAdditionalTradeCost) + vi(2147483647), vi(comp::kAdditionalTradeCost) + vi(5),
                          vi(comp::kMapPostProcessing) + vi(1), vi(comp::kCreativeSlotLock)};
    for (const Bytes& one : none) {
        for (const Bytes& components : {vi(2) + one + vi(comp::kUnbreakable), vi(2) + vi(comp::kUnbreakable) + one,
                                        vi(3) + one + vi(comp::kUnbreakable) + one}) {
            const Bytes b = asks(components);
            expect_kept(comp::kCanBreak, b, b);
            u32 hash = 0;
            ASSERT_TRUE(item::value_hash(comp::kCanBreak, b, hash));
            EXPECT_EQ(hash, want);
            base::ByteBuf tag;
            nbt::Writer w(tag);
            w.root(nbt::kCompound);
            item::value_to_nbt(comp::kCanBreak, b, w, "v");
            w.end_compound();
            nbt::Doc out;
            ASSERT_EQ(out.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
            std::string text;
            nbt::print_snbt(out.root().get("v"), text);
            EXPECT_EQ(text, "{components:{\"minecraft:unbreakable\":{}}}");
        }
    }
    // Of a stack in a stack; and of one by itself, whose tag has nothing of it.
    const Bytes inside =
        vi(it::kStone) + vi(1) + vi(2) + vi(0) + vi(comp::kAdditionalTradeCost) + vi(2147483647) + vi(comp::kUnbreakable);
    const Kept k = kept(comp::kUseRemainder, inside);
    ASSERT_EQ(k.verdict, Verdict::kOk);
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    item::value_to_nbt(comp::kUseRemainder, k.value, w, "v");
    for (const u32 type : {comp::kAdditionalTradeCost, comp::kMapPostProcessing}) item::value_to_nbt(type, vi(1), w, "no");
    item::value_to_nbt(comp::kCreativeSlotLock, Bytes{}, w, "no");
    w.end_compound();
    nbt::Doc out;
    ASSERT_EQ(out.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    std::string text;
    nbt::print_snbt(out.root(), text);
    EXPECT_EQ(text, "{v:{components:{\"minecraft:unbreakable\":{}},id:\"minecraft:stone\"}}");
}

// What is gone through with every bite, and hashed with a click, has a bound where it is read.
TEST(PatchedConsumable, AListOfEffectsHasAnEnd) {
    const auto eats = [](u32 n, const Bytes& each) {
        Bytes b = be32(0.05f) + vi(1) + Bytes{1} + vi(0) + str("a:b") + Bytes{0, 1} + vi(n);
        for (u32 i = 0; i < n; ++i) b = std::move(b) + each;
        return b;
    };
    const auto saves = [](u32 n, const Bytes& each) {
        Bytes b = vi(n);
        for (u32 i = 0; i < n; ++i) b = std::move(b) + each;
        return b;
    };
    const Bytes clears = vi(2);  // clear_all_effects: a byte
    EXPECT_EQ(kept(comp::kConsumable, eats(item::kMostListedEffects, clears)).verdict, Verdict::kOk);
    EXPECT_EQ(kept(comp::kConsumable, eats(item::kMostListedEffects + 1, clears)).verdict, Verdict::kUnsupported);
    EXPECT_EQ(kept(comp::kDeathProtection, saves(item::kMostListedEffects, clears)).verdict, Verdict::kOk);
    EXPECT_EQ(kept(comp::kDeathProtection, saves(item::kMostListedEffects + 1, clears)).verdict, Verdict::kUnsupported);
    const Bytes loud = vi(4) + vi(0) + str(std::string(30000, 'a')) + Bytes{0};  // play_sound, written out
    EXPECT_EQ(kept(comp::kConsumable, eats(2, loud)).verdict, Verdict::kOk);
    EXPECT_EQ(kept(comp::kConsumable, eats(3, loud)).verdict, Verdict::kUnsupported);
    EXPECT_EQ(kept(comp::kDeathProtection, saves(3, loud)).verdict, Verdict::kUnsupported);
}

// ---------------------------------------------------------------------------- what a tool's rules cost

// A tag that has said it all is passed over: it has nothing left to say - but where it says something else than before.
TEST(PatchedTool, ATagNamedAgainSaysWhatItHasNotSaid) {
    const u32 stone = block_named("minecraft:stone"), dirt = block_named("minecraft:dirt");
    const std::string pick = "blocks:\"#mineable/pickaxe\"";
    const auto tool = [](const std::string& rules) {
        return stack("{id:stick,components:{tool:{rules:[" + rules + "],default_mining_speed:2f}}}");
    };
    const ItemStack apart =
        tool("{" + pick + ",speed:3},{" + pick + ",speed:9,correct_for_drops:1b},{" + pick + ",correct_for_drops:0b,speed:4}");
    EXPECT_EQ(item::mining_speed(apart, stone), 3.0f);
    EXPECT_TRUE(item::correct_for_drops(apart, stone));
    EXPECT_EQ(item::mining_speed(apart, dirt), 2.0f);
    EXPECT_FALSE(item::correct_for_drops(apart, dirt));
    const ItemStack around = tool("{" + pick + ",correct_for_drops:0b},{blocks:stone,speed:5,correct_for_drops:1b},{" + pick +
                                  ",speed:6,correct_for_drops:1b}");
    EXPECT_EQ(item::mining_speed(around, stone), 5.0f);
    EXPECT_FALSE(item::correct_for_drops(around, stone));
    EXPECT_EQ(item::mining_speed(around, block_named("minecraft:iron_ore")), 6.0f);
    EXPECT_FALSE(item::correct_for_drops(around, block_named("minecraft:iron_ore")));
}

// Its rules are gone through once: not again for the next question, nor for the same tool that has worn. As many as there are
// places are kept, and it is the one that nobody has asked for longest that goes. What was not gone through has its price.
TEST(PatchedTool, IsGoneThroughOnce) {
    const u32 stone = block_named("minecraft:stone");
    const auto tool = [](u32 speed, u32 damage) {
        return stack("{id:diamond_pickaxe,components:{damage:" + std::to_string(damage) +
                     ",tool:{rules:[{blocks:stone,speed:" + std::to_string(speed) + "}]}}}");
    };
    const ItemStack one = tool(4001, 1), worn = tool(4001, 2);
    ASSERT_NE(one.patch(), worn.patch());
    const u64 price = item::tool_to_make(one);
    EXPECT_GT(price, 0u);
    EXPECT_EQ(item::tool_to_make(worn), price);
    EXPECT_TRUE(item::has_tool(one));
    EXPECT_TRUE(item::can_destroy_block(one, true));
    EXPECT_EQ(item::tool_to_make(one), price) << "neither of these goes through its rules";
    EXPECT_EQ(item::mining_speed(one, stone), 4001.0f);
    EXPECT_EQ(item::tool_to_make(one), 0u);
    EXPECT_EQ(item::tool_to_make(worn), 0u);
    std::vector<ItemStack> others;
    for (u32 i = 0; i < 64; ++i) {
        others.push_back(tool(5000 + i, 1));
        EXPECT_GT(item::tool_to_make(others.back()), 0u);
        EXPECT_EQ(item::mining_speed(others.back(), stone), static_cast<float>(5000 + i));
        if (i < 63) {
            EXPECT_EQ(item::mining_speed(worn, stone), 4001.0f);
        }
    }
    EXPECT_EQ(item::tool_to_make(one), 0u) << "it was asked for all along";
    EXPECT_GT(item::tool_to_make(others[0]), 0u) << "and this one was not";
    EXPECT_EQ(item::tool_to_make(others[1]), 0u);
    EXPECT_EQ(item::mining_speed(others[0], stone), 5000.0f);
    // The more it says, the more it is; and nothing, where it is the item's own or is taken away.
    const std::string rule = "{blocks:\"#blocks_motion\",speed:7},";
    std::string rules;
    for (u32 i = 0; i < 100; ++i) rules += rule;
    EXPECT_GT(item::tool_to_make(stack("{id:stick,components:{tool:{rules:[" + rules + "]}}}")), price + 2000);
    EXPECT_EQ(item::tool_to_make(ItemStack(it::kDiamondPickaxe, 1)), 0u);
    EXPECT_EQ(item::tool_to_make(stack("{id:diamond_pickaxe,components:{damage:3}}")), 0u);
    const ItemStack none = stack("{id:diamond_sword,components:{\"!tool\":{}}}");
    EXPECT_EQ(item::tool_to_make(none), 0u);
    EXPECT_FALSE(item::has_tool(none));
    EXPECT_TRUE(item::can_destroy_block(none, true)) << "a sword that is no tool breaks blocks in creative mode";
    EXPECT_FALSE(item::can_destroy_block(ItemStack(it::kDiamondSword, 1), true));
    EXPECT_FALSE(
        item::can_destroy_block(stack("{id:stick,components:{tool:{rules:[],can_destroy_blocks_in_creative:0b}}}"), true));
    EXPECT_TRUE(
        item::can_destroy_block(stack("{id:stick,components:{tool:{rules:[],can_destroy_blocks_in_creative:0b}}}"), false));
}

// ---------------------------------------------------------------------------- a name twice in a block predicate

// Vanilla puts its sender out: both maps are collected by name, and a second one is an exception.
TEST(PatchedPredicates, NameNothingTwice) {
    const Bytes any{0};
    const auto state = [&](const Bytes& properties) {
        return kept(comp::kCanBreak, vi(1) + any + Bytes{1} + properties + Bytes{0} + vi(0) + vi(0)).verdict;
    };
    const Bytes axis = str("axis") + Bytes{1} + str("x"), ranged = str("axis") + Bytes{0, 0, 0},
                lit = str("lit") + Bytes{1} + str("true");
    EXPECT_EQ(state(vi(2) + axis + lit), Verdict::kOk);
    EXPECT_EQ(state(vi(2) + axis + axis), Verdict::kMalformed);
    EXPECT_EQ(state(vi(3) + axis + lit + ranged), Verdict::kMalformed);
    const auto components = [&](const Bytes& all) {
        return kept(comp::kCanPlaceOn, vi(1) + any + any + any + all + vi(0)).verdict;
    };
    const Bytes damage = vi(comp::kDamage) + vi(3), whole = vi(comp::kUnbreakable);
    EXPECT_EQ(components(vi(2) + damage + whole), Verdict::kOk);
    EXPECT_EQ(components(vi(2) + damage + damage), Verdict::kMalformed);
    EXPECT_EQ(components(vi(3) + damage + whole + damage), Verdict::kMalformed);
    // Each predicate by itself.
    const Bytes one = any + Bytes{1} + vi(1) + axis + Bytes{0} + vi(1) + damage + vi(0);
    EXPECT_EQ(kept(comp::kCanBreak, vi(2) + one + one).verdict, Verdict::kOk);
}

// As whoever clicks goes through them (Game::Tables::names_block).
TEST(PatchedPredicates, AreGoneThroughOneByOne) {
    const ItemStack s = stack(
        "{id:stick,components:{can_break:[{blocks:stone},{blocks:[dirt,sand],state:{axis:x,age:{min:\"2\"},level:{max:\"5\"}}},"
        "{blocks:\"#logs\",nbt:{a:1b,b:[1,2]},components:{damage:3,unbreakable:{}}},{}]}}");
    const u32 stone = block_named("minecraft:stone"), sand = block_named("minecraft:sand"),
              log = block_named("minecraft:oak_log");
    item::BlockPredicates all(item::patches().find(s.patch(), comp::kCanBreak).value);
    item::BlockPredicates::One one;
    ASSERT_TRUE(all.next(one));
    EXPECT_FALSE(one.any_block);
    EXPECT_TRUE(one.blocks.has(stone) && !one.blocks.has(sand) && one.properties == 0 && one.nbt.empty());
    ASSERT_TRUE(all.next(one));
    EXPECT_TRUE(one.blocks.has(sand) && !one.blocks.has(stone) && one.nbt.empty());
    ASSERT_EQ(one.properties, 3u);
    EXPECT_EQ(Bytes(one.state.begin(), one.state.end()).size(), (str("axis") + Bytes{1} + str("x") + str("age") + Bytes{0, 1} +
                                                                 str("2") + Bytes{0} + str("level") + Bytes{0, 0, 1} + str("5"))
                                                                    .size());
    ASSERT_TRUE(all.next(one));
    EXPECT_TRUE(one.blocks.has(log) && !one.blocks.has(stone) && one.properties == 0);
    nbt::Doc tag;
    ASSERT_EQ(tag.parse(one.nbt, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    std::string text;
    nbt::print_snbt(tag.root(), text);
    EXPECT_EQ(text, "{a:1b,b:[1,2]}");
    ASSERT_TRUE(all.next(one));
    EXPECT_TRUE(one.any_block && one.properties == 0 && one.nbt.empty());
    EXPECT_FALSE(all.next(one));
}

// A group's name is told with every use, however many there are in a tick.
TEST(PatchedCooldown, AGroupHasAShortName) {
    const auto of = [](usize letters) { return f32(0.01f) + Bytes{1} + str("a:" + std::string(letters, 'b')); };
    EXPECT_EQ(kept(comp::kUseCooldown, of(200)).verdict, Verdict::kOk);
    EXPECT_EQ(kept(comp::kUseCooldown, of(300)).verdict, Verdict::kUnsupported);
}

// ItemStack.getComponents: "isEmpty() ? DataComponentMap.EMPTY" - a hand whose last one is gone swings as an empty one, though
// what it was is still written there.
TEST(PatchedSwing, OfWhatIsUsedUpIsAnEmptyHands) {
    ItemStack s =
        stack("{id:torch,components:{interact_animation:{type:stab,duration:100},attack_animation:{type:stab,duration:90}}}");
    EXPECT_EQ(s.interact_swing().ticks, 100u);
    EXPECT_EQ(s.attack_swing().ticks, 90u);
    s.shrink(1);
    const proto::Swing none = ItemStack().interact_swing(), hits = ItemStack().attack_swing();
    EXPECT_EQ(s.interact_swing().ticks, none.ticks);
    EXPECT_EQ(s.interact_swing().type, none.type);
    EXPECT_EQ(s.attack_swing().ticks, hits.ticks);
}

}  // namespace
