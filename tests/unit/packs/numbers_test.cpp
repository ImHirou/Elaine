// SPDX-License-Identifier: GPL-3.0-or-later
// Which number everything has that packs bring (server/packs/numbers.hpp, proto/registries.hpp): the jar's entries keep theirs,
// what packs add comes behind them, and in the world's files each keeps for good what it was given.
#include "numbers.hpp"

using namespace pack_numbers;

namespace {

constexpr u32 kJars = reg::enchantment::kCount;

const reg::Registry& enchantments() { return reg::registries[reg::enchantment::kRegistry]; }
// What stands behind the jar's enchantments.
Strings added() {
    const auto all = reg::enchantment::names();
    return {all.begin() + kJars, all.end()};
}

}  // namespace

TEST(Registries, AreTheJarsWithoutAPack) {
    for (const reg::Registry& r : std::span(reg::registries, reg::kRegistries)) {
        EXPECT_EQ(reg::registry_named(r.key), &r);
        EXPECT_EQ(r.count, r.jar);
        EXPECT_EQ(r.sure, r.jar);
        EXPECT_EQ(r.kept, r.jar);
        EXPECT_TRUE(!r.told || r.names) << r.key;
    }
    EXPECT_EQ(reg::enchantment::count(), reg::enchantment::kCount);
    EXPECT_EQ(reg::enchantment::names()[reg::enchantment::kSharpness], "minecraft:sharpness");
    EXPECT_TRUE(reg::enchantment::has(kJars - 1));
    EXPECT_FALSE(reg::enchantment::has(kJars));
    EXPECT_FALSE(reg::enchantment::has(~0u));
    const reg::Registry& r = reg::registries[reg::enchantment::kRegistry];
    EXPECT_EQ(reg::find(r, "minecraft:sharpness"), reg::enchantment::kSharpness);
    EXPECT_EQ(reg::find(r, "minecraft:nonsense"), reg::kGone);
    EXPECT_EQ(reg::find(r, ""), reg::kGone);
    EXPECT_EQ(reg::from_file(r, 3), 3u);
    EXPECT_EQ(reg::from_file(r, kJars), reg::kGone);
    EXPECT_FALSE(reg::in_a_file(r, kJars));
    EXPECT_EQ(reg::to_file(r, 3), 3u);
    EXPECT_EQ(reg::registry_named("worldgen/biome"), &reg::registries[reg::worldgen_biome::kRegistry]);
    EXPECT_EQ(reg::registry_named("minecraft:block"), nullptr);
}

TEST_F(PackNumbers, WhatPacksAddComesBehindTheJars) {
    put("a", {"x/enchantment/b.json", "x/enchantment/a.json", "a/enchantment/b.json", "minecraft/enchantment/sharpness.json",
              "x/worldgen/template_pool/deep/er.json", "x/recipe/r.json"});
    {
        const auto with = run({"a"});
        EXPECT_EQ(reg::enchantment::count(), kJars + 3);
        EXPECT_EQ(added(), (Strings{"x:a", "a:b", "x:b"}));  // in vanilla's order: the path, then the namespace
        EXPECT_EQ(reg::enchantment::names()[reg::enchantment::kSharpness], "minecraft:sharpness");
        EXPECT_EQ(reg::find(enchantments(), "a:b"), kJars + 1);
        EXPECT_TRUE(reg::enchantment::has(kJars + 2));
        EXPECT_FALSE(reg::enchantment::has(kJars + 3));
        EXPECT_EQ(reg::from_file(enchantments(), kJars + 2), kJars + 2);
        EXPECT_EQ(reg::to_file(enchantments(), kJars + 2), kJars + 2);
        // Of one that no client is told of the names are there as well now, the jar's among them.
        EXPECT_EQ(reg::worldgen_template_pool::count(), reg::worldgen_template_pool::kCount + 1);
        ASSERT_EQ(reg::worldgen_template_pool::names().size(), reg::worldgen_template_pool::kCount + 1);
        EXPECT_EQ(reg::worldgen_template_pool::names().back(), "x:deep/er");
        EXPECT_TRUE(reg::worldgen_template_pool::names()[0].starts_with("minecraft:"));
        EXPECT_EQ(reg::wolf_variant::count(), reg::wolf_variant::kCount);
        const Numbers names;
        EXPECT_EQ(names.find("enchantment", "x:b"), kJars + 2);
        EXPECT_EQ(names.find("enchantment", "x:none"), Numbers::kNone);
        EXPECT_EQ(names.of("enchantment").name(kJars), "x:a");
        EXPECT_EQ(names.find("block", "minecraft:stone"), 1u);
        EXPECT_EQ(names.find("no_such", "minecraft:stone"), Numbers::kNone);
    }
    // What a file may hold is kept, a pool has no need of it; and the program is itself again.
    ASSERT_EQ(kept.of.size(), 1u);
    EXPECT_EQ(kept.of[0], (KeptNumbers::Of{"minecraft:enchantment", kJars, {"x:a", "a:b", "x:b"}}));
    EXPECT_EQ(reg::enchantment::count(), kJars);
    EXPECT_TRUE(reg::worldgen_template_pool::names().empty());
}

