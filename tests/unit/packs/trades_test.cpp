// SPDX-License-Identifier: GPL-3.0-or-later
// What merchants sell, as packs say it (server/packs/read/trades.cpp, server/items/trade_stock.hpp, of_the_start.hpp).
//
// The oracle here is asked of what is *made* of a file as well as of what stands in it: what a trade does to what it gives are
// loot functions, compiled rows on one side and a tree on the other, and what the two draw from one source has to be the same
// offers, draw for draw.
//
// What no file of the jar's says, and has a test of its own below: a price or a gift with components but a potion's; a count that
// is another thing than a number; `max_uses`, `xp`, `reputation_discount` and `amount` that are drawn, less than nought, or
// more than anything; a list of trades in the place of a tag; `allow_duplicates`; no `random_sequence`; a predicate of a trade
// that is not a villager's kind; names of what a `/reload` reads; what the context has not.
#include <cmath>
#include <memory>

#include "../loot_world.hpp"
#include "item/codec.hpp"
#include "item/components.hpp"
#include "numbers.hpp"
#include "oracle.hpp"
#include "proto/tags.hpp"
#include "server/items/loot.hpp"
#include "server/items/trade_stock.hpp"
#include "server/items/trades.hpp"
#include "server/packs/library.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_STATIC_IDS_HPP
#include PROTO_GEN_TRADES_HPP

using namespace pack_numbers;
namespace rows = proto::gen::trades;
namespace component = item::component;
namespace it = proto::gen::item;
namespace trades = server::trades;
using item::ItemStack;
using item::Offer;
using item::Offers;
using Stock = std::shared_ptr<const trades::Stock>;

