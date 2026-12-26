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
    g.ok = read_function(text, {&check, nullptr}, g.f, g.why);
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

TEST(PackFunctions, AMacrosLineIsKeptAndItsVariablesLookedAt) {
    const Got g = function("say a\n$say $(what) costs 5$ $(b_1)");
    ASSERT_TRUE(g.ok) << g.why;
    EXPECT_EQ(g.f.lines, (Lines{"say a", "$say $(what) costs 5$ $(b_1)"}));
    EXPECT_TRUE(is_macro(g.f));
    EXPECT_FALSE(is_macro(function("say $(what)").f));
    EXPECT_NE(wrong("$say a").find("No variables in macro"), std::string::npos);
    EXPECT_NE(wrong("$say $(a").find("Unterminated macro variable"), std::string::npos);
    EXPECT_NE(wrong("$say $(a b)").find("Invalid macro variable name 'a b'"), std::string::npos);
    EXPECT_TRUE(function("$say $()").ok);  // (a name of no letters is one)
}

// ---------------------------------------------------------------------------- tags

namespace {

Library with(std::initializer_list<const char*> ids) {
    Library l;
    for (const char* id : ids) l.functions.push_back({id, {}, {}});
    return l;
}
std::vector<TagEntry> entries(std::string_view text) {
    std::vector<TagEntry> out;
    bool replaces, began;
    std::string why;
    EXPECT_TRUE(read_tag(text, replaces, out, began, why)) << text << ": " << why;
    for (TagEntry& e : out) e.pack = "file/p";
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
Built build(const TagFiles& files, const Library& library) {
    Built b;
    build_tags(files, library, b.tags, b.log);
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
    EXPECT_TRUE(read_tag("{\"replace\":true,\"values\":[]}", replaces, all, began, why));
    EXPECT_TRUE(replaces);
    for (const char* text : {"{}", "{\"values\":{}}", "{\"values\":[1]}", "{\"values\":[\"A b\"]}",
                             "{\"values\":[],\"replace\":1}", "{\"values\":[{\"required\":false}]}", "[]"}) {
        EXPECT_FALSE(read_tag(text, replaces, all, began, why)) << text;
        EXPECT_TRUE(began) << text;  // it is JSON: the tag is known of
    }
    EXPECT_FALSE(read_tag("{", replaces, all, began, why));
    EXPECT_FALSE(began);
    for (const char* text : {"", " \r\n\t", "\xEF\xBB\xBF\n"}) {  // (nothing is a document to Gson: the tag is known of)
        EXPECT_FALSE(read_tag(text, replaces, all, began, why)) << text;
        EXPECT_TRUE(began) << text;
    }
}

TEST(PackFunctionTags, ATagHoldsEachFunctionOnceInItsOrder) {
    const Library l = with({"x:a", "x:b", "x:c"});
    const Built b = build({{"x:all", entries("{\"values\":[\"x:c\",\"#x:two\",\"x:c\",\"x:a\"]}")},
                           {"x:two", entries("{\"values\":[\"x:b\",\"x:a\"]}")}},
                          l);
    ASSERT_NE(b.of("x:all"), nullptr);
    EXPECT_EQ(b.of("x:all")->functions, (std::vector<u32>{2, 1, 0}));
    EXPECT_TRUE(b.log.empty());
}

TEST(PackFunctionTags, WhatIsMissingTakesTheTagWithItUnlessItMay) {
    const Library l = with({"x:a"});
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
    const Library l = with({"x:a", "x:b"});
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
