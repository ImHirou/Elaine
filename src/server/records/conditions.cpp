// SPDX-License-Identifier: GPL-3.0-or-later
// What a criterion asks of a stack, and of an inventory (server/records/conditions.hpp).
#include "server/records/conditions.hpp"

#include <cstring>
#include <vector>

#include "base/buf.hpp"
#include "base/log.hpp"
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "server/records/asks.hpp"

namespace server::criteria {

constinit const Rows kOwn = [] {
    Rows r;
    r.conds = table::kConds, r.refs = table::kRefs, r.sets = table::kSets, r.spans = table::kSpans, r.ranges = table::kRanges;
    r.names = table::kTables, r.terms = table::kTerms, r.criteria = table::kCriteria;
    r.trigger_first = table::kTriggerFirst, r.of_trigger = table::kOfTrigger;
    r.item_first = table::kItemFirst, r.of_item = table::kOfItem;
    r.biome_first = table::kBiomeFirst, r.of_biome = table::kOfBiome;
    r.of_recipe = table::kOfRecipe, r.entered = table::kEntered;
    return r;
}();
constinit thread_local const Rows* t_rows = &kOwn;

std::span<const u16> of_recipe(u32 recipe, std::string_view id) {
    const Rows& r = rows();
    if (LIKELY(r.of_recipe != nullptr)) {
        const bool has = recipe < std::size(table::kOfRecipe) && r.of_recipe[recipe] != table::kNone;
        return {r.of_recipe + (has ? recipe : 0), has ? 1u : 0u};
    }
    const auto at = std::lower_bound(r.recipes.begin(), r.recipes.end(), id);
    if (at == r.recipes.end() || *at != id) return {};
    const auto i = at - r.recipes.begin();
    return {r.of_named_recipe + r.recipe_first[i], r.of_named_recipe + r.recipe_first[i + 1]};
}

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

bool of_stack(u32 which, const item::ItemStack& stack, LootWork* work) {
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
                const Beside* const of_a_pack = rows().beside;
                const u32 type = of_a_pack ? of_a_pack->values[c.a].first : u32{table::kComponents[c.a].type};
                const std::span<const u8> want =
                    of_a_pack ? std::span<const u8>(of_a_pack->values[c.a].second) : exact_value(c.a);
                const item::Patches::Found has = item::effective(stack, type);
                return has.state == State::kSet && !want.empty() && has.value.size() == want.size() &&
                       std::memcmp(has.value.data(), want.data(), want.size()) == 0;
            }
            case cond::kBeside: return rows().beside->items[c.a].test(stack, work);
            default: return false;
        }
    });
}

bool of_inventory(u32 criterion, std::span<const item::ItemStack> all, LootWork* work) {
    for (const table::Term& t : terms_of(criterion)) {
        if (t.field == field::kItem || t.field == field::kPlayer) continue;
        const table::Cond& c = cond_at(t.cond);
        bool holds = false;
        if (t.field == field::kOccupied || t.field == field::kFull || t.field == field::kEmpty) {
            // "if (itemStack.isEmpty()) slotsEmpty++; else { slotsOccupied++; if (itemStack.getCount() >=
            // itemStack.getMaxStackSize()) slotsFull++; }"
            const auto stacks = std::count_if(all.begin(), all.end(), [&](const item::ItemStack& s) {
                return t.field == field::kFull ? !s.empty() && s.count() >= s.max_stack()
                                               : s.empty() == (t.field == field::kEmpty);
            });
            holds = within(c.a, static_cast<double>(stacks));
        } else if (t.field == field::kHeld) {
            // "predicates.removeIf(predicate -> predicate.test(itemStack))", slot by slot, until none is left: one stack may be
            // what two of them ask for. (Most ask for no more than an item, and most of the time it is not there.)
            holds = c.kind == cond::kItem ? std::any_of(all.begin(), all.end(),
                                                        [&](const item::ItemStack& s) { return in(c.a, s.item()) && !s.empty(); })
                                          : std::any_of(all.begin(), all.end(), [&](const item::ItemStack& s) {
                                                return !s.empty() && of_stack(t.cond, s, work);
                                            });
        }
        if (!holds) return false;
    }
    return true;
}

}  // namespace server::criteria
