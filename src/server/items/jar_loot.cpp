// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/items/jar_loot.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <map>
#include <memory>

#include "item/components.hpp"
#include "proto/gen/current.hpp"
#include "proto/wire.hpp"
#include "server/items/loot_table.hpp"
#include "server/packs/library.hpp"

#include PROTO_GEN_LOOT_DATA_HPP

namespace server {

namespace data = proto::gen::loot_data;

namespace {

// Those of one registry the jar has: where each lies, and what it was read as.
struct Jar {
    struct One {
        std::string_view name;
        std::span<const u8> tag;  // the network form
        mutable std::atomic<const void*> read{nullptr};
        mutable std::atomic<bool> unread{false};  // it was tried, and is not read here
        One() = default;
        One(One&& o) noexcept : name(o.name), tag(o.tag) {}
    };
    std::vector<One> all;  // sorted by name

    const One* named(std::string_view id) const {
        const auto at = std::lower_bound(all.begin(), all.end(), id, [](const One& o, std::string_view n) { return o.name < n; });
        return at != all.end() && at->name == id ? &*at : nullptr;
    }
};
enum Kind : u32 { kTables, kPredicates, kInts, kFloats, kKinds };  // (gen_loot_data.REGISTRIES)

const Jar& jar(Kind kind) {
    // (Never taken down: what has been read of it - read_once - stays for good, and hangs in it.)
    static const std::vector<Jar>& jars = *new const std::vector<Jar>([] {
        std::vector<Jar> made(kKinds);
        proto::Reader in(data::kBlob, sizeof data::kBlob);
        for (Jar& j : made) {
            const u32 n = in.varint();
            j.all.reserve(n);
            for (u32 i = 0; i < n && in.ok; ++i) {
                Jar::One& o = j.all.emplace_back();
                o.name = in.str(~0u);
                o.tag = in.bytes(in.varint());
            }
        }
        if (!in.ok || in.remaining() != 0 || made[kTables].all.size() != data::kTables)
            std::abort();  // generated data is corrupt
        return made;
    }());
    return jars[kind];
}

// The one of that name as it is kept, read if nobody asked for it before. (Two threads may both read it: one of the two is kept.
// What is kept is kept for good.)
template <class T, class Read>
const T* read_once(const Jar::One* one, const Read& read) {
    if (!one) return nullptr;
    if (const void* const has = one->read.load(std::memory_order_acquire)) return static_cast<const T*>(has);
    if (one->unread.load(std::memory_order_relaxed)) return nullptr;
    // (A component's value is put together in the store of the thread that reads: a thread without one lends itself one.)
    std::unique_ptr<item::Patches> store;
    std::unique_ptr<item::ThreadPatches> lent;
    if (!item::t_patches) {
        store = std::make_unique<item::Patches>();
        lent = std::make_unique<item::ThreadPatches>(*store);
    }
    nbt::Doc doc;
    std::string why;
    auto made = std::make_unique<T>();
    if (doc.parse(one->tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone || !read(doc.root(), *made, why)) {
        one->unread.store(true, std::memory_order_relaxed);
        return nullptr;
    }
    const void* none = nullptr;
    if (one->read.compare_exchange_strong(none, made.get(), std::memory_order_acq_rel)) return made.release();
    return static_cast<const T*>(none);
}

const LootTable* read_table(const Jar::One* one) {
    return read_once<LootTable>(one, [](nbt::Tag t, LootTable& out, std::string& why) { return read_loot_table(t, out, why); });
}

}  // namespace

const LootTable* named_loot_table(const packs::Library* packs, std::string_view id) {
    if (const LootTable* const its = packs ? packs->loot_table(id) : nullptr) return its;
    return read_table(jar(kTables).named(id));
}
const LootCondition* named_condition(const packs::Library* packs, std::string_view id) {
    if (const LootCondition* const its = packs ? packs->predicate(id) : nullptr) return its;
    return read_once<LootCondition>(jar(kPredicates).named(id), [](nbt::Tag t, LootCondition& out, std::string& why) {
        return read_loot_condition(t, out, why);
    });
}
const ItemModifier* named_modifier(const packs::Library* packs, std::string_view id) {
    return packs ? packs->modifier(id) : nullptr;
}
const SlotSource* named_slot_source(const packs::Library* packs, std::string_view id) {
    return packs ? packs->slot_source(id) : nullptr;
}
const LootNumber* named_number(const packs::Library* packs, std::string_view id, bool whole) {
    if (const LootNumber* const its = packs ? packs->number(id, whole) : nullptr) return its;
    return read_once<LootNumber>(jar(whole ? kInts : kFloats).named(id), [whole](nbt::Tag t, LootNumber& out, std::string& why) {
        return read_loot_number(t, whole, out, why);
    });
}

std::string_view loot_registry_name(LootRegistry which) {
    static constexpr std::string_view kNames[] = {"minecraft:loot_table",           "minecraft:predicate",
                                                  "minecraft:item_modifier",        "minecraft:slot_source",
                                                  "minecraft:context_int_provider", "minecraft:context_float_provider"};
    return kNames[static_cast<u32>(which)];
}

bool loot_name_there(const packs::Library* packs, LootRegistry which, std::string_view id) {
    switch (which) {
        case LootRegistry::kTable: return named_loot_table(packs, id) != nullptr;
        case LootRegistry::kPredicate: return named_condition(packs, id) != nullptr;
        case LootRegistry::kModifier: return named_modifier(packs, id) != nullptr;
        case LootRegistry::kSlotSource: return named_slot_source(packs, id) != nullptr;
        default: return named_number(packs, id, which == LootRegistry::kInt) != nullptr;
    }
}

void each_loot_name(const packs::Library* packs, LootRegistry which, const std::function<void(std::string_view)>& fn) {
    const auto of_jar = [&](Kind kind) {
        for (const Jar::One& o : jar(kind).all) fn(o.name);
    };
    const auto of_packs = [&](const auto& all) {
        for (const auto& e : all) fn(e.id);
    };
    switch (which) {
        case LootRegistry::kTable: of_jar(kTables); break;
        case LootRegistry::kPredicate: of_jar(kPredicates); break;
        case LootRegistry::kInt: of_jar(kInts); break;
        case LootRegistry::kFloat: of_jar(kFloats); break;
        default: break;
    }
    if (!packs) return;
    switch (which) {
        case LootRegistry::kTable: of_packs(packs->loot_tables); break;
        case LootRegistry::kPredicate: of_packs(packs->predicates); break;
        case LootRegistry::kModifier: of_packs(packs->modifiers); break;
        case LootRegistry::kSlotSource: of_packs(packs->slot_sources); break;
        case LootRegistry::kInt: of_packs(packs->int_providers); break;
        case LootRegistry::kFloat: of_packs(packs->float_providers); break;
    }
}

// ---------------------------------------------------------------------------- the jar's tables by their place

u32 jar_table_count() { return data::kTables; }
std::string_view jar_table_name(u32 index) { return index < data::kTables ? jar(kTables).all[index].name : std::string_view(); }
u32 jar_table_named(std::string_view id) {
    const Jar::One* const at = jar(kTables).named(id);
    return at ? static_cast<u32>(at - jar(kTables).all.data()) : kNoTable;
}
const LootTable* jar_table(u32 index) { return index < data::kTables ? read_table(&jar(kTables).all[index]) : nullptr; }
u32 jar_table_of_block(u32 block) {
    return block < std::size(data::kOfBlock) && data::kOfBlock[block] != data::kNone ? data::kOfBlock[block] : kNoTable;
}
u32 jar_table_of_type(u32 type) {
    return type < std::size(data::kOfType) && data::kOfType[type] != data::kNone ? data::kOfType[type] : kNoTable;
}

namespace {
bool stands_in(std::span<const u8> tag, std::string_view name) {
    return std::string_view(reinterpret_cast<const char*>(tag.data()), tag.size()).find(name) != std::string_view::npos;
}
}  // namespace

std::vector<bool> tables_changed_by(const packs::Library& packs) {
    // The names a pack has another of; and then those of the tables that name one of these, and so on until there are no more.
    std::vector<std::string_view> names;
    std::vector<bool> changed;
    const auto take = [&](const auto& all, Kind kind) {
        for (const auto& e : all)
            if (jar(kind).named(e.id)) names.push_back(e.id);
    };
    take(packs.predicates, kPredicates), take(packs.int_providers, kInts), take(packs.float_providers, kFloats);
    if (names.empty() && packs.loot_tables.empty()) return changed;
    const Jar& tables = jar(kTables);
    changed.resize(tables.all.size());
    for (const auto& e : packs.loot_tables)
        if (const u32 at = jar_table_named(e.id); at != kNoTable) changed[at] = true, names.push_back(e.id);
    if (names.empty()) return {};
    // (One of the jar's conditions or numbers may name another: whoever names the first has the second in it.)
    for (const Kind kind : {kPredicates, kInts, kFloats})
        for (const Jar::One& o : jar(kind).all)
            for (usize i = 0; i < names.size(); ++i)
                if (o.name != names[i] && stands_in(o.tag, names[i]) &&
                    std::find(names.begin(), names.end(), o.name) == names.end()) {
                    names.push_back(o.name);
                    break;
                }
    // (A table's own name stands in it too, as its random sequence: one that a pack has changed is passed over.)
    for (usize from = 0; from < names.size();) {
        const usize to = names.size();
        for (usize t = 0; t < tables.all.size(); ++t) {
            if (changed[t]) continue;
            const std::span<const u8> tag = tables.all[t].tag;
            for (usize i = from; i < to; ++i) {
                if (!stands_in(tag, names[i])) continue;
                changed[t] = true;
                names.push_back(tables.all[t].name);
                break;
            }
        }
        from = to;
    }
    return changed;
}

// ---------------------------------------------------------------------------- what a pack's files say of one another

namespace {

using LootName = std::pair<LootRegistry, std::string>;

struct NamesIn {
    std::vector<LootName>& out;
    i64 work = 0;  // what all of it comes to, each done once, at the least: as LootWork counts

