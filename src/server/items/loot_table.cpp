// SPDX-License-Identifier: GPL-3.0-or-later
// Loot tables that are read while the server runs, and run (server/items/loot_table.hpp). From the 26.3 jar:
//   LootTable (getRandomItemsRaw, createStackSplitter, fill), LootPool (addRandomItem, addRandomItems), LootPoolEntries and each
//   of its kinds: LootPoolEntryContainer.expand and adjustOutput, UniformContainerBase, SingleEntryContainerBase,
//   ExpandableContainerBase, AlternativesEntry, SequentialEntry, EntryGroup, LootItem, TagEntry, NestedLootTable, DynamicLoot,
//   SlotLoot, EmptyLootItem; LootItemFunction.decorate.
//
// Every draw is made where vanilla makes it: a pool's condition, its rolls, then for each of those what its entries' conditions
// draw, the one that is chosen, and what the functions of it, of what it stands in, of the pool and of the table draw as they
// shape the stack, one stack after the other.
#include "server/items/loot_table.hpp"

#include <algorithm>
#include <cmath>

#include "nbt/snbt.hpp"
#include "proto/entity_codec.hpp"
#include "server/items/jar_loot.hpp"

namespace server {

using item::ItemStack;

// ---------------------------------------------------------------------------- read

namespace {

using Entry = LootEntry;

bool read_shaping(LootReading& r, nbt::Tag tag, std::vector<LootCondition>& condition, std::vector<ItemModifier>& modifier) {
    const nbt::Tag when = tag.get("condition"), how = tag.get("modifier");
    return (!when || read_condition(r, when, condition.emplace_back())) &&
           (!how || read_item_modifier(r, how, modifier.emplace_back()));
}

bool read_whole(LootReading& r, nbt::Tag in, std::string_view key, i32 or_else, i32& out) {
    const nbt::Tag tag = in.get(key);
    out = or_else;
    if (!tag) return true;
    if (!tag.numeric()) return r.no("Not a number: " + std::string(key));
    out = tag.as_int();
    return true;
}

bool read_pool(LootReading& r, nbt::Tag tag, LootPool& out) {
    if (tag.type != nbt::kCompound) return r.no("Not a pool");
    const nbt::Tag entries = tag.get("entries"), bonus = tag.get("bonus_rolls");
    if (!entries.collection()) return r.missing("entries");
    for (const nbt::Tag t : entries.elements())
        if (!read_loot_entry(r, t, out.entries.emplace_back())) return false;
    out.bonus_rolls.whole = false;
    return read_shaping(r, tag, out.condition, out.modifier) && read_number(r, tag, "rolls", true, out.rolls) &&
           (!bonus || read_number(r, bonus, false, out.bonus_rolls));
}

}  // namespace

bool read_loot_entry(LootReading& r, nbt::Tag tag, LootEntry& out) {
    const LootReading::Deeper deeper(r);
    if (!deeper) return false;
    if (tag.type != nbt::kCompound) return r.no("Not an entry of a pool");
    if (!tag.get("type")) return r.missing("type");
    const std::string full = loot_name(tag.get("type"));
    const std::string_view type = plain_loot_name(full);
    if (type == "alternatives" || type == "sequence" || type == "group") {
        out.kind = type == "alternatives" ? Entry::kAlternatives : type == "sequence" ? Entry::kSequence : Entry::kGroup;
        const nbt::Tag children = tag.get("children");
        if (children && !children.collection()) return r.no("Not a list of entries: children");
        if (children)
            for (const nbt::Tag t : children.elements())
                if (!read_loot_entry(r, t, out.children.emplace_back())) return false;
        return read_shaping(r, tag, out.condition, out.modifier);
    }
    if (type == "empty") {
        out.kind = Entry::kEmpty;
    } else if (type == "item") {
        out.kind = Entry::kItem;
        u32 item;
        if (!read_entry(r, tag, "name", "minecraft:item", item)) return false;
        if (item == 0) return r.no("Item must not be minecraft:air");  // Item.CODEC
        out.items.push_back(static_cast<u16>(item));
    } else if (type == "tag") {
        out.kind = Entry::kTag;
        if (!tag.get("items")) return r.missing("items");
        if (!read_entries(r, tag.get("items"), "minecraft:item", proto::Tags::Use::kWalked, out.items) ||
            !read_flag(r, tag, "expand", false, out.expand))
            return false;
    } else if (type == "loot_table") {
        out.kind = Entry::kLootTable;
        const nbt::Tag value = tag.get("value");
        if (!value) return r.missing("value");
        if (!each_of_set(r, value, LootRegistry::kTable,
                         [&](nbt::Tag t) { return read_loot_table(r, t, out.tables.emplace_back()); }) ||
            !read_flag(r, tag, "expand", false, out.expand))
            return false;
    } else if (type == "dynamic") {
        out.kind = Entry::kDynamic;
        out.name = loot_name(tag.get("name"));
        if (out.name.empty()) return r.missing("name");
    } else if (type == "slots") {
        out.kind = Entry::kSlots;
        const nbt::Tag source = tag.get("slot_source");
        if (!source) return r.missing("slot_source");
        if (!read_slot_source(r, source, out.slots.emplace_back())) return false;
    } else {
        return r.no("Unknown type of entry '" + full + "'");
    }
    return read_whole(r, tag, "weight", 1, out.weight) && read_whole(r, tag, "quality", 0, out.quality) &&
           read_shaping(r, tag, out.condition, out.modifier);
}

bool read_loot_table(LootReading& r, nbt::Tag tag, LootTable& out) {
    const LootReading::Deeper deeper(r);
    if (!deeper) return false;
    if (tag.type == nbt::kString) {
        out.name = loot_name(tag);
        if (out.name.empty()) return r.no("Not a loot table");
        return !r.known || loot_name_there(r.known, LootRegistry::kTable, out.name) ||
               r.no("Unknown loot table '" + out.name + "'");
    }
    if (tag.type != nbt::kCompound) return r.no("Not a loot table");
    // ("lenientOptionalFieldOf": one that is none of LootContextParamSets is as good as none)
    out.type = loot_name(tag.get("type"));
    if (const nbt::Tag sequence = tag.get("random_sequence")) {
        out.random_sequence = loot_name(sequence);
        if (out.random_sequence.empty()) return r.no("Not an identifier: random_sequence");
    }
    if (const nbt::Tag pools = tag.get("pools")) {
        if (!pools.collection()) return r.no("Not a list of pools");
        for (const nbt::Tag t : pools.elements())
            if (!read_pool(r, t, out.pools.emplace_back())) return false;
    }
    const nbt::Tag how = tag.get("modifier");
    return !how || read_item_modifier(r, how, out.modifier.emplace_back());
}

bool read_loot_table(nbt::Tag tag, LootTable& out, std::string& why) {
    LootReading r{nullptr, why};
    return tag.type == nbt::kString ? r.no("Not a loot table") : read_loot_table(r, tag, out);
}
bool read_loot_condition(nbt::Tag tag, LootCondition& out, std::string& why) {
    LootReading r{nullptr, why};
    return tag.type == nbt::kString ? r.no("Not a condition") : read_condition(r, tag, out);
}
bool read_loot_number(nbt::Tag tag, bool whole, LootNumber& out, std::string& why) {
    LootReading r{nullptr, why};
    return tag.type == nbt::kString ? r.no("Not a number") : read_number(r, tag, whole, out);
}

// ---------------------------------------------------------------------------- run

namespace {

// A Consumer<ItemStack>, decorated: the functions a stack goes through once it is made, the nearest first.
struct Sink {
    const ItemModifier* how;  // null: none
    const Sink* next;
};

struct Run {
    LootContext& ctx;
    std::vector<ItemStack>& out;

