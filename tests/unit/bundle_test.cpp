// SPDX-License-Identifier: GPL-3.0-or-later
// Bundles: how much of one a thing takes (BundleContents.getWeight, in org.apache.commons.lang3.math.Fraction), what goes in and
// comes out (its Mutable), and what a click makes of one in a menu (BundleItem.overrideStackedOnOther,
// overrideOtherStackedOnMe) - each expectation worked out by hand from the 26.3 jar. The same clicks are compared with a vanilla
// server by tools/vanilla/inventory_probe.py and container_probe.py (part `bundle`).
#include <gtest/gtest.h>

#include <vector>

#include "item/bundle.hpp"
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "server/items/inventory.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using item::Bundle;
using item::Fraction;
using item::ItemStack;
using server::Effect;
using server::Effects;
using server::Menu;
namespace it = proto::gen::item;
namespace comp = proto::gen::component;
namespace snd = proto::gen::sound;
namespace ms = server::menu_slot;
using C = proto::sb::ContainerClick;

namespace {

using Bytes = std::vector<u8>;
Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Bytes vi(u32 v) {
    u8 b[8];
    return {b, proto::put_varint(b, v)};
}
// The stack with one more component, whose value is written out here.
ItemStack with(const ItemStack& s, u32 type, const Bytes& value) {
    item::PatchBuilder patch(s.patch());
    patch.set(type, value);
    item::PatchId id = 0;
    EXPECT_EQ(patch.build(id), item::Verdict::kOk);
    return ItemStack(s.item(), s.count(), id);
}
ItemStack of(u32 what, u32 count = 1) { return ItemStack(what, count); }
// A template without components, as it lies in a value: the item, the count, a patch of nothing.
Bytes plain(u32 what, u32 count) { return vi(what) + vi(count) + Bytes{0, 0}; }

// A bundle that these were put into, one after another.
ItemStack bundle_of(std::vector<ItemStack> in, u32 kind = it::kBundle) {
    ItemStack out(kind, 1);
    for (ItemStack& s : in) {
        Bundle b;
        EXPECT_TRUE(b.open(out));
        EXPECT_GT(b.insert(s), 0u);
        EXPECT_TRUE(s.empty());
        out = b.write(out);
    }
    return out;
}

struct Is {
    u32 item, count;
    bool operator==(const Is&) const = default;
};
void PrintTo(const Is& s, std::ostream* os) { *os << "item " << s.item << " x " << s.count; }
Is is(const ItemStack& s) { return {s.item(), s.count()}; }
std::vector<Is> in(const ItemStack& s) {
    std::vector<Is> out;
    Bundle b;
    if (b.open(s))
        for (const ItemStack& held : b.items()) out.push_back(is(held));
    return out;
}
using Held = std::vector<Is>;
const Is kNothing{0, 0};

struct Clicks {
    Menu m;
    Effects fx;
    void left(i32 slot) { EXPECT_TRUE(m.click(slot, 0, C::kPickup, {false, fx})); }
    void right(i32 slot) { EXPECT_TRUE(m.click(slot, 1, C::kPickup, {false, fx})); }
    // The one sound of the click before; 0 for none. (And what a grid says of itself: set_slot, passed over.)
    u32 heard() {
        u32 sound = 0;
        for (const Effect& e : fx) {
            if (e.kind != Effect::kBundleSound) continue;
            EXPECT_EQ(sound, 0u);
            sound = e.value;
        }
        fx.clear();
        return sound;
    }
};

}  // namespace

