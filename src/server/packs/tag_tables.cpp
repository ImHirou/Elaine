// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/tag_tables.hpp"

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <tuple>
#include <utility>

#include "proto/gen/current.hpp"
#include "proto/registries.hpp"
#include "proto/tags.hpp"
#include "proto/wire.hpp"
#include "server/packs/followed.hpp"
#include "server/packs/library.hpp"
#include "server/packs/of_the_start.hpp"
#include "world/block.hpp"

#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_TAG_TABLES_HPP

namespace server::packs {

namespace {

namespace gen = proto::gen;
namespace tt = proto::gen::tag_tables;
using proto::Tags;

constexpr std::string_view kFluid = "minecraft:fluid";

// The members of a tag, a bit each.
struct Members {
    std::vector<u64> words;
    bool has(u32 n) const { return (n >> 6) < words.size() && (words[n >> 6] >> (n & 63) & 1); }
    // Of the first `n` words; the rest of them is nothing.
    std::vector<u64> first(u32 n) const {
        std::vector<u64> out(words.begin(), words.begin() + std::min<usize>(n, words.size()));
        out.resize(n);
        return out;
    }
    bool operator==(const Members& o) const {
        const usize n = std::max(words.size(), o.words.size());
        for (usize i = 0; i < n; ++i)
            if ((i < words.size() ? words[i] : 0) != (i < o.words.size() ? o.words[i] : 0)) return false;
        return true;
    }
};

// What tags hold, in the form that is asked here.
class Asked {
  public:
    explicit Asked(const Tags& tags) : tags_(tags) {}

    const Members& of(std::string_view registry, std::string_view name) { return of(registry, name, is_held(registry, name)); }
    // ...of a set that something has which was read once - a rule of a tool, an effect of an enchantment -, and which is so a
    // HolderSet.Named in vanilla: it keeps what it had where the tag has gone. (Whoever asks "is it in that tag" has none then.)
    const Members& held(std::string_view registry, std::string_view name) { return of(registry, name, true); }

  private:
    // Of the sets that stand by their tag (tag::item::kSets): what a dimension burns for ever on, what an enchantment goes on and
    // does not go with, what an item is mended with, whom gear is made for.
    static bool is_held(std::string_view registry, std::string_view name) {
        name.remove_prefix(std::string_view("minecraft:").size());
        if (registry == "minecraft:block") return name.starts_with("infiniburn_");
        if (registry == "minecraft:item")
            return name.starts_with("enchantable/") || name.starts_with("repairs_") || name.ends_with("_tool_materials");
        if (registry == "minecraft:entity_type") return name.starts_with("can_wear_") || name.starts_with("can_equip_");
        return registry == "minecraft:enchantment" && name.starts_with("exclusive_set/");
    }
    const Members& of(std::string_view registry, std::string_view name, bool held) {
        const auto [at, fresh] = made_.try_emplace({registry, name, held});
        if (!fresh) return at->second;
        const Tags::Tag* const tag = held ? tags_.find_held(registry, name) : tags_.find(registry, name);
        std::vector<u64>& words = at->second.words;
        for (const u32 n : tag ? std::span<const u32>(tag->members) : std::span<const u32>()) {
            if (words.size() <= n >> 6) words.resize((n >> 6) + 1);
            words[n >> 6] |= u64{1} << (n & 63);
        }
        // Nothing is no fluid, whatever holds it: a section without a fluid is one that nobody looks into for one.
        if (registry == kFluid && !words.empty()) words[0] &= ~u64{1};
        return at->second;
    }

