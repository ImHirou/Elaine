// SPDX-License-Identifier: GPL-3.0-or-later
// Slot sources, carried out (server/items/slot_source.hpp). From the 26.4 jar:
//   SlotSources, RangeSlotSource, GroupSlotSource, FilteredSlotSource, LimitSlotSource, ContentsSlotSource, EmptySlotSource;
//   SlotCollection and its kinds, SlotSelector (FilteringSelector, LimitingSelector), TrackingSlotSelector, ArrayItemProvider;
//   ContainerComponentManipulator.ComponentSlotCollection, SimpleMutableContainer, GrowableMutableContainer and the Mutable of
//   ItemContainerContents, BundleContents, ChargedProjectiles; FallbackItemProvider.
#include "server/items/slot_source.hpp"

#include <algorithm>

#include "item/bundle.hpp"
#include "item/codec.hpp"
#include "item/food.hpp"
#include "nbt/snbt.hpp"
#include "server/items/item_modifier.hpp"
#include "server/items/jar_loot.hpp"

namespace server {

using item::ItemStack;
namespace component = item::component;

// ---------------------------------------------------------------------------- read

SlotSource SlotSource::named(const item::SlotRange& range) {
    SlotSource s;
    s.kind = kRange;
    s.slots = range.slots;
    return s;
}

namespace {

// `left`: how many of them may be looked at yet - each may name the next as often as it likes.
bool asks_for_this(const SlotSource& s, const packs::Library* packs, u32 deep, u32& left) {
    if (left == 0 || deep >= LootContext::kMostNames) return true;
    --left;
    if (s.kind == SlotSource::kRange) return s.of == SlotSource::kThis;
    if (s.kind == SlotSource::kNamed) {
        const SlotSource* const is = named_slot_source(packs, s.name);
        return is && asks_for_this(*is, packs, deep + 1, left);
    }
    return std::any_of(s.terms.begin(), s.terms.end(), [&](const SlotSource& t) { return asks_for_this(t, packs, deep, left); });
}

}  // namespace

bool SlotSource::asks_who_runs_it(const packs::Library* packs) const {
    u32 left = 4096;
    return asks_for_this(*this, packs, 0, left);
}

namespace {

// SlotSources.TYPED_CODEC: what a list of them holds - itself no list.
bool typed_source(LootReading& r, nbt::Tag tag, SlotSource& out) {
    if (tag.type == nbt::kString) {
        out.kind = SlotSource::kNamed;
        out.name = loot_name(tag);
        if (out.name.empty()) return r.no("Not a slot source");
        return !r.known || named_slot_source(r.known, out.name) || r.no("Unknown slot source '" + out.name + "'");
    }
    if (tag.type != nbt::kCompound) return r.no("Not a slot source");
    if (!tag.get("type")) return r.missing("type");
    const std::string full = loot_name(tag.get("type"));
    const std::string_view type = plain_loot_name(full);
    const auto inner = [&] {  // TransformedSlotSource.commonFields
        const nbt::Tag of = tag.get("slot_source");
        return of ? read_slot_source(r, of, out.terms.emplace_back()) : r.missing("slot_source");
    };
    if (type == "empty") return true;
    if (type == "group") {
        const nbt::Tag terms = tag.get("terms");
        out.kind = SlotSource::kGroup;
        return terms ? each_of_set(r, terms, LootRegistry::kSlotSource,
                                   [&](nbt::Tag t) { return typed_source(r, t, out.terms.emplace_back()); })
                     : r.missing("terms");
    }
    if (type == "slot_range") {
        out.kind = SlotSource::kRange;
        if (const nbt::Tag of = tag.get("source")) {
            const std::string whose = of.type == nbt::kString ? nbt::to_utf8(of.str()) : std::string();
            if (loot_target_named(whose, out.target))
                out.of = out.target == LootTarget::kThis ? SlotSource::kThis : SlotSource::kTarget;
            else if (whose == "block_entity")
                out.of = SlotSource::kBlockEntity;
            else if (whose != "container")
                return r.no("Unknown source of slots '" + whose + "'");
        }
        std::string name;
        if (!read_string(r, tag, "slots", name)) return false;
        const item::SlotRange* const range = item::slot_range(name);
        if (!range) return r.no("Unknown slots '" + name + "'");
        out.slots = range->slots;
        return true;
    }
    if (type == "filtered") {
        out.kind = SlotSource::kFiltered;
        const nbt::Tag filter = tag.get("item_filter");
        return inner() && (filter ? read_item_filter(r, filter, out.filter) : r.missing("item_filter"));
    }
    if (type == "limit_slots") {
        out.kind = SlotSource::kLimited;
        const nbt::Tag limit = tag.get("limit");
        if (!inner()) return false;
        if (!limit.numeric() || limit.as_int() <= 0) return r.no("Value must be positive: limit");
        out.limit = limit.as_int();
        return true;
    }
    if (type == "contents") {
        out.kind = SlotSource::kContents;
        std::string name;
        if (!inner() || !read_string(r, tag, "component", name)) return false;
        out.component = item::find_component(name);
        return (out.component != item::kNoComponent && holds_stacks(out.component)) ||
               r.no("No items in component '" + name + "'");
    }
    return r.no("Unknown type of slot source '" + full + "'");
}

}  // namespace

bool read_slot_source(LootReading& r, nbt::Tag tag, SlotSource& out) {
    const LootReading::Deeper deeper(r);
    if (!deeper) return false;
    if (!tag.collection() && !names_a_tag(tag)) return typed_source(r, tag, out);
    out.kind = SlotSource::kGroup;  // GroupSlotSource.INLINE_CODEC, which is a LIST_CODEC: a list, or a tag's name
    return each_of_set(r, tag, LootRegistry::kSlotSource,
                       [&](nbt::Tag t) { return typed_source(r, t, out.terms.emplace_back()); });
}
bool read_slot_source(nbt::Tag tag, SlotSource& out, std::string& why) {
    LootReading r{nullptr, why};
    return read_slot_source(r, tag, out);
}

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

// SlotSelector, as one is put before another: what stands next to the slots is asked first (Filtered, Limited:
// "slotSelector.filter(...)"), the count of the line last. Each lies on the stack of the call that made it.
struct SlotCollection::Selector {
    const Selector* then =
        nullptr;  // who is asked if this one takes the slot (FilteringSelector, LimitingSelector: "slotSelector")
    const ItemFilter* filter = nullptr;  // FilteringSelector
    i32 limit = -1;                      // LimitingSelector; less than nought: it is none
    mutable i32 encountered = 0;         // ...how many slots have come to it
    i32* selected = nullptr;             // TrackingSlotSelector
    LootWork* work = nullptr;