TEST(Fraction, SumsAndProducts) {
    const Fraction one{1, 1}, stone{1, 64}, pearl{1, 16};
    EXPECT_EQ(stone.plus(pearl), (Fraction{5, 64}));
    EXPECT_EQ((Fraction{1, 3}).plus({1, 6}), (Fraction{1, 2}));
    EXPECT_EQ((Fraction{1, 3}).plus({1, 5}), (Fraction{8, 15}));
    EXPECT_EQ(one.minus({9, 16}), (Fraction{7, 16}));
    EXPECT_EQ((Fraction{1, 2}).minus({1, 2}), (Fraction{0, 1}));
    EXPECT_EQ((Fraction{}).minus({1, 2}), (Fraction{-1, 2}));
    EXPECT_EQ(stone.times({64, 1}), one);
    EXPECT_EQ(stone.times({}), (Fraction{}));
    EXPECT_EQ((Fraction{7, 16}).over(stone), (Fraction{28, 1}));
    EXPECT_EQ((Fraction{-1, 2}).over({1, 4}), (Fraction{-2, 1}));
    EXPECT_FALSE(one.over({}).ok);
    // What fits no two ints throws in Java, and is none here - with all that is made of it.
    Fraction primes;
    for (const i32 p : {97, 89, 83, 79}) primes = primes.plus({1, p});
    EXPECT_TRUE(primes.ok);
    EXPECT_EQ(primes.d, 97 * 89 * 83 * 79);
    const Fraction five = primes.plus({1, 73});
    EXPECT_FALSE(five.ok);
    EXPECT_FALSE(five.plus(one).ok || one.minus(five).ok || five.times({}).ok || one.over(five).ok);
    EXPECT_FALSE((Fraction{INT32_MAX, 1}).plus(one).ok);
    EXPECT_FALSE((Fraction{INT32_MAX, 1}).times({2, 1}).ok);
}

TEST(Bundle, WhatThingsWeigh) {
    EXPECT_EQ(item::bundle_weight(of(it::kStone)), (Fraction{1, 64}));
    EXPECT_EQ(item::bundle_weight(of(it::kStone, 40)), (Fraction{1, 64})) << "of one of them";
    EXPECT_EQ(item::bundle_weight(of(it::kEnderPearl)), (Fraction{1, 16}));
    EXPECT_EQ(item::bundle_weight(of(it::kDiamondSword)), (Fraction{1, 1}));
    // A size of its own; none at all, which is one.
    EXPECT_EQ(item::bundle_weight(with(of(it::kStone), comp::kMaxStackSize, vi(99))), (Fraction{1, 99}));
    item::PatchBuilder none;
    none.remove(comp::kMaxStackSize);
    item::PatchId id = 0;
    ASSERT_EQ(none.build(id), item::Verdict::kOk);
    EXPECT_EQ(item::bundle_weight(ItemStack(it::kStone, 1, id)), (Fraction{1, 1}));
    // A bundle: a sixteenth, and what it holds - however deep.
    EXPECT_EQ(item::bundle_weight(of(it::kRedBundle)), (Fraction{1, 16}));
    const ItemStack half = bundle_of({of(it::kStone, 32)});
    EXPECT_EQ(item::bundle_weight(half), (Fraction{9, 16}));
    EXPECT_EQ(item::bundle_weight(bundle_of({half})), (Fraction{5, 8}));
    // A hive with a bee in it, and an empty one.
    EXPECT_EQ(item::bundle_weight(of(it::kBeehive)), (Fraction{1, 64}));
    const Bytes bee = vi(1) + vi(proto::gen::entity_type::kBee) + Bytes{10, 0} + vi(0) + vi(600);
    EXPECT_EQ(item::bundle_weight(with(of(it::kBeehive), comp::kBees, bee)), (Fraction{1, 1}));
}

