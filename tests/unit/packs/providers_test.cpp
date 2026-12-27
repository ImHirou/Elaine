// SPDX-License-Identifier: GPL-3.0-or-later
// What packs say of trial spawners, of what a mob's equipment is enchanted by, and of what an item makes of a block
// (server/packs/read/{trial_spawners,enchantment_providers,transformers}.cpp), and what the last two are made of: numbers that
// are drawn, block states that are provided, questions about blocks (int_provider.hpp, state_provider.hpp).
//
// What no file of the jar's says, and has a test of its own: every kind of number but a plain one; every kind of block state
// provider and of predicate but four; a transform with a sound of its own, that costs nothing, that takes no stack; a config with
// a range, with rules for light, with a wrong weight.
#include <algorithm>
#include <map>
#include <memory>

#include "item/codec.hpp"
#include "numbers.hpp"
#include "oracle.hpp"
#include "proto/tags.hpp"
#include "server/blocks/enchanting.hpp"
#include "server/blocks/trial_config.hpp"
#include "server/items/loot.hpp"
#include "server/mobs/equipment.hpp"
#include "server/packs/block_transformer.hpp"
#include "server/packs/enchantment_provider.hpp"
#include "server/packs/library.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "worldgen/normal_noise.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_STATIC_IDS_HPP
#include PROTO_GEN_TRIALS_HPP
#include PROTO_GEN_WORLDGEN_FEATURES_HPP

using namespace pack_numbers;
namespace blk = proto::gen::block;
namespace it = proto::gen::item;
using item::ItemStack;
using proto::BlockPos;
using Random = worldgen::XoroshiroRandom;
using world::BlockState;

namespace {

Draws draws_of(Random& r) {
    return {&r, [](void* p, i32 bound) { return static_cast<Random*>(p)->next_int(bound); },
            [](void* p) { return static_cast<Random*>(p)->next_float(); },
            [](void* p) { return static_cast<Random*>(p)->next_gaussian(); }};
}

// A few blocks about (0, 0, 0), and air.
struct Around final : StateLevel {
    std::map<std::tuple<i32, i32, i32>, BlockState> blocks;
    bool grows = true, free = true;
    u32 biome_here = 3;
    Around() { min_y = -64, height = 384, sea_level = 63, left = 1 << 20; }
    BlockState state(BlockPos p) override {
        const auto at = blocks.find({p.x, p.y, p.z});
        return at == blocks.end() ? world::kAir : at->second;
    }
    bool survives(BlockState, BlockPos) override { return grows; }
    bool sturdy(BlockPos p, u32 dir) override { return world::face_sturdy(state(p), dir); }
    u32 biome(BlockPos) override { return biome_here; }
    bool unobstructed(BlockPos) override { return free; }
};

struct Provided : PackNumbers {
    std::unique_ptr<Run> registries;
    std::vector<Problems::Wrong> wrong;
    Once made;

    // Everything of these three kinds that the packs say.
    void read(const Strings& on) {
        registries = run(on);
        const Resources files = laid(on);
        const Numbers numbers;
        Problems problems(files);
        made.start = {}, made.trials.reset();
        const Reading r{files, numbers, problems, {}};
        read_trial_spawners(r, made), read_enchantment_providers(r, made), read_transformers(r, made);
        wrong = problems.all();
    }
    std::string why(std::string_view id) const {
        for (const Problems::Wrong& w : wrong)
            if (w.id == id) return w.what;
        return {};
    }
    static std::string file(const std::string& name, const std::string& provider, const std::string& more = {}) {
        return name + ".json=[{\"block_state_provider\":" + provider + more + "}]";
    }
    static std::string transform(const std::string& name, const std::string& provider, const std::string& more = {}) {
        return file("x/block_transformer/" + name, provider, more);
    }
    const BlockTransform& transform_of(std::string_view id) const {
        const u32 n = reg::find(reg::registries[reg::block_transformer::kRegistry], id);
        return made.start.transformers->all.at(n)->front();
    }
    // What the only transform of `id` makes of a block at (0, 0, 0).
    i32 makes(std::string_view id, Around& place, i64 seed = 1) const {
        Random random(seed);
        return transform_of(id).provider.optional_state(place, draws_of(random), {0, 0, 0});
    }
};
BlockState first_of(std::string_view name) { return world::block_info(world::find_block(name)).default_state; }

std::vector<u8> tag_of_config(const server::TrialConfig& c) {
    base::ByteBuf out;
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    server::write_trial_config(c, w);
    w.end_compound();
    return {out.data, out.data + out.len};
}

}  // namespace

// ---------------------------------------------------------------------------- the oracle

TEST(PackProviders, TheJarsTrialSpawnersAreTheProgramsRows) {
    constexpr usize kJars = std::size(proto::gen::trials::kConfigs);
    const auto check = [](const server::TrialConfigs& made, usize from) {
        ASSERT_EQ(made.all.size(), from + kJars);
        for (u32 i = 0; i < kJars; ++i) {
            const auto& one = made.all[from + i];
            const std::string_view own = proto::gen::trials::kConfigs[i].name;
            EXPECT_EQ(std::string_view(one.name).substr(one.name.find(':')), own.substr(own.find(':')));
            EXPECT_EQ(made.by_name.at(one.name), from + i);
            EXPECT_EQ(tag_of_config(one.config), tag_of_config(server::trial_config(i))) << own;
        }
    };
    Once made;
    {
        oracle::Jar jar;
        read_trial_spawners(jar.reading(), made);
        ASSERT_NE(made.trials, nullptr);
        check(*made.trials, 0);
    }
    oracle::Twice twice({"trial_spawner"});
    read_trial_spawners(twice.reading(), made);
    check(*made.trials, kJars);
}

