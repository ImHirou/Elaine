// SPDX-License-Identifier: GPL-3.0-or-later
// A hit by hand: the arithmetic of Player.attack, and what the stacks in it say. The numbers are
// the game's own as players know them - a diamond sword's seven, a rested arm in five eighths of a
// second - worked out by hand from the methods in the 26.3 jar and the jar's item components.
#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <vector>

#include "item/combat.hpp"
#include "item/components.hpp"
#include "item/stack.hpp"
#include "server/entities/combat.hpp"

#include PROTO_GEN_ATTRIBUTES_HPP
#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP

using item::ItemStack;
namespace it = proto::gen::item;
namespace comp = proto::gen::component;
namespace ench = proto::gen::reg::enchantment;
namespace attr = proto::gen::attribute;
namespace dmg = proto::gen::damage;
namespace et = proto::gen::entity_type;
namespace equip = item::equip;
namespace hit = server::hit;

namespace {

ItemStack enchanted(u32 what, std::initializer_list<std::pair<u32, u32>> levels) {  // (by enchantment id, as a patch holds them)
    std::vector<u8> value{static_cast<u8>(levels.size())};
    for (const auto& [enchantment, level] : levels)
        value.push_back(static_cast<u8>(enchantment)), value.push_back(static_cast<u8>(level));
    item::PatchBuilder b;
    b.set(comp::kEnchantments, value);
    item::PatchId id = 0;
    EXPECT_EQ(b.build(id), item::Verdict::kOk);
    return ItemStack(what, 1, id);
}

std::vector<item::Given> given(const ItemStack& stack, u32 slot) {
    std::vector<item::Given> out;
    item::item_modifiers(stack, slot, out);
    return out;
}

}  // namespace

// Player.getCurrentItemAttackStrengthDelay, getAttackStrengthScale, baseDamageScaleFactor.
TEST(Combat, AnArmRestsForAsLongAsItsAttackSpeedSays) {
    // A fist: attack_speed 4, five ticks. A sword: 4 - 2.4 (a float's), twelve and a half.
    EXPECT_EQ(hit::strength_delay(4.0), 5.0f);
    const float sword = hit::strength_delay(4.0 + static_cast<double>(-2.4f));
    EXPECT_FLOAT_EQ(sword, 12.5f);
    // The tick of a hit counts for half: after no tick at all a sword is at a twenty-fifth.
    EXPECT_FLOAT_EQ(hit::strength_scale(0, 0.5f, sword), 0.04f);
    EXPECT_FLOAT_EQ(hit::strength_scale(6, 0.5f, sword), 0.52f);
    // (A float's -2.4 is a hair more than that, and the twelfth tick a hair short of all of it.)
    EXPECT_GT(hit::strength_scale(12, 0.5f, sword), 0.9999f);
    EXPECT_LT(hit::strength_scale(12, 0.5f, sword), 1.0f);
    EXPECT_GT(hit::strength_scale(11, 0.5f, sword), 0.9f);  // a "full strength" hit from the eleventh tick on
    EXPECT_LT(hit::strength_scale(10, 0.5f, sword), 0.9f);
    EXPECT_EQ(hit::strength_scale(13, 0.5f, sword), 1.0f);
    EXPECT_EQ(hit::strength_scale(400, 0.5f, sword), 1.0f);
    // An attack speed of nothing: an arm that never rests enough.
    EXPECT_EQ(hit::strength_scale(1000, 0.5f, hit::strength_delay(0.0)), 0.0f);
    // What a hit takes is a fifth of its damage at no strength, all of it at full, by the square between.
    EXPECT_EQ(hit::damage_scale(0.0f), 0.2f);
    EXPECT_EQ(hit::damage_scale(1.0f), 1.0f);
    EXPECT_FLOAT_EQ(hit::damage_scale(0.5f), 0.4f);
}

// Player.cannotAttackWithItem: a spear wants a whole charge, give or take five ticks.
TEST(Combat, ASpearWantsItsCharge) {
    const float iron = hit::strength_delay(4.0 + static_cast<double>(-2.9473684f));  // nineteen ticks
    EXPECT_NEAR(iron, 19.0f, 1e-4f);
    EXPECT_TRUE(hit::charge_short(1.0f, 0, 5, iron));
    EXPECT_TRUE(hit::charge_short(1.0f, 13, 5, iron));
    EXPECT_FALSE(hit::charge_short(1.0f, 15, 5, iron));
    EXPECT_FALSE(hit::charge_short(0.0f, 0, 5, iron));  // what asks for none
    EXPECT_EQ(item::minimum_attack_charge(ItemStack(it::kIronSpear, 1)), 1.0f);
    EXPECT_EQ(item::minimum_attack_charge(ItemStack(it::kIronSword, 1)), 0.0f);
}

