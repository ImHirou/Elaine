// SPDX-License-Identifier: GPL-3.0-or-later
// A hit by hand: the arithmetic of Player.attack, and what the stacks in it say. The numbers are
// the game's own as players know them - a diamond sword's seven, a rested arm in five eighths of a
// second - worked out by hand from the methods in the 26.3 jar and the jar's item components.
#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <vector>

#include "item/ammo.hpp"
#include "item/combat.hpp"
#include "item/components.hpp"
#include "item/equippable.hpp"
#include "item/stack.hpp"
#include "server/entities/combat.hpp"

#include PROTO_GEN_ATTRIBUTES_HPP
#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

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
        for (const u32 number : {enchantment, level}) {
            u8 bytes[8];  // (put_varint stores eight bytes, whatever the number's length)
            value.insert(value.end(), bytes, proto::put_varint(bytes, number));
        }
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
    EXPECT_EQ(item::damage_type_of(ItemStack(it::kIronSword, 1)), item::kHoldersOwn);
    item::combat::Range own;
    const item::combat::Range* reach = item::attack_range_of(ItemStack(it::kWoodenSpear, 1), own);
    ASSERT_NE(reach, nullptr);
    EXPECT_EQ(reach->min_reach, 2.0f);
    EXPECT_EQ(reach->max_reach, 4.5f);
    EXPECT_EQ(reach->max_creative_reach, 6.5f);
    EXPECT_EQ(reach->hitbox_margin, 0.125f);
    EXPECT_EQ(item::attack_range_of(ItemStack(it::kIronSword, 1), own), nullptr);
    EXPECT_TRUE(item::is_piercing(ItemStack(it::kIronSpear, 1)));
    EXPECT_FALSE(item::is_piercing(ItemStack(it::kIronSword, 1)));
    item::Kinetic held_out;
    ASSERT_TRUE(item::is_kinetic(ItemStack(it::kIronSpear, 1)) && item::kinetic_of(ItemStack(it::kIronSpear, 1), held_out));
    EXPECT_EQ(held_out.delay_ticks, 12);
    EXPECT_FALSE(item::is_kinetic(ItemStack(it::kIronSword, 1)) || item::kinetic_of(ItemStack(it::kIronSword, 1), held_out));
    item::Blocks shield;
    ASSERT_TRUE(item::blocks_attacks(ItemStack(it::kShield, 1)) && item::blocks_of(ItemStack(it::kShield, 1), shield));
    EXPECT_EQ(shield.block_delay_seconds, 0.25f);
    for (u32 type = 0; type < dmg::kCount; ++type)
        EXPECT_EQ(shield.bypassed(type), (dmg::kTypes[type].tags & dmg::kTagBypassesShield) != 0) << dmg::kTypes[type].name;
    // All of what comes from before it, to a right angle; it wears by one more, from three points on.
    EXPECT_EQ(shield.keeps_off(dmg::kMobAttack, 7.5f, 1.5), 7.5f);
    EXPECT_EQ(shield.keeps_off(dmg::kMobAttack, 7.5f, 1.6), 0.0f);
    EXPECT_EQ(shield.worn_by(2.9f), 0);
    EXPECT_EQ(shield.worn_by(3.9f), 4);
    EXPECT_FALSE(item::blocks_attacks(ItemStack(it::kIronSword, 1)) || item::blocks_of(ItemStack(it::kIronSword, 1), shield));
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

