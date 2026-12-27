// SPDX-License-Identifier: GPL-3.0-or-later
// What is a piglin's that needs no game (server/mobs/mob_piglins.cpp, behaviors_piglins.cpp): the table it barters by, with its
// draws written down; what it keeps away from, and which of several; what it loves and guards, as the jar's tags have it
// (data/minecraft/tags/{item,block}/piglin_*.json, guarded_by_piglins.json); and that what it carries is given back with its
// mind. What it does in a game is tests/integration/scenarios/piglins.py's.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <iterator>
#include <new>
#include <string_view>
#include <utility>
#include <vector>

#include "../members.hpp"
#include "../states.hpp"
#include "base/among.hpp"
#include "item/components.hpp"
#include "item/stack.hpp"
#include "server/items/loot.hpp"
#include "server/mobs/piglin_ai.hpp"
#include "server/mobs/piglins.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using item::ItemStack;
using proto::BlockPos;
namespace entity_type = proto::gen::entity_type;
namespace it = proto::gen::item;
namespace loot = server::loot;
namespace mobs = proto::gen::mobs;
namespace of = proto::gen::mobs::piglins;
using PiglinCode = server::ClassCode<server::Piglin>;

// ---------------------------------------------------------------------------- what it gives for a gold ingot

namespace {

struct Draws {
    std::vector<u32> ints;      // what nextInt(bound) answers, in the order it is asked
    std::vector<u32> bounds{};  // ...and what it was asked
};

// PiglinAi.getBarterResponseItems, with these draws: the one thing it gives. A draw that is not made, or one too many, fails.
loot::Drop barter(std::vector<u32> ints, const std::vector<u32>& bounds) {
    const ItemStack nothing;
    Draws draws{std::move(ints)};
    loot::Who who;
    who.type = entity_type::kPiglin, who.living = true;
    loot::Context ctx{world::kAir,
                      &nothing,
                      true,
                      &draws,
                      [](void*, i32) { return world::kAir; },
                      [](void*) {
                          ADD_FAILURE() << "no float is drawn";
                          return 0.0f;
                      },
                      [](void* user, u32 bound) {
                          Draws& d = *static_cast<Draws*>(user);
                          d.bounds.push_back(bound);
                          if (d.bounds.size() <= d.ints.size()) return d.ints[d.bounds.size() - 1];
                          ADD_FAILURE() << "a draw too many, below " << bound;
                          return 0u;
                      }};
    ctx.who[0] = &who;
    loot::Drop out[loot::kMaxDrops];
    const u32 n = loot::table_loot(ctx, proto::gen::loot::kPiglinBartering, out);
    EXPECT_EQ(n, 1u) << "one thing for an ingot";
    EXPECT_EQ(draws.bounds, bounds);
    return out[0];
}

}  // namespace

// Its entries in their order, of a weight of 469 in all: each at the first and the last number that is its own, with the least
// and the most of it.
TEST(Piglins, GiveWhatTheirTableSays) {
    struct Entry {
        u32 item, weight;
        i32 least, most;
    };
    static constexpr Entry kEntries[] = {
        {it::kEnchantedBook, 5, 1, 1}, {it::kIronBoots, 8, 1, 1},       {it::kPotion, 8, 1, 1},
        {it::kSplashPotion, 8, 1, 1},  {it::kPotion, 10, 1, 1},         {it::kIronNugget, 10, 10, 36},
        {it::kEnderPearl, 10, 2, 4},   {it::kDriedGhast, 10, 1, 1},     {it::kString, 20, 3, 9},
        {it::kQuartz, 20, 5, 12},      {it::kObsidian, 40, 1, 1},       {it::kCryingObsidian, 40, 1, 3},
        {it::kFireCharge, 40, 1, 1},   {it::kLeather, 40, 2, 4},        {it::kSoulSand, 40, 2, 8},
        {it::kNetherBrick, 40, 2, 8},  {it::kSpectralArrow, 40, 6, 12}, {it::kGravel, 40, 8, 16},
        {it::kBlackstone, 40, 8, 16},
    };
    u32 from = 0;
    for (const Entry& e : kEntries) {
        const bool enchants = e.item == it::kEnchantedBook || e.item == it::kIronBoots;
        const u32 last = from + e.weight - 1, more = static_cast<u32>(e.most - e.least);
        for (const auto& [number, count] : {std::pair{from, 0u}, std::pair{last, more}}) {
            SCOPED_TRACE(testing::Message() << number << ": item " << e.item);
            std::vector<u32> ints{number}, bounds{469};
            if (more) ints.push_back(count), bounds.push_back(more + 1);  // "Mth.nextInt(random, min, max)"
            // EnchantRandomlyFunction, of the one it may be: which, and which of its three levels.
            if (enchants) ints.insert(ints.end(), {0, 1}), bounds.insert(bounds.end(), {1, 3});
            const loot::Drop got = barter(ints, bounds);
            const ItemStack stack = loot::stack_of(got);
            EXPECT_EQ(stack.item(), e.item);
            EXPECT_EQ(got.count, e.least + static_cast<i32>(count));
            if (e.item == it::kIronBoots) {
                EXPECT_EQ(stack.enchantment_level(proto::gen::reg::enchantment::kSoulSpeed), 2u);
            }
            if (e.item == it::kPotion || e.item == it::kSplashPotion) {
                ASSERT_LT(got.potion, std::size(proto::gen::static_registry::kPotionNames));
                EXPECT_EQ(proto::gen::static_registry::kPotionNames[got.potion],
                          e.weight == 10 ? "minecraft:water" : "minecraft:fire_resistance");
            }
        }
        from += e.weight;
    }
    EXPECT_EQ(from, 469u);
}

