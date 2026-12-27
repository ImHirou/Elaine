// SPDX-License-Identifier: GPL-3.0-or-later
// What an animal is one of, and where it comes as that (server/packs/read/variants.cpp, entity/variant_choice.hpp).
//
// The oracle holds the general choice to the tables that the generator made of the jar's conditions: for every biome, every moon,
// in a witch's hut and out of it both have to draw from the same variants, the same number of times.
//
// What no file of the jar's says, each with a pack below: a variant with several conditions that hold at once, one without any; a
// list of biomes, one biome in a list, a biome that is one of two variants'; a structure other than a hut; a moon by its most, or
// by one number; a priority below nought; a `model` that is left out.
#include <map>

#include "entity/variant_choice.hpp"
#include "entity/variants.hpp"
#include "numbers.hpp"
#include "oracle.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "worldgen/spawn_boxes.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_MOBS_HPP

using namespace pack_numbers;
using entity::VariantChoice;
namespace mobs = proto::gen::mobs;
namespace biome = proto::reg::worldgen_biome;

namespace {

u32 number(const auto& names, std::string_view name) {
    const auto at = std::ranges::find(names, name);
    EXPECT_NE(at, std::end(names)) << name;
    return static_cast<u32>(at - std::begin(names));
}
constexpr u32 kNowhere = ~0u;
// (The structures' names no client is told of: they are those of worldgen, in the same order.)
struct Structures {
    std::vector<std::string> all;
    Structures() {
        for (u32 i = 0; i < worldgen::structure_count(); ++i)
            all.push_back("minecraft:" + std::string(worldgen::structure_name(i)));
    }
    auto begin() const { return all.begin(); }
    auto end() const { return all.end(); }
};
const Structures kStructures;

// All that may be drawn at a place, one after the other: empty where nothing is.
std::vector<u32> outcomes(const VariantChoice& of, u32 at_biome, double moon = 0.5, u32 in = kNowhere) {
    std::vector<u32> out;
    u32 bound = 1;
    for (u32 i = 0; i < bound; ++i) {
        bool drawn = false;
        const u32 is = of.pick(
            {at_biome, moon}, [&](auto&& asked) { return in != kNowhere && asked(in); },
            [&](u32 n) { return drawn = true, bound = n, i; });
        EXPECT_EQ(is == VariantChoice::kNothing, !drawn);  // (nothing is drawn of none)
        if (is == VariantChoice::kNothing) return {};
        out.push_back(is);
    }
    return out;
}

// What the jar's tables have for the same place.
std::vector<u32> of_the_tables(entity::VariantsOf kind, u32 at, double moon, bool hut) {
    switch (kind) {
        case entity::kCowVariants:
        case entity::kPigVariants:
        case entity::kChickenVariants: return {mobs::kVariantOf[mobs::kClimate[at]]};
        case entity::kFrogVariants: return {mobs::kFrogVariantOf[at]};
        case entity::kWolfVariants: return {mobs::wolf::kVariantOf[at]};
        case entity::kNautilusVariants:
            return {std::ranges::find(mobs::nautiluses::kCoralBiomes, at) != std::end(mobs::nautiluses::kCoralBiomes)
                        ? reg::zombie_nautilus_variant::kWarm
                        : reg::zombie_nautilus_variant::kTemperate};
        case entity::kCatVariants: {
            const mobs::cats::Kinds& of = mobs::cats::kKinds[hut][moon >= mobs::cats::kBrightMoon];
            return {of.ids, of.ids + of.count};
        }
    }
    return {};
}
constexpr u32 kJars[] = {
    reg::cow_variant::kCount, reg::pig_variant::kCount,  reg::chicken_variant::kCount,        reg::frog_variant::kCount,
    reg::cat_variant::kCount, reg::wolf_variant::kCount, reg::zombie_nautilus_variant::kCount};
constexpr std::initializer_list<std::string_view> kFolders = {
    "cow_variant", "pig_variant", "chicken_variant", "frog_variant", "cat_variant", "wolf_variant", "zombie_nautilus_variant"};

struct Tables {
    Once made;
    base::LiveTables tables;
};

// Every place there is, asked of both. `copies`: each of the jar's variants is there once more, as a pack's behind it.
void agree(bool copies) {
    const u32 hut = number(kStructures, "minecraft:swamp_hut");
    for (u32 kind = 0; kind < entity::kVariantRegistries; ++kind) {
        ASSERT_NE(entity::variant_choice[kind], nullptr) << kind;
        for (u32 at = 0; at < biome::kCount; ++at)
            for (const double moon : {0.0, 0.25, 0.5, 0.75, 1.0})
                for (const bool in_hut : {false, true}) {
                    std::vector<u32> want;
                    for (const u32 v : of_the_tables(static_cast<entity::VariantsOf>(kind), at, moon, in_hut)) {
                        want.push_back(v);
                        if (copies) want.push_back(v + kJars[kind]);  // (by their paths, and then their namespaces)
                    }
                    ASSERT_EQ(outcomes(*entity::variant_choice[kind], at, moon, in_hut ? hut : kNowhere), want)
                        << "kind " << kind << " in " << biome::kNames[at] << ", a moon of " << moon
                        << (in_hut ? ", in a hut" : "");
                }
    }
}

struct PackVariants : PackNumbers {
    std::unique_ptr<Run> registries;
    Once made;
    base::LiveTables tables;
    std::vector<std::string> wrong;

