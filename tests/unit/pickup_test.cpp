// SPDX-License-Identifier: GPL-3.0-or-later
// What a mob makes of an item it finds (server/mobs/pickup.hpp). What the items are worth - an iron sword's five points
// of attack, a diamond chestplate's eight of armour and two of toughness - is the jar's (its item components), and is
// written down here, not asked of the code under test.
#include <gtest/gtest.h>

#include <initializer_list>
#include <iterator>
#include <string_view>
#include <utility>

#include "item/combat.hpp"
#include "item/components.hpp"
#include "item/equippable.hpp"
#include "item/stack.hpp"
#include "proto/varint.hpp"
#include "proto/wire.hpp"
#include "server/mobs/pickup.hpp"

#include PROTO_GEN_ATTRIBUTES_HPP
#include PROTO_GEN_COMBAT_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP

using item::ItemStack;
using namespace server::pickup;
namespace it = proto::gen::item;
namespace eq = item::equip;
namespace et = proto::gen::entity_type;
namespace attr = proto::gen::attribute;
namespace comp = proto::gen::component;
namespace ench = proto::gen::reg::enchantment;
namespace combat = proto::gen::combat;
namespace mobs = proto::gen::mobs;

namespace {

mobs::ClassMask classes_of(u32 type) { return mobs::kMobs[mobs::kMobOf[type]].classes; }

ItemStack built(u32 item, item::PatchBuilder& b) {
    item::PatchId id = 0;
    EXPECT_EQ(b.build(id), item::Verdict::kOk);
    return ItemStack(item, 1, id);
}
ItemStack enchanted(u32 item, std::initializer_list<std::pair<u32, u32>> levels) {
    u8 buf[64];
    u8* p = proto::put_varint(buf, static_cast<u32>(levels.size()));
    for (const auto& [id, level] : levels) p = proto::put_varint(proto::put_varint(p, id), level);
    item::PatchBuilder b;
    b.set(comp::kEnchantments, {buf, static_cast<usize>(p - buf)});
    return built(item, b);
}
ItemStack worn(u32 item, u32 damage) {
    u8 buf[8];
    item::PatchBuilder b;
    b.set(comp::kDamage, {buf, static_cast<usize>(proto::put_varint(buf, damage) - buf)});
    return built(item, b);
}
ItemStack named(u32 item) {
    static constexpr u8 kA[] = {8, 0, 1, 'A'};  // a component as a tag: a string
    item::PatchBuilder b;
    b.set(comp::kCustomName, kA);
    return built(item, b);
}

// Whether a mob that prefers nothing takes `found` for its hand in the place of `current`.
bool hand(const ItemStack& found, const ItemStack& current) { return can_replace(found, current, eq::kMainhand, {}, {}); }
bool chest(const ItemStack& found, const ItemStack& current) {
    return can_replace(found, current, eq::kChest, {2.0, 0.0, 3.0}, {});
}

}  // namespace

// Mob.compareWeapons: what hits harder - by the item alone, whatever its enchantments add.
TEST(MobPickup, AWeaponIsReplacedByWhatHitsHarder) {
    const ItemStack iron(it::kIronSword, 1), stone(it::kStoneSword, 1), stick(it::kStick, 1), none;
    EXPECT_TRUE(hand(stick, none));  // "if (currentItemStack.isEmpty()) return true"
    EXPECT_TRUE(hand(iron, stone));
    EXPECT_FALSE(hand(stone, iron));
    EXPECT_TRUE(hand(stone, stick));
    EXPECT_FALSE(hand(stick, stone));
    // A stone sword of sharpness V hits harder than an iron one: not asked.
    EXPECT_FALSE(hand(enchanted(it::kStoneSword, {{ench::kSharpness, 5}}), iron));
    EXPECT_TRUE(hand(iron, enchanted(it::kStoneSword, {{ench::kSharpness, 5}})));
}

