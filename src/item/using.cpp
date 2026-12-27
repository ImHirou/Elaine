// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/using.hpp"

#include "item/combat.hpp"
#include "item/food.hpp"

#include PROTO_GEN_GAME_EVENTS_HPP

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

UseEffects use_effects_of(const ItemStack& stack) {
    if (stack.empty()) return {};
    if (UNLIKELY(stack.has_patch())) {
        const Patches::Found f = patches().find(stack.patch(), proto::gen::component::kUseEffects);
        if (f.state == Patches::State::kRemoved) return {};
        if (f.state == Patches::State::kSet) {
            proto::Reader in(f.value);
            in.u8v();  // canSprint
            return {true, in.u8v() != 0};
        }
    }
    return {true, !proto::gen::game_event::in(proto::gen::game_event::kUsedUnheard,
                                              stack.item())};  // (every item has them: gen_events.py)
}

}  // namespace item