// ItemAttributeModifiers.forEach(slot): the jar's item components.
TEST(Combat, AnItemsOwnModifiers) {
    const auto sword = given(ItemStack(it::kDiamondSword, 1), equip::kMainhand);
    ASSERT_EQ(sword.size(), 2u);
    EXPECT_EQ(sword[0].attribute, attr::kAttackDamage);
    EXPECT_EQ(sword[0].id, "minecraft:base_attack_damage");
    EXPECT_EQ(sword[0].amount, 6.0);
    EXPECT_EQ(sword[0].operation, 0u);
    EXPECT_EQ(sword[1].attribute, attr::kAttackSpeed);
    EXPECT_EQ(sword[1].id, "minecraft:base_attack_speed");
    EXPECT_EQ(sword[1].amount, static_cast<double>(-2.4f));
    EXPECT_TRUE(given(ItemStack(it::kDiamondSword, 1), equip::kOffhand).empty());  // in the main hand only
    const auto mace = given(ItemStack(it::kMace, 1), equip::kMainhand);
    ASSERT_EQ(mace.size(), 2u);
    EXPECT_EQ(mace[0].amount, 5.0);
    EXPECT_EQ(mace[1].amount, static_cast<double>(-3.4f));
    const auto plate = given(ItemStack(it::kIronChestplate, 1), equip::kChest);
    ASSERT_EQ(plate.size(), 2u);
    EXPECT_EQ(plate[0].attribute, attr::kArmor);
    EXPECT_EQ(plate[0].id, "minecraft:armor.chestplate");
    EXPECT_EQ(plate[0].amount, 6.0);
    EXPECT_EQ(plate[1].attribute, attr::kArmorToughness);
    EXPECT_TRUE(given(ItemStack(it::kIronChestplate, 1), equip::kMainhand).empty());  // worn, not held
    EXPECT_EQ(given(ItemStack(it::kNetheriteBoots, 1), equip::kFeet).size(), 3u);     // ...and knockback resistance
    EXPECT_TRUE(given(ItemStack(it::kStick, 1), equip::kMainhand).empty());
    EXPECT_TRUE(given(ItemStack(), equip::kMainhand).empty());

    // A patch that takes the component away leaves a sword that hits like a fist.
    item::PatchBuilder b;
    b.remove(comp::kAttributeModifiers);
    item::PatchId bare = 0;
    ASSERT_EQ(b.build(bare), item::Verdict::kOk);
    EXPECT_TRUE(given(ItemStack(it::kDiamondSword, 1, bare), equip::kMainhand).empty());
}

// WEAPON, DAMAGE_TYPE, ATTACK_RANGE, #swords.
TEST(Combat, WhatAStackIsAsAWeapon) {
    const item::Weapon sword = item::weapon_of(ItemStack(it::kIronSword, 1));
    EXPECT_TRUE(sword.is);
    EXPECT_EQ(sword.wear_per_attack, 1);
    EXPECT_EQ(sword.disables_blocking, 0.0f);
    const item::Weapon axe = item::weapon_of(ItemStack(it::kIronAxe, 1));
    EXPECT_TRUE(axe.is);
    EXPECT_EQ(axe.wear_per_attack, 2);
    EXPECT_EQ(axe.disables_blocking, 5.0f);
    EXPECT_EQ(item::weapon_of(ItemStack(it::kIronPickaxe, 1)).wear_per_attack, 2);
    EXPECT_FALSE(item::weapon_of(ItemStack(it::kStick, 1)).is);
    EXPECT_FALSE(item::weapon_of(ItemStack()).is);
    EXPECT_TRUE(item::is_sword(ItemStack(it::kWoodenSword, 1)));
    EXPECT_FALSE(item::is_sword(ItemStack(it::kIronAxe, 1)));
    EXPECT_FALSE(item::is_sword(ItemStack(it::kIronSpear, 1)));
    EXPECT_EQ(item::damage_type_of(ItemStack(it::kIronSpear, 1)), dmg::kSpear);
    EXPECT_EQ(item::damage_type_of(ItemStack(it::kIronSword, 1)), item::combat::kNone);
    const item::combat::Range* reach = item::attack_range_of(ItemStack(it::kWoodenSpear, 1));
    ASSERT_NE(reach, nullptr);
    EXPECT_EQ(reach->min_reach, 2.0f);
    EXPECT_EQ(reach->max_reach, 4.5f);
    EXPECT_EQ(reach->max_creative_reach, 6.5f);
    EXPECT_EQ(reach->hitbox_margin, 0.125f);
    EXPECT_EQ(item::attack_range_of(ItemStack(it::kIronSword, 1)), nullptr);
    ASSERT_NE(item::piercing_of(ItemStack(it::kIronSpear, 1)), nullptr);
    ASSERT_NE(item::kinetic_of(ItemStack(it::kIronSpear, 1)), nullptr);
    EXPECT_EQ(item::kinetic_of(ItemStack(it::kIronSpear, 1))->delay_ticks, 12);
    ASSERT_NE(item::blocks_of(ItemStack(it::kShield, 1)), nullptr);
    EXPECT_EQ(item::blocks_of(ItemStack(it::kShield, 1))->block_delay_seconds, 0.25f);
    EXPECT_EQ(item::blocks_of(ItemStack(it::kShield, 1))->bypassed_by, dmg::kTagBypassesShield);
}