// A number is given once: whatever goes and comes, and in whatever order.
TEST_F(PackNumbers, InAFileEachKeepsWhatItWasGiven) {
    put("a", {"a/enchantment/a.json", "a/enchantment/z.json"});
    put("b", {"b/enchantment/m.json"});
    put("c", {"c/enchantment/a.json"});
    const auto in_file = [&](u32 n) { return reg::from_file(enchantments(), n); };
    run({"a"});
    {
        const auto with = run({"a", "b"});  // (by its name it would stand between the two)
        EXPECT_EQ(added(), (Strings{"a:a", "a:z", "b:m"}));
        EXPECT_EQ(enchantments().sure, kJars + 3);
        EXPECT_EQ(in_file(kJars + 2), kJars + 2);
    }
    {
        const auto with =
            run({"b"});  // the first is gone: what was behind it has moved up here, and has its own number in a file
        EXPECT_EQ(added(), (Strings{"b:m"}));
        EXPECT_EQ(in_file(kJars), reg::kGone);
        EXPECT_EQ(in_file(kJars + 1), reg::kGone);
        EXPECT_EQ(in_file(kJars + 2), kJars);
        EXPECT_EQ(reg::to_file(enchantments(), kJars), kJars + 2);
        EXPECT_EQ(reg::to_file(enchantments(), 5), 5u);
        EXPECT_EQ(in_file(5), 5u);
        EXPECT_TRUE(reg::in_a_file(enchantments(), kJars + 2));
        EXPECT_FALSE(reg::in_a_file(enchantments(), kJars + 3));  // (which nobody was ever given: the file is broken)
    }
    {
        const auto with = run({"c", "b"});  // and what is new has none that was another's
        EXPECT_EQ(added(), (Strings{"b:m", "c:a"}));
        EXPECT_EQ(in_file(kJars), reg::kGone);
        EXPECT_EQ(in_file(kJars + 3), kJars + 1);
        EXPECT_EQ(reg::to_file(enchantments(), kJars + 1), kJars + 3);
    }
    {
        const auto with = run({"c", "b", "a"});  // back again: all is as it was
        EXPECT_EQ(added(), (Strings{"a:a", "a:z", "b:m", "c:a"}));
        for (u32 n = 0; n < kJars + 4; ++n) EXPECT_EQ(in_file(n), n);
    }
    {
        const auto without = run({});  // no pack at all: everything of theirs is gone, and known to be
        EXPECT_EQ(reg::enchantment::count(), kJars);
        EXPECT_EQ(in_file(kJars + 1), reg::kGone);
        EXPECT_TRUE(reg::in_a_file(enchantments(), kJars + 3));
    }
    ASSERT_EQ(kept.of.size(), 1u);
    EXPECT_EQ(kept.of[0].names, (Strings{"a:a", "a:z", "b:m", "c:a"}));
}

// One of the jar's that a filter takes away keeps its number, for the program's constants are numbers - and has no name, is not
// there, and is gone from a file.
TEST_F(PackNumbers, OneOfTheJarsMayBeTakenAway) {
    put("a", {"x/enchantment/a.json"}, "^enchantment/(sharpness|smite)");
    const auto with = run({"a"});
    EXPECT_EQ(reg::enchantment::count(), kJars + 1);
    EXPECT_FALSE(reg::enchantment::has(reg::enchantment::kSharpness));
    EXPECT_TRUE(reg::enchantment::has(reg::enchantment::kUnbreaking));
    EXPECT_TRUE(reg::enchantment::has(kJars));
    EXPECT_EQ(reg::find(enchantments(), "minecraft:sharpness"), reg::kGone);
    EXPECT_EQ(reg::from_file(enchantments(), reg::enchantment::kSmite), reg::kGone);
    EXPECT_EQ(reg::from_file(enchantments(), reg::enchantment::kUnbreaking), reg::enchantment::kUnbreaking);
    EXPECT_EQ(reg::from_file(enchantments(), 0), 0u);
    EXPECT_EQ(reg::from_file(enchantments(), kJars), kJars);
    EXPECT_EQ(Numbers().find("enchantment", "minecraft:sharpness"), Numbers::kNone);
}

// Of a registry whose kind nobody reads what a pack has is as if it were not there.
TEST_F(PackNumbers, AreGivenWhereSomebodyReads) {
    put("a", {"x/enchantment/a.json", "x/wolf_variant/w.json"});
    const Resources all = laid({"a"});
    Run made;
    ASSERT_TRUE(make_numbers(&all, kept, [](std::string_view folder) { return folder == "wolf_variant"; }, made.rows, err));
    made.tables.apply(made.rows.patches());
    EXPECT_EQ(reg::enchantment::count(), kJars);
    EXPECT_EQ(reg::wolf_variant::count(), reg::wolf_variant::kCount + 1);
    ASSERT_EQ(kept.of.size(), 1u);
    EXPECT_EQ(kept.of[0].registry, "minecraft:wolf_variant");
}
