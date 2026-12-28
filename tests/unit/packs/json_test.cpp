// SPDX-License-Identifier: GPL-3.0-or-later
// The tag that JSON comes to (server/packs/json.hpp): JsonOps.convertTo over NbtOps, the tags written out here by hand.
#include "server/packs/json.hpp"

#include <gtest/gtest.h>

#include "../nbt_bytes.hpp"
#include "nbt/snbt.hpp"

using namespace server::packs;
using namespace nbt_bytes;

namespace {

Bytes tag(std::string_view text) {
    Json json;
    std::string why;
    base::ByteBuf out;
    if (!json.parse(text, why) || !to_tag(json.root(), out, why)) return {};
    return {out.data, out.data + out.len};
}

}  // namespace

TEST(PackJson, ANumberIsTheSmallestThatHasIt) {
    EXPECT_EQ(tag("1"), root(1, {1}));
    EXPECT_EQ(tag("-128"), root(1, {0x80}));
    EXPECT_EQ(tag("128"), root(2, be16(128)));
    EXPECT_EQ(tag("-40000"), root(3, be32(static_cast<u32>(-40000))));
    EXPECT_EQ(tag("4294967296"), root(4, be64(4294967296ull)));
    EXPECT_EQ(tag("1.0"), root(1, {1}));  // BigDecimal.longValueExact has it
    EXPECT_EQ(tag("1e3"), root(2, be16(1000)));
    EXPECT_EQ(tag("0.5"), root(5, be32(0x3f000000)));
    EXPECT_EQ(tag("0.1"), root(6, be64(0x3fb999999999999aull)));
    EXPECT_EQ(tag("true"), root(1, {1}));
    EXPECT_EQ(tag("false"), root(1, {0}));
    EXPECT_EQ(tag("9223372036854775808")[0], 5);  // (two to the power of 63 is no long, and a float to the bit)
}

TEST(PackJson, ObjectsAndLists) {
    EXPECT_EQ(tag("{\"a\":\"b\",\"n\":null,\"c\":{\"d\":3}}"), root(10, compound({s("a", "b"), c("c", {b("d", 3)})})));
    EXPECT_EQ(tag("[1,2]"), root(9, list(1, {{1}, {2}})));
    EXPECT_EQ(tag("[]"), root(9, list(0, {})));
    EXPECT_EQ(tag("[{\"a\":1},{\"b\":2}]"), root(9, list(10, {compound({b("a", 1)}), compound({b("b", 2)})})));
    // Of several types each is wrapped (ListTag.write), a compound that looks like a wrapper too.
    EXPECT_EQ(tag("[1,300,\"x\"]"),
              root(9, list(10, {compound({b("", 1)}), compound({entry(2, "", be16(300))}), compound({s("", "x")})})));
    EXPECT_EQ(tag("[{\"a\":1},7]"), root(9, list(10, {compound({b("a", 1)}), compound({b("", 7)})})));
    EXPECT_EQ(tag("[{\"\":1}]"), root(9, list(10, {compound({c("", {b("", 1)})})})));
}

TEST(PackJson, WhatIsNoJsonIsRefused) {
    for (const char* wrong : {"", "{", "{a:1}", "{\"a\":1,}", "[1] 2", "// a\n1", "null", "nul", "'a'"})
        EXPECT_TRUE(tag(wrong).empty()) << wrong;
    EXPECT_TRUE(tag(std::string(600, '[') + std::string(600, ']')).empty());  // deeper than a tag
    Json json;
    std::string why;
    EXPECT_TRUE(json.parse("\xEF\xBB\xBF{\"a\":1} and more", why, true)) << why;  // pack.mcmeta: the first value alone
    EXPECT_NE(member(json.root(), "a"), nullptr);
    EXPECT_FALSE(json.parse("{\n\"a\" 1}", why));
    EXPECT_NE(why.find("line 2"), std::string::npos) << why;
}

