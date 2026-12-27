// SPDX-License-Identifier: GPL-3.0-or-later
// The lines of a function's file and the tags of functions (server/packs/functions.hpp), after CommandFunction.fromLines,
// StringTemplate and TagLoader.
#include "server/packs/functions.hpp"

#include <gtest/gtest.h>

using namespace server::packs;

namespace {

using Lines = std::vector<std::string>;

// "bad" is no command.
bool check(void*, std::string_view line, std::string& why) {
    if (!line.starts_with("bad")) return true;
    why = "Unknown or incomplete command";
    return false;
}
struct Got {
    bool ok = false;
    Function f;
    std::string why;
};
Got function(std::string_view text) {
    Got g;
    Allowance may;
    g.ok = read_function(text, {&check, nullptr}, may, g.f, g.why);
    return g;
}
std::string wrong(std::string_view text) {
    const Got g = function(text);
    return g.ok ? "" : g.why;
}

}  // namespace

TEST(PackFunctions, ItsLinesAreTrimmedAndCommentsAreNone) {
    const Got g = function("  say one  \r\n# a comment\n\n\t# another\nsay two\rsay three\n   \nsay four");
    ASSERT_TRUE(g.ok) << g.why;
    EXPECT_EQ(g.f.lines, (Lines{"say one", "say two", "say three", "say four"}));
    EXPECT_EQ(g.f.numbers, (std::vector<u32>{1, 5, 6, 8}));
    EXPECT_TRUE(function("").ok);
    EXPECT_TRUE(function("").f.lines.empty());
}

TEST(PackFunctions, ABackslashJoinsTheNextLine) {
    const Got g = function("say a \\\n   b\\\n\tc\nsay d\n# a comment \\\nsay that is one too\nsay e");
    ASSERT_TRUE(g.ok) << g.why;
    EXPECT_EQ(g.f.lines, (Lines{"say a bc", "say d", "say e"}));
    EXPECT_EQ(g.f.numbers, (std::vector<u32>{1, 4, 7}));
    EXPECT_EQ(wrong("say a\\"), "Line continuation at end of file");
    EXPECT_EQ(wrong("say a \\\n b \\\n"), "Line continuation at end of file");
}

TEST(PackFunctions, WhatIsWrongIsSaidInVanillasWords) {
    EXPECT_EQ(wrong("say a\n\nbad\n"), "Whilst parsing command on line 3: Unknown or incomplete command");
    EXPECT_EQ(wrong("/say a"),
              "Unknown or invalid command '/say a' on line 1 (did you mean 'say'? Do not use a preceding forwards slash.)");
    EXPECT_EQ(wrong("// a"), "Unknown or invalid command '// a' on line 1 (if you intended to make a comment, use '#' not '//')");
    EXPECT_EQ(wrong("say\nsay \\\n b\nbad"), "Whilst parsing command on line 4: Unknown or incomplete command");
    const std::string longest = "say " + std::string(kMostLine - 4, 'x');
    EXPECT_TRUE(function(longest).ok);
    EXPECT_EQ(wrong(longest + "x").substr(0, 41), "Command too long: 2000001 characters, con");
}