    void read(const Strings& on) {
        tables.undo(), registries.reset(), made.rows = {}, wrong.clear();
        registries.reset(), registries = run(on);  // (the last are taken back first, or they stay for the next test)
        const Resources files = laid(on);
        const Numbers numbers;
        Problems problems(files);
        read_variants(Reading{files, numbers, problems, {}}, made);
        for (const Problems::Wrong& w : problems.all()) wrong.push_back(w.id + ": " + w.what);
        tables.apply(made.rows.patches());
    }
    static std::vector<u32> cows(std::string_view at, double moon = 0.5, std::string_view in = {}) {
        return outcomes(*entity::variant_choice[entity::kCowVariants], number(biome::kNames, at), moon,
                        in.empty() ? kNowhere : number(kStructures, in));
    }
};
std::string cow(const std::string& conditions) {
    return "{\"asset_id\":\"x:a\",\"baby_asset_id\":\"x:b\",\"spawn_conditions\":" + conditions + "}";
}
std::string when(const std::string& type, const std::string& says, int priority) {
    return "{\"priority\":" + std::to_string(priority) + ",\"condition\":{\"type\":\"" + type + "\"," + says + "}}";
}

}  // namespace

TEST(PackVariantsOracle, OfTheJarsFilesTheChoiceIsTheTables) {
    oracle::Jar jar;
    Tables of;
    read_variants(jar.reading(), of.made);
    of.tables.apply(of.made.rows.patches());
    agree(false);
}
TEST(PackVariantsOracle, OfTheSameFilesInAPackItIsTheSameTwice) {
    oracle::Twice twice(kFolders);
    Tables of;
    read_variants(twice.reading(), of.made);
    of.tables.apply(of.made.rows.patches());
    agree(true);
}

// Where no pack has any, nobody chooses: the tables are asked.
TEST_F(PackVariants, WithoutOneTheTablesHold) {
    put("a", {"x/pig_variant/mine.json={\"asset_id\":\"x:a\",\"baby_asset_id\":\"x:b\",\"spawn_conditions\":[]}"});
    read({"a"});
    EXPECT_EQ(wrong, Strings{});
    EXPECT_EQ(entity::variant_choice[entity::kCowVariants], nullptr);
    EXPECT_NE(entity::variant_choice[entity::kPigVariants], nullptr);
    EXPECT_EQ(worldgen::structures_asked, nullptr);
    tables.undo();
    EXPECT_EQ(entity::variant_choice[entity::kPigVariants], nullptr);
}

TEST_F(PackVariants, OfTheHighestThatHoldOneIsDrawn) {
    put("a", {"x/cow_variant/a_wood.json=" + cow("[" + when("biome", "\"biomes\":[\"plains\",\"forest\"]", 7) + "]"),
              "x/cow_variant/b_twice.json=" + cow("[" + when("minecraft:biome", "\"biomes\":\"forest\"", 7) + "," +
                                                  when("moon_brightness", "\"range\":{\"max\":0.5}", 7) + "]"),
              "x/cow_variant/c_night.json=" + cow("[" + when("moon_brightness", "\"range\":0.25", 9) + "]"),
              "x/cow_variant/d_never.json=" + cow("[]"), "x/cow_variant/e_last.json=" + cow("[{\"priority\":-5}]"),
              "x/cow_variant/f_village.json=" +
                  cow("[" + when("structure", "\"structures\":[\"village_plains\",\"mansion\"]", 8) + "]")});
    read({"a"});
    EXPECT_EQ(wrong, Strings{});
    constexpr u32 kFirst = reg::cow_variant::kCount, kWood = kFirst, kTwice = kFirst + 1, kNight = kFirst + 2,
                  kVillage = kFirst + 5;
    EXPECT_EQ(cows("minecraft:plains", 1.0), std::vector<u32>{kWood});
    EXPECT_EQ(cows("minecraft:forest", 1.0), (std::vector<u32>{kWood, kTwice}));
    EXPECT_EQ(cows("minecraft:forest", 0.5), (std::vector<u32>{kWood, kTwice, kTwice}));  // (there twice, for both hold)
    EXPECT_EQ(cows("minecraft:desert", 0.5), std::vector<u32>{kTwice});
    EXPECT_EQ(cows("minecraft:desert", 1.0), std::vector<u32>{reg::cow_variant::kWarm});  // the jar's, where no pack's holds
    EXPECT_EQ(cows("minecraft:river", 1.0), std::vector<u32>{reg::cow_variant::kTemperate});
    EXPECT_EQ(cows("minecraft:forest", 0.25), std::vector<u32>{kNight});
    EXPECT_EQ(cows("minecraft:forest", 1.0, "minecraft:mansion"), std::vector<u32>{kVillage});
    EXPECT_EQ(cows("minecraft:forest", 1.0, "minecraft:igloo"), (std::vector<u32>{kWood, kTwice}));
    // The structures that are asked for are kept by the chunks that are made from now on.
    ASSERT_NE(worldgen::structures_asked, nullptr);
    EXPECT_TRUE(worldgen::keeps_spawn_boxes(number(kStructures, "minecraft:village_plains")));
    EXPECT_FALSE(worldgen::says_what_spawns(number(kStructures, "minecraft:village_plains")));
    EXPECT_FALSE(worldgen::keeps_spawn_boxes(number(kStructures, "minecraft:igloo")));
    tables.undo();
    EXPECT_FALSE(worldgen::keeps_spawn_boxes(number(kStructures, "minecraft:village_plains")));
}

