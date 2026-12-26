// SPDX-License-Identifier: GPL-3.0-or-later
// Regular expressions as a pack's filter has them (server/packs/pattern.hpp): what java.util.regex.Pattern finds.
#include "server/packs/pattern.hpp"

#include <gtest/gtest.h>

using server::packs::Pattern;

namespace {

bool compiles(std::string_view source, std::string* why = nullptr) {
    Pattern p;
    std::string said;
    const bool ok = Pattern::compile(source, p, said);
    if (why) *why = said;
    return ok;
}
bool finds(std::string_view source, std::string_view text) {
    Pattern p;
    std::string why;
    EXPECT_TRUE(Pattern::compile(source, p, why)) << source << ": " << why;
    return p.find(text);
}
bool matches(std::string_view source, std::string_view text) {
    Pattern p;
    std::string why;
    EXPECT_TRUE(Pattern::compile(source, p, why)) << source << ": " << why;
    return p.matches(text);
}

}  // namespace

TEST(PackPattern, FindsSomewhereAndMatchesTheWhole) {
    EXPECT_TRUE(finds("stone", "loot_table/blocks/stone.json"));
    EXPECT_FALSE(finds("^stone", "loot_table/blocks/stone.json"));
    EXPECT_TRUE(finds("\\.json$", "loot_table/blocks/stone.json"));
    EXPECT_FALSE(finds("blocks$", "loot_table/blocks/stone.json"));
    EXPECT_TRUE(finds("", "anything"));
    EXPECT_FALSE(matches("stone", "stone.json"));
    EXPECT_TRUE(matches("stone.*", "stone.json"));
    EXPECT_FALSE(matches("stone\\.", "stone.json"));
}

TEST(PackPattern, GroupsAlternativesAndClasses) {
    EXPECT_TRUE(matches("(blocks|entities)/(?:stone|dirt)\\.json", "entities/dirt.json"));
    EXPECT_FALSE(matches("(blocks|entities)/(?:stone|dirt)\\.json", "chests/dirt.json"));
    EXPECT_TRUE(matches("(|a|b)c", "c"));
    EXPECT_TRUE(matches("(|a|b)c", "bc"));
    EXPECT_TRUE(matches("[a-c_]+[^a-c]", "a_cz"));
    EXPECT_FALSE(matches("[a-c_]+[^a-c]", "a_c"));
    EXPECT_TRUE(matches("[]a]+", "]a"));
    EXPECT_TRUE(matches("[a-z&&[^aeiou]]+", "xyz"));
    EXPECT_FALSE(matches("[a-z&&[^aeiou]]+", "xaz"));
    EXPECT_TRUE(matches("[a[0-9]-]+", "a-7"));
    EXPECT_TRUE(matches("\\w\\d\\s\\D", "a1 b"));
    EXPECT_TRUE(matches("\\p{Lower}\\P{Digit}", "ab"));
    EXPECT_TRUE(matches("\\Qa.b\\E+", "a.bbb"));
    EXPECT_FALSE(matches("\\Qa.b\\E+", "axb"));
    EXPECT_TRUE(matches("(?i)STONE", "stone"));
    EXPECT_FALSE(matches("(?i:S)TONE", "stone"));
    EXPECT_TRUE(matches("(?<name>a)b", "ab"));
}

TEST(PackPattern, Quantifiers) {
    EXPECT_TRUE(matches("a{2}", "aa"));
    EXPECT_FALSE(matches("a{2}", "aaa"));
    EXPECT_TRUE(matches("a{2,}", "aaaa"));
    EXPECT_TRUE(matches("(ab){1,2}c", "ababc"));
    EXPECT_FALSE(matches("(ab){1,2}c", "abababc"));
    EXPECT_TRUE(matches("a??b", "ab"));
    EXPECT_TRUE(matches("a*?b", "aaab"));
    EXPECT_TRUE(matches("a+b", "aab"));
    EXPECT_FALSE(matches("a*+ab", "aaab"));  // possessive: it gives nothing back
    EXPECT_FALSE(matches("(?>a*)ab", "aaab"));
    EXPECT_TRUE(matches("(a*)*b", "aab"));  // a round of nothing ends the loop
    EXPECT_TRUE(matches("(a*)*", ""));
    EXPECT_TRUE(matches("(a|b*)*c", "abbac"));
}

TEST(PackPattern, LooksAheadAndBehind) {
    EXPECT_TRUE(finds("^(?!recipe/).*", "loot_table/a.json"));
    EXPECT_FALSE(finds("^(?!recipe/).*", "recipe/a.json"));
    EXPECT_TRUE(finds("a(?=/b)", "a/b"));
    EXPECT_TRUE(finds("(?<=blocks/)stone", "blocks/stone"));
    EXPECT_FALSE(finds("(?<!blocks/)stone", "blocks/stone"));
    EXPECT_TRUE(finds("\\bstone\\b", "a/stone.json"));
    EXPECT_FALSE(finds("\\bstone\\b", "a/stone_b.json"));
}

TEST(PackPattern, WhatIsNoneIsRefused) {
    for (const char* wrong :
         {"(", ")", "a)", "[a", "*", "a**b(", "a{2", "a{3,2}", "\\", "[z-a]", "\\q", "(?x)a", "(?<a", "\\1", "\\p{Greek}"}) {
        std::string why;
        EXPECT_FALSE(compiles(wrong, &why)) << wrong;
        EXPECT_FALSE(why.empty()) << wrong;
    }
    EXPECT_FALSE(compiles("(((a{1000}){1000}){1000})"));
}

// One that has two to the power of the text's length ways to fail gives up: it finds nothing, and comes back.
TEST(PackPattern, OneThatNeverEndsFindsNothing) {
    EXPECT_FALSE(finds("(a|a)*(a|a)*(a|a)*b", std::string(200, 'a')));
    EXPECT_FALSE(finds("(x+x+)+y", std::string(300, 'x')));
}