    void accept(LootStack w, const Sink* sink) {
        for (; sink; sink = sink->next)
            if (sink->how) apply_modifier(*sink->how, w, ctx);
        if (ctx.spent()) return;  // (what it has not gone through all of is none)
        // createStackSplitter: "if (result.getCount() < result.getMaxStackSize()) output.accept(result)", else as many stacks as
        // it takes.
        if (!ctx.pay()) return;
        if (w.empty()) return put({});
        const i32 most = static_cast<i32>(w.one.max_stack());
        for (i32 left = w.count; left > 0 && ctx.pay(); left -= most)
            put(w.one.with_count(static_cast<u32>(std::min(left, most))));
    }
    void put(ItemStack s) {
        if (out.size() >= kMostStacks) {
            ctx.stop();
            return;
        }
        out.push_back(std::move(s));
    }

    // What LootPoolEntryContainer.expand hands on: a LootPoolEntry - one of a container's, by `which` where each of what it has
    // is an entry by itself (kAll: all of them are this one).
    static constexpr usize kAll = ~usize{0};
    struct Expanded {
        const Entry* of;
        usize which;
        std::vector<const ItemModifier*> through;  // the functions of it, and of all it stands in: the nearest first
    };
    // LootPoolEntryContainer.expand. `each(Expanded)` is called as it is come to, between the conditions of the entries.
    template <class Each>
    bool expand(const Entry& e, std::vector<const ItemModifier*>& around, const Each& each) {
        if (!ctx.pay() || (!e.condition.empty() && !holds(e.condition[0], ctx))) return false;
        const usize depth = around.size();
        if (!e.modifier.empty()) around.push_back(&e.modifier[0]);
        const auto hand = [&](usize which) {
            if (ctx.pay(1 + static_cast<i64>(around.size()))) each(Expanded{&e, which, {around.rbegin(), around.rend()}});
        };
        bool any = true;
        switch (e.kind) {
            case Entry::kAlternatives:
                any = std::any_of(e.children.begin(), e.children.end(), [&](const Entry& c) { return expand(c, around, each); });
                break;
            case Entry::kSequence:
                any = std::all_of(e.children.begin(), e.children.end(), [&](const Entry& c) { return expand(c, around, each); });
                break;
            case Entry::kGroup:
                for (const Entry& c : e.children) expand(c, around, each);
                break;
            default:
                if (!e.expand) {
                    hand(kAll);
                } else {
                    for (usize i = 0, n = e.kind == Entry::kTag ? e.items.size() : e.tables.size(); i < n && !ctx.spent(); ++i)
                        hand(i);
                }
                break;
        }
        around.resize(depth);
        return any;
    }