    const Tags& tags_;
    std::map<std::tuple<std::string_view, std::string_view, bool>, Members> made_;
};

// ---------------------------------------------------------------------------- columns

struct Step {
    std::string_view registry, tag;  // "": it asks for none
    u32 key;                         // into kKeys
    struct Run {
        u32 cells;
        u32 value;  // 0: it says nothing; else one more than its place in Column::values
    };
    std::vector<Run> runs;
};
struct Column {
    u32 table;
    u64 mask;                 // of the cell
    std::vector<u64> values;  // where they stand in the cell
    std::vector<Step> steps;
};

const std::vector<Column>& all_columns() {
    static const std::vector<Column>& all = [] -> const std::vector<Column>& {
        auto& out = *new std::vector<Column>;
        proto::Reader r(tt::kColumns, sizeof tt::kColumns);
        out.resize(r.varint());
        for (Column& c : out) {
            c.table = r.varint(), c.mask = r.be64();
            c.values.resize(r.varint());
            for (u64& value : c.values) value = r.be64();
            c.steps.resize(r.varint());
            for (Step& s : c.steps) {
                if (const u32 key = r.varint(); key != 0) {
                    s.key = key - 1;
                    s.registry = tt::kKeys[s.key].registry;
                    s.tag = r.str(~0u);
                }
                s.runs.resize(r.varint());
                for (Step::Run& run : s.runs) run.cells = r.varint(), run.value = r.varint();
            }
            if (!r.ok) break;
        }
        if (!r.done()) std::abort();  // generated data is corrupt
        return out;
    }();
    return all;
}

// Which entry of the registry of a step a cell has.
u32 entry_of(tt::Of of, std::string_view registry, u32 cell) {
    switch (of) {
        case tt::Of::kState:
            return registry == kFluid ? world::fluid_type(world::fluid_of(static_cast<world::BlockState>(cell)))
                                      : world::block_of(static_cast<world::BlockState>(cell));
        case tt::Of::kFluidState: return world::fluid_type(static_cast<world::FluidState>(cell));
        default: return cell;
    }
}

// The value of a column in every cell of its table, where it stands in the cell. The first step that holds says it.
void evaluate(const Column& c, Asked& tags, std::vector<u64>& out) {
    const tt::Table& t = tt::kTables[c.table];
    std::vector<u8> said(t.cells);
    for (const Step& s : c.steps) {
        const Members* const members = s.registry.empty() ? nullptr : &tags.of(s.registry, s.tag);
        if (members && members->words.empty()) continue;
        u32 cell = 0;
        for (const Step::Run& run : s.runs) {
            const u32 end = cell + run.cells;
            if (run.value == 0) {
                cell = end;
                continue;
            }
            const u64 value = c.values[run.value - 1];
            for (; cell < end; ++cell) {
                if (said[cell] || (members && !members->has(entry_of(t.of, s.registry, cell)))) continue;
                said[cell] = 1;
                out[cell] |= value;
            }
        }
    }
}

// The cells of a table as they lie, and as they are to lie.
u64 cell_at(const tt::Table& t, u32 cell) {
    const u8* const first = static_cast<const u8*>(t.first);
    if (t.width == 0) {
        u64 word;
        std::memcpy(&word, first + (cell >> 6) * sizeof word, sizeof word);
        return word >> (cell & 63) & 1;
    }
    u64 value = 0;
    std::memcpy(&value, first + usize{cell} * t.stride, t.width);
    return value;
}

// What another set of tags makes of the tables' columns.
void columns(Asked& jars, Asked& now, base::LiveRows& out) {
    const std::vector<Column>& all = all_columns();
    for (u32 table = 0; table < std::size(tt::kTables); ++table) {
        const tt::Table& t = tt::kTables[table];
        const auto of_this = [&](const Column& c) { return c.table == table; };
        const auto another = [&](const Column& c) {
            return of_this(c) && std::ranges::any_of(c.steps, [&](const Step& s) {
                       return !s.registry.empty() && now.of(s.registry, s.tag) != jars.of(s.registry, s.tag);
                   });
        };
        if (std::ranges::none_of(all, another)) continue;
        // (All of its columns: a cell is put whole, and what lies there now may be another library's.)
        std::vector<u64> was(t.cells), is(t.cells);
        u64 mask = 0;
        for (const Column& c : all)
            if (of_this(c)) evaluate(c, jars, was), evaluate(c, now, is), mask |= c.mask;
        if (t.width == 0) {
            u64* const words = static_cast<u64*>(t.first);
            for (u32 cell = 0; cell < t.cells; cell += 64) {
                const u32 end = std::min(cell + 64, t.cells);
                if (std::equal(was.begin() + cell, was.begin() + end, is.begin() + cell)) continue;
                u64 word = 0;
                for (u32 i = cell; i < end; ++i) word |= is[i] << (i - cell);
                out.set(words[cell >> 6], word);
            }
            continue;
        }
        u8* const first = static_cast<u8*>(t.first);
        std::vector<u8> bytes;  // of the cells that lie side by side
        u32 begun = 0;
        const auto put = [&](u32 end) {
            if (end != begun) out.set(first + usize{begun} * t.stride, std::span<const u8>(bytes));
            bytes.clear();
        };
        for (u32 cell = 0; cell < t.cells; ++cell) {
            if (was[cell] == is[cell]) {
                put(cell), begun = cell + 1;
                continue;
            }
            const u64 value = (cell_at(t, cell) & ~mask) | is[cell];
            const u8* const its = reinterpret_cast<const u8*>(&value);  // (the least of them first: x86-64)
            bytes.insert(bytes.end(), its, its + t.width);
            if (t.stride != t.width) put(cell + 1), begun = cell + 1;
        }
        put(t.cells);
    }
}

// ---------------------------------------------------------------------------- sets, and copies of them

void put_words(unsigned long long* at, const Members& its, u32 n, base::LiveRows& out) {
    const std::vector<u64> words = its.first(n);
    const std::vector<unsigned long long> with(words.begin(), words.end());
    out.set(at, std::span<const unsigned long long>(with));
}

void sets(Asked& jars, Asked& now, base::LiveRows& out) {
    for (const tt::Sets& s : tt::kSets) {
        if (s.sets) {
            for (u32 row = 0; row < s.count; ++row)
                if (const Members& its = now.of(s.registry, s.names[row]); its != jars.of(s.registry, s.names[row]))
                    put_words(s.sets + usize{row} * s.words, its, s.words, out);
            continue;
        }
        const auto same = [&](std::string_view name) { return now.of(s.registry, name) == jars.of(s.registry, name); };
        if (std::all_of(s.names, s.names + s.count, same)) continue;
        // (As many entries as the registry has in this run: what packs have added has a bit as well.)
        const proto::reg::Registry* const r = proto::reg::registry_named(s.registry);
        const u32 entries = r ? r->count : 0, words = (entries + 63) / 64;
        std::vector<unsigned long long> rows;
        for (u32 row = 0; row < s.count; ++row) {
            const std::vector<u64> its = now.of(s.registry, s.names[row]).first(words);
            rows.insert(rows.end(), its.begin(), its.end());
        }
        out.set(*s.rows, gen::tag::Rows{out.hold(std::move(rows)).data(), words, entries});
    }
    for (const tt::Copy& c : tt::kCopies) {
        const Members& its = now.held(c.registry, c.tag);
        if (its == jars.held(c.registry, c.tag)) continue;
        put_words(c.first, its, c.words, out);
    }
}

// The sets that the enchantments of packs are read with, where a tag of a pack's says what is in one.
void named_sets(const Tags& tags, base::LiveRows& out) {
    const OfTheStart& start = of_the_start();
    if (start.sets.empty()) return;
    std::vector<gen::loot::ItemSet> sets(start.item_sets.begin(), start.item_sets.end());
    std::vector<unsigned short> items(start.set_items.begin(), start.set_items.end());
    bool any = false;
    for (const SetOfTag& s : start.sets) {
        const Tags::Tag* const its = tags.find_held(s.registry, s.tag);
        std::vector<unsigned short> now;
        if (its) now.assign(its->members.begin(), its->members.end());
        std::ranges::sort(now);
        gen::loot::ItemSet& set = sets[s.set];
        if (std::ranges::equal(now, std::span(items).subspan(set.first, set.n))) continue;
        any = true;
        set = {static_cast<unsigned>(items.size()), static_cast<unsigned short>(now.size())};
        items.insert(items.end(), now.begin(), now.end());
    }
    if (!any) return;
    out.take(gen::loot::kItemSets, std::move(sets));
    out.take(gen::loot::kSetItems, std::move(items));
}

// damage::kTypes: a bit a tag of the registry, for each of those the jar has. (The rows are as many as there are types in this
// run.)
void damage_types(Asked& jars, Asked& now, base::LiveRows& out) {
    constexpr std::string_view kDamageType = "minecraft:damage_type";
    const auto same = [&](std::string_view name) { return now.of(kDamageType, name) == jars.of(kDamageType, name); };
    if (std::ranges::all_of(gen::damage::kTagNames, same)) return;
    std::vector<gen::damage::Type> rows(gen::damage::kTypes.begin(), gen::damage::kTypes.end());
    for (gen::damage::Type& t : rows) t.tags = 0;
    for (u32 bit = 0; bit < std::size(gen::damage::kTagNames); ++bit) {
        const Members& its = now.of(kDamageType, gen::damage::kTagNames[bit]);
        for (u32 i = 0; i < rows.size(); ++i)
            if (its.has(i)) rows[i].tags |= 1ull << bit;
    }
    out.take(gen::damage::kTypes, std::move(rows));
}

}  // namespace

std::shared_ptr<const base::LiveRows> tables_of(const Tags* tags, const Library* last) {
    if (last && last->tags.get() == tags) return last->tables;
    if (!tags && !of_the_start().tags) return nullptr;
    if (!tags) tags = &Tags::of_the_jar();
    Asked jars(Tags::of_the_jar()), now(*tags);
    base::LiveRows out;
    columns(jars, now, out);
    sets(jars, now, out);
    damage_types(jars, now, out);
    named_sets(*tags, out);
    follow_rows(*tags, out);
    return out.patches().empty() ? nullptr : std::make_shared<const base::LiveRows>(std::move(out));
}

std::vector<std::string> missing_for_items(const Tags& tags) {
    std::vector<std::string> out;
    for (const tt::Needed& n : tt::kNeeded)
        if (!tags.find(n.registry, n.tag)) out.push_back("TagKey[" + std::string(n.registry) + " / " + std::string(n.tag) + "]");
    return out;
}

std::vector<std::string> not_as(const Tags& tags) {
    std::vector<std::string> out;
    Asked asked(tags);
    const std::vector<Column>& all = all_columns();
    for (u32 table = 0; table < std::size(tt::kTables); ++table) {
        const tt::Table& t = tt::kTables[table];
        std::vector<u64> is(t.cells);
        u64 mask = 0;
        for (const Column& c : all)
            if (c.table == table) evaluate(c, asked, is), mask |= c.mask;
        for (u32 cell = 0; cell < t.cells; ++cell)
            if ((cell_at(t, cell) & mask) != is[cell]) {
                out.push_back(std::string(t.name) + "[" + std::to_string(cell) + "]");
                break;
            }
    }
    const auto same = [](const unsigned long long* at, const Members& its, u32 n) {
        const std::vector<u64> words = its.first(n);
        return std::equal(words.begin(), words.end(), at);
    };
    for (const tt::Sets& s : tt::kSets)
        for (u32 row = 0; row < s.count; ++row) {
            const u32 words = s.sets ? s.words : s.rows->words;
            const unsigned long long* const at = (s.sets ? s.sets : s.rows->rows) + usize{row} * words;
            if (!same(at, asked.of(s.registry, s.names[row]), words)) out.push_back("#" + std::string(s.names[row]));
        }
    for (const tt::Copy& c : tt::kCopies)
        if (!same(c.first, asked.held(c.registry, c.tag), c.words)) out.push_back("a copy of #" + std::string(c.tag));
    for (u32 bit = 0; bit < std::size(gen::damage::kTagNames); ++bit) {
        const Members& its = asked.of("minecraft:damage_type", gen::damage::kTagNames[bit]);
        for (u32 i = 0; i < std::size(gen::damage::kTypes); ++i)
            if ((gen::damage::kTypes[i].tags >> bit & 1) != its.has(i)) {
                out.push_back("#" + std::string(gen::damage::kTagNames[bit]));
                break;
            }
    }
    return out;
}

}  // namespace server::packs
