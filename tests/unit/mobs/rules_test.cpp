// SPDX-License-Identifier: GPL-3.0-or-later
// The game rules: what each is and may be (read off GameRules.<clinit>, 26.3), what world.json keeps of them, and what the decay
// of an explosion's drops does to a loot table.
#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>

#include "../states.hpp"
#include "../temp_dir.hpp"
#include "base/workers.hpp"
#include "server/game_rules.hpp"
#include "server/items/loot.hpp"
#include "server/save/world_info.hpp"

using namespace server;

TEST(GameRules, AreFoundByTheirNames) {
    const u32 griefing = game_rule_named("mob_griefing");
    ASSERT_LT(griefing, kGameRuleCount);
    EXPECT_EQ(kGameRules[griefing].setting, Setting::kMobGriefing);
    EXPECT_EQ(game_rule_named("minecraft:mob_griefing"), griefing);
    EXPECT_EQ(game_rule_of(Setting::kMobGriefing), griefing);
    EXPECT_EQ(game_rule_named("mobGriefing"), kGameRuleCount);  // (as it was called before 26.x)
    EXPECT_EQ(game_rule_named("minecraft:"), kGameRuleCount);
    EXPECT_EQ(game_rule_named(""), kGameRuleCount);
    EXPECT_EQ(game_rule_of(Setting::kDifficulty), kGameRuleCount);
    EXPECT_EQ(game_rule_of(Setting::kTickRate), kGameRuleCount);
}

TEST(GameRules, AreMadeAsVanillaMakesThem) {
    const auto made = [](std::string_view name) { return kGameRules[game_rule_named(name)].standard; };
    // registerBoolean(id, category, 0): of those that are here, these three alone.
    for (const GameRuleRow& r : kGameRules) {
        if (!r.flag) continue;
        EXPECT_EQ(r.standard != 0,
                  r.name != "universal_anger" && r.name != "tnt_explosion_drop_decay" && r.name != "limited_crafting")
            << r.name;
    }
    EXPECT_EQ(made("max_entity_cramming"), 24);
    EXPECT_EQ(made("random_tick_speed"), 3);
    EXPECT_EQ(made("fire_spread_radius_around_player"), 128);
}

TEST(GameRules, TakeWhatTheyMayBe) {
    const u32 cramming = game_rule_named("max_entity_cramming"), snow = game_rule_named("max_snow_accumulation_height"),
              fire = game_rule_named("fire_spread_radius_around_player");
    EXPECT_TRUE(game_rule_takes(cramming, 0) && game_rule_takes(cramming, 2147483647));
    EXPECT_FALSE(game_rule_takes(cramming, -1) || game_rule_takes(cramming, 2147483648));
    EXPECT_TRUE(game_rule_takes(snow, 8));
    EXPECT_FALSE(game_rule_takes(snow, 9));
    EXPECT_TRUE(game_rule_takes(fire, -1));
    EXPECT_FALSE(game_rule_takes(fire, -2));
}

namespace {

// The rules a world.json with this for its "game_rules" gives.
KeptRules read_back(const std::string& json) {
    TempDir dir;
    std::ofstream(dir.path + "/world.json") << json;
    Settings s;
    s.level_name = dir.path;
    base::Workers workers(1);
    WorldInfo info;
    std::string err;
    EXPECT_TRUE(open_world(s, workers, info, err)) << err;
    return info.kept.rules;
}

}  // namespace

TEST(GameRules, AreKeptByTheWorldWhereSomebodySetThem) {
    WorldInfo info;
    WorldKept kept;
    EXPECT_EQ(world_json(info, {}, kept).find("game_rules"), std::string::npos);  // nobody has set any
    const u32 griefing = game_rule_named("mob_griefing"), cramming = game_rule_named("max_entity_cramming"),
              anger = game_rule_named("universal_anger");
    kept.rules.set(griefing, 0);
    kept.rules.set(cramming, 7);
    kept.rules.set(anger, 0);  // (as it is made - but somebody said so)
    const std::string json = world_json(info, {}, kept);
    const KeptRules back = read_back(json);
    for (u32 i = 0; i < kGameRuleCount; ++i) {
        EXPECT_EQ(back.has[i], i == griefing || i == cramming || i == anger) << kGameRules[i].name;
        EXPECT_EQ(back.value[i], i == cramming ? 7 : 0) << kGameRules[i].name;
    }
    // One that is none, one of the wrong kind and one past what it may be are as if nobody had set them.
    std::string broken = json;
    const std::string was = "\"minecraft:max_entity_cramming\": 7";
    const usize at = broken.find(was);
    ASSERT_NE(at, std::string::npos) << json;
    broken.replace(at, was.size(),
                   "\"minecraft:max_entity_cramming\": -1, \"minecraft:no_such\": true, \"minecraft:pvp\": 0, "
                   "\"minecraft:max_snow_accumulation_height\": 9, \"minecraft:raids\": false");
    const KeptRules some = read_back(broken);
    for (u32 i = 0; i < kGameRuleCount; ++i)
        EXPECT_EQ(some.has[i], i == griefing || i == anger || i == game_rule_named("raids")) << kGameRules[i].name;
}

namespace {

struct Draws {
    float next;
    u32 made = 0;
};

// What a block gives an explosion of that radius whose drops decay - or, of none, one whose drops do not.
i32 blown_up(std::string_view state, Draws& draws, const float* radius) {
    const item::ItemStack none;
    server::loot::Context ctx{state_of(state),
                              &none,
                              true,
                              &draws,
                              [](void*, i32) { return world::kAir; },
                              [](void* user) {
                                  Draws& d = *static_cast<Draws*>(user);
                                  ++d.made;
                                  return d.next;
                              },
                              [](void*, u32 bound) { return bound - 1; }};
    ctx.explosion_radius = radius;
    server::loot::Drop out[server::loot::kMaxDrops];
    i32 count = 0;
    for (u32 i = 0, n = server::loot::block_loot(ctx, out); i < n; ++i) count += std::max(out[i].count, 0);
    return count;
}

}  // namespace

// ExplosionCondition.test and ApplyExplosionDecay.run: "random.nextFloat() <= 1.0f / explosionRadius", once for a stack that
// survives or does not (dirt), once for each of a stack (clay: four balls, and explosion_decay behind the count).
TEST(ExplosionDecay, LetsOneInTheRadiusBe) {
    const float three = 3.0f;
    for (const auto& [state, whole, draws_made] : {std::tuple{"minecraft:dirt", 1, 1u}, std::tuple{"minecraft:clay", 4, 4u}}) {
        Draws draws{0.0f};
        EXPECT_EQ(blown_up(state, draws, nullptr), whole) << state;
        EXPECT_EQ(draws.made, 0u) << state;
        draws = {1.0f / 3.0f};
        EXPECT_EQ(blown_up(state, draws, &three), whole) << state;  // (as much as the chance is enough)
        EXPECT_EQ(draws.made, draws_made) << state;
        draws = {0.34f};
        EXPECT_EQ(blown_up(state, draws, &three), 0) << state;
        EXPECT_EQ(draws.made, draws_made) << state;
    }
}
