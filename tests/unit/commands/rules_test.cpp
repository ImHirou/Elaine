// SPDX-License-Identifier: GPL-3.0-or-later
// The game rules there are against GameRules.<clinit> (26.3, read off its registerBoolean and registerInteger calls by hand),
// what a setting says of one, which columns PlayerSpawnFinder tries and in what order, and what breaks a player's fall.
#include <gtest/gtest.h>

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../states.hpp"
#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"
#include "server/game_rules.hpp"
#include "server/settings.hpp"
#include "server/spawn_search.hpp"
#include "world/collide.hpp"
#include "world/dimension.hpp"

#include PROTO_GEN_ENTITIES_HPP

using namespace server;

namespace {

struct Made {
    i32 standard;
    i32 least = 0, most = 1;
    bool flag = true;
};
constexpr i32 kMost = 2147483647;
// Every rule of the jar but locator_bar and max_minecart_speed (which wants an experiment).
const std::map<std::string, Made, std::less<>> kOfTheJar = {
    {"advance_time", {1}},
    {"advance_weather", {1}},
    {"allow_entering_nether_using_portals", {1}},
    {"block_drops", {1}},
    {"block_explosion_drop_decay", {1}},
    {"command_blocks_work", {1}},
    {"command_block_output", {1}},
    {"drowning_damage", {1}},
    {"elytra_movement_check", {1}},
    {"ender_pearls_vanish_on_death", {1}},
    {"entity_drops", {1}},
    {"fall_damage", {1}},
    {"fire_damage", {1}},
    {"fire_spread_radius_around_player", {128, -1, kMost, false}},
    {"forgive_dead_players", {1}},
    {"freeze_damage", {1}},
    {"global_sound_events", {1}},
    {"immediate_respawn", {0}},
    {"keep_inventory", {0}},
    {"lava_source_conversion", {0}},
    {"limited_crafting", {0}},
    {"log_admin_commands", {1}},
    {"max_block_modifications", {32768, 1, kMost, false}},
    {"max_command_forks", {65536, 0, kMost, false}},
    {"max_command_sequence_length", {65536, 0, kMost, false}},
    {"max_entity_cramming", {24, 0, kMost, false}},
    {"max_snow_accumulation_height", {1, 0, 8, false}},
    {"mob_drops", {1}},
    {"mob_explosion_drop_decay", {1}},
    {"mob_griefing", {1}},
    {"natural_health_regeneration", {1}},
    {"player_movement_check", {1}},
    {"players_nether_portal_creative_delay", {0, 0, kMost, false}},
    {"players_nether_portal_default_delay", {80, 0, kMost, false}},
    {"players_sleeping_percentage", {100, 0, kMost, false}},
    {"projectiles_can_break_blocks", {1}},
    {"pvp", {1}},
    {"raids", {1}},
    {"random_tick_speed", {3, 0, kMost, false}},
    {"reduced_debug_info", {0}},
    {"respawn_radius", {10, 0, kMost, false}},
    {"send_command_feedback", {1}},
    {"show_advancement_messages", {1}},
    {"show_death_messages", {1}},
    {"spawner_blocks_work", {1}},
    {"spawn_mobs", {1}},
    {"spawn_monsters", {1}},
    {"spawn_patrols", {1}},
    {"spawn_phantoms", {1}},
    {"spawn_wandering_traders", {1}},
    {"spawn_wardens", {1}},
    {"spectators_generate_chunks", {1}},
    {"spread_vines", {1}},
    {"tnt_explodes", {1}},
    {"tnt_explosion_drop_decay", {0}},
    {"universal_anger", {0}},
    {"water_source_conversion", {1}},
};

// A search that begins at column `first`.
SpawnSearch from(i32 first, i32 rule, double to_border, proto::BlockPos about = {100, 64, -200}) {
    return SpawnSearch::begin(about, rule, to_border, [&](u32 n) {
        EXPECT_LT(static_cast<u32>(first), n);
        return static_cast<u32>(first);
    });
}

std::vector<std::pair<i32, i32>> columns(SpawnSearch s) {
    std::vector<std::pair<i32, i32>> out;
    for (; !s.over(); ++s.next) {
        i32 x, z;
        s.column(x, z);
        out.emplace_back(x - s.about.x, z - s.about.z);
    }
    return out;
}

}  // namespace

