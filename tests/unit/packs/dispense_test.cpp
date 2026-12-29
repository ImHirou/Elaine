// SPDX-License-Identifier: GPL-3.0-or-later
// What packs say of dispensers and of how blocks sound: `dispense_behavior` (server/packs/read/dispense.cpp) and
// `block_sound_set` (block_sounds.cpp), new in 26.4.
//
// What no file of the jar's says: a list of nothing; a sound that is written out where a shot is heard; an uncertainty of nought;
// a set without a sound at all, and one whose loudness is out of bounds.
#include <algorithm>
#include <iterator>
#include <map>

#include "item/dispense_behavior.hpp"
#include "numbers.hpp"
#include "oracle.hpp"
#include "proto/sounds.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/sounds.hpp"
#include "server/packs/told.hpp"
#include "world/block_sounds.hpp"

#include PROTO_GEN_BLOCK_SOUNDS_HPP
#include PROTO_GEN_DISPENSE_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using namespace pack_numbers;
namespace bs = proto::gen::block_sound;
namespace gd = proto::gen::dispense;
namespace snd = proto::gen::sound;
using item::Dispense;

namespace {

// The rows of the lists `all`, one list behind the other: where they begin in the table is the reader's to say.
std::vector<gd::Behavior> in_order(std::span<const gd::List> all, std::span<const gd::Behavior> rows) {
    std::vector<gd::Behavior> out;
    for (const gd::List& list : all) {
        EXPECT_LE(usize{list.first} + list.count, rows.size());
        for (u32 i = 0; i < list.count && list.first + i < rows.size(); ++i) out.push_back(rows[list.first + i]);
    }
    return out;
}
std::vector<u32> counts(std::span<const gd::List> all) {
    std::vector<u32> out;
    for (const gd::List& list : all) out.push_back(list.count);
    return out;
}

// The generator takes a sound that is written out, and is one of the registry's without a range of its own, for that one (what a
// fire that breaks is heard as). The reader gives it a number behind the registry's: a client is told of it as it is written.
bs::Set folded(bs::Set set, const Once& made) {
    base::LiveRows rows;
    if (made.sounds) made.sounds->put(rows);
    base::LiveTables tables;
    tables.apply(rows.patches());
    for (u16* const sound : {&set.broken, &set.step, &set.place, &set.hit, &set.fall}) {
        if (*sound == bs::kNoSound || *sound < proto::kFirstWrittenSound) continue;
        const proto::WrittenSound* const its = proto::written_sound(*sound);
        if (!its || its->fixed) continue;
        const auto& names = proto::gen::static_registry::kSoundEventNames;
        const auto known = std::ranges::find(names, its->name);
        if (known != std::end(names)) *sound = static_cast<u16>(known - std::begin(names));
    }
    return set;
}
std::vector<bs::Set> folded(std::span<const bs::Set> sets, const Once& made) {
    std::vector<bs::Set> out;
    for (const bs::Set& set : sets) out.push_back(folded(set, made));
    return out;
}

struct PackDispense : PackNumbers {
    std::unique_ptr<Run> registries;
    Once made;
    base::LiveTables tables;
    std::map<std::string, std::string> wrong;

    void read(const Strings& on) {
        tables.undo(), registries.reset(), made.rows = {}, made.sounds.reset(), made.told = {}, wrong.clear();
        registries = run(on);
        const Resources files = laid(on);
        const Numbers numbers;
        const Compilation lines;
        Problems problems(files);
        Told hears;
        read_kinds(Reading{files, numbers, problems, lines, nullptr, nullptr, false, &hears}, made);
        for (const Problems::Wrong& w : problems.all()) wrong[w.folder + "/" + w.id] = w.what;
        tables.apply(made.rows.patches());
    }
    static u32 number(u32 registry, std::string_view name) { return reg::find(reg::registries[registry], name); }
    static std::vector<gd::Behavior> does(std::string_view name) {
        const u32 at = number(reg::dispense_behavior::kRegistry, name);
        if (at == reg::kGone) return ADD_FAILURE() << name, std::vector<gd::Behavior>{};
        return in_order(std::span(&gd::kLists[at], 1), std::span(gd::kBehaviors.data(), gd::kBehaviors.size()));
    }
};

const std::string kDrop = "{\"type\":\"drop_item\"}";
std::string shoots(const std::string& more, const std::string& power = "1.5") {
    return "{\"type\":\"shoot_projectile\",\"offset\":[0,0.5,-1],\"scale\":2,\"uncertainty\":0,\"power\":" + power + more + "}";
}

}  // namespace