    // LootPoolEntry.createItemStack
    void create(const Expanded& x, const Sink* sink) {
        std::vector<Sink> chain(x.through.size());
        for (usize i = 0; i < chain.size(); ++i) chain[i] = {x.through[i], i + 1 < chain.size() ? &chain[i + 1] : sink};
        if (!chain.empty()) sink = chain.data();
        const Entry& e = *x.of;
        const auto each = [&](const auto& all, auto&& make) {
            for (usize i = x.which == kAll ? 0 : x.which, n = x.which == kAll ? all.size() : x.which + 1; i < n && !ctx.spent();
                 ++i)
                make(all[i]);
        };
        switch (e.kind) {
            case Entry::kItem:
            case Entry::kTag: each(e.items, [&](u16 item) { accept(LootStack(ItemStack(item, item ? 1 : 0)), sink); }); break;
            case Entry::kLootTable: each(e.tables, [&](const LootTable& t) { table(t, sink); }); break;
            case Entry::kDynamic: {
                std::vector<ItemStack> made;
                if (ctx.dynamic) ctx.dynamic(ctx.dynamic_user, e.name, made);
                for (const ItemStack& s : made) accept(LootStack(s), sink);
                break;
            }
            case Entry::kSlots: {
                std::vector<ItemStack> lie;
                copies(e.slots[0], lie);
                for (const ItemStack& s : lie)
                    if (!s.empty()) accept(LootStack(s), sink);
                break;
            }
            default: break;  // (kEmpty)
        }
    }