TEST(Rules, AreAllOfTheJarsAsItMakesThem) {
    std::set<std::string, std::less<>> seen;
    for (const GameRuleRow& r : kGameRules) {
        EXPECT_TRUE(seen.emplace(r.name).second) << r.name << " twice";
        if (r.name == "locator_bar") continue;
        const auto of = kOfTheJar.find(r.name);
        ASSERT_NE(of, kOfTheJar.end()) << r.name;
        EXPECT_EQ(r.flag, of->second.flag) << r.name;
        EXPECT_EQ(r.standard, of->second.standard) << r.name;
        EXPECT_EQ(r.least, of->second.least) << r.name;
        EXPECT_EQ(r.most, of->second.most) << r.name;
    }
    for (const auto& [name, made] : kOfTheJar) EXPECT_TRUE(seen.contains(name)) << name;
}

TEST(Rules, ASettingSaysHowFarAboutTheSpawnOneAppears) {
    const auto say = [](const char* arg, Settings& s) {
        std::string program = "server", said = arg, path, err;
        char* argv[] = {program.data(), said.data()};
        path = "/nonexistent/server.properties";
        return apply_args(2, argv, s, path, err);
    };
    Settings s;
    EXPECT_EQ(s.respawn_radius, 10);
    EXPECT_TRUE(say("--respawn-radius=0", s));
    EXPECT_EQ(s.respawn_radius, 0);
    EXPECT_TRUE(say("--respawn-radius=2147483647", s));
    EXPECT_EQ(s.respawn_radius, 2147483647);
    EXPECT_FALSE(say("--respawn-radius=-1", s));
    EXPECT_FALSE(say("--respawn-radius=2147483648", s));
}

// "possibleOrigins <= 16 ? possibleOrigins - 1 : 17", "value = (offset + coprime * index) % candidateCount".
TEST(SpawnSearch, TriesEveryColumnOfItsSquareOnce) {
    const SpawnSearch none = from(0, 0, 1000.0);  // no radius: the spawn's own column
    EXPECT_EQ(none.count, 1);
    EXPECT_EQ(columns(none), (std::vector<std::pair<i32, i32>>{{0, 0}}));

    const auto three = columns(from(4, 1, 1000.0));  // three by three, by eight from the middle: backwards
    const std::vector<std::pair<i32, i32>> wanted = {{0, 0}, {-1, 0}, {1, -1}, {0, -1}, {-1, -1},
                                                     {1, 1}, {0, 1},  {-1, 1}, {1, 0}};
    EXPECT_EQ(three, wanted);

    const SpawnSearch ten = from(440, 10, 1000.0);
    EXPECT_EQ(ten.count, 441);
    const auto of_ten = columns(ten);
    EXPECT_EQ(of_ten[0], std::pair(10, 10));  // 440: the last
    EXPECT_EQ(of_ten[1], std::pair(6, -10));  // 457 % 441 = 16
    EXPECT_EQ(of_ten[2], std::pair(2, -9));   // 33
    EXPECT_EQ(std::set(of_ten.begin(), of_ten.end()).size(), 441u);
    for (const auto& [x, z] : of_ten) EXPECT_TRUE(x >= -10 && x <= 10 && z >= -10 && z <= 10);
}

// Vanilla's: seventeen divides seventeen by seventeen, and of a square too large for a thousand and twenty-four columns the first
// are tried.
TEST(SpawnSearch, KeepsWhatVanillaMakesOfItsNumbers) {
    const auto eight = columns(from(5, 8, 1000.0));
    EXPECT_EQ(eight.size(), 289u);
    EXPECT_EQ(std::set(eight.begin(), eight.end()).size(), 17u);

    const SpawnSearch far = from(1023, 1000, 1.0e6);
    EXPECT_EQ(far.count, 1024);
    for (const auto& [x, z] : columns(far)) EXPECT_TRUE(x >= -1000 && x < 24 && z == -1000) << x << ' ' << z;
}