    bool select(const ItemStack& in_slot) const {
        if (work && !work->pay()) return false;
        for (const Selector* s = this; s; s = s->then) {
            if (s->filter && !s->filter->test(in_slot, work)) return false;
            if (s->limit >= 0 && s->encountered >= s->limit) return false;
            s->encountered += s->limit >= 0;
            if (s->selected) ++*s->selected;
        }
        return true;
    }
    Selector filtered(const ItemFilter& by) const {
        Selector s;
        s.then = this, s.filter = &by, s.work = work;
        return s;
    }
    Selector limited(i32 most) const {
        Selector s;
        s.then = this, s.limit = most, s.work = work;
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

bool SlotCollection::paid(usize n) const { return !work_ || work_->pay(static_cast<i64>(n)); }

SlotCollection::SlotCollection(const SlotSource& asked, const SlotOwners& owners, u32 names) : work_(owners.work) {
    // (A name stands for what a pack has under it - of nothing there is no slot, and of a pack's circle of names there is an
    // end. What there is nothing left for has no slot either.)
    static const SlotSource kNothing;
    const SlotSource* is = &asked;
    while (is->kind == SlotSource::kNamed) {
        is = names++ < LootContext::kMostNames && paid(cost::kName) ? named_slot_source(owners.packs, is->name) : nullptr;
        if (!is) is = &kNothing;
    }
    if (!paid(1 + is->slots.size() / 4)) is = &kNothing;
    source_ = is;
    const SlotSource& source = *is;
    if (source.kind == SlotSource::kRange) {
        holder_ = source.of == SlotSource::kContainer     ? owners.container
                  : source.of == SlotSource::kThis        ? owners.self
                  : source.of == SlotSource::kBlockEntity ? owners.block
                                                          : owners.target[static_cast<u32>(source.target)];
        if (holder_)
            for (const i32 number : source.slots)
                if (holder_->has(number)) slots_.push_back(number);
    }
    terms_.reserve(source.terms.size());
    for (const SlotSource& t : source.terms) terms_.emplace_back(t, owners, names);
}

void SlotCollection::copies(std::vector<ItemStack>& out) const {
    switch (source_->kind) {
        case SlotSource::kRange:
            for (const i32 number : slots_)
                if (paid(1)) out.push_back(holder_->get(number));
            break;
        case SlotSource::kGroup:
            for (const SlotCollection& t : terms_) t.copies(out);
            break;
        case SlotSource::kFiltered: {
            std::vector<ItemStack> all;
            terms_[0].copies(all);
            for (ItemStack& s : all)
                if (source_->filter.test(s, work_)) out.push_back(std::move(s));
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
            for (const ItemStack& s : all) {
                if (!paid(1 + patch_bytes(s) / 16) || !stacks_within(s, source_->component, held) || !paid(2 * held.size()))
                    continue;
                std::move(held.begin(), held.end(), std::back_inserter(out));
            }
            break;
        }
        default: break;
    }
}

i32 SlotCollection::replace(ItemProvider& items, i32& selected) const {
    Selector any;
    any.selected = &selected, any.work = work_;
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
        case SlotSource::kLimited: done = terms_[0].replace_with(items, sel.limited(source_->limit)); break;
        case SlotSource::kContents:  // FlatMapped: every slot of the source, and what is selected are those in its stack
            done = terms_[0].modify_with(
                [&](Slot& slot) {
                    ItemStack stack = slot.get();
                    if (!paid(cost::kDress + patch_bytes(stack) / 8)) return 0;  // (taken apart, and put together again)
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
    sel.selected = &selected, sel.work = work_;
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
        case SlotSource::kLimited: done = terms_[0].modify_with(each, sel.limited(source_->limit)); break;
        case SlotSource::kContents:
            done = terms_[0].modify_with(
                [&](Slot& outer) {
                    ItemStack stack = outer.get();
                    if (!paid(cost::kDress + patch_bytes(stack) / 8)) return 0;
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
