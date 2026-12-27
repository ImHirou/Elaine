// SPDX-License-Identifier: GPL-3.0-or-later
// The tags of every registry out of data packs (server/packs/read/tags.cpp), after TagLoader, TagFile, TagEntry.
#include <gtest/gtest.h>

#include <algorithm>

#include "numbers.hpp"
#include "oracle.hpp"
#include "proto/tags.hpp"
#include "server/packs/library.hpp"
#include "server/packs/reading.hpp"
#include "server/packs/tags.hpp"

using namespace pack_numbers;

namespace {

using proto::Tags;
using Made = std::shared_ptr<const Tags>;
constexpr std::string_view kBlock = "minecraft:block", kItem = "minecraft:item", kBiome = "minecraft:worldgen/biome",
                           kEnchantment = "minecraft:enchantment";

const Tags& the_jars() { return Tags::of_the_jar(); }

// The names of what a tag holds, in its order; "(none)": there is no such tag.
Strings of(const Made& tags, std::string_view registry, std::string_view name) {
    const Tags::Tag* const tag = (tags ? *tags : the_jars()).find(registry, name);
    if (!tag) return {"(none)"};
    const Numbers numbers;
    const Numbers::Of& all = numbers.of(registry.substr(std::string_view("minecraft:").size()));
    Strings out;
    for (const u32 n : tag->members) out.emplace_back(all.name(n));
    return out;
}
Strings with(Strings all, std::initializer_list<const char*> more) {
    all.insert(all.end(), more.begin(), more.end());
    return all;
}

struct PackTags : PackNumbers {
    Library last;
    // The tags with these packs, the registries as they are with them. `reload`: behind `last`.
    Made read(const Strings& packs, bool reload = false) {
        const Resources all = laid(packs);
        const Numbers numbers;
        Made made = read_tags(&all, numbers, reload ? &last : nullptr);
        EXPECT_FALSE(all.may().over());
        return made;
    }
};

}  // namespace

// The oracle: what the jar's files say, read as a pack's are, is what the generator made of them - every tag of every registry,
// each with its members in their order.
TEST(PackTagsOracle, OfTheJarsFilesAreTheProgramsTags) {
    oracle::Jar jar;
    const Made made = read_tags(&jar.files, jar.numbers, nullptr, true);
    if (!made) return;  // (null: they are the jar's)
    for (const Tags::Registry& r : the_jars().all()) {
        const auto its = made->of(r.key);
        EXPECT_EQ(its.size(), r.tags.size()) << r.key;
        for (const Tags::Tag& t : r.tags) {
            const Tags::Tag* const now = made->find(r.key, t.name);
            ASSERT_TRUE(now) << r.key << " " << t.name;
            EXPECT_EQ(now->members, t.members) << r.key << " " << t.name;
        }
    }
    ADD_FAILURE() << "they are not the jar's";
}

// ...and the same files as a pack's are the same tags, under its names.
TEST(PackTagsOracle, OfTheSameFilesInAPackAreTheSameTags) {
    oracle::Twice twice({"tags/block", "tags/item", "tags/entity_type", "tags/worldgen/biome", "tags/enchantment"});
    const Made made = read_tags(&twice.files, twice.numbers, nullptr);
    ASSERT_TRUE(made);
    for (const std::string_view registry : {kBlock, kItem, std::string_view("minecraft:entity_type"), kBiome, kEnchantment}) {
        const auto own = the_jars().of(registry);
        ASSERT_FALSE(own.empty()) << registry;
        EXPECT_EQ(made->of(registry).size(), 2 * own.size()) << registry;
        for (const Tags::Tag& t : own) {
            const Tags::Tag* const again = made->find(registry, "x:" + t.name.substr(std::string_view("minecraft:").size()));
            ASSERT_TRUE(again) << registry << " " << t.name;
            EXPECT_EQ(again->members, t.members) << registry << " " << t.name;
        }
    }
    EXPECT_EQ(made->all().size(), the_jars().all().size());
}