// Mob.canReplaceEqualItem: more enchantments, then less wear, then a name.
TEST(MobPickup, OfTwoThatAreWorthTheSame) {
    const ItemStack iron(it::kIronSword, 1), stick(it::kStick, 1), dirt(it::kDirt, 1);
    EXPECT_FALSE(hand(iron, iron));
    EXPECT_FALSE(hand(dirt, stick));
    EXPECT_TRUE(hand(enchanted(it::kIronSword, {{ench::kUnbreaking, 1}}), iron));
    EXPECT_FALSE(hand(iron, enchanted(it::kIronSword, {{ench::kUnbreaking, 1}})));
    // (How many there are, not how high: as many are the same, and there is nothing else between the two.)
    EXPECT_FALSE(hand(enchanted(it::kIronSword, {{ench::kUnbreaking, 3}}), enchanted(it::kIronSword, {{ench::kUnbreaking, 1}})));
    EXPECT_TRUE(hand(iron, worn(it::kIronSword, 7)));
    EXPECT_TRUE(hand(worn(it::kIronSword, 6), worn(it::kIronSword, 7)));
    EXPECT_FALSE(hand(worn(it::kIronSword, 7), iron));
    // What hits harder is asked before enchantments, and those before a name.
    EXPECT_FALSE(hand(named(it::kIronSword), enchanted(it::kIronSword, {{ench::kUnbreaking, 1}})));
    EXPECT_TRUE(hand(iron, enchanted(it::kStoneSword, {{ench::kUnbreaking, 3}})));
    EXPECT_TRUE(hand(named(it::kIronSword), iron));
    EXPECT_FALSE(hand(iron, named(it::kIronSword)));
    EXPECT_FALSE(hand(named(it::kIronSword), named(it::kIronSword)));
    EXPECT_TRUE(hand(named(it::kDirt), stick));
}

// Mob.compareArmor: more armour, then more toughness - and nothing comes in the place of what the curse of binding holds.
TEST(MobPickup, ArmourIsReplacedByWhatProtectsMore) {
    const ItemStack leather(it::kLeatherChestplate, 1), iron(it::kIronChestplate, 1), diamond(it::kDiamondChestplate, 1),
        netherite(it::kNetheriteChestplate, 1), elytra(it::kElytra, 1);
    EXPECT_TRUE(chest(leather, {}));
    EXPECT_TRUE(chest(iron, leather));
    EXPECT_FALSE(chest(leather, iron));
    EXPECT_TRUE(chest(leather, elytra));
    EXPECT_FALSE(chest(elytra, leather));
    EXPECT_TRUE(chest(netherite, diamond));  // eight points each: three of toughness against two
    EXPECT_FALSE(chest(diamond, netherite));
    EXPECT_FALSE(chest(diamond, diamond));
    EXPECT_FALSE(chest(netherite, enchanted(it::kLeatherChestplate, {{ench::kBindingCurse, 1}})));
    EXPECT_TRUE(chest(netherite, enchanted(it::kLeatherChestplate, {{ench::kVanishingCurse, 1}})));
    // Nothing takes the place of what is in the other hand, or of a saddle.
    EXPECT_FALSE(can_replace(iron, leather, eq::kOffhand, {}, {}));
    EXPECT_FALSE(can_replace(ItemStack(it::kSaddle, 1), ItemStack(it::kSaddle, 1), eq::kSaddle, {}, {}));
    EXPECT_TRUE(can_replace(ItemStack(it::kShield, 1), {}, eq::kOffhand, {}, {}));
}

// ItemAttributeModifiers.compute: of the attribute and the slot that are asked about, over the base it is given.
TEST(MobPickup, WhatAStackMakesOfAnAttribute) {
    const ItemStack iron(it::kIronChestplate, 1);
    EXPECT_EQ(item::attribute_with(iron, attr::kArmor, 2.0, eq::kChest), 8.0);
    EXPECT_EQ(item::attribute_with(iron, attr::kArmor, 2.0, eq::kMainhand), 2.0);
    EXPECT_EQ(item::attribute_with(iron, attr::kAttackDamage, 2.0, eq::kChest), 2.0);
    EXPECT_EQ(item::attribute_with(ItemStack(it::kIronSword, 1), attr::kAttackDamage, 3.0, eq::kMainhand), 8.0);
    EXPECT_EQ(item::attribute_with({}, attr::kArmor, 2.0, eq::kChest), 2.0);
    item::PatchBuilder b;  // "!attribute_modifiers": EMPTY
    b.remove(comp::kAttributeModifiers);
    EXPECT_EQ(item::attribute_with(built(it::kIronSword, b), attr::kAttackDamage, 3.0, eq::kMainhand), 3.0);
    // Its own in the place of the item's: ten more on the head or the chest ("armor"), and twice as much of all of it.
    base::ByteBuf value;
    u8* p = proto::put_varint(value.reserve(128), 2);
    for (const auto& [amount, operation] : {std::pair{10.0, 0u}, std::pair{1.0, 2u}}) {
        p = proto::put_str(proto::put_varint(p, attr::kAttackDamage), operation ? "a:c" : "a:b");
        p = proto::put_varint(proto::put_varint(proto::put_varint(proto::put_f64(p, amount), operation), 8), 0);
    }
    value.commit(p);
    b.set(comp::kAttributeModifiers, {value.data, value.len});
    const ItemStack own = built(it::kIronSword, b);
    EXPECT_EQ(item::attribute_with(own, attr::kAttackDamage, 3.0, eq::kMainhand), 3.0);
    EXPECT_EQ(item::attribute_with(own, attr::kAttackDamage, 3.0, eq::kHead), 26.0);
    std::vector<item::Given> given;
    item::item_modifiers(own, eq::kBody, given);
    ASSERT_EQ(given.size(), 2u);
    EXPECT_EQ(given[1].id, "a:c");
}