// CombatRules, and LivingEntity.doHurtEquipment's share.
TEST(Combat, WhatArmorKeepsOff) {
    // Iron on chest and head, eight points, against nine: 8 - 9 / 2 = 3.5 twenty-fifths.
    EXPECT_FLOAT_EQ(hit::armor_fraction(9.0f, 8.0f, 0.0f), 0.14f);
    EXPECT_FLOAT_EQ(hit::after_armor(9.0f, hit::armor_fraction(9.0f, 8.0f, 0.0f)), 7.74f);
    // All diamond - twenty points, eight of toughness - against the same: 20 - 9 / 4.
    EXPECT_FLOAT_EQ(hit::armor_fraction(9.0f, 20.0f, 8.0f), 0.71f);
    // A hard hit leaves a fifth of the armor standing, and no more than twenty points count.
    EXPECT_FLOAT_EQ(hit::armor_fraction(1000.0f, 8.0f, 0.0f), 1.6f / 25.0f);
    EXPECT_FLOAT_EQ(hit::armor_fraction(0.0f, 30.0f, 0.0f), 0.8f);
    EXPECT_EQ(hit::armor_fraction(5.0f, 0.0f, 0.0f), 0.0f);
    // Protection: a twenty-fifth a point, of twenty at most.
    EXPECT_FLOAT_EQ(hit::after_protection(10.0f, 4.0f), 8.4f);
    EXPECT_FLOAT_EQ(hit::after_protection(10.0f, 40.0f), 2.0f);
    // A quarter of a hit off each piece, a point at least.
    EXPECT_EQ(hit::armor_wear(9.0f), 2);
    EXPECT_EQ(hit::armor_wear(0.5f), 1);
    EXPECT_EQ(hit::armor_wear(40.0f), 10);
    EXPECT_EQ(hit::armor_wear(3.4028235e38f), 2147483647);  // "(int)" of more than an int holds
    EXPECT_TRUE(item::wears_when_hurt(ItemStack(it::kIronChestplate, 1)));
    EXPECT_FALSE(item::wears_when_hurt(ItemStack(it::kElytra, 1)));
    EXPECT_TRUE(item::swappable(ItemStack(it::kIronChestplate, 1)));
    EXPECT_FALSE(item::swappable(ItemStack(it::kCarvedPumpkin, 1)));
}

