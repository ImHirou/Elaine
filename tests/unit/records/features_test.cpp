// SPDX-License-Identifier: GPL-3.0-or-later
// What the options leave out or tune (server/options.hpp), as far as it is a function or a table: that the default is vanilla's,
// and what is there instead where it is not.
#include <gtest/gtest.h>

#include <thread>
#include <vector>

#include "proto/frame.hpp"
#include "proto/gen/current.hpp"
#include "server/game_events.hpp"
#include "server/items/food.hpp"
#include "server/options.hpp"
#include "server/records/advancements.hpp"
#include "server/records/recipe_book.hpp"
#include "server/records/records.hpp"

#include PROTO_GEN_SPAWNING_HPP

namespace {

namespace sp = proto::gen::spawning;
using server::Advancements;
using server::Food;
using server::Options;

}  // namespace

// MobCategory of the jar, as the generator has read it: a version that changes one of the caps changes the default with it.
TEST(Features, TheCapsAreTheJarsUnlessSomebodySaysOtherwise) {
    const Options o;
    const auto& caps = o.mobs.caps;
    EXPECT_EQ(caps.monster, sp::kCategory[sp::kMonster].max);
    EXPECT_EQ(caps.creature, sp::kCategory[sp::kCreature].max);
    EXPECT_EQ(caps.ambient, sp::kCategory[sp::kAmbient].max);
    EXPECT_EQ(caps.axolotls, sp::kCategory[sp::kAxolotls].max);
    EXPECT_EQ(caps.underground_water_creature, sp::kCategory[sp::kUndergroundWaterCreature].max);
    EXPECT_EQ(caps.water_creature, sp::kCategory[sp::kWaterCreature].max);
    EXPECT_EQ(caps.water_ambient, sp::kCategory[sp::kWaterAmbient].max);
    EXPECT_EQ(sp::kCategories, 8u) << "a category without an option";
}

// Every flag is on, and every number is what vanilla has in its code.
TEST(Features, TheDefaultIsVanilla) {
    const Options o;
    EXPECT_TRUE(o.players.statistics && o.players.advancements && o.players.recipe_book && o.players.hunger &&
                o.players.join_messages);
    EXPECT_TRUE(o.mobs.think && o.entities.push && o.world.fluids && o.world.vibrations);
    EXPECT_EQ(o.mobs.awake_within, 0);
    EXPECT_EQ(o.mobs.spawn_every, 1);
    EXPECT_EQ(o.entities.item_seconds * 20, 6000);   // ItemEntity.LIFETIME
    EXPECT_EQ(o.entities.arrow_seconds * 20, 1200);  // AbstractArrow.tickDespawn
    EXPECT_EQ(o.entities.orb_seconds * 20, 6000);    // ExperienceOrb.LIFETIME
}

TEST(Features, ANumberOutsideItsEndsIsRefused) {
    Options o;
    std::string err;
    for (const auto& [path, least, most] :
         std::vector<std::tuple<const char*, const char*, const char*>>{{"mobs.awake_within", "0", "1024"},
                                                                        {"mobs.spawn_every", "1", "400"},
                                                                        {"mobs.caps.monster", "0", "1000"},
                                                                        {"entities.item_seconds", "1", "1600"},
                                                                        {"entities.arrow_seconds", "1", "1600"},
                                                                        {"entities.orb_seconds", "1", "300"},
                                                                        {"network.compression_level", "1", "12"}}) {
        EXPECT_TRUE(server::set_option(o, path, least, err)) << path << ": " << err;
        EXPECT_TRUE(server::set_option(o, path, most, err)) << path << ": " << err;
        EXPECT_FALSE(server::set_option(o, path, std::to_string(std::stoi(least) - 1), err)) << path;
        EXPECT_FALSE(server::set_option(o, path, std::to_string(std::stoi(most) + 1), err)) << path;
        EXPECT_FALSE(server::set_option(o, path, "1.5", err)) << path;
        EXPECT_FALSE(server::set_option(o, path, "nan", err)) << path;
    }
    // The ages are kept as shorts: what is longer than one could not be written.
    EXPECT_LE(1600 * 20, 32767);
}

TEST(Features, AGroupWithinAGroupIsReadAndWritten) {
    Options o;
    std::vector<std::string> unknown;
    std::string err;
    ASSERT_TRUE(server::read_options("{\"mobs\": {\"caps\": {\"monster\": 7, \"fish\": 1}, \"think\": false}}", o, unknown, err))
        << err;
    EXPECT_EQ(o.mobs.caps.monster, 7);
    EXPECT_EQ(o.mobs.caps.creature, 10);
    EXPECT_FALSE(o.mobs.think);
    EXPECT_EQ(unknown, std::vector<std::string>{"mobs.caps.fish"});
    Options again;
    ASSERT_TRUE(server::read_options(server::options_json(o), again, unknown, err)) << err;
    EXPECT_EQ(again.mobs.caps.monster, 7);
    EXPECT_FALSE(again.mobs.think);
}

// ---- nobody gets hungry