namespace {

constexpr u32 kKinds = 7;  // of villager (villager_type)

// The level a merchant sells in: who it is, and whether a map leads anywhere.
struct Market : LootWorld {
    u8 kind = trades::kNoKind;
    bool leads = true;
    Market() { all[1] = {}; }
    bool entity_component(u32, u32 type, base::ByteBuf& value) override {
        if (type != component::kVillagerVariant || kind == trades::kNoKind) return false;
        value.append(&kind, 1);
        return true;
    }
    static ItemStack map(const ItemStack& stack) {
        const u8 number = 0;
        item::PatchBuilder patch(stack.patch());
        patch.set(component::kMapId, {&number, 1});
        item::PatchId id = 0;
        return patch.build(id) == item::Verdict::kOk ? ItemStack(stack.item(), stack.count(), id) : stack;
    }
    ItemStack make_map(const ItemStack& stack, const MapWanted&, const double (&)[3]) override {
        return leads ? map(stack) : stack;
    }
};
using Random = worldgen::XoroshiroRandom;

Offers sold(const trades::Stock& stock, u32 set, Market& in, Random& random, i64* left = nullptr) {
    in.own = {server::kWorkOfTheGame};
    server::LootContext ctx{in,
                            {&random, [](void* r, i32 bound) { return static_cast<Random*>(r)->next_int(bound); },
                             [](void* r) { return static_cast<Random*>(r)->next_float(); }},
                            [](void* r) { return static_cast<Random*>(r)->next_boolean(); }};
    ctx.of(server::LootTarget::kThis) = 1;
    ctx.has_origin = ctx.priced = true;
    Offers out;
    trades::add_offers(stock, set, ctx, out);
    if (left) *left = in.own.left;
    return out;
}
// ...and the program's rows.
Offers sold_by_the_rows(u32 set, u8 kind, bool leads, Random& random) {
    const ItemStack no_tool;
    server::loot::Context ctx{
        world::kAir,
        &no_tool,
        false,
        &random,
        [](void*, i32) { return world::kAir; },
        [](void* r) { return static_cast<Random*>(r)->next_float(); },
        [](void* r, u32 bound) { return static_cast<u32>(static_cast<Random*>(r)->next_int(static_cast<i32>(bound))); }};
    ctx.next_bool = [](void* r) { return static_cast<Random*>(r)->next_boolean(); };
    ctx.biome = 0;
    ctx.make_map = leads ? +[](void*, u32, const ItemStack& stack) { return Market::map(stack); }
                         : +[](void*, u32, const ItemStack& stack) { return stack; };
    Offers out;
    trades::add_offers(ctx, set, kind, out);
    return out;
}

// A trade as a row of the program's says it. (`funcs`, `nfuncs`: rows of the loot tables'; what they do is held to these by what
// is drawn. Here: whether there are any.)
rows::Trade row_of(const trades::StockedTrade& t) {
    const auto exactly = [](const server::LootNumber& n) {
        EXPECT_EQ(n.kind, server::LootNumber::kConstant);
        return static_cast<unsigned char>(n.value);
    };
    rows::Trade out{};
    out.a = t.wants.item, out.a_count = exactly(t.wants.count), out.a_potion = proto::gen::loot::kNone;
    if (!t.wants.values.empty()) {
        EXPECT_EQ(t.wants.values.size(), 1u);
        const auto& [type, value] = t.wants.values[0];
        EXPECT_EQ(type, component::kPotionContents);
        proto::Reader in(value);
        EXPECT_EQ(in.u8v(), 1u);
        out.a_potion = static_cast<unsigned short>(in.varint());
        EXPECT_EQ(in.u8v() + in.u8v() + in.u8v(), 0u);  // no colour, no effects, no name
    }
    if (!t.more.empty()) {
        out.b = t.more[0].item, out.b_count = exactly(t.more[0].count);
        EXPECT_TRUE(t.more[0].values.empty());
    }
    out.gives = t.gives, out.gives_count = t.gives_count;
    EXPECT_EQ(t.gives_patch, (std::vector<u8>{0, 0}));
    out.nfuncs = t.modifier.empty() ? 0 : 1;
    if (!t.merchant.empty()) {
        Market market;
        Random random(1, 2);
        server::LootContext ctx{market, {&random, nullptr, nullptr}, nullptr};
        ctx.of(server::LootTarget::kThis) = 1;
        ctx.has_origin = true;
        for (market.kind = 0; market.kind < kKinds; ++market.kind)
            out.kinds = static_cast<unsigned char>(out.kinds | (server::holds(t.merchant[0], ctx) ? 1u << market.kind : 0u));
        EXPECT_NE(out.kinds, 0);
    }
    out.max_uses = exactly(t.max_uses), out.xp = exactly(t.xp);
    out.doubles = !t.doubles.empty();
    if (out.doubles) {
        const proto::gen::loot::List& of = proto::gen::loot::kLists[rows::kDoubled];
        EXPECT_TRUE(std::equal(t.doubles.begin(), t.doubles.end(), proto::gen::loot::kRefs + of.first,
                               proto::gen::loot::kRefs + of.first + of.n));
    }
    EXPECT_EQ(t.discount.kind, server::LootNumber::kConstant);
    out.discount = t.discount.part;
    return out;
}
std::vector<rows::Trade> rows_of(const trades::Stock& stock, usize from) {
    std::vector<rows::Trade> out;
    for (usize i = from; i < stock.trades.size(); ++i) {
        EXPECT_NE(stock.trades[i], nullptr) << i;
        if (stock.trades[i]) out.push_back(row_of(*stock.trades[i]));
    }
    return out;
}
std::vector<rows::Trade> rows_of_the_jar() {
    std::vector<rows::Trade> out(std::begin(rows::kTrades), std::end(rows::kTrades));
    for (rows::Trade& t : out) t.funcs = 0, t.nfuncs = t.nfuncs != 0;
    return out;
}
void sets_are_the_jars(const trades::Stock& stock, usize from) {
    ASSERT_EQ(stock.sets.size(), from + std::size(rows::kSets));
    for (usize i = 0; i < std::size(rows::kSets); ++i) {
        const trades::Stock::Set& s = stock.sets[from + i];
        const rows::Set& own = rows::kSets[i];
        EXPECT_TRUE(s.there && !s.twice) << own.sequence;
        EXPECT_EQ(s.sequence, own.sequence);
        EXPECT_EQ("minecraft:trade_set/" + s.tag.substr(s.tag.find(':') + 1), own.sequence);
        EXPECT_EQ(s.amount.kind, server::LootNumber::kConstant);
        EXPECT_EQ(s.amount.value, own.amount) << own.sequence;
        EXPECT_TRUE(std::equal(s.trades.begin(), s.trades.end(), rows::kRefs + own.first, rows::kRefs + own.first + own.n))
            << own.sequence;
    }
}

}  // namespace

// ---------------------------------------------------------------------------- the oracle

TEST(PackTrades, OfTheJarsFilesItMakesTheProgramsRows) {
    oracle::Jar jar;
    Once made;
    read_trades(jar.reading(), made);
    ASSERT_NE(made.start.trades, nullptr);
    EXPECT_TRUE(oracle::same_rows<rows::Trade>(rows_of(*made.start.trades, 0), rows_of_the_jar(), reg::villager_trade::names()));
    sets_are_the_jars(*made.start.trades, 0);
}
TEST(PackTrades, OfTheSameFilesInAPackItMakesTheSameRows) {
    oracle::Twice twice({"villager_trade", "trade_set"});
    Once made;
    read_trades(twice.reading(), made);
    ASSERT_NE(made.start.trades, nullptr);
    ASSERT_EQ(made.start.trades->trades.size(), std::size(rows::kTrades) * 2);
    EXPECT_TRUE(oracle::same_rows<rows::Trade>(rows_of(*made.start.trades, std::size(rows::kTrades)), rows_of_the_jar(),
                                               reg::villager_trade::names()));
    sets_are_the_jars(*made.start.trades, std::size(rows::kSets));
}

