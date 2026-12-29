// SPDX-License-Identifier: GPL-3.0-or-later
// `enchantment/*.json` (Enchantment.DIRECT_CODEC): what an enchantment is to whoever puts one on a stack - what it goes on, how
// often and how high it is drawn, what a level of it costs, what it does not go with -, as rows by its number; and what it does
// (`effects`: read/enchantment_effects.cpp), which no row says.
//
// The jar's own effects are rows that a hit walks, and stay so: which hooks have to ask what is read here instead is
// EnchantmentEffects::components. Those are the components that a pack's have, and those of the jar's that are not there as the
// jar has them: another's file stands in their place, a filter took them, or theirs is wrong.
#include <yyjson.h>

#include <algorithm>
#include <array>
#include <map>
#include <vector>

#include "item/codec.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/enchantment_effects.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"

#include PROTO_GEN_COMBAT_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_RECIPES_HPP

namespace server::packs {

namespace {

namespace combat = proto::gen::combat;
namespace loot = proto::gen::loot;

constexpr u16 kNoSet = 0xffff;

// The lists that rows name by their place (loot::kItemSets, kSetItems): the jar's, and behind them those it has not. One that is
// there already is that one. What a tag holds is no such list where the program has a set for the tag (loot::kTagSet); where it
// has none - a pack's own - it has a list to itself, which is another when the tag holds something else (tag_tables.cpp).
struct Sets {
    Allowance& may;
    std::vector<SetOfTag>& named;
    std::map<std::string, u16> of_tags;
    std::vector<loot::ItemSet> sets{std::begin(loot::jar::kItemSets), std::end(loot::jar::kItemSets)};
    std::vector<u16> members{std::begin(loot::jar::kSetItems), std::end(loot::jar::kSetItems)};
    std::map<std::vector<u16>, u16> known;

    Sets(Allowance& of, std::vector<SetOfTag>& by_name) : may(of), named(by_name) {
        for (u32 i = 0; i < sets.size(); ++i) {
            const auto first = members.begin() + sets[i].first;
            known.emplace(std::vector<u16>(first, first + sets[i].n), static_cast<u16>(i));
        }
    }
    // Its place; kNoSet: there are more than have one.
    u16 of(const std::vector<u32>& numbers) {
        std::vector<u16> its(numbers.begin(), numbers.end());
        std::ranges::sort(its);
        its.erase(std::ranges::unique(its).begin(), its.end());
        if (const auto at = known.find(its); at != known.end()) return at->second;
        if (sets.size() == loot::kTagSet || !may.keep(its.size() * 2 * sizeof(u16))) return kNoSet;
        const u16 place = add(its);
        known.emplace(std::move(its), place);
        return place;
    }
    // ...of what a holder set says: `tag` is its name, or "".
    template <usize N>
    u16 of(const std::vector<u32>& numbers, std::string_view registry, const std::string& tag, const std::string_view (&own)[N]) {
        if (tag.empty()) return of(numbers);
        if (const auto at = std::ranges::find(own, tag); at != std::end(own))
            return static_cast<u16>(loot::kTagSet | static_cast<u16>(at - own));
        const auto [at, fresh] = of_tags.try_emplace(std::string(registry) + "/" + tag, kNoSet);
        if (!fresh) return at->second;
        std::vector<u16> its(numbers.begin(), numbers.end());
        std::ranges::sort(its);
        if (sets.size() == loot::kTagSet || !may.keep(its.size() * sizeof(u16) + sizeof(SetOfTag))) return kNoSet;
        named.push_back({static_cast<u32>(sets.size()), "minecraft:" + std::string(registry), tag});
        return at->second = add(its);
    }

