// SPDX-License-Identifier: GPL-3.0-or-later
// A record read out of a pack's file (server/packs/record.hpp): what vanilla's codecs take of JSON and what they do not.
#include "server/packs/record.hpp"

#include <yyjson.h>

#include "numbers.hpp"
#include "server/packs/json.hpp"

using namespace pack_numbers;

namespace {

struct PackRecords : PackNumbers {
    const Resources files = laid({});
    const Numbers numbers;
    Problems problems{files};
    const Compilation lines;
    const Reading reading{files, numbers, problems, lines};
    std::string why;

    // What fn makes of this JSON; `why` says what was wrong with it.
    template <class F>
    auto read(std::string_view text, F&& fn) {
        Json json;
        base::ByteBuf bytes;
        nbt::Doc doc;
        why.clear();
        EXPECT_TRUE(json.parse(text, why)) << text << why;
        EXPECT_TRUE(to_tag(json.root(), bytes, why)) << text << why;
        EXPECT_EQ(doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        Record record(reading, json.root(), doc.root(), why);
        auto out = fn(record);
        EXPECT_EQ(record.good(), why.empty()) << text << why;
        return out;
    }
};

}  // namespace

TEST_F(PackRecords, ANumberIsANumber) {
    const auto whole = [&](std::string_view text) { return read(text, [](Record& r) { return r.whole("n", -5, 1000); }); };
    EXPECT_EQ(whole("{\"n\":7}"), 7);
    EXPECT_EQ(whole("{\"n\":-5}"), -5);
    EXPECT_EQ(whole("{\"n\":1.9}"), 1);         // Number.intValue: what stands before the point
    EXPECT_EQ(whole("{\"n\":-1.9}"), -1);       // ...of a negative one as well
    EXPECT_EQ(whole("{\"n\":4294967303}"), 7);  // ...and the low 32 bits of what is too large
    EXPECT_EQ(whole("{\"n\":4294967303.5}"), 7);
    EXPECT_EQ(why, "");
    whole("{\"n\":1001}");
    EXPECT_EQ(why, "Value 1001 outside of range [-5:1000] (n)");
    for (const char* text : {"{\"n\":true}", "{\"n\":\"7\"}", "{\"n\":[7]}"}) {
        whole(text);
        EXPECT_TRUE(why.starts_with("Not a number: ")) << why;
    }
    for (const char* text : {"{}", "{\"n\":null}", "{\"m\":7}"}) {
        whole(text);
        EXPECT_TRUE(why.starts_with("No key n in ")) << why;
    }
    read("7", [](Record& r) { return r.good(); });
    EXPECT_EQ(why, "Not a JSON object: 7");
    const auto number = [&](std::string_view text) { return read(text, [](Record& r) { return r.number("n", kAboveNought); }); };
    EXPECT_EQ(number("{\"n\":0.1}"), 0.1f);
    EXPECT_EQ(number("{\"n\":3}"), 3.0f);
    number("{\"n\":0}");
    EXPECT_TRUE(why.starts_with("Value 0 outside of range [")) << why;
}

TEST_F(PackRecords, WhatNeedNotBeThereMayNotBeWrongEither) {
    const auto both = [&](std::string_view text) {
        return read(text, [](Record& r) { return std::pair(r.whole_or("n", 9, 0, 10), r.flag_or("b", true)); });
    };
    EXPECT_EQ(both("{}"), std::pair(9, true));
    EXPECT_EQ(both("{\"n\":null,\"b\":false}"), std::pair(9, false));
    EXPECT_EQ(both("{\"n\":3}"), std::pair(3, true));
    EXPECT_EQ(why, "");
    both("{\"n\":11}");
    EXPECT_NE(why, "");
    both("{\"b\":1}");
    EXPECT_EQ(why, "Not a boolean: 1");
}

TEST_F(PackRecords, TheFirstThatIsWrongIsSaid) {
    const bool good = read("{\"a\":true,\"b\":7}", [](Record& r) {
        r.whole("a");
        EXPECT_EQ(r.whole("b"), 0);  // (what is asked behind it is answered with nothing)
        EXPECT_FALSE(r.has("b"));
        return r.no("something else");
    });
    EXPECT_FALSE(good);
    EXPECT_EQ(why, "Not a number: true");
}

TEST_F(PackRecords, NamesAreIdentifiersAndEntriesAreThere) {
    const auto entry = [&](std::string_view text) { return read(text, [](Record& r) { return r.entry("e", "enchantment"); }); };
    EXPECT_EQ(entry("{\"e\":\"sharpness\"}"), reg::enchantment::kSharpness);
    EXPECT_EQ(entry("{\"e\":\"minecraft:smite\"}"), reg::enchantment::kSmite);
    EXPECT_EQ(entry("{\"e\":\"x:none\"}"), Numbers::kNone);
    EXPECT_EQ(why, "Failed to get element x:none from registry minecraft:enchantment");
    entry("{\"e\":\"No\"}");
    EXPECT_TRUE(why.starts_with("Not a valid resource location: ")) << why;
    EXPECT_EQ(read("{\"i\":\"a/b\"}", [](Record& r) { return r.id("i"); }), "minecraft:a/b");
    constexpr std::string_view kNames[] = {"never", "always"};
    EXPECT_EQ(read("{\"i\":\"always\"}", [&](Record& r) { return r.one_of("i", kNames); }), 1u);
    read("{\"i\":\"Always\"}", [&](Record& r) { return r.one_of("i", kNames); });
    EXPECT_NE(why, "");
}

TEST_F(PackRecords, ASetIsATagAnEntryOrAList) {
    const auto set = [&](std::string_view text) { return read(text, [](Record& r) { return r.entries("s", "enchantment"); }); };
    using Set = std::vector<u32>;
    EXPECT_EQ(set("{\"s\":\"sharpness\"}"), (Set{reg::enchantment::kSharpness}));
    EXPECT_EQ(set("{\"s\":[\"smite\",\"sharpness\"]}"), (Set{reg::enchantment::kSmite, reg::enchantment::kSharpness}));
    EXPECT_EQ(set("{\"s\":[]}"), Set{});
    EXPECT_EQ(set("{\"s\":\"#curse\"}"), (Set{reg::enchantment::kBindingCurse, reg::enchantment::kVanishingCurse}));
    EXPECT_EQ(why, "");
    set("{\"s\":\"#x:none\"}");
    EXPECT_EQ(why, "Missing tag: 'x:none' in 'minecraft:enchantment'");
    set("{\"s\":[\"smite\",\"x:none\"]}");
    EXPECT_NE(why, "");
}

TEST_F(PackRecords, OneLiesInAnother) {
    const auto sum = [&](std::string_view text) {
        return read(text, [](Record& r) {
            i32 all = 0;
            r.each("of", [&](Record& one) { all += one.whole("n"); });
            r.within_if_there("more", [&](Record& one) {
                all += one.whole("n");
                EXPECT_EQ(one.tag("n").as_int(), one.whole("n"));  // (the same as a tag, for whoever reads those)
            });
            return all;
        });
    };
    EXPECT_EQ(sum("{\"of\":[{\"n\":1},{\"n\":2}],\"more\":{\"n\":4}}"), 7);
    EXPECT_EQ(sum("{\"of\":[]}"), 0);
    EXPECT_EQ(why, "");
    sum("{\"of\":[{\"n\":1},{}]}");
    EXPECT_TRUE(why.starts_with("No key n in ")) << why;
    sum("{\"of\":[1]}");
    EXPECT_EQ(why, "Not a JSON object: 1");
    sum("{\"of\":{\"n\":1}}");
    EXPECT_TRUE(why.starts_with("Not a json array: ")) << why;
}

// RegistryFileCodec: an entry by its name, or one that is written out where it stands. What is no name is read as the entry.
TEST_F(PackRecords, AHolderIsNamedOrWrittenOut) {
    const auto sound = [&](std::string_view text) { return read(text, [](Record& r) { return r.sound("s"); }); };
    Record::Sound s = sound("{\"s\":\"music_disc.13\"}");
    EXPECT_EQ(numbers.of("sound_event").name(s.number), "minecraft:music_disc.13");
    s = sound("{\"s\":{\"sound_id\":\"x:mine\",\"range\":16}}");
    EXPECT_EQ(s.number, Numbers::kNone);
    EXPECT_EQ(s.name, "x:mine");
    EXPECT_EQ(s.range, 16.0f);
    s = sound("{\"s\":{\"sound_id\":\"mine\",\"range\":\"far\"}}");  // (a range that is none is not there)
    EXPECT_EQ(s.name, "minecraft:mine");
    EXPECT_FALSE(s.range);
    EXPECT_EQ(why, "");
    sound("{\"s\":\"x:none\"}");
    EXPECT_EQ(why, "Failed to get element x:none from registry minecraft:sound_event");
    sound("{\"s\":\"No Name\"}");
    EXPECT_EQ(why, "Not a JSON object: \"No Name\"");
    sound("{\"s\":{}}");
    EXPECT_EQ(why, "No key sound_id in {}");
    sound("{}");
    EXPECT_EQ(why, "No key s in {}");
    // Of a list each may be either.
    const auto many = [&](std::string_view text) {
        return read(text, [](Record& r) {
            std::vector<std::pair<u32, i32>> out;
            for (const Record::Both& one : r.elements("l")) {
                i32 n = 0;
                const u32 number = r.holder_of(one, "enchantment", [&](Record& its) { n = its.whole("n"); });
                out.emplace_back(number, n);
            }
            return out;
        });
    };
    const std::vector<std::pair<u32, i32>> both{{reg::enchantment::kSharpness, 0}, {Numbers::kNone, 7}};
    EXPECT_EQ(many("{\"l\":[\"sharpness\",{\"n\":7}]}"), both);
}

// JsonOps over NbtOps has no tag for a null, and passes over one in a list: each of the others stands beside its own.
TEST_F(PackRecords, ANullInAListTakesNobodysPlace) {
    const std::string types = read("{\"l\":[1,null,{\"a\":2},null,\"x\"]}", [](Record& r) {
        std::string out;
        for (const Record::Both& one : r.elements("l")) out += std::to_string(one.tag.type) + " ";
        return out;
    });
    EXPECT_EQ(types, "1 0 10 0 8 ");
}

// A map whose names are data: each name once, where it first stands and with what was last said of it, and a null is one.
TEST_F(PackRecords, AMapHasEachNameOnce) {
    using All = std::vector<std::pair<std::string, i32>>;  // (-1: a null; -2: the tag is another than the JSON)
    const auto all = [&](std::string_view text) {
        return read(text, [](Record& r) {
            All out;
            for (const auto& [name, value] : r.members("m")) {
                const bool null = yyjson_is_null(value.json);
                const i32 says = null ? -1 : yyjson_get_int(value.json);
                out.emplace_back(name, null ? (value.tag ? -2 : -1) : value.tag.as_int() == says ? says : -2);
            }
            return out;
        });
    };
    EXPECT_EQ(all("{\"m\":{\"b\":1,\"a\":2}}"), (All{{"b", 1}, {"a", 2}}));
    EXPECT_EQ(all("{\"m\":{\"b\":1,\"a\":2,\"b\":3,\"c\":null,\"d\":4}}"), (All{{"b", 3}, {"a", 2}, {"c", -1}, {"d", 4}}));
    EXPECT_EQ(all("{\"m\":{\"b\":1,\"b\":null}}"), (All{{"b", -1}}));
    EXPECT_EQ(all("{\"m\":{}}"), All{});
    all("{\"m\":[1]}");
    EXPECT_TRUE(why.starts_with("Not a JSON object: ")) << why;
}

// ...and it is gone through as often as it is long, whatever it is long: what that comes to is taken of the reading's allowance,
// ahead of it, and where there is not so much left it is not gone through at all.
TEST_F(PackRecords, ALongMapIsGoneThroughOnce) {
    constexpr u32 kMany = 200'000;
    std::string text = "{\"m\":{";
    for (u32 i = 0; i < kMany; ++i) text += (i ? ",\"" : "\"") + std::to_string(i % 150'000) + "\":" + std::to_string(i);
    text += "}}";
    Allowance& may = files.may();
    may.of(1);  // (a pack's: what the jar's own files take is counted for nobody)
    const u64 before = may.taken(Allowance::kSteps);
    read(text, [](Record& r) {
        const Record::Members all = r.members("m");
        EXPECT_EQ(all.size(), 150'000u);
        if (all.size() != 150'000) return false;
        EXPECT_EQ(yyjson_get_int(all[7].second.json), 150'007);
        EXPECT_EQ(all[7].second.tag.as_int(), 150'007);
        EXPECT_EQ(yyjson_get_int(all[149'999].second.json), 149'999);
        return true;
    });
    const u64 taken = may.taken(Allowance::kSteps) - before;
    EXPECT_GE(taken, kMany);
    EXPECT_LE(taken, 100u * kMany);
    while (may.step(Allowance::kMost[Allowance::kSteps] / 1000)) {}
    EXPECT_TRUE(read("{\"m\":{\"a\":1}}", [](Record& r) { return r.members("m").empty(); }));
    EXPECT_EQ(why, "it takes more work than is done for data packs");
}
