// SPDX-License-Identifier: GPL-3.0-or-later
// What /datapack and /schedule need of the tree of commands: a node with a permission level of its own, and the argument that
// names a function or a tag of them.
#include <gtest/gtest.h>

#include <algorithm>

#include "proto/packets.hpp"
#include "server/commands/command.hpp"

#include PROTO_GEN_COMMAND_DATA_HPP

using namespace server;

namespace {
i32 nothing(cmd::Invocation&) { return 1; }
bool runs(const cmd::Registry& r, std::string_view line, u8 level) {
    cmd::Parsed p;
    r.parse(line, level, p);
    return p.run != nullptr;
}
}  // namespace

TEST(PackCommands, ANodeMayAskForMoreThanItsCommand) {
    cmd::Registry r;
    r.add("datapack list", cmd::kGamemasters, &nothing);
    r.add("datapack @4create <id:string>", cmd::kGamemasters, &nothing);
    EXPECT_TRUE(runs(r, "datapack list", cmd::kGamemasters));
    EXPECT_FALSE(runs(r, "datapack create a", cmd::kAdmins));
    EXPECT_TRUE(runs(r, "datapack create a", cmd::kOwners));
    EXPECT_FALSE(runs(r, "datapack list", cmd::kModerators));
    // ...and who may not has no such node in the tree it is sent.
    base::ByteBuf less, all;
    r.encode_tree(cmd::kAdmins, less);
    r.encode_tree(cmd::kOwners, all);
    const auto names = [](const base::ByteBuf& b, std::string_view word) {
        return std::string_view(reinterpret_cast<const char*>(b.data), b.len).find(word) != std::string_view::npos;
    };
    EXPECT_FALSE(names(less, "create"));
    EXPECT_TRUE(names(all, "create"));
}

TEST(PackCommands, AFunctionIsNamedByItsIdentifierATagBehindAHash) {
    cmd::Registry r;
    r.add("schedule function <function:function> <time:time>", cmd::kGamemasters, &nothing);
    cmd::Parsed p;
    r.parse("schedule function foo/bar 5", cmd::kGamemasters, p);
    ASSERT_TRUE(p.run);
    EXPECT_EQ(p.steps[2].value.text, "minecraft:foo/bar");
    EXPECT_FALSE(p.steps[2].value.flag);
    r.parse("schedule function #x:all 5t", cmd::kGamemasters, p);
    ASSERT_TRUE(p.run);
    EXPECT_EQ(p.steps[2].value.text, "x:all");
    EXPECT_TRUE(p.steps[2].value.flag);
    r.parse("schedule function #x:a:b 5t", cmd::kGamemasters, p);
    ASSERT_FALSE(p.run);
    EXPECT_EQ(p.error.message.plain(), "Invalid ID");
}

// The node, field by field (ClientboundCommandsPacket, FunctionArgument's info has no properties): its flags - an argument, 2; it
// asks for its suggestions, 16 -, its one child, its name, `minecraft:function`, whose suggestions the server has.
TEST(PackCommands, TheArgumentAsAClientIsSentIt) {
    cmd::Registry r;
    r.add("f <function:function>", cmd::kAll, &nothing);
    base::ByteBuf b;
    r.encode_tree(cmd::kAll, b);
    proto::Reader in(b.data, b.len);
    EXPECT_EQ(in.varint(), proto::ids::play::cb::kCommands);
    ASSERT_EQ(in.varint(), 3u);
    EXPECT_EQ(in.u8v(), 0u);  // the root
    EXPECT_EQ(in.varint(), 1u);
    EXPECT_EQ(in.varint(), 1u);
    EXPECT_EQ(in.u8v(), 1u);  // "f"
    EXPECT_EQ(in.varint(), 1u);
    EXPECT_EQ(in.varint(), 2u);
    EXPECT_EQ(in.str(32767), "f");
    EXPECT_EQ(in.u8v(), 2u | 4u | 16u);
    EXPECT_EQ(in.varint(), 0u);
    EXPECT_EQ(in.str(32767), "function");
    EXPECT_EQ(in.varint(), proto::gen::command::argument::kFunction);
    EXPECT_EQ(in.varint(), proto::gen::command::suggestion::kAskServer);
    EXPECT_EQ(in.varint(), 0u);
    EXPECT_TRUE(in.ok);
    EXPECT_EQ(in.p, in.end);
}

TEST(PackCommands, WhatIsScheduledIsOfferedAsIdentifiersAre) {
    cmd::Registry r;
    r.add("schedule clear <function:identifier=@@scheduled>", cmd::kAll, &nothing);
    const auto ask = [](void*, const cmd::Registry::Asked& asked, std::vector<std::string>& out) {
        EXPECT_EQ(asked.list, "scheduled");
        out = {"x:foo/bar", "minecraft:other"};
    };
    const auto offered = [&](std::string_view line) {
        cmd::Registry::Suggestions s;
        r.suggest(line, cmd::kAll, ask, nullptr, s);
        return s.texts;
    };
    using Strings = std::vector<std::string>;
    EXPECT_EQ(offered("schedule clear "), (Strings{"minecraft:other", "x:foo/bar"}));
    EXPECT_EQ(offered("schedule clear bar"), (Strings{"x:foo/bar"}));        // behind a '/' of its path
    EXPECT_EQ(offered("schedule clear oth"), (Strings{"minecraft:other"}));  // ...and its path without its namespace
    EXPECT_EQ(offered("schedule clear x:"), (Strings{"x:foo/bar"}));
}
