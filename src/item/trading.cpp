// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/trading.hpp"

#include <algorithm>
#include <string>

#include "item/codec.hpp"
#include "nbt/snbt.hpp"
#include "proto/entity_codec.hpp"
#include "proto/wire.hpp"

namespace item {

using namespace proto;

Cost::Cost(u32 item, i32 n, PatchId components) : count(n) {
    if (components) patches().retain(components);  // (each of the two holds it)
    shown = ItemStack(item, 1, sanitized(item, components));
    wanted = ItemStack(item, 1, components);
}

// "itemStack.is(item) && components.test(itemStack)": "Objects.equals(expected.value(), actual)" of each.
bool Cost::test(const ItemStack& s) const {
    if (none() || s.item() != shown.item()) return false;
    if (LIKELY(!wanted.has_patch())) return true;
    if (s.patch() == wanted.patch()) return true;
    const std::span<const u8> wire = patches().wire(wanted.patch());
    for (const Patches::Entry& e : patches().entries(wanted.patch())) {
        if (e.removed) continue;
        const Patches::Found has = effective(s, e.type);
        if (has.state != Patches::State::kSet || !std::ranges::equal(has.value, wire.subspan(e.off, e.len))) return false;
    }
    return true;
}

// "Math.max(0, Mth.floor((float)(basePrice * demand) * priceMultiplier))", and the sum within one and a stack.
i32 Offer::cost_a() const {
    const float more = static_cast<float>(java_mul(a.count, demand)) * price_multiplier;
    const i32 demanded = std::max(0, floor_int(static_cast<double>(more)));
    const i32 price = java_add(java_add(a.count, demanded), special_price);
    return std::min(std::max(price, 1), static_cast<i32>(a.shown.max_stack()));
}

bool Offer::satisfied_by(const ItemStack& buy_a, const ItemStack& buy_b) const {
    if (!a.test(buy_a) || static_cast<i32>(buy_a.count()) < cost_a()) return false;
    if (b.none()) return buy_b.empty();
    return b.test(buy_b) && static_cast<i32>(buy_b.count()) >= b.count;
}

bool Offer::take(ItemStack& buy_a, ItemStack& buy_b) const {
    if (!satisfied_by(buy_a, buy_b)) return false;
    buy_a.shrink(static_cast<u32>(cost_a()));
    if (!b.none()) buy_b.shrink(static_cast<u32>(b.count));  // (which it holds: a stack's count at the most)
    return true;
}

bool Offer::operator==(const Offer& o) const {
    return a == o.a && b == o.b && matches(result, o.result) && uses == o.uses && max_uses == o.max_uses &&
           special_price == o.special_price && demand == o.demand && xp == o.xp && price_multiplier == o.price_multiplier &&
           reward_exp == o.reward_exp;
}

i32 offer_for(const Offers& offers, const ItemStack& buy_a, const ItemStack& buy_b, i32 hint) {
    if (hint > 0 && static_cast<usize>(hint) < offers.size())
        return offers[static_cast<usize>(hint)].satisfied_by(buy_a, buy_b) ? hint : -1;
    for (usize i = 0; i < offers.size(); ++i)
        if (offers[i].satisfied_by(buy_a, buy_b)) return static_cast<i32>(i);
    return -1;
}

// ---------------------------------------------------------------------------- tags

namespace {

// ItemCost.CODEC: id (Item.CODEC: not air), count (POSITIVE_INT, 1 where it is left out), components (VALUE_MAP_CODEC: types to
// values, none taken away). A count that is none is 1 for the first (`buy`: a fieldOf, of which what could be read is kept), and
// makes the second none (`whole`; `buyB`: a lenientOptionalFieldOf, which is what it says or is not there).
Cost cost_from(nbt::Tag tag, bool whole) {
    if (tag.type != nbt::kCompound) return {};
    const nbt::Tag id = tag.get("id");
    if (id.type != nbt::kString) return {};
    std::string name = nbt::to_utf8(id.str());
    if (name.find(':') == std::string::npos) name.insert(0, "minecraft:");
    const u32 item = world::find_item(name);
    if (item == world::kNoId || item == 0) return {};
    const nbt::Tag n = tag.get("count");
    const bool counts = n.numeric() && n.as_int() > 0;
    if (whole && n && !counts) return {};
    const i32 count = counts ? n.as_int() : 1;
    PatchId patch = 0;
    if (const nbt::Tag components = tag.get("components"))
        if (patch_from_nbt(components, patch, true) != Verdict::kOk) return {};  // (a component that is not read here)
    if (patch) {  // ("!type" is no key of a value map: it is not asked for)
        PatchBuilder kept(patch);
        bool taken = false;
        for (const Patches::Entry& e : patches().entries(patch))
            if (e.removed) kept.erase(e.type), taken = true;
        if (taken) {
            patches().release(patch);
            if (kept.build(patch) != Verdict::kOk) return {};
        }
    }
    return Cost(item, count, patch);
}

void cost_to(const Cost& c, nbt::Writer& w, std::string_view name) {
    w.begin_compound(name);
    w.put_string("id", world::item_name(c.shown.item()));
    w.put_int("count", c.count);  // (optionalAlwaysPresentFieldOf)
    if (c.wanted.has_patch()) {
        w.begin_compound("components");
        patch_to_nbt(c.wanted.patch(), w);
        w.end_compound();
    }
    w.end_compound();
}

i32 lenient_int(nbt::Tag in, std::string_view key, i32 otherwise) {
    const nbt::Tag t = in.get(key);
    return t.numeric() ? t.as_int() : otherwise;
}

}  // namespace

Offers offers_from_nbt(nbt::Tag tag) {
    Offers out;
    const nbt::Tag list = tag.type == nbt::kCompound ? tag.get("Recipes") : nbt::Tag{};
    if (list.type != nbt::kList) return out;
    for (const nbt::Tag e : list.elements()) {
        if (e.type != nbt::kCompound) continue;
        Offer o;
        o.a = cost_from(e.get("buy"), false);
        if (o.a.none() || stack_from_nbt(e.get("sell"), o.result, true) != Verdict::kOk || o.result.empty()) continue;
        o.b = cost_from(e.get("buyB"), true);
        o.uses = lenient_int(e, "uses", 0);
        o.max_uses = lenient_int(e, "maxUses", 4);
        if (const nbt::Tag t = e.get("rewardExp"); t.numeric()) o.reward_exp = t.as_bool();
        o.special_price = lenient_int(e, "specialPrice", 0);
        o.demand = lenient_int(e, "demand", 0);
        if (const nbt::Tag t = e.get("priceMultiplier"); t.numeric()) o.price_multiplier = t.as_float();
        o.xp = lenient_int(e, "xp", 1);
        out.push_back(std::move(o));
    }
    return out;
}

// (What a lenientOptionalFieldOf(name, default) holds is not written where it is the default.)
void offers_to_nbt(const Offers& offers, nbt::Writer& w, std::string_view name) {
    w.begin_compound(name);
    if (!offers.empty()) {
        w.begin_list("Recipes", nbt::kCompound, static_cast<u32>(offers.size()));
        for (const Offer& o : offers) {
            w.begin_compound();
            cost_to(o.a, w, "buy");
            if (!o.b.none()) cost_to(o.b, w, "buyB");
            w.begin_compound("sell");
            stack_to_nbt(o.result, w);
            w.end_compound();
            if (o.uses != 0) w.put_int("uses", o.uses);
            if (o.max_uses != 4) w.put_int("maxUses", o.max_uses);
            if (!o.reward_exp) w.put_byte("rewardExp", 0);
            if (o.special_price != 0) w.put_int("specialPrice", o.special_price);
            if (o.demand != 0) w.put_int("demand", o.demand);
            if (o.price_multiplier != 0.0f) w.put_float("priceMultiplier", o.price_multiplier);
            if (o.xp != 1) w.put_int("xp", o.xp);
            w.end_compound();
        }
    }
    w.end_compound();
}

// ---------------------------------------------------------------------------- wire

namespace {

// ItemCost.STREAM_CODEC: the item's id, the count, and DataComponentExactPredicate.STREAM_CODEC - a list of types and values.
void cost_wire(const Cost& c, base::ByteBuf& out) {
    const PatchId patch = c.wanted.patch();
    const std::span<const u8> wire = patch ? patches().wire(patch) : std::span<const u8>{};
    const std::span<const Patches::Entry> entries = patch ? patches().entries(patch) : std::span<const Patches::Entry>{};
    u8* p = out.reserve(3 * 5 + wire.size() + entries.size() * 5);
    p = put_varint(put_varint(p, c.shown.item()), static_cast<u32>(c.count));
    p = put_varint(p, static_cast<u32>(entries.size()));  // (all of them values: a cost takes nothing away)
    for (const Patches::Entry& e : entries) p = put_bytes(put_varint(p, e.type), wire.data() + e.off, e.len);
    out.commit(p);
}

}  // namespace

// MerchantOffer.writeToStream, of each.
void offers_to_wire(const Offers& offers, base::ByteBuf& out) {
    out.commit(put_varint(out.reserve(5), static_cast<u32>(offers.size())));
    for (const Offer& o : offers) {
        cost_wire(o.a, out);
        const ItemView result = view(o.result);
        out.commit(put_item(out.reserve(item_bound(result)), result));
        out.commit(put_u8(out.reserve(1), o.b.none() ? 0 : 1));
        if (!o.b.none()) cost_wire(o.b, out);
        u8* p = out.reserve(1 + 6 * 4);
        p = put_u8(p, o.out_of_stock() ? 1 : 0);
        p = put_be32(p, static_cast<u32>(o.uses));
        p = put_be32(p, static_cast<u32>(o.max_uses));
        p = put_be32(p, static_cast<u32>(o.xp));
        p = put_be32(p, static_cast<u32>(o.special_price));
        p = put_f32(p, o.price_multiplier);
        p = put_be32(p, static_cast<u32>(o.demand));
        out.commit(p);
    }
}

}  // namespace item