TEST(PackJson, OfTwoMembersOfOneNameTheLastIsMeant) {
    Json json;
    std::string why;
    ASSERT_TRUE(json.parse("{\"a\":\"x\",\"a\":\"y\",\"b\":null}", why));
    EXPECT_EQ(text_of(member(json.root(), "a")), "y");
    EXPECT_EQ(member(json.root(), "b"), nullptr);
}

TEST(PackJson, AComponentGoesBackWithItsFlags) {
    const Bytes said = root(10, compound({s("text", "a \"b\""), b("bold", 1), l("extra", 8, {str("c")})}));
    nbt::Doc doc;
    ASSERT_EQ(doc.parse(said), nbt::Error::kNone);
    EXPECT_EQ(component_json(doc.root()), "{\"text\":\"a \\\"b\\\"\",\"extra\":[\"c\"],\"bold\":true}");
}

TEST(PackJson, AsGsonWritesItWithAnIndent) {
    EXPECT_EQ(indented("{\"a\":[1,-2.5,true],\"b\":{},\"c\":[],\"d\":null}"),
              "{\n  \"a\": [\n    1,\n    -2.5,\n    true\n  ],\n  \"b\": {},\n  \"c\": [],\n  \"d\": null\n}");
    EXPECT_EQ(indented("\"q\\\"\\\\ \\n\\u001b/\\u2028\\u00e9\""), "\"q\\\"\\\\ \\n\\u001b/\\u2028\u00e9\"");
}

// In whatever order it was typed.
TEST(PackJson, AComponentsFieldsStandAsItsCodecWritesThem) {
    const auto of = [](std::string_view snbt) {
        base::ByteBuf tag;
        nbt::SnbtError why;
        u32 at = 0;
        nbt::Doc doc;
        EXPECT_TRUE(nbt::read_snbt(snbt, at, tag, why)) << snbt;
        EXPECT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        return component_json(doc.root());
    };
    EXPECT_EQ(of("{bold:true,color:red,text:Made}"), "{\"text\":\"Made\",\"color\":\"red\",\"bold\":true}");
    EXPECT_EQ(of("{font:'a:b',hover_event:{action:show_text,value:{italic:0b,text:b}},extra:[{color:red,text:c}],"
                 "with:[a],translate:'x.y'}"),
              "{\"translate\":\"x.y\",\"with\":[\"a\"],\"extra\":[{\"text\":\"c\",\"color\":\"red\"}],\"hover_event\":{\"value\":"
              "{\"text\":\"b\","
              "\"italic\":false},\"action\":\"show_text\"},\"font\":\"a:b\"}");
}

// What any other codec has written - WorldGenSettings, of a world that is taken over: what is a flag has to be one, a number is
// the number it was, and all of it stands where it stood.
TEST(PackJson, ATagOfACodecGoesBackAsItStands) {
    base::ByteBuf tag;
    nbt::SnbtError why;
    u32 at = 0;
    nbt::Doc doc;
    ASSERT_TRUE(
        nbt::read_snbt("{type:'a:b',lakes:0b,text:1b,layers:[{height:4064s,block:c},{height:1}],seed:-5000000000L,"
                       "offset:0.1f,points:[[-1.0d,0.5f],[2,3]],mixed:[1,{a:2}],none:[]}",
                       at, tag, why));
    ASSERT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    const std::string json = json_of(doc.root());
    EXPECT_EQ(json,
              "{\"type\":\"a:b\",\"lakes\":false,\"text\":true,\"layers\":[{\"height\":4064,\"block\":\"c\"},{\"height\":1}],"
              "\"seed\":-5000000000,\"offset\":0.10000000149011612,\"points\":[[-1.0,0.5],[2,3]],\"mixed\":[1,{\"a\":2}],"
              "\"none\":[]}");
    Json read;
    std::string said;
    ASSERT_TRUE(read.parse("{ \"a\" : [ 1, 2.50, null ],\n\"b\": \"\\u00e9\" }", said)) << said;
    EXPECT_EQ(minified(read.root()), "{\"a\":[1,2.5,null],\"b\":\"\u00e9\"}");
    EXPECT_EQ(minified(member(read.root(), "c")), "null");
}
