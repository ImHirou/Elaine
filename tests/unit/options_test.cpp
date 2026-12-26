// SPDX-License-Identifier: GPL-3.0-or-later
// The options of this server's own (server/options.hpp): what is read of the file, what is refused, what is written.
#include "server/options.hpp"

#include <gtest/gtest.h>

#include <set>

namespace {

using server::OptionRow;
using server::Options;

struct Read {
    Options options;
    std::vector<std::string> unknown;
    std::string err;
    bool ok;
    explicit Read(std::string_view json) { ok = server::read_options(json, options, unknown, err); }
};

}  // namespace

TEST(Options, WhatAFileSaysIsSoAndTheRestIsAsItWas) {
    const Read r("{\"dimensions\": {\"nether\": false}}");
    ASSERT_TRUE(r.ok) << r.err;
    EXPECT_FALSE(r.options.dimensions.nether);
    EXPECT_TRUE(r.options.dimensions.end);
    EXPECT_TRUE(r.unknown.empty());
    // As people leave a file: a mark in front, comments, a comma behind the last.
    const Read by_hand("\xEF\xBB\xBF{\n  // nobody goes there\n  \"dimensions\": {\"end\": false,}, /* all */\n}");
    ASSERT_TRUE(by_hand.ok) << by_hand.err;
    EXPECT_FALSE(by_hand.options.dimensions.end);
    for (const char* nothing : {"", " \n", "{}", "{\"dimensions\": {}}"}) EXPECT_TRUE(Read(nothing).ok) << nothing;
}

TEST(Options, WhatThereIsNoOptionOfIsNamed) {
    const Read r("{\"dimensions\": {\"nehter\": false, \"end\": false}, \"moon\": {\"cheese\": true}}");
    ASSERT_TRUE(r.ok) << r.err;
    EXPECT_FALSE(r.options.dimensions.end);
    EXPECT_EQ(r.unknown, (std::vector<std::string>{"dimensions.nehter", "moon"}));
}

TEST(Options, WhatIsWrongIsRefusedAndSaysWhere) {
    const auto why = [](const char* json) {
        const Read r(json);
        EXPECT_FALSE(r.ok) << json;
        return r.err;
    };
    EXPECT_EQ(why("{\"dimensions\": {\"nether\": \"no\"}}"), "dimensions.nether is to be true or false");
    EXPECT_EQ(why("{\"dimensions\": false}"), "dimensions is to be an object: it has options of its own");
    EXPECT_EQ(why("[]"), "it is no object");
    EXPECT_NE(why("{\n\"dimensions\": {\n\"nether\": fals\n}}").find("(line 3)"), std::string::npos);
}

TEST(Options, TheCommandLineSaysOneAtATime) {
    Options o;
    std::string err;
    EXPECT_TRUE(server::set_option(o, "players.statistics", "false", err));
    EXPECT_FALSE(o.players.statistics);
    EXPECT_FALSE(server::set_option(o, "players.statistics", "perhaps", err));
    EXPECT_EQ(err, "players.statistics is to be true or false, and not 'perhaps'");
    EXPECT_FALSE(server::set_option(o, "players", "false", err));
    EXPECT_EQ(err, "there is no option players");
}

// What is written where there is no file has every option, and read again is what it was.
TEST(Options, AFileThatIsWrittenIsReadAsItWas) {
    Options o;
    o.dimensions.end = false;
    const std::string json = server::options_json(o);
    const Read r(json);
    ASSERT_TRUE(r.ok) << r.err;
    EXPECT_TRUE(r.unknown.empty());
    EXPECT_FALSE(r.options.dimensions.end);
    EXPECT_EQ(server::options_json(r.options), json);
    for (const OptionRow& row : server::option_rows())
        EXPECT_NE(json.find('"' + std::string(row.path.substr(row.path.rfind('.') + 1)) + '"'), std::string::npos) << row.path;
}

TEST(Options, EachHasAPathOfItsOwnAndThoseOfAGroupStandTogether) {
    std::set<std::string_view> paths, groups;
    std::string_view last;
    for (const OptionRow& row : server::option_rows()) {
        EXPECT_TRUE(paths.insert(row.path).second) << row.path;
        const std::string_view group = row.path.substr(0, row.path.find('.'));
        EXPECT_NE(group.size(), row.path.size()) << row.path << ": in no group";
        const bool new_group = group == last || groups.insert(group).second;
        EXPECT_TRUE(new_group) << row.path << ": away from its group";
        last = group;
    }
}
