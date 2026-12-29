// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/items/trades.hpp"

#include <algorithm>
#include <iterator>

#include "item/codec.hpp"
#include "proto/wire.hpp"

#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_TRADES_HPP

namespace server::trades {

namespace rows = proto::gen::trades;
namespace lr = proto::gen::loot;
using item::Cost;
using item::Offer;

static_assert(std::size(rows::kWanderingTrader) == kWanderingSets);

u32 set_of(u32 profession, i32 level) {
    if (profession >= std::size(rows::kOfProfession) || level < 1 || level > static_cast<i32>(rows::kLevels)) return kNoSet;
    const u8 set = rows::kOfProfession[profession][level - 1];
    return set ? set - 1u : kNoSet;
}
u32 wandering_set(u32 i) { return rows::kWanderingTrader[i]; }
u32 set_count() { return static_cast<u32>(std::size(rows::kSets)); }
std::string_view set_name(u32 set) { return rows::kSets[set].sequence; }
u32 find_set(std::string_view sequence) {
    for (u32 i = 0; i < set_count(); ++i)
        if (rows::kSets[i].sequence == sequence) return i;
    return kNoSet;
}

namespace {

// PotionContents of a potion alone: the potion, no colour, no effects, no name.
item::PatchId potion_contents(u32 potion) {
    u8 value[16];  // (put_varint stores eight bytes, whatever the number's length)
    u8* p = value;
    *p++ = 1;
    p = proto::put_varint(p, potion);
    *p++ = 0, *p++ = 0, *p++ = 0;
    item::PatchBuilder patch;
    patch.set(item::component::kPotionContents, {value, static_cast<usize>(p - value)});
    item::PatchId id = 0;
    patch.build(id);
    return id;
}

// "itemEnchantments.keySet().stream().anyMatch(enchantments::contains)", of its STORED_ENCHANTMENTS.
bool doubles(const item::ItemStack& s) {
    const item::Patches::Found stored = item::effective(s, item::component::kStoredEnchantments);
    if (stored.state != item::Patches::State::kSet) return false;
    const lr::List& of = lr::kLists[rows::kDoubled];
    const u16* const first = lr::kRefs + of.first;
    proto::Reader r(stored.value);  // ItemEnchantments: count, then (enchantment, level)
    for (u32 n = r.varint(); n > 0 && r.ok; --n) {
        if (std::find(first, first + of.n, static_cast<u16>(r.varint())) != first + of.n) return true;
        r.varint();
    }
    return false;
}

// VillagerTrade.getOffer. False: null - it is not sold here, or nothing came of it.
bool offer_of(const loot::Context& ctx, const rows::Trade& t, u8 kind, Offer& out) {
    if (t.kinds != 0 && (kind >= 8 || !(t.kinds >> kind & 1))) return false;
    loot::Drop d{t.gives, t.gives_count, false};
    if (t.nfuncs != 0 && !loot::shape(ctx, t.funcs, t.nfuncs, d)) return false;
    out.result = loot::stack_of(d).with_count(static_cast<u32>(std::min(d.count, static_cast<i32>(item::kMaxCount))));
    i32 more = d.extra_cost;
    if (t.doubles && doubles(out.result)) more *= 2;
    // TradeCost.toItemCost: "Math.clamp(count + additionalCost, 0, item.getDefaultMaxStackSize())" - and a price of nothing is
    // none
    const auto priced = [](u32 item, i32 n) { return std::clamp(n, 0, static_cast<i32>(world::item_info(item).max_stack)); };
    const i32 a = priced(t.a, t.a_count + more);
    if (a < 1) return false;
    out.a = Cost(t.a, a, t.a_potion == lr::kNone ? 0 : potion_contents(t.a_potion));
    if (t.b != 0) {
        const i32 b = priced(t.b, t.b_count);
        if (b < 1) return false;
        out.b = Cost(t.b, b);
    }
    out.max_uses = std::max<i32>(t.max_uses, 1);
    out.xp = t.xp;
    out.price_multiplier = t.discount;
    return true;
}

}  // namespace

// AbstractVillager.addOffersFromItemListingsWithoutDuplicates: a trade is drawn and is out of the draw, whatever comes of it, for
// as long as there are too few and any left. (How many a set has is a number in every set of the jar: no draw. None allows
// duplicates: gen_trades.py.)
void add_offers(const loot::Context& ctx, u32 set, u8 kind, item::Offers& out) {
    const rows::Set& s = rows::kSets[set];
    loot::Context priced = ctx;
    priced.priced = true;
    u16 left[255];
    std::copy_n(rows::kRefs + s.first, s.n, left);
    u32 n = s.n;
    for (u32 found = 0; found < s.amount && n != 0;) {
        const u32 roll = ctx.next_int(ctx.user, n);
        const u16 trade = left[roll];
        std::copy(left + roll + 1, left + n, left + roll);  // List.remove(roll): the others keep their order
        --n;
        Offer offer;
        if (!offer_of(priced, rows::kTrades[trade], kind, offer)) continue;
        out.push_back(std::move(offer));
        ++found;
    }
}

}  // namespace server::trades
