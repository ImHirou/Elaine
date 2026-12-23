// SPDX-License-Identifier: GPL-3.0-or-later
// What a criterion asks of a stack, and of an inventory (server/records/conditions.hpp).
#include "server/records/conditions.hpp"

#include <cstring>
#include <vector>

#include "base/buf.hpp"
#include "base/log.hpp"
#include "item/codec.hpp"
#include "nbt/nbt.hpp"

namespace server::criteria {

// Read when the first of them is asked for, by whichever thread that is, and never written to again.
std::span<const u8> exact_value(u32 component) {
    static const std::vector<std::vector<u8>> values = [] {
        std::vector<std::vector<u8>> read;
        for (const table::Component& c : table::kComponents) {
            nbt::Doc doc;
            base::ByteBuf value;
            const bool good =
                doc.parse({table::kTagBytes + c.at, c.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
                item::value_from_nbt(c.type, doc.root(), value) == item::Verdict::kOk;
            if (!good) LOG_ERROR("a criterion asks for a component that cannot be read (type %u)", c.type);
            read.emplace_back(value.data, value.data + (good ? value.len : 0));
        }
        return read;
    }();
    return values[component];
}

bool of_stack(u32 which, const item::ItemStack& stack) {
    using State = item::Patches::State;
    return asked(which, [&](const table::Cond& c) {
        switch (c.kind) {
            case cond::kItem: return in(c.a, stack.item());
            case cond::kEnchanted: {  // EnchantmentPredicate.matchesEnchantment: "if (level == 0) return false"
                const u32 level = stack.enchantment_level(c.a);
                return level != 0 && within(c.b, static_cast<double>(level));
            }
            // SingleComponentItemPredicate: "value != null && matches(value)"
            case cond::kHas: return item::effective(stack, c.a).state == State::kSet;
            case cond::kIs: {
                const item::Patches::Found has = item::effective(stack, table::kComponents[c.a].type);
                const std::span<const u8> want = exact_value(c.a);
                return has.state == State::kSet && !want.empty() && has.value.size() == want.size() &&
                       std::memcmp(has.value.data(), want.data(), want.size()) == 0;
            }
            default: return false;
        }
    });
}

bool of_inventory(u32 criterion, std::span<const item::ItemStack> all) {
    for (const table::Term& t : terms_of(criterion)) {
        const table::Cond& c = table::kConds[t.cond];
        bool holds = false;
        if (t.field == field::kOccupied) {
            const auto stacks = std::count_if(all.begin(), all.end(), [](const item::ItemStack& s) { return !s.empty(); });
            holds = within(c.a, static_cast<double>(stacks));
        } else if (t.field == field::kHeld) {
            // "predicates.removeIf(predicate -> predicate.test(itemStack))", slot by slot, until none is left: one stack may be
            // what two of them ask for. (Most ask for no more than an item, and most of the time it is not there.)
            holds = c.kind == cond::kItem
                        ? std::any_of(all.begin(), all.end(), [&](const item::ItemStack& s) { return in(c.a, s.item()); })
                        : std::any_of(all.begin(), all.end(),
                                      [&](const item::ItemStack& s) { return !s.empty() && of_stack(t.cond, s); });
        }
        if (!holds) return false;
    }
    return true;
}

}  // namespace server::criteria