// Equippable.equipOnInteract, canBeSheared and shearingSound, of the items that have them: what a click puts on somebody else,
// and what shears take off again. A horse's armor and a carpet only the second: they are put on in the screen of who wears them.
TEST(Combat, WhatIsPutOnOthersAndShornOff) {
    struct Case {
        u32 item;
        bool put_on, shorn;
        std::string_view sound;
    };
    for (const Case& c :
         {Case{it::kSaddle, true, true, "minecraft:item.saddle.unequip"},
          Case{it::kRedHarness, true, true, "minecraft:entity.happy_ghast.unequip"},
          Case{it::kIronNautilusArmor, true, true, "minecraft:item.armor.unequip_nautilus"},
          Case{it::kRedCarpet, false, true, "minecraft:item.llama_carpet.unequip"},
          Case{it::kLeatherHorseArmor, false, true, "minecraft:item.horse_armor.unequip"},
          Case{it::kWolfArmor, false, true, "minecraft:item.armor.unequip_wolf"}, Case{it::kIronChestplate, false, false, {}},
          Case{it::kElytra, false, false, {}}, Case{it::kCarvedPumpkin, false, false, {}}, Case{it::kShears, false, false, {}}}) {
        const ItemStack stack(c.item, 1);
        EXPECT_EQ(item::put_on_others(stack), c.put_on) << c.item;
        EXPECT_EQ(item::shorn_off(stack), c.shorn) << c.item;
        if (c.shorn)
            EXPECT_EQ(proto::gen::static_registry::kSoundEventNames[item::shearing_sound(stack).id], c.sound) << c.item;
        else
            EXPECT_FALSE(item::shearing_sound(stack)) << c.item;
        if (!c.shorn) continue;
        // One whose patch takes EQUIPPABLE away is worn by nobody.
        item::PatchBuilder b;
        b.remove(comp::kEquippable);
        item::PatchId id = 0;
        ASSERT_EQ(b.build(id), item::Verdict::kOk);
        const ItemStack bare(c.item, 1, id);  // (the one reference that `build` gave is this stack's from here on)
        EXPECT_FALSE(item::put_on_others(bare) || item::shorn_off(bare)) << c.item;
    }
    EXPECT_FALSE(item::put_on_others(ItemStack()) || item::shorn_off(ItemStack()));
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

// What boots do where their wearer goes (LOCATION_CHANGED, TICK: gen_boots.py), as the jar's files say it.
TEST(Combat, WhatEnchantmentsDoWhereTheirWearerGoes) {
    namespace c = item::combat;
    ASSERT_EQ(c::kDisksCount, 1u);
    const c::Disk& disk = c::kDisks[0];
    EXPECT_EQ(disk.enchantment, ench::kFrostWalker);
    EXPECT_EQ(item::level_value(disk.radius, 1), 3.0f);  // "clamped" of "linear", base 3, a block a level more
    EXPECT_EQ(item::level_value(disk.radius, 2), 4.0f);
    EXPECT_EQ(disk.least, 0.0f);
    EXPECT_EQ(disk.most, 16.0f);
    EXPECT_EQ(disk.offset[1], -1);
    EXPECT_EQ(disk.state, proto::gen::block::kFrostedIce);
    ASSERT_EQ(c::kQuickensCount, 1u);
    EXPECT_EQ(c::kQuickens[0].enchantment, ench::kSoulSpeed);
    ASSERT_EQ(c::kQuickens[0].count, 2);
    EXPECT_EQ(item::level_value(c::kQuickenGives[0].amount, 3), 0.0405f + 0.0105f * 2.0f);
    EXPECT_EQ(item::level_value(c::kQuickenGives[1].amount, 3), 1.0f);
    ASSERT_EQ(c::kWalkWearsCount, 1u);
    EXPECT_EQ(item::level_value(c::kWalkWears[0].chance, 1), 0.04f);  // whatever its level
    EXPECT_EQ(item::level_value(c::kWalkWears[0].chance, 3), 0.04f);
    EXPECT_TRUE(item::acts_where_it_goes(enchanted(it::kIronBoots, {{ench::kFrostWalker, 1}})));
    EXPECT_TRUE(item::acts_where_it_goes(enchanted(it::kIronBoots, {{ench::kFeatherFalling, 4}, {ench::kSoulSpeed, 1}})));
    EXPECT_FALSE(item::acts_where_it_goes(enchanted(it::kIronBoots, {{ench::kDepthStrider, 3}})));
    EXPECT_FALSE(item::acts_where_it_goes(ItemStack(it::kIronBoots, 1)));
    EXPECT_FALSE(item::acts_where_it_goes(ItemStack{}));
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
// EnchantmentHelper.processProjectileCount, processProjectileSpread, getPiercingCount, modifyCrossbowChargingTime and
// pickHighestLevel, by the values of the jar's multishot.json, piercing.json and quick_charge.json.
TEST(Combat, WhatEnchantmentsMakeOfAShot) {
    const ItemStack plain(it::kCrossbow, 1);
    EXPECT_EQ(item::projectile_count(plain, 1), 1);
    EXPECT_EQ(item::projectile_spread(plain, 0.0f), 0.0f);
    EXPECT_EQ(item::piercing_count(plain), 0);
    EXPECT_EQ(item::crossbow_charge_ticks(plain), 25);  // a second and a quarter
    const ItemStack multishot = enchanted(it::kCrossbow, {{ench::kMultishot, 1}});
    EXPECT_EQ(item::projectile_count(multishot, 1), 3);
    EXPECT_EQ(item::projectile_spread(multishot, 0.0f), 10.0f);
    EXPECT_EQ(item::projectile_count(enchanted(it::kCrossbow, {{ench::kMultishot, 100}}), 1), 201);
    EXPECT_EQ(item::piercing_count(enchanted(it::kCrossbow, {{ench::kPiercing, 4}})), 4);
    // Quick charge: a quarter of a second less a level - "Mth.floor(duration * 20.0f)" -, and none at all from the fifth on.
    const i32 ticks[] = {20, 15, 10, 5, 0, 0};
    for (u32 level = 1; level <= 6; ++level)
        EXPECT_EQ(item::crossbow_charge_ticks(enchanted(it::kCrossbow, {{ench::kQuickCharge, level}})), ticks[level - 1])
            << level;
    // What is heard as it loads: its own three, or by the level the start of quick charge's - which has no middle; a level past
    // the third is the third's.
    namespace snd = proto::gen::sound;
    const auto own = item::crossbow_charging_sounds(multishot);
    EXPECT_EQ(own.start, snd::kItemCrossbowLoadingStart);
    EXPECT_EQ(own.mid, snd::kItemCrossbowLoadingMiddle);
    EXPECT_EQ(own.end, snd::kItemCrossbowLoadingEnd);
    u32 before = 0;
    for (u32 level = 1; level <= 4; ++level) {
        const auto quick = item::crossbow_charging_sounds(enchanted(it::kCrossbow, {{ench::kQuickCharge, level}}));
        EXPECT_EQ(quick.mid, item::combat::kNoSound) << level;
        EXPECT_EQ(quick.end, snd::kItemCrossbowLoadingEnd) << level;
        EXPECT_NE(quick.start, own.start) << level;
        EXPECT_EQ(quick.start == before, level == 4) << level;
        before = quick.start;
    }
}

// ThrownTrident.getLoyaltyFromItem, EnchantmentHelper.getTridentSpinAttackStrength and pickHighestLevel(TRIDENT_SOUND), by the
// values of the jar's loyalty.json, riptide.json and impaling.json; and which tridents are not used once more.
TEST(Combat, WhatEnchantmentsMakeOfATrident) {
    const ItemStack plain(it::kTrident, 1);
    EXPECT_EQ(item::trident_loyalty(plain), 0);
    EXPECT_EQ(item::trident_spin_strength(plain), 0.0f);
    namespace snd = proto::gen::sound;
    EXPECT_EQ(item::trident_sound(plain), snd::kItemTridentThrow);
    EXPECT_FALSE(item::shines(plain));
    // Loyalty: one a level - a byte's worth of it, and no more ("Math.clamp(..., 0, 127)").
    for (const u32 level : {1u, 2u, 3u, 127u, 255u})
        EXPECT_EQ(item::trident_loyalty(enchanted(it::kTrident, {{ench::kLoyalty, level}})),
                  std::min(static_cast<i32>(level), 127));
    EXPECT_TRUE(item::shines(enchanted(it::kTrident, {{ench::kLoyalty, 1}})));
    // Riptide: one and a half, and three quarters more a level; heard by its level, a level past the third as the third.
    const float strength[] = {1.5f, 2.25f, 3.0f, 3.75f};
    u32 before = snd::kItemTridentThrow;
    for (u32 level = 1; level <= 4; ++level) {
        const ItemStack riptide = enchanted(it::kTrident, {{ench::kRiptide, level}});
        EXPECT_EQ(item::trident_spin_strength(riptide), strength[level - 1]) << level;
        EXPECT_EQ(item::trident_loyalty(riptide), 0);
        EXPECT_EQ(item::trident_sound(riptide) == before, level == 4) << level;
        before = item::trident_sound(riptide);
    }
    EXPECT_EQ(before, snd::kItemTridentRiptide3);
    // Impaling: two and a half a level, of what lives in water - thrown as in the hand.
    const ItemStack impaling = enchanted(it::kTrident, {{ench::kImpaling, 5}});
    const item::Hit cod{et::kCod, et::kPlayer, et::kTrident}, pig{et::kPig, et::kPlayer, et::kTrident};
    EXPECT_EQ(item::enchanted_damage(impaling, cod, 8.0f), 20.5f);
    EXPECT_EQ(item::enchanted_damage(impaling, pig, 8.0f), 8.0f);
    // ItemStack.nextDamageWillBreak: at one use less than it has.
    const i32 most = item::max_damage(plain);
    EXPECT_EQ(most, 250);
    EXPECT_FALSE(item::next_damage_breaks(plain));
    EXPECT_FALSE(item::next_damage_breaks(item::with_damage(plain, most - 2)));
    EXPECT_TRUE(item::next_damage_breaks(item::with_damage(plain, most - 1)));
    EXPECT_FALSE(item::next_damage_breaks(ItemStack(it::kStick, 1)));
}

// What calls lightning down (gen_combat.py: channeling), and on which blocks: a trident, on a lightning rod however old.
TEST(Combat, WhatChannelingStrikes) {
    namespace combat = proto::gen::combat;
    ASSERT_EQ(combat::kStrikesCount, 1u);
    ASSERT_EQ(combat::kBlockStrikesCount, 1u);
    const auto of = [](const combat::Strike& e, u32 type) { return (combat::kTypeSets[e.types][type >> 6] >> (type & 63)) & 1; };
    for (const combat::Strike& e : {combat::kStrikes[0], combat::kBlockStrikes[0]}) {
        EXPECT_EQ(e.enchantment, ench::kChanneling);
        EXPECT_TRUE(of(e, et::kTrident));
        EXPECT_FALSE(of(e, et::kArrow));
        EXPECT_FALSE(of(e, et::kPlayer));
        EXPECT_EQ(e.volume, 5.0f);
        EXPECT_EQ(e.pitch, 1.0f);
        EXPECT_EQ(e.sound, proto::gen::sound::kItemTridentThunder);
    }
    const auto struck = [](u32 state) {
        const u32 block = world::block_of(static_cast<world::BlockState>(state));
        return ((combat::kStruckBlocks[block >> 6] >> (block & 63)) & 1) != 0;
    };
    EXPECT_TRUE(struck(proto::gen::block::kLightningRod));
    EXPECT_FALSE(struck(proto::gen::block::kStone));
}

// CHARGED_PROJECTILES: a crossbow is loaded with stacks, each as it was, and is as it was made when they are gone.
TEST(Combat, ACrossbowHoldsWhatItIsLoadedWith) {
    ItemStack bow = enchanted(it::kCrossbow, {{ench::kPiercing, 1}});
    const ItemStack as_made = bow;
    EXPECT_FALSE(item::charged(bow));
    EXPECT_FALSE(item::charged(ItemStack(it::kCrossbow, 1)));
    std::vector<ItemStack> held;
    item::charged_projectiles(bow, held);
    EXPECT_TRUE(held.empty());
    // An arrow, and one that is nobody's: with INTANGIBLE_PROJECTILE beside what it had.
    const ItemStack arrow(it::kArrow, 1), free = item::with_intangible(arrow);
    EXPECT_FALSE(item::intangible(arrow));
    EXPECT_TRUE(item::intangible(free));
    EXPECT_EQ(item::with_intangible(free).patch(), free.patch());
    // "remove(DataComponents.INTANGIBLE_PROJECTILE)" - AbstractArrow's constructor, of the stack it is handed -: all else stays.
    EXPECT_EQ(item::without_intangible(free).patch(), arrow.patch());
    EXPECT_EQ(item::without_intangible(arrow).patch(), arrow.patch());
    const ItemStack worn = item::with_damage(ItemStack(it::kTrident, 1), 7);
    EXPECT_EQ(item::without_intangible(item::with_intangible(worn)).patch(), worn.patch());
    const ItemStack shots[] = {arrow, free, ItemStack{}, ItemStack(it::kSpectralArrow, 1)};
    ASSERT_TRUE(item::load(bow, shots));
    EXPECT_TRUE(item::charged(bow));
    EXPECT_EQ(bow.enchantment_level(ench::kPiercing), 1u);
    item::charged_projectiles(bow, held);
    ASSERT_EQ(held.size(), 3u);  // (nothing is no projectile)
    EXPECT_TRUE(item::matches(held[0], arrow));
    EXPECT_TRUE(item::matches(held[1], free));
    EXPECT_EQ(held[2].item(), it::kSpectralArrow);
    // On the wire: how many, then of each the item, how many, and its patch (ItemStackTemplate.STREAM_CODEC).
    const auto f = item::patches().find(bow.patch(), comp::kChargedProjectiles);
    ASSERT_EQ(f.state, item::Patches::State::kSet);
    EXPECT_EQ(f.value[0], 3u);
    item::unload(bow);
    EXPECT_FALSE(item::charged(bow));
    EXPECT_EQ(bow.patch(), as_made.patch());
}

// A stack of so many bytes of its own (CUSTOM_DATA: {a: [B; ...]}), beside what `stack` has.
ItemStack weighed(const ItemStack& stack, u32 bytes) {
    std::vector<u8> tag{10,
                        7,
                        0,
                        1,
                        'a',
                        static_cast<u8>(bytes >> 24),
                        static_cast<u8>(bytes >> 16),
                        static_cast<u8>(bytes >> 8),
                        static_cast<u8>(bytes)};
    tag.resize(tag.size() + bytes, 1);
    tag.push_back(0);
    item::PatchBuilder b(stack.patch());
    b.set(comp::kCustomData, tag);
    item::PatchId id = 0;
    EXPECT_EQ(b.build(id), item::Verdict::kOk);
    return ItemStack(stack.item(), stack.count(), id);
}

// AbstractArrow.firedFromWeapon: a copy of the weapon - of one whose copies would be more than kFiredBytes for the arrows of one
// shot, what is asked of it when they hit.
TEST(Combat, WhatAnArrowKeepsOfItsWeapon) {
    const ItemStack bow = item::with_damage(enchanted(it::kBow, {{ench::kFlame, 1}, {ench::kPower, 5}}), 7);
    EXPECT_EQ(bow.enchantment_level(ench::kPower), 5u);
    EXPECT_EQ(item::damage_value(bow), 7);
    const ItemStack light = weighed(bow, 1000), heavy = weighed(bow, 1000000);
    EXPECT_TRUE(item::matches(item::fired_from(light, 3), light));
    for (const ItemStack& kept : {item::fired_from(light, 17), item::fired_from(heavy, 1), item::fired_from(heavy, 1024)}) {
        EXPECT_EQ(kept.item(), it::kBow);
        EXPECT_EQ(kept.enchantment_level(ench::kPower), 5u);
        EXPECT_EQ(kept.enchantment_level(ench::kFlame), 1u);
        EXPECT_EQ(item::damage_value(kept), 7);
        EXPECT_EQ(kept.patch(), bow.patch());  // (nothing else of it)
    }
    EXPECT_TRUE(item::fired_from(ItemStack{}, 5).empty());
}

// INTANGIBLE_PROJECTILE beside so much else that both are more than a stack may hold: no stack, and none that lacks it.
TEST(Combat, WhatCannotBeMarkedIsNotShotForNothing) {
    ItemStack arrow(it::kArrow, 1);
    arrow = weighed(arrow, item::kMaxPatchBytes - 64);
    EXPECT_TRUE(item::intangible(item::with_intangible(arrow)));
    u32 most = item::kMaxPatchBytes - 64;
    while (item::patch_bytes(weighed(ItemStack(it::kArrow, 1), most)) < item::kMaxPatchBytes) ++most;
    arrow = weighed(ItemStack(it::kArrow, 1), most);
    ASSERT_EQ(item::patch_bytes(arrow), item::kMaxPatchBytes);
    EXPECT_TRUE(item::with_intangible(arrow).empty());
}

// DataComponents.FIREWORKS: a rocket's own - one measure of gunpowder and no star -, a patch's, and none.
TEST(Combat, WhatIsInAFirework) {
    const item::Fireworks own = item::fireworks_of(ItemStack(it::kFireworkRocket, 1));
    EXPECT_EQ(own.flight, 1);
    EXPECT_EQ(own.stars, 0u);
    item::PatchBuilder b;
    // flight 3; two stars: a shape, no colours, none it fades to, no trail, no twinkle
    b.set(comp::kFireworks, std::vector<u8>{3, 2, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0});
    item::PatchId id = 0;
    ASSERT_EQ(b.build(id), item::Verdict::kOk);
    const ItemStack made(it::kFireworkRocket, 5, id);
    EXPECT_EQ(item::fireworks_of(made).flight, 3);
    EXPECT_EQ(item::fireworks_of(made).stars, 2u);
    EXPECT_EQ(item::fireworks_of(ItemStack(it::kArrow, 1)).stars, 0u);
    EXPECT_EQ(item::fireworks_of(ItemStack{}).flight, 0);
    // What a crossbow is loaded with says how hard it shoots.
    ItemStack bow(it::kCrossbow, 1);
    EXPECT_FALSE(item::charged_with(bow, it::kFireworkRocket));
    const ItemStack shots[] = {ItemStack(it::kArrow, 1), made.with_count(1)};
    ASSERT_TRUE(item::load(bow, shots));
    EXPECT_TRUE(item::charged_with(bow, it::kFireworkRocket));
    EXPECT_FALSE(item::charged_with(bow, it::kSpectralArrow));
}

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
