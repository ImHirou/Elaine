// SPDX-License-Identifier: GPL-3.0-or-later
// Which number everything has that packs bring (server/packs/numbers.hpp, proto/registries.hpp): the jar's entries keep theirs,
// what packs add comes behind them, and in the world's files each keeps for good what it was given.
#include <algorithm>

#include "numbers.hpp"
#include "proto/live.hpp"
#include "proto/tags.hpp"
#include "server/packs/reading.hpp"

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
    EXPECT_EQ(reg::to_file(r, 3), 3u);
    EXPECT_EQ(reg::registry_named("worldgen/biome"), &reg::registries[reg::worldgen_biome::kRegistry]);
    EXPECT_EQ(reg::registry_named("minecraft:block"), nullptr);
}

// A table that goes by an entry's number has a row for each - of the jar's, before anybody has made more of them.
TEST(Registries, EveryTableByANumberHasItsRows) {
    EXPECT_FALSE(proto::gen::tables_by_entry().empty());
    for (const proto::gen::ByEntry& t : proto::gen::tables_by_entry())
        EXPECT_EQ(*t.rows, t.needs()) << t.table << ", by " << reg::registries[t.registry].key;
}

TEST_F(PackNumbers, WhatPacksAddComesBehindTheJars) {
    put("a", {"x/enchantment/b.json", "x/enchantment/a.json", "a/enchantment/b.json", "minecraft/enchantment/sharpness.json",
              "x/worldgen/template_pool/deep/er.json", "x/recipe/r.json"});
    {
        const auto with = run_all({"a"});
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

// What a pack has and is wrong is there: it has its number, here and in a file, and its name - and is not to be had. (The server
// leaves the file out as it starts: Resources::leave_out.)
TEST_F(PackNumbers, WhatIsWrongKeepsItsNumber) {
    put("a", {"x/enchantment/a.json", "x/enchantment/b.json", "x/enchantment/c.json", "minecraft/enchantment/smite.json"},
        "^enchantment/smite");
    run({"a"});
    const KeptNumbers before = kept;
    Resources all = laid({"a"});
    using Name = std::pair<const char*, const char*>;
    for (const auto& [space, path] : {Name{"x", "enchantment/a.json"}, Name{"minecraft", "enchantment/smite.json"}}) {
        ASSERT_TRUE(all.leave_out(space, path)) << path;
        EXPECT_FALSE(all.leave_out(space, path)) << path;  // (it is none any more)
    }
    EXPECT_TRUE(all.stack("x", "enchantment/a.json").empty());
    EXPECT_TRUE(all.touched("enchantment"));
    Run made;
    ASSERT_TRUE(make_numbers(&all, kept, nullptr, made.rows, err)) << err;
    made.tables.apply(made.rows.patches());
    EXPECT_EQ(kept, before);

    const reg::Registry& r = enchantments();
    constexpr u32 kSmite =
        reg::enchantment::kSmite;  // (one of the jar's is as good: a filter has taken it, and the pack has its own)
    EXPECT_EQ(added(), (Strings{"x:a", "x:b", "x:c"}));
    EXPECT_EQ(r.names[kSmite], "minecraft:smite");
    for (const u32 number : {kJars, kSmite}) {
        EXPECT_FALSE(reg::has(r, number));
        EXPECT_TRUE(reg::carried(r, number));
        EXPECT_EQ(reg::find(r, r.names[number]), reg::kGone);
        EXPECT_EQ(reg::find_carried(r, r.names[number]), number);
        EXPECT_EQ(reg::from_file(r, number), number);
        EXPECT_EQ(reg::to_file(r, number), number);
        const Numbers names;
        const Numbers::Of& of = names.of("enchantment");
        EXPECT_EQ(of.find(r.names[number]), Numbers::kNone);
        EXPECT_TRUE(of.wrong(r.names[number]));
        EXPECT_EQ(of.name(number), r.names[number]);
        EXPECT_EQ(of.count(), kJars + 3);
    }
    EXPECT_FALSE(Numbers().of("enchantment").wrong("x:b"));
    EXPECT_FALSE(Numbers().of("enchantment").wrong("x:none"));
    // ...nor is it drawn, or gone over.
    EXPECT_EQ(reg::to_draw(r), kJars + 3 - 2);
    std::vector<u32> drawn, each;
    for (u32 n = 0; n < reg::to_draw(r); ++n) drawn.push_back(reg::drawn(r, n));
    reg::each(r, [&](u32 number) { each.push_back(number); });
    EXPECT_EQ(drawn, each);
    EXPECT_EQ(each.size(), kJars + 1);
    EXPECT_EQ(std::ranges::count(each, kSmite) + std::ranges::count(each, kJars), 0);
}

// The tags of the jar's that name what is there no more are none, as vanilla has it; those with one that is wrong go without it.
TEST_F(PackNumbers, TagsAreThoseOfWhatThereIs) {
    constexpr std::string_view kEnchantments = "minecraft:enchantment", kDamage = "minecraft:exclusive_set/damage",
                               kBoots = "minecraft:exclusive_set/boots";
    const auto& jars = proto::Tags::of_the_jar();
    ASSERT_NE(std::ranges::count(jars.find(kEnchantments, kDamage)->members, reg::enchantment::kSmite), 0);
    ASSERT_EQ(std::ranges::count(jars.find(kEnchantments, kBoots)->members, reg::enchantment::kSmite), 0);
    EXPECT_EQ(tags_as_they_are(), nullptr);
    put("a", {"x/enchantment/a.json"}, "^enchantment/smite");
    {
        const auto with = run({"a"});
        const auto tags = tags_as_they_are();
        ASSERT_TRUE(tags);
        EXPECT_EQ(tags->find(kEnchantments, kDamage), nullptr);
        ASSERT_TRUE(tags->find(kEnchantments, kBoots));
        EXPECT_EQ(tags->find(kEnchantments, kBoots)->members, jars.find(kEnchantments, kBoots)->members);
        EXPECT_EQ(tags->of("minecraft:block").size(), jars.of("minecraft:block").size());
        // Whoever reads a pack goes by them, whatever asks: `proto::tags()` is the thread's.
        EXPECT_EQ(&proto::tags(), &jars);
        {
            const proto::ThreadTags reading(tags.get());
            EXPECT_EQ(&proto::tags(), tags.get());
        }
        EXPECT_EQ(&proto::tags(), &jars);
    }
    put("a", {"minecraft/enchantment/smite.json"}, "^enchantment/smite");
    Resources all = laid({"a"});
    ASSERT_TRUE(all.leave_out("minecraft", "enchantment/smite.json"));
    Run made;
    ASSERT_TRUE(make_numbers(&all, kept, nullptr, made.rows, err)) << err;
    made.tables.apply(made.rows.patches());
    const auto tags = tags_as_they_are();
    ASSERT_TRUE(tags && tags->find(kEnchantments, kDamage));
    EXPECT_EQ(tags->find(kEnchantments, kDamage)->members.size(), jars.find(kEnchantments, kDamage)->members.size() - 1);
}

// How many there may be at once is one thing - what a wolf is one of is a byte of it -, and how many a file tells apart another:
// a world in which three hundred have come and gone goes on.
TEST_F(PackNumbers, HowManyThereMayBeIsAskedOfThisRunAndOfTheFiles) {
    const auto of = [](std::string_view key, u32 jar, u32 n) {
        KeptNumbers::Of out{std::string(key), jar, {}};
        for (u32 i = 0; i < n; ++i) out.names.push_back("old:n" + std::to_string(i));
        return out;
    };
    const auto refuses = [&](const Strings& packs) {
        const Resources all = laid(packs);
        base::LiveRows rows;
        err.clear();
        return !make_numbers(&all, kept, nullptr, rows, err);
    };
    put("wolf", {"x/wolf_variant/new.json"});
    kept.of = {of("minecraft:wolf_variant", reg::wolf_variant::kCount, 300)};
    {
        const auto with = run({"wolf"});
        const reg::Registry& wolves = reg::registries[reg::wolf_variant::kRegistry];
        EXPECT_EQ(wolves.count, reg::wolf_variant::kCount + 1);
        EXPECT_EQ(reg::to_file(wolves, reg::wolf_variant::kCount), reg::wolf_variant::kCount + 300);
    }
    Strings many;
    for (u32 i = 0; i < 0xff - reg::wolf_variant::kCount; ++i) many.push_back("x/wolf_variant/n" + std::to_string(i) + ".json");
    put("many", many);
    EXPECT_TRUE(refuses({"many"}));
    EXPECT_NE(err.find("wolf_variant"), std::string::npos) << err;
    many.pop_back();
    put("many", many);
    EXPECT_FALSE(refuses({"many"})) << err;
    // A structure is a byte in a chunk's file, which knows all there ever were.
    constexpr u32 kStructures = reg::worldgen_structure::kCount;
    put("house", {"x/worldgen/structure/new.json"});
    kept.of = {of("minecraft:worldgen/structure", kStructures, 0xff - kStructures - 1)};
    EXPECT_FALSE(refuses({"house"})) << err;
    kept.of = {of("minecraft:worldgen/structure", kStructures, 0xff - kStructures)};
    EXPECT_TRUE(refuses({"house"}));
    EXPECT_NE(err.find("worldgen/structure"), std::string::npos) << err;
}

// Whoever reads a file may name an entry of any registry, one too whose kind nobody reads yet: the jar's are there, by the
// numbers that its tags have them by, with a pack and without one; and of what a pack has those are whose kind is read.
TEST_F(PackNumbers, TheJarsAreThereOfEveryRegistry) {
    const std::span<const reg::Registry> registries(reg::registries, reg::kRegistries);
    const auto folder = [](const reg::Registry& r) { return std::string(r.key.substr(std::string_view("minecraft:").size())); };
    Strings one_of_each;
    for (const reg::Registry& r : registries) one_of_each.push_back("x/" + folder(r) + "/mine.json");
    put("a", one_of_each);
    for (const Strings& on : {Strings{}, Strings{"a"}}) {
        const auto with = run(on);
        const Numbers names;
        u32 without_names = 0, tags = 0;
        for (const reg::Registry& r : registries) {
            const std::string its = folder(r);
            const Numbers::Of& of = names.of(its);
            ASSERT_EQ(of.count(), r.count) << its;
            for (u32 n = 0; n < r.jar; ++n) {
                EXPECT_TRUE(of.name(n).starts_with("minecraft:")) << its << " " << n;
                EXPECT_EQ(of.find(of.name(n)), n) << its;
            }
            EXPECT_EQ(of.find("x:mine"), !on.empty() && takes_entries(its) ? r.jar : Numbers::kNone) << its;
            for (const proto::Tags::Tag& tag : proto::Tags::of_the_jar().of(r.key)) {
                EXPECT_TRUE(std::ranges::all_of(tag.members, [&](u32 n) { return n < of.count(); })) << its << " " << tag.name;
                ++tags;
            }
            without_names += !r.names;
        }
        EXPECT_GT(without_names, 0u) << "every kind is read now: this asks nothing any more";
        EXPECT_GT(tags, 0u);
    }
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
