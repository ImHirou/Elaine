// SPDX-License-Identifier: GPL-3.0-or-later
// What a criterion of a data pack's advancement asks (docs/conventions/records.md, "Triggers"): its `trigger` and its
// `conditions` as the codecs of net.minecraft.advancements.triggers read them, and made into rows - the kinds of rows that
// tools/mcgen/gen_criteria.py makes of the jar's, so that server/records/conditions.hpp asks both by the same code.
//
// Two things are done here one behind the other. The predicates are read by what reads those of loot tables and commands
// (server/items/predicates.hpp, loot_context.hpp): one reader, with one opinion of what is right. Then each is folded: what a row
// can say is a row, and what it cannot is kept as it was read (`Beside`) behind a row that says so, and nothing but that part -
// a cow that is young and is called Bess is two rows and a name.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "base/types.hpp"
#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "server/items/loot_context.hpp"
#include "server/items/predicates.hpp"
#include "server/records/conditions.hpp"

namespace server {
namespace packs {
class Allowance;
struct Library;
}  // namespace packs
}  // namespace server

namespace server::criteria {

// What no row can say, by its sort: a condition of kind kBeside is a place in one of these, and in which is known by what it is
// asked of.
struct Beside {
    std::vector<LootCondition> conditions;                // of somebody, of a block's place
    std::vector<ItemFilter> items;                        // of a stack
    std::vector<EffectsFilter> effects;                   // of a player's effects
    std::vector<ComponentTest> potions;                   // of what a potion has in it
    std::vector<LocationFilter> places;                   // of where a fall began
    std::vector<std::pair<u32, std::vector<u8>>> values;  // (kIs: a component, and what it is to be, in the wire form)
};

// The rows of all criteria there are, and `rows` over them.
struct Made {
    Rows rows;

    std::vector<table::Cond> conds;
    std::vector<u16> refs;
    std::vector<table::Set> sets;
    std::vector<table::Span> spans;
    std::vector<table::Range> ranges;
    std::vector<std::string> called;      // sorted by nothing: in the order they came
    std::vector<std::string_view> names;  // ...over them
    std::vector<table::Term> terms;
    std::vector<table::Criterion> criteria;
    std::vector<u32> trigger_first, item_first, biome_first, recipe_first, advanced_first;
    std::vector<u16> of_trigger, of_item, of_biome, of_any_item, of_named_recipe, of_advanced;
    std::vector<std::string_view> recipes;
    std::vector<u64> asked_about;
    Beside beside;
};

// One criterion as it was read, in rows that are nobody's yet.
struct Asked {
    u8 trigger = 0;
    std::vector<table::Term> terms;    // the cheapest first
    std::vector<std::string> recipes;  // recipe_unlocked: of which it asks, each once
};

// Why something was none that may well be one: it names what nobody here knows, and `file` would say what it is, or it is of a
// kind that is not read here yet (LootReading::unknown, not_here).
struct Lacks {
    std::string file = {};
    bool not_here = false;
};
// each_of_set, of a registry whose tags a pack may have and nobody reads yet ("minecraft:loot_table"): "#..." says which it
// wants.
template <class Each>
bool each_named(LootReading& r, nbt::Tag tag, std::string_view registry, Each&& each) {
    if (tag.type == nbt::kString && tag.str().starts_with('#')) {
        std::string name = nbt::to_utf8(tag.str().substr(1));
        if (name.find(':') == std::string::npos) name.insert(0, "minecraft:");
        return r.no_such(registry, name, true, "Unknown tag '#" + name + "' of " + std::string(registry));
    }
    return each_of_set(r, tag, registry, each);
}

class Maker {
  public:
    // `known`: the library that is being made, whose predicates, numbers and tables a condition may name; null: any name is
    // taken. `recipe`: whether there is one of that name.
    Maker(const packs::Library* known, packs::Allowance& may, bool (*recipe)(const void* ctx, std::string_view id),
          const void* ctx)
        : known_(known), may_(may), recipe_(recipe), ctx_(ctx) {}

    // Criterion.CODEC: `trigger`, and what stands in `conditions` for that one. False, with `why` - and with what it names that
    // is not known here, if that is why.
    bool read(nbt::Tag criterion, Asked& out, Lacks& lacks, std::string& why);

    // All that were read, by the numbers they have: rows, and the ways each is found by. `hashes`: of each criterion
    // PlayerAdvancements$TriggerInstanceKey.hashCode, `ranks` its advancement's place among all by id - between them the order in
    // which vanilla comes upon them (gen_criteria.vanilla_order). `number`: what number an advancement has by its name - or its
    // criterion of that name, if one is given -, kNobody: there is none; without it there is none at all. False, with
    // `why`: they are more than rows can be.
    using Number = std::function<u32(std::string_view advancement, const std::string* criterion)>;
    bool finish(std::vector<Asked>&& all, std::span<const u32> hashes, std::span<const u16> ranks, Made& out, std::string& why,
                const Number& number = {});