// "distToBorder = Mth.floor(getDistanceToBorder(x, z)); if (distToBorder < radius) radius = distToBorder; if (distToBorder <= 1)
// radius = 1".
TEST(SpawnSearch, StaysWithinTheBorder) {
    EXPECT_EQ(from(0, 10, 5.9).radius, 5);
    EXPECT_EQ(from(0, 10, 10.0).radius, 10);
    EXPECT_EQ(from(0, 10, 1.9).radius, 1);
    EXPECT_EQ(from(0, 10, 0.5).radius, 1);
    EXPECT_EQ(from(0, 10, -3000.0).radius, 1);  // the spawn is outside of it
    EXPECT_EQ(from(0, 0, 0.5).radius, 1);       // ...and a rule that says none
    EXPECT_EQ(from(0, 0, 2.0).radius, 0);
    // As far as either can be: no number of it is past what an int holds.
    const SpawnSearch most = from(1000, kMost, 29999984.0, {0, 64, 0});
    EXPECT_EQ(most.radius, 29999984);
    EXPECT_EQ(most.count, 1024);
    for (const auto& [x, z] : columns(most)) EXPECT_TRUE(x >= -29999984 && x < -29998960 && z == -29999984);
    EXPECT_EQ(from(0, kMost, -1.0e300).radius, 1);
}

// ServerPlayer.isFallDamageResettingPortal: the portals of the end break a player's fall, a nether portal does while
// players_nether_portal_default_delay is nought - and none of them that of anything else (Entity.onInsideBlock).
TEST(Rules, APlayersFallIsBrokenByPortals) {
    using namespace world;
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    phys::Scratch scratch;
    // By a packet that takes the player eight blocks down, through one: what it fell before that counts no more. `x`: it goes
    // past it, a fifth of a block beside it, and is in it with its side alone.
    const phys::Kind player = phys::living_kind(proto::gen::entity_type::kPlayer);
    const auto fallen = [&](std::string_view block, bool by_the_rule, double x = 8.5) {
        dim.set_block(8, -44, 8, state_of(block));
        phys::World w{dim, scratch};
        w.nether_portals_break_falls = by_the_rule;
        phys::Body body;
        body.fall_distance = 20.0;
        phys::OwnWay own;
        const double top[3] = {x, -40.0, 8.5};
        phys::Motion m{{x, -48.0, 8.5}, {0, 0, 0}};
        phys::Movement leg;
        phys::Checked check;
        phys::player_moved(w, player, m, body, own, top, false, 0.0f, leg, check);
        dim.set_block(8, -44, 8, kAir);
        return body.fall_distance;
    };
    for (const bool rule : {false, true}) {
        EXPECT_EQ(fallen("minecraft:end_portal", rule), 8.0);
        EXPECT_EQ(fallen("minecraft:end_gateway", rule), 8.0);
        EXPECT_EQ(fallen("minecraft:end_gateway", rule, 9.2), 8.0) << "wherever it is in it";
        EXPECT_EQ(fallen("minecraft:nether_portal", rule), rule ? 8.0 : 28.0);
        EXPECT_EQ(fallen("minecraft:cobweb", rule), 8.0);
        EXPECT_EQ(fallen("minecraft:cobweb", rule, 9.2), 28.0) << "its middle goes past it";
        EXPECT_EQ(fallen("minecraft:air", rule), 28.0);
    }
    // Of a pig, by the end of its tick.
    const phys::Kind& pig = phys::living_kind(proto::gen::entity_type::kPig);
    const auto falls = [&](std::string_view block) {
        dim.set_block(8, -44, 8, state_of(block));
        phys::World w{dim, scratch};
        phys::Body body;
        body.first_tick = false, body.fall_distance = 20.0;
        phys::Motion m{{8.5, -43.5, 8.5}, {0, -0.5, 0}};
        phys::living_tick(w, pig, m, body);
        dim.set_block(8, -44, 8, kAir);
        return body.fall_distance;
    };
    EXPECT_EQ(falls("minecraft:air"), 20.5);
    EXPECT_EQ(falls("minecraft:nether_portal"), 20.5);
    EXPECT_EQ(falls("minecraft:end_gateway"), 20.5);
    EXPECT_EQ(falls("minecraft:cobweb"), 0.5);
}

