// SPDX-License-Identifier: GPL-3.0-or-later
// What a command puts on a client's screen: the packets of /title, /posteffect, /dialog and /particle, the particle and the
// dialog of a line, and dialogs as Dialog.CODEC has them. The bytes are written out by hand from the layouts of the 26.3 jar; the
// entries of a compound that vanilla writes stand in the order of its HashMap: bucket by bucket of String.hashCode.
#include <gtest/gtest.h>

#include <bit>
#include <string>

#include "../nbt_bytes.hpp"
#include "base/buf.hpp"
#include "item/dialog.hpp"
#include "nbt/snbt.hpp"
#include "proto/packets.hpp"
#include "server/commands/command.hpp"
#include "server/custom_click.hpp"

namespace {

using namespace nbt_bytes;
using text::Result;
namespace cb = proto::cb;
namespace cmd = server::cmd;

Bytes f(std::string_view name, float v) { return entry(5, name, be32(std::bit_cast<u32>(v))); }
Bytes f32(float v) { return be32(std::bit_cast<u32>(v)); }
Bytes f64(double v) { return be64(std::bit_cast<u64>(v)); }

template <class Packet>
Bytes encoded(const Packet& packet) {
    base::ByteBuf buf;
    u8* const p = buf.reserve(packet.bound());
    u8* const end = packet.encode(p);
    EXPECT_LE(static_cast<usize>(end - p), packet.bound());
    return {p, end};
}

// ---------------------------------------------------------------------------- packets

// ClientboundSetTitleTextPacket and the two like it: TRUSTED_STREAM_CODEC, a component's tag.
// ClientboundSetTitlesAnimationPacket: three ints. ClientboundClearTitlesPacket: a boolean. ClientboundClearDialogPacket:
// nothing.
TEST(ScreenPackets, OfATitle) {
    const Bytes text = root(8, str("Hi"));
    EXPECT_EQ(encoded(cb::SetTitleText{text}), text);
    EXPECT_EQ(encoded(cb::SetSubtitleText{text}), text);
    EXPECT_EQ(encoded(cb::SetActionBarText{text}), text);
    EXPECT_NE(cb::SetTitleText::kId, cb::SetSubtitleText::kId);
    EXPECT_NE(cb::SetTitleText::kId, cb::SetActionBarText::kId);
    EXPECT_EQ(encoded(cb::SetTitlesAnimation{10, 70, 0x7FFFFFFF}), be32(10) + be32(70) + be32(0x7FFFFFFF));
    EXPECT_EQ(encoded(cb::ClearTitles{false}), Bytes{0});
    EXPECT_EQ(encoded(cb::ClearTitles{true}), Bytes{1});
    EXPECT_EQ(encoded(cb::ClearDialog{}), Bytes{});
}

// ClientboundPostEffectsPacket: "Identifier.STREAM_CODEC.apply(ByteBufCodecs.list())".
TEST(ScreenPackets, OfPostEffects) {
    EXPECT_EQ(encoded(cb::PostEffects{}), Bytes{0});
    const std::string both[] = {"minecraft:creeper", "a:b"};
    EXPECT_EQ(encoded(cb::PostEffects{both}), Bytes{2} + Bytes{17} + raw("minecraft:creeper") + Bytes{3} + raw("a:b"));
}

// ClientboundShowDialogPacket: "ByteBufCodecs.holder(DIALOG, fromCodecWithRegistriesTrusted(DIRECT_CODEC))".
TEST(ScreenPackets, OfADialog) {
    EXPECT_EQ(encoded(cb::ShowDialog{2}), Bytes{3});
    const Bytes written = root(10, compound({s("title", "Hi"), s("type", "minecraft:notice")}));
    EXPECT_EQ(encoded(cb::ShowDialog{~0u, written}), Bytes{0} + written);
}

// ClientboundLevelParticlesPacket with a particle that comes ready-made: the type and its options, then what every one has.
TEST(ScreenPackets, OfAParticleReadyMade) {
    const Bytes dust = Bytes{21} + be32(0xFFFF0000) + f32(2.0f);
    cb::LevelParticles packet{21, true, false, 1.5, -60.0, 2.5, 0.5f, 0.25f, 0.125f, 0.1f, 0.1f, 0.1f, 300};
    packet.made = dust;
    EXPECT_EQ(encoded(packet), dust + (Bytes{1, 0}) + f64(1.5) + f64(-60.0) + f64(2.5) + f32(0.5f) + f32(0.25f) + f32(0.125f) +
                                   f32(0.1f) + f32(0.1f) + f32(0.1f) + (Bytes{0xAC, 0x02, 0}));
}

// ServerboundCustomClickActionPacket: an identifier, and a tag within a length - "optionalTagCodec(() -> new NbtAccounter(32768L,
// 16)).apply(lengthPrefixed(65536))".
TEST(ScreenPackets, OfAClickThatTellsTheServer) {
    const auto read = [](const Bytes& body) {
        proto::Reader r(body.data(), body.size());
        const auto c = proto::sb::CustomClickAction::decode(r);
        return r.done() && server::readable(c);
    };
    const Bytes id = Bytes{3} + raw("a:b");
    const Bytes tag = root(10, compound({s("name", "Steve")}));
    const auto sized = [](const Bytes& payload) { return Bytes{static_cast<u8>(payload.size())} + payload; };
    Bytes whole = id + sized(tag);
    proto::Reader r(whole.data(), whole.size());
    const auto c = proto::sb::CustomClickAction::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(c.id.ns, "a");
    EXPECT_EQ(c.id.path, "b");
    EXPECT_EQ(Bytes(c.payload.begin(), c.payload.end()), tag);
    EXPECT_TRUE(server::readable(c));
    EXPECT_TRUE(read(id + Bytes{1, 0})) << "no tag";
    EXPECT_TRUE(read(id + sized(tag + Bytes{9, 9}))) << "what is behind it is passed over";
    EXPECT_FALSE(read(id + Bytes{0})) << "not even that";
    EXPECT_FALSE(read(id + sized(root(10, s("name", "Steve"))))) << "a compound without its end";
    EXPECT_FALSE(read(id + sized(tag) + Bytes{0})) << "a byte behind the packet";
    EXPECT_FALSE(read(Bytes{3} + raw("A:b") + sized(tag))) << "no identifier";
    EXPECT_FALSE(read(id + Bytes{0x81, 0x80, 0x04} + Bytes(65537, 0))) << "longer than it may be";
    // Nested sixteen deep, and one deeper: lists of a list.
    const auto nested = [](u32 deep) {
        Bytes lists = {9};
        for (u32 i = 1; i < deep; ++i) lists = lists + Bytes{9} + be32(1);
        return lists + Bytes{0} + be32(0);
    };
    EXPECT_TRUE(read(id + sized(nested(16))));
    EXPECT_FALSE(read(id + sized(nested(17))));
    // An int array of 8000 weighs 24 + 4 * 8000, one of 8200 is over the 32768.
    const auto ints = [](u32 n) { return Bytes{11} + be32(n) + Bytes(usize{4} * n, 0); };
    EXPECT_TRUE(read(id + Bytes{0x85, 0xFA, 0x01} + ints(8000)));
    EXPECT_FALSE(read(id + Bytes{0xA5, 0x80, 0x02} + ints(8200)));
}

// ---------------------------------------------------------------------------- a dialog

struct Made {
    Result result;
    Bytes tag;
    bool operator==(const Made&) const = default;
};
std::ostream& operator<<(std::ostream& os, const Made& m) {
    os << (m.result == Result::kOk ? "ok [" : m.result == Result::kInvalid ? "invalid [" : "unsupported [");
    for (const u8 c : m.tag) os << (c >= 0x20 && c < 0x7F ? std::string(1, static_cast<char>(c)) : "." + std::to_string(c) + ".");
    return os << "]";
}

// `snbt` as Dialog.CODEC reads it, and what it is written as.
Made dialog(std::string_view snbt) {
    base::ByteBuf tag, out;
    nbt::SnbtError why;
    u32 at = 0;
    EXPECT_TRUE(nbt::read_snbt(snbt, at, tag, why)) << snbt << ": " << why.key;
    nbt::Doc doc;
    EXPECT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    const Result r = item::dialog_from_nbt(doc.root(), out);
    return {r, r == Result::kOk ? Bytes(out.data, out.data + out.len) : Bytes{}};
}
Made ok(std::initializer_list<Bytes> entries) { return {Result::kOk, root(10, compound(entries))}; }
const Made kInvalid{Result::kInvalid, {}};
const Made kUnsupported{Result::kUnsupported, {}};

// RegistryFileCodec: a string is the name of an element.
TEST(Dialogs, OfTheRegistryAreNamed) {
    EXPECT_EQ(dialog("server_links"), (Made{Result::kOk, root(8, str("minecraft:server_links"))}));
    EXPECT_EQ(dialog("\"minecraft:quick_actions\""), (Made{Result::kOk, root(8, str("minecraft:quick_actions"))}));
    EXPECT_EQ(dialog("\"minecraft:nothing\""), kInvalid);
    EXPECT_EQ(dialog("\"No\""), kInvalid);
    EXPECT_EQ(dialog("3"), kInvalid);
    EXPECT_EQ(item::find_dialog("minecraft:custom_options"), 0);
    EXPECT_EQ(item::find_dialog("minecraft:server_links"), 2);
    EXPECT_EQ(item::find_dialog("server_links"), -1);
}

// CommonDialogData, NoticeDialog: what is as its default is not written, and what no field is called is passed over.
TEST(Dialogs, ANotice) {
    const Made least = ok({s("title", "Hi"), s("type", "minecraft:notice")});
    EXPECT_EQ(dialog("{type:notice,title:Hi}"), least);
    EXPECT_EQ(
        dialog("{type:\"minecraft:notice\",title:Hi,can_close_with_escape:1b,pause:true,after_action:close,body:[],inputs:[],"
               "action:{label:{translate:\"gui.ok\"},width:150},more:1}"),
        least);
    // Every field another: external_title | can_close_with_escape, after_action | action | title | pause.
    EXPECT_EQ(dialog("{type:notice,title:Hi,external_title:{text:Out},can_close_with_escape:false,pause:false,after_action:none,"
                     "action:{label:Go,tooltip:Tip,width:20}}"),
              ok({s("external_title", "Out"), b("can_close_with_escape", 0), s("after_action", "none"),
                  c("action", {s("tooltip", "Tip"), i("width", 20), s("label", "Go")}), s("title", "Hi"),
                  s("type", "minecraft:notice"), b("pause", 0)}));
    EXPECT_EQ(dialog("{type:notice,title:Hi,after_action:wait_for_response}"),
              ok({s("after_action", "wait_for_response"), s("title", "Hi"), s("type", "minecraft:notice")}));
    for (const char* wrong :
         {"{title:Hi}", "{type:other,title:Hi}", "{type:\"a:notice\",title:Hi}", "{type:notice}", "{type:notice,title:3}",
          "{type:notice,title:Hi,pause:x}", "{type:notice,title:Hi,after_action:none}", "{type:notice,title:Hi,after_action:go}",
          "{type:notice,title:Hi,action:{width:20}}", "{type:notice,title:Hi,action:{label:Go,width:0}}",
          "{type:notice,title:Hi,action:{label:Go,width:1025}}", "{type:notice,title:Hi,inputs:x}",
          "{type:notice,title:Hi,body:x}"})
        EXPECT_EQ(dialog(wrong), kInvalid) << wrong;
}

TEST(Dialogs, TheOtherTypes) {
    EXPECT_EQ(
        dialog("{type:confirmation,title:T,yes:{label:Y},no:{label:N}}"),
        ok({c("no", {s("label", "N")}), c("yes", {s("label", "Y")}), s("title", "T"), s("type", "minecraft:confirmation")}));
    EXPECT_EQ(dialog("{type:confirmation,title:T,yes:{label:Y}}"), kInvalid);
    EXPECT_EQ(dialog("{type:multi_action,title:T,actions:[{label:A},{label:B}],exit_action:{label:X},columns:3}"),
              ok({i("columns", 3), c("exit_action", {s("label", "X")}), s("title", "T"), s("type", "minecraft:multi_action"),
                  l("actions", 10, {compound({s("label", "A")}), compound({s("label", "B")})})}));
    EXPECT_EQ(dialog("{type:multi_action,title:T,actions:[{label:A}],columns:2}"),
              ok({s("title", "T"), s("type", "minecraft:multi_action"), l("actions", 10, {compound({s("label", "A")})})}));
    EXPECT_EQ(dialog("{type:multi_action,title:T,actions:[]}"), kInvalid);
    EXPECT_EQ(dialog("{type:multi_action,title:T,actions:[{label:A}],columns:0}"), kInvalid);
    // More columns than a client makes and lives: vanilla has no end, here there is one, wherever the dialog comes from.
    EXPECT_EQ(dialog("{type:multi_action,title:T,actions:[{label:A}],columns:1024}").result, Result::kOk);
    EXPECT_EQ(dialog("{type:multi_action,title:T,actions:[{label:A}],columns:1025}"), kUnsupported);
    EXPECT_EQ(dialog("{type:server_links,title:T,columns:2147483647}"), kUnsupported);
    EXPECT_EQ(dialog("{type:dialog_list,title:T,dialogs:{type:server_links,title:T,columns:1025}}"), kUnsupported);
    EXPECT_EQ(
        dialog("{type:notice,title:{text:T,click_event:{action:show_dialog,dialog:{type:server_links,title:T,columns:1025}}}}"),
        kUnsupported);
    EXPECT_EQ(dialog("{type:server_links,title:T,columns:1,button_width:310}"),
              ok({i("button_width", 310), i("columns", 1), s("title", "T"), s("type", "minecraft:server_links")}));
    EXPECT_EQ(dialog("{type:server_links,title:T,button_width:2000}"), kInvalid);
}

// HolderSetCodec: "#" and a tag there is, or some dialogs, each by its name or written out; one is written by itself.
TEST(Dialogs, AListOfDialogs) {
    const auto list = [](const Bytes& dialogs) { return ok({s("title", "T"), s("type", "minecraft:dialog_list"), dialogs}); };
    EXPECT_EQ(dialog("{type:dialog_list,title:T,dialogs:\"#quick_actions\"}"), list(s("dialogs", "#minecraft:quick_actions")));
    EXPECT_EQ(dialog("{type:dialog_list,title:T,dialogs:server_links}"), list(s("dialogs", "minecraft:server_links")));
    EXPECT_EQ(dialog("{type:dialog_list,title:T,dialogs:[server_links]}"), list(s("dialogs", "minecraft:server_links")));
    EXPECT_EQ(dialog("{type:dialog_list,title:T,dialogs:[]}"), list(l("dialogs", 0, {})));
    EXPECT_EQ(dialog("{type:dialog_list,title:T,dialogs:[server_links,custom_options]}"),
              list(l("dialogs", 8, {str("minecraft:server_links"), str("minecraft:custom_options")})));
    // A name and one written out: a list of compounds, the name in a wrapper (ListTag.write).
    EXPECT_EQ(
        dialog("{type:dialog_list,title:T,dialogs:[server_links,{type:notice,title:In}]}"),
        list(l("dialogs", 10,
               {compound({s("", "minecraft:server_links")}), compound({s("title", "In"), s("type", "minecraft:notice")})})));
    EXPECT_EQ(dialog("{type:dialog_list,title:T,dialogs:\"#nothing\"}"), kInvalid);
    EXPECT_EQ(dialog("{type:dialog_list,title:T,dialogs:[server_links,nothing]}"), kInvalid);
    EXPECT_EQ(dialog("{type:dialog_list,title:T}"), kInvalid);
}

// StaticAction (a click event, whose action is the type), CommandTemplate, CustomAll.
TEST(Dialogs, WhatAButtonDoes) {
    const auto action = [](std::string_view snbt) {
        return dialog("{type:notice,title:T,action:{label:G,action:" + std::string(snbt) + "}}");
    };
    const auto does = [](std::initializer_list<Bytes> entries) {
        return ok({c("action", {c("action", entries), s("label", "G")}), s("title", "T"), s("type", "minecraft:notice")});
    };
    EXPECT_EQ(action("{type:run_command,command:\"/say hi\"}"),
              does({s("type", "minecraft:run_command"), s("command", "/say hi")}));
    EXPECT_EQ(action("{type:open_url,url:\"https://example.com\"}"),
              does({s("type", "minecraft:open_url"), s("url", "https://example.com")}));
    EXPECT_EQ(action("{type:change_page,page:2}"), does({i("page", 2), s("type", "minecraft:change_page")}));
    EXPECT_EQ(action("{type:copy_to_clipboard,value:x}"), does({s("type", "minecraft:copy_to_clipboard"), s("value", "x")}));
    EXPECT_EQ(action("{type:show_dialog,dialog:server_links}"),
              does({s("dialog", "minecraft:server_links"), s("type", "minecraft:show_dialog")}));
    EXPECT_EQ(action("{type:custom,id:x,payload:{a:1}}"),
              does({c("payload", {i("a", 1)}), s("id", "minecraft:x"), s("type", "minecraft:custom")}));
    EXPECT_EQ(action("{type:\"dynamic/custom\",id:\"a:b\",additions:{a:1}}"),
              does({c("additions", {i("a", 1)}), s("id", "a:b"), s("type", "minecraft:dynamic/custom")}));
    EXPECT_EQ(action("{type:\"dynamic/custom\",id:\"a:b\",additions:1}"), kInvalid);
    EXPECT_EQ(action("{type:\"dynamic/custom\",id:\"" + std::string(65530, 'a') + "\"}"),
              does({s("id", ""), s("type", "minecraft:dynamic/custom")}))
        << "no string of a tag, with its namespace before it";
    EXPECT_EQ(action("{type:\"dynamic/run_command\",template:\"say $(a_1) costs 5$\"}"),
              does({s("template", "say $(a_1) costs 5$"), s("type", "minecraft:dynamic/run_command")}));
    for (const char* wrong : {"say hi", "say $", "say $(a", "say $(a b)"})
        EXPECT_EQ(action("{type:\"dynamic/run_command\",template:\"" + std::string(wrong) + "\"}"), kInvalid) << wrong;
    EXPECT_EQ(action("{type:\"dynamic/run_command\",template:\"$(\xC3\xA9)\"}"), kUnsupported) << "a letter, to Java";
    EXPECT_EQ(action("{type:open_file,path:x}"), kInvalid);
    EXPECT_EQ(action("{type:run_command}"), kInvalid);
    EXPECT_EQ(action("{command:\"/say hi\"}"), kInvalid);
}

// PlainMessage, ItemBody; one of them is no list.
TEST(Dialogs, ABody) {
    const auto with = [](const Bytes& body) { return ok({s("title", "T"), body, s("type", "minecraft:notice")}); };
    const Bytes hello = compound({s("contents", "Hello"), s("type", "minecraft:plain_message")});
    EXPECT_EQ(dialog("{type:notice,title:T,body:{type:plain_message,contents:Hello,width:200}}"), with(entry(10, "body", hello)));
    EXPECT_EQ(dialog("{type:notice,title:T,body:[{type:plain_message,contents:Hello}]}"), with(entry(10, "body", hello)));
    EXPECT_EQ(dialog("{type:notice,title:T,body:[{type:plain_message,contents:Hello},{type:plain_message,contents:Hello}]}"),
              with(l("body", 10, {hello, hello})));
    // The description of a stack is a message, or a text that is one. (show_tooltip and width are of one bucket.)
    const Made stack =
        with(c("body", {c("item", {i("count", 2), s("id", "minecraft:stone")}), b("show_decorations", 0), b("show_tooltip", 0),
                        i("width", 256), c("description", {s("contents", "S")}), s("type", "minecraft:item"), i("height", 1)}));
    EXPECT_EQ(dialog("{type:notice,title:T,body:{type:item,item:{id:stone,count:2},description:S,show_decorations:0b,"
                     "show_tooltip:0b,width:256,height:1}}"),
              stack);
    EXPECT_EQ(dialog("{type:notice,title:T,body:{type:item,item:{id:stone,count:2},description:{contents:S,width:200},"
                     "show_decorations:0b,show_tooltip:0b,width:256,height:1}}"),
              stack);
    EXPECT_EQ(dialog("{type:notice,title:T,body:{type:item,item:stone,width:16,height:16}}"),
              with(c("body", {c("item", {s("id", "minecraft:stone")}), s("type", "minecraft:item")})));
    for (const char* wrong :
         {"{type:plain_message}", "{type:plain_message,contents:x,width:0}", "{type:item}", "{type:item,item:air}",
          "{type:item,item:stone,width:257}", "{type:item,item:stone,description:{}}", "{type:x}", "[x]"})
        EXPECT_EQ(dialog("{type:notice,title:T,body:" + std::string(wrong) + "}"), kInvalid) << wrong;
}

TEST(Dialogs, WhatIsFilledIn) {
    const auto input = [](std::string_view snbt) { return dialog("{type:notice,title:T,inputs:[" + std::string(snbt) + "]}"); };
    const auto is = [](std::initializer_list<Bytes> entries) {
        return ok({l("inputs", 10, {compound(entries)}), s("title", "T"), s("type", "minecraft:notice")});
    };
    EXPECT_EQ(input("{type:boolean,key:k,label:L,initial:false,on_true:\"true\",on_false:\"false\"}"),
              is({s("label", "L"), s("type", "minecraft:boolean"), s("key", "k")}));
    EXPECT_EQ(input("{type:boolean,key:k,label:L,initial:true,on_true:y,on_false:n}"),
              is({s("on_false", "n"), b("initial", 1), s("on_true", "y"), s("label", "L"), s("type", "minecraft:boolean"),
                  s("key", "k")}));
    EXPECT_EQ(input("{type:number_range,key:k,label:L,start:0,end:10,initial:5,step:0.5,width:100,label_format:f}"),
              is({f("initial", 5), s("label_format", "f"), i("width", 100), f("start", 0), f("end", 10), f("step", 0.5f),
                  s("label", "L"), s("type", "minecraft:number_range"), s("key", "k")}));
    // Upside down it is a range too.
    EXPECT_EQ(input("{type:number_range,key:k,label:L,start:10,end:0,initial:0}").result, Result::kOk);
    EXPECT_EQ(input("{type:single_option,key:k,label:L,options:[a,{id:b,display:B,initial:1b}],label_visible:0b}"),
              is({l("options", 10, {compound({s("id", "a")}), compound({b("initial", 1), s("display", "B"), s("id", "b")})}),
                  s("label", "L"), b("label_visible", 0), s("type", "minecraft:single_option"), s("key", "k")}));
    EXPECT_EQ(input("{type:text,key:k,label:L,initial:abc,max_length:3,multiline:{max_lines:4,height:512}}"),
              is({s("initial", "abc"), c("multiline", {i("max_lines", 4), i("height", 512)}), s("label", "L"),
                  s("type", "minecraft:text"), s("key", "k"), i("max_length", 3)}));
    EXPECT_EQ(input("{type:text,key:k,label:L,multiline:{},max_length:32}"),
              is({c("multiline", {}), s("label", "L"), s("type", "minecraft:text"), s("key", "k")}));
    for (const char* wrong :
         {"{type:boolean,label:L}", "{type:boolean,key:\"a b\",label:L}", "{type:boolean,key:k}", "{key:k,label:L}",
          "{type:number_range,key:k,label:L,start:0}", "{type:number_range,key:k,label:L,start:0,end:1,step:0}",
          "{type:number_range,key:k,label:L,start:0,end:1,initial:2}", "{type:single_option,key:k,label:L,options:[]}",
          "{type:single_option,key:k,label:L,options:[{display:B}]}",
          "{type:single_option,key:k,label:L,options:[{id:a,initial:1b},{id:b,initial:1b}]}",
          "{type:text,key:k,label:L,initial:abc,max_length:2}", "{type:text,key:k,label:L,max_length:0}",
          "{type:text,key:k,label:L,multiline:{height:513}}", "{type:other,key:k,label:L}", "x"})
        EXPECT_EQ(input(wrong), kInvalid) << wrong;
    // "No limit" is a number like any other: a client only compares with these two.
    EXPECT_EQ(input("{type:text,key:k,label:L,max_length:2147483647,multiline:{max_lines:2147483647}}").result, Result::kOk);
    // Thirty-two characters are as long as it may be, and are counted as Java counts them.
    std::string thirty_two;
    for (u32 n = 0; n < 32; ++n) thirty_two += "\xC3\xA9";
    EXPECT_EQ(input("{type:text,key:k,label:L,initial:\"" + thirty_two + "\"}").result, Result::kOk);
    EXPECT_EQ(input("{type:text,key:k,label:L,initial:\"" + thirty_two + "x\"}"), kInvalid);
}

// A dialog in a dialog in a dialog: by lists of them, and by words in a text that open one. However deep, there is an answer.
TEST(Dialogs, NestedInOneAnother) {
    std::string lists = "{type:notice,title:T}", words = "{type:notice,title:T}";
    for (u32 n = 1; n < item::kMostNested; ++n) lists = "{type:dialog_list,title:T,dialogs:" + lists + "}";
    EXPECT_EQ(dialog(lists).result, Result::kOk);
    EXPECT_EQ(dialog("{type:dialog_list,title:T,dialogs:" + lists + "}"), kUnsupported);
    EXPECT_EQ(dialog(lists).result, Result::kOk) << "...and the next one is read as the first was";
    for (u32 n = 0; n < 3; ++n) words = "{type:notice,title:{text:T,click_event:{action:show_dialog,dialog:" + words + "}}}";
    EXPECT_EQ(dialog(words).result, Result::kOk);
    for (u32 n = 0; n < 20; ++n) words = "{type:notice,title:{text:T,click_event:{action:show_dialog,dialog:" + words + "}}}";
    EXPECT_EQ(dialog(words), kUnsupported);
}

// ---------------------------------------------------------------------------- the arguments

std::string particle_error(std::string_view text) {
    cmd::Error err;
    u32 cursor = 0;
    i32 type = 0;
    std::vector<u8> wire;
    if (cmd::parse_particle(text, cursor, type, wire, err)) return "none";
    return err.message.plain() + " @" + std::to_string(err.cursor);
}
Bytes particle(std::string_view text, u32 ends = ~0u) {
    cmd::Error err;
    u32 cursor = 0;
    i32 type = -1;
    std::vector<u8> wire;
    EXPECT_TRUE(cmd::parse_particle(text, cursor, type, wire, err)) << text << ": " << err.message.plain();
    EXPECT_EQ(cursor, ends == ~0u ? text.size() : ends) << text;
    EXPECT_TRUE(!wire.empty() && type == wire[0]) << text;  // (each of these has an id of one byte)
    return wire;
}

// ParticleArgument: the type, then - where a '{' stands behind it - its options, of each class of them.
TEST(ParticleArgument, EveryKindOfOptions) {
    EXPECT_EQ(particle("flame"), Bytes{40});
    EXPECT_EQ(particle("minecraft:flame 1 2 3", 15), Bytes{40});
    EXPECT_EQ(particle("flame{color:1}"), Bytes{40}) << "what it has no use for is passed over";
    EXPECT_EQ(particle("block{block_state:stone}"), (Bytes{1, 1}));
    EXPECT_EQ(particle("block_marker{block_state:{id:stone}}"), (Bytes{2, 1}));
    EXPECT_EQ(particle("dust{color:[1,0,0],scale:2}"), Bytes{21} + be32(0xFFFF0000) + f32(2));
    EXPECT_EQ(particle("dust{color:255,scale:2}"), Bytes{21} + be32(255) + f32(2));
    EXPECT_EQ(particle("dust_color_transition{from_color:1,to_color:2,scale:4}"), Bytes{22} + be32(1) + be32(2) + f32(4));
    EXPECT_EQ(particle("effect"), Bytes{23} + be32(0xFFFFFFFF) + f32(1));
    EXPECT_EQ(particle("effect{color:7,power:0.5}"), Bytes{23} + be32(7) + f32(0.5f));
    EXPECT_EQ(particle("entity_effect{color:[1,1,1,0]}"), Bytes{28} + be32(0x00FFFFFF));
    EXPECT_EQ(particle("dragon_breath"), Bytes{15} + f32(1));
    EXPECT_EQ(particle("dragon_breath{power:3}"), Bytes{15} + f32(3));
    EXPECT_EQ(particle("sculk_charge{roll:1.5}"), Bytes{49} + f32(1.5f));
    EXPECT_EQ(particle("shriek{delay:300}"), (Bytes{115, 0xAC, 0x02}));
    EXPECT_EQ(particle("item{item:stone}"), (Bytes{58, 1, 1, 0, 0}));
    EXPECT_EQ(particle("item{item:{id:stone,count:3}}"), (Bytes{58, 1, 3, 0, 0}));
    // BlockPos: x in the highest 26 bits, z in the next 26, y in the last 12.
    EXPECT_EQ(particle("vibration{destination:{type:block,pos:[1,2,3]},arrival_in_ticks:300}"),
              Bytes{59} + Bytes{0} + be64((1ull << 38) | (3ull << 12) | 2) + (Bytes{0xAC, 0x02}));
    EXPECT_EQ(particle("vibration{destination:{type:\"minecraft:block\",pos:[I;-1,-1,-1]},arrival_in_ticks:1}"),
              Bytes{59} + Bytes{0} + be64(~0ull) + Bytes{1});
    EXPECT_EQ(particle("trail{target:[1.5,2,-3],color:[0,1,0],duration:20}"),
              Bytes{60} + f64(1.5) + f64(2) + f64(-3) + be32(0xFF00FF00) + Bytes{20});
    EXPECT_EQ(particle("geyser{water_blocks:3}"), Bytes{7} + be32(3));
    EXPECT_EQ(particle("geyser_base{water_blocks:3,burst_impulse_base:0.5}"), Bytes{8} + be32(3) + f32(0.5f));
}

TEST(ParticleArgument, WhatIsWrongWithOne) {
    EXPECT_EQ(particle("geyser_plume{water_blocks:64}"), Bytes{10} + be32(64));
    EXPECT_TRUE(particle_error("geyser{water_blocks:65}").ends_with("make particles of @-1"));
    EXPECT_TRUE(particle_error("geyser_poof{water_blocks:2147483647,burst_impulse_base:1}").ends_with("make particles of @-1"));
    EXPECT_EQ(particle_error("nothing 1 2 3"), "Unknown particle 'minecraft:nothing' @7");
    EXPECT_EQ(particle_error("Flame"), "Unknown particle 'minecraft:' @0");
    for (const char* wrong : {"dust",
                              "dust{color:[1,0,0]}",
                              "dust{color:[1,0],scale:1}",
                              "dust{color:1,scale:0}",
                              "dust{color:1,scale:4.5}",
                              "block",
                              "block{block_state:nothing}",
                              "item",
                              "item{item:air}",
                              "item{item:{id:stone,count:100}}",
                              "sculk_charge",
                              "shriek",
                              "vibration{destination:{type:block,pos:[1,2]},arrival_in_ticks:1}",
                              "vibration{destination:{type:block,pos:[1,2,3,4]},arrival_in_ticks:1}",
                              "vibration{destination:{type:block,pos:[1,2,3]}}",
                              "vibration{destination:{type:entity,source_entity:[I;1,2,3,4]},arrival_in_ticks:1}",
                              "trail{target:[1,2,3],color:1,duration:0}",
                              "trail{target:[1,2],color:1,duration:1}",
                              "geyser{water_blocks:0}",
                              "geyser_base{water_blocks:1}",
                              "effect{power:x}",
                              "entity_effect{color:[1,1,1]}"}) {
        const std::string said = particle_error(wrong);
        EXPECT_TRUE(said.starts_with("Can't parse particle options: ") && said.ends_with(" @-1")) << wrong << ": " << said;
    }
    EXPECT_FALSE(particle_error("dust{color:").starts_with("Can't parse particle options"));  // (that is no SNBT)
}

TEST(DialogArgument, ANameOrOneWrittenOut) {
    cmd::Error err;
    u32 cursor = 0;
    i32 id = 7;
    std::vector<u8> written = {1};
    ASSERT_TRUE(cmd::parse_dialog("server_links rest", cursor, id, written, err));
    EXPECT_TRUE(id == 2 && written.empty() && cursor == 12);
    cursor = 5;
    ASSERT_TRUE(cmd::parse_dialog("show {type:notice,title:Hi}", cursor, id, written, err));
    EXPECT_EQ(id, -1);
    EXPECT_EQ(cursor, 27u);
    EXPECT_EQ(written, root(10, compound({s("title", "Hi"), s("type", "minecraft:notice")})));
    const auto error = [&](std::string_view text) {
        cursor = 0;
        return cmd::parse_dialog(text, cursor, id, written, err) ? "none"
                                                                 : err.message.plain() + " @" + std::to_string(err.cursor);
    };
    EXPECT_EQ(error("a:b"), "Can't find element 'a:b' in registry 'minecraft:dialog' @3");
    EXPECT_EQ(error("{type:notice}"), "Failed to parse structure: There is no 'title' @13");
    EXPECT_EQ(error("{}"), "Failed to parse structure: There is no 'type' @2");
}

// Vec3Argument.vec3(false), which /particle reads its spread by: a whole number is that number.
TEST(Vec3Argument, WholeNumbersAsTheyAre) {
    cmd::Error err;
    cmd::Coordinates c;
    u32 cursor = 0;
    ASSERT_TRUE(cmd::parse_coordinates("1 2 3", cursor, cmd::Type::kVec3Exact, c, err));
    EXPECT_TRUE(c.c[0].value == 1.0 && c.c[1].value == 2.0 && c.c[2].value == 3.0);
    cursor = 0;
    ASSERT_TRUE(cmd::parse_coordinates("1 2 3", cursor, cmd::Type::kVec3, c, err));
    EXPECT_TRUE(c.c[0].value == 1.5 && c.c[1].value == 2.0 && c.c[2].value == 3.5);
}

}  // namespace
