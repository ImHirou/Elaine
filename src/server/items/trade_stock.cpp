// SPDX-License-Identifier: GPL-3.0-or-later
// VillagerTrade, TradeCost, TradeSet (net.minecraft.world.item.trading) and AbstractVillager.addOffersFromTradeSet, 26.3, as they
// are written (server/items/trade_stock.hpp). The same of the jar's own rows is server/items/trades.cpp: what one does the other
// does, draw for draw (tests/unit/packs/trades_test.cpp).
#include "server/items/trade_stock.hpp"

#include <algorithm>

#include "item/codec.hpp"
#include "item/components.hpp"
#include "proto/wire.hpp"
#include "server/packs/allowance.hpp"
#include "world/block.hpp"

namespace server::trades {

namespace component = item::component;
using item::Cost;
using item::ItemStack;
using item::Offer;

// ---------------------------------------------------------------------------- read

namespace {

LootNumber exactly(i32 n) {  // ContextIntProviders.exactly
    LootNumber out;
    out.value = n, out.least = out.most = n;
    return out;
}

// ContextIntProviders.CODEC.optionalFieldOf(key, exactly(or_else)), and the same of a float.
bool number_or(LootReading& r, nbt::Tag in, std::string_view key, i32 or_else, LootNumber& out) {
    out = exactly(or_else);
    return !in.get(key) || (out = {}, read_number(r, in, key, true, out));
}
bool part_or_none(LootReading& r, nbt::Tag in, std::string_view key, LootNumber& out) {
    out.whole = false;
    return !in.get(key) || read_number(r, in, key, false, out);
}

// TradeCost.CODEC
bool read_price(LootReading& r, nbt::Tag in, std::string_view key, StockedTrade::Price& out) {
    const nbt::Tag tag = in.get(key);
    if (!tag) return r.missing(key);
    if (tag.type != nbt::kCompound) return r.no("Not a price: " + std::string(key));
    u32 item;
    if (!read_entry(r, tag, "id", "minecraft:item", item)) return false;
    if (item == 0) return r.no("Item must not be minecraft:air");
    out.item = static_cast<u16>(item);
    ComponentsFilter exact;
    const nbt::Tag components = tag.get("components");
    if (!number_or(r, tag, "count", 1, out.count) || (components && !read_exact_components(r, components, exact))) return false;
    out.values = std::move(exact.exact);
    return true;
}

// ItemStackTemplate.CODEC
bool read_gives(LootReading& r, nbt::Tag tag, StockedTrade& out) {
    if (!tag) return r.missing("gives");
    base::ByteBuf bytes;
    switch (item::template_from_nbt(tag, bytes)) {
        case item::Verdict::kOk: break;
        case item::Verdict::kUnsupported: return r.no("What it gives has a component that is not read by this server yet");
        default: return r.no("What it gives is no item stack");
    }
    proto::Reader in(std::span<const u8>(bytes.data, bytes.len));
    out.gives = static_cast<u16>(in.varint()), out.gives_count = static_cast<u8>(in.varint());
    const std::span<const u8> patch = in.bytes(in.remaining());
    out.gives_patch.assign(patch.begin(), patch.end());
    return true;
}

}  // namespace

bool read_trade(nbt::Tag tag, StockedTrade& out, std::string& why, const std::vector<TagRead>* was) {
    LootReading r{nullptr, why};
    r.tags = &out.tags, r.was = was;
    if (tag.type != nbt::kCompound) return r.no("Not a trade");
    const nbt::Tag merchant = tag.get("merchant_predicate"), modifier = tag.get("given_item_modifier"),
                   doubles = tag.get("double_trade_price_enchantments");
    if (!read_price(r, tag, "wants", out.wants) ||
        (tag.get("additional_wants") && !read_price(r, tag, "additional_wants", out.more.emplace_back())) ||
        !read_gives(r, tag.get("gives"), out) || !number_or(r, tag, "max_uses", 4, out.max_uses) ||
        !number_or(r, tag, "xp", 1, out.xp) || !part_or_none(r, tag, "reputation_discount", out.discount) ||
        (merchant && !read_condition(r, merchant, out.merchant.emplace_back())) ||
        (modifier && !read_item_modifier(r, modifier, out.modifier.emplace_back())) ||
        (doubles && !read_entries(r, doubles, "minecraft:enchantment", out.doubles)))
        return false;
    if (!out.tags.empty()) {  // (read again where one of them is another)
        const std::span<const u8> payload = tag.bytes();
        out.said.assign(1, nbt::kCompound);
        out.said.insert(out.said.end(), payload.begin(), payload.end());
    }
    return true;
}

// ---------------------------------------------------------------------------- tags

std::shared_ptr<const Stock> with_tags(std::shared_ptr<const Stock> stock, const proto::Tags& tags, packs::Allowance* may) {
    std::shared_ptr<Stock> made;  // (as soon as anything is another)
    const auto changed = [&]() -> Stock& {
        if (!made) made = std::make_shared<Stock>(*stock);
        return *made;
    };
    const proto::ThreadTags of_these(&tags);
    for (usize i = 0; i < stock->trades.size(); ++i) {
        const StockedTrade* const t = stock->trades[i].get();
        if (!t || std::ranges::none_of(t->tags, [&](const TagRead& was) {
                const proto::Tags::Tag* const now = tags.find(was.registry, was.name);
                return now && now->members != was.members;
            }))
            continue;
        nbt::Doc doc;
        std::string why;
        auto again = std::make_shared<StockedTrade>();
        if (doc.parse(t->said, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
            !read_trade(doc.root(), *again, why, &t->tags))
            continue;
        usize kept = sizeof *again + again->said.size() + again->gives_patch.size();
        for (const TagRead& read : again->tags) kept += sizeof read + read.members.size() * kOfAMember;
        if (may && !may->keep(kept)) return stock;
        changed().trades[i] = std::move(again);
    }
    for (usize i = 0; i < stock->sets.size(); ++i) {
        const Stock::Set& s = stock->sets[i];
        const proto::Tags::Tag* const now = s.tag.empty() ? nullptr : tags.find("minecraft:villager_trade", s.tag);
        if (!now || std::ranges::equal(now->members, s.trades)) continue;
        if (may && !may->keep(now->members.size() * sizeof(u16))) return stock;
        changed().sets[i].trades.assign(now->members.begin(), now->members.end());
    }
    return made ? std::shared_ptr<const Stock>(std::move(made)) : stock;
}

// ---------------------------------------------------------------------------- drawn

namespace {

// What it costs beside what the evaluator is paid (LootWork): an offer that is made and kept, and told again to whoever looks.
constexpr i64 kOffer = 16;

// "result.remove(DataComponents.ADDITIONAL_TRADE_COST)": nought, where it has none.
i32 without_its_cost(ItemStack& s) {
    const item::Patches::Found said = item::effective(s, component::kAdditionalTradeCost);
    if (said.state != item::Patches::State::kSet) return 0;
    proto::Reader in(said.value);
    const i32 cost = static_cast<i32>(in.varint());
    item::PatchBuilder patch(s.patch());
    patch.erase(component::kAdditionalTradeCost);
    item::PatchId id = 0;
    if (patch.build(id) == item::Verdict::kOk) s = ItemStack(s.item(), s.count(), id);
    return cost;
}

// "itemEnchantments.keySet().stream().anyMatch(enchantments::contains)", of its STORED_ENCHANTMENTS.
bool stores_one_of(const ItemStack& s, const std::vector<u16>& enchantments) {
    const item::Patches::Found stored = item::effective(s, component::kStoredEnchantments);
    if (stored.state != item::Patches::State::kSet) return false;
    proto::Reader in(stored.value);  // ItemEnchantments: count, then (enchantment, level)
    for (u32 n = in.varint(); n > 0 && in.ok; --n) {
        if (std::ranges::find(enchantments, in.varint()) != enchantments.end()) return true;
        in.varint();
    }
    return false;
}

// TradeCost.toItemCost: "Mth.clamp(count.getInt(lootContext) + additionalCost, 0, item.getDefaultMaxStackSize())". False:
// "count() < 1", and there is no offer.
bool price_of(const StockedTrade::Price& p, i32 more, LootContext& ctx, Cost& out) {
    const i32 count = std::clamp(java_add(int_of(p.count, ctx), more), 0, static_cast<i32>(world::item_info(p.item).max_stack));
    if (count < 1) return false;
    item::PatchId id = 0;
    if (!p.values.empty()) {
        item::PatchBuilder patch;
        usize bytes = 0;
        for (const auto& [type, value] : p.values) patch.set(type, value), bytes += value.size();
        // (More than any patch holds: no stack has all that, so nobody could pay.)
        if (!ctx.pay(cost::kDress + cost::of_bytes(bytes)) || patch.build(id) != item::Verdict::kOk) return false;
    }
    out = Cost(p.item, count, id);
    return true;
}

// VillagerTrade.getOffer. False: null.
bool offer_of(const StockedTrade& t, LootContext& ctx, Offer& out) {
    if (!t.merchant.empty() && !holds(t.merchant.front(), ctx)) return false;
    if (!ctx.pay(kOffer + cost::of_bytes(t.gives_patch.size()))) return false;
    LootStack made(item::stack_of({0, t.gives, t.gives_count, t.gives_patch}));
    if (!t.modifier.empty()) apply_modifier(t.modifier.front(), made, ctx);
    // "if (result.isEmpty()) return null" - which vanilla asks of what a modifier has made alone. What a template cannot make is
    // nothing too, and vanilla offers that: a client that is told of it is thrown out ("Empty ItemStack not allowed").
    if (made.empty()) return false;
    out.result = made.one.with_count(static_cast<u32>(std::min(made.count, static_cast<i32>(item::kMaxCount))));
    i32 more = without_its_cost(out.result);
    if (!t.doubles.empty() && stores_one_of(out.result, t.doubles)) more = java_mul(more, 2);
    if (!price_of(t.wants, more, ctx, out.a)) return false;
    if (!t.more.empty() && !price_of(t.more.front(), 0, ctx, out.b)) return false;
    out.max_uses = std::max(int_of(t.max_uses, ctx), 1);
    out.xp = std::max(int_of(t.xp, ctx), 0);
    const float discount = float_of(t.discount, ctx);
    out.price_multiplier = discount <= 0.0f ? 0.0f : discount;  // (Math.max: a NaN stays one)
    return true;
}

}  // namespace

// addOffersFromItemListings and addOffersFromItemListingsWithoutDuplicates: they differ in when a trade is out of the draw - with
// nothing come of it, or whatever comes of it. ("for as long as there are too few and any left": of a set that allows
// duplicates that is as often as `amount` says, and here for as long as there is something left to pay with.)
void add_offers(const Stock& stock, u32 set, LootContext& ctx, item::Offers& out) {
    const Stock::Set* const s = stock.set(set);
    if (!s) return;  // "Missing expected trade set {}"
    const i32 amount = int_of(s->amount, ctx);
    constexpr usize kMovedForOne = 256;  // of the numbers below, some half a kilobyte
    if (!ctx.pay(static_cast<i64>(s->trades.size() / kMovedForOne))) return;
    std::vector<u16> left = s->trades;
    for (i32 found = 0; found < amount && !left.empty();) {
        if (!ctx.pay(1 + static_cast<i64>(left.size() / kMovedForOne))) return;
        const usize roll = static_cast<usize>(ctx.next_int(static_cast<i32>(left.size())));
        const StockedTrade* const trade = stock.trades[left[roll]].get();
        const auto gone = [&] { left.erase(left.begin() + static_cast<std::ptrdiff_t>(roll)); };
        if (!s->twice) gone();
        Offer offer;
        const bool made = trade && offer_of(*trade, ctx, offer);
        if (ctx.spent()) return;  // (what it is was not asked to its end)
        if (made) {
            out.push_back(std::move(offer));
            ++found;
        } else if (s->twice) {
            gone();
        }
    }
}

}  // namespace server::trades