// ---------------------------------------------------------------------------- the oracles

TEST(PackDispenseOracle, OfTheJarsFilesAreTheProgramsRows) {
    oracle::Jar jar;
    Once made;
    read_dispense(jar.reading(), made);
    const auto lists = made.rows.made_for(gd::kLists);
    EXPECT_EQ(counts(lists), counts(gd::jar::kLists));
    EXPECT_TRUE(oracle::same_rows<gd::Behavior>(in_order(lists, made.rows.made_for(gd::kBehaviors)),
                                                in_order(gd::jar::kLists, gd::jar::kBehaviors)));
}
TEST(PackDispenseOracle, OfTheSameFilesInAPackAreTheSameRows) {
    oracle::Twice twice({"dispense_behavior"});
    Once made;
    read_dispense(twice.reading(), made);
    const auto lists = oracle::of_the_pack(made.rows.made_for(gd::kLists));
    EXPECT_EQ(counts(lists), counts(gd::jar::kLists));
    EXPECT_TRUE(oracle::same_rows<gd::Behavior>(in_order(lists, made.rows.made_for(gd::kBehaviors)),
                                                in_order(gd::jar::kLists, gd::jar::kBehaviors)));
}

TEST(PackBlockSoundsOracle, OfTheJarsFilesAreTheProgramsRows) {
    oracle::Jar jar;
    Once made;
    read_block_sounds(jar.reading(), made);
    EXPECT_TRUE(
        oracle::same_rows<bs::Set>(folded(made.rows.made_for(bs::kSets), made), bs::jar::kSets, reg::block_sound_set::kNames));
}
TEST(PackBlockSoundsOracle, OfTheSameFilesInAPackAreTheSameRows) {
    oracle::Twice twice({"block_sound_set"});
    Once made;
    read_block_sounds(twice.reading(), made);
    EXPECT_TRUE(oracle::same_rows<bs::Set>(folded(oracle::of_the_pack(made.rows.made_for(bs::kSets)), made), bs::jar::kSets,
                                           reg::block_sound_set::kNames));
}

// ---------------------------------------------------------------------------- the program's own

// DispenseBehaviors.bootstrap, and the jar's files.
TEST(DispenseRows, TheJarsSayWhatADispenserDid) {
    const auto of = [](u32 entry) { return in_order(std::span(&gd::jar::kLists[entry], 1), gd::jar::kBehaviors); };
    const std::vector<gd::Behavior> dropper = of(reg::dispense_behavior::kDropper);
    ASSERT_EQ(dropper.size(), 2u);  // into what stands before it, or out
    EXPECT_EQ(dropper[0].type, static_cast<u8>(Dispense::kInsertIntoContainer));
    EXPECT_EQ(dropper[1].type, static_cast<u8>(Dispense::kDropItem));
    // ProjectileItem.DispenseConfig is gone: the numbers it had are the files'.
    const std::vector<gd::Behavior> thrown = of(reg::dispense_behavior::kDefaultProjectile);
    ASSERT_EQ(thrown.size(), 1u);
    EXPECT_EQ(thrown[0].power, 1.1f);
    EXPECT_EQ(thrown[0].uncertainty, 6.0f);
    EXPECT_EQ(thrown[0].sound, gd::kNoSound);
    EXPECT_EQ(thrown[0].offset[1], 0.1);
    const std::vector<gd::Behavior> bottle = of(reg::dispense_behavior::kThrownPotion);
    ASSERT_EQ(bottle.size(), 1u);
    EXPECT_EQ(bottle[0].power, 1.1f * 1.25f);
    EXPECT_EQ(bottle[0].uncertainty, 6.0f * 0.5f);
    const std::vector<gd::Behavior> charge = of(reg::dispense_behavior::kWindCharge);
    ASSERT_EQ(charge.size(), 1u);
    EXPECT_EQ(charge[0].power, 1.0f);
    EXPECT_EQ(charge[0].uncertainty, 6.6666665f);
    EXPECT_EQ(charge[0].sound, snd::kEntityWindChargeThrow);
}

