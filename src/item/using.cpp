// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/using.hpp"

#include "item/combat.hpp"
#include "item/food.hpp"

namespace item {

namespace kind = proto::gen::item_kind;

bool uses_itself(const ItemStack& stack) { return kind::kUseTheirOwn >> stack.info().kind & 1; }

i32 use_duration(const ItemStack& stack) {
    if (stack.empty()) return 0;
    switch (stack.info().kind) {
        case kind::kBow:
        case kind::kCrossbow:
        case kind::kTrident: return kHeldUp;
        case kind::kBrush:
        case kind::kBundle: return 200;
        case kind::kSpyglass: return 1200;
        case kind::kEnderEye: return 0;
        case kind::kInstrument: {
            const Instrument* const played = instrument_of(stack);
            return played ? static_cast<i32>(played->ticks) : 0;
        }
        default: break;
    }
    if (const Edible e = edible_of(stack); e.consumed()) return e.ticks;
    return blocks_attacks(stack) || is_kinetic(stack) ? kHeldUp : 0;
}

}  // namespace item