// Every set of the jar's, for every kind of villager and for who is none, where maps lead somewhere and where they do not: the
// same offers, and the source stands where it stood.
TEST(PackTrades, WhatIsDrawnIsWhatTheRowsDraw) {
    oracle::Jar jar;
    Once made;
    read_trades(jar.reading(), made);
    ASSERT_NE(made.start.trades, nullptr);
    usize offers = 0, maps = 0, dearer = 0;
    i64 dearest = 0;
    for (u32 set = 0; set < trades::set_count(); ++set)
        for (u32 seed = 0; seed < 64; ++seed) {
            Market market;
            market.kind = seed % 8 == kKinds ? trades::kNoKind : static_cast<u8>(seed % 8);
            market.leads = seed % 3 != 0;
            Random mine(seed * 0x9E3779B97F4A7C15ull + set, 77), rows_own = mine;
            i64 left = 0;
            const Offers of_the_rows = sold_by_the_rows(set, market.kind, market.leads, rows_own);
            const Offers of_the_files = sold(*made.start.trades, set, market, mine, &left);
            ASSERT_EQ(of_the_files.size(), of_the_rows.size()) << trades::set_name(set) << ", seed " << seed;
            for (usize i = 0; i < of_the_rows.size(); ++i) {
                ASSERT_EQ(of_the_files[i], of_the_rows[i]) << trades::set_name(set) << ", seed " << seed << ", offer " << i;
                maps += item::effective(of_the_rows[i].result, component::kMapId).state == item::Patches::State::kSet;
                dearer +=
                    item::effective(of_the_rows[i].result, component::kStoredEnchantments).state == item::Patches::State::kSet;
            }
            ASSERT_EQ(mine.next_int(1 << 30), rows_own.next_int(1 << 30)) << trades::set_name(set) << ", seed " << seed;
            offers += of_the_rows.size();
            dearest = std::max(dearest, server::kWorkOfTheGame - left);
        }
    EXPECT_GT(offers, 5000u);
    EXPECT_GT(maps, 50u);
    EXPECT_GT(dearer, 50u);
    EXPECT_LT(dearest, server::kWorkOfTheGame / 8) << "what a set of the jar's costs at the most";
}

// ---------------------------------------------------------------------------- packs

namespace {

struct PackTrade : PackNumbers {
    std::unique_ptr<Run> registries;
    std::vector<Problems::Wrong> wrong;

    Stock read(const Strings& on) {
        registries.reset(), registries = run(on);  // (the last are taken back first, or they stay for the next test)
        const Resources files = laid(on);
        const Numbers numbers;
        Problems problems(files);
        Once made;
        read_trades(Reading{files, numbers, problems, {}}, made);
        wrong = problems.all();
        return made.start.trades;
    }
    static std::string trade(const std::string& wants, const std::string& gives, const std::string& more = {}) {
        return "{\"wants\":" + wants + ",\"gives\":" + gives + more + "}";
    }
    static u32 number(std::string_view id) { return reg::find(reg::registries[reg::villager_trade::kRegistry], id); }
    static u32 set(std::string_view id) { return reg::find(reg::registries[reg::trade_set::kRegistry], id); }
    std::string why(std::string_view id) const {
        for (const Problems::Wrong& w : wrong)
            if (w.id == id) return w.what;
        return {};
    }
};
const std::string kOneEmerald = "{\"id\":\"emerald\"}";

}  // namespace

TEST_F(PackTrade, WithoutOneThereIsNothing) {
    put("a", {"x/jukebox_song/other.json"});
    EXPECT_EQ(read({"a"}), nullptr);
}

// One of the jar's sets is a list of a pack's: a trade with everything in it that none of the jar's has, and one with nothing.
TEST_F(PackTrade, AFarmerSellsWhatAPackSays) {
    const std::string named =
        "{\"id\":\"stick\",\"count\":3,\"components\":{\"minecraft:repair_cost\":4,\"minecraft:max_stack_size\":7}}";
    put("a",
        {"x/villager_trade/much.json=" +
             trade("{\"id\":\"dirt\",\"count\":{\"type\":\"uniform\",\"min\":70,\"max\":80},\"components\":{\"repair_cost\":9}}",
                   named,
                   ",\"additional_wants\":{\"id\":\"diamond_sword\",\"count\":5},\"max_uses\":-3,\"xp\":-1,\"reputation_"
                   "discount\":-0.5"),
         "x/villager_trade/little.json=" + trade(kOneEmerald, "\"apple\""),
         "minecraft/trade_set/farmer/level_1.json={\"trades\":[\"x:much\",\"x:little\"],\"amount\":5}"});
    const Stock stock = read({"a"});
    ASSERT_NE(stock, nullptr);
    EXPECT_TRUE(wrong.empty()) << wrong[0].what;
    EXPECT_EQ(number("x:little"), rows::kSets[0].sequence.empty() ? 0u : reg::villager_trade::kCount);
    const u32 farmer = trades::find_set("minecraft:trade_set/farmer/level_1");
    EXPECT_EQ(farmer, set("minecraft:farmer/level_1"));
    EXPECT_EQ(stock->sets[farmer].sequence, "");
    Market market;
    Random random(3, 4);
    const Offers offers = sold(*stock, farmer, market, random);
    ASSERT_EQ(offers.size(), 2u) << "none twice";
    const Offer& much = offers[offers[0].a.shown.item() == it::kDirt ? 0 : 1];
    const Offer& little = offers[&much == &offers[0] ? 1 : 0];
    EXPECT_EQ(much.a.count, 64) << "no more than a stack of it";
    ItemStack dirt(it::kDirt, 64);
    EXPECT_FALSE(much.a.test(dirt));
    item::PatchBuilder patch;
    const u8 nine = 9;
    patch.set(component::kRepairCost, {&nine, 1});
    item::PatchId id = 0;
    ASSERT_EQ(patch.build(id), item::Verdict::kOk);
    EXPECT_TRUE(much.a.test(ItemStack(it::kDirt, 64, id)));
    EXPECT_EQ(much.b.shown.item(), it::kDiamondSword);
    EXPECT_EQ(much.b.count, 1) << "...and a sword is one";
    EXPECT_EQ(much.result.item(), it::kStick);
    EXPECT_EQ(much.result.count(), 3u);
    EXPECT_EQ(much.result.max_stack(), 7u);
    EXPECT_EQ(much.max_uses, 1);
    EXPECT_EQ(much.xp, 0);
    EXPECT_EQ(much.price_multiplier, 0.0f);
    EXPECT_FALSE(std::signbit(much.price_multiplier));
    // VillagerTrade.CODEC: what is left out
    EXPECT_EQ(little.a.count, 1);
    EXPECT_TRUE(little.b.none());
    EXPECT_EQ(little.result.item(), it::kApple);
    EXPECT_EQ(little.max_uses, 4);
    EXPECT_EQ(little.xp, 1);
    EXPECT_EQ(little.price_multiplier, 0.0f);
}

