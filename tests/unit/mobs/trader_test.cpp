// SPDX-License-Identifier: GPL-3.0-or-later
// Trading (docs/conventions/trading.md): what an offer costs and which one two stacks pay for, its tag and its bytes in
// merchant_offers, what a trade set is drawn to, and the screen of a merchant. What is expected was worked out by hand from the
// jar (26.3): MerchantOffer, MerchantOffers, ItemCost, MerchantMenu, MerchantContainer, MerchantResultSlot, VillagerTrade, and
// the files of data/minecraft/villager_trade that are named.
#include <gtest/gtest.h>

#include <limits>
#include <vector>

#include "../nbt_bytes.hpp"
#include "../states.hpp"
#include "item/container.hpp"
#include "item/food.hpp"
#include "item/trading.hpp"
#include "nbt/nbt.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"
#include "server/items/inventory.hpp"
#include "server/items/trades.hpp"
#include "server/mobs/merchants.hpp"
#include "world/block.hpp"
#include "world/collide.hpp"
#include "world/dimension.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

using item::Cost;
using item::ItemStack;
using item::Offer;
using item::Offers;
using server::Effect;
using server::Effects;
using server::Menu;
namespace it = proto::gen::item;
namespace trades = server::trades;
using C = proto::sb::ContainerClick;

namespace {

Offer offer(u32 buys, i32 count, u32 gives, u32 gives_count, i32 max_uses = 4) {
    Offer o;
    o.a = Cost(buys, count);
    o.result = ItemStack(gives, gives_count);
    o.max_uses = max_uses;
    return o;
}

const ItemStack kNone;

}  // namespace

// getModifiedCostCount: "Math.clamp(basePrice + Math.max(0, Mth.floor((float) (basePrice * demand) * priceMultiplier)) +
// specialPriceDiff, 1, itemStack.getMaxStackSize())"
TEST(Trading, APriceFollowsDemandAndFavour) {
    Offer o = offer(it::kEmerald, 10, it::kDiamond, 1);
    EXPECT_EQ(o.cost_a(), 10);
    o.demand = 7, o.price_multiplier = 0.05f;  // 3.5: three more
    EXPECT_EQ(o.cost_a(), 13);
    o.add_special_price(-5);
    EXPECT_EQ(o.cost_a(), 8);
    o.demand = -100;  // (less than nothing is none)
    EXPECT_EQ(o.cost_a(), 5);
    o.special_price = -10;
    EXPECT_EQ(o.cost_a(), 1);
    o.special_price = 1000;
    EXPECT_EQ(o.cost_a(), 64);
    Offer pearls = offer(it::kEnderPearl, 12, it::kEmerald, 1);
    pearls.special_price = 100;
    EXPECT_EQ(pearls.cost_a(), 16);
    // Numbers of a tag, which may be any: they wrap as Java's ints do, and a float that is no number is nought.
    o = offer(it::kEmerald, 0x7FFFFFFF, it::kDiamond, 1);
    o.demand = 2, o.price_multiplier = 1.0f;  // -2: no more; and the price itself is more than a stack
    EXPECT_EQ(o.cost_a(), 64);
    o.special_price = 1;  // 0x80000000
    EXPECT_EQ(o.cost_a(), 1);
    o = offer(it::kEmerald, 3, it::kDiamond, 1);
    o.demand = 5, o.price_multiplier = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(o.cost_a(), 3);
}

// updateDemand: "demand = demand + uses - (maxUses - uses)"
TEST(Trading, WhatIsBoughtOftenIsWanted) {
    Offer o = offer(it::kEmerald, 1, it::kBone, 1, 12);
    o.uses = 3, o.demand = 2;
    o.update_demand();
    EXPECT_EQ(o.demand, 2 + 3 - 9);
    o.uses = 12, o.demand = 0;
    EXPECT_TRUE(o.out_of_stock() && o.needs_restock());
    o.update_demand();
    EXPECT_EQ(o.demand, 12);
}