// LivingEntity.canGlideUsing: what has GLIDER, is worn where its EQUIPPABLE has it, and would not break with its next use
// (ItemStack.nextDamageWillBreak: an elytra has 432, and one with 431 of them gone is folded).
TEST(Combat, WhatOneGlidesWith) {
    const auto elytra = [](std::initializer_list<std::pair<u32, std::vector<u8>>> set, u32 without = ~0u) {
        item::PatchBuilder b;
        for (const auto& [type, value] : set) b.set(type, value);
        if (without != ~0u) b.remove(without);
        item::PatchId id = 0;
        EXPECT_EQ(b.build(id), item::Verdict::kOk);
        return ItemStack(it::kElytra, 1, id);
    };
    EXPECT_TRUE(item::can_glide_with(ItemStack(it::kElytra, 1), equip::kChest));
    EXPECT_FALSE(item::can_glide_with(ItemStack(it::kElytra, 1), equip::kMainhand));
    EXPECT_FALSE(item::can_glide_with(ItemStack(it::kIronChestplate, 1), equip::kChest));
    EXPECT_FALSE(item::can_glide_with(ItemStack(), equip::kChest));
    // (Its damage as a VarInt: 430, 431.)
    EXPECT_TRUE(item::can_glide_with(elytra({{comp::kDamage, {0xAE, 0x03}}}), equip::kChest));
    EXPECT_FALSE(item::can_glide_with(elytra({{comp::kDamage, {0xAF, 0x03}}}), equip::kChest));
    EXPECT_TRUE(item::can_glide_with(elytra({{comp::kDamage, {0xAF, 0x03}}, {comp::kUnbreakable, {}}}), equip::kChest));
    EXPECT_FALSE(item::can_glide_with(elytra({}, comp::kGlider), equip::kChest));
}

// MaceItem.getAttackDamageBonus.
TEST(Combat, AMaceIsHarderByTheFallBehindIt) {
    EXPECT_EQ(hit::smash_damage(2.0), 8.0);
    EXPECT_EQ(hit::smash_damage(3.0), 12.0);
    EXPECT_EQ(hit::smash_damage(5.0), 16.0);
    EXPECT_EQ(hit::smash_damage(8.0), 22.0);
    EXPECT_EQ(hit::smash_damage(10.0), 24.0);
    EXPECT_EQ(ItemStack(it::kMace, 1).info().kind, proto::gen::item_kind::kMace);
    EXPECT_EQ(ItemStack(it::kIronSword, 1).info().kind, proto::gen::item_kind::kPlain);
}

// EnchantmentHelper.modifyDamage and its like: the jar's enchantments.
TEST(Combat, WhatEnchantmentsAddToAHit) {
    const item::Hit pig{et::kPig, et::kPlayer, et::kPlayer}, zombie{et::kZombie, et::kPlayer, et::kPlayer},
        spider{et::kSpider, et::kPlayer, et::kPlayer};
    const ItemStack plain(it::kIronSword, 1);
    EXPECT_EQ(item::enchanted_damage(plain, pig, 6.0f), 6.0f);
    // Sharpness: a point, and half a point a level more.
    EXPECT_EQ(item::enchanted_damage(enchanted(it::kIronSword, {{ench::kSharpness, 1}}), pig, 6.0f), 7.0f);
    EXPECT_EQ(item::enchanted_damage(enchanted(it::kIronSword, {{ench::kSharpness, 5}}), pig, 6.0f), 9.0f);
    // Smite: two and a half a level, of what is undead; bane of arthropods the same of what crawls.
    const ItemStack smite = enchanted(it::kIronSword, {{ench::kSmite, 2}});
    EXPECT_EQ(item::enchanted_damage(smite, zombie, 6.0f), 11.0f);
    EXPECT_EQ(item::enchanted_damage(smite, pig, 6.0f), 6.0f);
    const ItemStack bane = enchanted(it::kIronSword, {{ench::kBaneOfArthropods, 3}});
    EXPECT_EQ(item::enchanted_damage(bane, spider, 6.0f), 13.5f);
    EXPECT_EQ(item::enchanted_damage(bane, zombie, 6.0f), 6.0f);
    // Power is an arrow's: of a hit by hand it adds nothing.
    EXPECT_EQ(item::enchanted_damage(enchanted(it::kBow, {{ench::kPower, 5}}), pig, 1.0f), 1.0f);
    // Knockback: a point a level (which LivingEntity.getKnockback halves).
    EXPECT_EQ(item::enchanted_knockback(enchanted(it::kIronSword, {{ench::kKnockback, 2}}), pig, 0.0f), 2.0f);
    EXPECT_EQ(item::enchanted_knockback(plain, pig, 0.0f), 0.0f);
    // Density: half a point a level for every block fallen; breach: 15 % a level off what armor keeps.
    EXPECT_EQ(item::enchanted_smash(enchanted(it::kMace, {{ench::kDensity, 3}}), pig, 0.0f), 1.5f);
    EXPECT_FLOAT_EQ(item::enchanted_armor_effectiveness(enchanted(it::kMace, {{ench::kBreach, 2}}), pig, 0.8f), 0.5f);
}