    void operator()(const LootNumber& n) {
        ++work;
        if (n.kind == LootNumber::kNamed) out.emplace_back(n.whole ? LootRegistry::kInt : LootRegistry::kFloat, n.name);
        for (const LootNumber& t : n.terms) (*this)(t);
        for (const LootCondition& c : n.conditions) (*this)(c);
    }
    void operator()(const LootRange& r) {
        for (const LootNumber& n : r.ends) (*this)(n);
    }
    void operator()(const LootCondition& c) {
        ++work;
        if (c.kind == LootCondition::kNamed) out.emplace_back(LootRegistry::kPredicate, c.name);
        for (const LootCondition& t : c.terms) (*this)(t);
        (*this)(c.number), (*this)(c.range);
        for (const auto& [objective, range] : c.scores) (*this)(range);
    }
    void operator()(const SlotSource& s) {
        ++work;
        if (s.kind == SlotSource::kNamed) out.emplace_back(LootRegistry::kSlotSource, s.name);
        for (const SlotSource& t : s.terms) (*this)(t);
    }
    void operator()(const ItemModifier& f) {
        work += 1 + f.weight;
        if (f.kind == ItemModifier::kNamed) out.emplace_back(LootRegistry::kModifier, f.name);
        for (const LootCondition& c : f.condition) (*this)(c);
        for (const ItemModifier& t : f.terms) (*this)(t);
        (*this)(f.number);
        for (const LootNumber& n : f.bounds) (*this)(n);
        for (const auto& [id, n] : f.each) (*this)(n);
        for (const ItemModifier::Listed& l : f.list)
            for (const LootNumber& n : l.numbers) (*this)(n);
        for (const ItemModifier::Attribute& a : f.attributes) (*this)(a.amount);
        for (const LootEntry& e : f.entries) (*this)(e);
    }
    void operator()(const LootEntry& e) {
        ++work;
        for (const LootCondition& c : e.condition) (*this)(c);
        for (const ItemModifier& f : e.modifier) (*this)(f);
        for (const LootTable& t : e.tables) (*this)(t);
        for (const SlotSource& s : e.slots) (*this)(s);
        for (const LootEntry& c : e.children) (*this)(c);
    }
    void operator()(const LootTable& t) {
        ++work;
        if (!t.name.empty()) out.emplace_back(LootRegistry::kTable, t.name);
        for (const LootPool& p : t.pools) {
            for (const LootEntry& e : p.entries) (*this)(e);
            for (const LootCondition& c : p.condition) (*this)(c);
            for (const ItemModifier& f : p.modifier) (*this)(f);
            (*this)(p.rolls), (*this)(p.bonus_rolls);
        }
        for (const ItemModifier& f : t.modifier) (*this)(f);
    }
};

}  // namespace

bool loot_problems(const packs::Library& packs, std::vector<std::string>& out) {
    // Each name once, those it names before it - on a stack of its own: a pack may have a quarter of a million files, each of
    // which names the next. What one costs is what it does and what all it names cost, as often as it names them: it is that
    // which a few small files make as large as they like.
    struct One {
        enum : u8 { kNew, kOpen, kDone } state = kNew;
        i64 cost = 0;
    };
    struct Step {
        const LootName* name;
        One* one;
        std::vector<LootName> names;
        usize next = 0;
    };
    constexpr i64 kTooMuch = i64{1} << 40;  // (as good as any more: a sum of two stays a number)
    std::map<LootName, One> seen;
    std::vector<Step> stack;
    bool fatal = false;
    const auto say = [&](const LootName& of, const std::string& what) {
        fatal = true;
        out.push_back(of.second + " (" + std::string(loot_registry_name(of.first)) + "): " + what);
    };
    // What the one of that name names; false: there is none.
    const auto of = [&](const LootName& n, NamesIn& add) {
        const auto all = [&](const auto* what) {
            if (what) add(*what);
            return what != nullptr;
        };
        switch (n.first) {
            case LootRegistry::kTable: return all(named_loot_table(&packs, n.second));
            case LootRegistry::kPredicate: return all(named_condition(&packs, n.second));
            case LootRegistry::kModifier: return all(named_modifier(&packs, n.second));
            case LootRegistry::kSlotSource: return all(named_slot_source(&packs, n.second));
            case LootRegistry::kInt: return all(named_number(&packs, n.second, true));
            default: return all(named_number(&packs, n.second, false));
        }
    };
    const auto open = [&](const LootName& asked) {
        const auto [at, fresh] = seen.try_emplace(asked);
        One& one = at->second;
        const LootName* const from = stack.empty() ? nullptr : stack.back().name;
        if (one.state == One::kOpen) return say(*from, "it comes back to itself by " + asked.second);
        if (one.state == One::kDone) return;
        Step step{&at->first, &one, {}, 0};
        NamesIn add{step.names};
        if (!of(asked, add)) {
            one.state = One::kDone;
            if (from) say(*from, "there is no " + asked.second + " in " + std::string(loot_registry_name(asked.first)));
            return;
        }
        one.state = One::kOpen, one.cost = add.work;
        stack.push_back(std::move(step));
    };
    const auto walk = [&](const LootName& from) {
        open(from);
        while (!stack.empty()) {
            if (stack.back().next < stack.back().names.size()) {
                const LootName name = stack.back().names[stack.back().next];
                const auto at = seen.find(name);
                if (at == seen.end() || at->second.state != One::kDone) {  // (else come back to when it is known what it costs)
                    const usize deep = stack.size();
                    open(name);
                    if (stack.size() > deep) continue;
                }
                Step& top = stack.back();
                top.one->cost = std::min(top.one->cost + seen[name].cost, kTooMuch);
                ++top.next;
                continue;
            }
            const Step done = std::move(stack.back());
            stack.pop_back();
            done.one->state = One::kDone;
            if (done.one->cost > kWorkOfALine) {
                say(*done.name, "it names so much, each of which names more, that no line could come to its end (" +
                                    std::to_string(done.one->cost) + " of " + std::to_string(kWorkOfALine) + " at the most)");
                done.one->cost = 0;  // (said once: of what names this one it is not said again)
            }
        }
    };
    const auto each = [&](const auto& all, LootRegistry which) {
        for (const auto& e : all) walk({which, e.id});
    };
    each(packs.loot_tables, LootRegistry::kTable), each(packs.predicates, LootRegistry::kPredicate);
    each(packs.modifiers, LootRegistry::kModifier), each(packs.slot_sources, LootRegistry::kSlotSource);
    each(packs.int_providers, LootRegistry::kInt), each(packs.float_providers, LootRegistry::kFloat);
    return !fatal;
}

}  // namespace server
