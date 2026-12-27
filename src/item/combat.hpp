// SPDX-License-Identifier: GPL-3.0-or-later
// What a hit asks of the stacks in it: the stack that deals it - the attribute modifiers it gives
// its holder, what it is as a weapon, what its enchantments add to the damage and the push - and
// the stacks its victim wears - what their enchantments keep off. Tables of the items' own
// components and of the jar's enchantments (tools/mcgen/gen_combat.py).
//
// As with a tool (item/tool.hpp), a stack's weapon is its item's: a patch may take one of these
// components away, and one that sets another is no stack here (item/components.cpp refuses it).
// The three a patch may say are read from it: ATTRIBUTE_MODIFIERS, ENCHANTMENTS and MINIMUM_ATTACK_CHARGE.
#pragma once

#include <vector>

#include "base/types.hpp"
#include "item/stack.hpp"
#include "item/tool.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_COMBAT_HPP

namespace item {

namespace combat = proto::gen::combat;

// LevelBasedValue.calculate
float level_value(const combat::Level& v, i32 level);

// Of the ATTRIBUTE_MODIFIERS a patch says so many bytes are read, and what stands behind them gives nothing: whoever is in
// creative mode decides how many there are, and they are gone through whenever a hand holds another stack.
inline constexpr u32 kMostModifierBytes = 8192;
// ItemAttributeModifiers.forEach(slot, consumer): the modifiers the stack's ATTRIBUTE_MODIFIERS
// give whoever has it in EquipmentSlot `slot` - the first half of ItemStack.forEachModifier, whose
// second is the enchantments' (enchantment_modifiers).
void item_modifiers(const ItemStack& stack, u32 slot, std::vector<Given>& out);

// The row of the stack's own components: kItems[0] for a stack that has none of them. Each
// reader below is that row's, less what a patch took away.
const combat::Item& combat_row(const ItemStack& stack);
// ItemAttributeModifiers.compute(attribute, baseValue, slot): what those modifiers alone make of a base in a slot.
double attribute_with(const ItemStack& stack, u32 attribute, double base, u32 slot);

// ItemStack.get(DataComponents.WEAPON)
struct Weapon {
    bool is = false;
    i32 wear_per_attack = 0;         // Weapon.itemDamagePerAttack
    float disables_blocking = 0.0f;  // Weapon.disableBlockingForSeconds
};
Weapon weapon_of(const ItemStack& stack);
// ItemStack.get(DataComponents.DAMAGE_TYPE): the damage type its hits are, combat::kNone for its holder's.
u32 damage_type_of(const ItemStack& stack);
// ItemStack.getOrDefault(DataComponents.MINIMUM_ATTACK_CHARGE, 0.0f)
float minimum_attack_charge(const ItemStack& stack);
// ATTACK_RANGE, KINETIC_WEAPON, PIERCING_WEAPON, BLOCKS_ATTACKS: null without the component.
const combat::Range* attack_range_of(const ItemStack& stack);
const combat::Kinetic* kinetic_of(const ItemStack& stack);
const combat::Piercing* piercing_of(const ItemStack& stack);
const combat::Blocks* blocks_of(const ItemStack& stack);
// ItemStack.canBeHurtBy(source), the other way round: DAMAGE_RESISTANT names the type of this damage (an id of
// minecraft:damage_type) - what is of netherite does not burn, and a nether star is not blown up. Asked of what an item on the
// ground meets, and of what is worn by whoever is hit.
bool resists(const ItemStack& stack, u32 damage_type);
// LivingEntity.canGlideUsing(stack, slot): it has GLIDER, is worn where it belongs, and one more use would not be its end.
bool can_glide_with(const ItemStack& stack, u32 slot);
// Whether an enchantment of the stack does something where whoever wears it goes (LOCATION_CHANGED, TICK: gen_boots.py).
bool acts_where_it_goes(const ItemStack& stack);
// ItemStack.is(ItemTags.SWORDS)
bool is_sword(const ItemStack& stack);

// The entities a hit's requirements ask about, as entity types (kNoType: there is none).
inline constexpr u32 kNoType = ~0u;
struct Hit {
    u32 victim = kNoType;    // LootContextParams.THIS_ENTITY
    u32 attacker = kNoType;  // ATTACKING_ENTITY
    u32 direct = kNoType;    // DIRECT_ATTACKING_ENTITY
};
// EnchantmentHelper.modifyDamage / modifyKnockback / modifyFallBasedDamage / modifyArmorEffectiveness:
// `value` as the enchantments of `weapon` leave it - every one it has, whichever slot they are for.
float enchanted_damage(const ItemStack& weapon, const Hit& hit, float value);
float enchanted_knockback(const ItemStack& weapon, const Hit& hit, float value);
// EnchantmentHelper.onProjectileSpawned, of what a weapon shoots - PROJECTILE_SPAWNED, Ignite: for how many
// seconds it burns from the moment it is there (flame); 0: it does not.
float shot_ignite_seconds(const ItemStack& weapon);
// EnchantmentHelper.processAmmoUse(weapon, ammo, count) - AMMO_USE: how many of `ammo` a shot uses up, of the
// `count` it would (infinity: none of a plain arrow).
i32 ammo_use(const ItemStack& weapon, const ItemStack& ammo, i32 count);
float enchanted_smash(const ItemStack& weapon, const Hit& hit, float value);
float enchanted_armor_effectiveness(const ItemStack& weapon, const Hit& hit, float value);
// Enchantment.modifyDamageProtection / isImmuneToDamage, of one stack in EquipmentSlot `slot`
// (runIterationOnItem: the enchantments that are for that slot) against damage of a type with `tags`.
float damage_protection(const ItemStack& piece, u32 slot, u64 tags, float value);
bool damage_immunity(const ItemStack& piece, u32 slot, u64 tags);
// Enchantment.matchingSlot, of an enchantment that a row of gen::combat is about: one of the jar's.
inline bool enchantment_for_slot(u32 enchantment, u32 slot) { return (combat::jar::kSlots[enchantment] >> slot) & 1; }
// ...and of any there is.
inline bool enchantment_matches_slot(u32 enchantment, u32 slot) { return (combat::kSlots[enchantment] >> slot) & 1; }

}  // namespace item
