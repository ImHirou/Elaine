// SPDX-License-Identifier: GPL-3.0-or-later
// What a mob is made holding and wearing, as pure functions of the draws - for the game (server/mobs/equipment.cpp)
// and for the unit tests (tests/unit/loot_test.cpp).
//
// The rules are vanilla's, read from the 26.3 jar: Mob.populateDefaultEquipmentSlots, Mob.getEquipmentForSlot,
// EnchantmentsByCostWithDifficulty.enchant (VanillaEnchantmentProviders.MOB_SPAWN_EQUIPMENT, whose numbers are
// data: gen::loot::kMobSpawnEquipment), SpecialDates.isHalloween.
#pragma once

#include <ctime>
#include <string_view>

#include "base/types.hpp"
#include "item/stack.hpp"
#include "nbt/nbt.hpp"
#include "server/items/loot.hpp"

namespace server::equipment {

inline constexpr u32 kNoItem = ~0u;
// EquipmentSlot.getName, by ordinal: the keys of a tag's "equipment" and "drop_chances".
inline constexpr std::string_view kSlotNames[item::equip::kCount] = {"mainhand", "offhand", "feet", "legs",
                                                                     "chest",    "head",    "body", "saddle"};
inline constexpr u32 kTiers = 6;  // leather, copper, gold, chainmail, iron, diamond

// Mob.getEquipmentForSlot(slot, tier): the piece of armour of a tier for one of the four slots of a body
// (item::equip::kHead ... kFeet); kNoItem for any other slot or a tier past the sixth.
u32 armor_for(u32 slot, u32 tier);

// Mob.populateDefaultEquipmentSlots: "random.nextFloat() < 0.15f * difficulty.getSpecialMultiplier()", then a tier -
// "random.nextInt(3)", one more for each of three "random.nextFloat() < 0.1087f" - and the slots in
// EQUIPMENT_POPULATION_ORDER (head, chest, legs, feet): after the first, "random.nextFloat() < partialChance" (0.1 on
// hard, else 0.25) stops the rest; a slot that holds something keeps it. `worn`: a bit an EquipmentSlot ordinal that
// holds something. out[slot] for each of the four: the item it is to be given, or kNoItem.
void draw_armor(const loot::Draws& r, float special, bool hard, u32 worn, u32 out[item::equip::kCount]);

// EnchantmentsByCostWithDifficulty.enchant of MOB_SPAWN_EQUIPMENT: a cost of "Mth.randomBetweenInclusive(random,
// minCost, minCost + (int) (difficultyModifier * maxCostSpan))", then EnchantmentHelper.selectEnchantment out of its
// enchantments for an `item` whose ENCHANTABLE is worth `value` (0: none - nothing after the cost's draw). How many of
// `out`, the first chosen first.
u32 spawn_enchantments(const loot::Draws& r, u32 item, u32 value, float special, loot::Chosen* out);

// SpecialDates.isHalloween: "HALLOWEEN.equals(MonthDay.from(ZonedDateTime.now()))" - the 31st of October where the
// server is (the system's zone, as the JVM's default).
bool halloween(const std::tm& local);

// DropChances.CODEC, of a mob's tag: "drop_chances" read into `chances` (entity::Cold::drop_chance) - an unboundedMap of
// EquipmentSlot names to NON_NEGATIVE_FLOATs, of which an entry that does not read is passed over (TagValueInput.read:
// the partial result) and a slot it does not name is DEFAULT's; no compound, all DEFAULT's.
void read_drop_chances(nbt::Tag tag, float chances[item::equip::kCount]);
// ...and written: "drop_chances" with the slots that are not DEFAULT's (filterDefaultValues), none if all are.
bool default_drop_chances(const float chances[item::equip::kCount]);
void write_drop_chances(const float chances[item::equip::kCount], nbt::Writer& w);

}  // namespace server::equipment
