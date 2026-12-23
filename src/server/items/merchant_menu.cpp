// SPDX-License-Identifier: GPL-3.0-or-later
// The screen of who sells (26.3): MerchantMenu, MerchantContainer and MerchantResultSlot - what two stacks buy of a merchant's
// offers, and what taking it takes of them. As the anvil's (server/blocks/anvil.cpp) it is a part of Menu: the two stacks and
// what they buy are the menu's own, the offers its merchant's (Containers::offers); what a trade does to the merchant is an
// Effect (kTraded, kTradeUpdated: server/mobs/merchants.cpp).
#include <algorithm>

#include "server/items/inventory.hpp"

namespace server {

// MerchantContainer.updateSellItem. The first stack that is there pays first; two that do not pay for anything the one way round
// are tried the other way.
void Menu::trade_changed(const Ctx& cx) {
    const ItemStack none;
    trade_active_ = -1;
    const bool first = !table_[0].empty();
    const ItemStack& a = first ? table_[0] : table_[1];
    const ItemStack& b = first ? table_[1] : none;
    if (a.empty()) {
        table_result_ = {};
        return;  // (and its merchant says nothing)
    }
    if (item::Offers* const offers = c_.offers; offers && !offers->empty()) {
        worked_ += offers->size() * kOfferAsked;
        const auto sold_out = [&](i32 i) { return (*offers)[static_cast<usize>(i)].out_of_stock(); };
        i32 offer = item::offer_for(*offers, a, b, trade_hint_);
        if (offer < 0 || sold_out(offer)) {
            trade_active_ = offer;
            offer = item::offer_for(*offers, b, a, trade_hint_);
        }
        if (offer >= 0 && !sold_out(offer)) {
            trade_active_ = offer;
            // "setItem(2, offer.assemble())": a copy - and of what a tag says is sold by more than a stack, a stack (limitSize).
            const ItemStack& sold = (*offers)[static_cast<usize>(offer)].result;
            table_result_ = sold.with_count(std::min(sold.count(), sold.max_stack()));
        } else {
            table_result_ = {};
        }
    }
    cx.fx.push_back(Effect::station(Effect::kTradeUpdated, table_result_.empty() ? 0 : 1));
}

// MerchantResultSlot.mayPickup: of the offer that is active, whichever way round the two lie.
bool Menu::trade_pays() const {
    if (!c_.offers || trade_active_ < 0 || static_cast<usize>(trade_active_) >= c_.offers->size()) return false;
    const item::Offer& offer = (*c_.offers)[static_cast<usize>(trade_active_)];
    return offer.satisfied_by(table_[0], table_[1]) || offer.satisfied_by(table_[1], table_[0]);
}

// MerchantResultSlot.onTake.
void Menu::trade_taken(const Ctx& cx, ItemStack* taken) {
    if (taken && !taken->empty() && cx.w) cx.w->crafted(cx.w->game, *taken);  // checkTakeAchievements: onCraftedBy
    if (!c_.offers || trade_active_ < 0 || static_cast<usize>(trade_active_) >= c_.offers->size()) return;
    const i32 active = trade_active_;
    item::Offer& offer = (*c_.offers)[static_cast<usize>(active)];
    if (!offer.take(table_[0], table_[1]) && !offer.take(table_[1], table_[0])) return;
    // AbstractVillager.notifyTrade: "offer.increaseUses()" at once - the result that is made next asks whether any are left -,
    // and the rest of it once the click is done.
    offer.uses = java_add(offer.uses, 1);
    cx.fx.push_back(Effect::station(Effect::kTraded, static_cast<u32>(std::min(active, 0xFFFF))));
    for (u32 k = 0; k < 2; ++k)
        if (table_[k].empty()) table_[k] = {};
    trade_changed(cx);  // "slots.setItem(0, buyA); slots.setItem(1, buyB)"
    // ("merchant.overrideXp(merchant.getVillagerXp() + offer.getXp())": AbstractVillager's does nothing. A client counts so.)
}

// MerchantMenu.moveFromInventoryToPaymentSlot: of the inventory's 36 in their order, whatever pays this cost, until the slot is
// full - and nothing that would not lie on what is there already.
void Menu::pay_from_inventory(i32 slot, const item::Cost& cost, const Ctx& cx) {
    for (i32 i = inventory_base(); i < slot_count(); ++i) {
        ItemStack& from = at(i);
        if (from.empty() || !cost.test(from)) continue;
        const ItemStack& there = table_[slot];
        if (!there.empty() && !same_item_same_components(from, there)) continue;
        const u32 most = from.max_stack(), had = there.count();
        const u32 moved = std::min(most - std::min(most, had), from.count());
        ItemStack paid = from.with_count(had + moved);
        from.shrink(moved);
        if (from.empty()) from = {};
        const bool full = paid.count() >= most;
        set(slot, std::move(paid), cx);
        if (full) return;
    }
}

// What it could take is of offers that are its merchant's no more (Game::drop_offers).
void Menu::forget_trade() {
    if (kind_ != Kind::kMerchant) return;
    trade_active_ = -1;
    table_result_ = {};
}

void Menu::select_trade(i32 selection, const Ctx& cx) {
    c_ = cx.c;
    if (kind_ != Kind::kMerchant) return;
    trade_hint_ = selection;
    trade_changed(cx);
    // ---- tryMoveItems
    if (!c_.offers || selection < 0 || static_cast<usize>(selection) >= c_.offers->size()) return;
    for (i32 k = 0; k < 2; ++k) {
        ItemStack old = table_[k];
        if (old.empty()) continue;
        if (!move_to(old, inventory_base(), slot_count(), true, cx)) return;
        if (old.empty()) old = {};
        set(k, std::move(old), cx);
    }
    if (!table_[0].empty() || !table_[1].empty()) return;
    const item::Offer& offer = (*c_.offers)[static_cast<usize>(selection)];
    pay_from_inventory(0, offer.a, cx);
    if (!offer.b.none()) pay_from_inventory(1, offer.b, cx);
}

}  // namespace server