// Nobody's name for a type is another's: item::Dispense is the order of the registry.
TEST(DispenseRows, TheTypesAreTheRegistrys) {
    ASSERT_EQ(std::size(gd::kTypeNames), item::kDispenseTypes);
    for (u32 i = 0; i < item::kDispenseTypes; ++i)
        EXPECT_EQ(item::dispense_type_name(static_cast<Dispense>(i)), gd::kTypeNames[i]);
}

// What is heard of a block: by its set; a block that has none is not heard (Properties.noSound).
TEST(BlockSounds, AreThoseOfItsSet) {
    const auto heard = [](world::BlockState state) { return world::sounds_of(state); };
    EXPECT_EQ(heard(proto::gen::block::kStone).step, snd::kBlockStoneStep);
    EXPECT_EQ(heard(proto::gen::block::kStone).place, snd::kBlockStonePlace);
    EXPECT_EQ(heard(proto::gen::block::kStone).volume, 1.0f);
    EXPECT_EQ(heard(proto::gen::block::kFire).broken, snd::kBlockFireExtinguish);
    EXPECT_EQ(heard(proto::gen::block::kAir).step,
              snd::kBlockStoneStep);  // (as whatever says nothing: BlockBehaviour.Properties)
    for (const u32 silent : {proto::gen::block::kWater, proto::gen::block::kLava})
        EXPECT_EQ(heard(static_cast<world::BlockState>(silent)).step, bs::kNoSound) << silent;
}

// ---------------------------------------------------------------------------- packs

TEST_F(PackDispense, APackAddsOneAndChangesOneOfTheJars) {
    put("a", {"x/dispense_behavior/mine.json=[" + shoots("") + "," + kDrop + "]", "x/dispense_behavior/none.json=[]",
              "minecraft/dispense_behavior/tnt.json=[" + kDrop + "]"});
    read({"a"});
    EXPECT_TRUE(wrong.empty()) << testing::PrintToString(wrong);
    const std::vector<gd::Behavior> mine = does("x:mine");
    ASSERT_EQ(mine.size(), 2u);
    EXPECT_EQ(mine[0].type, static_cast<u8>(Dispense::kShootProjectile));
    EXPECT_EQ(mine[0].offset[1], 0.5);
    EXPECT_EQ(mine[0].offset[2], -1.0);
    EXPECT_EQ(mine[0].scale, 2.0);
    EXPECT_EQ(mine[0].uncertainty, 0.0f);
    EXPECT_EQ(mine[0].power, 1.5f);
    EXPECT_EQ(mine[0].sound, gd::kNoSound);
    EXPECT_EQ(mine[1].type, static_cast<u8>(Dispense::kDropItem));
    EXPECT_TRUE(does("x:none").empty());
    ASSERT_EQ(does("minecraft:tnt").size(), 1u);
    EXPECT_EQ(does("minecraft:tnt")[0].type, static_cast<u8>(Dispense::kDropItem));
    // ...and what no file says anew is what it was.
    ASSERT_EQ(does("minecraft:boat").size(), 2u);
    EXPECT_EQ(does("minecraft:boat")[0].type, static_cast<u8>(Dispense::kPlaceBoat));
}

TEST_F(PackDispense, AShotIsHeardAsItSays) {
    put("a",
        {"x/dispense_behavior/one.json=[" +
             shoots(",\"sound\":{\"sound\":{\"sound_id\":\"x:bang\"},\"volume\":3,\"pitch\":{\"type\":\"uniform\","
                    "\"min_inclusive\":0.5,\"max_exclusive\":1.5}}") +
             "]",
         "x/dispense_behavior/two.json=[" + shoots(",\"sound\":{\"sound\":\"entity.cow.hurt\",\"volume\":1,\"pitch\":1}") + "]"});
    read({"a"});
    EXPECT_TRUE(wrong.empty()) << testing::PrintToString(wrong);
    ASSERT_EQ(does("x:one").size(), 1u);
    const gd::Behavior one = does("x:one")[0];
    ASSERT_GE(one.sound, proto::kFirstWrittenSound);
    EXPECT_EQ(proto::written_sound(one.sound)->name, "x:bang");
    EXPECT_EQ(one.volume.v[0], 3.0f);
    EXPECT_EQ(one.pitch.kind, static_cast<u8>(item::DrawnFloat::kUniform));
    EXPECT_EQ(one.pitch.v[0], 0.5f);
    EXPECT_EQ(one.pitch.v[1], 1.5f);
    ASSERT_EQ(does("x:two").size(), 1u);
    EXPECT_EQ(does("x:two")[0].sound, snd::kEntityCowHurt);
}