TEST_F(PackTags, WhatAPackSaysComesBehindWhatIsBeneathItOrTakesItsPlace) {
    put("a", {R"(minecraft/tags/block/climbable.json={"values":["iron_chain","minecraft:ladder"]})",
              R"(x/tags/block/both.json={"values":["#minecraft:climbable","stone"]})",
              R"(x/tags/item/deep/er.json={"values":["stick"]})"});
    put("b", {R"(minecraft/tags/block/climbable.json={"values":["#x:two"],"replace":true})",
              R"(x/tags/block/two.json={"values":["dirt",{"id":"x:none","required":false},{"id":"minecraft:clay"}]})"});
    const Strings climbed = of(nullptr, kBlock, "minecraft:climbable");
    ASSERT_GT(climbed.size(), 3u);
    const Made a = read({"a"});
    ASSERT_TRUE(a);
    // (A ladder is in it already, and has the place it has.)
    EXPECT_EQ(of(a, kBlock, "minecraft:climbable"), with(climbed, {"minecraft:iron_chain"}));
    EXPECT_EQ(of(a, kBlock, "x:both"), with(climbed, {"minecraft:iron_chain", "minecraft:stone"}));
    EXPECT_EQ(of(a, kItem, "x:deep/er"), (Strings{"minecraft:stick"}));
    EXPECT_EQ(of(a, kBlock, "x:deep/er"), (Strings{"(none)"}));  // (another registry's)
    const Made both = read({"a", "b"});
    ASSERT_TRUE(both);
    EXPECT_EQ(of(both, kBlock, "minecraft:climbable"), (Strings{"minecraft:dirt", "minecraft:clay"}));
    EXPECT_EQ(of(both, kBlock, "x:both"), (Strings{"minecraft:dirt", "minecraft:clay", "minecraft:stone"}));
    EXPECT_EQ(both->of("minecraft:entity_type").size(), the_jars().of("minecraft:entity_type").size());
}

