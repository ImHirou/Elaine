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
#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"

namespace server::packs {

namespace {

constexpr std::string_view kTrades = "villager_trade", kSets = "trade_set";

// What stands in a trade, all that lies in it: names that cannot be there, and what its context has not. (`asked`: vanilla's
// `validate` comes to it. Some it passes over - what a chance is, how many dyes -: there a name is as wrong, and the rest is
// not.)
class Held {
  public:
    explicit Held(std::string& why) : why_(why) {}
    bool good() const { return good_; }

    void operator()(const LootNumber& n, bool asked = true) {
        using N = LootNumber;
        if (n.kind == N::kNamed) return name(n.whole ? LootRegistry::kInt : LootRegistry::kFloat);
        if (asked && n.of_level) param("minecraft:enchantment_level");
        if (asked && n.kind == N::kScore && n.of_target) target(n.target);
        if (asked && n.terms.empty() &&
            (n.kind == N::kAvg || n.kind == N::kMax || n.kind == N::kMin || n.kind == N::kMul || n.kind == N::kAdd))
            no("Must have at least 1 element: inputs");
        for (const LootNumber& t : n.terms) (*this)(t, asked);
        for (const LootCondition& c : n.conditions) (*this)(c, asked);
    }
    void operator()(const LootRange& r, bool asked = true) {
        for (const LootNumber& n : r.ends) (*this)(n, asked);
    }
    void operator()(const LootCondition& c, bool asked = true) {
        using C = LootCondition;
        if (c.kind == C::kNamed) return name(LootRegistry::kPredicate);
        if (asked) switch (c.kind) {
                case C::kRandomChanceWithEnchantedBonus: param("minecraft:attacking_entity"); break;
                case C::kEntityProperties:
                case C::kEntityScores: target(c.target); break;
                case C::kKilledByPlayer: param("minecraft:last_damage_player"); break;
                case C::kMatchBlock: param("minecraft:block_state"); break;
                case C::kMatchTool:
                case C::kTableBonus: param("minecraft:tool"); break;
                case C::kSurvivesExplosion: param("minecraft:explosion_radius"); break;
                case C::kDamageSourceProperties: param("minecraft:damage_source"); break;
                case C::kEnchantmentActiveCheck: param("minecraft:enchantment_active"); break;
                default: break;
            }
        for (const LootCondition& t : c.terms) (*this)(t, asked);
        (*this)(c.number, c.kind != C::kRandomChance && asked);  // (LootItemRandomChanceCondition has no `validate` of its own)
        (*this)(c.range, asked);
        for (const auto& [objective, range] : c.scores) (*this)(range, asked);
    }
    void operator()(const SlotSource& s) {
        if (s.kind == SlotSource::kNamed) return name(LootRegistry::kSlotSource);
        if (s.kind == SlotSource::kRange) switch (s.of) {
                case SlotSource::kContainer: param("minecraft:container"); break;
                case SlotSource::kBlockEntity: param("minecraft:block_entity"); break;
                case SlotSource::kTarget: target(s.target); break;
                case SlotSource::kThis: break;
            }
        for (const SlotSource& t : s.terms) (*this)(t);
    }
    void operator()(const ItemModifier& f) {
        using M = ItemModifier;
        if (f.kind == M::kNamed) return name(LootRegistry::kModifier);
        switch (f.kind) {
            case M::kApplyBonus: param("minecraft:tool"); break;
            case M::kCopyState: param("minecraft:block_state"); break;
            case M::kEnchantedCountIncrease: param("minecraft:attacking_entity"); break;
            case M::kFillPlayerHead: target(f.target); break;
            case M::kSetName:
            case M::kSetLore:
                if (f.for_target) target(f.target);
                break;
            case M::kCopyName:
            case M::kCopyComponents:
            case M::kCopyCustomData:
                if (f.source == M::kOfEntity) target(f.target);
                if (f.source == M::kOfBlock) param("minecraft:block_entity");
                if (f.source == M::kOfTool) param("minecraft:tool");
                break;
            default: break;
        }
        for (const LootCondition& c : f.condition) (*this)(c);
        for (const ItemModifier& t : f.terms) (*this)(t);
        (*this)(f.number, f.kind != M::kSetRandomDyes);  // (SetRandomDyesFunction has none either)
        for (const LootNumber& n : f.bounds) (*this)(n);
        for (const auto& [id, n] : f.each) (*this)(n);
        for (const ItemModifier::Listed& l : f.list)
            for (const LootNumber& n : l.numbers) (*this)(n);
        for (const ItemModifier::Attribute& a : f.attributes) (*this)(a.amount);
        for (const LootEntry& e : f.entries) (*this)(e);
    }
    void operator()(const LootEntry& e) {
        using E = LootEntry;
        for (const LootCondition& c : e.condition) (*this)(c);
        for (const ItemModifier& f : e.modifier) (*this)(f);
        for (const LootTable& t : e.tables) (*this)(t);
        for (const SlotSource& s : e.slots) (*this)(s);
        if ((e.kind == E::kAlternatives || e.kind == E::kSequence || e.kind == E::kGroup) && e.children.empty())
            no("Empty children list");
        for (usize i = 0; i < e.children.size(); ++i) {
            if (e.kind == E::kAlternatives && i + 1 < e.children.size() && e.children[i].condition.empty())
                no("Unreachable entry!");
            (*this)(e.children[i]);
        }
    }
    void operator()(const LootTable& t) {
        if (!t.name.empty()) return name(LootRegistry::kTable);
        for (const LootPool& p : t.pools) {
            for (const LootEntry& e : p.entries) (*this)(e);
            for (const LootCondition& c : p.condition) (*this)(c);
            for (const ItemModifier& f : p.modifier) (*this)(f);
            (*this)(p.rolls), (*this)(p.bonus_rolls);
        }
        for (const ItemModifier& f : t.modifier) (*this)(f);
    }
    void operator()(const trades::StockedTrade::Price& p) { (*this)(p.count); }
    void operator()(const trades::StockedTrade& t) {
        (*this)(t.wants);
        for (const auto& p : t.more) (*this)(p);
        (*this)(t.max_uses), (*this)(t.discount), (*this)(t.xp);
        for (const LootCondition& c : t.merchant) (*this)(c);
        for (const ItemModifier& f : t.modifier) (*this)(f);
    }

