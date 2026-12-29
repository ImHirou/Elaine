// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/items/jar_loot.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <limits>
#include <map>
#include <memory>
#include <unordered_set>

#include "item/codec.hpp"
#include "item/components.hpp"
#include "item/food.hpp"
#include "item/patched.hpp"
#include "nbt/snbt.hpp"
#include "proto/gen/current.hpp"
#include "server/items/loot_table.hpp"
#include "server/items/loot_validation.hpp"
#include "server/packs/allowance.hpp"
#include "server/packs/json.hpp"
#include "server/packs/library.hpp"
#include "server/packs/own.hpp"

#include PROTO_GEN_LOOT_DATA_HPP

namespace server {

namespace data = proto::gen::loot_data;

namespace {

// Those of one registry the jar has: what stands in the file of each, and what it was read as.
struct Jar {
    struct One {
        std::string_view name, text;  // JSON
        mutable std::atomic<const void*> read{nullptr};
        mutable std::atomic<bool> unread{false};  // it was tried, and is not read here
        One(std::string_view of, std::string_view json) : name(of), text(json) {}
        One(One&& o) noexcept : name(o.name), text(o.text) {}
    };
    packs::OwnFiles files;
    std::vector<One> all;  // sorted by name

    const One* named(std::string_view id) const {
        const auto at = std::lower_bound(all.begin(), all.end(), id, [](const One& o, std::string_view n) { return o.name < n; });
        return at != all.end() && at->name == id ? &*at : nullptr;
    }
};
// (Of item modifiers and slot sources the jar has none: OwnPack.HasNoLootOfTheOthers looks.)
enum Kind : u32 { kTables, kPredicates, kInts, kFloats, kKinds };
constexpr LootRegistry kRegistries[kKinds] = {LootRegistry::kTable, LootRegistry::kPredicate, LootRegistry::kInt,
                                              LootRegistry::kFloat};

// Unpacked when somebody first asks for one of them, all four: two milliseconds.
const Jar& jar(Kind kind) {
    // (Never taken down: what has been read of it - read_once - stays for good, and hangs in it.)
    static const std::vector<Jar>& jars = *new const std::vector<Jar>([] {
        packs::OwnPack own;
        std::vector<Jar> made(kKinds);
        for (u32 k = 0; k < kKinds; ++k) {
            Jar& j = made[k];
            j.files = own.take(own.kind_of(loot_folder(kRegistries[k])));
            j.all.reserve(j.files.all.size());
            for (const packs::OwnFiles::One& f : j.files.all) j.all.emplace_back(f.name, f.text);
        }
        if (made[kTables].all.size() != data::kTables) std::abort();  // generated data is corrupt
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
    packs::Json json;
    base::ByteBuf tag;
    nbt::Doc doc;
    std::string why;
    auto made = std::make_unique<T>();
    if (!json.parse(one->text, why) || !packs::to_tag(json.root(), tag, why) ||
        doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
        !read(doc.root(), *made, why)) {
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

// The jar's of that registry; null: it has none of those.
const Jar* jar_of(LootRegistry which) {
    for (u32 k = 0; k < kKinds; ++k)
        if (kRegistries[k] == which) return &jar(static_cast<Kind>(k));
    return nullptr;
}

// fn(what the packs have of a registry), of whichever of the six it is.
template <class F>
decltype(auto) with(const packs::Loot& loot, LootRegistry which, F&& fn) {
    switch (which) {
        case LootRegistry::kTable: return fn(loot.tables);
        case LootRegistry::kPredicate: return fn(loot.predicates);
        case LootRegistry::kModifier: return fn(loot.modifiers);
        case LootRegistry::kSlotSource: return fn(loot.slot_sources);
        case LootRegistry::kInt: return fn(loot.ints);
        default: return fn(loot.floats);
    }
}
const packs::Loot& loot_of(const packs::Library* packs) { return packs ? *packs->loot : *packs::Loot::none(); }

// What is called that: what a pack says, or - where the packs leave it to the jar - what `jars` gives. Null: there is none.
template <class T, class Jars>
const T* named(const packs::Loot::Registry<T>& of, std::string_view id, const Jars& jars) {
    if (UNLIKELY(of.touched)) {
        const packs::Entry<T>* const at = of.find(id);
        if (!at) return nullptr;
        if (at->what) return at->what.get();
    }
    return jars();
}
template <class T>
const T* nothing() {
    return nullptr;
}

}  // namespace

const LootTable* named_loot_table(const packs::Library* packs, std::string_view id) {
    return named(loot_of(packs).tables, id, [&] { return read_table(jar(kTables).named(id)); });
}
const LootTable& drawn_loot_table(const packs::Library* packs, std::string_view id) {
    static const LootTable kEmpty;
    const LootTable* const its = named_loot_table(packs, id);
    return its ? *its : kEmpty;
}
const LootCondition* named_condition(const packs::Library* packs, std::string_view id) {
    return named(loot_of(packs).predicates, id, [&] {
        return read_once<LootCondition>(jar(kPredicates).named(id), [](nbt::Tag t, LootCondition& out, std::string& why) {
            return read_loot_condition(t, out, why);
        });
    });
}
const ItemModifier* named_modifier(const packs::Library* packs, std::string_view id) {
    return named(loot_of(packs).modifiers, id, &nothing<ItemModifier>);
}
const SlotSource* named_slot_source(const packs::Library* packs, std::string_view id) {
    return named(loot_of(packs).slot_sources, id, &nothing<SlotSource>);
}
const LootNumber* named_number(const packs::Library* packs, std::string_view id, bool whole) {
    return named(whole ? loot_of(packs).ints : loot_of(packs).floats, id, [&] {
        return read_once<LootNumber>(
            jar(whole ? kInts : kFloats).named(id),
            [whole](nbt::Tag t, LootNumber& out, std::string& why) { return read_loot_number(t, whole, out, why); });
    });
}

std::string_view loot_registry_name(LootRegistry which) {
    static constexpr std::string_view kNames[] = {"minecraft:loot_table",           "minecraft:predicate",
                                                  "minecraft:item_modifier",        "minecraft:slot_source",
                                                  "minecraft:context_int_provider", "minecraft:context_float_provider"};
    return kNames[static_cast<u32>(which)];
}
std::string_view loot_folder(LootRegistry which) {
    return loot_registry_name(which).substr(std::string_view("minecraft:").size());
}

const packs::NamedTags* loot_tags(const LootReading& r, LootRegistry of) {
    const packs::Loot* const its = r.made ? r.made : r.known ? r.known->loot.get() : nullptr;
    return its ? &its->tags[static_cast<usize>(of)] : nullptr;
}
bool open_tag(LootReading& r, const packs::NamedTags* tags, std::string_view registry, nbt::Tag name, nbt::Doc& out) {
    // What one of the entries is once it is read, at the most: they are kept, as many times as the tag is named.
    constexpr u64 kKept =
        std::max({sizeof(LootTable), sizeof(LootCondition), sizeof(ItemModifier), sizeof(SlotSource), sizeof(LootNumber)}) + 32;
    std::string id = nbt::to_utf8(name.str().substr(1));
    if (id.find(':') == std::string::npos) id.insert(0, "minecraft:");
    const packs::NamedTags::One* const tag = tags ? tags->find(id) : nullptr;
    if (!tag) return r.no_such(registry, id, true, "Unknown tag '#" + id + "' of " + std::string(registry));
    r.of_tags += tag->count;
    if (tag->count > LootReading::kMostOfTags || r.of_tags > LootReading::kMostOfTags)
        return r.no("The tags it names hold more than " + std::to_string(LootReading::kMostOfTags) + " in all");
    if (r.may && !r.may->keep(kKept * tag->count)) return r.no(r.may->why());
    return out.parse(tag->entries, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone || r.no("A tag is not read");
}

bool loot_name_there(const packs::Library* packs, LootRegistry which, std::string_view id) {
    return with(loot_of(packs), which, [&](const auto& of) {
        if (UNLIKELY(of.touched)) return of.find(id) != nullptr;
        const Jar* const jars = jar_of(which);
        return jars && jars->named(id);
    });
}

void each_loot_name(const packs::Library* packs, LootRegistry which, const std::function<void(std::string_view)>& fn) {
    with(loot_of(packs), which, [&](const auto& of) {
        for (const auto& e : of.all) fn(e.id);
        if (of.touched) return;
        if (const Jar* const jars = jar_of(which))
            for (const Jar::One& o : jars->all) fn(o.name);
    });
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

// Of the names the jar has in a registry, fn(what it has there, by its place) for each that is another with these packs, or gone.
template <class F>
void each_changed(const packs::Loot& loot, Kind kind, F&& fn) {
    with(loot, kRegistries[kind], [&](const auto& of) {
        if (!of.touched) return;
        const Jar& jars = jar(kind);
        for (u32 i = 0; i < jars.all.size(); ++i) {
            const auto* const at = of.find(jars.all[i].name);
            if (!at || at->what) fn(jars.all[i], i, at == nullptr);
        }
    });
}

}  // namespace

// (A file of the jar's ends no string without its quote.)
std::string_view says_one(std::string_view json, const LootNames& names) {
    for (usize at = 0; (at = json.find('"', at)) != std::string_view::npos;) {
        usize end = ++at;
        while (json[end] != '"') end += json[end] == '\\' ? 2 : 1;
        if (const auto name = names.find(json.substr(at, end - at)); name != names.end()) return *name;
        at = end + 1;
    }
    return {};
}

namespace {

// The conditions and numbers of the jar's that say something else with these packs, or are gone, or name one that is.
LootNames conditions_and_numbers_changed_by(const packs::Loot& loot) {
    LootNames names;
    constexpr Kind kOnes[] = {kPredicates, kInts, kFloats};
    for (const Kind kind : kOnes) each_changed(loot, kind, [&](const Jar::One& o, u32, bool) { names.insert(o.name); });
    for (bool more = !names.empty(); more;) {
        more = false;
        for (const Kind kind : kOnes)
            for (const Jar::One& o : jar(kind).all)
                if (!names.contains(o.name) && !says_one(o.text, names).empty()) more = true, names.insert(o.name);
    }
    return names;
}

}  // namespace

u8 own_numbers_changed_by(const packs::Loot& loot) {
    const LootNames names = conditions_and_numbers_changed_by(loot);
    if (names.empty()) return 0;
    // (What each of them says is one number, or two.)
    constexpr struct {
        u32 component;
        item::OwnNumbers of;
        u32 numbers;
    } kSaying[] = {{proto::gen::component::kCookingFuel, item::kFuelNumbers, 2},
                   {proto::gen::component::kBrewingFuel, item::kBrewingNumbers, 2},
                   {proto::gen::component::kCompostable, item::kCompostNumbers, 1}};
    u8 out = 0;
    for (u32 item = 1; item < world::item_count(); ++item)
        for (const auto& says : kSaying) {
            if (out & says.of) continue;
            const item::Patches::Found its = item::effective(item::ItemStack(item, 1), says.component);
            if (its.state != item::Patches::State::kSet) continue;
            proto::Reader in(its.value);
            for (u32 n = 0; n < says.numbers; ++n)
                if (names.contains(item::read_resolvable(in).name)) out |= says.of;
        }
    return out;
}

std::vector<bool> tables_changed_by(const packs::Loot& loot) {
    // The names that say something else now; and then those of the tables that name one of these, and so on until there are no
    // more.
    LootNames names = conditions_and_numbers_changed_by(loot);
    std::vector<bool> changed(jar_table_count());
    each_changed(loot, kTables, [&](const Jar::One& o, u32 i, bool) { changed[i] = true, names.insert(o.name); });
    if (names.empty()) return {};
    // (A table says its own name too, as its random sequence.)
    const Jar& tables = jar(kTables);
    for (bool more = true; more;) {
        more = false;
        for (u32 t = 0; t < tables.all.size(); ++t)
            if (!changed[t] && !says_one(tables.all[t].text, names).empty())
                more = changed[t] = true, names.insert(tables.all[t].name);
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
        work += n.kind != LootNumber::kConstant;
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
    const packs::Loot& loot = *packs.loot;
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
    constexpr usize kMostSaid = 64;         // tables that ask for what they have not: no more are looked for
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
    for (const LootRegistry which : {LootRegistry::kTable, LootRegistry::kPredicate, LootRegistry::kModifier,
                                     LootRegistry::kSlotSource, LootRegistry::kInt, LootRegistry::kFloat})
        with(loot, which, [&](const auto& there) {
            for (const auto& e : there.all)
                if (e.what) walk({which, e.id});
        });
    // Each table against the keys that its type gives (LootDataType.TABLE: LootTable.getParamSet; what is of the other registries
    // is let ask for anything: ALL_PARAMS): a pack's, and those of the jar's that lean on something a pack has another of. (Of
    // what goes round in a circle this is not asked: it is refused already.)
    if (!fatal) {
        std::map<std::string, LootValidation> of_type;
        usize wrong = 0;
        const auto look = [&](std::string_view id, const LootTable& table) {
            const u32 allowed = loot_key::allowed(plain_loot_name(table.type));
            if (allowed == ~0u || wrong >= kMostSaid) return;  // (of no type, or of none that there is: ALL_PARAMS)
            const auto at = of_type.try_emplace(table.type, allowed, &packs, std::numeric_limits<i64>::max()).first;
            at->second(table);
            if (at->second.good()) return;
            say({LootRegistry::kTable, std::string(id)}, at->second.why());
            of_type.erase(at), ++wrong;  // (another begins anew: what was wrong for this one is for whoever names it, too)
        };
        for (const auto& e : loot.tables.all)
            if (e.what) look(e.id, *e.what);
        for (u32 i = 0; i < loot.tables_changed.size(); ++i) {
            const std::string_view name = jar_table_name(i);
            const auto* const at = loot.tables.find(name);
            if (!loot.tables_changed[i] || (loot.tables.touched && (!at || at->what))) continue;
            if (const LootTable* const table = jar_table(i)) look(name, *table);
        }
    }
    // What a filter has taken away of the jar's is named by others of the jar's still: a name that nothing is bound to is no
    // registry ("Unbound values in registry": MappedRegistry.freeze). Each that a pack has another of, or that is gone itself, is
    // not asked.
    LootNames gone;
    for (u32 k = 0; k < kKinds; ++k)
        each_changed(loot, static_cast<Kind>(k), [&](const Jar::One& o, u32, bool is_gone) {
            if (is_gone) gone.insert(o.name);
        });
    if (gone.empty()) return !fatal;
    for (u32 k = 0; k < kKinds; ++k)
        with(loot, kRegistries[k], [&](const auto& there) {
            for (const Jar::One& o : jar(static_cast<Kind>(k)).all) {
                if (const auto* const at = there.find(o.name); there.touched && (!at || at->what)) continue;
                const std::string_view name = says_one(o.text, gone);
                if (name.empty() || name == o.name) continue;
                fatal = true;
                out.push_back(std::string(o.name) + " (" + std::string(loot_registry_name(kRegistries[k])) + "): there is no " +
                              std::string(name) + " any more, which a pack's filter takes away");
            }
        });
    return !fatal;
}

}  // namespace server
