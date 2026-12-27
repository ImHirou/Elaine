// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/enchantment_provider.hpp"

#include <algorithm>

#include "item/codec.hpp"
#include "item/components.hpp"
#include "proto/gen/current.hpp"
#include "server/blocks/enchanting.hpp"
#include "server/items/loot.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace server::packs {

namespace component = item::component;

void EnchantmentProvider::enchant(item::ItemStack& stack, const Draws& draws, float special) const {
    // EnchantmentHelper.getComponentType
    const u32 of = stack.item() == proto::gen::item::kEnchantedBook ? component::kStoredEnchantments : component::kEnchantments;
    if (stack.empty() || item::effective(stack, of).state != item::Patches::State::kSet) return;
    if (kind == kSingle) {
        const i32 most = static_cast<i32>(loot::enchantment_max_level(enchantment));
        const i32 level = std::min(std::max(number.sample(draws), 1), most);
        if (!draws.threw) loot::enchant_stack(stack, enchantment, level);
        return;
    }
    i32 cost;
    if (kind == kByCost)
        cost = number.sample(draws);
    else  // "Mth.randomBetweenInclusive(random, minCost, minCost + (int) (difficultyModifier * (float) maxCostSpan))"
        cost = draws.between(min_cost, min_cost + static_cast<i32>(special * static_cast<float>(span)));
    if (draws.threw) return;
    loot::Chosen chosen[loot::kMostChosen];
    const u32 n = loot::select_enchantments({draws.user, draws.next_int, draws.next_float}, stack.item(),
                                            enchanting::enchantable_value(stack), cost, enchantments.members, chosen);
    for (u32 k = 0; k < n; ++k) loot::enchant_stack(stack, chosen[k].enchantment, chosen[k].level);  // Mutable.upgrade
}

std::shared_ptr<const EnchantmentProviders> with_tags(std::shared_ptr<const EnchantmentProviders> of, const proto::Tags& tags,
                                                      Allowance* may) {
    std::shared_ptr<EnchantmentProviders> made;
    for (usize i = 0; i < of->all.size(); ++i) {
        if (!of->all[i]) continue;
        NamedSet now = of->all[i]->enchantments;
        if (!now.with(tags, may)) continue;
        if (!made) made = std::make_shared<EnchantmentProviders>(*of);
        auto its = std::make_shared<EnchantmentProvider>(*of->all[i]);
        its->enchantments = std::move(now);
        made->all[i] = std::move(its);
    }
    return made ? std::shared_ptr<const EnchantmentProviders>(std::move(made)) : of;
}

}  // namespace server::packs