// One that is wrong is named, has its number and does nothing: the others are as they say.
TEST_F(PackDispense, WhatIsWrongIsNamed) {
    const Strings bad = {
        "{}",
        kDrop,
        "[{}]",
        "[{\"type\":\"x:none\"}]",
        "[\"drop_item\"]",
        "[" + kDrop + ",{\"type\":\"transform_block\"}]",
        "[{\"type\":\"transform_block\",\"transformer\":\"x:none\"}]",
        "[{\"type\":\"shoot_projectile\"}]",
        "[" + shoots("", "-1") + "]",
        "[" + shoots("", "129") + "]",
        "[{\"type\":\"shoot_projectile\",\"offset\":[0,0],\"scale\":1,\"uncertainty\":1,\"power\":1}]",
        "[" + shoots(",\"sound\":{\"sound\":\"x:none\",\"volume\":1,\"pitch\":1}") + "]",
        "[" + shoots(",\"sound\":{\"sound\":\"entity.cow.hurt\"}") + "]",
    };
    Strings files{"x/dispense_behavior/good.json=[" + kDrop + "]"};
    for (usize i = 0; i < bad.size(); ++i) files.push_back("x/dispense_behavior/w" + std::to_string(i) + ".json=" + bad[i]);
    put("a", files);
    read({"a"});
    for (usize i = 0; i < bad.size(); ++i) {
        const std::string name = "x:w" + std::to_string(i);
        EXPECT_TRUE(wrong.contains("dispense_behavior/" + name)) << bad[i];
        EXPECT_TRUE(does(name).empty()) << bad[i];
    }
    EXPECT_EQ(wrong.size(), bad.size()) << testing::PrintToString(wrong);
    EXPECT_EQ(does("x:good").size(), 1u);
}

TEST_F(PackDispense, APackSaysWhatABlockSoundsLike) {
    put("a",
        {"minecraft/block_sound_set/stone.json={\"step_sound\":\"entity.cow.step\",\"place_sound\":{\"sound_id\":\"x:thud\"},"
         "\"volume\":0.5,\"pitch\":2}",
         "x/block_sound_set/silent.json={}", "x/block_sound_set/loud.json={\"volume\":10.5}",
         "x/block_sound_set/none.json={\"hit_sound\":\"x:none\"}"});
    read({"a"});
    EXPECT_EQ(wrong.size(), 2u) << testing::PrintToString(wrong);
    EXPECT_TRUE(wrong.contains("block_sound_set/x:loud"));
    EXPECT_TRUE(wrong.contains("block_sound_set/x:none"));
    const bs::Set& stone = world::sounds_of(proto::gen::block::kStone);
    EXPECT_EQ(stone.step, snd::kEntityCowStep);
    ASSERT_GE(stone.place, proto::kFirstWrittenSound);
    ASSERT_NE(stone.place, bs::kNoSound);
    EXPECT_EQ(proto::written_sound(stone.place)->name, "x:thud");
    EXPECT_EQ(stone.broken, bs::kNoSound);  // (a set is a whole one: what it does not say is not heard)
    EXPECT_EQ(stone.volume, 0.5f);
    EXPECT_EQ(stone.pitch, 2.0f);
    const u32 silent = number(reg::block_sound_set::kRegistry, "x:silent");
    ASSERT_LT(silent, bs::kSets.size());
    EXPECT_EQ(bs::kSets[silent].step, bs::kNoSound);
    EXPECT_EQ(bs::kSets[silent].volume, 1.0f);
}