// What is written where the game asks one of these while no pack says anything of them (Game::enchant_by).
TEST(PackProviders, TheJarsEnchantmentProvidersAreWhatTheGameDoes) {
    namespace e = reg::enchantment;
    namespace rows = proto::gen::loot;
    const auto check = [](const EnchantmentProviders& made, usize from) {
        ASSERT_EQ(made.all.size(), from + 7);
        const auto single = [&](u32 which, u32 enchantment, i32 level) {
            const EnchantmentProvider& p = *made.all[from + which];
            EXPECT_EQ(p.kind, EnchantmentProvider::kSingle);
            EXPECT_EQ(p.enchantment, enchantment);
            EXPECT_TRUE(p.number.kind == IntProvider::kConstant && p.number.min == level);
        };
        single(kEndermanLootDrop, e::kSilkTouch, 1), single(kPillagerSpawnCrossbow, e::kPiercing, 1);
        single(kPillagerPostWave3, e::kQuickCharge, 1), single(kPillagerPostWave5, e::kQuickCharge, 2);
        single(kVindicator, e::kSharpness, 1), single(kVindicatorPostWave5, e::kSharpness, 2);
        const EnchantmentProvider& worn = *made.all[from + kMobSpawnEquipment];
        EXPECT_EQ(worn.kind, EnchantmentProvider::kByCostWithDifficulty);
        EXPECT_EQ(worn.min_cost, rows::kMobSpawnMinCost);
        EXPECT_EQ(worn.span, rows::kMobSpawnCostSpan);
        const rows::List& of = rows::kLists[rows::kMobSpawnEquipment];
        EXPECT_TRUE(std::equal(worn.enchantments.members.begin(), worn.enchantments.members.end(), rows::kRefs + of.first,
                               rows::kRefs + of.first + of.n));
        // ...and draws as the rows do.
        for (u32 seed = 0; seed < 200; ++seed) {
            const float special = static_cast<float>(seed % 5) / 4.0f;
            for (const u32 item : {u32{it::kIronHelmet}, u32{it::kBow}, u32{it::kGoldenSword}, u32{it::kStick}}) {
                Random mine(static_cast<i64>(seed * 4096 + item)), own = mine;
                ItemStack stack(item, 1), want(item, 1);
                worn.enchant(stack, draws_of(mine), special);
                const Draws all = draws_of(own);
                server::loot::Chosen chosen[server::loot::kMostChosen];
                const u32 n = server::equipment::spawn_enchantments({all.user, all.next_int, all.next_float}, item,
                                                                    server::enchanting::enchantable_value(want), special, chosen);
                for (u32 k = 0; k < n; ++k) server::loot::enchant_stack(want, chosen[k].enchantment, chosen[k].level);
                EXPECT_TRUE(item::same_item_same_components(stack, want)) << seed;
                EXPECT_EQ(mine.next_int(1 << 30), own.next_int(1 << 30)) << seed;
            }
        }
    };
    Once made;
    {
        oracle::Jar jar;
        read_enchantment_providers(jar.reading(), made);
        ASSERT_NE(made.start.providers, nullptr);
        const std::string_view names[] = {"enderman_loot_drop",         "mob_spawn_equipment",       "pillager_spawn_crossbow",
                                          "raid/pillager_post_wave_3",  "raid/pillager_post_wave_5", "raid/vindicator",
                                          "raid/vindicator_post_wave_5"};
        for (u32 i = 0; i < std::size(names); ++i)
            EXPECT_EQ(jar.numbers.find("enchantment_provider", "minecraft:" + std::string(names[i])), i);
        check(*made.start.providers, 0);
    }
    oracle::Twice twice({"enchantment_provider"});
    read_enchantment_providers(twice.reading(), made);
    check(*made.start.providers, 7);
}