// ClientboundGameRuleValuesPacket: a map - its size, then a name (an Identifier, namespace and all) and a text each.
TEST(Rules, AreToldToTheScreenByNameAndText) {
    const std::vector<proto::cb::GameRuleValues::Rule> rules = {{"minecraft:keep_inventory", "false"},
                                                                {"minecraft:respawn_radius", "10"}};
    const proto::cb::GameRuleValues packet{rules};
    std::vector<u8> bytes(packet.bound() + 64);
    const u8* const end = packet.encode(bytes.data());
    ASSERT_LE(static_cast<usize>(end - bytes.data()), packet.bound());
    proto::Reader r(bytes.data(), static_cast<usize>(end - bytes.data()));
    EXPECT_EQ(r.varint(), 2u);
    EXPECT_EQ(r.str(100), "minecraft:keep_inventory");
    EXPECT_EQ(r.str(100), "false");
    EXPECT_EQ(r.str(100), "minecraft:respawn_radius");
    EXPECT_EQ(r.str(100), "10");
    EXPECT_TRUE(r.done());
}

// ServerboundSetGameRulePacket: a list of 256 at the most of a rule's number and a text of 64 characters at the most. A count
// that the packet does not hold is no packet, nor is a number that the registry has nothing for (here it has 200).
TEST(Rules, AreSetByTheScreen) {
    using proto::sb::SetGameRule;
    const u8 bytes[] = {2, 38, 4, 't', 'r', 'u', 'e', 0xC7, 0x01, 0};
    proto::Reader r(bytes, sizeof bytes);
    SetGameRule packet = SetGameRule::decode(r, 200);
    ASSERT_TRUE(r.done());
    ASSERT_EQ(packet.count, 2u);
    const SetGameRule::Entry one = SetGameRule::next(packet.entries), two = SetGameRule::next(packet.entries);
    EXPECT_EQ(one.rule, 38u);
    EXPECT_EQ(one.value, "true");
    EXPECT_EQ(two.rule, 199u);
    EXPECT_EQ(two.value, "");
    const auto refused = [](std::vector<u8> body) {
        proto::Reader of(body.data(), body.size());
        SetGameRule::decode(of, 200);
        return !of.done();
    };
    EXPECT_FALSE(refused({0}));
    EXPECT_FALSE(refused({1, 3, 1, 'x'}));
    EXPECT_TRUE(refused({3, 3, 1, 'x'}));
    EXPECT_TRUE(refused({1, 0xC8, 0x01, 1, 'x'}));                    // 200
    EXPECT_TRUE(refused({1, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 1, 'x'}));  // -1
    EXPECT_TRUE(refused({0xFF, 0xFF, 0xFF, 0xFF, 0x0F}));
    const auto many = [](u32 rules) {
        std::vector<u8> body = {static_cast<u8>((rules & 0x7F) | 0x80), static_cast<u8>(rules >> 7)};
        for (u32 i = 0; i < rules; ++i) body.insert(body.end(), {7, 1, '1'});
        return body;
    };
    EXPECT_FALSE(refused(many(256)));
    EXPECT_TRUE(refused(many(257)));
    const auto long_one = [](u8 length) {
        std::vector<u8> body = {1, 0, length};
        body.insert(body.end(), length, 'x');
        return body;
    };
    EXPECT_FALSE(refused(long_one(64)));
    EXPECT_TRUE(refused(long_one(65)));
}

// The registry's numbers are not the rows of kGameRules. (These are the jar's: registries.json, `game_rule`.)
TEST(Rules, HaveNumbersOfTheirOwn) {
    EXPECT_EQ(game_rule_numbered(0), game_rule_named("advance_time"));
    EXPECT_EQ(game_rule_numbered(26), game_rule_named("max_entity_cramming"));
    EXPECT_EQ(game_rule_numbered(27), kGameRuleCount);  // max_minecart_speed, of an experiment
    EXPECT_EQ(game_rule_numbered(38), game_rule_named("pvp"));
    EXPECT_EQ(game_rule_numbered(58), game_rule_named("water_source_conversion"));
    EXPECT_EQ(game_rule_numbered(59), kGameRuleCount);
    EXPECT_EQ(game_rule_numbered(~0u), kGameRuleCount);
}