    void copies(const SlotSource& source, std::vector<ItemStack>& lie) {
        std::unique_ptr<SlotHolder> held[kLootTargets + 1];
        SlotOwners owners;
        owners.packs = ctx.level.packs(), owners.work = ctx.level.work;
        if (!ctx.pay(8)) return;  // (those who have slots, each made to be asked)
        owners.container = ctx.container;
        for (u32 t = 0; t < kLootTargets; ++t)
            if (ctx.who[t] != LootLevel::kNobody) owners.target[t] = (held[t] = ctx.level.slots(ctx.who[t])).get();
        owners.self = owners.target[0];
        if (ctx.has_entity) owners.block = (held[kLootTargets] = ctx.level.block_slots(ctx.block)).get();
        SlotCollection(source, owners).copies(lie);
    }

    // LootPool.addRandomItem
    void roll(const LootPool& pool, const Sink* sink) {
        std::vector<Expanded> valid;
        std::vector<i32> weights;
        i64 total = 0;
        std::vector<const ItemModifier*> around;
        for (const Entry& e : pool.entries)
            expand(e, around, [&](Expanded&& x) {
                // UniformContainerBase.EntryBase.getWeight
                const float heavy = static_cast<float>(x.of->weight) + static_cast<float>(x.of->quality) * ctx.luck;
                const i32 weight = std::max(proto::floor_int(static_cast<double>(heavy)), 0);
                if (weight <= 0) return;
                valid.push_back(std::move(x));
                weights.push_back(weight);
                total += weight;
            });
        if (total == 0 || valid.empty()) return;
        if (valid.size() == 1) return create(valid[0], sink);
        if (total > INT32_MAX) {  // ("random.nextInt(totalWeight)" of what is no int more: an exception)
            ctx.stop();
            return;
        }
        i32 index = ctx.next_int(static_cast<i32>(total));
        for (usize i = 0; i < valid.size(); ++i)
            if ((index -= weights[i]) < 0) return create(valid[i], sink);
    }

    // LootTable.getRandomItemsRaw(context, output)
    void table(const LootTable& asked, const Sink* sink) {
        const LootTable* t = &asked;
        if (!t->name.empty())
            t = ctx.names < LootContext::kMostNames && ctx.pay(cost::kName) ? named_loot_table(ctx.level.packs(), t->name)
                                                                            : nullptr;
        // ("Detected infinite loop in loot tables")
        if (!t || std::find(ctx.visited.begin(), ctx.visited.end(), t) != ctx.visited.end()) return;
        ctx.visited.push_back(t);
        ++ctx.names;
        const Sink of_table{t->modifier.empty() ? nullptr : &t->modifier[0], sink};
        for (const LootPool& pool : t->pools) {
            if (!ctx.pay()) break;
            if (!pool.condition.empty() && !holds(pool.condition[0], ctx)) continue;  // LootPool.addRandomItems
            const Sink of_pool{pool.modifier.empty() ? nullptr : &pool.modifier[0], &of_table};
            const i32 rolls = int_of(pool.rolls, ctx);
            const i32 count = java_add(rolls, proto::floor_int(static_cast<double>(float_of(pool.bonus_rolls, ctx) * ctx.luck)));
            for (i32 i = 0; i < count && ctx.pay(3); ++i) roll(pool, &of_pool);
        }
        --ctx.names;
        ctx.visited.pop_back();
    }
};

}  // namespace

void random_items(const LootTable& table, LootContext& ctx, std::vector<ItemStack>& out) { Run{ctx, out}.table(table, nullptr); }

void items_of(const std::vector<LootEntry>& entries, LootContext& ctx, std::vector<ItemStack>& out) {
    Run run{ctx, out};
    std::vector<const ItemModifier*> around;
    for (const LootEntry& e : entries) run.expand(e, around, [&](Run::Expanded&& x) { run.create(x, nullptr); });
}

void fill_from(const LootTable& table, LootContext& ctx, ItemStack* slots, u32 n) {
    std::vector<ItemStack> stacks;
    random_items(table, ctx, stacks);
    std::erase_if(stacks, [](const ItemStack& s) { return s.empty(); });  // (shuffleAndSplitItems takes them out first)
    loot::spread(std::move(stacks), ctx.draws, ctx.next_bool, slots, n);
}

}  // namespace server