// Enchantment.modifyDamageProtection / isImmuneToDamage: by the slot the stack is in and the tags of the damage.
TEST(Combat, WhatEnchantmentsKeepOff) {
    const u64 plain = dmg::kTypes[dmg::kPlayerAttack].tags, fire = dmg::kTypes[dmg::kOnFire].tags,
              fall = dmg::kTypes[dmg::kFall].tags, blast = dmg::kTypes[dmg::kExplosion].tags,
              beyond = dmg::kTypes[dmg::kOutOfWorld].tags, magma = dmg::kTypes[dmg::kHotFloor].tags;
    const ItemStack prot = enchanted(it::kIronChestplate, {{ench::kProtection, 4}});
    EXPECT_EQ(item::damage_protection(prot, equip::kChest, plain, 0.0f), 4.0f);
    EXPECT_EQ(item::damage_protection(prot, equip::kChest, fire, 1.0f), 5.0f);
    EXPECT_EQ(item::damage_protection(prot, equip::kChest, beyond, 0.0f), 0.0f);    // #bypasses_invulnerability
    EXPECT_EQ(item::damage_protection(prot, equip::kMainhand, plain, 0.0f), 0.0f);  // held, not worn
    const ItemStack fireproof = enchanted(it::kIronChestplate, {{ench::kFireProtection, 3}});
    EXPECT_EQ(item::damage_protection(fireproof, equip::kChest, fire, 0.0f), 6.0f);
    EXPECT_EQ(item::damage_protection(fireproof, equip::kChest, plain, 0.0f), 0.0f);
    EXPECT_EQ(item::damage_protection(enchanted(it::kIronBoots, {{ench::kFeatherFalling, 4}}), equip::kFeet, fall, 0.0f), 12.0f);
    EXPECT_EQ(item::damage_protection(enchanted(it::kIronBoots, {{ench::kBlastProtection, 2}}), equip::kFeet, blast, 0.0f), 4.0f);
    EXPECT_EQ(item::damage_protection(ItemStack(it::kIronChestplate, 1), equip::kChest, plain, 0.0f), 0.0f);
    // Frost walker: what burns from below does not burn its wearer.
    const ItemStack frost = enchanted(it::kIronBoots, {{ench::kFrostWalker, 1}});
    EXPECT_TRUE(item::damage_immunity(frost, equip::kFeet, magma));
    EXPECT_FALSE(item::damage_immunity(frost, equip::kFeet, fire));
    EXPECT_FALSE(item::damage_immunity(frost, equip::kHead, magma));
}

// Player.hurtServer, of a hit that scales with the difficulty: nothing in a peaceful world; on easy half of it and one
// more, and never more than it was ("Math.min(damage / 2.0f + 1.0f, damage)": two and less stay what they are); on
// hard half as much again.
TEST(Combat, WhatADifficultyMakesOfAHit) {
    using server::Difficulty;
    struct Row {
        float damage, easy, hard;
    };
    for (const Row& r : {Row{3.0f, 2.5f, 4.5f}, Row{6.0f, 4.0f, 9.0f}, Row{43.0f, 22.5f, 64.5f}, Row{2.0f, 2.0f, 3.0f},
                         Row{1.0f, 1.0f, 1.5f}, Row{0.5f, 0.5f, 0.75f}, Row{0.0f, 0.0f, 0.0f}}) {
        EXPECT_EQ(hit::by_difficulty(r.damage, Difficulty::kPeaceful), 0.0f) << r.damage;
        EXPECT_EQ(hit::by_difficulty(r.damage, Difficulty::kEasy), r.easy) << r.damage;
        EXPECT_EQ(hit::by_difficulty(r.damage, Difficulty::kNormal), r.damage);
        EXPECT_EQ(hit::by_difficulty(r.damage, Difficulty::kHard), r.hard) << r.damage;
    }
    // "damage * 3.0f / 2.0f", in that order: three times 2e38 is no number of a float's, though half as much again is
    // one. (LivingEntity.hurtServer makes the greatest float of it: entity::finite_damage.)
    EXPECT_TRUE(std::isinf(hit::by_difficulty(2e38f, Difficulty::kHard)));
    EXPECT_TRUE(std::isnan(hit::by_difficulty(std::numeric_limits<float>::quiet_NaN(), Difficulty::kEasy)));
}
