// SPDX-License-Identifier: GPL-3.0-or-later
// What a weapon that shoots holds, and what its enchantments make of a shot: the projectiles a crossbow is loaded with
// (CHARGED_PROJECTILES), what is nobody's to pick up again (INTANGIBLE_PROJECTILE), and the values of EnchantmentHelper
// that a bow, a crossbow and a trident ask for (tools/mcgen/gen_combat.py: ShotAdd, ChargeSounds, TridentSound). Pure: who
// shoots is the game's (server/items/ranged_weapons.cpp, server/entities/tridents.cpp).
#pragma once

#include <span>
#include <vector>

#include "base/types.hpp"
#include "item/combat.hpp"
#include "item/stack.hpp"

namespace item {

// ItemStack.has(DataComponents.INTANGIBLE_PROJECTILE), and .set(..., Unit.INSTANCE): it was shot for nothing, and only who has
// everything picks it up again (AbstractArrow.Pickup.CREATIVE_ONLY). with_intangible: no stack at all, of one that with this
// would be more than a stack may be here (kMaxPatchBytes): without it, it would be anybody's. without_intangible: .remove(...).
bool intangible(const ItemStack& stack);
ItemStack with_intangible(const ItemStack& stack);
ItemStack without_intangible(const ItemStack& stack);

// ItemStack.setDamageValue on a copy of it: as worn as `damage` says.
ItemStack with_damage(const ItemStack& stack, i32 damage);

// AbstractArrow.firedFromWeapon ("firedFromWeapon.copy()"): what each of the `arrows` of one shot keeps of its weapon. All of it;
// but every arrow's is a stack of its own - the weapon wears from one to the next -, and so of a weapon that is more than
// kFiredBytes once for each of them they keep what is ever asked of it again (EnchantmentHelper: what it does to whom they
// hit), its enchantments, and how worn it is. Nobody sees the difference but who reads an arrow's tag. A bow with a name, a
// lore and all its enchantments is a few hundred bytes.
inline constexpr u32 kFiredBytes = 4 * kHeavyPatchBytes;
ItemStack fired_from(const ItemStack& weapon, usize arrows);

// CrossbowItem.isCharged: "!stack.getOrDefault(CHARGED_PROJECTILES, ChargedProjectiles.EMPTY).isEmpty()"
bool charged(const ItemStack& crossbow);
// ChargedProjectiles.itemCopies: what it is loaded with, behind what `out` holds. (A template that says what no stack may be
// is none, and is left out: ItemStackTemplate.create.)
void charged_projectiles(const ItemStack& crossbow, std::vector<ItemStack>& out);
// ItemStack.set(CHARGED_PROJECTILES, ChargedProjectiles.ofNonEmpty(projectiles)): the first 1024 of them that are any. False,
// and `crossbow` is what it was: that would be more components than a stack may have here (kMaxPatchBytes, kMaxPatchDepth).
bool load(ItemStack& crossbow, std::span<const ItemStack> projectiles);
// ...and ChargedProjectiles.EMPTY: which is what every crossbow has by itself.
void unload(ItemStack& crossbow);

// EnchantmentHelper.processProjectileCount(weapon, count) - PROJECTILE_COUNT (multishot): how many are shot for one.
i32 projectile_count(const ItemStack& weapon, i32 count);
// EnchantmentHelper.processProjectileSpread(weapon, angle) - PROJECTILE_SPREAD: degrees from the middle to the outermost.
float projectile_spread(const ItemStack& weapon, float angle);
// EnchantmentHelper.getPiercingCount(weapon, ammo) - PROJECTILE_PIERCING: how many more an arrow hits behind the first.
i32 piercing_count(const ItemStack& weapon);
// FishingRodItem.use: what a hook that is cast with this rod knows of it - "(int)
// (EnchantmentHelper.getFishingTimeReduction(level, rod, player) * 20.0f)", FISHING_TIME_REDUCTION (lure): how many ticks sooner
// something comes; and getFishingLuckBonus, FISHING_LUCK_BONUS (luck of the sea).
i32 fishing_lure_ticks(const ItemStack& rod);
i32 fishing_luck(const ItemStack& rod);
// CrossbowItem.getChargeDuration - CROSSBOW_CHARGE_TIME (quick charge): the ticks a crossbow takes to load. May be none.
i32 crossbow_charge_ticks(const ItemStack& crossbow);
// CrossbowItem.getChargingSounds - CROSSBOW_CHARGING_SOUNDS: sound events, combat::kNoSound for none.
struct ChargingSounds {
    u32 start, mid, end;
};
ChargingSounds crossbow_charging_sounds(const ItemStack& crossbow);

// ThrownTrident.getLoyaltyFromItem - TRIDENT_RETURN_ACCELERATION (loyalty): how hard a trident that was thrown is drawn back to
// whoever threw it, 0 (it is not) to 127.
i32 trident_loyalty(const ItemStack& trident);
// EnchantmentHelper.getTridentSpinAttackStrength - TRIDENT_SPIN_ATTACK_STRENGTH (riptide): how hard it takes its holder along;
// nought, and it is one that is thrown.
float trident_spin_strength(const ItemStack& trident);
// EnchantmentHelper.pickHighestLevel(trident, TRIDENT_SOUND).orElse(SoundEvents.TRIDENT_THROW): what is heard of it as it is let
// go of.
u32 trident_sound(const ItemStack& trident);
// ItemStack.hasFoil: it shines - as its ENCHANTMENT_GLINT_OVERRIDE says, else where it is enchanted (Item.isFoil).
bool shines(const ItemStack& stack);

// Whether the crossbow is loaded with one of `item` (ChargedProjectiles.contains): how hard it shoots goes by a rocket in it.
bool charged_with(const ItemStack& crossbow, u32 item);

// DataComponents.FIREWORKS of a stack: for how long its rocket goes up (flightDuration), and how many stars are in it
// (explosions). Nought and none of a stack without the component.
struct Fireworks {
    i32 flight = 0;
    u32 stars = 0;
};
Fireworks fireworks_of(const ItemStack& stack);

}  // namespace item
