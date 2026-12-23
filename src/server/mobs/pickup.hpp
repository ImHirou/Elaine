// SPDX-License-Identifier: GPL-3.0-or-later
// What a mob makes of an item it finds, as pure functions of the stacks and of its class - for the game
// (server/mobs/pickup.cpp) and for the unit tests (tests/unit/pickup_test.cpp).
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows.
#pragma once

#include <cmath>
#include <span>

#include "base/types.hpp"
#include "item/stack.hpp"
#include "nbt/nbt.hpp"

#include PROTO_GEN_MOBS_HPP

namespace server::pickup {

// Equippable.canBeEquippedBy: whether what a stack with an equip slot is fits an entity of this type - its
// allowed_entities where it names any (gen::mobs::kWearers), everybody where it does not.
bool fits(const item::ItemStack& stack, u32 type);

// Mob.wantsToPickUp of a type of these classes ("return canHoldItem(itemStack)", and what its classes say instead):
// asked before anything else of a stack that lies by it. `young_rider`: isBaby() && isPassenger().
bool wants(proto::gen::mobs::ClassMask classes, const item::ItemStack& stack, bool young_rider = false);
// Mob.canHoldItem ("return true", and what its classes say): asked again of what it would take.
bool can_hold(proto::gen::mobs::ClassMask classes, const item::ItemStack& stack, bool young_rider = false);
// Mob.getPreferredWeaponType: the items of the tag, by id; none where it is null.
std::span<const unsigned short> preferred_weapons(proto::gen::mobs::ClassMask classes);

// What a stack is weighed over: LivingEntity.getAttributeBaseValue of the three attributes a mob compares by, 0 of
// one it has not ("getAttributes().hasAttribute(attribute) ? getAttributeBaseValue(attribute) : 0.0").
struct Bases {
    double armor = 0.0, toughness = 0.0, attack = 0.0;
};
// Mob.canReplaceCurrentItem(found, current, slot): whether it would rather have what it found there than what is.
bool can_replace(const item::ItemStack& found, const item::ItemStack& current, u32 slot, const Bases& bases,
                 std::span<const unsigned short> preferred);

// DropChances.PRESERVE_ITEM_DROP_CHANCE: what a slot's becomes with Mob.setGuaranteedDrop - it falls, and as whole as it is.
inline constexpr float kGuaranteedDrop = 2.0f;

// EquipmentSlot.isArmor: "type == Type.HUMANOID_ARMOR || type == Type.ANIMAL_ARMOR" - not a saddle's.
inline bool armor_slot(u32 slot) { return slot >= item::equip::kFeet && slot <= item::equip::kBody; }
// EquipmentSlot.limit: "countLimit > 0 ? stack.split(countLimit) : stack" - a hand holds the whole stack, what is worn is one.
inline u32 taken_of(u32 slot, u32 count) { return slot <= item::equip::kOffhand || count == 0 ? count : 1; }

// InventoryCarrier.readInventoryFromTag: "input.list("Inventory", ItemStack.CODEC).ifPresent(list -> getInventory().fromItemList(
// list))" - of a tag with no such list nothing changes; the stacks of one go in as SimpleContainer.addItem puts them, and what
// there is no room for is gone. writeInventoryToTag: those that are there, in their order; `all`: the list where it is empty too.
void read_inventory(const nbt::Tag& tag, std::span<item::ItemStack> carried);
void write_inventory(std::span<const item::ItemStack> carried, nbt::Writer& w, bool all);

// BehaviorUtils.throwItem: "targetPos.subtract(thrower.position()).normalize().multiply(throwVelocity)" - how fast what somebody
// at `from` throws at `to` flies.
inline void throw_velocity(const double (&from)[3], const double (&to)[3], const double (&speed)[3], double (&out)[3]) {
    const double x = to[0] - from[0], y = to[1] - from[1], z = to[2] - from[2];
    const double length = std::sqrt(x * x + y * y + z * z);
    const bool none = length < 9.999999747378752E-6;  // Vec3.normalize: "dist < 1.0E-5F ? Vec3.ZERO"
    out[0] = (none ? 0.0 : x / length) * speed[0];
    out[1] = (none ? 0.0 : y / length) * speed[1];
    out[2] = (none ? 0.0 : z / length) * speed[2];
}

}  // namespace server::pickup
