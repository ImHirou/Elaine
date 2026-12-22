// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/bundle.hpp"

#include <algorithm>
#include <numeric>

#include "item/codec.hpp"
#include "item/food.hpp"

namespace item {

// ---------------------------------------------------------------------------- fractions

namespace {

using State = Patches::State;

constexpr bool fits(i64 v) { return v >= INT32_MIN && v <= INT32_MAX; }
constexpr Fraction made(i64 n, i64 d) {  // (mulAndCheck, addAndCheck, mulPosAndCheck: what does not fit an int throws)
    return fits(n) && fits(d) ? Fraction{static_cast<i32>(n), static_cast<i32>(d)} : Fraction::none();
}

// Fraction.addSub, by Knuth's 4.5.1. (Its terms are products of two ints: their sum fits a long.)
Fraction add_sub(Fraction a, Fraction b, bool add) {
    if (!a.ok || !b.ok) return Fraction::none();
    if (a.n == 0) return add ? b : made(-static_cast<i64>(b.n), b.d);
    if (b.n == 0) return a;
    const i64 d1 = std::gcd<i64, i64>(a.d, b.d);
    if (d1 == 1) {
        const i64 l = static_cast<i64>(a.n) * b.d, r = static_cast<i64>(b.n) * a.d;
        if (!fits(l) || !fits(r)) return Fraction::none();
        return made(add ? l + r : l - r, static_cast<i64>(a.d) * b.d);
    }
    const i64 l = static_cast<i64>(a.n) * (b.d / d1), r = static_cast<i64>(b.n) * (a.d / d1);
    const i64 t = add ? l + r : l - r;
    const i64 d2 = std::gcd<i64, i64>(t, d1);  // ("tmodd1 == 0 ? d1 : greatestCommonDivisor(tmodd1, d1)")
    return made(t / d2, a.d / d1 * (b.d / d2));
}

}  // namespace

Fraction Fraction::plus(Fraction o) const { return add_sub(*this, o, true); }
Fraction Fraction::minus(Fraction o) const { return add_sub(*this, o, false); }

Fraction Fraction::times(Fraction o) const {
    if (!ok || !o.ok) return none();
    if (n == 0 || o.n == 0) return {};
    const i64 d1 = std::gcd<i64, i64>(n, o.d), d2 = std::gcd<i64, i64>(o.n, d);
    const i64 top = n / d1 * (o.n / d2), bottom = d / d2 * (o.d / d1);
    if (!fits(top) || !fits(bottom)) return none();
    const i64 both = std::gcd(top, bottom);  // getReducedFraction
    return made(top / both, bottom / both);
}

Fraction Fraction::over(Fraction o) const {
    if (!ok || !o.ok || o.n == 0) return none();
    return times(o.n < 0 ? made(-static_cast<i64>(o.d), -static_cast<i64>(o.n)) : Fraction{o.d, o.n});  // invert
}

// ---------------------------------------------------------------------------- weights

namespace {

constexpr Fraction kFull{1, 1};
constexpr Fraction kBundleInBundle{1, 16};  // BUNDLE_IN_BUNDLE_WEIGHT

Fraction contents_weight(proto::Reader& in);

// getWeight(ItemInstance), of what an item and its patch say (DataComponentPatch.STREAM_CODEC, which `in` is read past): one
// way through the bytes, however many bundles lie in one another.
Fraction weight_of(u32 item, proto::Reader& in) {
    const u32 added = in.varint(), removed = in.varint();
    bool holds = false, bees = false;
    Fraction held;
    i32 most = static_cast<i32>(world::item_info(item).max_stack);
    // What the item has of its own.
    if (const Default d = default_of(item, component::kBundleContents); d.read) {
        proto::Reader own(d.value);
        holds = true, held = contents_weight(own);
    }
    if (const Default d = default_of(item, component::kBees); d.read) bees = proto::Reader(d.value).varint() != 0;
    // What its patch says of it.
    for (u32 i = 0; i < added && in.ok; ++i) {
        const u32 type = in.varint();
        if (type == component::kBundleContents) {
            holds = true, held = contents_weight(in);
        } else if (type == component::kMaxStackSize) {
            most = static_cast<i32>(in.varint());
        } else {
            if (type == component::kBees) {
                proto::Reader ahead = in;
                bees = ahead.varint() != 0;
            }
            if (skip_value(type, in) != Verdict::kOk) in.ok = false;
        }
    }
    for (u32 i = 0; i < removed && in.ok; ++i) {
        const u32 type = in.varint();
        if (type == component::kBundleContents) holds = false;
        if (type == component::kBees) bees = false;
        if (type == component::kMaxStackSize) most = 1;  // (ItemInstance.getMaxStackSize: of one that has none)
    }
    if (!in.ok || most < 1) return Fraction::none();
    if (holds) return held.plus(kBundleInBundle);
    return bees ? kFull : Fraction{1, most};  // BEEHIVE_WEIGHT
}

// computeContentWeight, of a value of BUNDLE_CONTENTS that `in` is read past.
Fraction contents_weight(proto::Reader& in) {
    Fraction all;
    const u32 stacks = in.varint();
    for (u32 i = 0; i < stacks && in.ok; ++i) {
        if (UNLIKELY(!another_stack())) return in.ok = false, Fraction::none();
        const u32 item = in.varint(), count = in.varint();
        all = all.plus(weight_of(item, in).times({static_cast<i32>(count), 1}));  // (what is none stays none: it is read on)
    }
    return in.ok ? all : Fraction::none();
}

}  // namespace

Fraction bundle_weight(const ItemStack& s) {
    static constexpr u8 kNoPatch[] = {0, 0};
    const StacksAtMost bound(kMostStacksRead);  // (what holds more is none a bundle takes)
    proto::Reader in(s.patch() ? patches().wire(s.patch()) : std::span<const u8>(kNoPatch));
    return weight_of(s.item(), in);
}

// ---------------------------------------------------------------------------- what lies in one

void put_template(base::ByteBuf& out, const ItemStack& s) {
    u8* p = out.reserve(2 * proto::kVarIntMaxBytes + 2);
    p = proto::put_varint(p, s.item());
    p = proto::put_varint(p, s.count());
    if (!s.patch()) *p++ = 0, *p++ = 0;
    out.commit(p);
    if (!s.patch()) return;
    const std::span<const u8> patch = patches().wire(s.patch());
    out.append(patch.data(), patch.size());
}

namespace {

// How many bytes put_template writes. (No count is more than 99: one byte, whatever it is.)
u32 template_bytes(const ItemStack& s) { return proto::varint_size(s.item()) + 1 + (s.patch() ? patch_bytes(s) : 2); }

}  // namespace

bool Bundle::open(const ItemStack& bundle) {
    items_.clear();
    weight_ = {};
    picked_ = -1;
    shut_ = false;
    other_bytes_ = stack_bytes_ = 0;
    const Patches::Found held = effective(bundle, component::kBundleContents);
    if (bundle.empty() || held.state != State::kSet) return false;
    // (Its patch as it is without the value; or, where that is the item's own, with a type more: the two counts are a byte each.)
    const bool own = bundle.patch() && patches().find(bundle.patch(), component::kBundleContents).state == State::kSet;
    other_bytes_ = own ? patch_bytes(bundle) - static_cast<u32>(held.value.size())
                       : std::max(patch_bytes(bundle), 2u) + proto::varint_size(component::kBundleContents);
    proto::Reader in(held.value);
    Fraction weight;
    {
        const StacksAtMost bound(kMostStacksRead);
        weight = contents_weight(in);
        shut_ = StacksAtMost::spent();
    }
    if (shut_) {
        weight_ = kFull, picked_ = bundle.bundle_pick();
        return true;
    }
    if (!weight.ok) return true;
    weight_ = weight;
    picked_ = bundle.bundle_pick();
    std::vector<Contained> all;
    contained(component::kBundleContents, held.value, all);
    items_.reserve(all.size());
    for (const Contained& c : all) {
        // ItemStackTemplate.create(). (One that no stack may be - a hundred swords - is ItemStack.EMPTY, and vanilla's
        // toImmutable throws over it, whatever was done; here it is not among the rest.)
        ItemStack s = stack_of(c);
        if (s.empty()) continue;
        stack_bytes_ += template_bytes(s);
        items_.push_back(std::move(s));
    }
    return true;
}

// Mutable.findStackIndex: the first of the same, if such stacks stack.
std::vector<ItemStack>::iterator Bundle::same_as(const ItemStack& s) {
    if (!s.stackable()) return items_.end();
    return std::find_if(items_.begin(), items_.end(), [&](const ItemStack& in) { return same_item_same_components(in, s); });
}

u32 Bundle::room_for(const ItemStack& s) const {
    // canItemBeInBundle: not a shulker box (Item.canFitInsideContainerItems).
    if (s.empty() || is_shulker_box(s.item())) return 0;
    const Fraction each = bundle_weight(s);
    // "Math.max(Fraction.ONE.subtract(weight).divideBy(itemWeight).intValue(), 0)"
    const Fraction times = kFull.minus(weight_).over(each);
    if (!times.ok) return 0;
    const u32 n = std::min(s.count(), static_cast<u32>(std::max(times.n / times.d, 0)));
    if (n == 0 || !weight_.plus(each.times({static_cast<i32>(n), 1})).ok) return 0;
    // (What joins others adds no byte. And what came out of it goes back into it, however full that is.)
    if (same_as(s) == items_.end() &&
        other_bytes_ + proto::varint_size(static_cast<u32>(items_.size() + 1)) + stack_bytes_ + template_bytes(s) >
            kMaxPatchBytes)
        return 0;
    if (s.patch()) {  // as it would lie in the bundle: does it nest no deeper than what is read?
        base::ByteBuf one, read;
        one.commit(proto::put_varint(one.reserve(proto::kVarIntMaxBytes), 1));
        put_template(one, s);
        if (check_value(component::kBundleContents, {one.data, one.len}, read, Known::kAll) != Verdict::kOk) return 0;
    }
    return n;
}

u32 Bundle::insert(ItemStack& s) {
    const u32 n = room_for(s);
    if (n == 0) return 0;
    weight_ = weight_.plus(bundle_weight(s).times({static_cast<i32>(n), 1}));
    // It comes to lie on top, with what is added.
    if (const auto same = same_as(s); same != items_.end()) {
        s.shrink(n);
        same->grow(n);  // (no more than a stack: all of it weighs one at the most)
        std::rotate(items_.begin(), same, same + 1);
    } else {
        items_.insert(items_.begin(), s.split(n));
        stack_bytes_ += template_bytes(items_.front());
    }
    return n;
}

bool Bundle::take(ItemStack& out) {
    if (items_.empty()) return false;
    const usize at = picked_ >= 0 && static_cast<usize>(picked_) < items_.size() ? static_cast<usize>(picked_) : 0;
    out = std::move(items_[at]);
    items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(at));
    stack_bytes_ -= template_bytes(out);
    weight_ = weight_.minus(bundle_weight(out).times({static_cast<i32>(out.count()), 1}));
    toggle(-1);
    return true;
}