TEST(Bundle, WhatGoesInLiesOnTop) {
    Bundle b;
    EXPECT_FALSE(b.open(of(it::kStone))) << "no bundle";
    EXPECT_FALSE(b.open({}));
    ASSERT_TRUE(b.open(of(it::kBundle)));
    ItemStack stones = of(it::kStone, 64), pearls = of(it::kEnderPearl, 16), more = of(it::kStone, 10);
    stones.set_count(30);
    EXPECT_EQ(b.insert(stones), 30u);
    EXPECT_EQ(b.insert(pearls), 8u) << "34 of 64 are left: eight sixteenths and two over";
    EXPECT_EQ(pearls.count(), 8u);
    EXPECT_EQ(b.insert(more), 2u) << "onto the ones that are there, and to the top with them";
    EXPECT_EQ(more.count(), 8u);
    EXPECT_EQ(b.weight(), (Fraction{1, 1}));
    EXPECT_EQ(b.insert(more), 0u);
    // As its StreamCodec writes it, by hand.
    const ItemStack held = b.write(of(it::kBundle));
    const Bytes wire = vi(1) + vi(0) + vi(comp::kBundleContents) + vi(2) + plain(it::kStone, 32) + plain(it::kEnderPearl, 8);
    const auto got = item::patches().wire(held.patch());
    EXPECT_EQ(Bytes(got.begin(), got.end()), wire);
    // The one on top comes out first, all of it; the last leaves a bundle like any new one: no patch.
    ItemStack out;
    ASSERT_TRUE(b.open(held));
    ASSERT_TRUE(b.take(out));
    EXPECT_EQ(is(out), (Is{it::kStone, 32}));
    ASSERT_TRUE(b.take(out));
    EXPECT_EQ(is(out), (Is{it::kEnderPearl, 8}));
    EXPECT_EQ(b.weight(), (Fraction{0, 1}));
    EXPECT_FALSE(b.take(out));
    EXPECT_EQ(b.write(held).patch(), 0u);
}

TEST(Bundle, WhatDoesNotGoIn) {
    Bundle b;
    ASSERT_TRUE(b.open(of(it::kBundle)));
    EXPECT_EQ(b.room_for(of(it::kShulkerBox)), 0u);
    EXPECT_EQ(b.room_for(of(it::kRedShulkerBox)), 0u);
    EXPECT_EQ(b.room_for({}), 0u);
    EXPECT_EQ(b.room_for(of(it::kDiamondSword)), 1u);
    // Two of what does not stack are two, though they are the same; and they are full of one.
    const ItemStack half = bundle_of({of(it::kStone, 16)});  // 5/16
    ItemStack a = half, c = half, d = half, e = half;
    EXPECT_EQ(b.insert(a), 1u);
    EXPECT_EQ(b.insert(c), 1u);
    EXPECT_EQ(b.insert(d), 1u);
    EXPECT_EQ(b.items().size(), 3u);
    EXPECT_EQ(b.insert(e), 0u) << "15/16 are taken";
    // Bundles in bundles: each a sixteenth more. Seventeen are one in another, and no eighteenth.
    ItemStack nest = of(it::kBundle);
    for (u32 i = 0; i < 16; ++i) nest = bundle_of({nest});
    ASSERT_TRUE(b.open(of(it::kBundle)));
    EXPECT_EQ(item::bundle_weight(nest), (Fraction{17, 16}));
    EXPECT_EQ(b.room_for(nest), 0u);
    // ...and all of them are read again, from what a client is sent and from a file.
    base::ByteBuf kept;
    item::write_untrusted(kept, nest);
    proto::Reader r(std::span<const u8>(kept.data, kept.len));
    ItemStack back;
    EXPECT_EQ(item::read_untrusted(r, back), item::Verdict::kOk);
    EXPECT_TRUE(item::matches(back, nest));
    // A sum of weights that is no fraction of two ints: vanilla throws where the fifth goes in, and has taken it. Here it stays.
    ASSERT_TRUE(b.open(of(it::kBundle)));
    for (const u32 size : {97u, 89u, 83u, 79u}) {
        ItemStack odd = with(of(it::kStone), comp::kMaxStackSize, vi(size));
        EXPECT_EQ(b.insert(odd), 1u);
    }
    ItemStack fifth = with(of(it::kStone), comp::kMaxStackSize, vi(73));
    EXPECT_EQ(b.insert(fifth), 0u);
    EXPECT_EQ(fifth.count(), 1u);
}