// ItemCost.test: the item, and each component that is asked for - whatever else it has.
TEST(Trading, ACostAsksForItsComponents) {
    const ItemStack water = item::water_bottle();
    item::patches().retain(water.patch());
    const Cost cost(it::kPotion, 1, water.patch());
    EXPECT_TRUE(cost.test(water));
    EXPECT_FALSE(cost.test(ItemStack(it::kPotion, 1))) << "a potion of nothing";
    EXPECT_FALSE(cost.test(item::potion_stack(it::kSplashPotion, 0)));
    const Cost any(it::kPotion, 1);
    EXPECT_TRUE(any.test(water)) << "nothing is asked of it";
    EXPECT_FALSE(any.test(kNone));
    EXPECT_FALSE(Cost().test(kNone)) << "no cost";
}

// MerchantOffers.getRecipeFor: from the second on, the one that is chosen or none; of the first, the first that fits.
TEST(Trading, TheChosenOfferIsTheOnlyOne) {
    Offers offers{offer(it::kEmerald, 5, it::kBone, 1), offer(it::kEmerald, 2, it::kStick, 1),
                  offer(it::kEmerald, 1, it::kApple, 1)};
    offers[2].b = Cost(it::kStick, 2);
    const ItemStack three(it::kEmerald, 3), sticks(it::kStick, 2);
    EXPECT_EQ(item::offer_for(offers, three, kNone, 0), 1);
    EXPECT_EQ(item::offer_for(offers, three, kNone, 1), 1);
    EXPECT_EQ(item::offer_for(offers, three, kNone, 2), -1);
    EXPECT_EQ(item::offer_for(offers, three, sticks, 0), 2) << "one price is not paid with two stacks";
    EXPECT_EQ(item::offer_for(offers, three, ItemStack(it::kStick, 1), 2), -1);
    EXPECT_EQ(item::offer_for(offers, three, kNone, 3), 1) << "none of them: as if none was chosen";
    EXPECT_EQ(item::offer_for(offers, three, kNone, -7), 1);
    ItemStack a = three, b = sticks;
    EXPECT_TRUE(offers[2].take(a, b));
    EXPECT_EQ(a.count(), 2u);
    EXPECT_TRUE(b.empty());
    EXPECT_FALSE(offers[0].take(a, b));
    EXPECT_EQ(a.count(), 2u) << "what does not pay is not taken";
}

