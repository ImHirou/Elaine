// SPDX-License-Identifier: GPL-3.0-or-later
// Clocks, timelines, dimension types and the attributes of a place (server/packs/environment.hpp, read/timelines.cpp): of the
// jar's files the reader makes the program's rows, and what the general way makes of them at any hour, in any weather and biome
// is what the constants and functions say that the game goes by without a pack. Then what no file of the jar's says.
#include <cmath>
#include <limits>

#include "ai/brain.hpp"
#include "numbers.hpp"
#include "oracle.hpp"
#include "server/clock.hpp"
#include "server/dimensions.hpp"
#include "server/packs/environment.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/tags.hpp"

#include PROTO_GEN_BIOMES_HPP
#include PROTO_GEN_BLOCK_INFO_HPP
#include PROTO_GEN_DIMENSION_TYPES_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_RAIDS_HPP
#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_TIMELINES_HPP

using namespace pack_numbers;

namespace {

namespace dim = proto::gen::dimension;
namespace env = proto::gen::environment;
namespace at = env::attribute;
namespace mobs = proto::gen::mobs;
namespace raids = proto::gen::raids;
namespace sp = proto::gen::spawning;
namespace tl = proto::gen::timeline;
using server::Clock;

constexpr u32 kOverworld = reg::dimension_type::kOverworld, kNether = reg::dimension_type::kTheNether,
              kEnd = reg::dimension_type::kTheEnd;

// A level that is nothing but its clocks and its weather.
struct Level {
    std::vector<Clock> clocks = std::vector<Clock>(server::kMostClocks);
    float rain = 0.0f, thunder = 0.0f;
    Surroundings here;

    explicit Level(u32 type, std::shared_ptr<const Environment> of = environment_of_the_jar(), bool weather = true,
                   std::span<const u32> more = {})
        : here(std::move(of), type, {clocks.data(), weather ? &rain : nullptr, weather ? &thunder : nullptr}, more) {}
    void at_time(i64 ticks, u32 clock = 0) { clocks[clock].total_ticks = ticks, here.next_tick(); }
};

// What packs say, read.
struct Read {
    std::unique_ptr<PackNumbers::Run> registries;
    Resources files;
    Problems problems{files};
    Once made;
    base::LiveTables tables;

    Read(PackNumbers& packs, const Strings& on) : registries(packs.run(on)), files(packs.laid(on)) {
        const Numbers numbers;
        const Reading reading{files, numbers, problems, {}};
        read_environment(reading, made), read_dimensions(reading, made);  // (who asks whether a dimension can be of its type)
        tables.apply(made.rows.patches());
    }
    std::string first() const { return problems.none() ? "" : problems.all()[0].what; }
};

std::string type_of(const std::string& more, const std::string& height = "384", const std::string& min_y = "-64") {
    return "{\"has_skylight\":true,\"has_ceiling\":false,\"has_ender_dragon_fight\":false,\"coordinate_scale\":1,\"min_y\":" +
           min_y + ",\"height\":" + height + ",\"logical_height\":" + height +
           ",\"infiniburn\":\"#infiniburn_overworld\",\"ambient_light\":0,\"monster_spawn_light_level\":7,"
           "\"monster_spawn_block_light_limit\":0" +
           more + "}";
}
std::string track(const std::string& keyframes, const std::string& more = "") {
    return "{\"keyframes\":[" + keyframes + "]" + more + "}";
}

}  // namespace

// ---------------------------------------------------------------------------- the oracle

TEST(PackEnvironment, OfTheJarsFilesItMakesTheProgramsRows) {
    oracle::Jar jar;
    Once made;
    read_environment(jar.reading(), made);
    const std::span<const std::string_view> types = reg::dimension_type::kNames;
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(dim::kTypes), dim::jar::kTypes, types));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(sp::kMonsterLight), sp::jar::kMonsterLight, types));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(tl::kDefaultClock), tl::jar::kDefaultClock, types));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(mobs::ghasts::kClouds), mobs::ghasts::jar::kClouds, types));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(raids::kCanStart), raids::jar::kCanStart, types));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(tl::kTimelines), tl::jar::kTimelines, reg::timeline::kNames));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(tl::kMarkers), tl::jar::kMarkers));
}
// (Timelines not: a clock has a marker once, and the same files once more are a mistake.)
TEST(PackEnvironment, OfTheSameTypesInAPackItMakesTheSameRows) {
    oracle::Twice twice({"dimension_type", "world_clock"});
    Once made;
    read_environment(twice.reading(), made);
    const std::span<const std::string_view> types = reg::dimension_type::kNames;
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(dim::kTypes)), dim::jar::kTypes, types));
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(sp::kMonsterLight)), sp::jar::kMonsterLight, types));
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(tl::kDefaultClock)), tl::jar::kDefaultClock, types));
    EXPECT_TRUE(
        oracle::same_rows(oracle::of_the_pack(made.rows.made_for(mobs::ghasts::kClouds)), mobs::ghasts::jar::kClouds, types));
    EXPECT_EQ(reg::world_clock::count(), 2 * reg::world_clock::kCount);
}