// Nothing holds where it stands: nothing is drawn, and it is what its kind is made as - the first there is where a filter has
// taken that one away.
TEST_F(PackVariants, WhereNoneComesItIsWhatOneIsMadeAs) {
    put("a", {"minecraft/cow_variant/temperate.json=" + cow("[]")});
    read({"a"});
    EXPECT_EQ(cows("minecraft:river"), std::vector<u32>{});
    EXPECT_EQ(cows("minecraft:desert"), std::vector<u32>{reg::cow_variant::kWarm});
    const u32 cow_type = proto::gen::entity_type::kCow;
    EXPECT_EQ(entity::variants_of(cow_type).made_as(), 0);

    put("b", {}, "^cow_(sound_)?variant/(temperate|classic)");
    read({"b"});
    EXPECT_EQ(wrong, Strings{});
    EXPECT_EQ(cows("minecraft:river"), std::vector<u32>{});
    EXPECT_EQ(entity::variants_of(cow_type).made_as(), reg::cow_variant::kCold + 1);
    EXPECT_EQ(entity::variants_of(cow_type).sounds_as(), reg::cow_sound_variant::kMoody + 1);
    EXPECT_EQ(entity::variants_of(cow_type).standard, reg::cow_variant::kTemperate);  // (what a client makes one as)
    EXPECT_EQ(entity::variants_of(proto::gen::entity_type::kPig).made_as(), 0);
    EXPECT_EQ(entity::variants_of(proto::gen::entity_type::kZombie).made_as(), 0);
}

// "Registry must be non-empty": a cow is one of something.
// The registries as the server has them: numbers for those alone whose files it takes, and it takes none of structures. By its
// name and by a tag one is found all the same. (The rest of these tests number every registry.)
TEST_F(PackVariants, AStructureIsFoundThoughNoFileOfOneIsTaken) {
    put("a", {"x/cow_variant/a.json=" + cow("[" + when("structure", "\"structures\":\"#minecraft:village\"", 9) + "," +
                                            when("structure", "\"structures\":\"igloo\"", 8) + "]")});
    const Resources files = laid({"a"});
    Run names;
    ASSERT_TRUE(make_numbers(&files, kept, &takes_entries, names.rows, err)) << err;
    names.tables.apply(names.rows.patches());
    ASSERT_EQ(reg::registry_named("worldgen/structure")->names, nullptr);  // (when it has some this test asks nothing)
    {
        const Numbers numbers;
        for (u32 i = 0; i < worldgen::structure_count(); ++i)
            EXPECT_EQ(numbers.of("worldgen/structure").name(i), "minecraft:" + std::string(worldgen::structure_name(i)));
        Problems problems(files);
        read_variants(Reading{files, numbers, problems, {}}, made);
        for (const Problems::Wrong& w : problems.all()) ADD_FAILURE() << w.id << ": " << w.what;
    }
    tables.apply(made.rows.patches());
    std::vector<u16> villages;
    ASSERT_TRUE(worldgen::structure_tag("village", villages));
    ASSERT_NE(worldgen::structures_asked, nullptr);
    std::vector<u32> asked;
    for (u32 i = 0; i < worldgen::structure_count(); ++i)
        if ((*worldgen::structures_asked)[i >> 6] >> (i & 63) & 1) asked.push_back(i);
    std::vector<u32> want(villages.begin(), villages.end());
    want.push_back(worldgen::find_structure("igloo"));
    std::ranges::sort(want);
    EXPECT_EQ(asked, want);
    const u32 mine = reg::cow_variant::kCount;
    EXPECT_EQ(outcomes(*entity::variant_choice[entity::kCowVariants], 0, 0.5, villages[0]), std::vector<u32>{mine});
    EXPECT_EQ(outcomes(*entity::variant_choice[entity::kCowVariants], 0, 0.5, worldgen::find_structure("igloo")),
              std::vector<u32>{mine});
    tables.undo();
}

