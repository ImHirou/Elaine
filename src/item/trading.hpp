// SPDX-License-Identifier: GPL-3.0-or-later
// What a merchant sells: ItemCost, MerchantOffer and MerchantOffers (net.minecraft.world.item.trading, 26.3) - what it
// asks for, what it gives, how often still, and how its price moves. Data and arithmetic, no game: who makes offers is
// server/items/trades.hpp, whose they are server/mobs/merchants.hpp.
//
// Every number of an offer may be any int, and its multiplier any float: a tag says them (`/summon villager ~ ~ ~
// {Offers:{Recipes:[...]}}`). What is added up here wraps as Java's does, and what comes out as a price lies between one and a
// stack.
//
// A thread with a patch store (item::ThreadPatches): stacks are its store's.
#pragma once

#include <vector>

#include "base/buf.hpp"
#include "item/stack.hpp"
#include "nbt/nbt.hpp"

namespace item {

// ItemCost: so many of an item with these components - exactly these values of these types, whatever else the stack has.
struct Cost {
    i32 count = 0;     // POSITIVE_INT of a tag: more than a stack holds is, of the second, a price nobody can pay (cost_a)
    ItemStack shown;   // ItemCost.itemStack: one of it. Empty: there is no such cost (Optional.empty)
    ItemStack wanted;  // one of the item with `components` as they were said: what of them the item has anyway is asked too

    Cost() = default;
    // Takes over the caller's reference to `components`.
    Cost(u32 item, i32 count, PatchId components = 0);
    bool none() const { return shown.empty(); }
    bool test(const ItemStack& s) const;  // ItemCost.test: of any count
    bool operator==(const Cost& o) const {
        return count == o.count && same_item_same_components(shown, o.shown) && same_item_same_components(wanted, o.wanted);
    }
};

struct Offer {
    Cost a, b;  // baseCostA, costB
    ItemStack result;
    i32 uses = 0, max_uses = 4;
    i32 special_price = 0;  // specialPriceDiff: what whoever trades now is let off, or has to pay more
    i32 demand = 0;
    i32 xp = 1;
    float price_multiplier = 0.0f;
    bool reward_exp = true;

    bool out_of_stock() const { return uses >= max_uses; }
    bool needs_restock() const { return uses > 0; }
    i32 cost_a() const;  // getModifiedCostCount(baseCostA): 1 .. a stack of it
    void update_demand() { demand = java_sub(java_add(demand, uses), java_sub(max_uses, uses)); }
    void add_special_price(i32 v) { special_price = java_add(special_price, v); }
    bool satisfied_by(const ItemStack& buy_a, const ItemStack& buy_b) const;
    bool take(ItemStack& buy_a, ItemStack& buy_b) const;  // false: they do not pay for it, and nothing was taken
    bool operator==(const Offer&) const;
};

using Offers = std::vector<Offer>;

// MerchantOffers.getRecipeFor: which of them these two pay for, -1 for none. `hint`: the one its client has picked - from the
// second on it is that one or none; of the first (0), and of a number that is none of theirs, the first that fits.
i32 offer_for(const Offers& offers, const ItemStack& buy_a, const ItemStack& buy_b, i32 hint);

// MerchantOffers.CODEC: {Recipes: [...]}. What is wrong with an offer is left out as TagValueInput.read leaves it out (an
// offer without a price or without what it gives, a second price that is none, a number that is none), and the rest is read.
Offers offers_from_nbt(nbt::Tag tag);
void offers_to_nbt(const Offers& offers, nbt::Writer& w, std::string_view name);  // ...as the entry `name`

// MerchantOffers.STREAM_CODEC, appended: what merchant_offers carries behind its container id.
void offers_to_wire(const Offers& offers, base::ByteBuf& out);

}  // namespace item