// At every tick of eight days, in every dimension: what the general way makes of the jar's files is what the game goes by.
TEST(PackEnvironment, AnyHourIsWhatTheConstantsSay) {
    EXPECT_FALSE(environment_of_the_jar()->beyond_the_rows);
    for (const u32 type : {kOverworld, kNether, kEnd}) {
        Level level(type, environment_of_the_jar(), type == kOverworld);
        Surroundings& here = level.here;
        const dim::Type& row = dim::jar::kTypes[type];
        for (i64 t = 0; t < 192'000; ++t) {
            level.at_time(t);
            const i64 day = t % 24000;
            const float sky = here.number(at::kGameplaySkyLightLevel);
            ASSERT_EQ(static_cast<i32>(15.0f - sky), server::sky_darken(type, t)) << type << " " << t;
            ASSERT_EQ(here.number(at::kGameplayTurtleEggHatchChance), server::turtle_egg_hatch_chance(type, t))
                << type << " " << t;
            ASSERT_EQ(here.flag(at::kGameplayMonstersBurn), row.has_day && (day >= mobs::kBurnFrom || day < mobs::kBurnUntil))
                << t;
            ASSERT_EQ(here.flag(at::kGameplayBeesStayInHive),
                      row.has_day && day >= mobs::bee::kStayFrom && day < mobs::bee::kStayUntil)
                << t;
            ASSERT_EQ(here.flag(at::kGameplayCreakingActive), row.has_day && day >= 12600 && day < 23401) << t;
            ASSERT_EQ(here.whole(at::kGameplayEyeblossomOpen), !row.has_day ? 2 : day >= 12600 && day < 23401 ? 0 : 1) << t;
            ASSERT_EQ(
                here.number(at::kGameplayCatWakingUpGiftChance),
                row.has_day && (day >= mobs::cats::kGiftFrom || day < mobs::cats::kGiftUntil) ? mobs::cats::kGiftChance : 0.0f)
                << t;
            ASSERT_EQ(here.whole(at::kVisualMoonPhase), row.has_moon ? t / 24000 : 0) << t;
            ASSERT_EQ(here.number(at::kGameplaySurfaceSlimeSpawnChance), row.has_moon ? sp::kSurfaceSlimeChance[t / 24000] : 0.0f)
                << t;
            ASSERT_EQ(static_cast<u32>(here.whole(at::kGameplayVillagerActivity)),
                      ai::activity_at(mobs::kScheduleVillagerActivityFrames, t))
                << t;
            ASSERT_EQ(static_cast<u32>(here.whole(at::kGameplayBabyVillagerActivity)),
                      ai::activity_at(mobs::kScheduleBabyVillagerActivityFrames, t))
                << t;
            if (t % 7 == 0) {
                ASSERT_EQ(here.number(at::kVisualSunAngle), server::sun_angle(type, t)) << type << " " << t;
            }
        }
    }
    // The clock goes on for longer than an int counts, and may be set to before it began.
    Level level(kOverworld);
    for (const i64 t :
         {i64{-1}, i64{-24001}, (i64{1} << 40) + 13000, std::numeric_limits<i64>::max(), std::numeric_limits<i64>::min()}) {
        level.at_time(t);
        EXPECT_EQ(static_cast<i32>(15.0f - level.here.number(at::kGameplaySkyLightLevel)), server::sky_darken(kOverworld, t))
            << t;
    }
}

TEST(PackEnvironment, AnyWeatherIsWhatTheFunctionSays) {
    for (const u32 type : {kOverworld, kEnd}) {
        Level level(type);
        for (const i64 t : {0, 6000, 12000, 12800, 13500, 18000, 22500, 23800}) {
            for (float rain = 0.0f; rain <= 1.0f; rain += 0.0625f) {
                for (const float thunder : {0.0f, 0.25f, 0.8f, 1.0f}) {
                    level.rain = rain, level.thunder = thunder;
                    level.at_time(t);
                    EXPECT_EQ(static_cast<i32>(15.0f - level.here.number(at::kGameplaySkyLightLevel)),
                              server::sky_darken(type, t, rain, thunder))
                        << t << " " << rain << " " << thunder;
                    if (rain > 0.0f) {
                        EXPECT_TRUE(level.here.flag(at::kGameplayBeesStayInHive));
                    }
                }
            }
        }
    }
    // Of a level that has none nothing is asked.
    Level dry(kEnd, environment_of_the_jar(), false);
    dry.rain = dry.thunder = 1.0f;
    dry.at_time(0);
    EXPECT_FALSE(dry.here.flag(at::kGameplayBeesStayInHive));
    EXPECT_EQ(dry.here.number(at::kGameplaySkyLightLevel), 15.0f);
}