// MerchantOffers.CODEC, as TagValueInput reads it: what of an offer is wrong is left out, and an offer without a price or a gift
// is none.
TEST(Trading, OffersAreReadFromATagAndWritten) {
    using namespace nbt_bytes;
    const Bytes good = compound(
        {c("buy", {s("id", "minecraft:emerald"), i("count", 3)}), c("buyB", {s("id", "minecraft:stick"), i("count", 2)}),
         c("sell", {s("id", "minecraft:diamond"), i("count", 2)}), i("uses", 1), i("maxUses", 2), b("rewardExp", 0),
         i("specialPrice", static_cast<u32>(-1)), i("demand", 6), entry(5, "priceMultiplier", be32(0x3D4CCCCD)), i("xp", 9)});
    const Bytes plain = compound(
        {c("buy", {s("id", "minecraft:emerald"), i("count", 1)}), c("sell", {s("id", "minecraft:bone"), i("count", 1)})});
    const Bytes given = root(
        10, compound({l(
                "Recipes", 10,
                {good, compound({c("sell", {s("id", "minecraft:bone")})}),                    // no price
                 compound({c("buy", {s("id", "minecraft:emerald")})}),                        // no gift
                 compound({c("buy", {s("id", "emerald"), i("count", static_cast<u32>(-4))}),  // a price of 1
                           c("buyB", {s("id", "minecraft:nothing_of_it")}), s("uses", "often"), c("sell", {s("id", "bone")})}),
                 compound({c("buy", {s("id", "minecraft:emerald"), i("count", 0)}),
                           c("buyB", {s("id", "minecraft:stick"), i("count", 0)}), c("sell", {s("id", "minecraft:bone")})})})}));
    nbt::Doc doc;
    ASSERT_EQ(doc.parse(given, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    const Offers offers = item::offers_from_nbt(doc.root());
    ASSERT_EQ(offers.size(), 3u);
    const Offer& o = offers[0];
    // `buy` is a fieldOf, of which what could be read is kept; `buyB` a lenientOptionalFieldOf, which is right or not there.
    EXPECT_EQ(offers[2].a.count, 1);
    EXPECT_TRUE(offers[2].b.none());
    EXPECT_EQ(o.a.shown.item(), it::kEmerald);
    EXPECT_EQ(o.a.count, 3);
    EXPECT_EQ(o.b.shown.item(), it::kStick);
    EXPECT_EQ(o.b.count, 2);
    EXPECT_EQ(o.result.item(), it::kDiamond);
    EXPECT_EQ(o.result.count(), 2u);
    EXPECT_EQ(o.uses, 1);
    EXPECT_EQ(o.max_uses, 2);
    EXPECT_FALSE(o.reward_exp);
    EXPECT_EQ(o.special_price, -1);
    EXPECT_EQ(o.demand, 6);
    EXPECT_EQ(o.price_multiplier, 0.05f);
    EXPECT_EQ(o.xp, 9);
    EXPECT_TRUE(offers[1].b.none());
    EXPECT_EQ(offers[1].a.count, 1);
    EXPECT_EQ(offers[1].uses, 0);
    EXPECT_EQ(offers[1].max_uses, 4);
    EXPECT_TRUE(offers[1].reward_exp);

    // What is as an offer is made is not written (lenientOptionalFieldOf).
    base::ByteBuf out;
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    item::offers_to_nbt(offers, w, "Offers");
    item::offers_to_nbt({}, w, "None");
    w.end_compound();
    EXPECT_EQ(std::vector<u8>(out.data, out.data + out.len),
              root(10, compound({c("Offers", {l("Recipes", 10, {good, plain, plain})}), c("None", {})})));
}

// ClientboundMerchantOffersPacket, MerchantOffer.writeToStream, ItemCost.STREAM_CODEC
TEST(Trading, OffersOnTheWire) {
    Offers offers{offer(it::kEmerald, 300, it::kBone, 2, 7), offer(it::kStick, 1, it::kApple, 1)};
    offers[0].uses = 7, offers[0].xp = -2, offers[0].special_price = -3, offers[0].demand = 70000,
    offers[0].price_multiplier = 0.05f;
    offers[1].b = Cost(it::kEgg, 2);
    base::ByteBuf list;
    item::offers_to_wire(offers, list);
    const proto::cb::MerchantOffers p{200, {list.data, list.len}, 3, 77, true, false};
    std::vector<u8> bytes(p.bound() + 64);
    const usize n = static_cast<usize>(p.encode(bytes.data()) - bytes.data());
    ASSERT_LE(n, p.bound());
    proto::Reader r(std::span<const u8>(bytes.data(), n));
    EXPECT_EQ(r.varint(), 200u);  // containerId
    ASSERT_EQ(r.varint(), 2u);    // the offers
    EXPECT_EQ(r.varint(), it::kEmerald);
    EXPECT_EQ(r.varint(), 300u);  // as it is priced, and not as it is asked for now
    EXPECT_EQ(r.varint(), 0u);    // no components
    EXPECT_EQ(r.varint(), 2u);    // ItemStack.STREAM_CODEC: count, item, components set and taken away
    EXPECT_EQ(r.varint(), it::kBone);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_EQ(r.u8v(), 0u);  // no second cost
    EXPECT_EQ(r.u8v(), 1u);  // sold out
    EXPECT_EQ(static_cast<i32>(r.be32()), 7);
    EXPECT_EQ(static_cast<i32>(r.be32()), 7);
    EXPECT_EQ(static_cast<i32>(r.be32()), -2);
    EXPECT_EQ(static_cast<i32>(r.be32()), -3);
    EXPECT_EQ(r.f32(), 0.05f);
    EXPECT_EQ(static_cast<i32>(r.be32()), 70000);
    EXPECT_EQ(r.varint(), it::kStick);
    EXPECT_EQ(r.varint(), 1u);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_EQ(r.varint(), 1u);
    EXPECT_EQ(r.varint(), it::kApple);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_EQ(r.u8v(), 1u);
    EXPECT_EQ(r.varint(), it::kEgg);
    EXPECT_EQ(r.varint(), 2u);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_EQ(r.u8v(), 0u);
    EXPECT_EQ(static_cast<i32>(r.be32()), 0);
    EXPECT_EQ(static_cast<i32>(r.be32()), 4);
    EXPECT_EQ(static_cast<i32>(r.be32()), 1);
    EXPECT_EQ(static_cast<i32>(r.be32()), 0);
    EXPECT_EQ(r.f32(), 0.0f);
    EXPECT_EQ(static_cast<i32>(r.be32()), 0);
    EXPECT_EQ(r.varint(), 3u);   // villagerLevel
    EXPECT_EQ(r.varint(), 77u);  // villagerXp
    EXPECT_EQ(r.u8v(), 1u);      // showProgress
    EXPECT_EQ(r.u8v(), 0u);      // canRestock
    EXPECT_TRUE(r.done());
}

TEST(Trading, WhichTradeAClientChooses) {
    const u8 body[] = {0x83, 0x01};
    proto::Reader r(body, sizeof body);
    EXPECT_EQ(proto::sb::SelectTrade::decode(r).item, 131);
    EXPECT_TRUE(r.done());
}

// addOffersFromItemListingsWithoutDuplicates, of draws that are all nought: each time the first of those that are left.
TEST(Trading, ATradeSetIsDrawn) {
    const ItemStack no_tool;
    server::loot::Context ctx{world::kAir,
                              &no_tool,
                              false,
                              nullptr,
                              [](void*, i32) { return world::kAir; },
                              [](void*) { return 0.0f; },
                              [](void*, u32) { return 0u; }};
    ctx.next_bool = [](void*) { return false; };
    const u32 buying = trades::wandering_set(0);
    EXPECT_EQ(trades::set_name(buying), "minecraft:trade_set/wandering_trader/buying");
    EXPECT_EQ(trades::find_set("minecraft:trade_set/wandering_trader/buying"), buying);
    EXPECT_EQ(trades::find_set("minecraft:trade_set/nobody"), trades::kNoSet);
    Offers offers;
    trades::add_offers(ctx, buying, trades::kNoKind, offers);
    ASSERT_EQ(offers.size(), 2u);  // `amount`
    // wandering_trader/water_bottle_emerald: one with the potion of water for an emerald, twice
    EXPECT_TRUE(offers[0].a.test(item::water_bottle()));
    EXPECT_FALSE(offers[0].a.test(ItemStack(it::kPotion, 1)));
    EXPECT_EQ(offers[0].result.item(), it::kEmerald);
    EXPECT_EQ(offers[0].result.count(), 1u);
    EXPECT_EQ(offers[0].max_uses, 2);
    EXPECT_EQ(offers[0].price_multiplier, 0.05f);
    // ...water_bucket_emerald: a bucket for two
    EXPECT_EQ(offers[1].a.shown.item(), it::kWaterBucket);
    EXPECT_EQ(offers[1].result.count(), 2u);
    trades::add_offers(ctx, trades::wandering_set(1), trades::kNoKind, offers);
    ASSERT_EQ(offers.size(), 4u);
    EXPECT_EQ(offers[2].result.item(), it::kPackedIce);  // emerald_packed_ice, six times
    EXPECT_EQ(offers[2].max_uses, 6);
    trades::add_offers(ctx, trades::wandering_set(2), trades::kNoKind, offers);
    ASSERT_EQ(offers.size(), 9u);
    EXPECT_EQ(offers[4].result.item(), it::kWhiteDye);  // emerald_white_dye: three for one, twelve times
    EXPECT_EQ(offers[4].result.count(), 3u);
    EXPECT_EQ(offers[4].max_uses, 12);
    // A profession has five levels, and nothing sells on any other.
    EXPECT_NE(trades::set_of(1, 1), trades::kNoSet);
    EXPECT_EQ(trades::set_of(1, 0), trades::kNoSet);
    EXPECT_EQ(trades::set_of(1, 6), trades::kNoSet);
    EXPECT_EQ(trades::set_of(200, 1), trades::kNoSet);
}

namespace {

// MerchantMenu: 0 and 1 are the payments, 2 the result, 3 .. 29 the inventory, 30 .. 38 the hotbar.
struct Counter {
    Menu m;
    Effects fx;
    server::Containers c;
    Offers offers;
    explicit Counter(Offers of) : offers(std::move(of)) {
        c.offers = &offers;
        m.open(Menu::Kind::kMerchant, 5);
    }
    Menu::Ctx cx() { return {false, fx, c}; }
    void click(i32 slot, u32 how = C::kPickup) { m.click(slot, 0, how, cx()); }
    void pays(i32 slot, const ItemStack& s) {
        m.inv.items[9] = s;  // (the first of the inventory's: slot 3)
        click(3), click(slot);
    }
    std::pair<u32, u32> at(i32 slot) {
        m.send_changes(scratch, proto::kNoCompression, c);  // binds the containers for at()
        const ItemStack& s = m.at(slot);
        return {s.item(), s.count()};
    }
    u32 count(u8 effect) {
        u32 n = 0;
        for (const Effect& e : fx) n += static_cast<u8>(e.kind) == effect;
        return n;
    }
    base::ByteBuf scratch;
};
using Is = std::pair<u32, u32>;
constexpr Is kEmpty{0, 0};
constexpr u8 kTraded = static_cast<u8>(Effect::kTraded), kUpdated = static_cast<u8>(Effect::kTradeUpdated);

}  // namespace

TEST(MerchantMenu, APaymentShowsWhatItBuysAndATradeTakesIt) {
    Counter t({offer(it::kEmerald, 3, it::kDiamond, 2, 2)});
    EXPECT_EQ(t.m.slot_count(), 39);
    t.pays(0, ItemStack(it::kEmerald, 8));
    EXPECT_EQ(t.at(0), Is(it::kEmerald, 8));
    EXPECT_EQ(t.at(2), Is(it::kDiamond, 2));
    EXPECT_EQ(t.count(kUpdated), 1u);  // notifyTradeUpdated
    t.click(2);
    EXPECT_EQ(t.at(0), Is(it::kEmerald, 5));
    EXPECT_EQ(t.at(2), Is(it::kDiamond, 2));
    EXPECT_EQ(t.offers[0].uses, 1);
    EXPECT_EQ(t.count(kTraded), 1u);
    t.click(2);
    EXPECT_EQ(t.at(0), Is(it::kEmerald, 2));
    EXPECT_EQ(t.at(2), kEmpty) << "sold out";
    t.click(2);
    EXPECT_EQ(t.offers[0].uses, 2);
    EXPECT_EQ(t.count(kTraded), 2u);
}

// "buyA = getItem(0), and if that is empty getItem(1)"; two that pay for nothing the one way round are tried the other.
TEST(MerchantMenu, WhicheverWayRoundThePaymentLies) {
    Counter t({offer(it::kEmerald, 1, it::kApple, 1)});
    t.offers[0].b = Cost(it::kStick, 2);
    t.pays(0, ItemStack(it::kStick, 5));
    EXPECT_EQ(t.at(2), kEmpty);
    t.pays(1, ItemStack(it::kEmerald, 2));
    EXPECT_EQ(t.at(2), Is(it::kApple, 1));
    t.click(2);
    EXPECT_EQ(t.at(0), Is(it::kStick, 3));
    EXPECT_EQ(t.at(1), Is(it::kEmerald, 1));
    Counter second({offer(it::kEmerald, 1, it::kApple, 1)});
    second.pays(1, ItemStack(it::kEmerald, 1));
    EXPECT_EQ(second.at(2), Is(it::kApple, 1));
}

// A shift-click buys for as long as there is a payment (doClick: QUICK_MOVE) - and what is moved out of the inventory by one goes
// to no payment slot (MerchantMenu.quickMoveStack: from the inventory to the hotbar and back).
TEST(MerchantMenu, AShiftClickBuysAllItCan) {
    Counter t({offer(it::kEmerald, 3, it::kDiamond, 2, 9)});
    t.pays(0, ItemStack(it::kEmerald, 10));
    t.click(2, C::kQuickMove);
    EXPECT_EQ(t.at(0), Is(it::kEmerald, 1));
    EXPECT_EQ(t.offers[0].uses, 3);
    EXPECT_EQ(t.count(kTraded), 3u);
    u32 diamonds = 0;
    for (i32 i = 3; i < 39; ++i)
        if (t.at(i).first == it::kDiamond) diamonds += t.at(i).second;
    EXPECT_EQ(diamonds, 6u);
    t.m.inv.items[9] = ItemStack(it::kEmerald, 5);
    t.click(3, C::kQuickMove);
    EXPECT_EQ(t.at(0), Is(it::kEmerald, 1));
    EXPECT_EQ(t.at(3), kEmpty);
}

// handleSelectTrade: what lies there goes back, and what the chosen one costs comes - as much of it as a stack holds.
TEST(MerchantMenu, AChosenTradeIsPaidFromTheInventory) {
    Counter t({offer(it::kEmerald, 3, it::kDiamond, 1), offer(it::kStick, 2, it::kBone, 1)});
    t.pays(0, ItemStack(it::kEmerald, 8));
    t.m.inv.items[10] = ItemStack(it::kStick, 40), t.m.inv.items[12] = ItemStack(it::kStick, 40);
    t.m.select_trade(1, t.cx());
    EXPECT_EQ(t.at(0), Is(it::kStick, 64));
    EXPECT_EQ(t.at(4), kEmpty);
    EXPECT_EQ(t.at(6), Is(it::kStick, 16));
    EXPECT_EQ(t.at(2), Is(it::kBone, 1));
    EXPECT_EQ(t.at(38), Is(it::kEmerald, 8));  // moveItemStackTo(..., 3, 39, true): from behind
    for (const i32 none : {-1, 2, 0x7FFFFFFF}) {
        t.m.select_trade(none, t.cx());
        EXPECT_EQ(t.at(0), Is(it::kStick, 64)) << none;
    }
    t.m.select_trade(0, t.cx());
    EXPECT_EQ(t.at(0), Is(it::kEmerald, 8));
    EXPECT_EQ(t.at(2), Is(it::kDiamond, 1));
}

// MerchantContainer.setItem: "itemStack.limitSize(getMaxStackSize(itemStack))", of the result too. The offer keeps what it says.
TEST(MerchantMenu, WhatIsSoldIsAStackAtTheMost) {
    Counter t({offer(it::kEmerald, 1, it::kDiamondSword, 5), offer(it::kStick, 1, it::kEnderPearl, 40)});
    t.pays(0, ItemStack(it::kEmerald, 1));
    EXPECT_EQ(t.at(2), Is(it::kDiamondSword, 1));
    EXPECT_EQ(t.offers[0].result.count(), 5u);
    t.m.inv.items[10] = ItemStack(it::kStick, 1);
    t.m.select_trade(1, t.cx());
    EXPECT_EQ(t.at(2), Is(it::kEnderPearl, 16));
}

// A shift-click with room for no more, and one that sells out in the middle.
TEST(MerchantMenu, AShiftClickEndsWhereThereIsNoRoomOrNothingLeft) {
    Counter t({offer(it::kEmerald, 1, it::kDiamondSword, 1, 9)});
    t.pays(0, ItemStack(it::kEmerald, 9));
    for (ItemStack& s : t.m.inv.items) s = ItemStack(it::kDirt, 64);
    t.m.inv.items[20] = {};
    t.click(2, C::kQuickMove);
    EXPECT_EQ(t.offers[0].uses, 1);
    EXPECT_EQ(t.at(0), Is(it::kEmerald, 8));
    EXPECT_EQ(t.at(2), Is(it::kDiamondSword, 1));
    Counter few({offer(it::kEmerald, 1, it::kBone, 1, 3)});
    few.pays(0, ItemStack(it::kEmerald, 9));
    few.click(2, C::kQuickMove);
    EXPECT_EQ(few.offers[0].uses, 3);
    EXPECT_EQ(few.at(0), Is(it::kEmerald, 6));
    EXPECT_EQ(few.at(2), kEmpty);
}

// Offers that take the place of others (Game::drop_offers, set_offers): the result that shows was the old one's, and is not to be
// had for the price of the new.
TEST(MerchantMenu, AResultGoesWithItsOffer) {
    Counter t({offer(it::kEmerald, 9, it::kDiamond, 1)});
    t.pays(0, ItemStack(it::kEmerald, 9));
    EXPECT_EQ(t.at(2), Is(it::kDiamond, 1));
    t.offers = {offer(it::kEmerald, 1, it::kBone, 1)};
    t.m.forget_trade();
    EXPECT_EQ(t.at(2), kEmpty);
    t.click(2);
    EXPECT_EQ(t.offers[0].uses, 0);
    EXPECT_EQ(t.at(0), Is(it::kEmerald, 9));
    t.m.update_trade(t.cx());  // (Game::show_offers)
    EXPECT_EQ(t.at(2), Is(it::kBone, 1));
}

// SimpleContainer.addItem, setItem: an empty slot takes all, and keeps a stack of it.
TEST(Trading, WhatOneCarries) {
    ItemStack carried[3];
    EXPECT_TRUE(item::add_to(carried, ItemStack(it::kBread, 40)).empty());
    EXPECT_TRUE(item::add_to(carried, ItemStack(it::kBread, 40)).empty());
    EXPECT_EQ(carried[0].count(), 64u);
    EXPECT_EQ(carried[1].count(), 16u);
    EXPECT_TRUE(item::add_to(carried, ItemStack(it::kDiamondSword, 5)).empty()) << "(what is over is gone)";
    EXPECT_EQ(carried[2].count(), 1u);
    EXPECT_FALSE(item::can_add_to(carried, ItemStack(it::kDirt, 1)));
    EXPECT_TRUE(item::can_add_to(carried, ItemStack(it::kBread, 64)));
    EXPECT_EQ(item::add_to(carried, ItemStack(it::kBread, 64)).count(), 16u);
}

// Whoever clicked while a map was looked for has clicked for two hundred ticks: what is found later opens nothing.
TEST(Trading, AClickWaitsForItsMapsSoLongAndNoLonger) {
    server::Merchant::Asker asker;
    EXPECT_FALSE(asker.stands(0)) << "nobody clicked";
    asker.who = 7, asker.tick = 1000;
    EXPECT_TRUE(asker.stands(1000));
    EXPECT_TRUE(asker.stands(1200));
    EXPECT_FALSE(asker.stands(1201));
}

// What a trader's place and a golem's are asked (WanderingTraderSpawner.hasEnoughSpace, SpawnUtil.Strategy):
// "getCollisionShape(level, pos).isEmpty()", to nobody in particular - PowderSnowBlock's is empty, ScaffoldingBlock's is its
// whole shape.
TEST(Trading, PowderSnowIsRoomForWhoeverComes) {
    world::FlatGenerator gen(-64, 24, world::FlatGenerator::default_layers(), 39);
    world::Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    const auto empty = [&](const char* block) {
        EXPECT_TRUE(dim.set_block(8, -60, 8, state_of(block))) << block;
        const world::Reach r = world::collision_reach(dim, 8, -60, 8);
        return r.low > r.high;
    };
    EXPECT_TRUE(empty("minecraft:powder_snow"));
    EXPECT_TRUE(empty("minecraft:short_grass"));
    EXPECT_FALSE(empty("minecraft:scaffolding"));
    EXPECT_FALSE(empty("minecraft:oak_fence"));
    EXPECT_FALSE(empty("minecraft:stone"));
}
