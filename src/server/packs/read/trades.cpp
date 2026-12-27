// SPDX-License-Identifier: GPL-3.0-or-later
// `villager_trade/` and `trade_set/`: what villagers and the wandering trader sell (VillagerTrade.CODEC, TradeSet.CODEC) -
// docs/conventions/trading.md, "Trades of packs". Both by one reader, for they are one thing to whoever draws from them
// (server/items/trade_stock.hpp).
//
// They are read ahead of the registries a `/reload` fills (RegistryDataLoader.WORLD_REGISTRIES), which are not there yet: so what
// a trade asks and does stands in it, and names no predicate, item modifier, number, slot source or loot table of a file
// (RegistryFileCodec.decode: "Registry does not exist: {}"). And a trade is held against what its context has
// ("validate(Validatable.validatorForContext(LootContextParamSets.VILLAGER_TRADE))": ORIGIN, THIS_ENTITY and
// ADDITIONAL_COST_COMPONENT_ALLOWED): one that asks for a tool or an attacker is none.
#include <yyjson.h>

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "proto/identifier.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/slot_source.hpp"
#include "server/items/trade_stock.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/held.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"

namespace server::packs {

namespace {

constexpr std::string_view kTrades = "villager_trade", kSets = "trade_set";

// What stands in a trade, all that lies in it (read/held.hpp).
class Held : public HeldAgainst {
  public:
    explicit Held(std::string& why) : HeldAgainst(why, kTheContext) {}
    using HeldAgainst::operator();
    void operator()(const trades::StockedTrade::Price& p) { (*this)(p.count); }
    void operator()(const trades::StockedTrade& t) {
        (*this)(t.wants);
        for (const auto& p : t.more) (*this)(p);
        (*this)(t.max_uses), (*this)(t.discount), (*this)(t.xp);
        for (const LootCondition& c : t.merchant) (*this)(c);
        for (const ItemModifier& f : t.modifier) (*this)(f);
    }

  private:
    // LootContextParamSets.VILLAGER_TRADE
    static constexpr std::string_view kTheContext[] = {"minecraft:origin", "minecraft:this_entity",
                                                       "minecraft:additional_cost_component_allowed"};
};

// "#a:b" as "minecraft:..." in full; "": it is no tag's name.
std::string tag_named(yyjson_val* v) {
    const std::string_view said = yyjson_is_str(v) ? text_of(v) : std::string_view();
    proto::Identifier id;
    if (!said.starts_with('#') || !proto::parse_identifier(said.substr(1), id)) return {};
    return std::string(id.ns) + ":" + std::string(id.path);
}

bool read_set(const Reading& r, const Element& e, trades::Stock::Set& out, std::string& why) {
    Record in(r, e, why);
    const std::vector<u32> of = in.entries("trades", kTrades);
    if (!in.has("amount")) in.no("No key amount");
    out.twice = in.flag_or("allow_duplicates", false);
    out.sequence = in.id_or("random_sequence", "");
    if (!in.good()) return false;
    LootReading reading{nullptr, why};
    if (!read_number(reading, in.tag("amount"), true, out.amount)) return false;
    Held held(why);  // (a TradeSet is not validated: of its number the names alone are asked)
    held(out.amount, false);
    if (!held.good() || !r.files.may().keep(of.size() * sizeof(u16) + sizeof out)) return false;
    out.tag = tag_named(in.json("trades"));
    out.trades.assign(of.begin(), of.end());
    return out.there = true;
}

}  // namespace

// `jars`: the jar's files alone, whose numbers are their places - of registries that no client is told of the program has no
// names where no pack adds to them.
std::shared_ptr<const trades::Stock> read_stock(const Reading& r, bool jars) {
    Allowance& may = r.files.may();
    auto made = std::make_shared<trades::Stock>();
    made->trades.resize(proto::reg::villager_trade::count()), made->sets.resize(proto::reg::trade_set::count());
    const auto place = [&](std::string_view of, std::string_view id, auto& all, usize& next) -> auto& {
        return all.at(jars ? next++ : r.numbers.find(of, id));
    };
    usize next_trade = 0, next_set = 0;
    r.each(kTrades, [&](const Element& e, std::string& why) {
        if (!may.keep(sizeof(trades::StockedTrade))) return false;
        auto trade = std::make_shared<trades::StockedTrade>();
        if (!trades::read_trade(e.tag, *trade, why)) return false;
        Held held(why);
        held(*trade);
        usize kept = trade->said.size() + trade->gives_patch.size();
        for (const TagRead& t : trade->tags) kept += sizeof t + t.members.size() * sizeof(u32) * 2;  // (and among its options)
        if (!held.good() || !may.keep(kept)) return false;
        place(kTrades, e.id, made->trades, next_trade) = std::move(trade);
        return true;
    });
    r.each(kSets, [&](const Element& e, std::string& why) {
        trades::Stock::Set set;
        if (!read_set(r, e, set, why)) return false;
        place(kSets, e.id, made->sets, next_set) = std::move(set);
        return true;
    });
    return made;
}

void read_trades(const Reading& r, Once& out) {
    if (r.wants(kTrades) || r.wants(kSets)) out.start.trades = read_stock(r, false);
}

}  // namespace server::packs
