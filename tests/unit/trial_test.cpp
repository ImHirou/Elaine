// SPDX-License-Identifier: GPL-3.0-or-later
// What a trial spawner goes by: every config of the 26.3 jar as its table has it, its tag as the codecs read and write it -
// with numbers no codec lets through -, how many mobs and when, and the loot tables its mobs are dressed from.
#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

#include "item/codec.hpp"
#include "item/components.hpp"
#include "nbt_bytes.hpp"
#include "proto/gen/current.hpp"
#include "server/blocks/trial_config.hpp"
#include "server/items/loot.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP

namespace {

namespace nb = nbt_bytes;
namespace it = proto::gen::item;
namespace comp = item::component;
namespace ench = proto::reg::enchantment;
namespace types = proto::gen::entity_type;
using nb::Bytes;
using nb::operator+;
using server::TrialConfig;
using server::TrialSpawner;

Bytes f(std::string_view name, float v) { return nb::entry(5, name, nb::be32(std::bit_cast<u32>(v))); }
Bytes d(std::string_view name, double v) { return nb::entry(6, name, nb::be64(std::bit_cast<u64>(v))); }
Bytes g(std::string_view name, u64 v) { return nb::entry(4, name, nb::be64(v)); }

TrialSpawner read(const Bytes& compound) {
    nbt::Doc doc;
    const Bytes root = nb::root(10, compound);
    EXPECT_EQ(doc.parse(root, nbt::Form::kNameless, nbt::kUntrusted), nbt::Error::kNone);
    TrialSpawner s;
    server::read_trial_spawner(doc.root(), s);
    return s;
}
Bytes written(const TrialSpawner& s) {
    base::ByteBuf out;
    nbt::Writer w(out);
    server::write_trial_spawner(s, w);
    w.end_compound();
    return {out.data, out.data + out.len};
}
TrialConfig config(std::initializer_list<Bytes> entries) {
    return read(nb::compound({nb::c("normal_config", entries)})).normal.own;
}

// ---- every config of the jar (data/minecraft/trial_spawner)

struct Expected {
    std::string_view name;
    float total, together, more_total, more_together;
    i32 ticks;
    u32 type;
    std::string_view worn;  // the table its mobs are dressed from
};
constexpr std::string_view kMelee = "minecraft:equipment/trial_chamber_melee",
                           kRanged = "minecraft:equipment/trial_chamber_ranged";
constexpr Expected kExpected[] = {
    {"breeze/normal", 2, 1, 1, 0.5f, 20, types::kBreeze, {}},
    {"breeze/ominous", 4, 2, 1, 0.5f, 20, types::kBreeze, {}},
    {"melee/husk/normal", 6, 3, 2, 0.5f, 20, types::kHusk, {}},
    {"melee/husk/ominous", 6, 3, 2, 0.5f, 20, types::kHusk, kMelee},
    {"melee/spider/normal", 6, 3, 2, 0.5f, 20, types::kSpider, {}},
    {"melee/spider/ominous", 12, 4, 2, 0.5f, 20, types::kSpider, {}},
    {"melee/zombie/normal", 6, 3, 2, 0.5f, 20, types::kZombie, {}},
    {"melee/zombie/ominous", 6, 3, 2, 0.5f, 20, types::kZombie, kMelee},
    {"ranged/poison_skeleton/normal", 6, 3, 2, 0.5f, 20, types::kBogged, {}},
    {"ranged/poison_skeleton/ominous", 6, 3, 2, 0.5f, 20, types::kBogged, kRanged},
    {"ranged/skeleton/normal", 6, 3, 2, 0.5f, 20, types::kSkeleton, {}},
    {"ranged/skeleton/ominous", 6, 3, 2, 0.5f, 20, types::kSkeleton, kRanged},
    {"ranged/stray/normal", 6, 3, 2, 0.5f, 20, types::kStray, {}},
    {"ranged/stray/ominous", 6, 3, 2, 0.5f, 20, types::kStray, kRanged},
    {"slow_ranged/poison_skeleton/normal", 6, 4, 2, 2, 160, types::kBogged, {}},
    {"slow_ranged/poison_skeleton/ominous", 6, 4, 2, 2, 160, types::kBogged, kRanged},
    {"slow_ranged/skeleton/normal", 6, 4, 2, 2, 160, types::kSkeleton, {}},
    {"slow_ranged/skeleton/ominous", 6, 4, 2, 2, 160, types::kSkeleton, kRanged},
    {"slow_ranged/stray/normal", 6, 4, 2, 2, 160, types::kStray, {}},
    {"slow_ranged/stray/ominous", 6, 4, 2, 2, 160, types::kStray, kRanged},
    {"small_melee/baby_zombie/normal", 6, 2, 2, 0.5f, 20, types::kZombie, {}},
    {"small_melee/baby_zombie/ominous", 6, 2, 2, 0.5f, 20, types::kZombie, kMelee},
    {"small_melee/cave_spider/normal", 6, 3, 2, 0.5f, 20, types::kCaveSpider, {}},
    {"small_melee/cave_spider/ominous", 12, 4, 2, 0.5f, 20, types::kCaveSpider, {}},
    {"small_melee/silverfish/normal", 6, 3, 2, 0.5f, 20, types::kSilverfish, {}},
    {"small_melee/silverfish/ominous", 12, 4, 2, 0.5f, 20, types::kSilverfish, {}},
    {"small_melee/slime/normal", 6, 3, 2, 0.5f, 20, types::kSlime, {}},
    {"small_melee/slime/ominous", 12, 4, 2, 0.5f, 20, types::kSlime, {}},
};

TEST(Trials, EveryConfigOfTheJarIsRead) {
    ASSERT_EQ(server::trial_configs(), std::size(kExpected));
    for (u32 i = 0; i < std::size(kExpected); ++i) {
        const Expected& e = kExpected[i];
        const std::string name = "minecraft:trial_chamber/" + std::string(e.name);
        EXPECT_EQ(server::trial_config_name(i), name);
        ASSERT_EQ(server::find_trial_config(name), static_cast<i32>(i));
        const TrialConfig& c = server::trial_config(i);
        EXPECT_EQ(c.spawn_range, 4) << name;
        EXPECT_EQ(c.total_mobs, e.total) << name;
        EXPECT_EQ(c.simultaneous_mobs, e.together) << name;
        EXPECT_EQ(c.total_added, e.more_total) << name;
        EXPECT_EQ(c.simultaneous_added, e.more_together) << name;
        EXPECT_EQ(c.ticks_between_spawn, e.ticks) << name;
        EXPECT_EQ(c.ominous_items, "minecraft:spawners/trial_chamber/items_to_drop_when_ominous") << name;
        // Slimes of two sizes, a small one three times in four; else one kind, and a baby of it.
        const bool slime = e.type == types::kSlime, baby = name.find("baby") != std::string::npos;
        ASSERT_EQ(c.potentials.size(), slime ? 2u : 1u) << name;
        for (u32 k = 0; k < c.potentials.size(); ++k) {
            const server::WeightedSpawn& p = c.potentials[k];
            EXPECT_EQ(p.data.type, e.type) << name;
            EXPECT_TRUE(p.data.has_id && !p.data.custom) << name;
            EXPECT_EQ(p.weight, slime && k == 0 ? 3 : 1) << name;
            const std::string id = std::string(types::kNames[e.type]);
            EXPECT_EQ(p.data.entity, slime  ? nb::compound({nb::b("Size", static_cast<u8>(k + 1)), nb::s("id", id)})
                                     : baby ? nb::compound({nb::b("IsBaby", 1), nb::s("id", id)})
                                            : nb::compound({nb::s("id", id)}))
                << name;
            EXPECT_EQ(p.data.dressed, !e.worn.empty()) << name;
            if (e.worn.empty()) continue;
            EXPECT_EQ(p.data.equipment.loot_table, e.worn) << name;
            EXPECT_NE(server::loot::named_table(e.worn), 0u) << name;
            EXPECT_EQ(p.data.equipment.named, 0xFF) << name;  // one chance for every slot
            for (const float chance : p.data.equipment.chance) EXPECT_EQ(chance, 0.0f) << name;
        }
        ASSERT_EQ(c.eject.size(), 2u) << name;
        const bool ominous = name.ends_with("ominous");
        EXPECT_EQ(c.eject[0].table,
                  ominous ? "minecraft:spawners/ominous/trial_chamber/key" : "minecraft:spawners/trial_chamber/consumables");
        EXPECT_EQ(c.eject[1].table,
                  ominous ? "minecraft:spawners/ominous/trial_chamber/consumables" : "minecraft:spawners/trial_chamber/key");
        EXPECT_EQ(c.eject[0].weight, ominous ? 3 : 1);
        EXPECT_EQ(c.eject[1].weight, ominous ? 7 : 1);
        for (const server::WeightedTable& t : c.eject) EXPECT_NE(server::loot::named_table(t.table), 0u) << t.table;
        EXPECT_NE(server::loot::named_table(c.ominous_items), 0u);
    }
    EXPECT_EQ(server::find_trial_config("minecraft:trial_chamber/breeze"), -1);
    EXPECT_EQ(server::find_trial_config(""), -1);
    EXPECT_EQ(server::find_trial_config("minecraft:zzz"), -1);
}

// ---- its tag

TEST(Trials, ANewOneSavesNothing) {
    const TrialSpawner s;
    EXPECT_EQ(written(s), nb::compound({}));
    EXPECT_EQ(s.normal.value().spawn_range, 4);
    EXPECT_EQ(s.normal.value().total_mobs, 6.0f);
    EXPECT_EQ(s.normal.value().simultaneous_mobs, 2.0f);
    EXPECT_EQ(s.normal.value().ticks_between_spawn, 40);
    EXPECT_EQ(s.cooldown_length, 36000);
    EXPECT_EQ(s.player_range, 14);
}

TEST(Trials, ATagIsReadAndWrittenAsItsCodecsDo) {
    const Bytes uuid = nb::be32(4) + nb::be32(1) + nb::be32(0xFFFFFFFE) + nb::be32(3) + nb::be32(4);
    const Bytes zombie = nb::c("entity", {nb::s("id", "minecraft:zombie"), nb::b("IsBaby", 1)});
    const Bytes tag = nb::compound({
        nb::l("registered_players", 11, {uuid}),
        nb::l("current_mobs", 11, {uuid}),
        g("cooldown_ends_at", 70000),
        g("next_mob_spawns_at", 40),
        nb::i("total_mobs_spawned", 5),
        nb::c("spawn_data",
              {zombie, nb::c("custom_spawn_rules", {nb::entry(11, "block_light_limit", nb::be32(2) + nb::be32(0) + nb::be32(7))}),
               nb::c("equipment", {nb::s("loot_table", "minecraft:equipment/trial_chamber"),
                                   nb::c("slot_drop_chances", {f("mainhand", 0.5f), f("head", 0.0f)})})}),
        nb::s("ejecting_loot_table", "minecraft:spawners/trial_chamber/key"),
        nb::s("normal_config", "minecraft:trial_chamber/melee/husk/normal"),
        nb::c("ominous_config", {nb::i("spawn_range", 1), f("total_mobs", 1.5f), nb::i("ticks_between_spawn", 0),
                                 nb::l("spawn_potentials", 10, {nb::compound({nb::c("data", {zombie}), nb::i("weight", 2)})}),
                                 nb::l("loot_tables_to_eject", 10,
                                       {nb::compound({nb::s("data", "minecraft:chests/simple_dungeon"), nb::i("weight", 0)})}),
                                 nb::s("items_to_drop_when_ominous", "a:b")}),
        nb::i("target_cooldown_length", 0),
        nb::i("required_player_range", 128),
    });
    const TrialSpawner s = read(tag);
    ASSERT_EQ(s.detected.size(), 1u);
    EXPECT_EQ(s.detected[0], (Uuid{0x00000001FFFFFFFEull, 0x0000000300000004ull}));
    EXPECT_EQ(s.next.type, types::kZombie);
    EXPECT_EQ(s.normal.value().potentials.at(0).data.type, types::kHusk);
    EXPECT_EQ(s.ominous.value().spawn_range, 1);
    EXPECT_EQ(written(s), tag);  // ...all of it as it was
    // What a client is told: what it makes next - and when, while it is active.
    for (const bool active : {false, true}) {
        base::ByteBuf out;
        nbt::Writer w(out);
        server::write_trial_update(s, active, w);
        w.end_compound();
        nbt::Doc doc;
        Bytes told(out.data, out.data + out.len);
        told.insert(told.begin(), 10);
        ASSERT_EQ(doc.parse(told, nbt::Form::kNameless, nbt::kUntrusted), nbt::Error::kNone);
        EXPECT_EQ(doc.root().size(), active ? 2u : 1u);
        EXPECT_TRUE(doc.root().get("spawn_data"));
        EXPECT_EQ(static_cast<bool>(doc.root().get("next_mob_spawns_at")), active);
    }
}

TEST(Trials, ANumberNoCodecLetsThroughIsItsDefault) {
    for (const i32 wrong : {0, -1, 129, INT32_MIN, INT32_MAX})
        EXPECT_EQ(config({nb::i("spawn_range", static_cast<u32>(wrong))}).spawn_range, 4);
    EXPECT_EQ(config({nb::i("spawn_range", 128)}).spawn_range, 128);
    EXPECT_EQ(config({nb::i("ticks_between_spawn", 0xFFFFFFFF)}).ticks_between_spawn, 40);
    EXPECT_EQ(config({nb::i("ticks_between_spawn", INT32_MAX)}).ticks_between_spawn, INT32_MAX);
    const float inf = std::numeric_limits<float>::infinity();
    for (const float wrong :
         {-1.0f, -0.0f, inf, -inf, std::numeric_limits<float>::quiet_NaN()}) {  // (Float.compareTo: -0 < 0 < NaN)
        const TrialConfig c = config({f("total_mobs", wrong), f("simultaneous_mobs", wrong),
                                      f("total_mobs_added_per_player", wrong), f("simultaneous_mobs_added_per_player", wrong)});
        EXPECT_TRUE(c.is_default()) << wrong;
    }
    EXPECT_EQ(config({d("total_mobs", 1e300)}).total_mobs, 6.0f);  // (no float)
    EXPECT_EQ(config({f("total_mobs", 0.0f)}).total_mobs, 0.0f);
    EXPECT_EQ(config({f("total_mobs", std::numeric_limits<float>::max())}).total_mobs, std::numeric_limits<float>::max());
    EXPECT_EQ(config({nb::s("total_mobs", "3")}).total_mobs, 6.0f);

    const auto range = [](u32 v) { return read(nb::compound({nb::i("required_player_range", v)})).player_range; };
    EXPECT_EQ(range(0), 14);
    EXPECT_EQ(range(1), 1);
    EXPECT_EQ(range(129), 14);
    const auto rest = [](u32 v) { return read(nb::compound({nb::i("target_cooldown_length", v)})).cooldown_length; };
    EXPECT_EQ(rest(0xFFFFFFFF), 36000);
    EXPECT_EQ(rest(INT32_MAX), INT32_MAX);
    EXPECT_EQ(read(nb::compound({nb::i("total_mobs_spawned", 0xFFFFFFFF)})).total_spawned, 0);
    EXPECT_EQ(read(nb::compound({g("next_mob_spawns_at", static_cast<u64>(INT64_MIN))})).next_mob_spawns_at,
              INT64_MIN);  // (any long)
    EXPECT_EQ(read(nb::compound({nb::s("cooldown_ends_at", "1")})).cooldown_ends_at, 0);
}

TEST(Trials, WhatIsWrongInAConfigLeavesTheRestOfIt) {
    const Bytes pig = nb::c("data", {nb::c("entity", {nb::s("id", "pig")})});
    const TrialConfig c = config({
        nb::i("spawn_range", 500),
        nb::l(
            "spawn_potentials", 10,
            {nb::compound({pig, nb::i("weight", 0xFFFFFFFF)}),                             // a weight under nought: none of it
             nb::compound({pig}),                                                          // no weight: none
             nb::compound({nb::c("data", {nb::s("entity", "pig")}), nb::i("weight", 1)}),  // no entity: none
             nb::compound({pig, nb::i("weight", 7)}), nb::compound({pig, nb::i("weight", INT32_MAX)}),  // more than an int in all
             nb::compound({nb::c("data", {nb::c("entity", {nb::s("id", "No Name")}),
                                          nb::c("custom_spawn_rules", {nb::i("sky_light_limit", 16)}),
                                          nb::c("equipment", {f("slot_drop_chances", 1.0f)})}),
                           nb::i("weight", 1)})}),
        nb::i("ticks_between_spawn", 3),
        nb::s("loot_tables_to_eject", "none"),
        nb::s("items_to_drop_when_ominous", "Not One"),
    });
    EXPECT_EQ(c.spawn_range, 4);
    EXPECT_EQ(c.ticks_between_spawn, 3);
    ASSERT_EQ(c.potentials.size(), 2u);
    EXPECT_EQ(c.potentials[0].weight, 7);
    EXPECT_EQ(c.potentials[0].data.type, types::kPig);
    EXPECT_EQ(c.potentials[0].data.entity,
              nb::compound({nb::s("id", "minecraft:pig")}));  // (SpawnData's constructor writes it out)
    EXPECT_FALSE(c.potentials[1].data.has_id || c.potentials[1].data.custom || c.potentials[1].data.dressed);
    EXPECT_EQ(c.potentials[1].data.entity, nb::compound({}));
    EXPECT_EQ(c.eject.size(), 2u);
    EXPECT_EQ(c.ominous_items, "minecraft:spawners/trial_chamber/items_to_drop_when_ominous");
    // A field that is lenient is none as soon as anything in it is wrong: a player that is no UUID, a spawn data's rules.
    const Bytes uuid = nb::be32(4) + nb::be32(1) + nb::be32(2) + nb::be32(3) + nb::be32(4);
    const TrialSpawner s = read(nb::compound({
        nb::l("registered_players", 11, {uuid, nb::be32(1) + nb::be32(1)}),
        nb::l("current_mobs", 11, {uuid, uuid}),
        nb::c("spawn_data", {nb::c("entity", {nb::s("id", "pig")}), nb::c("custom_spawn_rules", {nb::i("sky_light_limit", 16)})}),
        nb::s("ejecting_loot_table", "Not One"),
        nb::s("normal_config", "minecraft:trial_chamber/none"),
        nb::s("ominous_config", "trial_chamber/breeze/ominous"),
    }));
    EXPECT_TRUE(s.detected.empty() && !s.has_next && s.ejecting.empty());
    EXPECT_EQ(s.mobs.size(), 1u);  // (a set)
    EXPECT_EQ(s.normal.entry, -1);
    EXPECT_TRUE(s.normal.own.is_default());
    EXPECT_EQ(s.ominous.value().total_mobs, 4.0f);
}

// ---- how many, and when

TEST(Trials, HowManyMobsItMakesForSoManyPlayers) {
    const TrialConfig& husks =
        server::trial_config(static_cast<u32>(server::find_trial_config("minecraft:trial_chamber/melee/husk/normal")));
    EXPECT_EQ(husks.target_total(0), 6);
    EXPECT_EQ(husks.target_total(3), 12);
    EXPECT_EQ(husks.target_simultaneous(0), 3);
    EXPECT_EQ(husks.target_simultaneous(1), 3);  // 3.5
    EXPECT_EQ(husks.target_simultaneous(2), 4);
    TrialConfig c;
    c.total_mobs = c.total_added = std::numeric_limits<float>::max();
    EXPECT_EQ(c.target_total(0), INT32_MAX);  // (int) of what no int holds
    EXPECT_EQ(c.target_total(9), INT32_MAX);  // ...of an infinity
    c.total_mobs = c.total_added = 0.0f;
    EXPECT_EQ(c.target_total(500), 0);
}

TEST(Trials, WhenItsShutterOpensAndItsRewardsCome) {
    EXPECT_FALSE(server::ready_to_open_shutter(1039, 37000, 36000));  // beaten at 1000
    EXPECT_TRUE(server::ready_to_open_shutter(1040, 37000, 36000));
    // A world of 16777217 ticks and more: a float has no odd numbers there.
    EXPECT_TRUE(server::ready_to_open_shutter(16777259, 16777220 + 36000, 36000));
    EXPECT_FALSE(server::ready_to_eject(1040, 37000, 36000));
    EXPECT_TRUE(server::ready_to_eject(1060, 37000, 36000));
    EXPECT_FALSE(server::ready_to_eject(1061, 37000, 36000));
    EXPECT_TRUE(server::ready_to_eject(1090, 37000, 36000));
    server::ready_to_eject(INT64_MAX, INT64_MIN, INT32_MAX);  // (wraps)
    EXPECT_TRUE(server::scans_now(0, 40));
    EXPECT_FALSE(server::scans_now(0, 41));
    EXPECT_TRUE(server::scans_now(-7, 27));
    EXPECT_TRUE(server::scans_now(INT64_MAX, INT64_MAX - 5) == ((-2 - 5) % 20 == 0));
}

TEST(Trials, WhatAnOminousOneDropsIsItsNeighbourhoods) {
    EXPECT_EQ(server::dispensing_seed(7, 0, 0, 0), 7);
    EXPECT_EQ(server::dispensing_seed(7, 29, 19, 29), 7);
    // BlockPos.asLong of (1, -4, -1): twenty-six bits of x, twenty-six of z, twelve of y.
    const u64 packed = 1ull << 38 | 0x3FFFFFFull << 12 | 0xFFC;
    EXPECT_EQ(server::dispensing_seed(0, 31, -61, -1), static_cast<i64>(packed));
    EXPECT_EQ(server::dispensing_seed(-1, 31, -61, -1), static_cast<i64>(packed - 1));
}

// ---- what its mobs wear (data/minecraft/loot_table/equipment)

struct Script {
    std::vector<float> floats;
    std::vector<std::pair<u32, u32>> ints;  // the bound that is asked for, and what comes
    usize float_at = 0, int_at = 0;
};
std::vector<item::ItemStack> worn(std::string_view table, Script s) {
    static const item::ItemStack kNoTool;
    const server::loot::Context ctx{world::kAir,
                                    &kNoTool,
                                    true,
                                    &s,
                                    [](void*, i32) { return world::kAir; },
                                    [](void* user) {
                                        Script& now = *static_cast<Script*>(user);
                                        EXPECT_LT(now.float_at, now.floats.size());
                                        return now.floats.at(now.float_at++);
                                    },
                                    [](void* user, u32 bound) {
                                        Script& now = *static_cast<Script*>(user);
                                        EXPECT_LT(now.int_at, now.ints.size());
                                        EXPECT_EQ(now.ints.at(now.int_at).first, bound);
                                        return now.ints.at(now.int_at++).second;
                                    }};
    std::vector<item::ItemStack> out;
    server::loot::table_stacks(ctx, server::loot::named_table(table), out);
    EXPECT_EQ(s.float_at, s.floats.size()) << table;
    EXPECT_EQ(s.int_at, s.ints.size()) << table;
    return out;
}
// ArmorTrim as a stack has it: two holders, each an entry's id and one.
Bytes trim(std::string_view material, std::string_view pattern) {
    const auto id = [](auto& names, std::string_view name) {
        return static_cast<u8>(std::find(std::begin(names), std::end(names), name) - std::begin(names) + 1);
    };
    return {id(proto::reg::trim_material::kNames, material), id(proto::reg::trim_pattern::kNames, pattern)};
}
Bytes component(const item::ItemStack& stack, u32 type) {
    const auto found = item::effective(stack, type);
    return {found.value.begin(), found.value.end()};
}

TEST(Trials, WhatItsMobsWear) {
    item::load_defaults();
    u32 known = 0;
    while (!server::loot::equipment_table_name(known).empty()) ++known;
    EXPECT_EQ(known, 3u);
    // One table in another, one written into that: which armour (4 of 7 chainmail, 2 iron, 1 diamond), a coin for the helmet, one
    // for the chestplate - then the sword (iron 4, sharp 1, one that knocks back 1, diamond 1).
    auto got = worn("minecraft:equipment/trial_chamber_melee", {{0.4f, 0.6f}, {{7, 5}, {7, 4}}});
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[0].item(), it::kIronHelmet);
    EXPECT_EQ(component(got[0], comp::kTrim), trim("minecraft:copper", "minecraft:flow"));
    for (const u32 e : {ench::kProtection, ench::kFireProtection, ench::kProjectileProtection})
        EXPECT_EQ(got[0].enchantment_level(e), 4u);
    EXPECT_EQ(got[1].item(), it::kIronSword);
    EXPECT_EQ(got[1].enchantment_level(ench::kSharpness), 1u);
    got = worn("minecraft:equipment/trial_chamber_melee", {{0.5f, 0.49f}, {{7, 3}, {7, 6}}});
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[0].item(), it::kChainmailChestplate);
    EXPECT_EQ(component(got[0], comp::kTrim), trim("minecraft:copper", "minecraft:bolt"));
    EXPECT_EQ(got[1].item(), it::kDiamondSword);
    got = worn("minecraft:equipment/trial_chamber_ranged", {{0.0f, 0.0f}, {{7, 6}, {4, 3}}});
    ASSERT_EQ(got.size(), 3u);
    EXPECT_EQ(got[0].item(), it::kDiamondHelmet);
    EXPECT_EQ(got[1].item(), it::kDiamondChestplate);
    EXPECT_EQ(got[2].item(), it::kBow);
    EXPECT_EQ(got[2].enchantment_level(ench::kPunch), 1u);
    EXPECT_EQ(server::loot::named_table("minecraft:equipment/none"), 0u);
    EXPECT_EQ(server::loot::chest_table("minecraft:equipment/trial_chamber"), -1);  // (no container is filled by it)
}