// What a biome says, and when patrols come: rows as well.
TEST(PackEnvironment, AnyBiomeIsWhatTheRowsSay) {
    for (const u32 type : {kOverworld, kNether, kEnd}) {
        Level level(type);
        const dim::Type& row = dim::jar::kTypes[type];
        for (const i64 t : {i64{0}, i64{119'999}, i64{120'000}, i64{5'000'000}}) {
            level.at_time(t);
            for (u32 b = 0; b < reg::worldgen_biome::kCount; ++b) {
                EXPECT_EQ(level.here.flag(at::kGameplayIncreasedFireBurnout, b),
                          env::says(b, env::kAsksIncreasedFireBurnout, false));
                EXPECT_EQ(level.here.flag(at::kGameplaySnowGolemMelts, b),
                          env::says(b, env::kAsksSnowGolemMelts, row.snow_golem_melts));
                EXPECT_EQ(level.here.flag(at::kGameplayCanPillagerPatrolSpawn, b),
                          !(raids::kPatrolsWait[type] && t < raids::kPatrolsFrom) &&
                              env::says(b, env::kAsksCanPillagerPatrolSpawn, true));
                EXPECT_EQ(static_value(*environment_of_the_jar(), type, at::kGameplayCreatureWorldGenSpawnProbability, b).number,
                          sp::jar::kCreatureChance[b]);
            }
        }
        EXPECT_EQ(static_cast<u32>(level.here.whole(at::kGameplayBedRule)), row.bed_rules[0]);
        EXPECT_EQ(static_cast<u32>(level.here.whole(at::kGameplayStrawBedRule)), row.bed_rules[1]);
        EXPECT_EQ(level.here.flag(at::kGameplayFastLava), row.fast_lava);
        EXPECT_EQ(level.here.flag(at::kGameplayWaterEvaporates), row.water_evaporates);
        EXPECT_EQ(level.here.flag(at::kGameplayPiglinsZombify), row.piglins_zombify);
        EXPECT_EQ(level.here.flag(at::kGameplayRespawnAnchorWorks), type == kNether);
    }
}

// ---------------------------------------------------------------------------- eases

