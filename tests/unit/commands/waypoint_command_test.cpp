// SPDX-License-Identifier: GPL-3.0-or-later
// What only /waypoint has of a line: a colour in hex - how it is read, what is said where it is none and where the cursor stands
// then, what a client is sent of it and offered -, and a text in a colour that is given by its value.
#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "nbt/nbt.hpp"
#include "proto/gen/current.hpp"
#include "proto/wire.hpp"
#include "server/commands/command.hpp"
#include "text/text.hpp"

using namespace server;

#include PROTO_GEN_COMMAND_DATA_HPP

namespace {

i32 nothing(cmd::Invocation&) { return 1; }

const cmd::Registry& commands() {
    static const cmd::Registry r = [] {
        cmd::Registry made;
        made.add("paint <color:hex_color>", cmd::kAll, &nothing);
        return made;
    }();
    return r;
}

// What a word is worth, or what is said and where.
std::string read(std::string_view word) {
    cmd::Parsed p;
    commands().parse("paint " + std::string(word), cmd::kAll, p);
    if (!p.run) return p.error.message.plain() + " @" + std::to_string(p.error.cursor);
    char out[12];
    std::snprintf(out, sizeof out, "%08X", static_cast<u32>(p.steps.back().value.integer));
    return out;
}

}  // namespace

// HexColorArgument.parse: "ARGB.color(red, green, blue)" of three digits - each twice - or of six.
TEST(WaypointCommand, AColourIsThreeDigitsOrSix) {
    EXPECT_EQ(read("FF0000"), "FFFF0000");
    EXPECT_EQ(read("0a4C7f"), "FF0A4C7F");
    EXPECT_EQ(read("F80"), "FFFF8800");
    EXPECT_EQ(read("000"), "FF000000");
    for (const std::string word : {"F", "FF", "FFFF", "FFFFF", "FF00000", "red4"})
        EXPECT_EQ(read(word), "Invalid hex color code '" + word + "' @" + std::to_string(6 + word.size())) << word;
}

// Integer.parseInt(CharSequence, begin, end, 16), whose exception says which of its characters is none - and which takes a sign.
TEST(WaypointCommand, WhatIsNoDigitCannotBeParsed) {
    EXPECT_EQ(read("G00"), "Could not parse command: Error at index 0 in: \"G\" @9");
    EXPECT_EQ(read("00G"), "Could not parse command: Error at index 0 in: \"G\" @9");
    EXPECT_EQ(read("00x000"), "Could not parse command: Error at index 0 in: \"x0\" @12");
    EXPECT_EQ(read("000x00"), "Could not parse command: Error at index 1 in: \"0x\" @12");
    EXPECT_EQ(read("-00"), "Could not parse command: Error at index 1 in: \"-\" @9") << "a sign alone";
    EXPECT_EQ(read("+1-1_0"), "Could not parse command: Error at index 0 in: \"_0\" @12");
    EXPECT_EQ(read("+1-1+F"), "FF01FF0F") << "\"(red & 255) << 16\": minus one is 255";
}

TEST(WaypointCommand, WhatAClientIsSentAndOffered) {
    base::ByteBuf out;
    commands().encode_tree(cmd::kAll, out);
    // Of the argument: runs, is one (4 | 2), no children, its name, its type - which has nothing to it.
    const std::string bytes(reinterpret_cast<const char*>(out.data), out.len);
    const std::string node =
        std::string("\x06\x00\x05", 3) + "color" + static_cast<char>(proto::gen::command::argument::kHexColor);
    EXPECT_NE(bytes.find(node), std::string::npos);

    const auto offered = [](std::string_view line) {
        cmd::Registry::Suggestions s;
        commands().suggest(line, cmd::kAll, nullptr, nullptr, s);
        return s.texts;
    };
    EXPECT_EQ(offered("paint "), (std::vector<std::string>{"F00", "FF0000"}));
    EXPECT_EQ(offered("paint ff"), (std::vector<std::string>{"FF0000"}));
    EXPECT_EQ(offered("paint 1"), (std::vector<std::string>{}));
}

// TextColor.fromRgb: six digits, also where the colour has a name; of a named one the name.
TEST(WaypointCommand, ATextMayHaveAnyColour) {
    const auto color = [](const text::Text& t) {
        base::ByteBuf out;
        t.encode(out);
        nbt::Doc doc;
        EXPECT_EQ(doc.parse({out.data, out.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        return std::string(doc.root().get("color").str());
    };
    EXPECT_EQ(color(text::Text::literal("a").rgb(0xFF0A4C7F)), "#0A4C7F");
    EXPECT_EQ(color(text::Text::literal("a").rgb(0xFF5555)), "#FF5555");
    EXPECT_EQ(color(text::Text::literal("a").rgb(~0u)), "#FFFFFF");
    EXPECT_EQ(color(text::Text::literal("a").rgb(1).color(text::Color::kRed)), "red");
    EXPECT_EQ(text::rgb_of(text::Color::kRed), 0xFF5555u);
    EXPECT_EQ(text::rgb_of(text::Color::kBlack), 0u);
    EXPECT_EQ(text::rgb_of(text::Color::kWhite), 0xFFFFFFu);
}