TEST_F(PackVariants, OneHasToBeLeft) {
    put("a", {}, "^cow_variant/");
    read({"a"});
    ASSERT_EQ(wrong.size(), 1u);
    EXPECT_NE(wrong[0].find("non-empty: minecraft:cow_variant"), std::string::npos) << wrong[0];
    put("a", {"x/cow_variant/mine.json=" + cow("[]")}, "^cow_variant/");
    read({"a"});
    EXPECT_EQ(wrong, Strings{});
}

TEST_F(PackVariants, WhatIsNoVariantIsNamed) {
    const Strings conditions = {"{}",
                                "[{}]",
                                "[{\"priority\":\"1\"}]",
                                "[" + when("weather", "\"a\":1", 1) + "]",
                                "[" + when("biome", "\"biomes\":\"x:none\"", 1) + "]",
                                "[" + when("biome", "\"biomes\":\"#x:none\"", 1) + "]",
                                "[" + when("structure", "\"structures\":\"nowhere\"", 1) + "]",
                                "[" + when("biome", "\"a\":1", 1) + "]",
                                "[" + when("moon_brightness", "\"range\":{\"min\":1,\"max\":0}", 1) + "]",
                                "[{\"priority\":1,\"condition\":{\"biomes\":\"plains\"}}]"};
    Strings files;
    for (usize i = 0; i < conditions.size(); ++i)
        files.push_back("x/cow_variant/w" + std::to_string(i) + ".json=" + cow(conditions[i]));
    const std::string rest = ",\"spawn_conditions\":[]}";
    files.push_back("x/cow_variant/model.json={\"model\":\"tiny\",\"asset_id\":\"a\",\"baby_asset_id\":\"b\"" + rest);
    files.push_back("x/cow_variant/no_young.json={\"asset_id\":\"a\"" + rest);
    files.push_back("x/pig_variant/model.json={\"model\":\"warm\",\"asset_id\":\"a\",\"baby_asset_id\":\"b\"" + rest);
    files.push_back("x/zombie_nautilus_variant/model.json={\"model\":\"cold\",\"asset_id\":\"a\"" + rest);
    files.push_back("x/frog_variant/none.json={\"baby_asset_id\":\"a\"" + rest);
    files.push_back("x/cat_variant/none.json={\"asset_id\":\"A B\",\"baby_asset_id\":\"b\"" + rest);
    files.push_back("x/wolf_variant/none.json={\"assets\":{\"wild\":\"a\",\"tame\":\"b\"}" + rest);
    // ...and what is right beside them, with nothing that may be left out.
    files.push_back("x/cow_variant/right.json={\"model\":\"cold\",\"asset_id\":\"a\",\"baby_asset_id\":\"b\"" + rest);
    files.push_back("x/zombie_nautilus_variant/right.json={\"model\":\"warm\",\"asset_id\":\"a\"" + rest);
    files.push_back("x/frog_variant/right.json={\"asset_id\":\"a\"" + rest);
    put("a", files);
    read({"a"});
    EXPECT_EQ(wrong.size(), conditions.size() + 7) << testing::PrintToString(wrong);
    for (const std::string& w : wrong) EXPECT_EQ(w.find("right"), std::string::npos) << w;
    // Nothing of a wrong one is drawn: "biome" with a good list ahead of what is wrong in the same file neither.
    EXPECT_EQ(cows("minecraft:river"), std::vector<u32>{reg::cow_variant::kTemperate});
}

// All of them are asked for each animal that spawns: there is an end.
TEST_F(PackVariants, ThereIsAnEndOfConditions) {
    std::string many;
    for (int i = 0; i < 4096; ++i) many += (i ? ",{\"priority\":1}" : "{\"priority\":1}");
    put("a", {"x/cow_variant/many.json=" + cow("[" + many + "]")});
    read({"a"});
    ASSERT_EQ(wrong.size(), 1u);
    EXPECT_NE(wrong[0].find("more conditions"), std::string::npos) << wrong[0];
    EXPECT_EQ(cows("minecraft:river"), std::vector<u32>{reg::cow_variant::kTemperate});
}