  private:
    void no(std::string what) {
        if (good_) why_ = std::move(what);
        good_ = false;
    }
    void name(LootRegistry which) { no("Registry does not exist: " + std::string(loot_registry_name(which))); }
    void param(std::string_view which) {
        no("Validation error: parameters [" + std::string(which) + "] are not provided in this context");
    }
    void target(LootTarget of) {
        static constexpr std::string_view kParams[] = {
            "minecraft:this_entity",        "minecraft:attacking_entity", "minecraft:direct_attacking_entity",
            "minecraft:last_damage_player", "minecraft:target_entity",    "minecraft:interacting_entity"};
        static_assert(std::size(kParams) == kLootTargets);
        if (of != LootTarget::kThis) param(kParams[static_cast<u32>(of)]);
    }

    std::string& why_;
    bool good_ = true;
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

// `jars`: the jar's files alone, whose numbers are their places - of registries that no client is told of the program has no
// names where no pack adds to them.
std::shared_ptr<const trades::Stock> read_stock(const Reading& r, bool jars = false) {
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

}  // namespace

void read_trades(const Reading& r, Once& out) {
    if (r.wants(kTrades) || r.wants(kSets)) out.trades = read_stock(r);
}

std::shared_ptr<const trades::Stock> trades_with(const proto::Tags* tags, const Library* last) {
    const auto& opened = trades::opened();
    if (!opened && !tags) return nullptr;  // the program's rows, made of the jar's tags
    if (std::shared_ptr<const trades::Stock> of = last && last->trades ? last->trades : opened)
        return trades::with_tags(std::move(of), tags ? *tags : proto::Tags::of_the_jar());
    // No pack says anything of trades, but something that holds other things than the jar's: is one of them a tag that the jar's
    // trades name? The jar's files say it, and nothing is wrong with those.
    std::vector<Pack> only(1);
    only[0].id = kVanilla, only[0].source = Pack::kBuiltIn;
    const Resources files(std::move(only), [](std::string_view folder) { return folder == kTrades || folder == kSets; });
    const Numbers numbers;
    const Compilation no_lines;
    Problems problems(files);
    std::shared_ptr<const trades::Stock> jars;
    {
        const proto::ThreadTags of_the_jar(nullptr);
        Reading r{files, numbers, problems, no_lines};
        r.whole = true;
        jars = read_stock(r, true);
    }
    if (!problems.none()) return nullptr;  // (an enchantment that a filter has taken, by its name: the rows know what to do)
    std::shared_ptr<const trades::Stock> now = trades::with_tags(jars, *tags);
    return now == jars ? nullptr : now;
}

}  // namespace server::packs