// addOffersFromItemListings: with duplicates a trade stays in the draw for as long as something comes of it.
TEST_F(PackTrade, ATradeMayBeSoldTwice) {
    const std::string never = ",\"merchant_predicate\":{\"type\":\"random_chance\",\"chance\":0}";
    put("a",
        {"x/villager_trade/one.json=" + trade(kOneEmerald, "\"apple\""),
         "x/villager_trade/none.json=" + trade(kOneEmerald, "\"bone\"", never),
         "x/villager_trade/free.json=" + trade("{\"id\":\"emerald\",\"count\":0}", "\"bone\""),
         "x/villager_trade/swords.json=" + trade(kOneEmerald, "{\"id\":\"diamond_sword\",\"count\":2}"),
         "x/trade_set/s.json={\"trades\":[\"x:none\",\"x:one\",\"x:free\",\"x:swords\"],\"amount\":6,\"allow_duplicates\":true}",
         "x/trade_set/endless.json={\"trades\":\"x:one\",\"amount\":2147483647,\"allow_duplicates\":true}",
         "x/trade_set/less.json={\"trades\":\"x:one\",\"amount\":-1}", "x/trade_set/nothing.json={\"trades\":[],\"amount\":1}"});
    const Stock stock = read({"a"});
    ASSERT_NE(stock, nullptr);
    EXPECT_TRUE(wrong.empty()) << wrong[0].what;
    Market market;
    Random random(3, 4);
    const Offers offers = sold(*stock, set("x:s"), market, random);
    ASSERT_EQ(offers.size(), 6u);
    for (const Offer& o : offers) EXPECT_EQ(o.result.item(), it::kApple);
    i64 left = -1;
    const Offers endless = sold(*stock, set("x:endless"), market, random, &left);
    EXPECT_EQ(left, 0);
    EXPECT_GT(endless.size(), 500u);
    EXPECT_LT(endless.size(), 4000u) << "what one draw may cost is the end of it";
    EXPECT_TRUE(sold(*stock, set("x:less"), market, random).empty());
    EXPECT_TRUE(sold(*stock, set("x:nothing"), market, random).empty());
    EXPECT_TRUE(sold(*stock, 60'000, market, random).empty());
}

// ADDITIONAL_TRADE_COST: what a modifier says it is dearer by is taken off it and put on the price - twice for some enchantments.
TEST_F(PackTrade, AnEnchantmentHasItsPrice) {
    const auto book = [](const std::string& more) {
        return trade("{\"id\":\"emerald\",\"count\":0}", "\"book\"",
                     ",\"given_item_modifier\":{\"type\":\"enchant_with_levels\",\"levels\":20,\"options\":\"unbreaking\","
                     "\"include_additional_cost_component\":true}" +
                         more);
    };
    put("a", {"x/villager_trade/a.json=" + book(""),
              "x/villager_trade/b.json=" + book(",\"double_trade_price_enchantments\":[\"unbreaking\"]"),
              "x/villager_trade/c.json=" + book(",\"double_trade_price_enchantments\":\"mending\""),
              "x/trade_set/a.json={\"trades\":\"x:a\",\"amount\":1}", "x/trade_set/b.json={\"trades\":\"x:b\",\"amount\":1}",
              "x/trade_set/c.json={\"trades\":\"x:c\",\"amount\":1}"});
    const Stock stock = read({"a"});
    ASSERT_NE(stock, nullptr);
    EXPECT_TRUE(wrong.empty()) << wrong[0].what;
    for (const auto& [of, price] : {std::pair{"x:a", 20}, {"x:b", 40}, {"x:c", 20}}) {
        Market market;
        Random random(3, 4);
        const Offers offers = sold(*stock, set(of), market, random);
        ASSERT_EQ(offers.size(), 1u) << of;
        EXPECT_EQ(offers[0].a.count, price) << of;
        EXPECT_EQ(offers[0].result.item(), it::kEnchantedBook);
        EXPECT_EQ(item::effective(offers[0].result, component::kAdditionalTradeCost).state, item::Patches::State::kInherit);
    }
}

// What is none, and why: each is left out, and what is beside it is there. (A vanilla server of 26.3 that was given these files
// - 2026-12-27 - did not start, and named these. What 26.4 only warns of is in WhatIsOnlyWarnedOf: read from the jar.)
TEST_F(PackTrade, WhatIsNoTrade) {
    const std::string apple = "\"apple\"";
    const auto with = [&](const std::string& more) { return trade(kOneEmerald, apple, "," + more); };
    const auto doing = [&](const std::string& function) { return with("\"given_item_modifier\":" + function); };
    const auto if_it = [&](const std::string& condition) { return with("\"merchant_predicate\":" + condition); };
    const std::vector<std::pair<std::string, std::string>> none = {
        {"{}", "No key wants"},
        {"[]", "Not a trade"},
        {"{\"wants\":{\"id\":\"emerald\"}}", "No key gives"},
        {trade("\"emerald\"", apple), "Not a price"},
        {trade("{\"id\":\"air\"}", apple), "air"},
        {trade("{\"id\":\"x:none\"}", apple), "x:none"},
        {trade(kOneEmerald, "{\"id\":\"apple\",\"count\":100}"), "no item stack"},
        {trade(kOneEmerald, "\"air\""), "no item stack"},
        {trade("{\"id\":\"emerald\",\"components\":{\"!repair_cost\":{}}}", apple), "repair_cost"},
        {with("\"additional_wants\":{}"), "id"},
        {with("\"max_uses\":\"many\""), "Registry does not exist: minecraft:context_int_provider"},
        {with("\"reputation_discount\":{\"type\":\"nothing\"}"), "nothing"},
        {with("\"reputation_discount\":\"x:some\""), "Registry does not exist: minecraft:context_float_provider"},
        {with("\"double_trade_price_enchantments\":\"#x:none\""), "x:none"},
        {if_it("\"x:some\""), "Registry does not exist: minecraft:predicate"},
        {if_it("{\"type\":\"inverted\",\"term\":\"x:some\"}"), "Registry does not exist: minecraft:predicate"},
        {if_it("{\"type\":\"random_chance\",\"chance\":\"x:some\"}"),
         "Registry does not exist: minecraft:context_float_provider"},
        {if_it(
             "{\"type\":\"int_value_check\",\"value\":{\"type\":\"score\",\"target\":\"attacker\",\"score\":\"a\"},\"range\":1}"),
         "minecraft:attacking_entity"},
        // (Nobody asks the second where the first is never so - but it is read, and there is no such registry yet.)
        {with("\"merchant_predicate\":{\"type\":\"match_tool\"},\"given_item_modifier\":\"x:some\""),
         "Registry does not exist: minecraft:item_modifier"},
        {doing("\"x:some\""), "Registry does not exist: minecraft:item_modifier"},
        {doing("[\"x:some\"]"), "Registry does not exist: minecraft:item_modifier"},
        {doing("{\"type\":\"set_name\",\"name\":\"a\",\"entity\":\"attacker\"}"), "minecraft:attacking_entity"},
        {doing("{\"type\":\"copy_name\",\"source\":\"block_entity\"}"), "minecraft:block_entity"},
        {doing("{\"type\":\"apply_bonus\",\"enchantment\":\"fortune\",\"formula\":\"ore_drops\"}"), "minecraft:tool"},
        {doing("{\"type\":\"set_contents\",\"component\":\"container\",\"entries\":[{\"type\":\"loot_table\",\"value\":\"blocks/"
               "dirt\"}]}"),
         "Registry does not exist: minecraft:loot_table"},
        {doing("{\"type\":\"set_random_dyes\",\"number_of_dyes\":{\"type\":\"score\",\"target\":\"attacker\",\"score\":\"a\"}}"),
         "minecraft:attacking_entity"},
    };
    Strings files{"x/villager_trade/good.json=" + trade(kOneEmerald, apple),
                  "x/trade_set/good.json={\"trades\":\"x:good\",\"amount\":1}"};
    for (usize i = 0; i < none.size(); ++i) files.push_back("x/villager_trade/w" + std::to_string(i) + ".json=" + none[i].first);
    const std::vector<std::pair<std::string, std::string>> no_sets = {
        {"{\"amount\":1}", "No key trades"},
        {"{\"trades\":\"x:good\"}", "No key amount"},
        {"{\"trades\":\"x:nobody\",\"amount\":1}", "x:nobody"},
        {"{\"trades\":\"#x:none\",\"amount\":1}", "x:none"},
        {"{\"trades\":\"x:good\",\"amount\":\"x:some\"}", "Registry does not exist: minecraft:context_int_provider"},
        {"{\"trades\":\"x:good\",\"amount\":1,\"allow_duplicates\":1}", "Not a boolean"},
        {"{\"trades\":\"x:good\",\"amount\":1,\"random_sequence\":\"A b\"}", "A b"},
    };
    for (usize i = 0; i < no_sets.size(); ++i) files.push_back("x/trade_set/w" + std::to_string(i) + ".json=" + no_sets[i].first);
    put("a", files);
    const Stock stock = read({"a"});
    ASSERT_NE(stock, nullptr);
    EXPECT_EQ(wrong.size(), none.size() + no_sets.size());
    for (usize i = 0; i < none.size(); ++i) {
        const std::string id = "x:w" + std::to_string(i);
        std::string said;
        for (const Problems::Wrong& w : wrong)
            if (w.id == id && w.folder == "villager_trade") said = w.what;
        EXPECT_FALSE(said.empty()) << none[i].first;
        EXPECT_NE(said.find(none[i].second), std::string::npos) << none[i].first << " is said to be: " << said;
        EXPECT_EQ(stock->trades[number(id)], nullptr) << id;
    }
    for (usize i = 0; i < no_sets.size(); ++i) {
        const std::string id = "x:w" + std::to_string(i);
        std::string said;
        for (const Problems::Wrong& w : wrong)
            if (w.id == id && w.folder == "trade_set") said = w.what;
        EXPECT_NE(said.find(no_sets[i].second), std::string::npos) << no_sets[i].first << " is said to be: " << said;
        EXPECT_EQ(stock->set(set(id)), nullptr) << id;
    }
    EXPECT_NE(stock->trades[number("x:good")], nullptr);
    EXPECT_NE(stock->set(set("x:good")), nullptr);
}

// What 26.4 warns of, and takes: a condition whose parameters no trade has, which is so never and nobody's offer; what is done
// only where that holds, which nobody looks at (Validatable.validateIfConditionCanPass, LootItemConditionalFunction.validate); a
// number of no terms, a group of none, an entry that is never come to.
TEST_F(PackTrade, WhatIsOnlyWarnedOf) {
    const auto with = [&](const std::string& more) { return trade(kOneEmerald, "\"apple\"", "," + more); };
    const std::string never = "{\"type\":\"match_tool\"}", asks = "{\"type\":\"set_name\",\"name\":\"a\",\"entity\":\"attacker\"";
    const Strings files = {
        with("\"reputation_discount\":{\"type\":\"length\",\"inputs\":[]}"),
        with("\"merchant_predicate\":" + never),
        with("\"merchant_predicate\":{\"type\":\"killed_by_player\"}"),
        with("\"merchant_predicate\":{\"type\":\"entity_properties\",\"entity\":\"attacker\"}"),
        with("\"merchant_predicate\":" + never + ",\"given_item_modifier\":" + asks + "}"),
        with("\"merchant_predicate\":{\"type\":\"all_of\",\"terms\":[{\"type\":\"weather_check\"}," + never +
             "]},\"given_item_modifier\":" + asks + "}"),
        with("\"given_item_modifier\":" + asks + ",\"condition\":" + never + "}"),
        with("\"given_item_modifier\":{\"type\":\"set_count\",\"count\":{\"type\":\"max\",\"inputs\":[]}}"),
        with("\"given_item_modifier\":{\"type\":\"set_contents\",\"component\":\"container\",\"entries\":[{\"type\":\"group\","
             "\"children\":[]}]}"),
        with("\"given_item_modifier\":{\"type\":\"set_contents\",\"component\":\"container\",\"entries\":[{\"type\":"
             "\"alternatives\",\"children\":[{\"type\":\"item\",\"name\":\"dirt\"},{\"type\":\"item\",\"name\":\"sand\"}]}]}"),
    };
    Strings all;
    for (usize i = 0; i < files.size(); ++i) all.push_back("x/villager_trade/t" + std::to_string(i) + ".json=" + files[i]);
    // (The same where it may be so: then it is looked at.)
    all.push_back("x/villager_trade/w.json=" +
                  with("\"merchant_predicate\":{\"type\":\"any_of\",\"terms\":[{\"type\":\"weather_check\"}," + never +
                       "]},\"given_item_modifier\":" + asks + "}"));
    all.push_back("x/trade_set/t.json={\"trades\":[\"x:t1\",\"x:t4\"],\"amount\":2}");
    put("a", all);
    const Stock stock = read({"a"});
    ASSERT_NE(stock, nullptr);
    for (usize i = 0; i < files.size(); ++i) {
        EXPECT_EQ(why("x:t" + std::to_string(i)), "") << files[i];
        EXPECT_NE(stock->trades[number("x:t" + std::to_string(i))], nullptr) << files[i];
    }
    EXPECT_NE(why("x:w").find("minecraft:attacking_entity"), std::string::npos) << why("x:w");
    Market market;
    Random random(3, 4);
    EXPECT_TRUE(sold(*stock, set("x:t"), market, random).empty());
}

// What a chance is vanilla's `validate` does not come to: what the context has not is nothing there. (Of how many dyes it was so
// until 26.4.)
TEST_F(PackTrade, WhatIsNotAsked) {
    const std::string level = "{\"type\":\"enchantment_level\",\"amount\":1}";
    Strings files{
        "x/villager_trade/a.json=" +
            trade(kOneEmerald, "\"apple\"", ",\"merchant_predicate\":{\"type\":\"random_chance\",\"chance\":" + level + "}"),
        "x/villager_trade/b.json=" + trade(kOneEmerald, "\"apple\"", ",\"reputation_discount\":" + level)};
    files.push_back("x/villager_trade/c.json=" +
                    trade(kOneEmerald, "\"apple\"",
                          ",\"given_item_modifier\":{\"type\":\"set_random_dyes\",\"number_of_dyes\":{\"type\":\"score\","
                          "\"target\":\"attacker\",\"score\":\"a\"}}"));
    put("a", files);
    ASSERT_NE(read({"a"}), nullptr);
    EXPECT_EQ(why("x:a"), "");
    EXPECT_NE(why("x:c").find("minecraft:attacking_entity"), std::string::npos) << why("x:c");
    EXPECT_NE(why("x:b").find("minecraft:enchantment_level"), std::string::npos) << why("x:b");
}

// A filter takes one of the jar's sets away: nobody sells anything of it ("Missing expected trade set"), and the others are as
// they were. One of its trades that is gone leaves the tag that names it without that name, and the set with nothing to draw
// from.
TEST_F(PackTrade, AFilterTakesASetAway) {
    put("a", {}, "^trade_set/farmer/level_1");
    const Stock stock = read({"a"});
    ASSERT_NE(stock, nullptr);
    const u32 farmer = trades::find_set("minecraft:trade_set/farmer/level_1");
    EXPECT_EQ(stock->set(farmer), nullptr);
    EXPECT_NE(stock->set(trades::find_set("minecraft:trade_set/farmer/level_2")), nullptr);
    Market market;
    Random random(3, 4);
    EXPECT_TRUE(sold(*stock, farmer, market, random).empty());
}

// ---------------------------------------------------------------------------- tags

// What the tags of another reload hold: a set draws from what is in its tag now, an enchantment is of those that are, and what
// names nothing that is another is the same object. Of a tag that is gone the set draws what it had last, for it goes through it;
// and no enchantment is one of those that a price is doubled for, which is asked (proto::Tags::Use).
TEST_F(PackTrade, AReloadBringsOtherTags) {
    put("a", {"x/villager_trade/a.json=" + trade(kOneEmerald, "\"apple\""),
              "x/villager_trade/b.json=" + trade(kOneEmerald, "\"apple\"", ",\"double_trade_price_enchantments\":\"#treasure\""),
              "x/trade_set/s.json={\"trades\":\"#farmer/level_1\",\"amount\":2}"});
    const Stock stock = read({"a"});
    ASSERT_NE(stock, nullptr);
    EXPECT_TRUE(wrong.empty()) << wrong[0].what;
    const proto::Tags& jar = proto::Tags::of_the_jar();
    EXPECT_EQ(trades::with_tags(stock, jar, nullptr), stock);

    const u32 a = number("x:a"), b = number("x:b"), s = set("x:s");
    const auto other = [&](const std::vector<u32>* treasure, const std::vector<u32>* farmer) {
        std::vector<proto::Tags::Registry> all = jar.all(), gone;
        for (proto::Tags::Registry& r : all)
            for (usize i = 0; i < r.tags.size(); ++i) {
                const bool one = r.key == "minecraft:enchantment" && r.tags[i].name == "minecraft:treasure";
                const bool two = r.key == "minecraft:villager_trade" && r.tags[i].name == "minecraft:farmer/level_1";
                if (!one && !two) continue;
                const std::vector<u32>* const now = one ? treasure : farmer;
                if (now) {
                    r.tags[i].members = *now;
                } else {
                    gone.push_back({r.key,
                                    {{r.tags[i].name, one ? std::vector<u32>{reg::enchantment::kSharpness}
                                                          : std::vector<u32>{number("x:a"), number("x:b")}}}});
                    r.tags.erase(r.tags.begin() + static_cast<std::ptrdiff_t>(i--));
                }
            }
        return std::make_unique<proto::Tags>(std::move(all), std::move(gone));
    };
    const std::vector<u32> treasure{reg::enchantment::kSharpness}, farmer{a, b};
    const auto tags = other(&treasure, &farmer);
    const Stock now = trades::with_tags(stock, *tags, nullptr);
    ASSERT_NE(now, stock);
    EXPECT_EQ(now->trades[a], stock->trades[a]);
    ASSERT_NE(now->trades[b], stock->trades[b]);
    EXPECT_EQ(now->trades[b]->doubles, (std::vector<u16>{reg::enchantment::kSharpness}));
    EXPECT_EQ(now->sets[s].trades, (std::vector<u16>{static_cast<u16>(a), static_cast<u16>(b)}));
    EXPECT_EQ(trades::with_tags(now, *tags, nullptr), now);
    const auto gone = other(nullptr, nullptr);
    const Stock left = trades::with_tags(now, *gone, nullptr);
    EXPECT_TRUE(left->trades[b]->doubles.empty());
    EXPECT_EQ(left->sets[s].trades, now->sets[s].trades);
    EXPECT_EQ(trades::with_tags(left, *gone, nullptr), left);
    const Stock back = trades::with_tags(now, jar, nullptr);
    EXPECT_EQ(back->trades[b]->doubles, stock->trades[b]->doubles);
    EXPECT_EQ(back->sets[s].trades, stock->sets[s].trades);
}

// Each set is bound by itself: of a trade that names two tags, of which one is another and one is gone, the one is followed and
// the other, which is drawn from, has what it had last.
TEST_F(PackTrade, OfTwoTagsOneIsAnotherAndOneIsGone) {
    put("a",
        {"x/villager_trade/a.json=" +
         trade(kOneEmerald, "\"book\"",
               ",\"double_trade_price_enchantments\":\"#treasure\",\"given_item_modifier\":{\"type\":\"enchant_with_levels\","
               "\"levels\":30,\"options\":\"#curse\"}")});
    const Stock stock = read({"a"});
    ASSERT_NE(stock, nullptr);
    EXPECT_TRUE(wrong.empty()) << wrong[0].what;
    const u32 a = number("x:a");
    std::vector<proto::Tags::Registry> all = proto::Tags::of_the_jar().all();
    for (proto::Tags::Registry& r : all) {
        if (r.key != "minecraft:enchantment") continue;
        std::erase_if(r.tags, [](const proto::Tags::Tag& t) { return t.name == "minecraft:curse"; });
        for (proto::Tags::Tag& t : r.tags)
            if (t.name == "minecraft:treasure") t.members = {reg::enchantment::kSharpness};
    }
    const proto::Tags::Tag* const curse = proto::Tags::of_the_jar().find("minecraft:enchantment", "minecraft:curse");
    const proto::Tags tags(std::move(all), {{"minecraft:enchantment", {*curse}}});
    const Stock now = trades::with_tags(stock, tags, nullptr);
    ASSERT_NE(now->trades[a], stock->trades[a]);
    EXPECT_EQ(now->trades[a]->doubles, (std::vector<u16>{reg::enchantment::kSharpness}));
    EXPECT_FALSE(now->trades[a]->modifier.front().ids.empty());
    EXPECT_EQ(now->trades[a]->modifier.front().ids, stock->trades[a]->modifier.front().ids);
    EXPECT_EQ(now->trades[a]->tags.size(), 2u);
    // ...and it is there again, and followed.
    EXPECT_EQ(trades::with_tags(now, proto::Tags::of_the_jar(), nullptr)->trades[a]->doubles, stock->trades[a]->doubles);
}

// No pack says anything of trades: they are rows, until a tag that they name is another - then all of them are read.
TEST(PackTrades, TheJarsGoByOtherTagsToo) {
    ASSERT_EQ(of_the_start().trades, nullptr);
    const auto trades_with = [](const proto::Tags* with, const Library* last) {
        Library made;
        follow_tags(with, last, made, nullptr);
        return made.trades;
    };
    EXPECT_EQ(trades_with(nullptr, nullptr), nullptr);
    std::vector<proto::Tags::Registry> all = proto::Tags::of_the_jar().all();
    const auto same = std::make_unique<proto::Tags>(all);
    EXPECT_EQ(trades_with(same.get(), nullptr), nullptr);
    for (proto::Tags::Registry& r : all)
        for (proto::Tags::Tag& t : r.tags)
            if (r.key == "minecraft:enchantment" && t.name == "minecraft:tradeable") t.members = {reg::enchantment::kSharpness};
    const proto::Tags tags(std::move(all));
    const auto library = std::make_shared<Library>();
    library->trades = trades_with(&tags, nullptr);
    ASSERT_NE(library->trades, nullptr);
    // A librarian's books are of that one enchantment now.
    usize books = 0;
    for (u32 seed = 0; seed < 32; ++seed) {
        Market market;
        Random random(seed, 5);
        for (const Offer& o : sold(*library->trades, trades::find_set("minecraft:trade_set/librarian/level_1"), market, random)) {
            if (o.result.item() != it::kEnchantedBook) continue;
            ++books;
            proto::Reader in(item::effective(o.result, component::kStoredEnchantments).value);
            EXPECT_EQ(in.varint(), 1u);
            EXPECT_EQ(in.varint(), reg::enchantment::kSharpness);
        }
    }
    EXPECT_GT(books, 5u);
    EXPECT_EQ(trades_with(&tags, library.get()), library->trades);
    EXPECT_EQ(trades_with(nullptr, library.get()), nullptr);
}