// ---------------------------------------------------------------------------- what it keeps away from

namespace {

struct Field {
    world::FlatGenerator gen{-64, 24, world::FlatGenerator::default_layers(), 39};
    world::Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    Field() {
        for (i32 cx = -1; cx <= 1; ++cx)
            for (i32 cz = -1; cz <= 1; ++cz) dim.ticking(cx, cz);
    }
    void put(i32 x, i32 y, i32 z, std::string_view what) { dim.set_block(x, y, z, state_of(what)); }
    // What a piglin at the block nought, -50, nought finds, from there; far off: nothing.
    std::array<i32, 3> finds() const {
        BlockPos at;
        if (!server::Behaviors::nearest_repellent(dim, {0, -50, 0}, PiglinCode::repels, at)) return {99, 99, 99};
        return {at.x, at.y + 50, at.z};
    }
};
constexpr std::array<i32, 3> kNothing{99, 99, 99};

}  // namespace

TEST(Piglins, KnowWhatRepelsThem) {
    for (const std::string_view what :
         {"minecraft:soul_fire", "minecraft:soul_torch", "minecraft:soul_wall_torch", "minecraft:soul_lantern",
          "minecraft:soul_campfire", "minecraft:soul_campfire[lit=true,waterlogged=false]"})
        EXPECT_TRUE(PiglinCode::repels(state_of(what))) << what;
    // (A soul campfire that is out: PiglinSpecificSensor.isValidRepellent.)
    for (const std::string_view what :
         {"minecraft:soul_campfire[lit=false]", "minecraft:campfire", "minecraft:fire", "minecraft:torch", "minecraft:lantern",
          "minecraft:soul_sand", "minecraft:warped_fungus", "minecraft:air"})
        EXPECT_FALSE(PiglinCode::repels(state_of(what))) << what;
}

// "level.findBlocksInBoxByManhattanDistance(body.blockPosition(), 8, 4)": by how many steps it is off, then from the west, from
// below, and south before north.
TEST(Piglins, FindTheNearestOfThem) {
    Field f;
    EXPECT_EQ(f.finds(), kNothing);
    f.put(9, -50, 0, "minecraft:soul_torch");
    f.put(0, -45, 0, "minecraft:soul_torch");
    f.put(3, -50, 0, "minecraft:soul_campfire[lit=false]");
    EXPECT_EQ(f.finds(), kNothing) << "a block too far to the side, one too far up, one that does not burn";
    f.put(8, -46, 8, "minecraft:soul_lantern");
    EXPECT_EQ(f.finds(), (std::array<i32, 3>{8, 4, 8}));
    f.put(2, -50, 0, "minecraft:soul_torch");
    EXPECT_EQ(f.finds(), (std::array<i32, 3>{2, 0, 0}));
    f.put(0, -50, -2, "minecraft:soul_torch");
    EXPECT_EQ(f.finds(), (std::array<i32, 3>{0, 0, -2}));
    f.put(0, -50, 2, "minecraft:soul_torch");
    EXPECT_EQ(f.finds(), (std::array<i32, 3>{0, 0, 2}));
    f.put(-1, -51, 0, "minecraft:soul_lantern");
    EXPECT_EQ(f.finds(), (std::array<i32, 3>{-1, -1, 0}));
    f.put(0, -49, 0, "minecraft:soul_lantern");
    EXPECT_EQ(f.finds(), (std::array<i32, 3>{0, 1, 0})) << "one step before two";
}