// Every block there is, in every fourth of its states, under an axe, a hoe and a shovel, with air on it and without, clicked on
// top and from below.
TEST(PackProviders, TheJarsTransformersMakeWhatTheRowsMake) {
    oracle::Twice twice({"block_transformer"});
    Once made;
    read_transformers(twice.reading(), made);
    ASSERT_NE(made.start.transformers, nullptr);
    ASSERT_EQ(made.start.transformers->all.size(), 6u);
    usize changed = 0;
    Random random(1, 2);
    const Draws draws = draws_of(random);
    for (u32 t = 0; t < 6; ++t) {
        ASSERT_NE(made.start.transformers->all[t], nullptr);
        for (u32 state = 0; state < proto::gen::state::kCount; ++state) {
            const BlockState old = static_cast<BlockState>(state);
            // (The second time around some are enough.)
            if ((state & (t < 3 ? 3 : 31)) && old != world::block_info_of(old).default_state) continue;
            for (const bool air : {true, false})
                for (const u32 face : {u32{world::kDown}, u32{world::kUp}}) {
                    Around place;
                    place.blocks[{0, 0, 0}] = old;
                    if (!air) place.blocks[{0, 1, 0}] = blk::kStone;
                    const BlockTransform* by = nullptr;
                    i32 into = -1;
                    for (const BlockTransform& one : *made.start.transformers->all[t]) {
                        if (one.disallowed >> face & 1) continue;
                        if (into = one.provider.optional_state(place, draws, {0, 0, 0}); into < 0) continue;
                        by = &one;
                        break;
                    }
                    world::BlockTransform row;
                    if (!world::block_transform(t % 3 + 1, world::block_of(old), face, air, row)) {
                        ASSERT_EQ(by, nullptr) << state;
                        continue;
                    }
                    ASSERT_NE(by, nullptr) << state;
                    ASSERT_NE(row.into, 0u);
                    const u32 want = row.exact ? row.into : row.into + (old - world::block_info_of(old).first_state);
                    ASSERT_EQ(into, static_cast<i32>(want)) << state;
                    ASSERT_EQ(by->sound.number, row.sound);
                    ASSERT_EQ(by->level_event, row.level_event);
                    ASSERT_EQ(by->from_neighbors, row.from_neighbors);
                    ASSERT_EQ(by->copper_chest, row.copper_chest);
                    ASSERT_EQ(by->item_damage, static_cast<i32>(row.item_damage));
                    ASSERT_EQ(by->at_face, row.drop_at_face);
                    ASSERT_TRUE(by->consume);
                    ASSERT_EQ(by->loot, row.loot ? "minecraft:till/rooted_dirt" : "");
                    ++changed;
                }
        }
    }
    EXPECT_GT(changed, 500u);
}

// Those of the jar's that go by a noise: the layers that a run of vanilla's made of them (kProviderLayers).
TEST(PackProviders, ANoiseIsMadeOfItsSeed) {
    namespace ft = proto::gen::worldgen::feature;
    const auto among_the_jars = [](const std::vector<worldgen::Layer>& made) {
        const usize all = std::size(ft::kProviderLayers);
        for (usize from = 0; from + made.size() <= all; ++from) {
            bool same = true;
            for (usize i = 0; same && i < made.size(); ++i) {
                const ft::ProviderLayer& own = ft::kProviderLayers[from + i];
                const worldgen::Perlin& noise = made[i].noise;
                same = made[i].frequency == own.frequency && made[i].amplitude == own.amplitude &&
                       noise.offset_x == own.offsets[0] && noise.offset_y == own.offsets[1] && noise.offset_z == own.offsets[2] &&
                       std::equal(std::begin(own.perms), std::end(own.perms), noise.perms);
            }
            if (same) return true;
        }
        return false;
    };
    worldgen::NoiseParameters p;
    p.base_amplitude = 0.955388882960065;
    EXPECT_TRUE(among_the_jars(worldgen::noise_layers(p, 2345)));  // flower_flower_forest
    p.base_octave = -3;
    EXPECT_TRUE(among_the_jars(worldgen::noise_layers(p, 2345)));  // flower_meadow
    EXPECT_FALSE(among_the_jars(worldgen::noise_layers(p, 2346)));
    // As many as there are octaves, but for those that are nought; a legacy one is as loud as another measure says.
    p.octave_count = 4, p.amplitudes = {1.0, 0.0, 0.5, 2.0};
    const auto now = worldgen::noise_layers(p, 7);
    p.normalize = worldgen::NoiseParameters::kLegacy;
    const auto legacy = worldgen::noise_layers(p, 7);
    ASSERT_EQ(now.size(), 6u);
    ASSERT_EQ(legacy.size(), 6u);
    EXPECT_EQ(now[0].frequency, 0.125);
    EXPECT_EQ(now[4].frequency, 1.0);
    EXPECT_NE(now[0].amplitude, legacy[0].amplitude);
    EXPECT_EQ(now[5].noise.offset_x, legacy[5].noise.offset_x);
}

// ---------------------------------------------------------------------------- packs: trial spawners