// ---- what is seen through (ClipContext.Block.VISUAL)

TEST(Trials, WhatOfABlockIsInTheWayOfSeeing) {
    const auto boxes = [](std::string_view block) {
        bool dynamic = false;
        const u32 id = world::find_block(block);
        EXPECT_NE(id, world::kNoId) << block;
        return world::visual_boxes(world::block_info(id).default_state, dynamic);
    };
    for (const std::string_view clear :
         {"minecraft:glass", "minecraft:tinted_glass", "minecraft:red_stained_glass", "minecraft:iron_bars",
          "minecraft:glass_pane", "minecraft:copper_grate", "minecraft:short_grass", "minecraft:powder_snow"})
        EXPECT_TRUE(boxes(clear).empty()) << clear;
    for (const std::string_view full :
         {"minecraft:stone", "minecraft:oak_leaves", "minecraft:soul_sand", "minecraft:mud", "minecraft:ice"}) {
        ASSERT_EQ(boxes(full).size(), 1u) << full;
        EXPECT_EQ(boxes(full)[0].max[1], 1.0) << full;  // (soul sand, which a body sinks into, as well)
    }
    ASSERT_FALSE(boxes("minecraft:oak_fence").empty());
    EXPECT_EQ(boxes("minecraft:oak_fence")[0].max[1], 1.0);  // (and not the block and a half that stops a body)
}

}  // namespace