// Whoever is in creative mode says how many modifiers a stack has. So many bytes of them are read, whichever slot they are for,
// and what is behind them gives nothing.
TEST(MobPickup, AStackOfFiftyThousandModifiersGivesAFew) {
    base::ByteBuf value;
    value.commit(proto::put_varint(value.reserve(16), 50000));
    for (u32 i = 0; i < 50000; ++i) {
        u8* p = value.reserve(64);
        p = proto::put_str(proto::put_varint(p, attr::kAttackDamage), "a:" + std::to_string(i));
        p = proto::put_varint(proto::put_varint(proto::put_varint(proto::put_f64(p, 1.0), 0), 0), 0);
        value.commit(p);
    }
    item::PatchBuilder b;
    b.set(comp::kAttributeModifiers, {value.data, value.len});
    const ItemStack heavy = built(it::kStick, b);
    ASSERT_FALSE(heavy.empty());
    std::vector<item::Given> given;
    item::item_modifiers(heavy, eq::kMainhand, given);
    EXPECT_GT(given.size(), 100u);
    EXPECT_LT(given.size(), item::kMostModifierBytes / 15);  // (fifteen bytes is the shortest there is)
    EXPECT_EQ(given.back().id, "a:" + std::to_string(given.size() - 1));
}

// AbstractSkeleton.getPreferredWeaponType: a bow before any sword - of a wither skeleton: null, the harder hit.
TEST(MobPickup, ASkeletonWouldRatherHaveABow) {
    const ItemStack bow(it::kBow, 1), sword(it::kNetheriteSword, 1), stick(it::kStick, 1);
    const auto rather = [](u32 type, const ItemStack& found, const ItemStack& current) {
        return can_replace(found, current, eq::kMainhand, {}, preferred_weapons(classes_of(type)));
    };
    for (const u32 type : {et::kSkeleton, et::kStray, et::kBogged, et::kParched}) {
        EXPECT_TRUE(rather(type, bow, sword)) << type;
        EXPECT_FALSE(rather(type, sword, bow)) << type;
        EXPECT_TRUE(rather(type, sword, stick)) << type;
        EXPECT_FALSE(rather(type, bow, bow)) << type;
        EXPECT_TRUE(rather(type, enchanted(it::kBow, {{ench::kPower, 1}}), bow)) << type;
    }
    for (const u32 type : {et::kWitherSkeleton, et::kZombie, et::kCow}) {
        EXPECT_FALSE(rather(type, bow, sword)) << type;
        EXPECT_TRUE(rather(type, sword, bow)) << type;
    }
}

