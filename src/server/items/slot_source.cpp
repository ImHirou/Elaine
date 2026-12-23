// SPDX-License-Identifier: GPL-3.0-or-later
// Slot sources, carried out (server/items/slot_source.hpp). From the 26.3 jar:
//   SlotSources, RangeSlotSource, GroupSlotSource, FilteredSlotSource, LimitSlotSource, ContentsSlotSource, EmptySlotSource;
//   SlotCollection and its kinds, SlotSelector (FilteringSelector, TrackingSelector), ArrayItemProvider, FallbackItemProvider;
//   ContainerComponentManipulator.ComponentSlotCollection, SimpleMutableContainer, GrowableMutableContainer and the Mutable of
//   ItemContainerContents, BundleContents, ChargedProjectiles.
#include "server/items/slot_source.hpp"

#include <algorithm>

#include "item/bundle.hpp"
#include "item/codec.hpp"
#include "item/food.hpp"
#include "nbt/snbt.hpp"

namespace server {

using item::ItemStack;
namespace component = item::component;

// ---------------------------------------------------------------------------- read

namespace {

bool no(std::string& why, std::string text) {
    why = std::move(text);
    return false;
}
std::string string_of(nbt::Tag tag) { return tag.type == nbt::kString ? nbt::to_utf8(tag.str()) : std::string(); }

}  // namespace

SlotSource SlotSource::named(const item::SlotRange& range) {
    SlotSource s;
    s.kind = kRange;
    s.slots = range.slots;
    return s;
}

bool SlotSource::asks_who_runs_it() const {
    return (kind == kRange && of == kThis) ||
           std::any_of(terms.begin(), terms.end(), [](const SlotSource& t) { return t.asks_who_runs_it(); });
}

namespace {
bool typed_source(nbt::Tag tag, SlotSource& out, std::string& why);
}

bool read_slot_source(nbt::Tag tag, SlotSource& out, std::string& why) {
    if (tag.type != nbt::kList) return typed_source(tag, out, why);
    out.kind = SlotSource::kGroup;  // GroupSlotSource.INLINE_CODEC
    for (const nbt::Tag t : tag.elements())
        if (!typed_source(t, out.terms.emplace_back(), why)) return false;
    return true;
}

namespace {

// SlotSources.TYPED_CODEC: what a list of them holds - itself no list.
bool typed_source(nbt::Tag tag, SlotSource& out, std::string& why) {
    if (tag.type == nbt::kString)
        return no(why, "Unknown slot source '" + string_of(tag) + "'");  // (a data pack's: there is none)
    if (tag.type != nbt::kCompound) return no(why, "Not a slot source");
    std::string type = string_of(tag.get("type"));
    if (type.starts_with("minecraft:")) type.erase(0, 10);
    const auto inner = [&] {  // TransformedSlotSource.commonFields
        const nbt::Tag of = tag.get("slot_source");
        return of ? read_slot_source(of, out.terms.emplace_back(), why) : no(why, "No key slot_source");
    };
    if (type == "empty") return true;
    if (type == "group") {
        const nbt::Tag terms = tag.get("terms");
        if (!terms) return no(why, "No key terms");
        if (terms.type == nbt::kList) return read_slot_source(terms, out, why);
        out.kind = SlotSource::kGroup;
        return typed_source(terms, out.terms.emplace_back(), why);
    }
    if (type == "slot_range") {
        out.kind = SlotSource::kRange;
        if (const nbt::Tag of = tag.get("source")) {
            const std::string whose = string_of(of);
            // LootContext.EntityTarget and BlockEntityTarget: a command's context has `this` of them, and no other.
            if (whose == "this")
                out.of = SlotSource::kThis;
            else if (whose == "attacker" || whose == "direct_attacker" || whose == "attacking_player" ||
                     whose == "target_entity" || whose == "interacting_entity" || whose == "block_entity")
                out.of = SlotSource::kNobody;
            else if (whose != "container")
                return no(why, "Unknown source of slots '" + whose + "'");
        }
        const nbt::Tag slots = tag.get("slots");
        if (!slots) return no(why, "No key slots");
        const std::string name = string_of(slots);
        const item::SlotRange* const range = item::slot_range(name);
        if (!range) return no(why, "Unknown slots '" + name + "'");
        out.slots = range->slots;
        return true;
    }
    if (type == "filtered") {
        out.kind = SlotSource::kFiltered;
        const nbt::Tag filter = tag.get("item_filter");
        return inner() && (filter ? read_item_filter(filter, out.filter, why) : no(why, "No key item_filter"));
    }
    if (type == "limit_slots") {
        out.kind = SlotSource::kLimited;
        const nbt::Tag limit = tag.get("limit");
        if (!inner()) return false;
        if (!limit.numeric() || limit.as_int() <= 0) return no(why, "Value must be positive: limit");
        out.limit = limit.as_int();
        return true;
    }
    if (type == "contents") {
        out.kind = SlotSource::kContents;
        const std::string name = string_of(tag.get("component"));
        out.component = item::find_component(name);
        if (!inner()) return false;
        return (out.component != item::kNoComponent && holds_stacks(out.component)) ||
               no(why, "No items in component '" + name + "'");
    }
    return no(why, "Unknown type of slot source '" + type + "'");
}

}  // namespace

// ---------------------------------------------------------------------------- what is put in

const ItemStack& ItemProvider::peek() const {
    static const ItemStack kNone;
    if (kind == kCycle) return items[at % items.size()];
    return at < items.size() ? items[at] : kNone;
}

ItemStack ItemProvider::next() {
    ItemStack s = peek();
    ++at;
    return s;
}

bool ItemProvider::find_next_non_empty() {
    const usize ahead = kind == kCycle ? items.size() : items.size() - std::min(at, items.size());
    for (usize i = 0; i < ahead; ++i) {
        const usize place = kind == kCycle ? (at + i) % items.size() : at + i;
        if (items[place].empty()) continue;
        at += i;
        return true;
    }
    return false;  // (what stands behind them is empty)
}

// ---------------------------------------------------------------------------- one slot, and which are meant

struct SlotCollection::Slot {
    virtual ~Slot() = default;
    virtual ItemStack get() = 0;
    virtual bool set(ItemStack stack) = 0;
    virtual bool changed_within(ItemStack stack) = 0;  // (as SlotHolder's)
};

// SlotSelector: FilteringSelector, and TrackingSelector around it.
struct SlotCollection::Selector {
    bool non_empty = false;
    std::vector<const ItemFilter*> filters;
    i32 limit = INT32_MAX;
    i32* selected = nullptr;  // null: no TrackingSelector