// ---------------------------------------------------------------------------- what is of gold

TEST(Piglins, LoveGold) {
    const auto among = [](const auto& tag, u32 id) { return base::among(tag, id); };
    for (const u32 item : {it::kGoldIngot, it::kGoldBlock, it::kRawGold, it::kNetherGoldOre, it::kDeepslateGoldOre,
                           it::kGildedBlackstone, it::kBell, it::kClock, it::kGoldenApple, it::kGoldenSword, it::kGoldenSpear,
                           it::kGoldenHelmet, it::kGoldenHorseArmor, it::kGoldenDandelion})
        EXPECT_TRUE(among(of::kLoved, item)) << item;
    // (Nuggets they take, and do not admire.)
    for (const u32 item : {it::kGoldNugget, it::kIronIngot, it::kCrossbow, it::kPorkchop})
        EXPECT_FALSE(among(of::kLoved, item)) << item;
    const auto are = [](const auto& tag, std::vector<u32> want) {
        std::sort(want.begin(), want.end());
        return members_of(tag) == want;
    };
    EXPECT_TRUE(are(of::kFood, {it::kPorkchop, it::kCookedPorkchop}));
    EXPECT_TRUE(are(of::kSafeArmor, {it::kGoldenHelmet, it::kGoldenChestplate, it::kGoldenLeggings, it::kGoldenBoots}));
    EXPECT_TRUE(are(of::kPreferredWeapons, {it::kCrossbow, it::kGoldenSpear}));
    EXPECT_TRUE(are(of::kIgnoredByBabies, {it::kLeather}));
    EXPECT_TRUE(are(of::kRepellentItems, {it::kSoulTorch, it::kSoulLantern, it::kSoulCampfire}));
}

TEST(Piglins, GuardTheirGoldAndEveryChest) {
    u32 guarded = 0;
    for (const std::string_view what :
         {"minecraft:gold_block", "minecraft:raw_gold_block", "minecraft:gilded_blackstone", "minecraft:gold_ore",
          "minecraft:nether_gold_ore", "minecraft:deepslate_gold_ore", "minecraft:chest", "minecraft:trapped_chest",
          "minecraft:barrel", "minecraft:ender_chest", "minecraft:shulker_box", "minecraft:red_shulker_box",
          "minecraft:copper_chest", "minecraft:waxed_oxidized_copper_chest"}) {
        EXPECT_TRUE(server::piglins::guarded(world::find_block(what))) << what;
        ++guarded;
    }
    EXPECT_EQ(guarded, 14u);
    for (const std::string_view what :
         {"minecraft:stone", "minecraft:hopper", "minecraft:furnace", "minecraft:iron_block", "minecraft:bell",
          "minecraft:light_weighted_pressure_plate", "minecraft:dispenser", "minecraft:air"})
        EXPECT_FALSE(server::piglins::guarded(world::find_block(what))) << what;
    // Three ores; a chest, a trapped one, a barrel, an ender chest; three blocks of gold; the shulker boxes; the copper chests.
    EXPECT_EQ(members_of(of::kGuarded).size(), 3u + 4u + 3u + 17u + 8u);
}

// ---------------------------------------------------------------------------- what it carries

// A stack that has components holds a patch of its thread's store (item::Patches counts who holds it), and a mind's own states
// are plain memory: they end with it, whoever ends it (Game::end_mind, ~Game).
TEST(Piglins, WhatOneCarriesIsGivenBackWithItsMind) {
    constexpr usize kRoom = sizeof(ai::Mind) + server::own_end(mobs::kMobOf[entity_type::kPiglin]);
    alignas(64) u8 bytes[kRoom] = {};
    ai::Mind* const m = new (bytes) ai::Mind{};
    m->type = entity_type::kPiglin;
    const u32 before = item::patches().live();
    {
        const u8 damage[] = {7};
        item::PatchBuilder worn;
        worn.set(proto::gen::component::kDamage, damage);
        item::PatchId id = 0;
        ASSERT_EQ(worn.build(id), item::Verdict::kOk);
        ItemStack stack(it::kGoldenSword, 1, id);
        auto& carried = server::own<server::PiglinOwn>(*m, mobs::kClassPiglin).inventory;
        carried[0] = stack;
        carried[7] = std::move(stack);
    }
    EXPECT_EQ(item::patches().live(), before + 1);
    server::end_own(*m);
    EXPECT_EQ(item::patches().live(), before);
}