// "Couldn't load tag {} as it is missing following references: {}": it is none, and so is one that needs it. A file that is wrong
// takes nothing of the others away.
TEST_F(PackTags, OneThatNamesWhatIsNotThereIsNone) {
    put("a", {R"(minecraft/tags/item/planks.json={"values":["x:none"]})", R"(minecraft/tags/item/boats.json={"values":[1]})",
              R"(x/tags/item/needs.json={"values":["#x:none"]})",
              R"(x/tags/item/may.json={"values":[{"id":"#x:none","required":false}]})"});
    const Made a = read({"a"});
    ASSERT_TRUE(a);
    EXPECT_EQ(of(a, kItem, "minecraft:planks"), (Strings{"(none)"}));
    EXPECT_EQ(of(a, kItem, "minecraft:boats"), of(nullptr, kItem, "minecraft:boats"));
    EXPECT_EQ(of(a, kItem, "x:needs"), (Strings{"(none)"}));
    EXPECT_EQ(of(a, kItem, "x:may"), Strings{});
}

// The jar's tags that name what a filter has taken are none, as vanilla has it; those with an entry whose file is wrong go
// without it, and so do those with one of a kind that nobody reads yet: it is no fault of the pack's.
TEST_F(PackTags, TheyAreThoseOfWhatThereIs) {
    constexpr std::string_view kDamage = "minecraft:exclusive_set/damage", kBoots = "minecraft:exclusive_set/boots";
    ASSERT_NE(std::ranges::count(the_jars().find(kEnchantment, kDamage)->members, reg::enchantment::kSmite), 0);
    ASSERT_EQ(std::ranges::count(the_jars().find(kEnchantment, kBoots)->members, reg::enchantment::kSmite), 0);
    EXPECT_EQ(read({}), nullptr);
    put("a", {"x/enchantment/a.json"}, "^enchantment/smite");
    {
        const auto run_with = run({"a"});
        const Made tags = read({"a"});
        ASSERT_TRUE(tags);
        EXPECT_EQ(tags->find(kEnchantment, kDamage), nullptr);
        EXPECT_EQ(of(tags, kEnchantment, kBoots), of(nullptr, kEnchantment, kBoots));
        // ...also where a pack says something of them, and where all packs have gone before the server has.
        put("b", {R"(x/tags/enchantment/mine.json={"values":["x:a","#minecraft:exclusive_set/boots"]})",
                  R"(x/tags/enchantment/lost.json={"values":["#minecraft:exclusive_set/damage"]})"});
        const Made more = read({"a", "b"});
        ASSERT_TRUE(more);
        EXPECT_EQ(more->find(kEnchantment, kDamage), nullptr);
        EXPECT_EQ(more->find(kEnchantment, "x:lost"), nullptr);
        EXPECT_EQ(of(more, kEnchantment, "x:mine").front(), "x:a");
        last.tags = tags;
        EXPECT_EQ(read_tags(nullptr, Numbers(), &last), tags);  // (and are the same object)
    }
    put("a", {"minecraft/enchantment/smite.json", R"(x/tags/enchantment/t.json={"values":["smite","sharpness"]})"},
        "^enchantment/smite");
    Resources all = laid({"a"});
    ASSERT_TRUE(all.leave_out("minecraft", "enchantment/smite.json"));
    Run made;
    ASSERT_TRUE(make_numbers(&all, kept, nullptr, made.rows, err)) << err;
    made.tables.apply(made.rows.patches());
    const Made tags = read_tags(&all, Numbers(), nullptr);
    ASSERT_TRUE(tags && tags->find(kEnchantment, kDamage));
    EXPECT_EQ(tags->find(kEnchantment, kDamage)->members.size(), the_jars().find(kEnchantment, kDamage)->members.size() - 1);
    EXPECT_EQ(of(tags, kEnchantment, "x:t"), (Strings{"minecraft:sharpness"}));
}

// Of every kind there is a reader: so an entry of a pack's is one to a tag, though no table has a row for it (a preset of
// worlds).
TEST_F(PackTags, AnEntryThatHasNoRowIsInATag) {
    ASSERT_TRUE(takes_entries("worldgen/world_preset"));
    constexpr std::string_view kPreset = "minecraft:worldgen/world_preset";
    ASSERT_FALSE(the_jars().of(kPreset).empty());
    const std::string own = the_jars().of(kPreset)[0].name, file = own.substr(own.find(':') + 1);
    put("a",
        {"x/worldgen/world_preset/mine.json", "minecraft/tags/worldgen/world_preset/" + file + ".json={\"values\":[\"x:mine\"]}",
         R"(x/tags/worldgen/world_preset/other.json={"values":["x:mine","x:not_there"]})",
         R"(x/tags/worldgen/world_preset/one.json={"values":["x:mine"]})"});
    const auto run_with = run({"a"});
    const Made a = read({"a"});
    Strings with = of(nullptr, kPreset, own);
    with.push_back("x:mine");
    EXPECT_EQ(of(a, kPreset, own), with);
    EXPECT_EQ(of(a, kPreset, "x:other"), (Strings{"(none)"}));
    EXPECT_EQ(of(a, kPreset, "x:one"), (Strings{"x:mine"}));
}

// A part of the library that says what the last one said is the same object, for a client is told of what is another.
TEST_F(PackTags, TagsThatSayWhatWasSaidAreHandedOn) {
    put("same", {R"(minecraft/tags/item/planks.json={"values":["oak_planks"]})",
                 R"(minecraft/tags/worldgen/biome/is_end.json={"values":[]})"});
    EXPECT_EQ(read({"same"}), nullptr);  // (the jar's say that already)
    put("a", {R"(x/tags/item/t.json={"values":["stick"]})"});
    put("b", {R"(x/tags/item/t.json={"values":["minecraft:stick"],"replace":true})"});
    last.tags = read({"a"});
    ASSERT_TRUE(last.tags);
    EXPECT_NE(last.tags->number(), 0u);
    EXPECT_EQ(read({"a"}, true), last.tags);
    EXPECT_EQ(read({"a", "b"}, true), last.tags);
    EXPECT_EQ(read({}, true), nullptr);
    put("a", {R"(x/tags/item/t.json={"values":["stick","stone"]})"});
    const Made now = read({"a"}, true);
    ASSERT_TRUE(now);
    EXPECT_NE(now, last.tags);
    EXPECT_NE(now->number(), last.tags->number());
}

// TagLoader.loadPendingTags: a registry that is left without any tag at a reload keeps those it had; as the server starts it has
// none.
TEST_F(PackTags, ARegistryLeftWithoutAnyKeepsThemAtAReload) {
    put("none", {}, "^tags/fluid/");
    const Made none = read({"none"});
    ASSERT_TRUE(none);
    EXPECT_TRUE(none->of("minecraft:fluid").empty());
    EXPECT_EQ(read({"none"}, true), nullptr);  // (behind the jar's)
    put("a", {R"(x/tags/fluid/t.json={"values":["water"]})"});
    last.tags = read({"a"});
    EXPECT_EQ(read({"none"}, true), last.tags);
    // ...and the only ones it ever had when the pack that brought them goes: the jar has none of effects, and has of fluids.
    put("b", {R"(x/tags/mob_effect/t.json={"values":["speed"]})", R"(x/tags/fluid/t.json={"values":["water"]})"});
    last.tags = read({"b"});
    const Made off = read({}, true);
    EXPECT_EQ(of(off, "minecraft:mob_effect", "x:t"), Strings{"minecraft:speed"});
    EXPECT_EQ(of(off, "minecraft:fluid", "x:t"), Strings{"(none)"});
    last.tags = off;
    EXPECT_EQ(read({}, true), off);
}

// What a client is told: every registry's that it knows, a pack's among them - and nothing of those it does not.
TEST_F(PackTags, AClientIsToldOfThem) {
    put("a",
        {R"(x/tags/block/t.json={"values":["stone"]})", R"(x/tags/worldgen/structure/t.json={"values":["village_plains"]})"});
    const Made a = read({"a"});
    ASSERT_TRUE(a);
    EXPECT_EQ(of(a, "minecraft:worldgen/structure", "x:t"), (Strings{"minecraft:village_plains"}));
    const std::string body(reinterpret_cast<const char*>(a->body().data()), a->body().size());
    const std::string own(reinterpret_cast<const char*>(the_jars().body().data()), the_jars().body().size());
    const std::string tag = std::string("\x03x:t\x01\x01", 6);  // [name][varint 1][varint 1: stone]
    EXPECT_EQ(body.size(), own.size() + tag.size());
    EXPECT_NE(body.find(tag), std::string::npos);
    EXPECT_EQ(body.find("worldgen/structure"), std::string::npos);
}

// Whoever reads a pack goes by its tags, whatever asks: `proto::tags()` is the thread's.
TEST_F(PackTags, WhileTheyAreReadTheyAreTheThreads) {
    put("a", {R"(x/tags/block/t.json={"values":["stone"]})"});
    const Made a = read({"a"});
    ASSERT_TRUE(a);
    EXPECT_EQ(&proto::tags(), &the_jars());
    {
        const proto::ThreadTags reading(a.get());
        EXPECT_EQ(&proto::tags(), a.get());
    }
    EXPECT_EQ(&proto::tags(), &the_jars());
}

// What is kept of tags has an end, and it is a pack's fault, never the jar's.
TEST_F(PackTags, WhatTheyMayTakeHasAnEnd) {
    std::string many = R"(x/tags/item/t.json={"values":["#minecraft:planks")";
    for (u32 i = 0; i < 20'000; ++i) many += ",\"stick\"";
    put("a", {many + "]}"});
    std::vector<Pack> on(1);
    on[0].id = kVanilla, on[0].source = Pack::kBuiltIn;
    Pack& p = on.emplace_back();
    p.id = "file/a", p.path = dir.path + "/a";
    const Resources all(std::move(on), nullptr, nullptr, {Allowance::kMost[0], 1 << 20, Allowance::kMost[2]});
    read_tags(&all, Numbers(), nullptr);
    ASSERT_TRUE(all.may().over());
    EXPECT_EQ(all.refused().id, "file/a");
}
