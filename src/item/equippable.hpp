// SPDX-License-Identifier: GPL-3.0-or-later
// EQUIPPABLE of a stack: where it is worn, by whom, and what putting it on and taking it off is like. The slot is asked most, and
// is the stack's own to say (ItemStack::equip_slot); the rest is here - of an item's own rows of two tables (tools/mcgen/gen.py,
// gen_combat.py), of a patch what stands in it. Each asks of a stack that has a slot.
#pragma once

#include <optional>

#include "base/types.hpp"
#include "item/patched.hpp"
#include "item/stack.hpp"

namespace item {

// Equippable.swappable: a right click puts it on. damageOnHurt: what hits its wearer wears it. dispensable: a dispenser puts it
// on.
bool swappable(const ItemStack& stack);
bool wears_when_hurt(const ItemStack& stack);
bool dispensable(const ItemStack& stack);
// ...equipOnInteract: a right click with it puts it on whom it is used on; canBeSheared: shears take it off a mob. (No, of a
// stack that is worn nowhere.)
bool put_on_others(const ItemStack& stack);
bool shorn_off(const ItemStack& stack);
// ...equipSound, shearingSound. (A patch's is good for as long as somebody has the stack.)
Sound equip_sound(const ItemStack& stack);
Sound shearing_sound(const ItemStack& stack);
// Equippable.canBeEquippedBy, of a stack whose patch sets the component: whether it is made for an entity of this type. Nothing:
// the patch says nothing of it, and the item's own is asked (pickup::fits, which knows both).
std::optional<bool> patched_wearer(const ItemStack& stack, u32 type);

}  // namespace item