  private:
    u16 add(const std::vector<u16>& its) {
        const u16 place = static_cast<u16>(sets.size());
        sets.push_back({static_cast<u32>(members.size()), static_cast<u16>(its.size())});
        members.insert(members.end(), its.begin(), its.end());
        return place;
    }
};

struct Cost {
    i32 base = 0, per = 0;
};
Cost cost(Record& of, std::string_view key) {  // Enchantment.Cost.CODEC
    Cost out;
    of.within(key, [&](Record& its) { out = {its.whole("base"), its.whole("per_level_above_first")}; });
    return out;
}

// EquipmentSlotGroup.CODEC.listOf(): a bit for each EquipmentSlot that one of them is of.
u16 slots(Record& of) {
    constexpr u32 kAll = (2u << item::equip::kSaddle) - 1;  // (the last there is; `any` has a bit for more than there are)
    u32 out = 0;
    for (const Record::Both& one : of.elements("slots")) {
        const std::string_view name = yyjson_is_str(one.json) ? text_of(one.json) : std::string_view();
        const auto at = std::ranges::find(item::kSlotGroupNames, name);
        if (at == std::end(item::kSlotGroupNames))
            return of.no("Unknown element name: " + std::string(name) + " (slots)"), u16{0};
        out |= item::slots_of_group(static_cast<u32>(at - std::begin(item::kSlotGroupNames)));
    }
    return static_cast<u16>(out & kAll);
}

}  // namespace

void read_enchantments(const Reading& r, Once& out) {
    constexpr std::string_view kFolder = "enchantment";
    if (!r.wants(kFolder)) return;
    const Numbers::Of& all = r.numbers.of(kFolder);
    out.start.sets.clear();
    Sets sets(r.files.may(), out.start.sets);
    // (One whose file is wrong goes on nothing, and is in the way of nothing.)
    std::vector<loot::Enchantment> rows =
        r.rows<loot::Enchantment>(kFolder, loot::jar::kEnchantments, {1, 1, 0, 0, 0, 0, sets.of({}), kNoSet, kNoSet, 0});
    std::vector<u16> worn = r.rows<u16>(kFolder, combat::jar::kSlots);
    std::vector<std::array<i32, 2>> least(rows.size());
    for (u32 i = 0; i < std::size(proto::gen::recipe::jar::kEnchantmentMinCost); ++i)
        least[i] = std::to_array(proto::gen::recipe::jar::kEnchantmentMinCost[i]);
    std::vector<unsigned> does = r.rows<unsigned>(kFolder, combat::jar::kDoes);
    // (What read_archetypes has read of the same kind is in it already.)
    auto effects =
        out.start.effects ? std::make_shared<EnchantmentEffects>(*out.start.effects) : std::make_shared<EnchantmentEffects>();
    if (!r.files.may().keep(rows.size() * (sizeof(void*) * 2 + sizeof(EnchantmentDoes)))) return;
    effects->all.resize(rows.size());
    std::vector<bool> as_in_the_jar(rows.size());
    r.each(kFolder, [&](const Element& e, std::string& why) {
        Record its(r, e, why);
        its.shown_text("description");
        std::string named;
        const auto items = [&](std::string_view key) {
            named.clear();
            const std::vector<u32> of = its.entries(key, "item", &named);
            return sets.of(of, "item", named, proto::gen::tag::item::kNames);
        };
        const u16 supported = items("supported_items"), primary = its.has("primary_items") ? items("primary_items") : kNoSet;
        named.clear();
        const std::vector<u32> others = its.entries_or_none("exclusive_set", "enchantment", &named);
        const u16 bars = others.empty() && named.empty()
                             ? kNoSet
                             : sets.of(others, "enchantment", named, proto::gen::tag::enchantment::kNames);
        const i32 weight = its.whole("weight", 1, 1024), max_level = its.whole("max_level", 1, 255);
        const Cost min = cost(its, "min_cost"), max = cost(its, "max_cost");
        const i32 anvil = its.whole("anvil_cost", 0);
        const u16 bits = slots(its);
        if (its.good() && supported == kNoSet) its.no("there are more sets of items than there is room for");
        if (!its.good()) return false;
        const std::shared_ptr<const EnchantmentDoes> what = read_enchantment_effects(r, its, e.own, out, effects->functions, why);
        if (!its.good()) return false;
        const u32 number = all.find(e.id);
        rows[number] = {static_cast<u16>(weight),
                        static_cast<u16>(max_level),
                        min.base,
                        min.per,
                        max.base,
                        max.per,
                        supported,
                        primary,
                        bars,
                        anvil};
        worn[number] = bits;
        least[number] = {min.base, min.per};
        does[number] = what ? what->has : 0;
        if (!e.own) effects->components |= does[number];
        as_in_the_jar[number] = e.own;
        effects->all[number] = what;
        return true;
    });
    for (u32 n = 0; n < rows.size(); ++n) {
        if (as_in_the_jar[n]) continue;
        if (n < std::size(combat::jar::kDoes)) effects->components |= combat::jar::kDoes[n];
        if (!effects->all[n]) does[n] = 0;
    }
    out.start.effects = std::move(effects);
    out.rows.take(loot::kItemSets, std::move(sets.sets));
    out.rows.take(loot::kSetItems, std::move(sets.members));
    out.rows.take(loot::kEnchantments, std::move(rows));
    out.rows.take(combat::kSlots, std::move(worn));
    out.rows.take(combat::kDoes, std::move(does));
    out.rows.take(proto::gen::recipe::kEnchantmentMinCost, std::move(least));
}

}  // namespace server::packs