TEST(Bundle, WhatTheWheelPicks) {
    ItemStack s = bundle_of({of(it::kStone, 3), of(it::kDirt, 2), of(it::kEnderPearl, 1)});  // pearl, dirt, stone
    const ItemStack before = s;
    EXPECT_EQ(s.bundle_pick(), -1);
    item::toggle_bundle_pick(s, 1);
    EXPECT_EQ(s.bundle_pick(), 1);
    EXPECT_TRUE(item::matches(s, before)) << "no part of what the stack is";
    EXPECT_EQ(ItemStack(s).bundle_pick(), 1) << "every copy has it";
    item::toggle_bundle_pick(s, 1);
    EXPECT_EQ(s.bundle_pick(), -1) << "picked twice: not";
    for (const i32 none : {-1, -2, 3, 255, INT32_MAX, INT32_MIN}) {
        item::toggle_bundle_pick(s, 2);
        EXPECT_EQ(s.bundle_pick(), 2);
        item::toggle_bundle_pick(s, none);
        EXPECT_EQ(s.bundle_pick(), -1) << none;
    }
    ItemStack stone = of(it::kStone);
    item::toggle_bundle_pick(stone, 0);
    EXPECT_EQ(stone.bundle_pick(), -1);
    // It is what comes out, and then nothing is picked.
    item::toggle_bundle_pick(s, 1);
    Bundle b;
    ItemStack out;
    ASSERT_TRUE(b.open(s));
    ASSERT_TRUE(b.take(out));
    EXPECT_EQ(is(out), (Is{it::kDirt, 2}));
    s = b.write(s);
    EXPECT_EQ(s.bundle_pick(), -1);
    EXPECT_EQ(in(s), (Held{{it::kEnderPearl, 1}, {it::kStone, 3}}));
}

// A creative client writes any number of stacks into a bundle, four bytes each, and a click would read them one by one: beyond so
// many it is shut - too heavy for anything to go in, as in vanilla, and nothing comes out - and no more than so many are read of
// it.
TEST(Bundle, WhatHoldsTooManyIsShut) {
    const auto holding = [](u32 stacks) {
        Bytes value = vi(stacks);
        for (u32 i = 0; i < stacks; ++i) {
            const Bytes one = plain(it::kStone, 1);
            value.insert(value.end(), one.begin(), one.end());
        }
        return with(of(it::kBundle), comp::kBundleContents, value);
    };
    Bundle b;
    ItemStack out, one = of(it::kStone);
    ASSERT_TRUE(b.open(holding(item::kMostStacksRead)));
    EXPECT_FALSE(b.shut());
    EXPECT_EQ(b.items().size(), item::kMostStacksRead);
    EXPECT_EQ(b.room_for(one), 0u);
    EXPECT_TRUE(b.take(out));
    const ItemStack dense = holding(60000);
    const u64 before = item::stacks_read;
    ASSERT_TRUE(b.open(dense));
    EXPECT_TRUE(b.shut());
    EXPECT_EQ(b.insert(one), 0u);
    EXPECT_EQ(one.count(), 1u);
    EXPECT_FALSE(b.take(out));
    EXPECT_TRUE(item::matches(b.write(dense), dense));
    EXPECT_LE(item::stacks_read - before, item::kMostStacksRead + 1u);
    // In another bundle, and in something else that lies in one: the same, however deep.
    for (const ItemStack& around :
         {with(
              of(it::kBundle), comp::kBundleContents,
              vi(1) + vi(it::kBundle) + vi(1) + vi(1) + vi(0) + vi(comp::kBundleContents) +
                  [&] {
                      const auto held = item::patches().find(dense.patch(), comp::kBundleContents).value;
                      return Bytes(held.begin(), held.end());
                  }()),
          with(of(it::kBundle), comp::kBundleContents, [&] {
              Bytes arrows = vi(1024), all = vi(20);
              for (u32 i = 0; i < 1024; ++i) arrows = arrows + plain(it::kArrow, 1);
              for (u32 i = 0; i < 20; ++i)
                  all = all + vi(it::kStone) + vi(1) + vi(1) + vi(0) + vi(comp::kChargedProjectiles) + arrows;
              return all;
          }())}) {
        const u64 at = item::stacks_read;
        ASSERT_TRUE(b.open(around));
        EXPECT_TRUE(b.shut());
        EXPECT_LE(item::stacks_read - at, item::kMostStacksRead + 1u);
    }
    // ...and it goes into none (as in vanilla: it weighs more than a bundle takes).
    ASSERT_TRUE(b.open(of(it::kBundle)));
    ItemStack in = dense;
    const u64 at = item::stacks_read;
    EXPECT_EQ(b.insert(in), 0u);
    EXPECT_LE(item::stacks_read - at, item::kMostStacksRead + 1u);
    EXPECT_FALSE(b.shut());
}