// wantsToPickUp and canHoldItem, class by class.
TEST(MobPickup, WhatAMobLeavesLying) {
    const ItemStack ink(it::kGlowInkSac, 1), spear(it::kIronSpear, 1), bow(it::kBow, 1), crossbow(it::kCrossbow, 1),
        egg(it::kEgg, 1), dirt(it::kDirt, 1);
    for (const u32 type : {et::kZombie, et::kHusk}) {
        EXPECT_FALSE(wants(classes_of(type), ink)) << type;
        EXPECT_TRUE(wants(classes_of(type), spear)) << type;
        EXPECT_TRUE(wants(classes_of(type), egg)) << type;
    }
    EXPECT_TRUE(wants(classes_of(et::kZombifiedPiglin), ink));  // ("return canHoldItem(itemStack)": not Zombie's)
    for (const u32 type : {et::kSkeleton, et::kStray, et::kBogged, et::kParched, et::kWitherSkeleton}) {
        EXPECT_FALSE(wants(classes_of(type), spear)) << type;
        EXPECT_TRUE(wants(classes_of(type), ink)) << type;
        EXPECT_TRUE(wants(classes_of(type), dirt)) << type;
    }
    EXPECT_TRUE(wants(classes_of(et::kSkeleton), bow) && wants(classes_of(et::kSkeleton), crossbow));
    EXPECT_FALSE(can_hold(classes_of(et::kWitherSkeleton), bow) || can_hold(classes_of(et::kWitherSkeleton), crossbow));
    EXPECT_FALSE(wants(classes_of(et::kWitherSkeleton), bow) || wants(classes_of(et::kWitherSkeleton), crossbow));
    for (const ItemStack* s : {&ink, &spear, &bow, &crossbow, &egg, &dirt}) EXPECT_TRUE(wants(classes_of(et::kCow), *s));
    // Zombie.canHoldItem: "itemStack.is(ItemTags.EGGS) && isBaby() && isPassenger()" - what its chicken lays, of any colour.
    for (const u32 type : {et::kZombie, et::kHusk, et::kZombifiedPiglin}) {
        for (const u32 laid : {it::kEgg, it::kBlueEgg, it::kBrownEgg}) {
            EXPECT_FALSE(wants(classes_of(type), ItemStack(laid, 1), true)) << type;
            EXPECT_TRUE(wants(classes_of(type), ItemStack(laid, 1), false)) << type;
        }
        EXPECT_TRUE(wants(classes_of(type), dirt, true)) << type;
    }
    EXPECT_TRUE(wants(classes_of(et::kSkeleton), egg, true));
}

// Equippable.canBeEquippedBy, and how many of a stack a slot takes (EquipmentSlot.limit).
TEST(MobPickup, WhomAPieceFits) {
    const ItemStack saddle(it::kSaddle, 1), barding(it::kIronHorseArmor, 1), wolf(it::kWolfArmor, 1), carpet(it::kRedCarpet, 1);
    EXPECT_TRUE(fits(saddle, et::kPig) && fits(saddle, et::kStrider) && fits(saddle, et::kHorse));
    EXPECT_FALSE(fits(saddle, et::kCow) || fits(saddle, et::kZombie) || fits(saddle, et::kPlayer));
    EXPECT_TRUE(fits(barding, et::kHorse) && !fits(barding, et::kPig) && !fits(barding, et::kSkeleton));
    EXPECT_TRUE(fits(wolf, et::kWolf) && !fits(wolf, et::kZombie));
    EXPECT_TRUE(fits(carpet, et::kLlama) && fits(carpet, et::kTraderLlama) && !fits(carpet, et::kSheep));
    EXPECT_TRUE(fits(ItemStack(it::kIronHelmet, 1), et::kZombie) && fits(ItemStack(it::kIronHelmet, 1), et::kCow));
    for (usize i = 1; i < std::size(combat::kWearers); ++i) EXPECT_LT(combat::kWearers[i - 1].item, combat::kWearers[i].item);
    // A camel and a camel husk: a saddle, and nothing that is worn on a body - all of which is made for somebody else, so what
    // AbstractHorse.canDispenserEquipIntoSlot says of that slot (`wears_saddle`, server/mobs/pickup.cpp) is never asked.
    EXPECT_TRUE(fits(saddle, et::kCamel) && fits(saddle, et::kCamelHusk));
    u32 on_a_body = 0;
    for (const combat::Wearers& w : combat::kWearers) {
        const ItemStack worn(w.item, 1);
        if (worn.equip_slot() != eq::kBody) continue;
        ++on_a_body;
        EXPECT_FALSE(fits(worn, et::kCamel) || fits(worn, et::kCamelHusk)) << w.item;
    }
    EXPECT_GT(on_a_body, 0u);

    EXPECT_EQ(taken_of(eq::kMainhand, 40), 40u);
    EXPECT_EQ(taken_of(eq::kOffhand, 40), 40u);
    for (const u32 slot : {eq::kFeet, eq::kLegs, eq::kChest, eq::kHead, eq::kBody, eq::kSaddle})
        EXPECT_EQ(taken_of(slot, 40), 1u);
    EXPECT_TRUE(armor_slot(eq::kFeet) && armor_slot(eq::kHead) && armor_slot(eq::kBody));
    EXPECT_FALSE(armor_slot(eq::kSaddle) || armor_slot(eq::kMainhand) || armor_slot(eq::kOffhand));
}
