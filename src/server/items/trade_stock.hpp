// SPDX-License-Identifier: GPL-3.0-or-later
// What merchants sell where data packs have a say in it (docs/conventions/trading.md, "Trades of packs"): the registries
// villager_trade and trade_set (VillagerTrade, TradeSet, 26.3) as they are written, and what is drawn from them - by the
// evaluator of what is written (server/items/loot_context.hpp), for a trade of a pack may ask and do whatever a loot table may.
//
// While no pack says anything of trades there is none of this, and what is sold are rows (server/items/trades.hpp). Where one
// does, all of them are here, the jar's too. What they are is read once, as the server starts; what a tag they name holds is as
// of the last `/reload`: a Stock is a part of the packs::Library, made anew where such a tag is another.
#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/types.hpp"
#include "item/trading.hpp"
#include "nbt/nbt.hpp"
#include "proto/tags.hpp"
#include "server/items/item_modifier.hpp"
#include "server/items/loot_context.hpp"

namespace server::packs {
class Allowance;  // server/packs/allowance.hpp
}
namespace server::trades {

// VillagerTrade
struct StockedTrade {
    struct Price {  // TradeCost
        u16 item = 0;
        LootNumber count;                                     // 1, where it is not said
        std::vector<std::pair<u16, std::vector<u8>>> values;  // DataComponentExactPredicate: components, in the wire form
    };
    Price wants;
    std::vector<Price> more;  // additional_wants: the one, or none
    // ItemStackTemplate: its patch as DataComponentPatch.STREAM_CODEC has it.
    u16 gives = 0;
    u8 gives_count = 1;
    std::vector<u8> gives_patch;
    std::vector<LootCondition> merchant;  // merchant_predicate: one, or none
    std::vector<ItemModifier> modifier;   // given_item_modifier
    LootNumber max_uses, xp;              // 4, and 1
    LootNumber discount;                  // reputation_discount, of a float: 0
    std::vector<u16> doubles;             // double_trade_price_enchantments

    // Where it names tags: which, and what they held when it was read - and what it was read from.
    std::vector<TagRead> tags;
    std::vector<u8> said;
};

struct Stock {
    struct Set {             // TradeSet
        bool there = false;  // (else a filter has taken it, or its file is wrong: it sells nothing)
        bool twice = false;  // allow_duplicates
        LootNumber amount;
        std::string tag;          // `trades`, where that is one ("minecraft:farmer/level_1") - else ""
        std::vector<u16> trades;  // ...what is in it, by the numbers of the registry
        std::string sequence;     // random_sequence; "": the level's own source
    };
    std::vector<std::shared_ptr<const StockedTrade>> trades;  // by their numbers; null: there is none to be had
    std::vector<Set> sets;                                    // ...

    const Set* set(u32 n) const { return n < sets.size() && sets[n].there ? &sets[n] : nullptr; }
};

// VillagerTrade.CODEC, but for its `validate`, which is the packs' reader's to ask (server/packs/read/trades.cpp). By the tags of
// this thread - or, of a tag that is there no more, by what `was` says that it held. False, with `why`.
bool read_trade(nbt::Tag tag, StockedTrade& out, std::string& why, const std::vector<TagRead>* was = nullptr);

// What a member of a tag takes that a trade names: here (TagRead), and among what it draws from.
inline constexpr usize kOfAMember = sizeof(u32) * 2;

// The same with these tags: itself, where none that it names holds anything else. A tag that is there no more is as it was
// (MappedRegistry.prepareTagReload binds those there are, and a HolderSet.Named keeps what it had). `may`: what is kept of them
// is counted there; it says so if that is too much, and then this is none to be used.
std::shared_ptr<const Stock> with_tags(std::shared_ptr<const Stock> stock, const proto::Tags& tags, packs::Allowance* may);

// AbstractVillager.addOffersFromTradeSet, of the set of that number: onto the end of `out`. `ctx` has its source, an ORIGIN and
// THIS_ENTITY, and says that it is `priced`. What is behind the end of its LootWork is not offered.
void add_offers(const Stock& stock, u32 set, LootContext& ctx, item::Offers& out);

}  // namespace server::trades