    bool select(const ItemStack& in_slot) const {
        if (selected && *selected >= limit) return false;
        if (non_empty && in_slot.empty()) return false;
        for (const ItemFilter* f : filters)
            if (!f->test(in_slot)) return false;
        if (selected) ++*selected;
        return true;
    }
    Selector filtered(const ItemFilter& f) const {
        Selector s = *this;
        s.filters.push_back(&f);
        return s;
    }
    // One that counts already goes on counting there, all the slots it has selected so far among them; else `counter` is new.
    Selector limited(i32 most, i32& counter) const {
        Selector s = *this;
        if (!s.selected) s.selected = &counter;
        s.limit = std::min(s.limit, most);
        return s;
    }
};

// ---------------------------------------------------------------------------- the stacks within a stack

// ContainerComponent.Mutable: the stacks of one component of a stack, taken out, changed and written back. (Of a stack that has
// no such component: none, and what is put in makes it one - "getOrDefault(type, empty)", then set.)
struct SlotCollection::Within {
    u32 type;
    std::vector<ItemStack> items;
    // BundleContents.Mutable
    item::Fraction weight;
    i32 pick = -1;
    bool flatten = false;  // needsFlattening: one was put in, or in the place of another
    bool shut = false;     // more of them than a bundle is read for (item::Bundle::shut): nothing in it is anybody's to change

    static constexpr usize kMostPlaces = 256, kMostProjectiles = 1024;  // ItemContainerContents.MAX_SIZE, ChargedProjectiles'

    Within(const ItemStack& stack, u32 component) : type(component) {
        if (type != component::kBundleContents) {
            stacks_within(stack, type, items);
            return;
        }
        item::Bundle bundle;
        if (!bundle.open(stack)) return;
        shut = bundle.shut();
        if (shut) return;
        items = bundle.items(), weight = bundle.weight(), pick = bundle.picked();
    }

