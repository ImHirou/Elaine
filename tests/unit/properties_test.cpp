// SPDX-License-Identifier: GPL-3.0-or-later
// server.properties as java.util.Properties reads it (server/settings.cpp: load_properties): what vanilla has written, and what
// somebody may write by hand.
#include <gtest/gtest.h>

#include <fstream>
#include <string>

#include "server/settings.hpp"
#include "temp_dir.hpp"

namespace {

using server::Settings;

struct Properties : testing::Test {
    TempDir dir;
    std::string path = dir.path + "/server.properties", err;

    bool load(const std::string& bytes, Settings& s) {
        std::ofstream(path, std::ios::binary) << bytes;
        err.clear();
        return server::load_properties(path, s, err);
    }
    // What a value comes to be: the message of the day may be anything.
    std::string motd(const std::string& bytes) {
        Settings s;
        s.motd = "(none)";
        EXPECT_TRUE(load(bytes, s)) << err;
        return s.motd;
    }
};

}  // namespace

// A file as a server of 26.3 writes it (Properties.store: a line of comment, the time, then a key a line in no order; ':', '=',
// '#',
// '!' and '\' of a value with a backslash before them, a blank it begins with too).
TEST_F(Properties, AFileThatVanillaHasWritten) {
    Settings s;
    ASSERT_TRUE(
        load("#Minecraft server properties\n#Mon Dec 28 01:51:34 EET 2026\naccepts-transfers=false\nallow-flight=true\n"
             "difficulty=hard\ngenerate-structures=false\n"
             "generator-settings={\"biome\"\\:\"minecraft\\:desert\",\"layers\"\\:[{\"block\"\\:\"minecraft\\:sandstone\","
             "\"height\"\\:3}]}\n"
             "level-name=my world\nlevel-seed=-4\nlevel-type=minecraft\\:flat\nmotd=\\ A \\u00A7cred\\u00A7r day \\#1\\!\n"
             "resource-pack=https\\://example.org/a.zip?b\\=c\nserver-port=25570\nview-distance=12\nwhite-list=true\n",
             s))
        << err;
    EXPECT_EQ(s.generator_settings, R"({"biome":"minecraft:desert","layers":[{"block":"minecraft:sandstone","height":3}]})");
    EXPECT_EQ(s.level_type, "minecraft:flat");
    EXPECT_EQ(s.level_name, "my world");
    EXPECT_EQ(s.level_seed, "-4");
    EXPECT_EQ(s.motd,
              "A \xC2\xA7"
              "cred\xC2\xA7"
              "r day #1!");
    EXPECT_EQ(s.port, 25570);
    EXPECT_EQ(s.view_distance, 12u);
    EXPECT_TRUE(s.allow_flight && s.white_list && !s.generate_structures);
    EXPECT_EQ(s.difficulty, server::Difficulty::kHard);
}

// java.util.Properties.load: where a line ends, where a key does.
TEST_F(Properties, LinesAndKeys) {
    for (const char* bytes : {"motd=a b",
                              "motd=a b\n",
                              "motd=a b\r\n",
                              "motd=a b\rserver-port=1\r",
                              "  motd = a b  \n",
                              "motd:a b\n",
                              "motd a b\n",
                              "motd\t \f: a b\n",
                              "\n\n \t\nmotd=a b\n",
                              "# motd=c\n!motd=d\nmotd=a b\n  #motd=e\n",
                              "motd=c\nmotd=a b\n",
                              "mo\\td=c\nmotd=a b",
                              "m\\otd=a b\n",
                              "motd=a \\\n   b\n",
                              "motd=a \\\r\n\tb\n",
                              "mo\\\n  td=a b\n",
                              "motd=a b\\\n",
                              "motd=a b\\",
                              "motd\\\n=a b",
                              "motd=a b\\\n\nserver-port=2"})
        EXPECT_EQ(motd(bytes), "a b") << testing::PrintToString(bytes);
    // (A comment does not go on, and what a line goes on in is no comment.)
    EXPECT_EQ(motd("#c \\\nmotd=a\n"), "a");
    EXPECT_EQ(motd("motd=a\\\n#b\n"), "a#b");
    EXPECT_EQ(motd("motd=a\\\\\nb=c\n"), "a\\");
    EXPECT_EQ(motd("motd=a=b:c\n"), "a=b:c");
    EXPECT_EQ(motd("motd==a\n"), "=a");
    EXPECT_EQ(motd("motd\n"), "");
    EXPECT_EQ(motd("motd=\\=\\:\\#\\!\\\\\\q\\t.\n"), "=:#!\\q\t.");
    EXPECT_EQ(motd("motd\\ =a\n"), "(none)");
    EXPECT_EQ(motd("motd=\\u00e9\\uD83D\\uDE00\n"), "\xC3\xA9\xF0\x9F\x98\x80");
    // Settings.loadFromFile: one that is no UTF-8 is ISO 8859-1, all of it.
    EXPECT_EQ(motd("motd=\xC3\xA9\n"), "\xC3\xA9");
    EXPECT_EQ(motd("motd=\xC3\xA9\xE9\n"), "\xC3\x83\xC2\xA9\xC3\xA9");
    EXPECT_EQ(motd("#caf\xE9\nmotd=\xC3\xA9\n"), "\xC3\x83\xC2\xA9");
    // A line is as long as it is.
    const std::string many(100'000, 'x');
    EXPECT_EQ(motd("motd=" + many + "\n"), many);
}

// A file that is there and says what is none does not go by as if it said nothing.
TEST_F(Properties, WhatKeepsAServerFromStarting) {
    Settings s;
    EXPECT_TRUE(server::load_properties(dir.path + "/none", s, err)) << err;
    EXPECT_FALSE(server::load_properties(dir.path, s, err));
    EXPECT_NE(err.find("cannot be read"), std::string::npos) << err;
    for (const char* bytes : {"motd=\\u00g0\n", "motd=\\u12\n", "\\uzzzz=1\n"}) {
        EXPECT_FALSE(load(bytes, s)) << bytes;
        EXPECT_NE(err.find("Malformed \\uxxxx encoding"), std::string::npos) << err;
    }
    // GsonHelper.parse, in the constructor of DedicatedServerProperties: whatever the world is of, and whether there is one.
    for (const char* bytes : {"{layers", "[]", "3;minecraft\\:bedrock,2*minecraft\\:dirt;1", "null", "\"a\"", "{\"a\"\\:1,}"}) {
        EXPECT_FALSE(load("level-type=normal\ngenerator-settings=" + std::string(bytes) + "\n", s)) << bytes;
        EXPECT_NE(err.find("generator-settings is no JSON object"), std::string::npos) << err;
    }
    for (const char* bytes : {"", "{}", "{ }"}) {
        s.generator_settings = "x";
        EXPECT_TRUE(load("generator-settings=" + std::string(bytes) + "\n", s)) << bytes << ": " << err;
        EXPECT_EQ(s.generator_settings, "") << bytes;
    }
    // (Gson looks at nothing behind the first value.)
    EXPECT_TRUE(load("generator-settings={\"a\"\\: [1, 2]} x\n", s)) << err;
    EXPECT_EQ(s.generator_settings, R"({"a":[1,2]})");
}