TEST(Features, WhoDoesNotGetHungryMendsAPointInEightyTicks) {
    Food f;
    float healed = 0;
    for (u32 i = 0; i < 160; ++i) healed += server::fed_tick(f, true, true).heal;
    EXPECT_EQ(healed, 2.0f);
    EXPECT_EQ(f.level, 20);
    EXPECT_EQ(f.saturation, 5.0f) << "nothing is paid for it: its client's bar does not shake";
    EXPECT_EQ(f.exhaustion, 0.0f);
    // Whoever is whole, and where the game rule says that nobody mends: nothing, and the count begins anew.
    for (u32 i = 0; i < 79; ++i) server::fed_tick(f, true, true);
    EXPECT_EQ(server::fed_tick(f, true, false).heal, 0.0f);
    EXPECT_EQ(server::fed_tick(f, true, true).heal, 0.0f);
    EXPECT_EQ(f.timer, 1);
    EXPECT_EQ(server::fed_tick(f, false, true).heal, 0.0f);
    EXPECT_EQ(f.timer, 0);
    for (u32 i = 0; i < 200; ++i) EXPECT_FALSE(server::fed_tick(f, true, true).starve);
}

// ---- no advancements

TEST(Features, OfWhoHasNoAdvancementsNothingListensAndNothingIsMet) {
    Advancements none = Advancements::none(), other = Advancements::none();
    EXPECT_EQ(none.listens(), 0u);
    EXPECT_FALSE(none.begun());
    for (u32 c = 0; c < server::advancement::kCriteria; ++c) ASSERT_FALSE(none.listening(c) || none.met(c)) << c;
    for (u32 a = 0; a < server::advancement::kCount; ++a) ASSERT_FALSE(none.done(a) || none.begun(a)) << a;
    EXPECT_EQ(none.tab(), server::advancement::kNone);
    // What all of them have between them nobody writes: one's is another's.
    const u32 stone = server::advancement::find("minecraft:story/mine_stone");
    const u32 criterion = server::advancement::criteria(stone).first;
    EXPECT_EQ(none.award(criterion, 1000), Advancements::Award::kNothing);
    EXPECT_FALSE(none.revoke(criterion));
    EXPECT_FALSE(none.select_tab(server::advancement::find("minecraft:story/root")));
    EXPECT_FALSE(none.load(std::vector<u8>{1, 0, 0, 0, 0}));
    Advancements::News news;
    EXPECT_FALSE(none.news(news));
    EXPECT_FALSE(other.met(criterion) || other.listens() || other.tab() != server::advancement::kNone);
    base::ByteBuf out;
    none.save(out);
    EXPECT_EQ(out.len, 0u);
    // It goes along with its player as any other, and one that has some may take its place.
    Advancements moved = std::move(none);
    EXPECT_EQ(moved.listens(), 0u);
    moved = Advancements();
    EXPECT_NE(moved.listens(), 0u);
    EXPECT_EQ(moved.award(criterion, 1000), Advancements::Award::kDone);
    EXPECT_FALSE(other.met(criterion));
}

// What a client is told of that: a first packet, which takes away all it has, and nothing in it.
TEST(Features, AnEmptyScreenIsAPacketThatBeginsAnew) {
    const Advancements none = Advancements::none();
    Advancements::News news;
    news.reset = true;
    std::vector<u8> bytes(64);
    const server::UpdateAdvancements packet{news, none, false};
    ASSERT_LE(packet.bound(), bytes.size());
    bytes.resize(static_cast<usize>(packet.encode(bytes.data()) - bytes.data()));
    EXPECT_EQ(bytes, (std::vector<u8>{1, 0, 0, 0, 0}));  // reset; none added, none removed, no progress; nothing slides in
}

// ---- nobody hears

TEST(Features, ADeafWorldHasListenersAndNobodyIsAsked) {
    server::Listeners l;
    EXPECT_FALSE(l.any());
    l.add(server::Listeners::kSensors, 1, 8, 64, 8, 8, 64);
    EXPECT_TRUE(l.any());
    l.deafen();
    EXPECT_FALSE(l.any());
    EXPECT_EQ(l.count(server::Listeners::kSensors), 1u) << "it is there, for who switches them on again";
}

// ---- how hard it is pressed

TEST(Features, TheLevelSaysHowSmallAFrameIs) {
    std::vector<u8> body(100'000);
    u32 x = 1;
    for (usize i = 0; i < body.size(); ++i) {
        if (i % 7 == 0) x = x * 1664525 + 1013904223;
        body[i] = static_cast<u8>("a chunk of stone and of air"[(x >> 24) % 27]);
    }
    // (A thread's compressor is made as it first deflates: so each level on a thread of its own.)
    const auto size_at = [&](int level) {
        usize n = 0;
        proto::set_deflate_level(level);
        std::thread([&] {
            base::ByteBuf out;
            ASSERT_TRUE(proto::frame_raw(out, 256, body));
            n = out.len;
        }).join();
        return n;
    };
    const usize fast = size_at(1), usual = size_at(4), small = size_at(12);
    proto::set_deflate_level(4);
    EXPECT_LT(usual, fast);
    EXPECT_LT(small, usual);
}