namespace {

// Mutable.toggleSelectedItem: "this.selectedItem != selectedItem && !indexIsOutsideAllowedBounds(selectedItem) ? selectedItem
// : -1". (ItemStack has a byte for it. No screen shows more than twelve: BundleContents.getNumberOfItemsToShow.)
i32 toggled(i32 picked, i32 index, usize stacks) {
    const bool there = index >= 0 && static_cast<usize>(index) < stacks && index < ItemStack::kMaxBundlePick;
    return there && picked != index ? index : -1;
}

// How many stacks lie in it: what BUNDLE_CONTENTS begins with.
u32 stacks_in(const ItemStack& s) {
    if (s.empty()) return 0;
    const Patches::Found held = effective(s, component::kBundleContents);
    return held.state == State::kSet ? proto::Reader(held.value).varint() : 0;
}

}  // namespace

void Bundle::toggle(i32 index) { picked_ = toggled(picked_, index, items_.size()); }

void toggle_bundle_pick(ItemStack& s, i32 index) { s.set_bundle_pick(toggled(s.bundle_pick(), index, stacks_in(s))); }

bool bundle_empty(const ItemStack& s) { return stacks_in(s) == 0; }

ItemStack Bundle::write(const ItemStack& bundle) const {
    if (shut_) return bundle;
    base::ByteBuf value;
    value.commit(proto::put_varint(value.reserve(proto::kVarIntMaxBytes), static_cast<u32>(items_.size())));
    for (const ItemStack& s : items_) put_template(value, s);
    PatchBuilder patch(bundle.patch());
    patch.set(component::kBundleContents, {value.data, value.len});
    PatchId id = 0;
    // (Taking out makes it smaller, and room_for has seen to the rest.)
    if (patch.build(id) != Verdict::kOk) return bundle;
    ItemStack out(bundle.item(), bundle.count(), sanitized(bundle.item(), id));
    out.set_bundle_pick(picked_);
    return out;
}

}  // namespace item