TEST_F(Provided, TrialSpawnersOfAPack) {
    put("a",
        {R"(x/trial_spawner/mine.json={"spawn_range":9,"total_mobs":1.5,"simultaneous_mobs":0,"ticks_between_spawn":7,"spawn_potentials":[
            {"weight":2,"data":{"entity":{"id":"pig","Age":-5},"custom_spawn_rules":{"block_light_limit":[0,3]}}},{"weight":0,"data":{"entity":{}}}],
            "loot_tables_to_eject":[{"data":"x:mine","weight":3}],"items_to_drop_when_ominous":"x:drops"})",
         "minecraft/trial_spawner/trial_chamber/breeze/normal.json={}",
         R"(x/trial_spawner/none.json={"spawn_potentials":[],"loot_tables_to_eject":[]})",
         R"(x/trial_spawner/w0.json={"spawn_range":0})", R"(x/trial_spawner/w1.json={"total_mobs":-1})",
         R"(x/trial_spawner/w2.json={"ticks_between_spawn":-1})",
         R"(x/trial_spawner/w3.json={"spawn_potentials":[{"data":{"entity":{}}}]})",
         R"(x/trial_spawner/w4.json={"spawn_potentials":[{"data":{},"weight":1}]})",
         R"(x/trial_spawner/w5.json={"loot_tables_to_eject":[{"data":"a","weight":2147483647},{"data":"a","weight":1}]})",
         R"(x/trial_spawner/w6.json={"items_to_drop_when_ominous":"A b"})", R"(x/trial_spawner/w7.json={"total_mobs":-0.0})"},
        "^trial_spawner/trial_chamber/breeze/ominous");
    read({"a"});
    ASSERT_NE(made.trials, nullptr);
    for (u32 i = 0; i < 8; ++i) EXPECT_NE(why("x:w" + std::to_string(i)), "") << i;
    EXPECT_EQ(wrong.size(), 8u);
    server::set_trial_configs(made.trials);
    const auto of = [](std::string_view name) { return server::find_trial_config(name); };
    ASSERT_GE(of("x:mine"), 28);
    const server::TrialConfig& c = server::trial_config(static_cast<u32>(of("x:mine")));
    EXPECT_EQ(c.spawn_range, 9);
    EXPECT_EQ(c.total_mobs, 1.5f);
    EXPECT_EQ(c.simultaneous_mobs, 0.0f);
    EXPECT_EQ(c.ticks_between_spawn, 7);
    ASSERT_EQ(c.potentials.size(), 2u);
    EXPECT_EQ(c.potentials[0].weight, 2);
    EXPECT_EQ(c.potentials[0].data.type, u32{proto::gen::entity_type::kPig});
    EXPECT_TRUE(c.potentials[0].data.custom);
    EXPECT_EQ(c.potentials[0].data.block_max, 3);
    ASSERT_EQ(c.eject.size(), 1u);
    EXPECT_EQ(c.eject[0].table, "x:mine");
    EXPECT_EQ(c.eject[0].weight, 3);
    EXPECT_EQ(c.ominous_items, "x:drops");
    EXPECT_TRUE(server::trial_config(static_cast<u32>(of("x:none"))).eject.empty());
    EXPECT_TRUE(server::trial_config(static_cast<u32>(of("minecraft:trial_chamber/breeze/normal"))).is_default());
    EXPECT_EQ(of("minecraft:trial_chamber/breeze/ominous"), -1) << "a filter has taken it";
    EXPECT_EQ(server::trial_config(static_cast<u32>(of("minecraft:trial_chamber/melee/husk/normal"))).simultaneous_mobs, 3.0f);
    // One whose file is wrong keeps its name, and spawns nothing.
    ASSERT_GE(of("x:w0"), 28);
    EXPECT_TRUE(server::trial_config(static_cast<u32>(of("x:w0"))).potentials.empty());
    server::set_trial_configs(nullptr);
    EXPECT_EQ(of("x:mine"), -1);
}

// ---------------------------------------------------------------------------- packs: enchantment providers

TEST_F(Provided, EnchantmentProvidersOfAPack) {
    put("a",
        {R"(minecraft/enchantment_provider/raid/vindicator.json={"type":"single","enchantment":"looting","level":{"type":"uniform","min_inclusive":2,"max_inclusive":90}})",
         R"(minecraft/enchantment_provider/mob_spawn_equipment.json={"type":"by_cost","enchantments":["mending"],"cost":30})",
         R"(x/enchantment_provider/w0.json={"type":"single","enchantment":"x:none","level":1})",
         R"(x/enchantment_provider/w1.json={"type":"by_cost_with_difficulty","enchantments":"mending","min_cost":0,"max_cost_span":1})",
         R"(x/enchantment_provider/w2.json={"type":"by_cost","enchantments":"#x:none","cost":1})",
         R"(x/enchantment_provider/w3.json={"type":"other"})",
         R"(x/enchantment_provider/w4.json={"type":"single","enchantment":"looting"})"},
        "^enchantment_provider/enderman");
    read({"a"});
    EXPECT_EQ(wrong.size(), 5u);
    ASSERT_NE(made.start.providers, nullptr);
    const auto& all = made.start.providers->all;
    EXPECT_EQ(all[kEndermanLootDrop], nullptr);
    ASSERT_NE(all[kVindicator], nullptr);
    std::map<u32, u32> levels;
    for (u32 seed = 0; seed < 64; ++seed) {
        Random random(static_cast<i64>(seed));  // (upgrade_seed: neighbours given raw draw the same at first)
        ItemStack axe(it::kIronAxe, 1);
        all[kVindicator]->enchant(axe, draws_of(random), 1.0f);
        ++levels[axe.enchantment_level(reg::enchantment::kLooting)];
    }
    EXPECT_TRUE(levels.contains(3) && levels.rbegin()->first == 3) << "no more than its highest";
    EXPECT_GE(levels.begin()->first, 2u);
    Random random(5, 5);
    ItemStack helmet(it::kIronHelmet, 1);
    all[kMobSpawnEquipment]->enchant(helmet, draws_of(random), 0.0f);
    EXPECT_EQ(helmet.enchantment_level(reg::enchantment::kMending), 1u);
    ItemStack none;
    all[kVindicator]->enchant(none, draws_of(random), 1.0f);
    EXPECT_TRUE(none.empty());
}

