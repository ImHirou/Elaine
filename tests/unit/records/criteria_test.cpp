// SPDX-License-Identifier: GPL-3.0-or-later
// What the criteria of the advancements ask (server/records/conditions.hpp): the table whole - every criterion of the pack is
// found, by one way and by no other -, some of each kind held to what the pack says of them, which is written out here by hand
// from its JSON, in a world of a few made-up entities; and the look a menu takes at its player's slots (Menu::look). What a
// predicate says of nobody, of a place that is not loaded and of a distance is read from the 26.3 jar.
#include "server/records/conditions.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "../nbt_bytes.hpp"
#include "../states.hpp"
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "server/items/inventory.hpp"
#include "server/records/advancements.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

namespace {

using namespace server;
using criteria::kNobody;
using item::ItemStack;
using proto::BlockPos;
namespace table = criteria::table;
namespace cond = criteria::cond;
namespace field = criteria::field;
namespace component = proto::gen::component;
namespace dmg = proto::gen::damage;
namespace equip = item::equip;
namespace fx = proto::gen::effect;
namespace it = proto::gen::item;
namespace reg = proto::gen::reg;
namespace structure = proto::gen::worldgen::structure::id;
namespace type = proto::gen::entity_type;

// ---- the criteria by their names

u32 named(std::string_view advancement, std::string_view name) {
    const u32 a = advancement::find(advancement);
    EXPECT_NE(a, advancement::kNone) << advancement;
    const u32 c = a == advancement::kNone ? a : advancement::criterion(a, name);
    EXPECT_NE(c, advancement::kNone) << advancement << " has no " << name;
    return c == advancement::kNone ? 0 : c;
}
std::string name_of(u32 c) {
    return std::string(advancement::id(advancement::of(c))) + ", " + std::string(advancement::criterion_name(c));
}
bool has(std::span<const u16> list, u32 c) { return std::find(list.begin(), list.end(), c) != list.end(); }
bool ascends(std::span<const u16> list) {
    return std::adjacent_find(list.begin(), list.end(), [](u16 a, u16 b) { return a >= b; }) == list.end();
}
constexpr u32 kItems = std::size(table::kItemFirst) - 1, kBiomes = std::size(table::kBiomeFirst) - 1;

// ---- a world of a few, each as the test says it is. The first of them is the player whose criteria are asked.

constexpr u32 kNowhere = 0xFFFFFF;  // (the number of nothing)

struct Someone {
    u32 type = type::kPlayer;
    double at[3] = {0.0, 64.0, 0.0};
    bool living = true, young = false;
    u32 variant = 0;
    u32 biome = kNowhere, structure = kNowhere, stands_on = kNowhere, looks_at = kNowhere;
    i32 fires = -1;
    u32 vehicle = kNobody;
    std::vector<u32> passengers = {};
    std::map<u32, ItemStack> worn = {};
};

struct World {
    std::vector<Someone> all = std::vector<Someone>(1);
    u32 level = 0;
    std::map<std::tuple<i32, i32, i32>, u32> blocks = {};
    u32 biome = kNowhere;  // of any block
    bool smoke = false;
    ItemStack nothing = {};

    u32 add(Someone who) {
        all.push_back(std::move(who));
        return static_cast<u32>(all.size()) - 1;
    }
    u32 add(u32 type) { return add(Someone{.type = type}); }

