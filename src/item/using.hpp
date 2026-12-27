// SPDX-License-Identifier: GPL-3.0-or-later
// What a right click asks of a stack before it asks anything else: is its use its class's own, or that of Item, which goes by
// the stack's components - and for how long it is used.
#pragma once

#include "base/types.hpp"
#include "item/stack.hpp"

namespace item {

inline constexpr i32 kHeldUp = 72000;  // an hour of ticks: whatever is held up for as long as the button is down

// Whether the item's class has a `use` of its own, which none of them hands on to Item's: a snowball is thrown and a bow drawn,
// whatever components the stack has. Everything else is used by Item.use: what is consumed, then what is worn, then what
// blocks, then what is held out.
bool uses_itself(const ItemStack& stack);
// ItemStack.getUseDuration: the class's own of those that have one, else what its components say (Item.getUseDuration): as long
// as it takes to consume it, an hour of what blocks and what is held out, and nought of anything else - whose use is over as it
// is done (ItemStack.use: "isInstantlyUsed").
i32 use_duration(const ItemStack& stack);
// USE_EFFECTS, of what the server asks: whether there is one, and whether a use is heard by what listens (interactVibrations).
// (Who sprints while he uses something, and how fast he goes, is his client's.)
struct UseEffects {
    bool is = false, vibrates = false;
};
UseEffects use_effects_of(const ItemStack& stack);

}  // namespace item