    static bool no_more_than_one(item::Fraction f) { return f.ok && f.n <= f.d; }
    // getWeightWithAddedItems. False: it does not go in.
    static bool with(item::Fraction to, const ItemStack& s, item::Fraction& out) {
        if (s.empty() || item::is_shulker_box(s.item())) return false;  // canItemBeInBundle
        out = to.plus(item::bundle_weight(s).times({static_cast<i32>(s.count()), 1}));
        return no_more_than_one(out);
    }

    bool set(usize i, ItemStack stack) {
        if (type == component::kBundleContents) {
            item::Fraction rest = weight;
            if (!items[i].empty())
                rest = rest.minus(item::bundle_weight(items[i]).times({static_cast<i32>(items[i].count()), 1}));
            if (!stack.empty() && !with(rest, stack, rest)) return false;
            weight = rest, flatten = true;
        }
        items[i] = std::move(stack);
        return true;
    }
    bool can_grow() const {
        if (type == component::kBundleContents) return !shut && weight.ok && weight.n < weight.d;
        return items.size() < (type == component::kContainer ? kMostPlaces : kMostProjectiles);
    }
    bool add(ItemProvider& from) {  // addSlotWithItem
        if (type != component::kContainer && !from.find_next_non_empty()) return false;
        if (type == component::kBundleContents) {
            item::Fraction now;
            if (!with(weight, from.peek(), now)) return false;
            weight = now, flatten = true;
        }
        items.push_back(from.next());
        return true;
    }