    // The loot tables that player_generates_container_loot asks of by name.
    const std::set<std::string>& tables_named() const { return tables_; }
    // The structures that the last criterion asks whether somebody is in, and of which no chunk keeps where they are
    // (worldgen/spawn_boxes.hpp): nobody ever is. Taken by who asks.
    std::vector<u32> structures_not_kept() { return std::exchange(not_kept_, {}); }
    bool names_conditions() const { return names_conditions_; }  // some condition is, or has in it, one that is named

  private:
    using Term = table::Term;
    static constexpr u32 kNever = ~0u;
    static constexpr usize kMostParts =
        1024;  // how many stacks, victims, names one criterion asks for (ours: vanilla has no end)
    static constexpr usize kMostRows = 0xFFFF;

    // ---- a trigger's fields
    bool fields(nbt::Tag conditions, std::string_view trigger, Asked& out);
    bool entity(nbt::Tag in, std::string_view key, u8 field, std::vector<Term>& out);
    bool entities(nbt::Tag in, std::string_view key, u8 field, std::vector<Term>& out);
    bool item(nbt::Tag in, std::string_view key, u8 field, std::vector<Term>& out);
    bool items(nbt::Tag in, std::string_view key, u8 field, std::vector<Term>& out);
    bool number(nbt::Tag in, std::string_view key, u8 field, std::vector<Term>& out, bool whole = true, bool square = false);
    bool state(nbt::Tag in, std::vector<Term>& out);
    bool damage(nbt::Tag in, std::vector<Term>& out);
    bool blow(nbt::Tag in, std::vector<Term>& out);
    bool place(nbt::Tag in, std::vector<Term>& out);
    bool way(nbt::Tag in, bool starts, std::vector<Term>& out);
    bool effects(nbt::Tag in, std::vector<Term>& out);
    bool potion(nbt::Tag in, std::vector<Term>& out);
    bool dimension(nbt::Tag in, std::string_view key, u8 field, std::vector<Term>& out);
    bool recipes(nbt::Tag in, Asked& out);
    bool tables(nbt::Tag in, std::vector<Term>& out);
    bool list(nbt::Tag in, std::string_view key, nbt::Tag& out);

    // ---- into rows: each the number of a condition
    u32 cond(u32 kind, u32 n = 0, u32 a = 0, u32 b = 0);
    u32 together(u32 kind, std::vector<u32> conds);  // kAll, kAny
    u32 cost(u32 cond) const;
    u32 set_of(std::vector<u32> members);  // kNever: of nothing
    u32 of_set(u32 kind, std::vector<u32> members, u32 n = 0, u32 b = 0);
    u32 range(const Bounds& b, bool square = false);
    u32 called(std::string_view name);  // its place in Made::called
    u32 named(std::string_view name) { return cond(cond::kNamed, 0, called(name)); }
    u32 fold(LootCondition&& c, bool of_place);
    u32 fold(EntityFilter&& f);
    u32 fold(ItemFilter&& f);
    void fold(DamageFilter&& f, std::vector<u32>& out);
    u32 beside(LootCondition&& c);
    // The states a predicate of a block is so of. False: a row cannot say it - it asks for more than its state, or for air, which
    // is also what a place that is not loaded says it is.
    bool states_of(const BlockFilter& f, bool air, std::vector<u32>& out);
    void add(std::vector<Term>& to, u8 field, u32 cond) { to.push_back({field, static_cast<u16>(cond)}); }

    struct Less {
        bool operator()(const table::Cond& a, const table::Cond& b) const {
            return std::tie(a.kind, a.n, a.a, a.b) < std::tie(b.kind, b.n, b.a, b.b);
        }
    };

    const packs::Library* known_;
    packs::Allowance& may_;
    bool (*recipe_)(const void*, std::string_view);
    const void* ctx_;
    LootReading* r_ = nullptr;  // while a criterion is read
    nbt::Doc nothing_;          // a compound without entries
    bool no_tool_ = false;      // of the place that is read: with what something was done there is not known
    bool full_ = false;         // there are more rows than sixteen bits name

    Made made_;
    std::map<table::Cond, u32, Less> conds_;
    std::map<std::vector<u32>, u32> runs_, sets_;
    std::map<std::pair<u64, u64>, u32> ranges_;
    std::map<std::string, u32, std::less<>> names_;
    std::map<std::pair<u32, std::vector<u8>>, u32> values_;
    std::set<std::string> tables_;
    std::vector<u32> not_kept_;
    bool names_conditions_ = false;
};

}  // namespace server::criteria