    u32 type(u32 row) const { return all[row].type; }
    bool living(u32 row) const { return all[row].living; }
    bool young(u32 row) const { return all[row].young; }
    u32 variant(u32 row) const { return all[row].variant; }
    void at(u32 row, double (&out)[3]) const { std::copy_n(all[row].at, 3, out); }
    void player_at(double (&out)[3]) const { at(0, out); }
    u32 dimension() const { return level; }
    const ItemStack& worn(u32 row, u32 slot) const {
        const auto found = all[row].worn.find(slot);
        return found == all[row].worn.end() ? nothing : found->second;
    }
    bool in_biome(u32 row, u32 set) const { return criteria::in(set, all[row].biome); }
    bool has_made(u32, u32, bool) const { return false; }
    bool has_met(u32, u32, bool) const { return false; }
    bool in_structure(u32 row, u32 set) const { return criteria::in(set, all[row].structure); }
    bool stands_on(u32 row, u32 set) const { return criteria::in(set, all[row].stands_on); }
    u32 vehicle(u32 row) const { return all[row].vehicle; }
    template <class F>
    bool any_passenger(u32 row, F&& f) const {
        return std::any_of(all[row].passengers.begin(), all[row].passengers.end(), f);
    }
    bool looks_at(u32 row, u32 set) const { return criteria::in(set, all[row].looks_at); }
    i32 fires(u32 row) const { return all[row].fires; }
    u32 row_of(u32 slot) const { return slot; }
    u32 block(const BlockPos& pos) const {
        const auto found = blocks.find({pos.x, pos.y, pos.z});
        return found == blocks.end() ? 0 : found->second;
    }
    bool biome_at(const BlockPos&, u32 set) const { return criteria::in(set, biome); }
    bool smoke_is(const BlockPos&, bool wanted) const { return smoke == wanted; }
    // (What no row says is none of the jar's: tests/unit/packs/advancements_test.cpp has those.)
    bool beside(u32, u32) const { return false; }
    bool beside_gone(u32, u32) const { return false; }
    bool beside_at(u32, const BlockPos&, const ItemStack&) const { return false; }
    LootWork* work() const { return nullptr; }
};

// Whether everything a criterion asks of one field of its trigger holds. (It asks something of it: a test of nothing says so.)
template <class Is>
bool holds(u32 c, u8 of, const Is& is) {
    bool all = true, any = false;
    for (const table::Term& t : criteria::terms_of(c))
        if (t.field == of) any = true, all = all && is(t.cond);
    EXPECT_TRUE(any) << name_of(c) << " asks nothing of field " << u32{of};
    return all;
}
bool entity_is(const World& w, u32 c, u32 row, u8 of = field::kEntity) {
    return holds(c, of, [&](u32 cond) { return criteria::of_entity(w, cond, row); });
}
bool player_is(const World& w, u32 c) { return entity_is(w, c, 0, field::kPlayer); }
bool stack_is(u32 c, const ItemStack& stack, u8 of = field::kItem) {
    return holds(c, of, [&](u32 cond) { return criteria::of_stack(cond, stack); });
}
bool place_is(const World& w, u32 c, const BlockPos& pos, const ItemStack& tool) {
    return holds(c, field::kPlace, [&](u32 cond) { return criteria::of_place(w, cond, pos, tool); });
}
bool number_is(u32 c, double n) {
    return holds(c, field::kNumber, [&](u32 cond) { return criteria::within(table::kConds[cond].a, n); });
}
bool way_is(u32 c, const double (&from)[3], const double (&to)[3]) {
    return holds(c, field::kDistance, [&](u32 cond) { return criteria::far(table::kConds[cond], from, to); });
}

// (What else a data pack's criterion may ask of a stack that changed: the jar's ask for its item alone.)
bool nothing_more(u32) { return true; }

ItemStack one(u32 item) { return ItemStack(item, 1); }
// A stack from its tag, put together by hand.
ItemStack stack_of(std::initializer_list<nbt_bytes::Bytes> entries) {
    const nbt_bytes::Bytes bytes = nbt_bytes::root(10, nbt_bytes::compound(entries));
    nbt::Doc doc;
    ItemStack out;
    EXPECT_EQ(doc.parse(bytes, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    EXPECT_EQ(item::stack_from_nbt(doc.root(), out), item::Verdict::kOk);
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------- the table whole

TEST(Criteria, EachIsFoundByOneWay) {
    static_assert(table::kCount == advancement::kCriteria);
    static_assert(std::size(table::kTriggerFirst) == trigger::kCount + 1);
    std::vector<u32> ways(table::kCount);
    for (u32 t = 0; t < trigger::kCount; ++t) {
        const auto list = criteria::of_trigger(t);
        EXPECT_TRUE(ascends(list)) << t;
        EXPECT_LE(list.size(), table::kMost) << t;
        for (const u16 c : list) {
            ++ways[c];
            EXPECT_EQ(table::kCriteria[c].trigger, t) << name_of(c);
        }
    }
    // ...one that asks for an item: with that item, and with every other it may be (a tag's), and with none it may not.
    std::set<u16> by_item, by_biome;
    usize most = 0;
    for (u32 item = 0; item < kItems; ++item) {
        const auto list = criteria::of_item(item);
        EXPECT_TRUE(ascends(list)) << item;
        most = std::max(most, list.size());
        for (const u16 c : list) {
            by_item.insert(c);
            EXPECT_TRUE(stack_is(c, one(item))) << name_of(c) << ", item " << item;
        }
    }
    EXPECT_TRUE(criteria::of_item(0).empty());  // (air)
    EXPECT_LE(most + criteria::of_trigger(trigger::kInventoryChanged).size(), table::kMost);
    for (const u16 c : by_item) {
        ASSERT_EQ(criteria::terms_of(c).size(), 1u) << name_of(c);
        EXPECT_EQ(table::kCriteria[c].trigger, trigger::kInventoryChanged) << name_of(c);
        ++ways[c];
        for (u32 item = 1; item < kItems; ++item)
            EXPECT_EQ(stack_is(c, one(item)), has(criteria::of_item(item), c)) << name_of(c) << ", item " << item;
    }
    for (u32 biome = 0; biome < kBiomes; ++biome) {
        const auto list = criteria::of_biome(biome);
        EXPECT_TRUE(ascends(list)) << biome;
        EXPECT_LE(list.size() + criteria::of_trigger(trigger::kLocation).size(), table::kMost);
        World w;
        w.all[0].biome = biome;
        for (const u16 c : list) {
            by_biome.insert(c);
            EXPECT_TRUE(player_is(w, c)) << name_of(c);
        }
    }
    for (const u16 c : by_biome) {
        ++ways[c];
        EXPECT_EQ(table::kCriteria[c].trigger, trigger::kLocation) << name_of(c);
    }
    for (const u16 c : table::kOfRecipe) {
        if (c == table::kNone) continue;
        ++ways[c];
        EXPECT_EQ(table::kCriteria[c].trigger, trigger::kRecipeUnlocked) << name_of(c);
    }

    for (u32 c = 0; c < table::kCount; ++c) {
        EXPECT_EQ(table::kCriteria[c].trigger, advancement::trigger_of(c)) << name_of(c);
        // ("impossible" is no trigger of anything: only a command meets it.)
        EXPECT_EQ(ways[c], table::kCriteria[c].trigger == trigger::kImpossible ? 0u : 1u) << name_of(c);
    }
}

// Every number in a row is one of the table it is a number in, and a condition is made of others that end.
TEST(Criteria, EveryRowNamesWhatThereIs) {
    const auto set_is_good = [](u32 set) {
        ASSERT_LT(set, std::size(table::kSets));
        const table::Set& s = table::kSets[set];
        ASSERT_GT(s.n, 0u);
        ASSERT_LE(s.first + s.n, std::size(table::kSpans));
        for (u32 i = 0; i < s.n; ++i) {
            EXPECT_LE(table::kSpans[s.first + i].lo, table::kSpans[s.first + i].hi);
            if (i == 0) continue;
            EXPECT_GT(table::kSpans[s.first + i].lo, table::kSpans[s.first + i - 1].hi + 1);
        }
    };
    const auto range_is_good = [](u32 range) {
        ASSERT_LT(range, std::size(table::kRanges));
        EXPECT_LE(table::kRanges[range].min, table::kRanges[range].max);
    };
    const auto is_good = [&](const auto& self, u32 which, u32 depth) -> void {
        ASSERT_LT(depth, 8u);
        ASSERT_LT(which, std::size(table::kConds));
        const table::Cond& c = table::kConds[which];
        switch (c.kind) {
            case cond::kAll:
            case cond::kAny:
                ASSERT_GT(c.n, 1u);
                ASSERT_LE(c.a + c.n, std::size(table::kRefs));
                for (u32 i = 0; i < c.n; ++i) self(self, table::kRefs[c.a + i], depth + 1);
                break;
            case cond::kNot:
            case cond::kTool:
            case cond::kDirect:
            case cond::kVehicle:
            case cond::kPassenger: self(self, c.a, depth + 1); break;
            case cond::kWears:
                EXPECT_LT(c.n, equip::kCount);
                self(self, c.a, depth + 1);
                break;
            case cond::kItem:
            case cond::kType:
            case cond::kState:
            case cond::kBiome:
            case cond::kBiomeAt:
            case cond::kStructure:
            case cond::kStandsOn:
            case cond::kBlockAt:
            case cond::kLooksAt: set_is_good(c.a); break;
            case cond::kEffects: {
                set_is_good(c.a);
                u32 n = 0;
                criteria::any_of_set(c.a, [&](u32) { return ++n, false; });
                EXPECT_EQ(n, c.n);
                break;
            }
            case cond::kNumber:
            case cond::kHeight:
            case cond::kFar:
            case cond::kFires:
            case cond::kDealt: range_is_good(c.a); break;
            case cond::kEnchanted:
                EXPECT_LT(c.a, reg::enchantment::kCount);
                range_is_good(c.b);
                break;
            case cond::kIs:
                ASSERT_LT(c.a, std::size(table::kComponents));
                EXPECT_FALSE(criteria::exact_value(c.a).empty());  // (its tag is one that the component's codec reads)
                break;
            case cond::kHas: EXPECT_LT(c.a, component::kCount); break;
            case cond::kRecipe: EXPECT_LT(c.a, std::size(table::kOfRecipe)); break;
            case cond::kTable: EXPECT_LT(c.a, std::size(table::kTables)); break;
            case cond::kDamageTag: EXPECT_LT(c.a, 64u); break;
            case cond::kVariant: EXPECT_LT(c.a, type::kCount); break;
            default:
                EXPECT_TRUE(c.kind == cond::kDimension || c.kind == cond::kBlocked || c.kind == cond::kBaby ||
                            c.kind == cond::kSmokeAt)
                    << u32{c.kind};
        }
    };
    usize terms = 0;
    for (u32 c = 0; c < table::kCount; ++c) {
        SCOPED_TRACE(name_of(c));
        ASSERT_LE(table::kCriteria[c].terms, table::kMostTerms);
        ASSERT_EQ(table::kCriteria[c].first, terms);  // (one behind the other, and none of nobody's)
        terms += table::kCriteria[c].terms;
        for (const table::Term& t : criteria::terms_of(c)) {
            EXPECT_LE(t.field, field::kOccupied);
            is_good(is_good, t.cond, 0);
        }
    }
    EXPECT_EQ(terms, std::size(table::kTerms));
}

// Of the criteria of one trigger each has a place of its own in vanilla's order, and what several have met is awarded in it.
TEST(Criteria, SeveralAreAwardedInVanillasOrder) {
    std::map<u32, std::set<u32>> places;
    std::map<u32, u32> count;
    for (const table::Criterion& c : table::kCriteria) places[c.trigger].insert(c.order), ++count[c.trigger];
    for (const auto& [t, of] : places) {
        EXPECT_EQ(of.size(), count[t]) << t;
        EXPECT_EQ(*of.rbegin(), count[t] - 1) << t;
    }
    // java.util.HashMap has them by "h ^ h >>> 16" of the hash of (id, name), in as many buckets as it came to have: worked out
    // here by hand from String.hashCode, 31 * h + c. Two of one bucket come as they were put in, by the ids of their
    // advancements.
    const auto bucket = [](u32 c, u32 buckets) {
        const auto hash = [](std::string_view s) {
            u32 h = 0;
            for (const char ch : s) h = 31 * h + static_cast<u8>(ch);
            return h;
        };
        const std::string_view path = advancement::id(advancement::of(c)).substr(sizeof("minecraft:") - 1);
        const u32 h = (hash("minecraft") * 31 + hash(path)) * 31 + hash(advancement::criterion_name(c));
        return (h ^ h >> 16) & (buckets - 1);
    };
    const auto comes_before = [&](u32 a, u32 b, u32 buckets) {
        const u32 of_a = bucket(a, buckets), of_b = bucket(b, buckets);
        return of_a != of_b ? of_a < of_b : advancement::id(advancement::of(a)) < advancement::id(advancement::of(b));
    };
    // The four of `changed_dimension`, in sixteen.
    criteria::Met met;
    for (const u16 c : criteria::of_trigger(trigger::kChangedDimension)) met.add(c);
    const auto order = met.in_order();
    ASSERT_EQ(order.size(), 4u);
    for (usize i = 1; i < order.size(); ++i) EXPECT_TRUE(comes_before(order[i - 1], order[i], 16)) << name_of(order[i]);
    // Those of every stack, among the 1914 of `inventory_changed`: 4096 of them, since three quarters of 2048 are fewer.
    ASSERT_GT(count[trigger::kInventoryChanged], 1536u);
    ASSERT_LE(count[trigger::kInventoryChanged], 3072u);
    u32 together = 0;
    for (u32 item = 0; item < kItems; ++item) {
        criteria::Met of_it;
        criteria::of_changed(one(item), [](u32) { return true; }, nothing_more, of_it);
        const auto met_by_it = of_it.in_order();
        for (usize i = 1; i < met_by_it.size(); ++i) {
            EXPECT_TRUE(comes_before(met_by_it[i - 1], met_by_it[i], 4096)) << name_of(met_by_it[i]) << ", item " << item;
            together += bucket(met_by_it[i - 1], 4096) == bucket(met_by_it[i], 4096);
        }
    }
    EXPECT_EQ(together, 1u);  // (bamboo planks: a pressure plate's and a trapdoor's)
}

// A recipe's own criterion is the one of the advancement that gives it.
TEST(Criteria, ARecipeIsAskedForByWhatGivesIt) {
    u32 given = 0;
    for (u32 a = 0; a < advancement::kCount; ++a) {
        const u32 recipe = advancement::reward(a).recipe;
        if (recipe == advancement::kNone) continue;
        ++given;
        ASSERT_LT(recipe, std::size(table::kOfRecipe));
        const u32 c = table::kOfRecipe[recipe];
        ASSERT_NE(c, table::kNone) << advancement::id(a);
        EXPECT_EQ(advancement::of(c), a) << advancement::id(a);
        EXPECT_EQ(advancement::criterion_name(c), "has_the_recipe");
    }
    EXPECT_EQ(given,
              std::count_if(std::begin(table::kOfRecipe), std::end(table::kOfRecipe), [](u16 c) { return c != table::kNone; }));
    EXPECT_GT(given, 1000u);
}

// ---------------------------------------------------------------------------- inventory_changed

// "items": [{"items": "#minecraft:stone_tool_materials"}] - cobblestone, blackstone and cobbled deepslate.
TEST(Criteria, AStackIsAskedByItsItem) {
    const u32 stone_age = named("minecraft:story/mine_stone", "get_stone"),
              pickaxe = named("minecraft:recipes/tools/stone_pickaxe", "has_cobblestone");
    for (const u32 item : {it::kCobblestone, it::kBlackstone, it::kCobbledDeepslate}) {
        EXPECT_TRUE(has(criteria::of_item(item), stone_age)) << item;
        EXPECT_TRUE(has(criteria::of_item(item), pickaxe)) << item;
    }
    EXPECT_FALSE(has(criteria::of_item(it::kStone), stone_age));
    EXPECT_TRUE(has(criteria::of_item(it::kIronPickaxe), named("minecraft:story/iron_tools", "iron_pickaxe")));
    EXPECT_TRUE(has(criteria::of_item(it::kNetheriteHoe), named("minecraft:husbandry/obtain_netherite_hoe", "netherite_hoe")));
    // However many of it and whatever they carry; and of a stack that is gone nothing.
    const auto met = [](const ItemStack& stack) {
        criteria::Met m;
        criteria::of_changed(stack, [](u32) { return true; }, nothing_more, m);
        return std::vector<u16>(m.which, m.which + m.count);
    };
    const std::vector<u16> all = met(one(it::kCobblestone));
    EXPECT_TRUE(has(all, stone_age));
    EXPECT_EQ(met(ItemStack(it::kCobblestone, 64)), all);
    EXPECT_EQ(met(stack_of({nbt_bytes::s("id", "minecraft:cobblestone"),
                            nbt_bytes::c("components", {nbt_bytes::i("minecraft:repair_cost", 3)})})),
              all);
    EXPECT_TRUE(met(ItemStack()).empty());
    EXPECT_TRUE(met(ItemStack(it::kCobblestone, 0)).empty());
}

// What a slot costs: vanilla asks every criterion of the trigger that is open - nineteen hundred of a new player's - for every
// stack that changes. Here one is asked that is its item's; and of a player who has met them all none at all, for nothing of the
// trigger listens.
TEST(Criteria, WhatASlotCosts) {
    u32 listening = 0;
    for (u32 c = 0; c < table::kCount; ++c) listening += table::kCriteria[c].trigger == trigger::kInventoryChanged;
    EXPECT_GT(listening, 1700u);
    u32 most = 0, none = 0;
    for (u32 item = 1; item < kItems; ++item) {
        u32 asked = 0;
        criteria::Met met;
        criteria::of_changed(one(item), [&](u32) { return ++asked, false; }, nothing_more, met);
        EXPECT_EQ(met.count, 0u);  // (whoever has none of them open meets none)
        EXPECT_EQ(asked, criteria::of_item(item).size());
        most = std::max(most, asked), none += asked == 0;
    }
    EXPECT_LT(most, 32u);
    EXPECT_GT(none, kItems / 2);
    EXPECT_LE(criteria::of_trigger(trigger::kInventoryChanged).size(), 4u);  // ...and those that ask for more than a stack

    Advancements player;
    EXPECT_TRUE(player.listens() >> trigger::kInventoryChanged & 1);
    for (u32 c = 0; c < table::kCount; ++c)
        if (table::kCriteria[c].trigger == trigger::kInventoryChanged && player.listening(c)) player.award(c, 0);
    EXPECT_FALSE(player.listens() >> trigger::kInventoryChanged & 1);
}

// "items": four of them, each of its own; "slots": {"occupied": {"min": 10}}.
TEST(Criteria, SeveralStacksAtOnce) {
    const u32 armor = named("minecraft:nether/netherite_armor", "netherite_armor"),
              lights = named("minecraft:husbandry/froglights", "froglights"),
              chest = named("minecraft:recipes/decorations/chest", "has_lots_of_items");
    const auto few = criteria::of_trigger(trigger::kInventoryChanged);
    for (const u32 c : {armor, lights, chest}) EXPECT_TRUE(has(few, c)) << name_of(c);

    Inventory in;
    const auto is = [&](u32 c) { return criteria::of_inventory(c, in.items); };
    EXPECT_FALSE(is(armor) || is(lights) || is(chest));
    in.items[inv::kHead] = one(it::kNetheriteHelmet);  // (what is worn is of the inventory)
    in.items[3] = one(it::kNetheriteChestplate);
    in.items[17] = one(it::kNetheriteLeggings);
    EXPECT_FALSE(is(armor));
    in.items[0] = one(it::kDiamondBoots);
    EXPECT_FALSE(is(armor));
    in.items[inv::kOffhand] = one(it::kNetheriteBoots);
    EXPECT_TRUE(is(armor));
    in.items[3].set_count(0);
    EXPECT_FALSE(is(armor));

    in.items[4] = one(it::kOchreFroglight), in.items[5] = ItemStack(it::kVerdantFroglight, 64);
    EXPECT_FALSE(is(lights));
    in.items[35] = one(it::kPearlescentFroglight);
    EXPECT_TRUE(is(lights));

    // Seven have something by now (the chestplate is gone): ten it takes, of the forty-three.
    EXPECT_FALSE(is(chest));
    in.items[20] = in.items[21] = one(it::kDirt);
    EXPECT_FALSE(is(chest));
    in.items[inv::kSaddle] = one(it::kSaddle);
    EXPECT_TRUE(is(chest));
}

// ---------------------------------------------------------------------------- of a stack

TEST(Criteria, WhatAStackHas) {
    // {"predicates": {"minecraft:enchantments": [{"enchantments": "minecraft:silk_touch", "levels": {"min": 1}}]}}
    const u32 nest = named("minecraft:husbandry/silk_touch_nest", "silk_touch_nest");
    const auto axe = [](std::initializer_list<nbt_bytes::Bytes> levels) {
        return stack_of({nbt_bytes::s("id", "minecraft:diamond_axe"),
                         nbt_bytes::c("components", {nbt_bytes::c("minecraft:enchantments", levels)})});
    };
    EXPECT_TRUE(stack_is(nest, axe({nbt_bytes::i("minecraft:silk_touch", 1)})));
    EXPECT_TRUE(stack_is(nest, axe({nbt_bytes::i("minecraft:efficiency", 5), nbt_bytes::i("minecraft:silk_touch", 1)})));
    EXPECT_FALSE(stack_is(nest, axe({nbt_bytes::i("minecraft:efficiency", 5)})));
    EXPECT_FALSE(stack_is(nest, one(it::kDiamondAxe)));
    EXPECT_FALSE(stack_is(nest, {}));
    EXPECT_TRUE(number_is(nest, 3));  // "num_bees_inside": 3
    EXPECT_FALSE(number_is(nest, 2));
    EXPECT_FALSE(number_is(nest, 4));
    EXPECT_TRUE(
        holds(nest, field::kState, [](u32 c) { return criteria::in(table::kConds[c].a, state_of("minecraft:bee_nest")); }));
    EXPECT_TRUE(holds(nest, field::kState, [](u32 c) {
        return criteria::in(table::kConds[c].a, state_of("minecraft:bee_nest[honey_level=5,facing=east]"));
    }));
    EXPECT_FALSE(
        holds(nest, field::kState, [](u32 c) { return criteria::in(table::kConds[c].a, state_of("minecraft:beehive")); }));
}

// {"items": "minecraft:wolf_armor", "components": {"minecraft:damage": 0}}: exactly so much, and an item that has the component
// of itself has it.
TEST(Criteria, WhatAStackIsExactly) {
    const u32 mended = named("minecraft:husbandry/repair_wolf_armor", "repair_wolf_armor");
    World w;
    const u32 wolf = w.add(type::kWolf);
    EXPECT_FALSE(entity_is(w, mended, wolf));
    w.all[wolf].worn[equip::kBody] = one(it::kWolfArmor);
    EXPECT_TRUE(entity_is(w, mended, wolf));
    w.all[wolf].worn[equip::kBody] =
        stack_of({nbt_bytes::s("id", "minecraft:wolf_armor"), nbt_bytes::c("components", {nbt_bytes::i("minecraft:damage", 1)})});
    EXPECT_FALSE(entity_is(w, mended, wolf));
    w.all[wolf].worn[equip::kBody] = stack_of(
        {nbt_bytes::s("id", "minecraft:wolf_armor"), nbt_bytes::c("components", {nbt_bytes::c("!minecraft:damage", {})})});
    EXPECT_FALSE(entity_is(w, mended, wolf));
    w.all[wolf].worn = {{equip::kHead, one(it::kWolfArmor)}};  // (elsewhere)
    EXPECT_FALSE(entity_is(w, mended, wolf));
}

// The banner of whoever leads a raid (Raid.getOminousBannerInstance): its patterns and its name are asked for, the rest it has -
// how rare it is, that its patterns are not listed - is not.
TEST(Criteria, WhoseBannerItIs) {
    using namespace nbt_bytes;
    const u32 exile = named("minecraft:adventure/voluntary_exile", "voluntary_exile");
    const auto pattern = [](std::string_view of, std::string_view color) {
        return compound({s("pattern", of), s("color", color)});
    };
    const Bytes patterns = l("minecraft:banner_patterns", 10,
                             {pattern("minecraft:rhombus", "cyan"), pattern("minecraft:stripe_bottom", "light_gray"),
                              pattern("minecraft:stripe_center", "gray"), pattern("minecraft:border", "light_gray"),
                              pattern("minecraft:stripe_middle", "black"), pattern("minecraft:half_horizontal", "light_gray"),
                              pattern("minecraft:circle", "light_gray"), pattern("minecraft:border", "black")});
    const Bytes name = c("minecraft:item_name", {s("translate", "block.minecraft.ominous_banner")});
    const Bytes rest = c("minecraft:tooltip_display", {l("hidden_components", 8, {str("minecraft:banner_patterns")})}) +
                       s("minecraft:rarity", "uncommon");
    const auto banner = [&](const Bytes& components) {
        return stack_of({s("id", "minecraft:white_banner"), entry(10, "components", components + Bytes{0})});
    };
    World w;
    const u32 captain = w.add(type::kPillager);
    ItemStack& head = w.all[captain].worn[equip::kHead];
    EXPECT_FALSE(entity_is(w, exile, captain));
    head = banner(patterns + rest + name);
    EXPECT_TRUE(entity_is(w, exile, captain));
    head = banner(patterns + name);
    EXPECT_TRUE(entity_is(w, exile, captain));
    head = banner(patterns);
    EXPECT_FALSE(entity_is(w, exile, captain));
    head = banner(name + rest);
    EXPECT_FALSE(entity_is(w, exile, captain));
    head = one(it::kWhiteBanner);
    EXPECT_FALSE(entity_is(w, exile, captain));
    head = banner(patterns + rest + name);
    for (const u32 raider : {type::kEvoker, type::kIllusioner, type::kRavager, type::kVindicator, type::kWitch}) {
        w.all[captain].type = raider;
        EXPECT_TRUE(entity_is(w, exile, captain)) << raider;
    }
    w.all[captain].type = type::kZombie;
    EXPECT_FALSE(entity_is(w, exile, captain));
}

// ---------------------------------------------------------------------------- of an entity

// "if (entity == null) return false" - of whatever is asked of it. And nobody is no answer to what is asked the other way round:
// a trigger that has no child yet, or no source, says no before it asks (BredAnimalsTrigger, EffectsChangedTrigger). No criterion
// of the jar's asks either of those the other way round, but what is asked of the player shows it.
TEST(Criteria, NobodyIsNothing) {
    World w;
    u32 asked = 0, turned = 0;
    for (u32 c = 0; c < table::kCount; ++c)
        for (const table::Term& t : criteria::terms_of(c)) {
            if (t.field != field::kEntity && t.field != field::kPlayer && t.field != field::kSource && t.field != field::kChild)
                continue;
            EXPECT_FALSE(criteria::of_entity(w, t.cond, kNobody)) << name_of(c);
            ++asked, turned += table::kConds[t.cond].kind == cond::kNot;
        }
    EXPECT_GT(asked, 200u);
    EXPECT_GT(turned, 0u);
}

// {"flags": {"is_baby": false}, "entity_type": "minecraft:piglin"}, and of the player: none of four slots has
// "#piglin_safe_armor".
TEST(Criteria, WhomAPiglinTakesGoldFrom) {
    const u32 bribe = named("minecraft:nether/distract_piglin", "distract_piglin_directly");
    World w;
    const u32 piglin = w.add(type::kPiglin);
    EXPECT_TRUE(entity_is(w, bribe, piglin));
    w.all[piglin].young = true;
    EXPECT_FALSE(entity_is(w, bribe, piglin));
    w.all[piglin].young = false, w.all[piglin].type = type::kPiglinBrute;
    EXPECT_FALSE(entity_is(w, bribe, piglin));
    EXPECT_TRUE(stack_is(bribe, one(it::kGoldIngot)));
    EXPECT_FALSE(stack_is(bribe, one(it::kGoldBlock)));

    EXPECT_TRUE(player_is(w, bribe));
    for (const auto& [slot, item] : std::map<u32, u32>{{equip::kHead, it::kGoldenHelmet},
                                                       {equip::kChest, it::kGoldenChestplate},
                                                       {equip::kLegs, it::kGoldenLeggings},
                                                       {equip::kFeet, it::kGoldenBoots}}) {
        w.all[0].worn = {{equip::kHead, one(it::kIronHelmet)}, {equip::kFeet, one(it::kIronBoots)}};
        EXPECT_TRUE(player_is(w, bribe)) << slot;
        w.all[0].worn[slot] = one(item);
        EXPECT_FALSE(player_is(w, bribe)) << slot;
    }
    w.all[0].worn = {{equip::kMainhand, one(it::kGoldenHelmet)}};  // (it holds it, and wears none)
    EXPECT_TRUE(player_is(w, bribe));
}

// EntityFlagsPredicate asks what lives how young it is, and nothing of anything else; EntityEquipmentPredicate says no to it.
TEST(Criteria, WhatDoesNotLive) {
    World w;
    const u32 boat = w.add(Someone{.type = type::kOakBoat, .living = false, .worn = {{equip::kHead, one(it::kGoldenHelmet)}}});
    u32 young = 0, worn = 0;
    for (u32 i = 0; i < std::size(table::kConds); ++i) {
        if (table::kConds[i].kind == cond::kBaby) {
            ++young;
            EXPECT_TRUE(criteria::of_entity(w, i, boat));
        } else if (table::kConds[i].kind == cond::kWears) {
            ++worn;
            EXPECT_FALSE(criteria::of_entity(w, i, boat));
        }
    }
    EXPECT_GT(young, 0u);
    EXPECT_GT(worn, 0u);
}

// {"components": {"minecraft:wolf/variant": "minecraft:ashen"}}: a component that only a wolf has.
TEST(Criteria, WhichOfItsKindItIs) {
    const u32 ashen = named("minecraft:husbandry/whole_pack", "minecraft:ashen"),
              tabby = named("minecraft:husbandry/complete_catalogue", "minecraft:tabby"),
              cold = named("minecraft:husbandry/leash_all_frog_variants", "minecraft:cold");
    World w;
    const u32 pet = w.add(Someone{.type = type::kWolf, .variant = reg::wolf_variant::kAshen});
    EXPECT_TRUE(entity_is(w, ashen, pet));
    w.all[pet].variant = reg::wolf_variant::kPale;
    EXPECT_FALSE(entity_is(w, ashen, pet));
    for (const u32 other : {type::kCat, type::kFrog, type::kPlayer}) {
        w.all[pet].type = other, w.all[pet].variant = reg::wolf_variant::kAshen;
        EXPECT_FALSE(entity_is(w, ashen, pet)) << other;
    }
    w.all[pet].type = type::kCat, w.all[pet].variant = reg::cat_variant::kTabby;
    EXPECT_TRUE(entity_is(w, tabby, pet));
    w.all[pet].type = type::kFrog, w.all[pet].variant = reg::frog_variant::kCold;
    EXPECT_TRUE(entity_is(w, cold, pet));
}

// {"vehicle": {"entity_type": "#minecraft:boat", "passenger": {"entity_type": "minecraft:goat"}}}
TEST(Criteria, WhomItSitsWith) {
    const u32 goat = named("minecraft:husbandry/ride_a_boat_with_a_goat", "ride_a_boat_with_a_goat");
    World w;
    EXPECT_FALSE(player_is(w, goat));
    const u32 boat = w.add(Someone{.type = type::kCherryBoat, .living = false, .passengers = {0}}), other = w.add(type::kPig);
    w.all[0].vehicle = boat;
    EXPECT_FALSE(player_is(w, goat));
    w.all[boat].passengers.push_back(other);
    EXPECT_FALSE(player_is(w, goat));
    w.all[other].type = type::kGoat;
    EXPECT_TRUE(player_is(w, goat));
    w.all[boat].type = type::kMinecart;
    EXPECT_FALSE(player_is(w, goat));
}

// {"equipment": {"feet": leather boots}, "stepping_on": {"block": powder snow}}; {"location": {"position": {"y": ...}}};
// {"location": {"dimension": ...}}; {"location": {"structures": ...}}; {"type_specific/player": {"looking_at": ...}}
TEST(Criteria, WhereAPlayerIs) {
    World w;
    Someone& p = w.all[0];
    const u32 snow =
        named("minecraft:adventure/walk_on_powder_snow_with_leather_boots", "walk_on_powder_snow_with_leather_boots");
    p.stands_on = state_of("minecraft:powder_snow");
    EXPECT_FALSE(player_is(w, snow));
    p.worn[equip::kFeet] = one(it::kLeatherBoots);
    EXPECT_TRUE(player_is(w, snow));
    p.stands_on = state_of("minecraft:snow_block");
    EXPECT_FALSE(player_is(w, snow));

    const u32 high = named("minecraft:adventure/trade_at_world_height", "trade_at_world_height");  // {"min": 319.0}
    p.at[1] = 318.9999;
    EXPECT_FALSE(player_is(w, high));
    p.at[1] = 319.0;
    EXPECT_TRUE(player_is(w, high));
    p.at[1] = 4000.0;
    EXPECT_TRUE(player_is(w, high));

    const u32 alliance = named("minecraft:nether/uneasy_alliance", "killed_ghast");
    const u32 ghast = w.add(type::kGhast);
    EXPECT_TRUE(entity_is(w, alliance, ghast));
    w.level = 1;
    EXPECT_FALSE(entity_is(w, alliance, ghast));
    w.level = 2;
    EXPECT_FALSE(entity_is(w, alliance, ghast));

    const std::pair<u32, u32> inside[] = {
        {named("minecraft:nether/find_fortress", "fortress"), structure::kFortress},
        {named("minecraft:nether/find_bastion", "bastion"), structure::kBastionRemnant},
        {named("minecraft:end/find_end_city", "in_city"), structure::kEndCity},
        {named("minecraft:story/follow_ender_eye", "in_stronghold"), structure::kStronghold},
        {named("minecraft:adventure/minecraft_trials_edition", "minecraft_trials_edition"), structure::kTrialChambers}};
    for (const auto& [c, in] : inside)
        for (const auto& [other, where] : inside) {
            w.all[0].structure = where;
            EXPECT_EQ(player_is(w, c), c == other) << name_of(c);
        }

    const u32 dragon = named("minecraft:adventure/spyglass_at_dragon", "spyglass_at_dragon");
    EXPECT_FALSE(player_is(w, dragon));
    w.all[0].looks_at = type::kEnderDragon;
    EXPECT_TRUE(player_is(w, dragon));
    w.all[0].looks_at = type::kGhast;
    EXPECT_FALSE(player_is(w, dragon));
    // What it holds is asked first: the table has the look, which costs the most, behind it.
    EXPECT_EQ(criteria::terms_of(dragon)[0].field, field::kItem);

    // Of its biomes a player's place says which criterion it is (ServerPlayer.doTick asks once a second).
    const auto meadow = criteria::of_biome(reg::worldgen_biome::kMeadow);
    // (A biome that a data pack brings is behind all that the table has.)
    EXPECT_TRUE(criteria::of_biome(reg::worldgen_biome::kCount).empty());
    EXPECT_TRUE(criteria::of_biome(0xffff).empty());
    ASSERT_EQ(meadow.size(), 1u);
    EXPECT_EQ(name_of(meadow[0]), "minecraft:adventure/adventuring_time, minecraft:meadow");
}

// StructureStart's pieces, and not the box around them all: LocationPredicate asks getStructureWithPieceAt.
TEST(Criteria, InAPieceOfAStructure) {
    const u32 c = named("minecraft:nether/find_fortress", "fortress");
    const u32 set = table::kConds[criteria::terms_of(c)[0].cond].a;
    ASSERT_EQ(table::kConds[criteria::terms_of(c)[0].cond].kind, cond::kStructure);
    const auto box = [](u32 of, bool whole, u32 x0, u32 x1, i32 y0, i32 y1) {
        return world::StructureBox{
            of, whole, static_cast<u8>(x0 | x1 << 4), 0 | 15 << 4, static_cast<i16>(y0), static_cast<i16>(y1)};
    };
    const std::vector<world::StructureBox> chunk = {box(structure::kFortress, true, 0, 15, 40, 90),
                                                    box(structure::kFortress, false, 2, 5, 48, 60),
                                                    box(structure::kBastionRemnant, false, 0, 15, 30, 100)};
    EXPECT_TRUE(criteria::in_piece(chunk, set, 2, 48, 7));
    EXPECT_TRUE(criteria::in_piece(chunk, set, 5, 60, 0));
    EXPECT_FALSE(criteria::in_piece(chunk, set, 6, 50, 7));  // (between its pieces, and in another's)
    EXPECT_FALSE(criteria::in_piece(chunk, set, 2, 61, 7));
    EXPECT_FALSE(criteria::in_piece({}, set, 2, 48, 7));
}

// DistancePredicate: in floats, and against the squares of what is asked but for the height.
TEST(Criteria, HowFarItIs) {
    const u32 bull = named("minecraft:adventure/bullseye", "bullseye");  // {"horizontal": {"min": 30.0}}, of the player
    World w;
    const u32 arrow = w.add(Someone{.type = type::kArrow, .living = false});
    const auto shot = [&](double from, double to) {
        w.all[0].at[0] = from, w.all[arrow].at[0] = to;
        return entity_is(w, bull, arrow);
    };
    EXPECT_TRUE(shot(0.0, 30.0));
    EXPECT_FALSE(shot(0.0, 29.99));
    EXPECT_TRUE(shot(0.0, -30.0));
    EXPECT_LT(32.05 - 2.05, 30.0);
    EXPECT_TRUE(shot(2.05, 32.05));  // (thirty, once it is a float)
    w.all[arrow].at[1] = 1000.0;     // (how high does not count)
    EXPECT_FALSE(shot(0.0, 29.0));
    w.all[0].at[2] = 18.0;
    EXPECT_TRUE(shot(0.0, 24.0));
    EXPECT_FALSE(shot(0.0, 23.9));
    EXPECT_TRUE(number_is(bull, 15));  // "signal_strength": 15
    EXPECT_FALSE(number_is(bull, 14));

    // {"y": {"min": 50.0}}, {"y": {"min": 7.0}}: up as well as down. {"horizontal": {"min": 7000.0}}
    const u32 levitated = named("minecraft:end/levitate", "levitated"),
              gust = named("minecraft:adventure/who_needs_rockets", "who_needs_rockets"),
              travelled = named("minecraft:nether/fast_travel", "travelled");
    EXPECT_TRUE(way_is(levitated, {0, 60, 0}, {5, 110, 900}));
    EXPECT_FALSE(way_is(levitated, {0, 60, 0}, {5000, 109.99, 0}));
    EXPECT_TRUE(way_is(gust, {0, 60, 0}, {0, 53, 0}));
    EXPECT_TRUE(way_is(gust, {0, 60, 0}, {0, 67, 0}));
    EXPECT_FALSE(way_is(gust, {0, 60, 0}, {0, 53.5, 0}));
    EXPECT_TRUE(way_is(travelled, {-3000, 60, 0}, {4000, 0, 0}));
    EXPECT_FALSE(way_is(travelled, {-3000, 60, 0}, {3999, 9999, 0}));

    // {"distance": {"absolute": {"max": 30.0}}, "type_specific/lightning": {"blocks_set_on_fire": 0}}
    const u32 rod = named("minecraft:adventure/lightning_rod_with_villager_no_fire", "lightning_rod_with_villager_no_fire");
    w = World();
    const u32 bolt = w.add(Someone{.type = type::kLightningBolt, .living = false, .fires = 0}), man = w.add(type::kVillager);
    EXPECT_TRUE(entity_is(w, rod, bolt, field::kLightning));
    w.all[bolt].fires = 1;
    EXPECT_FALSE(entity_is(w, rod, bolt, field::kLightning));
    w.all[bolt].fires = 0, w.all[bolt].at[1] = 64.0 + 30.5;
    EXPECT_FALSE(entity_is(w, rod, bolt, field::kLightning));
    EXPECT_FALSE(entity_is(w, rod, man, field::kLightning));  // (it is no bolt)
    EXPECT_TRUE(entity_is(w, rod, man));
    EXPECT_FALSE(entity_is(w, rod, bolt));
}

// ---------------------------------------------------------------------------- of a hit

TEST(Criteria, WhatAHitIs) {
    World w;
    const u32 skeleton = w.add(type::kSkeleton), arrow = w.add(Someone{.type = type::kSpectralArrow, .living = false});
    const auto damage = [&](u32 c, const criteria::Hit& hit) {
        return holds(c, field::kDamage, [&](u32 cond) { return criteria::of_hit(w, cond, hit); });
    };
    const auto blow = [&](u32 c, const entity::DamageSource& source) {
        return holds(c, field::kBlow, [&](u32 cond) { return criteria::of_hit(w, cond, criteria::Hit{source}); });
    };
    // {"type": {"tags": [{"id": "#minecraft:is_projectile", "expected": true}]}, "blocked": true}
    const u32 not_today = named("minecraft:story/deflect_arrow", "deflected_projectile");
    const entity::DamageSource shot{dmg::kArrow, skeleton, arrow}, bite{dmg::kMobAttack, skeleton, skeleton};
    EXPECT_TRUE(damage(not_today, {shot, 0.0f, true}));
    EXPECT_FALSE(damage(not_today, {shot, 0.0f, false}));
    EXPECT_FALSE(damage(not_today, {bite, 0.0f, true}));
    // {"type": {"direct_entity": {"entity_type": "#minecraft:arrows"}, "tags": [...]}}
    const u32 aim = named("minecraft:adventure/shoot_arrow", "shot_arrow");
    EXPECT_TRUE(damage(aim, {shot}));
    w.all[arrow].type = type::kTrident;
    EXPECT_FALSE(damage(aim, {shot}));
    EXPECT_FALSE(damage(aim, {entity::DamageSource{dmg::kArrow, skeleton, kNobody}}));  // (it is gone)
    // {"type": {"direct_entity": {a player with a mace}, "tags": ["#minecraft:mace_smash"]}, "dealt": {"min": 100.0}}
    const u32 smash = named("minecraft:adventure/overoverkill", "overoverkill");
    const entity::DamageSource smashes{dmg::kMaceSmash, 0, 0}, strikes{dmg::kPlayerAttack, 0, 0};
    EXPECT_FALSE(damage(smash, {smashes, 100.0f}));
    w.all[0].worn[equip::kMainhand] = one(it::kMace);
    EXPECT_TRUE(damage(smash, {smashes, 100.0f}));
    EXPECT_FALSE(damage(smash, {smashes, 99.99f}));
    EXPECT_FALSE(damage(smash, {strikes, 100.0f}));
    // "killing_blow": {"direct_entity": {"entity_type": "minecraft:fireball"}, "tags": [...]}, "entity": a ghast
    const u32 sender = named("minecraft:nether/return_to_sender", "killed_ghast");
    const u32 ball = w.add(Someone{.type = type::kFireball, .living = false});
    EXPECT_TRUE(blow(sender, {dmg::kFireball, 0, ball}));
    w.all[ball].type = type::kSmallFireball;
    EXPECT_FALSE(blow(sender, {dmg::kFireball, 0, ball}));
}

// ---------------------------------------------------------------------------- of a place

TEST(Criteria, WhatWasDoneToABlock) {
    const BlockPos at{100, 70, -20};
    const auto put = [&](World& w, i32 dx, i32 dy, i32 dz, std::string_view state) {
        w.blocks[{at.x + dx, at.y + dy, at.z + dz}] = state_of(state);
    };
    // A jukebox, in a meadow, with what a jukebox plays: "minecraft:jukebox_playable": {}
    const u32 music = named("minecraft:adventure/play_jukebox_in_meadows", "play_jukebox_in_meadows");
    World w;
    put(w, 0, 0, 0, "minecraft:jukebox");
    w.biome = reg::worldgen_biome::kMeadow;
    EXPECT_TRUE(place_is(w, music, at, one(it::kMusicDisc13)));
    EXPECT_FALSE(place_is(w, music, at, one(it::kStick)));
    EXPECT_FALSE(place_is(w, music, at, {}));
    EXPECT_FALSE(place_is(w, music, at,
                          stack_of({nbt_bytes::s("id", "minecraft:music_disc_13"),
                                    nbt_bytes::c("components", {nbt_bytes::c("!minecraft:jukebox_playable", {})})})));
    w.biome = reg::worldgen_biome::kPlains;
    EXPECT_FALSE(place_is(w, music, at, one(it::kMusicDisc13)));
    w.biome = reg::worldgen_biome::kMeadow;
    put(w, 0, 0, 0, "minecraft:note_block");
    EXPECT_FALSE(place_is(w, music, at, one(it::kMusicDisc13)));

    // {"block": {"blocks": "#minecraft:beehives"}, "smokey": true}, with a bottle
    const u32 honey = named("minecraft:husbandry/safely_harvest_honey", "safely_harvest_honey");
    put(w, 0, 0, 0, "minecraft:beehive[honey_level=5]");
    EXPECT_FALSE(place_is(w, honey, at, one(it::kGlassBottle)));
    w.smoke = true;
    EXPECT_TRUE(place_is(w, honey, at, one(it::kGlassBottle)));
    EXPECT_FALSE(place_is(w, honey, at, one(it::kShears)));
    put(w, 0, 0, 0, "minecraft:bee_nest");
    EXPECT_TRUE(place_is(w, honey, at, one(it::kGlassBottle)));

    // {"blocks": "minecraft:vault", "state": {"ominous": "true"}} and its other key
    const u32 ominous = named("minecraft:adventure/revaulting", "revaulting"),
              key = named("minecraft:adventure/under_lock_and_key", "under_lock_and_key");
    put(w, 0, 0, 0, "minecraft:vault[ominous=true,facing=west]");
    EXPECT_TRUE(place_is(w, ominous, at, one(it::kOminousTrialKey)));
    EXPECT_FALSE(place_is(w, ominous, at, one(it::kTrialKey)));
    EXPECT_FALSE(place_is(w, key, at, one(it::kTrialKey)));
    put(w, 0, 0, 0, "minecraft:vault[ominous=false,facing=west]");
    EXPECT_TRUE(place_is(w, key, at, one(it::kTrialKey)));
    EXPECT_FALSE(place_is(w, ominous, at, one(it::kOminousTrialKey)));

    // {"blocks": "minecraft:dried_ghast", "state": {"waterlogged": "true"}}, of a place alone
    const u32 ghast = named("minecraft:husbandry/place_dried_ghast_in_water", "place_dried_ghast_in_water");
    put(w, 0, 0, 0, "minecraft:dried_ghast[waterlogged=true]");
    EXPECT_TRUE(place_is(w, ghast, at, {}));
    put(w, 0, 0, 0, "minecraft:dried_ghast[waterlogged=false]");
    EXPECT_FALSE(place_is(w, ghast, at, {}));
}

// "offsetZ": -1 and so on: what is beside it, and turned which way.
TEST(Criteria, WhatStandsBesideABlock) {
    const BlockPos at{-1, 5, -1};
    const u32 shelf = named("minecraft:adventure/read_power_of_chiseled_bookshelf", "chiseled_bookshelf"),
              reader = named("minecraft:adventure/read_power_of_chiseled_bookshelf", "comparator");
    struct Side {
        i32 x, z;
        std::string_view facing;
    };
    for (const Side& s : {Side{0, 1, "north"}, Side{0, -1, "south"}, Side{1, 0, "west"}, Side{-1, 0, "east"}}) {
        for (const std::string_view facing : {"north", "south", "west", "east"}) {
            World w;
            w.blocks[{at.x, at.y, at.z}] = state_of("minecraft:chiseled_bookshelf[slot_3_occupied=true]");
            w.blocks[{at.x + s.x, at.y, at.z + s.z}] =
                state_of("minecraft:comparator[facing=" + std::string(facing) + ",powered=true]");
            // It was the shelf that was placed, or the comparator beside it: either way it reads it, or it does not.
            EXPECT_EQ(place_is(w, shelf, at, {}), facing == s.facing) << s.x << ' ' << s.z << ' ' << facing;
            EXPECT_EQ(place_is(w, reader, {at.x + s.x, at.y, at.z + s.z}, {}), facing == s.facing)
                << s.x << ' ' << s.z << ' ' << facing;
            EXPECT_FALSE(place_is(w, shelf, {at.x + s.x, at.y, at.z + s.z}, {}));
            EXPECT_FALSE(place_is(w, reader, at, {}));
        }
    }
    // Two up and two down, and along each axis: the heart of a creaking between two logs that go its way.
    const u32 heart = named("minecraft:adventure/heart_transplanter", "place_pale_oak_log");
    for (const char axis : {'x', 'y', 'z'})
        for (const i32 way : {-1, 1}) {
            const auto log = [&](std::string_view block, char along) {
                return state_of(std::string(block) + "[axis=" + along + "]");
            };
            World w;
            const auto put = [&](i32 n, u32 state) {
                w.blocks[{at.x + (axis == 'x' ? n * way : 0), at.y + (axis == 'y' ? n * way : 0),
                          at.z + (axis == 'z' ? n * way : 0)}] = state;
            };
            put(0, log("minecraft:pale_oak_log", axis));
            put(1, log("minecraft:creaking_heart", axis));
            EXPECT_FALSE(place_is(w, heart, at, {})) << axis << way;
            put(2, log("minecraft:stripped_pale_oak_log", axis));
            EXPECT_TRUE(place_is(w, heart, at, {})) << axis << way;
            put(1, log("minecraft:creaking_heart", axis == 'x' ? 'y' : 'x'));
            EXPECT_FALSE(place_is(w, heart, at, {})) << axis << way;
        }
}

// ---------------------------------------------------------------------------- lists

// "victims": two phantoms - it takes two; "ingredients": four sherds, whichever.
TEST(Criteria, EachTakesOneOfItsOwn) {
    const u32 birds = named("minecraft:adventure/two_birds_one_arrow", "two_birds");
    const auto fell = [&](std::vector<u32> victims) {
        return criteria::each_takes_one(criteria::terms_of(birds), field::kVictim, victims.size(),
                                        [&](u32 cond, usize i) { return criteria::of_gone(World{}, cond, victims[i]); });
    };
    EXPECT_FALSE(fell({}));
    EXPECT_FALSE(fell({type::kPhantom}));
    EXPECT_FALSE(fell({type::kPhantom, type::kZombie}));
    EXPECT_TRUE(fell({type::kPhantom, type::kZombie, type::kPhantom}));
    EXPECT_TRUE(fell(std::vector<u32>(200, type::kPhantom)));
    EXPECT_TRUE(stack_is(birds, one(it::kCrossbow), field::kWeapon));
    EXPECT_FALSE(stack_is(birds, one(it::kBow), field::kWeapon));

    const u32 pot = named("minecraft:adventure/craft_decorated_pot_using_only_sherds", "pot_crafted_using_only_sherds");
    const auto made_of = [&](std::vector<u32> items) {
        return criteria::each_takes_one(criteria::terms_of(pot), field::kIngredient, items.size(),
                                        [&](u32 cond, usize i) { return criteria::of_stack(cond, one(items[i])); });
    };
    const std::vector<u32> sherds = {it::kAnglerPotterySherd, it::kAnglerPotterySherd, it::kSkullPotterySherd,
                                     it::kPlentyPotterySherd};
    EXPECT_TRUE(made_of(sherds));
    for (usize i = 0; i < 4; ++i) {
        std::vector<u32> with_a_brick = sherds;
        with_a_brick[i] = it::kBrick;
        EXPECT_FALSE(made_of(with_a_brick)) << i;
    }
    EXPECT_FALSE(made_of({it::kAnglerPotterySherd}));

    // "unique_entity_types": 5, "count": 5 - so many or more: "requiredCount < count" says no
    const u32 five = named("minecraft:adventure/arbalistic", "arbalistic"),
              spear = named("minecraft:adventure/spear_many_mobs", "spear_many_mobs");
    EXPECT_FALSE(number_is(five, 4));
    EXPECT_TRUE(number_is(five, 5));
    EXPECT_FALSE(number_is(five, 6));
    EXPECT_FALSE(number_is(spear, 4));
    EXPECT_TRUE(number_is(spear, 5));
    EXPECT_TRUE(number_is(spear, 6));
}

// "effects": each of them, and nothing of how strong it is.
TEST(Criteria, EveryEffectAtOnce) {
    const u32 potions = named("minecraft:nether/all_potions", "all_effects");
    const std::set<u32> wanted = {fx::kFireResistance, fx::kFreezing, fx::kInfested,   fx::kInvisibility, fx::kJumpBoost,
                                  fx::kNightVision,    fx::kOozing,   fx::kPoison,     fx::kRegeneration, fx::kResistance,
                                  fx::kSlowFalling,    fx::kSlowness, fx::kSpeed,      fx::kStrength,     fx::kWaterBreathing,
                                  fx::kWeakness,       fx::kWeaving,  fx::kWindCharged};
    std::set<u32> asked;
    EXPECT_TRUE(holds(potions, field::kEffects, [&](u32 cond) {
        criteria::any_of_set(table::kConds[cond].a, [&](u32 effect) { return asked.insert(effect), false; });
        return true;
    }));
    EXPECT_EQ(asked, wanted);
}

// ---------------------------------------------------------------------------- a menu's look at its player's slots

namespace {

struct Looked {
    Menu m;
    Effects fx;
    std::vector<std::pair<u32, u32>> look(bool own = false) {  // (item, how many) of each that is found
        std::vector<std::pair<u32, u32>> found;
        m.look(own, [&](const ItemStack& s) { found.emplace_back(s.item(), s.count()); });
        return found;
    }
    void close() { m.close({false, fx}); }
};
using Found = std::vector<std::pair<u32, u32>>;

}  // namespace

// AbstractContainerMenu.triggerSlotListeners, for ServerPlayer's listener: slot by slot of the menu, what is another stack than
// when that slot was last looked at.
TEST(Criteria, AMenuLooksAtItsPlayersSlots) {
    Looked p;
    for (u32 i = 0; i <= inv::kOffhand; ++i) p.m.inv.items[i] = ItemStack(it::kStone, i + 1);
    // Of its own: the armor from the head down, the inventory, the hotbar, the off hand (slots 5 .. 45).
    Found want = {{it::kStone, 40}, {it::kStone, 39}, {it::kStone, 38}, {it::kStone, 37}};
    for (u32 i = 9; i < 36; ++i) want.emplace_back(it::kStone, i + 1);
    for (u32 i = 0; i < 9; ++i) want.emplace_back(it::kStone, i + 1);
    want.emplace_back(it::kStone, 41);
    EXPECT_EQ(p.look(), want);
    EXPECT_EQ(p.look(), Found{});  // (and once is enough)

    p.m.inv.items[3].grow(1), p.m.inv.items[20] = {}, p.m.inv.items[inv::kFeet] = one(it::kIronBoots);
    EXPECT_EQ(p.look(), (Found{{it::kIronBoots, 1}, {0, 0}, {it::kStone, 5}}));  // (a stack that is gone is one that changed)
    p.m.craft[0] = p.m.carried = one(it::kDiamond);                              // (no slot of its inventory, either of them)
    p.m.inv.items[inv::kBody] = one(it::kDiamond);
    EXPECT_EQ(p.look(), Found{});
    p.m.inv.items[3] = stack_of({nbt_bytes::s("id", "minecraft:stone"), nbt_bytes::i("count", 5),
                                 nbt_bytes::c("components", {nbt_bytes::i("minecraft:repair_cost", 1)})});
    EXPECT_EQ(p.look(), (Found{{it::kStone, 5}}));  // (what it carries is of it)
}

// A menu that opens has looked at nothing yet: "container.addSlotListener(containerListener)" finds every stack there is, but for
// what only the player's own menu shows. As it closes that one has seen what it saw.
TEST(Criteria, AMenuThatOpensFindsEverything) {
    Looked p;
    p.m.inv.items[0] = one(it::kDirt), p.m.inv.items[9] = one(it::kStone), p.m.inv.items[inv::kOffhand] = one(it::kShield);
    EXPECT_EQ(p.look().size(), 3u);
    p.m.open(Menu::Kind::kCrafting, 1);
    EXPECT_EQ(p.look(), (Found{{it::kStone, 1}, {it::kDirt, 1}}));
    EXPECT_EQ(p.look(), Found{});
    p.m.inv.items[inv::kOffhand] = one(it::kTorch);
    p.m.inv.items[1] = one(it::kGravel);
    EXPECT_EQ(p.look(), (Found{{it::kGravel, 1}}));
    p.close();
    EXPECT_EQ(p.look(), (Found{{it::kTorch, 1}}));
    // A lectern shows none of them: what comes in the meantime is found when it is closed, and nothing else.
    p.m.open(Menu::Kind::kLectern, 2);
    p.m.inv.items[2] = one(it::kSand);
    EXPECT_EQ(p.look(), Found{});
    EXPECT_EQ(p.look(true), (Found{{it::kSand, 1}}));
    p.m.inv.items[2].grow(1);
    p.close();
    EXPECT_EQ(p.look(), (Found{{it::kSand, 2}}));
    // Who comes back from death has a new menu; who comes from another dimension has its own, which has seen it all.
    p.m.forget_looks();
    EXPECT_EQ(p.look().size(), 5u);
    p.m.inv.items[4] = one(it::kGoldIngot);
    p.m.looked_at_all();
    EXPECT_EQ(p.look(), Found{});
}

// What is found is a stack by itself, and the look goes on with what is there: an award in the middle of it may move anything.
TEST(Criteria, ALookOutlivesWhatComesOfIt) {
    Looked p;
    p.m.inv.items[9] = one(it::kStone), p.m.inv.items[10] = one(it::kDirt), p.m.inv.items[11] = one(it::kSand);
    Found found;
    p.m.look(false, [&](const ItemStack& s) {
        const u32 item = s.item();
        p.m.inv.items[9] = {}, p.m.inv.items[10] = ItemStack(it::kGravel, 7);
        found.emplace_back(s.item(), s.count());
        EXPECT_EQ(s.item(), item);
    });
    EXPECT_EQ(found, (Found{{it::kStone, 1}, {it::kGravel, 7}, {it::kSand, 1}}));
    EXPECT_EQ(p.look(), (Found{{0, 0}}));
}
