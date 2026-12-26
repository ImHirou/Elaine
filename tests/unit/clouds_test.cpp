// SPDX-License-Identifier: GPL-3.0-or-later
// What a cloud, a potion that is thrown and a dispenser go by: a particle as a tag and as a packet has it (ParticleTypes.CODEC,
// ParticleTypes.STREAM_CODEC), what of a stack's PotionContents a splash asks, and how a dispenser shoots a bottle - each by the
// bytes and the numbers the 26.3 jar has, written out by hand.
#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>

#include "item/codec.hpp"
#include "item/food.hpp"
#include "nbt_bytes.hpp"
#include "proto/gen/current.hpp"
#include "server/save/particle_tags.hpp"

#include PROTO_GEN_BLOCK_INFO_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP

namespace {

namespace fx = proto::gen::effect;
namespace gd = proto::gen::dispenser;
namespace it = proto::gen::item;
namespace nb = nbt_bytes;
using nb::Bytes;

Bytes f(std::string_view name, u32 bits) { return nb::entry(5, name, nb::be32(bits)); }  // a float, by its bits
constexpr u32 kOne = 0x3F800000;

// `tag` as custom_particle: read, and whether this server reads all there is in it.
bool read(const Bytes& tag, server::Particle& out) {
    nbt::Doc doc;
    const Bytes root = nb::root(10, tag);
    EXPECT_EQ(doc.parse(root, nbt::Form::kNameless, nbt::kUntrusted), nbt::Error::kNone);
    return server::read_particle(doc.root(), out);
}
void expect_particle(const Bytes& tag, const Bytes& wire, const Bytes& saved) {
    server::Particle p;
    ASSERT_TRUE(read(tag, p));
    EXPECT_EQ(p.wire, wire);
    EXPECT_EQ(p.tag, nb::root(10, saved));
}

TEST(Particles, AreAsTheirCodecsHaveThem) {
    // The ids of minecraft:particle_type: block 1, dragon_breath 15, dust 21, entity_effect 28, flame 39.
    expect_particle(nb::compound({nb::s("type", "flame")}), {39}, nb::compound({nb::s("type", "minecraft:flame")}));
    // ColorParticleOption: an int, opaque or not - or four floats, red, green, blue and how opaque.
    expect_particle(nb::compound({nb::s("type", "minecraft:entity_effect"), nb::i("color", 0x80FF1002)}),
                    {28, 0x80, 0xFF, 0x10, 0x02},
                    nb::compound({nb::s("type", "minecraft:entity_effect"), nb::i("color", 0x80FF1002)}));
    const Bytes floats = nb::l("color", 5, {nb::be32(kOne), nb::be32(0x3F000000), nb::be32(0), nb::be32(0x3E800000)});
    expect_particle(nb::compound({nb::s("type", "entity_effect"), floats}), {28, 0x3F, 0xFF, 0x7F, 0x00},
                    nb::compound({nb::s("type", "minecraft:entity_effect"), nb::i("color", 0x3FFF7F00)}));
    // PowerParticleOption: a float that may be left out.
    expect_particle(nb::compound({nb::s("type", "dragon_breath")}), {15, 0x3F, 0x80, 0, 0},
                    nb::compound({nb::s("type", "minecraft:dragon_breath")}));
    // BlockParticleOption: a state's id - stone's is 1; a block's default state is its name alone.
    expect_particle(nb::compound({nb::s("type", "block"), nb::s("block_state", "minecraft:stone")}), {1, 1},
                    nb::compound({nb::s("type", "minecraft:block"), nb::s("block_state", "minecraft:stone")}));
    // DustParticleOptions: a colour and a scale, from a hundredth to four.
    expect_particle(nb::compound({nb::s("type", "dust"), nb::i("color", 0x00FF0000), f("scale", kOne)}),
                    {21, 0, 0xFF, 0, 0, 0x3F, 0x80, 0, 0},
                    nb::compound({nb::s("type", "minecraft:dust"), nb::i("color", 0x00FF0000), f("scale", kOne)}));
    // ItemParticleOption (item 57): an ItemStackTemplate - the name of an item, or a stack - as ItemStackTemplate.STREAM_CODEC has it.
    expect_particle(nb::compound({nb::s("type", "item"), nb::s("item", "stone")}), {57, 1, 1, 0, 0},
                    nb::compound({nb::s("type", "minecraft:item"), nb::c("item", {nb::s("id", "minecraft:stone")})}));
    expect_particle(nb::compound({nb::s("type", "item"), nb::c("item", {nb::s("id", "stone"), nb::i("count", 3)})}),
                    {57, 1, 3, 0, 0},
                    nb::compound({nb::s("type", "minecraft:item"),
                                  nb::c("item", {nb::s("id", "minecraft:stone"), nb::i("count", 3)})}));
}

TEST(Particles, WhatTheCodecRefusesIsNone) {
    server::Particle p;
    for (const Bytes& bad :
         {nb::compound({}), nb::compound({nb::s("type", "minecraft:nothing")}), nb::compound({nb::i("type", 3)}),
          nb::compound({nb::s("type", "entity_effect")}),  // "color" is asked for
          nb::compound({nb::s("type", "dust"), nb::i("color", 1), f("scale", 0x40A00000)}),
          nb::compound({nb::s("type", "block")})}) {
        p.wire = {1};
        EXPECT_TRUE(read(bad, p));
        EXPECT_TRUE(p.none());
    }
    // An item, a vibration, a trail and a geyser without what they are asked for.
    for (const char* type : {"item", "vibration", "trail", "geyser", "geyser_base"}) {
        EXPECT_TRUE(read(nb::compound({nb::s("type", type)}), p)) << type;
        EXPECT_TRUE(p.none()) << type;
    }
}

TEST(Particles, MadeWithAColourOrAPower) {
    EXPECT_EQ(server::particle_with(fx::kColouredParticle, 0xFF385DC6u, 1.0f).wire, (Bytes{28, 0xFF, 0x38, 0x5D, 0xC6}));
    const server::Particle breath = server::particle_with(15, 0, 0.5f);
    EXPECT_EQ(breath.wire, (Bytes{15, 0x3F, 0, 0, 0}));
    EXPECT_EQ(breath.tag, nb::root(10, nb::compound({nb::s("type", "minecraft:dragon_breath"), f("power", 0x3F000000)})));
}

// ---------------------------------------------------------------------------- PotionContents

item::ItemStack holding(u32 item, std::span<const u8> contents) {
    item::PatchBuilder patch(0);
    patch.set(proto::gen::component::kPotionContents, contents);
    item::PatchId id = 0;
    EXPECT_EQ(patch.build(id), item::Verdict::kOk);
    return item::ItemStack(item, 1, id);
}

TEST(PotionFacts, WaterIsWaterOnlyByItself) {
    // The potions by their ids in minecraft:potion: water 0, awkward 3, healing 24, poison 28. The colour of what has no effect
    // is PotionContents.BASE_POTION_COLOR.
    constexpr u8 kAll = fx::kPotionDousesFire | fx::kPotionHurtsWaterSensitiveEntities | fx::kPotionExtinguishesEntities |
                        fx::kPotionRehydratesAxolotls;
    const item::PotionFacts water = item::potion_facts(item::water_bottle());
    EXPECT_TRUE(water.some && water.plain && water.is_water());
    EXPECT_FALSE(water.empty || water.instant || water.has_effects);
    EXPECT_EQ(water.tags, kAll);
    EXPECT_EQ(water.colour, -13083194);
    // "is(potion)": "potion.isPresent() && potion.get().is(holder) && customEffects.isEmpty()" - and by its tags likewise.
    const u8 mixed[] = {1, 0, 0, 1, static_cast<u8>(fx::kPoison), 0, 100, 0, 1, 1, 0, 0};
    const item::PotionFacts spiked = item::potion_facts(holding(it::kSplashPotion, mixed));
    EXPECT_TRUE(spiked.some && spiked.has_effects);
    EXPECT_FALSE(spiked.is_water() || spiked.plain);
    EXPECT_EQ(spiked.tags, 0);
    const item::PotionFacts awkward = item::potion_facts(item::potion_stack(it::kSplashPotion, 3));
    EXPECT_TRUE(awkward.some && !awkward.has_effects && !awkward.is_water());
    EXPECT_EQ(awkward.tags, 0);
}

TEST(PotionFacts, InstantIsThePotionsOwn) {
    // hasInstantEffects() is asked of the potion ("potion.isPresent() && ((Potion) ...).hasInstantEffects()"): an effect of the
    // stack's own makes none.
    const item::PotionFacts healing = item::potion_facts(item::potion_stack(it::kLingeringPotion, 24));
    EXPECT_TRUE(healing.instant && healing.has_effects);
    EXPECT_EQ(healing.colour, static_cast<i32>(0xFFF82423u));  // (ARGB.color of three: opaque)
    EXPECT_FALSE(item::potion_facts(item::potion_stack(it::kLingeringPotion, 28)).instant);
    const item::PotionFacts own = item::potion_facts(item::with_effect_added(
        item::ItemStack(it::kSplashPotion, 1), item::EffectInstance{static_cast<u8>(fx::kInstantDamage), 0, 6, 1}));
    EXPECT_TRUE(own.has_effects && !own.instant && !own.some && !own.empty);
}

TEST(PotionFacts, AStackGivesNoMoreThanSoMany) {
    // A patch may be a megabyte: a hundred thousand effects, each of which would be given to everybody a splash reaches. The
    // first kMostGiven are; those behind them - haste, here - are neither given nor in its colour.
    const auto many = [](u32 n) {
        std::vector<u8> contents = {0, 0};
        const auto varint = [&](u32 v) {
            for (; v >= 128; v >>= 7) contents.push_back(static_cast<u8>(v | 128));
            contents.push_back(static_cast<u8>(v));
        };
        varint(n);
        for (u32 i = 0; i < n; ++i) {
            contents.push_back(static_cast<u8>(i < item::kMostGiven ? fx::kSpeed : fx::kHaste));
            contents.insert(contents.end(), {0, 100, 0, 1, 1, 0});
        }
        contents.push_back(0);
        return holding(it::kSplashPotion, contents);
    };
    const item::ItemStack heavy = many(100000);
    std::vector<item::EffectInstance> given;
    item::potion_effects(heavy, given);
    ASSERT_EQ(given.size(), item::kMostGiven);
    EXPECT_TRUE(std::all_of(given.begin(), given.end(), [](const item::EffectInstance& e) { return e.effect == fx::kSpeed; }));
    const item::PotionFacts facts = item::potion_facts(heavy);
    EXPECT_TRUE(facts.has_effects && !facts.empty);
    EXPECT_EQ(facts.colour, item::potion_facts(many(1)).colour);
    given.clear();
    item::potion_effects(many(item::kMostGiven), given);
    EXPECT_EQ(given.size(), item::kMostGiven);
}

TEST(PotionFacts, NothingIsEmpty) {
    for (const u32 item : {it::kSplashPotion, it::kStone}) {
        const item::PotionFacts none = item::potion_facts(item::ItemStack(item, 1));
        EXPECT_TRUE(none.empty) << item;
        EXPECT_FALSE(none.some || none.has_effects || none.instant || none.is_water());
        EXPECT_EQ(none.colour, -13083194);
    }
}

// ---------------------------------------------------------------------------- the dispenser's

TEST(DispenserShots, BottlesFlyFasterAndStraighter) {
    // ProjectileItem.DispenseConfig: "uncertainty(6.0F).power(1.1F)" - of SplashPotionItem, LingeringPotionItem and
    // ExperienceBottleItem "uncertainty(DEFAULT.uncertainty() * 0.5F).power(DEFAULT.power() * 1.25F)".
    const auto shot = [](u32 item) {
        return std::find_if(std::begin(gd::kShots), std::end(gd::kShots), [&](const gd::Shot& s) { return s.item == item; });
    };
    for (const auto& [item, what] :
         {std::pair{it::kSplashPotion, gd::kShootSplashPotion}, std::pair{it::kLingeringPotion, gd::kShootLingeringPotion},
          std::pair{it::kExperienceBottle, gd::kShootExperienceBottle}}) {
        const gd::Shot* const s = shot(item);
        ASSERT_NE(s, std::end(gd::kShots)) << item;
        EXPECT_EQ(s->what, what);
        EXPECT_EQ(s->power, 1.1f * 1.25f);
        EXPECT_EQ(s->uncertainty, 6.0f * 0.5f);
    }
    EXPECT_EQ(shot(it::kPotion), std::end(gd::kShots));  // (a bottle that is drunk is no ProjectileItem)
}

TEST(DispenserShots, AWindChargeIsItsOwn) {
    // WindChargeItem.createDispenseConfig: "uncertainty(6.6666665f).power(1.0f).overrideDispenseEvent(1051)".
    const auto* const s = std::find_if(std::begin(gd::kShots), std::end(gd::kShots),
                                       [](const gd::Shot& shot) { return shot.item == it::kWindCharge; });
    ASSERT_NE(s, std::end(gd::kShots));
    EXPECT_EQ(s->what, gd::kShootWindCharge);
    EXPECT_EQ(s->power, 1.0f);
    EXPECT_EQ(s->uncertainty, 6.6666665f);
}

TEST(DispenserShots, AFireChargeIsASmallFireball) {
    // FireChargeItem.createDispenseConfig: "uncertainty(6.6666665f).power(1.0f).overrideDispenseEvent(1018)".
    const auto* const s = std::find_if(std::begin(gd::kShots), std::end(gd::kShots),
                                       [](const gd::Shot& shot) { return shot.item == it::kFireCharge; });
    ASSERT_NE(s, std::end(gd::kShots));
    EXPECT_EQ(s->what, gd::kShootFireCharge);
    EXPECT_EQ(s->power, 1.0f);
    EXPECT_EQ(s->uncertainty, 6.6666665f);
}

}  // namespace
