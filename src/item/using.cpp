// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/using.hpp"

#include "item/combat.hpp"
#include "item/food.hpp"
#include "nbt/nbt.hpp"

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
            Instrument played;
            return instrument_of(stack, played) ? static_cast<i32>(played.ticks) : 0;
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

bool BlockPredicates::next(One& out) {
    if (left_ == 0 || !in_.ok) return false;
    --left_;
    out = {};
    bool named;
    out.blocks = read_optional_holders(in_, "minecraft:block", named);
    out.any_block = !named;
    if (in_.u8v()) {
        out.properties = in_.varint();
        const u8* const first = in_.p;
        for (u32 i = 0; i < out.properties && in_.ok; ++i) {
            in_.str(~0u);
            const bool exact = in_.u8v() != 0;
            for (u32 end = 0; end < (exact ? 1u : 2u); ++end)
                if (exact || in_.u8v()) in_.str(~0u);
        }
        out.state = {first, in_.p};
    }
    if (in_.u8v()) {
        nbt::Doc doc;
        if (doc.parse({in_.p, in_.remaining()}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return false;
        out.nbt = in_.bytes(doc.size());
    }
    for (u32 n = in_.varint(); n > 0 && in_.ok; --n)
        if (const u32 type = in_.varint(); skip_value(type, in_) != Verdict::kOk) return false;
    in_.varint();  // (no tests: components.cpp, t_block_predicates)
    return in_.ok;
}

}  // namespace item
