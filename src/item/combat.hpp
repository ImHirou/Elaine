// SPDX-License-Identifier: GPL-3.0-or-later
// What a hit asks of the stacks in it: the stack that deals it - the attribute modifiers it gives
// its holder, what it is as a weapon, what its enchantments add to the damage and the push - and
// the stacks its victim wears - what their enchantments keep off. Tables of the items' own
// components and of the jar's enchantments (tools/mcgen/gen_combat.py).
//
// As with a tool (item/tool.hpp), a stack without a patch has the row of its item, and what a patch says is read from it where
// it is asked for (item/patched.hpp).
#pragma once

#include <vector>

#include "base/types.hpp"
#include "item/patched.hpp"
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
// ItemStack.get(DataComponents.DAMAGE_TYPE): the damage type its hits are, kHoldersOwn for its holder's.
inline constexpr u32 kHoldersOwn = ~0u;
u32 damage_type_of(const ItemStack& stack);
// ItemStack.getOrDefault(DataComponents.MINIMUM_ATTACK_CHARGE, 0.0f)
float minimum_attack_charge(const ItemStack& stack);
// ItemStack.get(ATTACK_RANGE): null without one. `own` is where that of a patch is put.
const combat::Range* attack_range_of(const ItemStack& stack, combat::Range& own);
// ItemStack.get(PIERCING_WEAPON), and whether there is one: a hit with it is a stab. (A sound that a patch names lies in it:
// whoever goes by one holds the stack for as long.)
struct Piercing {
    bool deals_knockback = true, dismounts = false;
    Sound sound, hit_sound;
};
bool piercing_of(const ItemStack& stack, Piercing& out);
bool is_piercing(const ItemStack& stack);
// ItemStack.get(KINETIC_WEAPON), and whether there is one: it is held out. (Of a condition that there is not the ticks are -1.
// How far it is held forward - forwardMovement - is a client's to draw.)
struct Kinetic {
    i32 contact_cooldown_ticks = 10, delay_ticks = 0;
    combat::Condition dismount{-1, 0.0f, 0.0f}, knockback{-1, 0.0f, 0.0f}, damage{-1, 0.0f, 0.0f};
    float damage_multiplier = 1.0f;
    Sound sound;  // (its hit_sound its holder's client makes)
};
bool kinetic_of(const ItemStack& stack, Kinetic& out);
bool is_kinetic(const ItemStack& stack);
// ItemStack.get(BLOCKS_ATTACKS), and whether there is one: it is held up. What a patch says of its reductions lies in it: whoever
// goes by one holds the stack for as long.
class Blocks {
  public:
    float block_delay_seconds = 0.0f, disable_cooldown_scale = 1.0f;
    Sound block_sound, disabled_sound;
    // "bypassedBy.map(set -> set.contains(source.typeHolder())).orElse(false)", of a damage type
    bool bypassed(u32 damage_type) const;
    // resolveBlockedDamage: what of the damage it keeps off that comes from so far to the side - an angle in radians.
    float keeps_off(u32 damage_type, float damage, double angle) const;
    // ItemDamageFunction.apply: what keeping off so much wears it by.
    i32 worn_by(float damage) const;

  private:
    friend bool blocks_of(const ItemStack& stack, Blocks& out);
    float threshold_ = 1.0f, base_ = 0.0f, factor_ = 1.0f;
    const combat::Blocks* row_ = nullptr;  // an item's own: its reductions and what goes by it are there; else
    std::span<const u8> reductions_;       // as their StreamCodec wrote them, behind their number
    u32 count_ = 0;
    bool some_bypass_ = false;
    Holders bypass_;
};
bool blocks_of(const ItemStack& stack, Blocks& out);
bool blocks_attacks(const ItemStack& stack);
// ItemStack.canBeHurtBy(source), the other way round: DAMAGE_RESISTANT names the type of this damage (an id of
// minecraft:damage_type) - what is of netherite does not burn, and a nether star is not blown up. Asked of what an item on the
// ground meets, and of what is worn by whoever is hit.
bool resists(const ItemStack& stack, u32 damage_type);
// LivingEntity.canGlideUsing(stack, slot): it has GLIDER, is worn where it belongs, and one more use would not be its end.
bool can_glide_with(const ItemStack& stack, u32 slot);
// EnchantmentHelper.has(stack, componentType): whether an enchantment of the stack has a component of EnchantmentEffectComponents
// (combat::kDoes..., of a data pack's as of the jar's) - PREVENT_EQUIPMENT_DROP, the curse of vanishing; PREVENT_ARMOR_CHANGE,
// that of binding. enchantments_that: how many of those that are for `slot` do.
bool enchantments_do(const ItemStack& stack, combat::Does which);
u32 enchantments_that(const ItemStack& stack, combat::Does which, u32 slot);
// Whether an enchantment of the stack does something where whoever wears it goes (LOCATION_CHANGED, TICK: gen_boots.py).
bool acts_where_it_goes(const ItemStack& stack);
// MOB_VISIBILITY, of a stack that lies in EquipmentSlot `slot`: over how much of its range something of this type sees who has it
// there, times what it does anyway - 1 where the stack says nothing of that, or where its EQUIPPABLE names another slot.
double seen_over(const ItemStack& stack, u32 slot, u32 by_type);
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