// (Each at a point where it can be worked out with a pencil.)
TEST(PackEnvironment, EasesAreTheirCurves) {
    const auto of = [](std::string_view name, float x) {
        Ease ease;
        EXPECT_TRUE(ease_named(name, ease)) << name;
        return static_cast<double>(ease.of(x));
    };
    for (const std::string_view name :
         {"in_back",        "in_bounce",   "in_circ",     "in_cubic",     "in_elastic",    "in_expo",     "in_quad",
          "in_quart",       "in_quint",    "in_sine",     "in_out_back",  "in_out_bounce", "in_out_circ", "in_out_cubic",
          "in_out_elastic", "in_out_expo", "in_out_quad", "in_out_quart", "in_out_quint",  "in_out_sine", "out_back",
          "out_bounce",     "out_circ",    "out_cubic",   "out_elastic",  "out_expo",      "out_quad",    "out_quart",
          "out_quint",      "out_sine",    "linear"}) {
        EXPECT_NEAR(of(name, 0.0f), 0.0, 1e-3) << name;
        EXPECT_NEAR(of(name, 1.0f), 1.0, 1e-3) << name;
        if (name.starts_with("in_out")) {
            EXPECT_NEAR(of(name, 0.5f), 0.5, 2e-2) << name;
        }
    }
    EXPECT_EQ(of("constant", 0.99f), 0.0);
    EXPECT_NEAR(of("in_quad", 0.5f), 0.25, 1e-6);
    EXPECT_NEAR(of("out_quad", 0.5f), 0.75, 1e-6);
    EXPECT_NEAR(of("in_out_quad", 0.25f), 0.125, 1e-6);
    EXPECT_NEAR(of("in_out_quad", 0.75f), 0.875, 1e-6);
    EXPECT_NEAR(of("in_cubic", 0.5f), 0.125, 1e-6);
    EXPECT_NEAR(of("in_out_cubic", 0.25f), 0.0625, 1e-6);
    EXPECT_NEAR(of("in_quart", 0.5f), 0.0625, 1e-6);
    EXPECT_NEAR(of("in_quint", 0.5f), 0.03125, 1e-6);
    EXPECT_NEAR(of("out_quint", 0.5f), 0.96875, 1e-6);
    EXPECT_NEAR(of("in_out_quint", 0.25f), 16.0 / 1024, 1e-6);
    EXPECT_NEAR(of("in_circ", 0.6f), 0.2, 1e-6);
    EXPECT_NEAR(of("out_circ", 0.4f), 0.8, 1e-6);
    EXPECT_NEAR(of("in_expo", 0.5f), 0.03125, 1e-6);
    EXPECT_NEAR(of("out_expo", 0.5f), 0.96875, 1e-6);
    EXPECT_NEAR(of("in_sine", 0.5f), 1.0 - std::sqrt(0.5), 1e-4);
    EXPECT_NEAR(of("out_sine", 0.5f), std::sqrt(0.5), 1e-4);
    EXPECT_NEAR(of("out_bounce", 0.2f), 7.5625 * 0.04, 1e-6);
    EXPECT_NEAR(of("in_bounce", 0.8f), 1.0 - 7.5625 * 0.04, 1e-6);
    EXPECT_NEAR(of("in_back", 0.5f), 0.25 * (2.70158 * 0.5 - 1.70158), 1e-6);
    EXPECT_NEAR(of("out_back", 0.5f), 1.0 - 2.70158 * 0.125 + 1.70158 * 0.25, 1e-6);
    EXPECT_NEAR(of("out_elastic", 0.075f), 1.0, 1e-5);  // (its sine is nought there)
    Ease none;
    EXPECT_FALSE(ease_named("in_out", none));
    // A straight line is a curve too, and one whose numbers are any is one that comes to an end.
    none.kind = Ease::kBezier;
    const float straight[4] = {0.25f, 0.25f, 0.75f, 0.75f}, steep[4] = {1.0f, 3e38f, 0.0f, -3e38f},
                flat[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    for (float x = 0.0f; x <= 1.0f; x += 0.001f) {
        std::ranges::copy(straight, none.bezier);
        EXPECT_NEAR(none.of(x), x, 2e-5);
        std::ranges::copy(steep, none.bezier), none.of(x);
        std::ranges::copy(flat, none.bezier), none.of(x);
    }
}

// ---------------------------------------------------------------------------- packs

// A clock of a pack's own, a timeline by it, and a dimension type that runs it: each kind of modifier, and what no track of the
// jar's is.
TEST_F(PackNumbers, AnEnvironmentOfAPack) {
    put("a", {"x/world_clock/mine.json",
              "x/timeline/pulse.json={\"clock\":\"x:mine\",\"period_ticks\":200,\"time_markers\":{\"x:half\":100,"
              "\"minecraft:noon\":{\"ticks\":50,\"show_in_commands\":true}},\"tracks\":{"
              "\"gameplay/monsters_burn\":" +
                  track("{\"ticks\":0,\"value\":true},{\"ticks\":100,\"value\":false}") + ",\"gameplay/sky_light_level\":" +
                  track("{\"ticks\":0,\"value\":{\"value\":0,\"alpha\":0.5}},{\"ticks\":100,\"value\":8}",
                        ",\"modifier\":\"alpha_blend\"") +
                  ",\"gameplay/surface_slime_spawn_chance\":" +
                  track("{\"ticks\":50,\"value\":2},{\"ticks\":150,\"value\":-2}", ",\"modifier\":\"add\",\"ease\":\"in_quad\"") +
                  ",\"visual/fog_color\":" +
                  track("{\"ticks\":0,\"value\":\"#ff0000\"},{\"ticks\":100,\"value\":[0,0.5,1]}", ",\"modifier\":\"add\"") +
                  ",\"gameplay/villager_activity\":" + track("{\"ticks\":7,\"value\":\"work\"}") + "}}",
              "x/timeline/once.json={\"clock\":\"overworld\",\"tracks\":{\"gameplay/fast_lava\":" +
                  track("{\"ticks\":10,\"value\":false},{\"ticks\":20,\"value\":true}") + "}}",
              "x/dimension_type/mine.json=" +
                  type_of(",\"attributes\":{\"gameplay/sky_light_level\":12,\"visual/fog_color\":\"#101010\","
                          "\"gameplay/surface_slime_spawn_chance\":{\"modifier\":\"add\",\"argument\":0.25}},"
                          "\"timelines\":[\"x:pulse\",\"x:once\"],\"default_clock\":\"x:mine\"",
                          "4064", "-2032")});
    const Read of(*this, {"a"});
    ASSERT_EQ(of.first(), "");
    const u32 clock = server::find_clock("x:mine"), pulse = server::find_timeline("x:pulse"),
              type = reg::find(reg::registries[reg::dimension_type::kRegistry], "x:mine");
    ASSERT_EQ(clock, 2u);
    ASSERT_EQ(type, reg::dimension_type::kCount);
    EXPECT_EQ(server::clock_name(clock), "x:mine");
    EXPECT_EQ(server::default_clock(type), clock);
    EXPECT_EQ(server::timeline_ticks(pulse, 450), 50);
    EXPECT_EQ(server::timeline_repetitions(pulse, 450), 2);
    Clock c;
    c.total_ticks = 170;
    EXPECT_EQ(server::move_to_marker(c, clock, "minecraft:noon"), server::Move::kMoved);
    EXPECT_EQ(c.total_ticks, 250);
    EXPECT_TRUE(server::at_marker(c, clock, "minecraft:noon"));
    EXPECT_FALSE(server::at_marker(c, reg::world_clock::kOverworld, "x:half"));
    EXPECT_EQ(server::move_to_marker(c, reg::world_clock::kOverworld, "minecraft:noon"),
              server::Move::kMoved);  // (the jar's own)
    EXPECT_EQ(c.total_ticks, 6000);

    ASSERT_TRUE(of.made.environment && of.made.environment->beyond_the_rows);
    Level level(type, of.made.environment, false);
    const auto near = [](float is, double want) { EXPECT_NEAR(static_cast<double>(is), want, 1e-5); };
    level.at_time(0, clock);
    EXPECT_TRUE(level.here.flag(at::kGameplayMonstersBurn));
    near(level.here.number(at::kGameplaySkyLightLevel), 6.0);  // half way from 12 to 0
    level.at_time(50, clock);
    near(level.here.number(at::kGameplaySkyLightLevel), 12.0 + 0.75 * (4.0 - 12.0));  // (both of an argument's numbers go on)
    near(level.here.number(at::kGameplaySurfaceSlimeSpawnChance), 1.0);               // 0.25 + 2, and no more than one
    level.at_time(100, clock);
    EXPECT_FALSE(level.here.flag(at::kGameplayMonstersBurn));
    near(level.here.number(at::kGameplaySurfaceSlimeSpawnChance), 1.0);  // 0.25 + (2 - 4 * 0.25)
    level.at_time(140, clock);
    near(level.here.number(at::kGameplaySurfaceSlimeSpawnChance), 0.0);
    AttributeValue fog = level.here.value(at::kVisualFogColor);  // (from the second keyframe on to the first: 40 of 100)
    near(fog.colour[0], 16.0 / 255 + 0.4), near(fog.colour[1], 16.0 / 255 + 0.3), near(fog.colour[2], 16.0 / 255 + 0.6);
    EXPECT_STREQ(mobs::kActivityNames[level.here.whole(at::kGameplayVillagerActivity)], "work");
    // One that does not repeat holds what it has at its ends.
    for (const auto& [t, fast] : {std::pair<i64, bool>{0, false}, {19, false}, {20, true}, {1'000'000, true}}) {
        level.at_time(t);
        EXPECT_EQ(level.here.flag(at::kGameplayFastLava), fast) << t;
    }
    // Beside those of its type others may run, behind the weather.
    const u32 more[] = {reg::timeline::kMoon};
    Level with(kEnd, of.made.environment, false, more);
    with.at_time(100'000);
    EXPECT_EQ(with.here.whole(at::kVisualMoonPhase), 4);
}

// A biome's word lies over its dimension's, and an hour's over both.
TEST_F(PackNumbers, AnEnvironmentOfABiome) {
    const auto biome = [](const std::string& says) {
        return "{\"has_precipitation\":true,\"temperature\":1,\"downfall\":0,\"effects\":{\"water_color\":0},\"carvers\":[],"
               "\"features\":[],"
               "\"attributes\":{" +
               says + "}}";
    };
    put("quiet", {"x/worldgen/biome/a.json=" + biome("\"visual/fog_color\":\"#123456\",\"gameplay/snow_golem_melts\":true")});
    put("loud",
        {"x/worldgen/biome/a.json=" + biome("\"gameplay/monsters_burn\":{\"modifier\":\"or\",\"argument\":true},"
                                            "\"gameplay/villager_activity\":\"rest\",\"gameplay/sky_light_level\":1"),
         "x/worldgen/biome/b.json=" + biome("\"gameplay/monsters_burn\":true,\"gameplay/bed_rule\":{\"can_sleep\":\"always\","
                                            "\"can_set_spawn\":\"never\",\"destroy_on_leave\":true,\"error_message\":\"no\"}")});
    {
        const Read of(*this, {"quiet"});
        ASSERT_TRUE(of.made.environment);
        EXPECT_FALSE(of.made.environment->beyond_the_rows);  // (rows have that, or a client alone wants it)
        Level level(kOverworld, of.made.environment);
        level.at_time(6000);  // (the day darkens it until 133)
        EXPECT_NEAR(level.here.value(at::kVisualFogColor, reg::worldgen_biome::kCount).colour[0], 0x12 / 255.0f, 1e-6f);
    }
    const Read of(*this, {"loud"});
    ASSERT_TRUE(of.made.environment && of.made.environment->beyond_the_rows);
    const u32 a = reg::worldgen_biome::kCount, b = a + 1;
    Level level(kOverworld, of.made.environment);
    level.at_time(18000);
    EXPECT_FALSE(level.here.flag(at::kGameplayMonstersBurn, reg::worldgen_biome::kPlains));
    EXPECT_FALSE(level.here.flag(at::kGameplayMonstersBurn, a));  // (its file is wrong: the light of the sky is no place's)
    EXPECT_TRUE(level.here.flag(at::kGameplayMonstersBurn, b));
    const AttributeValue rule = level.here.value(at::kGameplayBedRule, b);
    EXPECT_EQ(static_cast<u32>(rule.whole),
              0u | 2u << 2 | proto::gen::bed_rule::kDestroyOnLeave | proto::gen::bed_rule::kErrorMessage);
    EXPECT_EQ(rule.thing->said, (std::vector<u8>{nbt::kString, 0, 2, 'n', 'o'}));
    EXPECT_FALSE(same_value(at::kGameplayBedRule, rule, level.here.value(at::kGameplayBedRule, a)));
}

// KeyframeTrack.validateKeyframes begins to count with the last one's tick: three are taken on one, but not where they are all.
TEST_F(PackNumbers, ThreeKeyframesOfOneTick) {
    const auto keys = [](std::initializer_list<int> ticks) {
        std::string out;
        for (const int t : ticks)
            out += (out.empty() ? "" : ",") + ("{\"ticks\":" + std::to_string(t)) + ",\"value\":" + (t == 5 ? "true}" : "false}");
        return "x/timeline/a.json={\"clock\":\"overworld\",\"tracks\":{\"gameplay/monsters_burn\":" + track(out) + "}}";
    };
    for (const auto& ticks : {std::initializer_list<int>{5}, {5, 5}, {0, 5, 5, 5}, {5, 5, 5, 9}, {0, 5, 5, 5, 9, 9, 9}}) {
        put("a", {keys(ticks)});
        const Read of(*this, {"a"});
        EXPECT_EQ(of.first(), "") << keys(ticks);
        ASSERT_TRUE(of.made.environment);
        EXPECT_EQ(of.made.environment->timelines.back().tracks.at(0).keyframes.size(), ticks.size());
    }
    for (const auto& ticks : {std::initializer_list<int>{5, 5, 5}, {0, 5, 5, 5, 5}, {5, 5, 9, 5}}) {
        put("a", {keys(ticks)});
        EXPECT_NE(Read(*this, {"a"}).first(), "") << keys(ticks);
    }
}

// A name that is twice in a map is what was last said of it, whatever stood there before (JsonObject.add); and a null is a value.
TEST_F(PackNumbers, ATrackOrAMarkerThatIsNamedTwice) {
    const auto burns = [](const std::string& value) {
        return "\"gameplay/monsters_burn\":" + track("{\"ticks\":0,\"value\":" + value + "}");
    };
    const auto timeline = [](const std::string& tracks, const std::string& markers = "") {
        return "x/timeline/a.json={\"clock\":\"overworld\",\"tracks\":{" + tracks + "},\"time_markers\":{" + markers + "}}";
    };
    put("a", {timeline(burns("7") + "," + burns("true"), "\"x:m\":-5,\"x:n\":3,\"x:m\":40")});
    {
        const Read of(*this, {"a"});
        ASSERT_EQ(of.first(), "");
        const TimelineTracks& its = of.made.environment->timelines.back();
        ASSERT_EQ(its.tracks.size(), 1u);
        EXPECT_EQ(its.tracks[0].keyframes.at(0).argument.whole, 1);
        Clock c;
        EXPECT_EQ(server::move_to_marker(c, reg::world_clock::kOverworld, "x:m"), server::Move::kMoved);
        EXPECT_EQ(c.total_ticks, 40);
    }
    // (Two spellings are two names, and one attribute.)
    put("a", {timeline(burns("true") + ",\"minecraft:" + burns("true").substr(1))});
    EXPECT_EQ(Read(*this, {"a"}).first(), "Duplicate entry for key: 'minecraft:gameplay/monsters_burn'");
    put("a", {timeline("\"gameplay/monsters_burn\":null")});
    EXPECT_EQ(Read(*this, {"a"}).first(), "minecraft:gameplay/monsters_burn: Not a JSON object: null");
    put("a", {timeline("", "\"x:m\":null")});
    EXPECT_NE(Read(*this, {"a"}).first(), "");
}

// Which packs have a game go the general way: one that says something of a type or a timeline, or which timelines a type has. Not
// one that puts a block into a tag that a type names, nor one that only brings a clock.
TEST_F(PackNumbers, WhatIsBeyondTheRows) {
    const auto beyond = [this](const Strings& files) {
        put("a", files);
        const auto registries = run({"a"});
        const Resources laid_ = laid({"a"});
        Problems problems(laid_);
        const Numbers numbers;
        const Compilation lines;
        const std::shared_ptr<const proto::Tags> tags = read_tags(&laid_, numbers, nullptr);
        Reading r{laid_, numbers, problems, lines};
        r.changed_tags = tags.get();
        Once made;
        read_environment(r, made);
        EXPECT_TRUE(problems.none());
        return made.environment && made.environment->beyond_the_rows;
    };
    EXPECT_FALSE(beyond({"minecraft/tags/block/infiniburn_nether.json={\"values\":[\"stone\"]}"}));
    EXPECT_FALSE(beyond({"x/world_clock/a.json={}"}));
    EXPECT_TRUE(beyond({"minecraft/tags/timeline/in_nether.json={\"values\":[\"day\"]}"}));
    EXPECT_TRUE(beyond({"x/timeline/a.json={\"clock\":\"overworld\"}"}));
}

// A nether with a sky and no roof has weather, and it is the overworld's: one game advances it, as often as there are levels that
// do.
TEST_F(PackNumbers, OneWeatherForAllThatHaveAny) {
    EXPECT_EQ(server::weather_owner(), server::kOverworldDimension);
    EXPECT_EQ(server::weathers(), 1u);
    put("sky", {"minecraft/dimension_type/the_nether.json=" + type_of("", "256", "0")});
    {
        const Read of(*this, {"sky"});
        ASSERT_EQ(of.first(), "");
        EXPECT_TRUE(server::can_have_weather(server::kNetherDimension));
        EXPECT_EQ(server::weather_owner(), server::kOverworldDimension);
        EXPECT_EQ(server::weathers(), 2u);
        EXPECT_EQ(server::weathers(server::DimensionSet(1)), 1u);
    }
    std::string roofed = type_of("");
    roofed.replace(roofed.find("\"has_ceiling\":false"), 19, "\"has_ceiling\":true");
    put("roof", {"minecraft/dimension_type/overworld.json=" + roofed});
    {
        const Read of(*this, {"sky", "roof"});
        ASSERT_EQ(of.first(), "");
        EXPECT_EQ(server::weather_owner(), server::kNetherDimension);
        EXPECT_EQ(server::weather_owner(server::DimensionSet(1)), server::kNoDimension);
    }
    EXPECT_EQ(server::weathers(), 1u);
}

// A list that a thousand tracks append to is what they say, in their order, whoever holds what was there; and who asks is told
// what it costs before anything is copied.
TEST_F(PackNumbers, AListOfManyTracksIsAppendedTo) {
    const auto particles = [](int n, double probability) {
        std::string out;
        for (int i = 0; i < n; ++i)
            out += (i ? "," : "") + ("{\"particle\":{\"type\":\"ash\"},\"probability\":" + std::to_string(probability)) + "}";
        return "[" + out + "]";
    };
    std::string named;
    for (int i = 0; i < 200; ++i) named += std::string(i ? "," : "") + "\"x:a\"";
    put("a", {"x/timeline/a.json={\"clock\":\"overworld\",\"tracks\":{\"visual/ambient_particles\":" +
                  track("{\"ticks\":0,\"value\":" + particles(100, 0.25) + "}", ",\"modifier\":\"append\"") + "}}",
              "x/dimension_type/mine.json=" + type_of(",\"attributes\":{\"visual/ambient_particles\":" + particles(2, 0.5) +
                                                      "},\"timelines\":[" + named + "]")});
    const Read of(*this, {"a"});
    ASSERT_EQ(of.first(), "");
    const u32 type = reg::dimension_type::kCount;
    Level level(type, of.made.environment, false);
    for (int again = 0; again < 2; ++again) {
        level.at_time(again);
        const AttributeValue all = level.here.value(at::kVisualAmbientParticles);
        ASSERT_TRUE(all.thing);
        ASSERT_EQ(all.thing->particles.size(), 2u + 200 * 100);
        EXPECT_EQ(all.thing->particles[1].probability, 0.5f);
        EXPECT_EQ(all.thing->particles[2].probability, 0.25f);
    }
    // (The file's own list is what it was.)
    EXPECT_EQ(of.made.environment->types[type].attributes.find(at::kVisualAmbientParticles)->thing->particles.size(), 2u);
    EXPECT_GE(level.here.cost(at::kVisualAmbientParticles), 200u * 100);
    EXPECT_LE(level.here.cost(at::kGameplayMonstersBurn), 8u);
}

// What is wrong is named as vanilla names it. (Of a dimension's type the server does not start; of a timeline it is left out.)
TEST_F(PackNumbers, WhatIsWrongOfAnEnvironment) {
    const auto timeline = [](const std::string& more) { return "x/timeline/a.json={\"clock\":\"overworld\"" + more + "}"; };
    const auto burn = [](const std::string& its) { return ",\"tracks\":{\"gameplay/monsters_burn\":" + its + "}"; };
    const std::pair<std::string, std::string> kWrong[] = {
        {"x/timeline/a.json={\"clock\":\"x:none\"}", "Failed to get element x:none from registry minecraft:world_clock"},
        {timeline(",\"period_ticks\":0"), "Value 0 outside of range [1:2147483647] (period_ticks)"},
        {timeline(burn(track(""))), "minecraft:gameplay/monsters_burn: Keyframes must not be empty"},
        {timeline(burn(track("{\"ticks\":5,\"value\":true},{\"ticks\":4,\"value\":true}"))),
         "minecraft:gameplay/monsters_burn: Keyframes must be ordered by ticks field"},
        {timeline(burn(track("{\"ticks\":5,\"value\":true},{\"ticks\":5,\"value\":true},{\"ticks\":5,\"value\":true}"))),
         "minecraft:gameplay/monsters_burn: More than 2 keyframes on same tick: 5"},
        {timeline(",\"period_ticks\":10" + burn(track("{\"ticks\":11,\"value\":true}"))),
         "minecraft:gameplay/monsters_burn: Keyframe at tick 11 must be in range [0; 10]"},
        {timeline(burn(track("{\"ticks\":1,\"value\":true}", ",\"modifier\":\"add\""))),
         "minecraft:gameplay/monsters_burn: Unknown element id: add"},
        {timeline(burn(track("{\"ticks\":1,\"value\":1}"))), "minecraft:gameplay/monsters_burn: Not a boolean: 1"},
        {timeline(burn(track("{\"ticks\":1,\"value\":true}", ",\"ease\":\"sudden\""))),
         "minecraft:gameplay/monsters_burn: Unknown element id: sudden"},
        {timeline(burn(track("{\"ticks\":1,\"value\":true}", ",\"ease\":{\"cubic_bezier\":[2,0,0,0]}"))),
         "minecraft:gameplay/monsters_burn: x1 must be in range [0; 1]"},
        {timeline(",\"period_ticks\":10,\"time_markers\":{\"x:a\":10}"), "Time Marker x:a must be in range [0; 10)"},
        {"x/timeline/z.json={\"clock\":\"overworld\",\"time_markers\":{\"day\":10}}",
         "minecraft:day was defined multiple times in minecraft:overworld"},
        {"x/dimension_type/a.json=" + type_of("", "24"), "height has to be multiple of 16"},
        {"x/dimension_type/a.json=" + type_of("", "4064", "-2016"), "min_y + height cannot be higher than: 2032"},
        {"x/dimension_type/a.json=" + type_of(",\"timelines\":\"x:none\""),
         "Failed to get element x:none from registry minecraft:timeline"},
        {"minecraft/dimension_type/overworld_caves.json=" + type_of("", "576"), ""},  // (no dimension's)
        {"minecraft/dimension_type/overworld.json=" + type_of("", "576"),
         "minecraft:overworld: A dimension of terrain that lies from -64 to 512: this server makes terrain of 384 blocks from "
         "the bottom to the top at the most, so far"},
    };
    for (const auto& [file, why] : kWrong) {
        put("a", {file});
        const Read of(*this, {"a"});
        EXPECT_EQ(of.first(), why) << file;
    }
    put("b", {"x/timeline/a.json={\"clock\":\"overworld\"}"}, "^dimension_type/the_end");
    EXPECT_EQ(Read(*this, {"b"}).first(),
              "minecraft:the_end: Unbound values in registry ResourceKey[minecraft:root / minecraft:dimension_type]: "
              "[minecraft:the_end]");
}

// ---------------------------------------------------------------------------- a value out of a tag

TEST(PackEnvironment, AValueIsReadOutOfATagAndCompared) {
    const auto read = [](u32 attribute, std::vector<u8> tag, AttributeWord& out) {
        nbt::Doc doc;
        EXPECT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kUntrusted), nbt::Error::kNone);
        std::string why;
        return read_attribute_tag(attribute, doc.root(), out, why) ? std::string() : why;
    };
    const auto text = [](std::string_view s) {
        std::vector<u8> out{nbt::kString, 0, static_cast<u8>(s.size())};
        out.insert(out.end(), s.begin(), s.end());
        return out;
    };
    Level level(kOverworld);
    level.at_time(6000);
    const auto is = [&](u32 attribute, std::vector<u8> tag) {
        AttributeWord word;
        EXPECT_EQ(read(attribute, std::move(tag), word), "");
        return same_value(attribute, value_of(word), level.here.value(attribute));
    };
    EXPECT_TRUE(is(at::kGameplayMonstersBurn, {nbt::kByte, 1}));
    EXPECT_FALSE(is(at::kGameplayMonstersBurn, {nbt::kByte, 0}));
    EXPECT_TRUE(is(at::kGameplaySkyLightLevel, {nbt::kFloat, 0x41, 0x70, 0, 0}));  // 15
    EXPECT_TRUE(is(at::kGameplaySkyLightLevel, {nbt::kByte, 15}));
    EXPECT_FALSE(is(at::kGameplaySkyLightLevel, {nbt::kByte, 14}));
    EXPECT_TRUE(is(at::kVisualMoonPhase, text("full_moon")));
    EXPECT_FALSE(is(at::kVisualMoonPhase, text("new_moon")));
    EXPECT_TRUE(is(at::kVisualFogColor, text("#c0d8ff")));
    EXPECT_FALSE(is(at::kVisualFogColor, text("#c0d8fe")));
    EXPECT_TRUE(is(at::kGameplayEyeblossomOpen, {nbt::kByte, 0}));
    EXPECT_FALSE(is(at::kGameplayEyeblossomOpen, text("default")));
    EXPECT_TRUE(is(at::kGameplayVillagerActivity, text("work")));
    std::vector<u8> particle{nbt::kCompound, nbt::kString, 0, 4, 't', 'y', 'p', 'e', 0, 23};
    for (const char c : std::string_view("dripping_dripstone_lava")) particle.push_back(static_cast<u8>(c));
    particle.push_back(nbt::kEnd);
    EXPECT_FALSE(is(at::kVisualDefaultDripstoneParticle, particle));
    Level nether(kNether);
    AttributeWord word;
    EXPECT_EQ(read(at::kVisualDefaultDripstoneParticle, particle, word), "");
    EXPECT_TRUE(
        same_value(at::kVisualDefaultDripstoneParticle, value_of(word), nether.here.value(at::kVisualDefaultDripstoneParticle)));
    EXPECT_EQ(read(at::kGameplaySkyLightLevel, {nbt::kByte, 16}, word),
              "Value is out of the range of minecraft:gameplay/sky_light_level");
    EXPECT_EQ(read(at::kGameplayMonstersBurn, text("true"), word), "Not a boolean: value");
    EXPECT_NE(read(at::kGameplayVillagerActivity, text("sleep"), word), "");
}