// A bundle whose patch is as long as a patch may be: what comes out of it goes back into it.
TEST(Bundle, WhatCameOutOfAFullOneGoesBack) {
    // Three stones and a stick with a compound of one array of so many bytes: its type, its name, its length, what is in it, the
    // end.
    const auto with_array = [](u32 n) {
        Bytes value = vi(2) + plain(it::kStone, 3) + vi(it::kStick) + vi(1) + vi(1) + vi(0) + vi(comp::kCustomData) +
                      Bytes{10,
                            7,
                            0,
                            1,
                            'b',
                            static_cast<u8>(n >> 24),
                            static_cast<u8>(n >> 16),
                            static_cast<u8>(n >> 8),
                            static_cast<u8>(n)};
        value.resize(value.size() + n, 1);
        value.push_back(0);
        return with(of(it::kBundle), comp::kBundleContents, value);
    };
    const ItemStack full = with_array(item::kMaxPatchBytes - item::patch_bytes(with_array(0)));
    ASSERT_EQ(item::patch_bytes(full), item::kMaxPatchBytes);
    Bundle b;
    ItemStack out;
    ASSERT_TRUE(b.open(full));
    ASSERT_TRUE(b.take(out));
    EXPECT_EQ(is(out), (Is{it::kStone, 3}));
    EXPECT_EQ(b.insert(out), 3u);
    EXPECT_TRUE(out.empty());
    EXPECT_TRUE(item::matches(b.write(full), full));
    // ...what is new, and longer than the few bytes that are left, does not go in.
    ItemStack more = with(of(it::kDirt), comp::kDamage, vi(5));
    EXPECT_EQ(b.insert(more), 0u);
    // By way of a click: the slot of a helmet takes no stone.
    Clicks c;
    c.m.carried = full;
    c.right(ms::kArmorFirst);
    EXPECT_EQ(is(c.m.at(ms::kArmorFirst)), kNothing);
    EXPECT_TRUE(item::matches(c.m.carried, full));
}

// What a click on a bundle is counted for goes by what is read of it: its bytes, and every stack.
TEST(BundleClick, ItIsPaidForByTheStacks) {
    Clicks c;
    ItemStack bundle = of(it::kBundle);
    for (u32 i = 0; i < 40; ++i) {
        ItemStack one = with(of(it::kStone), comp::kCustomName, Bytes{8, 0, 1, static_cast<u8>('A' + i)});
        Bundle b;
        ASSERT_TRUE(b.open(bundle));
        ASSERT_EQ(b.insert(one), 1u);
        bundle = b.write(bundle);
    }
    c.m.inv.items[10] = bundle;
    c.m.worked();
    c.right(10);
    const u64 counted = c.m.worked();
    EXPECT_GE(counted, 40 * item::kStackReadBytes * 8);
    EXPECT_LE(counted, 400 * item::kStackReadBytes * 8);
}