// A line that goes on for ever is not counted from its beginning with every piece of it: what a file costs is what it is long.
TEST(PackFunctions, AContinuedLineCostsWhatItIsLong) {
    std::string text;
    for (u32 i = 0; i < 100'000; ++i) text += "\u20ac";
    const auto cost = [&](u32 pieces) {
        std::string all = text;
        for (u32 i = 0; i < pieces; ++i) all += "\\\n";
        all += "x\n";
        Function f;
        std::string why;
        Allowance may;
        EXPECT_TRUE(read_function(all, {}, may, f, why)) << why;
        EXPECT_EQ(f.lines, (Lines{text + "x"}));
        return may.taken(Allowance::kSteps);
    };
    const u64 of_ten = cost(10), of_many = cost(20'000);
    EXPECT_LE(of_many - of_ten, 2u * 20'000);
    // ...and the longest there may be is counted in letters, however it was put together.
    std::string longest;
    for (u32 i = 0; i < 1000; ++i) longest += std::string(1999, 'x') + "\\\n";
    EXPECT_TRUE(function("say " + longest + std::string(996, 'x')).ok);
    EXPECT_EQ(wrong("say " + longest + std::string(997, 'x')).substr(0, 41), "Command too long: 2000001 characters, con");
}

// What is kept of lines that are nearly nothing is far more than they are.
TEST(PackFunctions, WhatIsKeptOfLinesHasAnEnd) {
    std::string text;
    for (u32 i = 0; i < 100'000; ++i) text += "$$()\n";
    Function f;
    std::string why;
    Allowance may(nullptr, {1 << 20, 1 << 20, Allowance::kMost[Allowance::kSteps]});
    EXPECT_FALSE(read_function(text, {}, may, f, why));
    EXPECT_TRUE(may.over());
    EXPECT_LE(f.lines.size() * sizeof(std::string), 1u << 20);
    EXPECT_NE(why.find("what is kept of it is more than the 1 MiB"), std::string::npos) << why;
}

TEST(PackFunctions, AMacrosLineIsKeptAndItsVariablesLookedAt) {
    const Got g = function("say a\n$say $(what) costs 5$ $(b_1)");
    ASSERT_TRUE(g.ok) << g.why;
    EXPECT_EQ(g.f.lines, (Lines{"say a", "$say $(what) costs 5$ $(b_1)"}));
    EXPECT_TRUE(g.f.macro);
    EXPECT_FALSE(function("say $(what)").f.macro);
    EXPECT_NE(wrong("$say a").find("No variables in macro"), std::string::npos);
    EXPECT_NE(wrong("$say $(a").find("Unterminated macro variable"), std::string::npos);
    EXPECT_NE(wrong("$say $(a b)").find("Invalid macro variable name 'a b'"), std::string::npos);
    EXPECT_TRUE(function("$say $()").ok);  // (a name of no letters is one)
}

// ---------------------------------------------------------------------------- tags

namespace {

Functions with(std::initializer_list<const char*> ids) {
    Functions l;
    for (const char* id : ids) l.all.push_back({id, {}, {}, false});
    return l;
}
std::vector<TagEntry> entries(std::string_view text) {
    std::vector<TagEntry> out;
    bool replaces, began;
    std::string why;
    Allowance may;
    EXPECT_TRUE(read_tag(text, may, replaces, out, began, why)) << text << ": " << why;
    return out;
}
struct Built {
    std::vector<FunctionTag> tags;
    std::vector<std::string> log;
    const FunctionTag* of(std::string_view id) const {
        for (const FunctionTag& t : tags)
            if (t.id == id) return &t;
        return nullptr;
    }
};
Built build(const TagFiles& files, Functions made) {
    Built b;
    const std::string packs[] = {"file/p"};
    Allowance may;
    build_tags(files, made, packs, may, b.log);
    b.tags = std::move(made.tags);
    EXPECT_FALSE(may.over());
    return b;
}

}  // namespace

TEST(PackFunctionTags, AFileOfOne) {
    std::vector<TagEntry> all = entries("{\"values\":[\"a\",\"#x:b\",{\"id\":\"x:c\",\"required\":false},{\"id\":\"#d\"}]}");
    ASSERT_EQ(all.size(), 4u);
    EXPECT_EQ(all[0].shown(), "minecraft:a");
    EXPECT_EQ(all[1].shown(), "#x:b");
    EXPECT_EQ(all[2].shown(), "x:c?");
    EXPECT_EQ(all[3].shown(), "#minecraft:d");
    bool replaces = false, began = false;
    std::string why;
    Allowance may;
    EXPECT_TRUE(read_tag("{\"replace\":true,\"values\":[]}", may, replaces, all, began, why));
    EXPECT_TRUE(replaces);
    for (const char* text : {"{}", "{\"values\":{}}", "{\"values\":[1]}", "{\"values\":[\"A b\"]}",
                             "{\"values\":[],\"replace\":1}", "{\"values\":[{\"required\":false}]}", "[]"}) {
        EXPECT_FALSE(read_tag(text, may, replaces, all, began, why)) << text;
        EXPECT_TRUE(began) << text;  // it is JSON: the tag is known of
    }
    EXPECT_FALSE(read_tag("{", may, replaces, all, began, why));
    EXPECT_FALSE(began);
    for (const char* text : {"", " \r\n\t", "\xEF\xBB\xBF\n"}) {  // (nothing is a document to Gson: the tag is known of)
        EXPECT_FALSE(read_tag(text, may, replaces, all, began, why)) << text;
        EXPECT_TRUE(began) << text;
    }
}

TEST(PackFunctionTags, ATagHoldsEachFunctionOnceInItsOrder) {
    const Functions l = with({"x:a", "x:b", "x:c"});
    const Built b = build({{"x:all", entries("{\"values\":[\"x:c\",\"#x:two\",\"x:c\",\"x:a\"]}")},
                           {"x:two", entries("{\"values\":[\"x:b\",\"x:a\"]}")}},
                          l);
    ASSERT_NE(b.of("x:all"), nullptr);
    EXPECT_EQ(b.of("x:all")->functions, (std::vector<u32>{2, 1, 0}));
    EXPECT_TRUE(b.log.empty());
}

TEST(PackFunctionTags, WhatIsMissingTakesTheTagWithItUnlessItMay) {
    const Functions l = with({"x:a"});
    const Built b =
        build({{"x:needs", entries("{\"values\":[\"x:a\",\"x:gone\",\"#x:none\"]}")},
               {"x:may",
                entries("{\"values\":[{\"id\":\"x:gone\",\"required\":false},\"x:a\",{\"id\":\"#x:none\",\"required\":false}]}")},
               {"x:above", entries("{\"values\":[\"#x:needs\"]}")},
               {"x:empty", {}}},
              l);
    EXPECT_EQ(b.of("x:needs"), nullptr);
    EXPECT_EQ(b.of("x:above"), nullptr);
    ASSERT_NE(b.of("x:may"), nullptr);
    EXPECT_EQ(b.of("x:may")->functions, (std::vector<u32>{0}));
    ASSERT_NE(b.of("x:empty"), nullptr);
    ASSERT_EQ(b.log.size(), 2u);
    EXPECT_NE(
        std::find(b.log.begin(), b.log.end(),
                  "Couldn't load tag x:needs as it is missing following references: x:gone (from file/p), #x:none (from file/p)"),
        b.log.end());
}

TEST(PackFunctionTags, ACircleIsBrokenWhereItMayBe) {
    const Functions l = with({"x:a", "x:b"});
    // (By their names the one that may is looked at first: what has to be is waited for all the same.)
    Built b = build({{"x:p", entries("{\"values\":[\"x:a\",{\"id\":\"#x:q\",\"required\":false}]}")},
                     {"x:q", entries("{\"values\":[\"x:b\",\"#x:p\"]}")}},
                    l);
    ASSERT_NE(b.of("x:p"), nullptr);
    ASSERT_NE(b.of("x:q"), nullptr);
    EXPECT_EQ(b.of("x:p")->functions, (std::vector<u32>{0}));
    EXPECT_EQ(b.of("x:q")->functions, (std::vector<u32>{1, 0}));
    b = build({{"x:p", entries("{\"values\":[\"#x:q\"]}")},
               {"x:q", entries("{\"values\":[\"#x:p\"]}")},
               {"x:self", entries("{\"values\":[\"#x:self\"]}")}},
              l);
    EXPECT_TRUE(b.tags.empty());
    EXPECT_EQ(b.log.size(), 3u);
}

// A tag that names another two thousand times has what that holds once, and looks at it once.
TEST(PackFunctionTags, ATagIsOpenedOnceInAnother) {
    Functions l;
    TagFiles files;
    constexpr u32 kFunctions = 20'000, kTimes = 2000;
    for (u32 i = 0; i < kFunctions; ++i) {
        const std::string n = std::to_string(i);
        l.all.push_back({"x:" + std::string(5 - n.size(), '0') + n, {}, {}, false});
        files["x:all"].push_back({l.all.back().id});
    }
    for (u32 i = 0; i < kTimes; ++i) files["x:b"].push_back({"x:all", 0, true});
    const auto built = [&](Allowance& may) {
        Built b;
        Functions made = l;
        build_tags(files, made, {}, may, b.log);
        b.tags = std::move(made.tags);
        return b;
    };
    Allowance may;
    const Built b = built(may);
    ASSERT_NE(b.of("x:b"), nullptr);
    EXPECT_EQ(b.of("x:b")->functions.size(), kFunctions);
    EXPECT_LT(may.taken(Allowance::kSteps), 100u * (kFunctions + kTimes));
    // ...and what tags hold together has an end, however few letters say it.
    for (u32 i = 0; i < 1000; ++i) files["x:c" + std::to_string(i)].push_back({"x:all", 0, true});
    Allowance little(nullptr, {0, 1 << 20, Allowance::kMost[Allowance::kSteps]});
    built(little);
    EXPECT_TRUE(little.over());
}

// Tags that name one another by the thousand: every edge is a look for a circle.
TEST(PackFunctionTags, ManyCirclesHaveAnEnd) {
    Functions l;
    TagFiles files;
    for (u32 i = 0; i < 2000; ++i)
        for (u32 k = 0; k < 40; ++k)
            files["x:" + std::to_string(i)].push_back({"x:" + std::to_string((i + k * 7 + 1) % 2000), 0, true});
    std::vector<std::string> log;
    Allowance little(nullptr, {0, 64 << 20, 5'000'000});
    build_tags(files, l, {}, little, log);
    EXPECT_TRUE(little.over());
    EXPECT_LE(little.taken(Allowance::kSteps), 5'000'000u);
}

TEST(PackFunctionTags, WhatIsKeptOfEntriesHasAnEnd) {
    std::string text = "{\"values\":[\"a\"";
    for (u32 i = 0; i < 100'000; ++i) text += ",\"a\"";
    text += "]}";
    std::vector<TagEntry> all;
    bool replaces, began;
    std::string why;
    Allowance may(nullptr, {0, 1 << 20, Allowance::kMost[Allowance::kSteps]});
    EXPECT_FALSE(read_tag(text, may, replaces, all, began, why));
    EXPECT_TRUE(may.over());
    EXPECT_LE(all.size() * sizeof(TagEntry), 1u << 20);
}