    // toImmutable, into the stack. False: it is more than a stack holds here, and the stack is as it was.
    bool write(ItemStack& stack) {
        if (stack.empty() || shut) return true;
        if (flatten) {  // mergeIdenticalStacks
            for (usize i = 0; i < items.size();) {
                usize same = items.size();
                if (!items[i].empty() && items[i].stackable())
                    for (same = i + 1; same < items.size(); ++same)
                        if (item::same_item_same_components(items[same], items[i])) break;
                if (!items[i].empty() && same >= items.size()) {
                    ++i;
                    continue;
                }
                if (same < items.size())
                    items[same].grow(items[i].count());  // (a bundle's worth of them is no more than a stack)
                items.erase(items.begin() + static_cast<std::ptrdiff_t>(i));
            }
        }
        return put_within(stack, type, items, pick);
    }
};

// ---------------------------------------------------------------------------- the slots

SlotCollection::SlotCollection(const SlotSource& source, SlotHolder& container, SlotHolder* self) : source_(&source) {
    if (source.kind == SlotSource::kRange) {
        holder_ = source.of == SlotSource::kContainer ? &container : source.of == SlotSource::kThis ? self : nullptr;
        if (holder_)
            for (const i32 number : source.slots)
                if (holder_->has(number)) slots_.push_back(number);
    }
    terms_.reserve(source.terms.size());
    for (const SlotSource& t : source.terms) terms_.emplace_back(t, container, self);
}

void SlotCollection::copies(std::vector<ItemStack>& out) const {
    switch (source_->kind) {
        case SlotSource::kRange:
            for (const i32 number : slots_) out.push_back(holder_->get(number));
            break;
        case SlotSource::kGroup:
            for (const SlotCollection& t : terms_) t.copies(out);
            break;
        case SlotSource::kFiltered: {
            std::vector<ItemStack> all;
            terms_[0].copies(all);
            for (ItemStack& s : all)
                if (source_->filter.test(s)) out.push_back(std::move(s));
            break;
        }
        case SlotSource::kLimited: {
            std::vector<ItemStack> all;
            terms_[0].copies(all);
            if (all.size() > static_cast<usize>(source_->limit)) all.resize(static_cast<usize>(source_->limit));
            std::move(all.begin(), all.end(), std::back_inserter(out));
            break;
        }
        case SlotSource::kContents: {
            std::vector<ItemStack> all, held;
            terms_[0].copies(all);
            for (const ItemStack& s : all)
                if (stacks_within(s, source_->component, held)) std::move(held.begin(), held.end(), std::back_inserter(out));
            break;
        }
        default: break;
    }
}

i32 SlotCollection::replace(ItemProvider& items, i32& selected) const {
    Selector any;
    any.selected = &selected;
    return replace_with(items, any);
}

i32 SlotCollection::replace_with(ItemProvider& items, const Selector& sel) const {
    i32 done = 0;
    switch (source_->kind) {
        case SlotSource::kRange:
            for (const i32 number : slots_) {
                if (!items.has_next()) break;
                if (sel.select(holder_->get(number)) && holder_->set(number, items.next())) ++done;
            }
            break;
        case SlotSource::kGroup:
            for (const SlotCollection& t : terms_) done += t.replace_with(items, sel);
            break;
        case SlotSource::kFiltered: done = terms_[0].replace_with(items, sel.filtered(source_->filter)); break;
        case SlotSource::kLimited: {
            i32 counter = 0;
            done = terms_[0].replace_with(items, sel.limited(source_->limit, counter));
            break;
        }
        case SlotSource::kContents:  // FlatMapped: every slot of the source, and what is selected are those in its stack
            done = terms_[0].modify_with(
                [&](Slot& slot) {
                    ItemStack stack = slot.get();
                    Within in(stack, source_->component);
                    if (in.shut) return 0;
                    i32 set = 0;
                    for (usize i = 0; i < in.items.size() && items.has_next(); ++i)
                        if (sel.select(in.items[i]) && in.set(i, items.next())) ++set;
                    while (items.has_next() && in.can_grow() && sel.select({}) && in.add(items)) ++set;
                    return in.write(stack) && slot.changed_within(std::move(stack)) ? set : 0;
                },
                {});
            break;
        default: break;
    }
    return done;
}

i32 SlotCollection::modify(const std::function<ItemStack(const ItemStack&)>& change, i32& selected) const {
    Selector sel;
    sel.non_empty = true;
    sel.selected = &selected;
    return modify_with([&](Slot& slot) { return slot.set(change(slot.get())) ? 1 : 0; }, sel);
}

i32 SlotCollection::modify_with(const Each& each, const Selector& sel) const {
    i32 done = 0;
    struct Numbered final : Slot {
        SlotHolder* holder;
        i32 number;
        ItemStack get() override { return holder->get(number); }
        bool set(ItemStack stack) override { return holder->set(number, std::move(stack)); }
        bool changed_within(ItemStack stack) override { return holder->changed_within(number, std::move(stack)); }
    };
    // (SimpleMutableContainer.modifySlots: SlotAccess.of(get, set) of its own - whose set is always done, whatever setItem says.)
    struct Lying final : Slot {
        Within* in;
        usize index;
        ItemStack get() override { return in->items[index]; }
        bool set(ItemStack stack) override {
            in->set(index, std::move(stack));
            return true;
        }
        bool changed_within(ItemStack stack) override {
            in->items[index] = std::move(stack);
            return true;
        }
    };
    switch (source_->kind) {
        case SlotSource::kRange:
            for (const i32 number : slots_) {
                Numbered slot;
                slot.holder = holder_, slot.number = number;
                if (sel.select(slot.get())) done += each(slot);
            }
            break;
        case SlotSource::kGroup:
            for (const SlotCollection& t : terms_) done += t.modify_with(each, sel);
            break;
        case SlotSource::kFiltered: done = terms_[0].modify_with(each, sel.filtered(source_->filter)); break;
        case SlotSource::kLimited: {
            i32 counter = 0;
            done = terms_[0].modify_with(each, sel.limited(source_->limit, counter));
            break;
        }
        case SlotSource::kContents:
            done = terms_[0].modify_with(
                [&](Slot& outer) {
                    ItemStack stack = outer.get();
                    Within in(stack, source_->component);
                    if (in.shut) return 0;
                    i32 set = 0;
                    for (usize i = 0; i < in.items.size(); ++i) {
                        if (!sel.select(in.items[i])) continue;
                        Lying slot;
                        slot.in = &in, slot.index = i;
                        set += each(slot);
                    }
                    return in.write(stack) && outer.changed_within(std::move(stack)) ? set : 0;
                },
                {});
            break;
        default: break;
    }
    return done;
}

}  // namespace server