// The left button with a bundle on the cursor: what lies in the slot goes in, as much as fits. The right one on an empty slot:
// what is on top comes out.
TEST(BundleClick, ABundleOnTheCursor) {
    Clicks c;
    c.m.carried = of(it::kBundle);
    c.m.inv.items[10] = of(it::kStone, 40), c.m.inv.items[11] = of(it::kStone, 40), c.m.inv.items[12] = of(it::kShulkerBox);
    c.left(10);
    EXPECT_EQ(is(c.m.at(10)), kNothing);
    EXPECT_EQ(in(c.m.carried), (Held{{it::kStone, 40}}));
    EXPECT_EQ(c.heard(), snd::kItemBundleInsert);
    c.left(11);
    EXPECT_EQ(is(c.m.at(11)), (Is{it::kStone, 16}));
    EXPECT_EQ(in(c.m.carried), (Held{{it::kStone, 64}}));
    EXPECT_EQ(c.heard(), snd::kItemBundleInsert);
    c.left(11);  // it is full
    EXPECT_EQ(is(c.m.at(11)), (Is{it::kStone, 16}));
    EXPECT_EQ(c.heard(), snd::kItemBundleInsertFail);
    c.left(12);
    EXPECT_EQ(is(c.m.at(12)), (Is{it::kShulkerBox, 1}));
    EXPECT_EQ(c.heard(), snd::kItemBundleInsertFail);
    // The right button on what is there: no click of a bundle's. The two change places (the cursor's is one).
    c.right(12);
    EXPECT_EQ(is(c.m.carried), (Is{it::kShulkerBox, 1}));
    EXPECT_EQ(in(c.m.at(12)), (Held{{it::kStone, 64}}));
    EXPECT_EQ(c.heard(), 0u);
    c.m.carried = std::exchange(c.m.inv.items[12], {});
    c.right(10);
    EXPECT_EQ(is(c.m.at(10)), (Is{it::kStone, 64}));
    EXPECT_TRUE(in(c.m.carried).empty());
    EXPECT_EQ(c.heard(), snd::kItemBundleRemoveOne);
    c.right(13);  // empty into empty: nothing, and it is not put down
    EXPECT_EQ(is(c.m.at(13)), kNothing);
    EXPECT_EQ(is(c.m.carried), (Is{it::kBundle, 1}));
    EXPECT_EQ(c.heard(), 0u);
    c.left(13);
    EXPECT_EQ(is(c.m.at(13)), (Is{it::kBundle, 1}));
    // What a slot does not take - a helmet's slot no stone - stays in the bundle, on top.
    c.m.carried = bundle_of({of(it::kStone, 3), of(it::kDirt, 2)});
    item::toggle_bundle_pick(c.m.carried, 1);
    c.right(ms::kArmorFirst);
    EXPECT_EQ(is(c.m.at(ms::kArmorFirst)), kNothing);
    EXPECT_EQ(in(c.m.carried), (Held{{it::kStone, 3}, {it::kDirt, 2}}));
    EXPECT_EQ(c.heard(), 0u);
}

