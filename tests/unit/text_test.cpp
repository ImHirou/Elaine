// SPDX-License-Identifier: GPL-3.0-or-later
// Text components: every spelling of a text the codec takes, the one spelling vanilla writes
// back, and what is refused. Input and expected output are NBT written out by hand. The cases
// are those of tools/vanilla/component_probe.py and a few variations of them: for the probe's
// a vanilla 26.3 server sent exactly these bytes, entry order included.
#include <gtest/gtest.h>

#include <random>
#include <string>
#include <vector>

#include "nbt/nbt.hpp"
#include "nbt_bytes.hpp"
#include "text/component.hpp"
#include "text/text.hpp"

namespace {

using namespace nbt_bytes;
using text::Result;

struct Out {
    Result result;
    Bytes tag;  // kOk: the tag written, type byte first
    bool operator==(const Out&) const = default;
};
std::ostream& operator<<(std::ostream& os, const Out& o) {
    os << (o.result == Result::kOk ? "ok" : o.result == Result::kInvalid ? "invalid" : "unsupported") << " [";
    for (const u8 byte : o.tag) os << std::hex << (byte >> 4) << (byte & 15);
    return os << "]" << std::dec;
}

Out transcode(const Bytes& in) {
    nbt::Doc doc;
    EXPECT_EQ(doc.parse(in), nbt::Error::kNone);
    base::ByteBuf out;
    const Result r = text::transcode(doc.root(), out);
    return {r, r == Result::kOk ? Bytes(out.data, out.data + out.len) : Bytes{}};
}
Out ok(const Bytes& tag) { return {Result::kOk, tag}; }
const Out kInvalid{Result::kInvalid, {}};
const Out kUnsupported{Result::kUnsupported, {}};

Bytes plain(std::string_view s) { return root(8, str(s)); }                                 // "s"
Bytes record(std::initializer_list<Bytes> entries) { return root(10, compound(entries)); }  // {...}
Bytes f(std::string_view name, float v) { return entry(5, name, be32(std::bit_cast<u32>(v))); }
Bytes d(std::string_view name, double v) { return entry(6, name, be64(std::bit_cast<u64>(v))); }
// A string as an element of a list of compounds: {"": s}.
Bytes wrapped(std::string_view v) { return compound({s("", v)}); }

// Component.getString of a text that came as bytes (what another dimension's game said, for the console's log):
// a translation is said with its arguments - TranslatableContents.decompose - strings, numbers and components.
TEST(TextComponent, ATranslationThatCameAsBytesIsSaidWithItsArguments) {
    // {translate: "commands.experience.query.points", with: [{text: "Alice"}, 5]} - a list of compounds, the
    // number wrapped as a list of mixed elements is written ({"": 5}).
    const Bytes tag = root(10, compound({s("translate", "commands.experience.query.points"),
                                         l("with", 10, {compound({s("text", "Alice")}), compound({i("", 5)})})}));
    EXPECT_EQ(text::Text::encoded(tag).plain(), "Alice has 5 experience points");
    // Arguments in an order of their own ("%2$s"), and a format that is no translation is said as it stands.
    const Bytes swapped = root(10, compound({s("translate", "%2$s then %1$s"), l("with", 8, {str("a"), str("b")})}));
    EXPECT_EQ(text::Text::encoded(swapped).plain(), "b then a");
    const Bytes short_of = root(10, compound({s("translate", "%s and %s"), l("with", 8, {str("a")})}));
    EXPECT_EQ(text::Text::encoded(short_of).plain(), "%s and %s");
}

// ...and no more than so much of it (Component.STRING_SIZE_LIMIT, FormattedText.DEFAULT_MAX_ITERATION): thirty sentences that
// each say the next one twice are a thousand million words.
TEST(TextComponent, WhatIsSaidOfATextHasAnEnd) {
    Bytes deep = compound({s("text", "ab")});
    for (u32 i = 0; i < 30; ++i) deep = compound({s("translate", "%1$s%1$s"), l("with", 10, {deep})});
    EXPECT_EQ(text::Text::encoded(root(10, deep)).plain().size(), 2 * 65'536u);  // as many pieces, of two letters each
    // ...nor does what says nothing at all go on for ever.
    deep = compound({s("text", "")});
    for (u32 i = 0; i < 60; ++i) deep = compound({s("translate", "%1$s%1$s"), l("with", 10, {deep})});
    EXPECT_EQ(text::Text::encoded(root(10, deep)).plain(), "");
    // A letter is a char: what takes two bytes is one, and nothing is cut in two.
    std::string half;
    for (u32 i = 0; i < 700'000; ++i) half += "\u00e9";
    const text::Text twice = text::Text::literal(half).append(half);
    const std::string said = twice.plain();
    EXPECT_EQ(said.size(), 2 * 1'048'576u);
    EXPECT_TRUE(said.ends_with("\u00e9"));
}

// What a server says of what only a client knows, or nobody.
TEST(TextComponent, KeysSelectorsAndFallbacksAreSaid) {
    const auto said = [](const Bytes& t) { return text::Text::encoded(root(10, t)).plain(); };
    EXPECT_EQ(said(compound({s("keybind", "key.jump")})), "key.jump");
    EXPECT_EQ(said(compound({s("selector", "@a[limit=1]"), l("extra", 8, {str("!")})})), "@a[limit=1]!");
    EXPECT_EQ(said(compound({s("translate", "no.such.key"), s("fallback", "%s, then"), l("with", 8, {str("well")})})),
              "well, then");
    EXPECT_EQ(said(compound({s("translate", "commands.seed.success"), s("fallback", "no"), l("with", 8, {str("7")})})),
              "Seed: 7");
    EXPECT_EQ(said(compound({s("translate", "%0$s"), l("with", 8, {str("a")})})), "%0$s");
    EXPECT_EQ(said(compound({s("translate", "50%% of %s%"), l("with", 8, {str("a")})})), "50%% of %s%");
}

// A count that is not known when the sentence is made (server/commands/errands.cpp: other dimensions add to it).
TEST(TextComponent, ACountIsFilledInLater) {
    text::Text t = text::Text::translatable("commands.clear.success.multiple").arg(text::Text::kSumHole).arg(text::Text::kHole);
    t.fill(2, 6);
    EXPECT_EQ(t.plain(), "Removed 6 item(s) from 2 players");
}

}  // namespace

TEST(TextComponent, PlainTextIsAString) {
    EXPECT_EQ(transcode(plain("hi")), ok(plain("hi")));
    EXPECT_EQ(transcode(plain("")), ok(plain("")));
    EXPECT_EQ(transcode(plain("\xD0\x9C\xD0\xB5\xD1\x87")), ok(plain("\xD0\x9C\xD0\xB5\xD1\x87")));
    // The same text spelled as a record, with a type, with keys the codec does not know, twice.
    EXPECT_EQ(transcode(record({s("text", "hi")})), ok(plain("hi")));
    EXPECT_EQ(transcode(record({s("type", "text"), s("text", "hi")})), ok(plain("hi")));
    EXPECT_EQ(transcode(record({s("text", "hi"), s("unknown", "x"), i("another", 5)})), ok(plain("hi")));
    EXPECT_EQ(transcode(record({s("text", "first"), s("text", "hi")})), ok(plain("hi")));
    EXPECT_EQ(transcode(record({s("text", "")})), ok(plain("")));
}

TEST(TextComponent, StyleMakesItARecordInHashMapOrder) {
    // color lands in bucket 4, text in 11.
    EXPECT_EQ(transcode(record({s("text", "hi"), s("color", "red")})), ok(record({s("color", "red"), s("text", "hi")})));
    EXPECT_EQ(transcode(record({s("color", "red"), s("text", "hi")})), ok(record({s("color", "red"), s("text", "hi")})));
    // text and bold share a bucket: text was put first. italic is two buckets on.
    EXPECT_EQ(transcode(record({b("italic", 0), b("bold", 1), s("text", "hi")})),
              ok(record({s("text", "hi"), b("bold", 1), b("italic", 0)})));
    // false is a value: the style is not empty.
    EXPECT_EQ(transcode(record({s("text", "hi"), b("italic", 0)})), ok(record({s("text", "hi"), b("italic", 0)})));
    // An empty text with a style stays a record.
    EXPECT_EQ(transcode(record({s("text", ""), b("bold", 1)})), ok(record({s("text", ""), b("bold", 1)})));
    // Every field at once: thirteen entries, so the map has grown to 32 buckets.
    const Bytes all = record({
        s("text", "t"),
        l("extra", 8, {str("e")}),
        s("color", "gold"),
        i("shadow_color", 0x80112233),
        b("bold", 1),
        b("italic", 1),
        b("underlined", 1),
        b("strikethrough", 1),
        b("obfuscated", 1),
        c("click_event", {s("action", "copy_to_clipboard"), s("value", "v")}),
        c("hover_event", {s("action", "show_text"), s("value", "h")}),
        s("insertion", "ins"),
        s("font", "minecraft:alt"),
    });
    EXPECT_EQ(transcode(all), ok(record({
                                  s("color", "gold"),                                                     // 4
                                  b("bold", 1),                                                           // 11
                                  b("italic", 1),                                                         // 13
                                  c("click_event", {s("action", "copy_to_clipboard"), s("value", "v")}),  // 19
                                  i("shadow_color", 0x80112233),                                          // 20
                                  l("extra", 8, {str("e")}),                                              // 23
                                  b("underlined", 1),                                                     // 23
                                  s("insertion", "ins"),                                                  // 26
                                  s("text", "t"),                                                         // 27
                                  b("strikethrough", 1),                                                  // 27
                                  c("hover_event", {s("action", "show_text"), s("value", "h")}),          // 28
                                  b("obfuscated", 1),                                                     // 29
                                  s("font", "minecraft:alt"),                                             // 31
                              })));
    // Twelve: still 16 buckets.
    const Bytes twelve = record({
        s("text", "t"),
        s("color", "gold"),
        i("shadow_color", 1),
        b("bold", 1),
        b("italic", 1),
        b("underlined", 1),
        b("strikethrough", 1),
        b("obfuscated", 1),
        c("click_event", {s("action", "copy_to_clipboard"), s("value", "v")}),
        c("hover_event", {s("action", "show_text"), s("value", "h")}),
        s("insertion", "ins"),
        s("font", "minecraft:alt"),
    });
    EXPECT_EQ(transcode(twelve), ok(record({
                                     c("click_event", {s("action", "copy_to_clipboard"), s("value", "v")}),  // 3
                                     s("color", "gold"),                                                     // 4
                                     i("shadow_color", 1),                                                   // 4
                                     b("underlined", 1),                                                     // 7
                                     s("insertion", "ins"),                                                  // 10
                                     s("text", "t"),                                                         // 11
                                     b("bold", 1),                                                           // 11
                                     b("strikethrough", 1),                                                  // 11
                                     c("hover_event", {s("action", "show_text"), s("value", "h")}),          // 12
                                     b("italic", 1),                                                         // 13
                                     b("obfuscated", 1),                                                     // 13
                                     s("font", "minecraft:alt"),                                             // 15
                                 })));
}

TEST(TextComponent, ListsAreTheFirstWithTheRestAsChildren) {
    EXPECT_EQ(transcode(root(9, list(8, {str("a")}))), ok(plain("a")));
    EXPECT_EQ(transcode(root(9, list(9, {list(9, {list(8, {str("a")})})}))), ok(plain("a")));
    EXPECT_EQ(transcode(root(9, list(8, {str("a"), str("b"), str("c")}))),
              ok(record({l("extra", 8, {str("b"), str("c")}), s("text", "a")})));
    // The first element keeps its own children, the others follow them.
    EXPECT_EQ(transcode(root(9, list(10, {compound({s("text", "a"), l("extra", 8, {str("x")})}), wrapped("b")}))),
              ok(record({l("extra", 8, {str("x"), str("b")}), s("text", "a")})));
    // A list in a list: the inner one is one component.
    EXPECT_EQ(
        transcode(root(9, list(9, {list(8, {str("a"), str("b")}), list(8, {str("c"), str("d")})}))),
        ok(record({l("extra", 10, {wrapped("b"), compound({l("extra", 8, {str("d")}), s("text", "c")})}), s("text", "a")})));
    // Children of mixed shape travel as compounds, the strings among them wrapped.
    EXPECT_EQ(transcode(record({s("text", "a"), l("extra", 10, {wrapped("b"), compound({s("text", "c"), b("bold", 1)})})})),
              ok(record({l("extra", 10, {wrapped("b"), compound({s("text", "c"), b("bold", 1)})}), s("text", "a")})));
    // ...and are strings when all of them are plain, however they were spelled.
    EXPECT_EQ(transcode(record({s("text", "a"), l("extra", 10, {compound({s("text", "b")}), compound({s("text", "c")})})})),
              ok(record({l("extra", 8, {str("b"), str("c")}), s("text", "a")})));
    EXPECT_EQ(transcode(root(9, list(8, {}))), kInvalid);
    EXPECT_EQ(transcode(root(9, list(3, {be32(1)}))), kInvalid);
    EXPECT_EQ(transcode(record({s("text", "a"), l("extra", 0, {})})), kInvalid);  // "List must have contents"
    EXPECT_EQ(transcode(record({s("text", "a"), s("extra", "b")})), kInvalid);
    EXPECT_EQ(transcode(record({s("text", "a"), l("extra", 8, {str("b")}), l("extra", 3, {be32(1)})})), kInvalid);
}

TEST(TextComponent, ContentsByTypeOrByTheFieldsThatAreThere) {
    EXPECT_EQ(transcode(record({s("keybind", "key.jump")})), ok(record({s("keybind", "key.jump")})));
    EXPECT_EQ(transcode(record({s("type", "keybind"), s("keybind", "key.jump")})), ok(record({s("keybind", "key.jump")})));
    EXPECT_EQ(transcode(record({s("translate", "block.minecraft.stone")})),
              ok(record({s("translate", "block.minecraft.stone")})));
    // Without a type the first that fits wins: text, then translatable, then keybind.
    EXPECT_EQ(transcode(record({s("keybind", "k"), s("translate", "t"), s("text", "x")})), ok(plain("x")));
    EXPECT_EQ(transcode(record({s("keybind", "k"), s("translate", "t"), i("text", 5)})), ok(record({s("translate", "t")})));
    EXPECT_EQ(transcode(record({s("keybind", "k"), i("translate", 5)})), ok(record({s("keybind", "k")})));
    // A translatable whose arguments cannot be read is no translatable: the keybind gets its turn.
    EXPECT_EQ(transcode(record({s("keybind", "k"), s("translate", "t"), s("with", "not a list")})),
              ok(record({s("keybind", "k")})));
    EXPECT_EQ(transcode(record({s("keybind", "k"), s("translate", "t"), l("with", 10, {compound({})})})),
              ok(record({s("keybind", "k")})));
    EXPECT_EQ(transcode(record({s("translate", "t"), s("with", "not a list")})), kInvalid);
    // With a type only that type is tried.
    EXPECT_EQ(transcode(record({s("type", "translatable"), s("text", "x")})), kInvalid);
    EXPECT_EQ(transcode(record({s("type", "text"), s("translate", "t")})), kInvalid);
    EXPECT_EQ(transcode(record({s("type", "translatable"), s("translate", "t"), s("text", "x")})),
              ok(record({s("translate", "t")})));
    EXPECT_EQ(transcode(record({s("type", "nope"), s("text", "x")})), kInvalid);
    EXPECT_EQ(transcode(record({i("type", 1), s("text", "x")})), kInvalid);
    EXPECT_EQ(transcode(record({})), kInvalid);
    EXPECT_EQ(transcode(record({b("bold", 1)})), kInvalid);
    EXPECT_EQ(transcode(record({s("", "x")})), kInvalid);  // a wrapper is only one inside a list
}

TEST(TextComponent, TranslatableArguments) {
    // Numbers and strings as they are, components as components; one that is plain text is a string again.
    const Bytes in = record({
        s("fallback", "fb"),
        s("translate", "key"),
        l("with", 10,
          {wrapped("s"), compound({i("", 7)}), compound({f("", 2.5f)}), compound({s("text", "x"), b("bold", 1)}),
           compound({l("", 8, {str("y")})}), compound({s("text", "z")})}),
    });
    EXPECT_EQ(transcode(in), ok(record({
                                 l("with", 10,
                                   {wrapped("s"), compound({i("", 7)}), compound({f("", 2.5f)}),
                                    compound({s("text", "x"), b("bold", 1)}), wrapped("y"), wrapped("z")}),
                                 s("fallback", "fb"),
                                 s("translate", "key"),
                             })));
    // All of one type: a list of that type; an array is a list of its numbers.
    EXPECT_EQ(transcode(record({s("translate", "k"), l("with", 3, {be32(1), be32(2)})})),
              ok(record({l("with", 3, {be32(1), be32(2)}), s("translate", "k")})));
    EXPECT_EQ(transcode(record({s("translate", "k"), entry(11, "with", be32(2) + be32(1) + be32(2))})),
              ok(record({l("with", 3, {be32(1), be32(2)}), s("translate", "k")})));
    EXPECT_EQ(transcode(record({s("translate", "k"), entry(7, "with", be32(2) + Bytes{1, 2})})),
              ok(record({l("with", 1, {{1}, {2}}), s("translate", "k")})));
    EXPECT_EQ(transcode(record({s("translate", "k"), l("with", 8, {str("a"), str("b")})})),
              ok(record({l("with", 8, {str("a"), str("b")}), s("translate", "k")})));
    EXPECT_EQ(transcode(record({s("translate", "k"), l("with", 10, {compound({s("text", "a"), b("bold", 0)})})})),
              ok(record({l("with", 10, {compound({s("text", "a"), b("bold", 0)})}), s("translate", "k")})));
    // No arguments: no "with".
    EXPECT_EQ(transcode(record({s("translate", "k"), l("with", 0, {})})), ok(record({s("translate", "k")})));
    EXPECT_EQ(transcode(record({s("translate", "k"), entry(12, "with", be32(0))})), ok(record({s("translate", "k")})));
    // A fallback that is no string is no fallback (lenientOptionalFieldOf).
    EXPECT_EQ(transcode(record({s("translate", "k"), i("fallback", 5)})), ok(record({s("translate", "k")})));
    // An array is not an argument, and neither is a component that is none.
    EXPECT_EQ(transcode(record({s("translate", "k"), l("with", 11, {be32(0)})})), kInvalid);
    EXPECT_EQ(transcode(record({s("translate", "k"), l("with", 10, {compound({i("x", 1)})})})), kInvalid);
    // Style and children go with it.
    EXPECT_EQ(transcode(record({s("translate", "k"), s("color", "aqua"), l("extra", 8, {str("e")})})),
              ok(record({s("color", "aqua"), l("extra", 8, {str("e")}), s("translate", "k")})));
}

TEST(TextComponent, Colours) {
    const auto colour = [](std::string_view in) { return transcode(record({s("text", "t"), s("color", in)})); };
    const auto kept = [](std::string_view out) { return ok(record({s("color", out), s("text", "t")})); };
    for (const char* name : {"black", "dark_blue", "dark_green", "dark_aqua", "dark_red", "dark_purple", "gold", "gray",
                             "dark_gray", "blue", "green", "aqua", "red", "light_purple", "yellow", "white"})
        EXPECT_EQ(colour(name), kept(name)) << name;
    EXPECT_EQ(colour("#FF5555"), kept("#FF5555"));  // not turned into "red"
    EXPECT_EQ(colour("#ff5555"), kept("#FF5555"));
    EXPECT_EQ(colour("#f"), kept("#00000F"));
    EXPECT_EQ(colour("#000000000abc"), kept("#000ABC"));
    EXPECT_EQ(colour("#+ff"), kept("#0000FF"));  // Integer.parseInt takes a sign
    EXPECT_EQ(colour("#-0"), kept("#000000"));
    EXPECT_EQ(colour("#FFFFFF"), kept("#FFFFFF"));
    EXPECT_EQ(colour("#1000000"), kInvalid);
    EXPECT_EQ(colour("#-1"), kInvalid);
    EXPECT_EQ(colour("#"), kInvalid);
    EXPECT_EQ(colour("#+"), kInvalid);
    EXPECT_EQ(colour("#12345G"), kInvalid);
    EXPECT_EQ(colour("#FFFFFFFFFFFFFFFFFFFF"), kInvalid);
    EXPECT_EQ(colour(""), kInvalid);
    EXPECT_EQ(colour("Red"), kInvalid);
    EXPECT_EQ(colour("reset"), kInvalid);
    EXPECT_EQ(colour("#\xEF\xBC\x91"), kUnsupported);  // a full-width digit one: Character.digit knows it
    EXPECT_EQ(transcode(record({s("text", "t"), i("color", 0xFF5555)})), kInvalid);
}

TEST(TextComponent, FlagsAndShadowColour) {
    const auto flag = [](const Bytes& in) { return transcode(record({s("text", "t"), in})); };
    const auto kept = [](u8 v) { return ok(record({s("text", "t"), b("bold", v)})); };
    // Codec.BOOL of a tag: any number, true unless it is zero.
    EXPECT_EQ(flag(b("bold", 1)), kept(1));
    EXPECT_EQ(flag(b("bold", 0)), kept(0));
    EXPECT_EQ(flag(b("bold", 0x80)), kept(1));
    EXPECT_EQ(flag(i("bold", 256)), kept(1));
    EXPECT_EQ(flag(entry(4, "bold", be64(0x100000000ull))), kept(1));
    EXPECT_EQ(flag(f("bold", 0.25f)), kept(1));
    EXPECT_EQ(flag(f("bold", -0.0f)), kept(0));
    EXPECT_EQ(flag(d("bold", 0.0)), kept(0));
    EXPECT_EQ(flag(entry(5, "bold", be32(0x7FC00000))), kept(1));  // NaN is not zero
    EXPECT_EQ(flag(s("bold", "true")), kInvalid);
    EXPECT_EQ(flag(l("bold", 1, {{1}})), kInvalid);

    const auto shadow = [](const Bytes& in) { return transcode(record({s("text", "t"), in})); };
    const auto shade = [](u32 v) { return ok(record({i("shadow_color", v), s("text", "t")})); };
    EXPECT_EQ(shadow(i("shadow_color", 0xFF000000)), shade(0xFF000000));
    EXPECT_EQ(shadow(b("shadow_color", 0xFF)), shade(0xFFFFFFFF));  // Number.intValue
    EXPECT_EQ(shadow(entry(4, "shadow_color", be64(0x100000002ull))), shade(2));
    EXPECT_EQ(shadow(f("shadow_color", 2.9f)), shade(2));
    EXPECT_EQ(shadow(d("shadow_color", -1e300)), shade(0x80000000));
    EXPECT_EQ(shadow(s("shadow_color", "#FFFFFF")), kInvalid);
    // Four floats: red, green, blue, and how opaque (ARGB.colorFromFloat(w, x, y, z)).
    const Bytes nought = be32(0), half = be32(0x3F00'0000), one = be32(0x3F80'0000);
    EXPECT_EQ(shadow(l("shadow_color", 5, {nought, half, one, half})), shade(0x7F007FFF));
    EXPECT_EQ(shadow(l("shadow_color", 5, {half, half, half})), kInvalid);
    EXPECT_EQ(shadow(l("shadow_color", 5, {half, half, half, half, half})), kInvalid);
}

TEST(TextComponent, InsertionAndFont) {
    EXPECT_EQ(transcode(record({s("text", "t"), s("insertion", "typed")})),
              ok(record({s("insertion", "typed"), s("text", "t")})));
    EXPECT_EQ(transcode(record({s("text", "t"), i("insertion", 1)})), kInvalid);
    // An Identifier: written back in full.
    EXPECT_EQ(transcode(record({s("text", "t"), s("font", "uniform")})),
              ok(record({s("text", "t"), s("font", "minecraft:uniform")})));
    EXPECT_EQ(transcode(record({s("text", "t"), s("font", "my:fonts/big")})),
              ok(record({s("text", "t"), s("font", "my:fonts/big")})));
    EXPECT_EQ(transcode(record({s("text", "t"), s("font", "Uniform")})), kInvalid);
    EXPECT_EQ(transcode(record({s("text", "t"), b("font", 1)})), kInvalid);
}

TEST(TextComponent, ClickEvents) {
    const auto click = [](std::initializer_list<Bytes> event) {
        return transcode(record({s("text", "t"), c("click_event", event)}));
    };
    const auto kept = [](std::initializer_list<Bytes> event) { return ok(record({c("click_event", event), s("text", "t")})); };
    EXPECT_EQ(click({s("url", "https://example.com/a-b_c/d.html?x=1&y=%20#top"), s("action", "open_url")}),
              kept({s("action", "open_url"), s("url", "https://example.com/a-b_c/d.html?x=1&y=%20#top")}));
    EXPECT_EQ(click({s("action", "open_url"), s("url", "HTTP://127.0.0.1:8080")}),
              kept({s("action", "open_url"), s("url", "HTTP://127.0.0.1:8080")}));
    EXPECT_EQ(click({s("action", "run_command"), s("command", "/say hi")}),
              kept({s("action", "run_command"), s("command", "/say hi")}));
    EXPECT_EQ(click({s("action", "suggest_command"), s("command", "")}),
              kept({s("action", "suggest_command"), s("command", "")}));
    EXPECT_EQ(click({s("action", "copy_to_clipboard"), s("value", "\xC2\xA7x")}),
              kept({s("action", "copy_to_clipboard"), s("value", "\xC2\xA7x")}));
    EXPECT_EQ(click({s("action", "change_page"), i("page", 3)}), kept({s("action", "change_page"), i("page", 3)}));
    EXPECT_EQ(click({s("action", "change_page"), f("page", 2.9f)}), kept({s("action", "change_page"), i("page", 2)}));
    EXPECT_EQ(click({s("action", "change_page"), i("page", 3), s("url", "ignored")}),
              kept({s("action", "change_page"), i("page", 3)}));
    // Wrong for vanilla.
    EXPECT_EQ(click({s("action", "change_page"), i("page", 0)}), kInvalid);
    EXPECT_EQ(click({s("action", "change_page"), s("page", "1")}), kInvalid);
    EXPECT_EQ(click({s("action", "run_command"), s("command",
                                                   "a\xC2\xA7"
                                                   "b")}),
              kInvalid);  // a section sign
    EXPECT_EQ(click({s("action", "run_command"), s("command", "a\x7F")}), kInvalid);
    EXPECT_EQ(click({s("action", "run_command"), s("command", "a\nb")}), kInvalid);
    EXPECT_EQ(click({s("action", "run_command")}), kInvalid);
    EXPECT_EQ(click({s("action", "open_url"), i("url", 1)}), kInvalid);
    EXPECT_EQ(click({s("action", "open_file"), s("path", "/etc/passwd")}), kInvalid);  // not from a server
    EXPECT_EQ(click({s("action", "explode")}), kInvalid);
    EXPECT_EQ(click({s("url", "https://example.com")}), kInvalid);
    EXPECT_EQ(transcode(record({s("text", "t"), s("click_event", "open_url")})), kInvalid);
    // Not this server's to say.
    EXPECT_EQ(click({s("action", "open_url"), s("url", "https://example.com/a b")}), kUnsupported);
    EXPECT_EQ(click({s("action", "open_url"), s("url", "https://[::1]/")}), kUnsupported);
    EXPECT_EQ(click({s("action", "open_url"), s("url", "https://example.com/%zz")}), kUnsupported);
    EXPECT_EQ(click({s("action", "open_url"), s("url", "https://example.com/#a#b")}), kUnsupported);
    EXPECT_EQ(click({s("action", "open_url"), s("url", "ftp://example.com")}), kInvalid);  // "Unsupported protocol"
    EXPECT_EQ(click({s("action", "open_url"), s("url", "example.com")}), kInvalid);        // "Missing protocol"
    EXPECT_EQ(click({s("action", "open_url"), s("url", "HTTP:x")}), kUnsupported);
    EXPECT_EQ(click({s("action", "open_url"), s("url", "https://")}), kUnsupported);
}

// ClickEvent.ShowDialog: "dialog", a Holder<Dialog> - one of the registry by its name, or one written out (item/dialog.hpp).
// ClickEvent.Custom: "id", an identifier, and "payload", any tag there is, which is passed on. In the order of a HashMap: a
// dialog and a payload before the action, an id behind it.
TEST(TextComponent, ClicksThatOpenADialogOrTellTheServer) {
    const auto click = [](std::initializer_list<Bytes> event) {
        return transcode(record({s("text", "t"), c("click_event", event)}));
    };
    const auto kept = [](std::initializer_list<Bytes> event) { return ok(record({c("click_event", event), s("text", "t")})); };
    EXPECT_EQ(click({s("action", "show_dialog"), s("dialog", "server_links")}),
              kept({s("dialog", "minecraft:server_links"), s("action", "show_dialog")}));
    EXPECT_EQ(click({s("action", "show_dialog"), c("dialog", {s("type", "notice"), s("title", "Hi"), b("pause", 1)})}),
              kept({c("dialog", {s("title", "Hi"), s("type", "minecraft:notice")}), s("action", "show_dialog")}));
    EXPECT_EQ(click({s("action", "show_dialog"), s("dialog", "minecraft:x")}), kInvalid);
    EXPECT_EQ(click({s("action", "show_dialog"), c("dialog", {s("type", "notice")})}), kInvalid);
    EXPECT_EQ(click({s("action", "show_dialog")}), kInvalid);
    EXPECT_EQ(click({s("action", "custom"), s("id", "b")}), kept({s("action", "custom"), s("id", "minecraft:b")}));
    EXPECT_EQ(click({s("action", "custom"), s("id", "a:b"), l("payload", 3, {be32(1), be32(2)})}),
              kept({l("payload", 3, {be32(1), be32(2)}), s("action", "custom"), s("id", "a:b")}));
    // Sixty-five thousand letters are a string, and with "minecraft:" before them they are none: it is written as nothing
    // (NbtIo.StringFallbackDataOutput). A font is a name of the same kind.
    const std::string most(65535 - 10, 'a'), more(65535 - 9, 'a');
    EXPECT_EQ(click({s("action", "custom"), s("id", most)}), kept({s("action", "custom"), s("id", "minecraft:" + most)}));
    EXPECT_EQ(click({s("action", "custom"), s("id", more)}), kept({s("action", "custom"), s("id", "")}));
    EXPECT_EQ(transcode(record({s("text", "t"), s("font", most)})), ok(record({s("text", "t"), s("font", "minecraft:" + most)})));
    EXPECT_EQ(transcode(record({s("text", "t"), s("font", more)})), ok(record({s("text", "t"), s("font", "")})));
    EXPECT_EQ(click({s("action", "custom"), s("id", "A")}), kInvalid);
    EXPECT_EQ(click({s("action", "custom"), i("payload", 1)}), kInvalid);
}

TEST(TextComponent, HoverEvents) {
    const auto hover = [](std::initializer_list<Bytes> event) {
        return transcode(record({s("text", "t"), c("hover_event", event)}));
    };
    const auto kept = [](std::initializer_list<Bytes> event) { return ok(record({s("text", "t"), c("hover_event", event)})); };
    EXPECT_EQ(hover({s("value", "tip"), s("action", "show_text")}), kept({s("action", "show_text"), s("value", "tip")}));
    EXPECT_EQ(hover({s("action", "show_text"), c("value", {s("text", "tip")})}),
              kept({s("action", "show_text"), s("value", "tip")}));
    EXPECT_EQ(hover({s("action", "show_text"), c("value", {s("text", "tip"), s("color", "green")})}),
              kept({s("action", "show_text"), c("value", {s("color", "green"), s("text", "tip")})}));
    EXPECT_EQ(hover({s("action", "show_text"), l("value", 8, {str("a"), str("b")})}),
              kept({s("action", "show_text"), c("value", {l("extra", 8, {str("b")}), s("text", "a")})}));
    EXPECT_EQ(hover({s("action", "show_text")}), kInvalid);
    EXPECT_EQ(hover({s("action", "show_text"), i("value", 1)}), kInvalid);
    EXPECT_EQ(hover({s("action", "show_nothing"), s("value", "x")}), kInvalid);
    EXPECT_EQ(hover({s("value", "x")}), kInvalid);

    // show_item: ItemStackTemplate - an item, how many (not written for one), no components.
    EXPECT_EQ(hover({s("id", "stone"), s("action", "show_item")}), kept({s("action", "show_item"), s("id", "minecraft:stone")}));
    EXPECT_EQ(hover({s("action", "show_item"), s("id", "minecraft:stone"), i("count", 1), c("components", {})}),
              kept({s("action", "show_item"), s("id", "minecraft:stone")}));
    EXPECT_EQ(hover({s("action", "show_item"), s("id", "minecraft:stone"), b("count", 64)}),
              kept({i("count", 64), s("action", "show_item"), s("id", "minecraft:stone")}));
    EXPECT_EQ(hover({s("action", "show_item")}), kInvalid);
    EXPECT_EQ(hover({s("action", "show_item"), s("id", "minecraft:stone"), i("count", 0)}), kInvalid);
    EXPECT_EQ(hover({s("action", "show_item"), s("id", "minecraft:stone"), i("count", 100)}), kInvalid);
    EXPECT_EQ(hover({s("action", "show_item"), s("id", "not an id")}), kInvalid);
    EXPECT_EQ(hover({s("action", "show_item"), s("id", "minecraft:nonsense")}), kInvalid);
    EXPECT_EQ(hover({s("action", "show_item"), s("id", "minecraft:air")}), kInvalid);
    // ...or with them: read by the item layer (DataComponentPatch.CODEC), written first - the
    // bucket of "components" in the event's HashMap - and each compound in that order within.
    EXPECT_EQ(hover({s("action", "show_item"), s("id", "minecraft:stone"), c("components", {i("damage", 1)})}),
              kept({c("components", {i("minecraft:damage", 1)}), s("action", "show_item"), s("id", "minecraft:stone")}));
    EXPECT_EQ(hover({s("action", "show_item"), s("id", "minecraft:stone"),
                     c("components", {s("minecraft:custom_name", "n"), c("!minecraft:lore", {}), b("minecraft:damage", 3)})}),
              kept({c("components", {i("minecraft:damage", 3), s("minecraft:custom_name", "n"), c("!minecraft:lore", {})}),
                    s("action", "show_item"), s("id", "minecraft:stone")}));
    EXPECT_EQ(hover({s("action", "show_item"), s("id", "minecraft:stone"), c("components", {i("minecraft:damage", -1)})}),
              kInvalid);
    EXPECT_EQ(hover({s("action", "show_item"), s("id", "minecraft:stone"), c("components", {i("minecraft:nonsense", 1)})}),
              kInvalid);
    // (A test of a component in what can be broken: no part of any component that is read.)
    EXPECT_EQ(hover({s("action", "show_item"), s("id", "minecraft:stone"),
                     c("components", {c("minecraft:can_break", {c("predicates", {c("minecraft:damage", {})})})})}),
              kUnsupported);

    // show_entity: the type, the UUID as four ints (however it was spelled), a name if there is one.
    const Bytes uuid = entry(11, "uuid", be32(4) + be32(0x01234567) + be32(0x89abcdef) + be32(0xfedcba98) + be32(0x76543210));
    EXPECT_EQ(hover({uuid, s("action", "show_entity"), s("id", "pig")}),
              kept({s("action", "show_entity"), s("id", "minecraft:pig"), uuid}));
    EXPECT_EQ(hover({s("action", "show_entity"), s("id", "minecraft:pig"), s("uuid", "01234567-89AB-cdef-fedc-ba9876543210")}),
              kept({s("action", "show_entity"), s("id", "minecraft:pig"), uuid}));
    EXPECT_EQ(hover({s("action", "show_entity"), s("id", "minecraft:pig"),
                     l("uuid", 3, {be32(0x01234567), be32(0x89abcdef), be32(0xfedcba98), be32(0x76543210)})}),
              kept({s("action", "show_entity"), s("id", "minecraft:pig"), uuid}));
    EXPECT_EQ(hover({s("action", "show_entity"), s("id", "minecraft:pig"), uuid, c("name", {s("text", "Pinky"), b("bold", 1)})}),
              kept({c("name", {s("text", "Pinky"), b("bold", 1)}), s("action", "show_entity"), s("id", "minecraft:pig"), uuid}));
    EXPECT_EQ(hover({s("action", "show_entity"), s("id", "minecraft:pig"), uuid, s("name", "Pinky")}),
              kept({s("name", "Pinky"), s("action", "show_entity"), s("id", "minecraft:pig"), uuid}));
    EXPECT_EQ(hover({s("action", "show_entity"), s("id", "minecraft:pig")}), kInvalid);  // no UUID
    EXPECT_EQ(hover({s("action", "show_entity"), uuid}), kInvalid);
    EXPECT_EQ(
        hover({s("action", "show_entity"), s("id", "minecraft:pig"), entry(11, "uuid", be32(3) + be32(1) + be32(2) + be32(3))}),
        kInvalid);
    EXPECT_EQ(hover({s("action", "show_entity"), s("id", "minecraft:pig"), uuid, i("name", 5)}), kInvalid);
    EXPECT_EQ(hover({s("action", "show_entity"), s("id", "minecraft:nonsense"), uuid}), kInvalid);
    EXPECT_EQ(hover({s("action", "show_entity"), s("id", "minecraft:pig"), s("uuid", "1-2-3-4-5")}), kUnsupported);
    for (const char* none :
         {"1-2-3-4", "1-2-3-4-5-6", "1-2-3-4-z", "01234567-89AB-cdef-fedc-ba98765432100"})  // UUID.fromString throws
        EXPECT_EQ(hover({s("action", "show_entity"), s("id", "minecraft:pig"), s("uuid", none)}), kInvalid) << none;
}

// ScoreContents: whose score, of which objective. It is kept as it is written; resolved, something else stands in its place, with
// the style over it that it had, and what stood behind it behind it.
TEST(TextComponent, AScoreIsKeptAndIsResolved) {
    const Bytes score = c("score", {s("name", "x"), s("objective", "y")});
    EXPECT_EQ(transcode(record({score})), ok(record({score})));
    EXPECT_EQ(transcode(record({s("type", "score"), c("score", {s("objective", "y"), s("name", "x")})})), ok(record({score})));
    EXPECT_EQ(transcode(record({c("score", {s("name", "x")})})), kInvalid);
    EXPECT_EQ(transcode(record({c("score", {i("name", 1), s("objective", "y")})})), kInvalid);
    EXPECT_EQ(transcode(record({s("text", "a"), score})), ok(plain("a")));  // the first of its contents that can be read

    std::vector<std::string> asked;
    const auto resolved = [&](const Bytes& tag, const Bytes& is) {
        nbt::Doc doc;
        EXPECT_EQ(doc.parse(tag, nbt::Form::kNameless), nbt::Error::kNone);
        base::ByteBuf out;
        const text::Result r = text::resolve(
            doc.root(),
            [&](const text::Hole& hole, base::ByteBuf& to) {
                asked.push_back(hole.of + "/" + hole.objective);
                to.append(is.data(), is.size());
            },
            out);
        EXPECT_EQ(r, text::Result::kOk);
        return Bytes(out.data, out.data + out.len);
    };
    EXPECT_EQ(resolved(record({score}), plain("7")), plain("7"));
    EXPECT_EQ(asked, (std::vector<std::string>{"x/y"}));
    // Its own style is laid over that of what is shown (a styled format), and its children come behind it.
    const Bytes red = record({s("text", "7"), s("color", "red")});
    EXPECT_EQ(resolved(record({score, b("bold", 1)}), red),
              resolved(record({s("text", "7"), s("color", "red"), b("bold", 1)}), {}));
    EXPECT_EQ(resolved(record({score, s("color", "blue")}), red), resolved(record({s("text", "7"), s("color", "blue")}), {}));
    EXPECT_EQ(resolved(record({score, l("extra", 8, {str("!")})}), plain("7")),
              resolved(record({s("text", "7"), l("extra", 8, {str("!")})}), {}));
    // One in an argument, in a child, under the mouse: each; one that a format brings is left alone.
    asked.clear();
    const Bytes inner = compound({score});
    const Bytes three = record({s("translate", "k"), l("with", 10, {inner}), l("extra", 10, {inner}),
                                c("hover_event", {s("action", "show_text"), entry(10, "value", inner)})});
    EXPECT_EQ(ok(resolved(three, record({score}))), transcode(three));
    EXPECT_EQ(asked.size(), 3u);
    EXPECT_TRUE(text::needs_resolving(record({score})));
    EXPECT_FALSE(text::needs_resolving(record({s("text", "sco"), s("color", "red")})));
}

// SelectorContents and NbtContents: kept as they are written - each field as its codec has it, in the order of the map -, and
// none where the string is no selector, no path, no place, whole.
TEST(TextComponent, WhomItNamesAndWhatTheyHaveIsKept) {
    const auto same = [](const Bytes& tag) { EXPECT_EQ(transcode(tag), ok(tag)); };
    same(record({s("selector", "@a[limit=2]")}));
    same(record({s("selector", "Steve")}));
    EXPECT_EQ(transcode(record({s("type", "selector"), s("selector", "@a")})), ok(record({s("selector", "@a")})));
    EXPECT_EQ(transcode(record({s("separator", ";"), s("selector", "@a"), b("bold", 1)})),
              ok(record({s("selector", "@a"), b("bold", 1), s("separator", ";")})));
    for (const char* wrong : {"@x", "@a[", "@a b", "@a[foo=1]", ""})
        EXPECT_EQ(transcode(record({s("selector", wrong)})), kInvalid) << wrong;
    // optionalFieldOf: a separator that is no text is an error of the whole - but in "nbt", where it is lenient.
    EXPECT_EQ(transcode(record({s("selector", "@a"), i("separator", 1)})), kInvalid);
    same(record({s("nbt", "a.b[0]"), s("storage", "foo:bar")}));
    EXPECT_EQ(transcode(record({s("nbt", "a"), s("storage", "bar")})),
              ok(record({s("nbt", "a"), s("storage", "minecraft:bar")})));
    EXPECT_EQ(transcode(record({s("nbt", "a"), s("storage", "a:b"), i("separator", 1), b("interpret", 0), b("plain", 0)})),
              ok(record({s("nbt", "a"), s("storage", "a:b")})));
    EXPECT_EQ(transcode(record({s("entity", "@s"), s("nbt", "a"), b("interpret", 1), s("separator", "x")})),
              ok(record({s("nbt", "a"), b("interpret", 1), s("separator", "x"), s("entity", "@s")})));
    EXPECT_EQ(transcode(record({s("block", "~ ~1 ~"), s("nbt", "a"), b("plain", 1)})),
              ok(record({s("nbt", "a"), b("plain", 1), s("block", "~ ~1 ~")})));
    // "'interpret' and 'plain' flags can't be both on"
    EXPECT_EQ(transcode(record({s("nbt", "a"), s("storage", "a:b"), b("interpret", 1), b("plain", 1)})), kInvalid);
    // Of whose data: the first that can be read - an entity, a block, a storage -, or the one that "source" names and no other.
    EXPECT_EQ(transcode(record({s("nbt", "a"), s("storage", "a:b"), s("entity", "@s")})),
              ok(record({s("nbt", "a"), s("entity", "@s")})));
    EXPECT_EQ(transcode(record({s("nbt", "a"), s("storage", "a:b"), s("entity", "@x")})),
              ok(record({s("nbt", "a"), s("storage", "a:b")})));
    EXPECT_EQ(transcode(record({s("nbt", "a"), s("source", "storage"), s("storage", "a:b"), s("entity", "@s")})),
              ok(record({s("nbt", "a"), s("storage", "a:b")})));
    EXPECT_EQ(transcode(record({s("nbt", "a"), s("source", "block"), s("storage", "a:b")})), kInvalid);
    EXPECT_EQ(transcode(record({s("nbt", "a")})), kInvalid);
    EXPECT_EQ(transcode(record({s("nbt", "a..b"), s("storage", "a:b")})), kInvalid);
    EXPECT_EQ(transcode(record({s("nbt", "a b"), s("storage", "a:b")})), kInvalid);
    EXPECT_EQ(transcode(record({s("nbt", "a"), s("block", "1 2")})), kInvalid);
    EXPECT_EQ(transcode(record({s("nbt", "a"), s("storage", "A:b")})), kInvalid);
}

// ...and where a text is resolved something else stands there: what is asked for is what the text says of it, a separator
// resolved before it is handed over.
TEST(TextComponent, WhomItNamesAndWhatTheyHaveIsFilledIn) {
    std::vector<text::Hole> asked;
    const auto resolved = [&](const Bytes& tag, const Bytes& is) {
        nbt::Doc doc;
        EXPECT_EQ(doc.parse(tag, nbt::Form::kNameless), nbt::Error::kNone);
        base::ByteBuf out;
        const text::Result r = text::resolve(
            doc.root(),
            [&](const text::Hole& hole, base::ByteBuf& to) {
                asked.push_back(hole);
                to.append(is.data(), is.size());
            },
            out);
        EXPECT_EQ(r, text::Result::kOk);
        return Bytes(out.data, out.data + out.len);
    };
    // A list is its first with the others behind it, and the style of what stood there is laid over the whole.
    const Bytes two = root(9, list(8, {str("a"), str("b")}));
    EXPECT_EQ(resolved(record({s("selector", "@a"), s("separator", "/"), s("color", "red")}), two),
              record({s("color", "red"), l("extra", 8, {str("b")}), s("text", "a")}));
    ASSERT_EQ(asked.size(), 1u);
    EXPECT_EQ(asked[0].kind, text::Hole::kSelector);
    EXPECT_EQ(asked[0].of, "@a");
    EXPECT_EQ(asked[0].separator, plain("/"));
    asked.clear();
    EXPECT_EQ(resolved(record({s("nbt", "x[]"), s("block", "1 2 3"), b("interpret", 1),
                               entry(10, "separator", compound({c("score", {s("name", "n"), s("objective", "o")})}))}),
                       plain("s")),
              plain("s"));
    ASSERT_EQ(asked.size(), 2u);  // (the score in the separator, first)
    EXPECT_EQ(asked[0].kind, text::Hole::kScore);
    EXPECT_EQ(asked[1].kind, text::Hole::kData);
    EXPECT_EQ(asked[1].source, text::Hole::kBlock);
    EXPECT_EQ(asked[1].of, "x[]");
    EXPECT_EQ(asked[1].where, "1 2 3");
    EXPECT_TRUE(asked[1].interpret);
    EXPECT_FALSE(asked[1].plain);
    EXPECT_EQ(asked[1].separator, plain("s"));
    EXPECT_TRUE(text::needs_resolving(record({s("selector", "@a")})));
    EXPECT_TRUE(text::needs_resolving(record({s("nbt", "a"), s("storage", "a:b")})));
}

// Style.Serializer.CODEC, of a style by itself.
TEST(TextComponent, AStyleByItself) {
    const auto style = [](const Bytes& tag) {
        nbt::Doc doc;
        EXPECT_EQ(doc.parse(tag, nbt::Form::kNameless), nbt::Error::kNone);
        base::ByteBuf out;
        const text::Result read = text::transcode_style(doc.root(), out);  // (ahead of the pair: its arguments have no order)
        return std::pair(read, Bytes(out.data, out.data + out.len));
    };
    EXPECT_EQ(style(record({})), std::pair(text::Result::kOk, record({})));
    EXPECT_EQ(style(record({s("color", "red")})), std::pair(text::Result::kOk, record({s("color", "red")})));
    EXPECT_EQ(style(record({s("text", "a"), b("bold", 1)})), std::pair(text::Result::kOk, record({b("bold", 1)})));
    EXPECT_EQ(style(record({s("color", "mauve")})).first, text::Result::kInvalid);
    EXPECT_EQ(style(plain("red")).first, text::Result::kInvalid);
}

TEST(TextComponent, WhatIsNoComponentAndWhatIsNotRead) {
    EXPECT_EQ(transcode(root(3, be32(5))), kInvalid);
    EXPECT_EQ(transcode(root(1, {1})), kInvalid);
    EXPECT_EQ(transcode(root(7, be32(0))), kInvalid);             // an empty array: an empty list
    EXPECT_EQ(transcode(root(11, be32(1) + be32(5))), kInvalid);  // a list of a number
    EXPECT_EQ(transcode(record({s("text", "a"), l("extra", 3, {be32(1)})})), kInvalid);
    // What this server does not read: unsupported - and of contents that fit, the first are read.
    // (An address that is for Java's parser to say.)
    const Bytes unread = record({s("text", "a"), c("click_event", {s("action", "open_url"), s("url", "https://[::1]/")})});
    EXPECT_EQ(transcode(unread), kUnsupported);
    EXPECT_EQ(transcode(record({s("selector", "@a"), s("text", "a")})), ok(plain("a")));
    EXPECT_EQ(transcode(record({s("selector", "@a"), s("keybind", "k")})), ok(record({s("keybind", "k")})));
    // One unsupported part spoils the whole.
    EXPECT_EQ(transcode(root(9, list(10, {wrapped("a"), Bytes(unread.begin() + 1, unread.end())}))), kUnsupported);
    // Deeper than anything real.
    Bytes deep = root(9, {});
    for (int n = 0; n < 40; ++n) deep = deep + Bytes{9} + be32(1);
    deep = deep + Bytes{8} + be32(1) + str("a");
    EXPECT_EQ(transcode(deep), kUnsupported);
    Bytes fine = root(9, {});
    for (int n = 0; n < 20; ++n) fine = fine + Bytes{9} + be32(1);
    fine = fine + Bytes{8} + be32(1) + str("a");
    EXPECT_EQ(transcode(fine), ok(plain("a")));
    // Strings Java would have written differently: compared as bytes here, so not taken.
    EXPECT_EQ(transcode(root(8, be16(2) + Bytes{'a', 0})), kUnsupported);
    EXPECT_EQ(transcode(record({entry(8, "text", be16(2) + Bytes{0xC1, 0x81})})), kUnsupported);
}

TEST(TextComponent, WhatIsWrittenReadsBackAsItself) {
    // A component with a bit of everything, damaged at random. Whatever the codec still takes
    // it writes in the one form it has: reading that form gives that form.
    const Bytes whole = record({
        s("translate", "key"),
        s("fallback", "fb"),
        l("with", 10,
          {wrapped("arg"), compound({i("", 7)}), compound({s("text", "x"), b("bold", 1)}), compound({l("", 8, {str("y")})})}),
        l("extra", 10,
          {wrapped("child"), compound({s("keybind", "key.jump"), s("color", "#12abEF")}),
           compound({l("", 8, {str("a"), str("b")})})}),
        s("color", "gold"),
        i("shadow_color", 0x80112233),
        b("bold", 1),
        b("italic", 0),
        b("underlined", 1),
        b("strikethrough", 0),
        b("obfuscated", 1),
        c("click_event", {s("action", "open_url"), s("url", "https://example.com/path?q=1")}),
        c("hover_event", {s("action", "show_text"), c("value", {s("text", "tip"), s("font", "alt")})}),
        s("insertion", "ins"),
        s("font", "minecraft:uniform"),
    });
    ASSERT_EQ(transcode(whole).result, Result::kOk);
    std::mt19937 rng(20261115);
    nbt::Doc doc;
    base::ByteBuf out;
    u32 written = 0;
    for (int round = 0; round < 30000; ++round) {
        Bytes in = whole;
        for (u32 edits = 1 + rng() % 3; edits > 0 && !in.empty(); --edits) {
            const usize at = rng() % in.size();
            switch (rng() % 4) {
                case 0: in[at] = static_cast<u8>(rng()); break;
                case 1: in[at] ^= static_cast<u8>(1u << (rng() % 8)); break;
                case 2: in.insert(in.begin() + static_cast<long>(at), static_cast<u8>(rng())); break;
                default: in.resize(at); break;
            }
        }
        if (doc.parse(in) != nbt::Error::kNone || !doc.root()) continue;
        out.clear();
        if (text::transcode(doc.root(), out) != Result::kOk) continue;
        ++written;
        const Bytes once(out.data, out.data + out.len);
        ASSERT_EQ(transcode(once), ok(once)) << round;
    }
    EXPECT_GT(written, 1000u);
}

TEST(TextComponent, WhatAClientBuilds) {
    // An anvil's rename, an /give with a styled name, a line of lore.
    EXPECT_EQ(transcode(plain("Excalibur")), ok(plain("Excalibur")));
    EXPECT_EQ(transcode(record({s("text", "Excalibur"), s("color", "gold"), b("italic", 0)})),
              ok(record({s("color", "gold"), s("text", "Excalibur"), b("italic", 0)})));
    EXPECT_EQ(transcode(record({s("translate", "block.minecraft.ominous_banner")})),
              ok(record({s("translate", "block.minecraft.ominous_banner")})));
    EXPECT_EQ(transcode(record({s("text", ""), l("extra", 10,
                                                 {compound({s("text", "Forged in "), s("color", "gray")}),
                                                  compound({s("text", "fire"), s("color", "red"), b("bold", 1)})})})),
              ok(record({l("extra", 10,
                           {compound({s("color", "gray"), s("text", "Forged in ")}),
                            compound({s("color", "red"), s("text", "fire"), b("bold", 1)})}),
                         s("text", "")})));
}