// ---------------------------------------------------------------------------- numbers

TEST_F(Provided, NumbersThatAreDrawn) {
    const auto level = [](const std::string& of) { return R"({"type":"single","enchantment":"looting","level":)" + of + "}"; };
    const auto ends = [](const std::string& type, const std::string& more = {}) {
        return "{\"type\":\"" + type + "\",\"min_inclusive\":-3,\"max_inclusive\":6" + more + "}";
    };
    const Strings good = {
        "-7.9",
        R"({"type":"constant","value":4})",
        ends("uniform"),
        ends("biased_to_bottom"),
        ends("very_biased_to_bottom"),
        ends("clamped", ",\"source\":" + ends("uniform")),
        ends("clamped_normal", R"(,"mean":1,"deviation":5)"),
        R"({"type":"trapezoid","min":-3,"max":3,"plateau":0})",
        R"({"type":"trapezoid","min":-3,"max":6,"plateau":9})",
        R"({"type":"trapezoid","min":-3,"max":6,"plateau":2})",
        R"({"type":"weighted_list","distribution":[{"data":9,"weight":0},{"data":)" + ends("uniform") + R"(,"weight":5}]})",
        R"({"type":"uniform","min_inclusive":-2147483648,"max_inclusive":2147483647})"};
    const Strings bad = {"\"4\"",
                         "{}",
                         R"({"type":"uniform","min_inclusive":3,"max_inclusive":2})",
                         R"({"type":"weighted_list","distribution":[]})",
                         R"({"type":"weighted_list","distribution":[{"data":1,"weight":0}]})",
                         R"({"type":"trapezoid","min":0,"max":3,"plateau":4})",
                         ends("clamped"),
                         "true"};
    Strings files;
    for (usize i = 0; i < good.size(); ++i)
        files.push_back("x/enchantment_provider/g" + std::to_string(i) + ".json=" + level(good[i]));
    for (usize i = 0; i < bad.size(); ++i)
        files.push_back("x/enchantment_provider/w" + std::to_string(i) + ".json=" + level(bad[i]));
    put("a", files);
    read({"a"});
    EXPECT_EQ(wrong.size(), bad.size());
    for (usize i = 0; i < bad.size(); ++i) EXPECT_NE(why("x:w" + std::to_string(i)), "") << bad[i];
    const auto number = [&](usize i) -> const IntProvider& {
        const u32 n = reg::find(reg::registries[reg::enchantment_provider::kRegistry], "x:g" + std::to_string(i));
        return made.start.providers->all.at(n)->number;
    };
    Random random(1, 1);
    EXPECT_EQ(number(0).sample(draws_of(random)), -7);
    EXPECT_EQ(number(1).sample(draws_of(random)), 4);
    for (usize i = 2; i + 1 < good.size(); ++i) {
        std::map<i32, u32> seen;
        for (u32 k = 0; k < 40'000; ++k) ++seen[number(i).sample(draws_of(random))];
        const i32 most = i == 7 ? 3 : 6;
        EXPECT_EQ(seen.begin()->first, -3) << good[i];
        EXPECT_EQ(seen.rbegin()->first, most) << good[i];
        EXPECT_EQ(seen.size(), static_cast<usize>(most + 4)) << good[i];
    }
    // (Its ends are further apart than an int says: vanilla ends there.)
    EXPECT_EQ(number(good.size() - 1).sample(draws_of(random)), INT32_MIN);
}

// ---------------------------------------------------------------------------- packs: transformers

TEST_F(Provided, ATransformerOfAPack) {
    const std::string all =
        R"(,"sound":{"sound_id":"x:chop","range":5},"particle":"wax_off","disallowed_faces":["up","west"],"loot":"x:chips","drop_strategy":"clicked_face",)"
        R"("update_from_neighbors":false,"transform_type":"copper_chest","consume_on_use":false,"item_damage_per_use":2147483647)";
    put("a", {file("minecraft/block_transformer/axe", "\"dirt\"", all),
              transform("plain", R"({"id":"oak_log","properties":{"axis":"x"}})"), "x/block_transformer/w0.json=[]",
              "x/block_transformer/w1.json={}", "x/block_transformer/w2.json=[{}]",
              transform("w3", R"({"id":"dirt"})", ",\"item_damage_per_use\":-1"),
              transform("w4", R"({"id":"dirt"})", ",\"disallowed_faces\":[\"left\"]"),
              transform("w5", R"({"id":"dirt"})", ",\"particle\":\"smoke\""), transform("w6", R"({"id":"x:none"})"),
              "x/block_transformer/w7.json=[null]"});
    read({"a"});
    ASSERT_NE(made.start.transformers, nullptr);
    // ("dirt" by itself is the name of a provider of the registry, and there is none: RegistryFileCodec.)
    EXPECT_NE(why("minecraft:axe").find("Failed to get element minecraft:dirt"), std::string::npos) << why("minecraft:axe");
    for (u32 i = 0; i < 8; ++i) EXPECT_NE(why("x:w" + std::to_string(i)), "") << i;
    EXPECT_EQ(wrong.size(), 9u);
    const BlockTransform& plain = transform_of("x:plain");
    EXPECT_EQ(plain.sound.number, u32{proto::gen::sound::kIntentionallyEmpty});
    EXPECT_TRUE(plain.consume && plain.from_neighbors && !plain.copper_chest && !plain.at_face && plain.loot.empty());
    EXPECT_EQ(plain.item_damage, 0);
    Around place;
    // (Its axes are x, y and z, and y is what it has by itself.)
    EXPECT_EQ(makes("x:plain", place), first_of("minecraft:oak_log") - 1);

    put("b", {file("minecraft/block_transformer/axe", R"({"id":"dirt"})", all)});
    read({"b"});
    EXPECT_TRUE(wrong.empty()) << wrong[0].what;
    const BlockTransform& axe = transform_of("minecraft:axe");
    EXPECT_EQ(axe.sound.name, "x:chop");
    EXPECT_EQ(axe.sound.range, 5.0f);
    EXPECT_EQ(axe.level_event, 3004u);
    EXPECT_EQ(axe.disallowed, 1 << world::kUp | 1 << world::kWest);
    EXPECT_EQ(axe.loot, "x:chips");
    EXPECT_TRUE(axe.at_face && axe.copper_chest && !axe.consume && !axe.from_neighbors);
    EXPECT_EQ(axe.item_damage, INT32_MAX);
}

TEST_F(Provided, EveryKindOfBlockStateProvider) {
    const std::string log = R"({"id":"oak_log","properties":{"axis":"x"}})",
                      noise = R"(,"seed":5,"scale":0.5,"noise":{"base_octave":-1,"octave_count":2}})",
                      some = R"("states":["dirt","stone",{"id":"sand"},"clay"])";
    put("a",
        {transform("simple", R"({"type":"simple","state":"stone"})"),
         transform("copy", R"({"type":"copy_properties","source":{"id":"stripped_oak_log"}})"),
         transform(
             "weighted",
             R"({"type":"weighted","entries":[{"data":"stone","weight":1},{"data":"dirt","weight":3},{"data":"sand","weight":0}]})"),
         transform("any", R"({"type":"random_block","blocks":["stone","dirt"]})"),
         transform("none", R"({"type":"random_block","blocks":[]})"),
         transform(
             "int",
             R"({"type":"randomized_int","source":{"id":"wheat"},"property":"age","values":{"type":"uniform","min_inclusive":2,"max_inclusive":5}})"),
         transform("int_none", R"({"type":"randomized_int","source":{"id":"stone"},"property":"age","values":2})"),
         transform("int_far", R"({"type":"randomized_int","source":{"id":"wheat"},"property":"age","values":99})"),
         transform("turned", R"({"type":"rotated","direction":"north","state":)" + log + "}"),
         transform("turned_any", R"({"type":"rotated","state":{"id":"dispenser"}})"),
         transform("turned_flat", R"({"type":"rotated","state":{"id":"furnace"},"direction":"up"})"),
         transform("rules",
                   R"({"type":"rule_based","rules":[{"if_true":{"type":"true"},"then":{"type":"random_block","blocks":[]}},)"
                   R"({"if_true":{"type":"not","predicate":{"type":"true"}},"then":)" +
                       log + R"(}],"fallback":{"id":"clay"}})"),
         transform("named", "\"cave_vines_head\""), transform("noise", R"({"type":"noise",)" + some + noise),
         transform(
             "step",
             R"({"type":"noise_threshold","threshold":0,"high_chance":1,"default_state":"clay","low_states":["dirt"],"high_states":["stone"])" +
                 noise),
         transform("dual",
                   R"({"type":"dual_noise","variety":[1,3],"slow_scale":0.1,"slow_noise":{"base_octave":0},)" + some + noise),
         // ---- what is none
         transform("w0", R"({"type":"weighted","entries":[]})"), transform("w1", R"({"type":"dual_noise"})"),
         transform("w2", R"({"type":"simple","state":"stone","id":"stone"})"),
         transform("w3", R"({"type":"noise","states":[])" + noise),
         transform("w4", R"({"type":"noise","states":["dirt"],"seed":1,"scale":0,"noise":{"base_octave":0}})"),
         transform(
             "w5",
             R"({"type":"noise","states":["dirt"],"seed":1,"scale":1,"noise":{"base_octave":0,"octave_count":2,"amplitude_modifiers":[1]}})"),
         transform("w6", "\"x:nobody\""), transform("w7", "\"x:mine\""),
         R"(x/worldgen/block_state_provider/mine.json={"id":"dirt"})",
         transform("w8", R"({"type":"rotated","state":{"id":"stone"},"direction":"left"})")});
    read({"a"});
    for (u32 i = 0; i < 9; ++i) EXPECT_NE(why("x:w" + std::to_string(i)), "") << i;
    EXPECT_NE(why("x:w7").find("not read by this server yet"), std::string::npos) << why("x:w7");
    EXPECT_EQ(wrong.size(), 9u) << wrong[0].id << ": " << wrong[0].what;
    const BlockState stone = blk::kStone, dirt = first_of("minecraft:dirt"), clay = first_of("minecraft:clay"),
                     sand = first_of("minecraft:sand"), wood = first_of("minecraft:oak_log");
    Around place;
    place.blocks[{0, 0, 0}] = static_cast<BlockState>(wood + 1);  // lies along z
    EXPECT_EQ(makes("x:simple", place), stone);
    EXPECT_EQ(makes("x:copy", place), first_of("minecraft:stripped_oak_log") + 1);
    EXPECT_EQ(makes("x:none", place), -1);
    EXPECT_EQ(makes("x:int_none", place), stone);
    EXPECT_EQ(makes("x:int_far", place), first_of("minecraft:wheat")) << "(vanilla ends there)";
    EXPECT_EQ(makes("x:turned", place), wood + 1);
    EXPECT_EQ(makes("x:turned_flat", place), first_of("minecraft:furnace")) << "it faces no way up";
    EXPECT_EQ(makes("x:rules", place), clay) << "what has no state is passed over, and then it is the fallback's";
    const auto seen = [&](std::string_view id) {
        std::map<i32, u32> out;
        for (i64 seed = 0; seed < 400; ++seed) ++out[makes(id, place, seed)];
        return out;
    };
    auto weighted = seen("x:weighted");
    EXPECT_EQ(weighted.size(), 2u);
    EXPECT_GT(weighted[dirt], 2 * weighted[stone]);
    EXPECT_EQ(seen("x:any").size(), 2u);
    const auto ages = seen("x:int");
    EXPECT_EQ(ages.size(), 4u);
    EXPECT_EQ(ages.begin()->first, first_of("minecraft:wheat") + 2);
    EXPECT_EQ(seen("x:turned_any").size(), 6u);
    EXPECT_EQ(seen("x:named").size(), 6u);  // (the jar's: an age from 23 to 25, with berries and without)
    // By a noise it is the place that says it, and no draw.
    std::map<i32, u32> by_place[3];
    const std::string_view noises[] = {"x:noise", "x:step", "x:dual"};
    for (u32 k = 0; k < 3; ++k)
        for (i32 x = 0; x < 3000; x += 7) {
            Random random(1, 1), other(2, 2);
            const StateProvider& p = transform_of(noises[k]).provider;
            const i32 state = p.optional_state(place, draws_of(random), {x, 3, -x});
            EXPECT_EQ(state, p.optional_state(place, draws_of(other), {x, 3, -x}));
            ++by_place[k][state];
        }
    EXPECT_EQ(by_place[0].size(), 4u);
    EXPECT_TRUE(by_place[0].contains(sand));
    EXPECT_TRUE(by_place[1].size() == 2 && by_place[1].contains(dirt) && by_place[1].contains(stone));
    EXPECT_GE(by_place[2].size(), 2u);
}

TEST_F(Provided, EveryKindOfBlockPredicate) {
    const std::string not_air = R"({"type":"not","predicate":{"type":"matching_blocks","blocks":"air"}}})";
    const std::vector<std::pair<std::string, bool>> asked = {
        {R"({"type":"matching_blocks","blocks":"stone"})", true},
        {R"({"type":"matching_blocks","blocks":["dirt"]})", false},
        {R"({"type":"matching_blocks","blocks":"water","offset":[0,1,0]})", true},
        {R"({"type":"matching_block_tag","tag":"base_stone_overworld"})", true},
        {R"({"type":"matching_block_tag","tag":"x:nobody"})", false},
        {R"({"type":"matching_fluids","fluids":"water","offset":[0,1,0]})", true},
        {R"({"type":"matching_fluids","fluids":"empty"})", true},
        {R"({"type":"matching_biomes","biomes":"plains"})", false},
        {R"({"type":"has_sturdy_face","direction":"up"})", true},
        {R"({"type":"has_sturdy_face","direction":"up","offset":[0,1,0]})", false},
        {R"({"type":"solid"})", true},
        {R"({"type":"replaceable"})", false},
        {R"({"type":"replaceable","offset":[0,1,0]})", true},
        {R"({"type":"would_survive","state":"poppy"})", true},
        {R"({"type":"inside_world_bounds"})", true},
        {R"({"type":"unobstructed","offset":[1000,0,0]})", true},
        {R"({"type":"true"})", true},
        {R"({"type":"not","predicate":{"type":"solid"}})", false},
        {R"({"type":"any_of","predicates":[]})", false},
        {R"({"type":"all_of","predicates":[]})", true},
        {R"({"type":"any_of","predicates":[{"type":"replaceable"},{"type":"solid"}]})", true},
        {R"({"type":"all_of","predicates":[{"type":"replaceable"},{"type":"solid"}]})", false},
        {R"({"type":"height_range","min_inclusive":{"above_bottom":64},"max_inclusive":{"relative_to_sea_level":-63}})", true},
        {R"({"type":"height_range","min_inclusive":{"below_top":10},"max_inclusive":{"absolute":2031}})", false},
        {R"({"type":"volume_match","min":[0,0,0],"max":[0,1,0],"match":)" + not_air, true},
        {R"({"type":"volume_match","min":[0,0,0],"max":[0,2,0],"match":)" + not_air, false},
    };
    const Strings none = {
        "{}",
        R"({"type":"matching_blocks","blocks":"#x:nobody"})",
        R"({"type":"solid","offset":[17,0,0]})",
        R"({"type":"solid","offset":[0,0]})",
        R"({"type":"not"})",
        R"({"type":"volume_match","min":[1,0,0],"max":[0,0,0],"match":{"type":"true"}})",
        R"({"type":"height_range","min_inclusive":{"absolute":0,"below_top":1},"max_inclusive":{"absolute":0}})",
        R"({"type":"height_range","min_inclusive":{"absolute":9999},"max_inclusive":{"absolute":0}})",
        R"({"type":"any_of","predicates":[1]})"};
    const auto asks = [](const std::string& name, const std::string& predicate) {
        return transform(name, R"({"type":"rule_based","rules":[{"if_true":)" + predicate + R"(,"then":{"id":"clay"}}]})");
    };
    // A box in a box in a box asks for ever: 35 937 places, of each of which as many are asked.
    std::string endless = R"({"type":"true"})";
    for (u32 i = 0; i < 3; ++i)
        endless = R"({"type":"volume_match","min":[-16,-16,-16],"max":[16,16,16],"match":)" + endless + "}";
    Strings files{asks("endless", endless)};
    for (usize i = 0; i < asked.size(); ++i) files.push_back(asks("p" + std::to_string(i), asked[i].first));
    for (usize i = 0; i < none.size(); ++i) files.push_back(asks("w" + std::to_string(i), none[i]));
    put("a", files);
    read({"a"});
    EXPECT_EQ(wrong.size(), none.size());
    for (usize i = 0; i < none.size(); ++i) EXPECT_NE(why("x:w" + std::to_string(i)), "") << none[i];
    for (usize i = 0; i < asked.size(); ++i) {
        Around place;
        place.blocks[{0, 0, 0}] = blk::kStone;
        place.blocks[{0, 1, 0}] = first_of("minecraft:water");
        EXPECT_EQ(makes("x:p" + std::to_string(i), place) >= 0, asked[i].second) << asked[i].first;
    }
    Around place;
    place.left = 1 << 16;
    EXPECT_EQ(makes("x:endless", place), -1);
    EXPECT_EQ(place.left, 0);
}

// ---------------------------------------------------------------------------- tags

TEST_F(Provided, TheirTagsAreOfTheLastReload) {
    put("a",
        {transform(
             "a",
             R"({"type":"rule_based","rules":[{"if_true":{"type":"matching_block_tag","tag":"planks"},"then":{"id":"clay"}}]})"),
         transform("b", R"({"id":"clay"})"),
         R"(x/enchantment_provider/a.json={"type":"by_cost","enchantments":"#treasure","cost":9})"});
    read({"a"});
    EXPECT_TRUE(wrong.empty()) << wrong[0].what;
    const proto::Tags& jar = proto::Tags::of_the_jar();
    EXPECT_EQ(with_tags(made.start.transformers, jar), made.start.transformers);
    EXPECT_EQ(with_tags(made.start.providers, jar), made.start.providers);
    std::vector<proto::Tags::Registry> all = jar.all();
    for (proto::Tags::Registry& r : all)
        for (proto::Tags::Tag& t : r.tags) {
            if (r.key == "minecraft:block" && t.name == "minecraft:planks") t.members = {world::block_of(blk::kStone)};
            if (r.key == "minecraft:enchantment" && t.name == "minecraft:treasure") t.members = {reg::enchantment::kLooting};
        }
    const proto::Tags other(std::move(all));
    const OfTheStart before = made.start;
    made.start.transformers = with_tags(before.transformers, other), made.start.providers = with_tags(before.providers, other);
    ASSERT_NE(made.start.transformers, before.transformers);
    ASSERT_NE(made.start.providers, before.providers);
    const u32 b = reg::find(reg::registries[reg::block_transformer::kRegistry], "x:b");
    EXPECT_EQ(made.start.transformers->all[b], before.transformers->all[b]);
    EXPECT_EQ(made.start.providers->all.back()->enchantments.members, (std::vector<u16>{reg::enchantment::kLooting}));
    Around place;
    place.blocks[{0, 0, 0}] = blk::kStone;
    EXPECT_EQ(makes("x:a", place), first_of("minecraft:clay"));
    made.start = before;
    EXPECT_EQ(makes("x:a", place), -1);
}

// No pack says anything of transformers, but one changes a tag that the hoe goes by.
TEST(PackProviders, TheJarsGoByOtherTagsToo) {
    std::vector<proto::Tags::Registry> all = proto::Tags::of_the_jar().all();
    for (proto::Tags::Registry& r : all)
        for (proto::Tags::Tag& t : r.tags)
            if (r.key == "minecraft:block" && t.name == "minecraft:turns_into_farmland")
                t.members = {world::block_of(blk::kStone)};
    const proto::Tags tags(std::move(all));
    Library library;
    follow_tags(&tags, nullptr, library);
    EXPECT_EQ(library.trades, nullptr);
    EXPECT_EQ(library.providers, nullptr);
    ASSERT_NE(library.transformers, nullptr);
    Around place;
    place.blocks[{0, 0, 0}] = blk::kStone;
    Random random(1, 1);
    const i32 into = library.transformers->all[reg::block_transformer::kHoe]->front().provider.optional_state(
        place, draws_of(random), {0, 0, 0});
    ASSERT_GE(into, 0);
    EXPECT_EQ(world::block_name(world::block_of(static_cast<BlockState>(into))), "minecraft:farmland");
}