TEST(BundleClick, ABundleInASlot) {
    Clicks c;
    c.m.inv.items[10] = of(it::kBundle);
    c.m.carried = of(it::kStone, 40);
    c.left(10);
    EXPECT_EQ(is(c.m.carried), kNothing);
    EXPECT_EQ(in(c.m.at(10)), (Held{{it::kStone, 40}}));
    EXPECT_EQ(c.heard(), snd::kItemBundleInsert);
    c.m.carried = of(it::kEnderPearl, 16);
    c.left(10);
    EXPECT_EQ(is(c.m.carried), (Is{it::kEnderPearl, 10}));
    EXPECT_EQ(in(c.m.at(10)), (Held{{it::kEnderPearl, 6}, {it::kStone, 40}}));
    EXPECT_EQ(c.heard(), snd::kItemBundleInsert);
    c.left(10);
    EXPECT_EQ(is(c.m.carried), (Is{it::kEnderPearl, 10}));
    EXPECT_EQ(c.heard(), snd::kItemBundleInsertFail);
    // The right button with something on the cursor is a click like any other - they change places - and what was picked is not.
    item::toggle_bundle_pick(c.m.inv.items[10], 1);
    c.right(10);
    EXPECT_EQ(is(c.m.at(10)), (Is{it::kEnderPearl, 10}));
    EXPECT_EQ(c.m.carried.bundle_pick(), -1);
    EXPECT_EQ(c.heard(), 0u);
    std::swap(c.m.carried, c.m.inv.items[10]);
    c.m.carried = {};
    // With nothing on the cursor: the one that is picked comes out, then the one on top, then none.
    item::toggle_bundle_pick(c.m.inv.items[10], 1);
    c.right(10);
    EXPECT_EQ(is(c.m.carried), (Is{it::kStone, 40}));
    EXPECT_EQ(in(c.m.at(10)), (Held{{it::kEnderPearl, 6}}));
    EXPECT_EQ(c.heard(), snd::kItemBundleRemoveOne);
    c.m.carried = {};
    c.right(10);
    EXPECT_EQ(is(c.m.carried), (Is{it::kEnderPearl, 6}));
    c.heard();
    c.m.carried = {};
    c.right(10);
    EXPECT_EQ(is(c.m.carried), kNothing) << "an empty one is not taken up by the right button";
    EXPECT_EQ(c.heard(), 0u);
    c.left(10);
    EXPECT_EQ(is(c.m.carried), (Is{it::kBundle, 1}));
    EXPECT_EQ(is(c.m.at(10)), kNothing);
}

// A drag over one slot is a click on it; a crafting grid makes its result anew of a bundle that changes in it, and once for every
// click with one, wherever that is (CraftingMenu.slotsChanged).
TEST(BundleClick, TheGridHearsOfIt) {
    Clicks c;
    c.m.craft[0] = of(it::kBundle), c.m.craft[1] = of(it::kRedDye);
    c.m.own_grid_changed({false, c.fx});
    EXPECT_EQ(is(c.m.at(ms::kResult)), (Is{it::kRedBundle, 1}));
    c.fx.clear();
    c.m.carried = of(it::kStone, 5);
    c.left(ms::kCraftFirst);
    EXPECT_EQ(in(c.m.at(ms::kResult)), (Held{{it::kStone, 5}})) << "what is dyed holds what it held";
    // The result is nobody's to put into, or to take from: what makes it is not used up.
    c.m.carried = of(it::kStone, 5);
    c.fx.clear();
    c.left(ms::kResult);
    EXPECT_EQ(is(c.m.carried), (Is{it::kStone, 5}));
    EXPECT_EQ(c.heard(), snd::kItemBundleInsertFail);
    c.m.carried = {};
    c.right(ms::kResult);
    EXPECT_EQ(is(c.m.carried), kNothing);
    EXPECT_EQ(in(c.m.at(ms::kResult)), (Held{{it::kStone, 5}}));
    EXPECT_EQ(c.heard(), 0u);
    // A bundle on the cursor takes a result, and what it is made of is used up.
    c.m.craft[0] = of(it::kOakLog, 2), c.m.craft[1] = {};
    c.m.own_grid_changed({false, c.fx});
    c.fx.clear();
    c.m.carried = of(it::kBundle);
    c.left(ms::kResult);
    EXPECT_EQ(in(c.m.carried), (Held{{it::kOakPlanks, 4}}));
    EXPECT_EQ(c.m.craft[0].count(), 1u);
    u32 told = 0;
    for (const Effect& e : c.fx) told += e.kind == Effect::kSetSlot;
    EXPECT_EQ(told, 2u) << "the log that went, and the click";
    // ...all of it, or none: three planks fit no more.
    c.m.carried = bundle_of({of(it::kStone, 61)});
    c.left(ms::kResult);
    EXPECT_EQ(in(c.m.carried), (Held{{it::kStone, 61}}));
    EXPECT_EQ(c.m.craft[0].count(), 1u);
}
