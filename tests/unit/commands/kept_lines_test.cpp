// SPDX-License-Identifier: GPL-3.0-or-later
// The lines a game has read (server/commands/kept_lines.hpp): what is kept of one - its stages, its command, whom it names -,
// what it shares with others, for how long it is kept; the functions of the packs, and the macros among them. And the nodes of
// `/execute`, `/function` and `/return` (server/commands/execute_tree.hpp), read as the server reads them.
#include <gtest/gtest.h>

#include <bit>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "server/commands/execute_tree.hpp"
#include "server/commands/kept_lines.hpp"

using namespace server;
using cmd::Stage;

namespace {

i32 nothing(cmd::Invocation&) { return 1; }

struct Kept {
    cmd::Registry registry;
    std::shared_ptr<const packs::Library> library = std::make_shared<const packs::Library>();
    std::unique_ptr<KeptLines> lines;

    Kept() {
        enter_execute(registry);
        enter_function(registry);
        enter_return(registry);
        registry.add("say <message:message>", cmd::kGamemasters, &nothing);
        registry.add("ban <targets:profile>", cmd::kAdmins, &nothing);
        registry.add("list", cmd::kAll, &nothing);
        for (const char* what : {"set <targets:score_holders> <objective:objective> <score:int>",
                                 "add <targets:score_holders> <objective:objective> <score:int(0)>",
                                 "get <target:score_holder> <objective:objective>",
                                 "reset <targets:score_holders> [<objective:objective>]", "list [<target:score_holder>]"})
            registry.add(std::string("scoreboard players ") + what, cmd::kGamemasters, &nothing);
        registry.add("teleport <targets:entities> <destination:entity>", cmd::kGamemasters, &nothing);
        registry.alias("tp", "teleport", cmd::kGamemasters);
        registry.add("item replace entity <target:entities> <slots:slot_source> from block <source:block_pos>", cmd::kGamemasters,
                     &nothing);
        lines = std::make_unique<KeptLines>(registry, library);
    }
    KeptLines::Line read(std::string_view words, u8 level = cmd::kGamemasters) {
        why = {};
        return lines->read(words, level, why);
    }
    // One version of the packs: a name and its lines, "name", "line", "line", "", "name", ...
    void packs(std::initializer_list<const char*> all, u8 level = 2) {
        auto functions = std::make_shared<packs::Functions>();
        functions->level = level;
        bool name = true;
        for (const char* s : all) {
            if (name)
                functions->all.push_back({s, {}, {}});
            else if (*s)
                functions->all.back().lines.push_back(s);
            name = !*s;
        }
        auto made = std::make_shared<packs::Library>();
        static u32 versions = 0;
        made->version = ++versions;
        made->functions = std::move(functions);
        library = std::move(made);
    }
    KeptLines::Body function(std::string_view id, std::string_view arguments = {}) {
        said = {};
        const packs::Function* const f = library->function(id);
        if (!f) return ADD_FAILURE() << "there is no " << id, KeptLines::Body();
        std::vector<u8> tag;
        nbt::Doc doc;
        nbt::Tag root{};
        if (!arguments.empty()) {
            u32 at = 0;
            cmd::Error wrong;
            EXPECT_TRUE(cmd::parse_nbt(arguments, at, true, tag, wrong)) << arguments;
            EXPECT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
            root = doc.root();
        }
        return lines->function(static_cast<u32>(f - library->functions->all.data()), root, said);
    }
    std::vector<std::string> words(const KeptLines::Body& b) {
        std::vector<std::string> out;
        for (u32 i = 0; b && i < b->size(); ++i) out.emplace_back(b->line(i)->text());
        return out;
    }

    cmd::Error why;
    text::Text said;
};

using Words = std::vector<std::string>;

}  // namespace

// ContextChain: each part of `/execute` is a stage, with what was typed for it; the command is what stands behind the last.
TEST(KeptLines, ALineIsItsStagesAndItsCommand) {
    Kept k;
    const std::string words =
        "execute as @e[type=pig] at @s positioned ~ ~1 ~ unless score @s hits matches ..3 store success score #n hits run say hi";
    const KeptLines::Line l = k.read(words);
    ASSERT_TRUE(l);
    ASSERT_EQ(l->stages(), 5u);  // (`run` does nothing to who runs it, and is none)
    const Stage stages[] = {Stage::kAs, Stage::kAt, Stage::kPositioned, Stage::kIfScoreIn, Stage::kStoreScore};
    const bool forks[] = {true, true, false, true, false}, wanted[] = {false, false, false, false, false};
    const u32 values[] = {1, 1, 1, 3, 2};
    for (u32 i = 0; i < 5; ++i) {
        EXPECT_EQ(l->parts[i].stage, stages[i]) << i;
        EXPECT_EQ(l->forks(i), forks[i]) << i;
        EXPECT_EQ(l->wanted(i), wanted[i]) << i;
        EXPECT_EQ(l->way(i), run::Way::kModify) << i;
        for (u32 v = 0; v < 4; ++v) EXPECT_EQ(l->parts[i].v[v] != nullptr, v < values[i]) << i << " " << v;
    }
    EXPECT_EQ(l->parts[3].v[1]->text, "hits");
    EXPECT_EQ(l->parts[3].v[2]->range.max, 3);
    EXPECT_EQ(l->end(), run::End::kCommand);
    EXPECT_EQ(l->text(), words);
    EXPECT_EQ(l->name.words.substr(l->begins), "say hi");
    ASSERT_EQ(l->steps.size(), 2u);
    EXPECT_EQ(l->steps[0].name, "say");
    EXPECT_EQ(l->steps[1].name, "message");

    // One that ends in a condition: all of its own is `last`.
    const KeptLines::Line c = k.read("execute as @a if entity @e[tag=x]");
    ASSERT_TRUE(c);
    EXPECT_EQ(c->stages(), 1u);
    EXPECT_EQ(c->last.stage, Stage::kIfEntity);
    EXPECT_TRUE(c->last.wanted);
    ASSERT_TRUE(c->last.v[0]);
    EXPECT_EQ(c->end(), run::End::kCommand);

    // What takes the rest of a line into its own hands.
    const KeptLines::Line r = k.read("execute if function a:b run return run return -7");
    ASSERT_TRUE(r);
    ASSERT_EQ(r->stages(), 2u);
    EXPECT_EQ(r->way(0), run::Way::kIfFunction);
    EXPECT_EQ(r->way(1), run::Way::kReturnRun);
    EXPECT_EQ(r->end(), run::End::kReturn);
    EXPECT_EQ(r->value(), -7);
    EXPECT_EQ(k.read("return fail")->end(), run::End::kReturnFail);
    const KeptLines::Line f = k.read("function #a:tag with storage b:c d.e");
    ASSERT_TRUE(f);
    EXPECT_EQ(f->end(), run::End::kFunction);
    EXPECT_TRUE(f->last.v[0]->flag);
    EXPECT_EQ(f->last.v[1]->type, cmd::Type::kStorage);
    EXPECT_EQ(f->last.v[2]->type, cmd::Type::kNbtPath);
}

// The arguments that no other command has: SwizzleArgument, HeightmapTypeArgument, RangeArgument.Floats, FunctionArgument.
TEST(KeptLines, WhatIsTypedForAStage) {
    Kept k;
    KeptLines::Line l;
    const auto value = [&](const std::string& part, u32 i = 0) -> const cmd::Value& {
        l = k.read("execute " + part + " run list");
        EXPECT_TRUE(l) << part << ": " << k.why.message.plain();
        return *l->parts[0].v[i];
    };
    const auto wrong = [&](const std::string& part) {
        EXPECT_FALSE(k.read("execute " + part + " run list")) << part;
        return k.why.message.plain() + " @" + std::to_string(k.why.cursor);
    };
    EXPECT_EQ(value("align xz").integer, 5);
    EXPECT_EQ(value("align zyx").integer, 7);
    EXPECT_EQ(wrong("align w"), "Invalid swizzle: expected combination of 'x', 'y' and 'z' @15");
    EXPECT_EQ(value("positioned over world_surface").integer, 0);
    EXPECT_EQ(value("positioned over motion_blocking_no_leaves").integer, 3);
    EXPECT_EQ(wrong("positioned over world_surface_wg"), "Invalid value 'world_surface_wg' @40");
    const cmd::Range r = value("if stopwatch a:b -0.5..2", 1).range;
    EXPECT_TRUE(r.has_min && r.has_max && r.min == -0.5 && r.max == 2);
    const cmd::Range from = value("if stopwatch a:b 1.25..", 1).range;
    EXPECT_TRUE(from.has_min && !from.has_max && from.min == 1.25);
    EXPECT_FALSE(value("if function b").flag);
    EXPECT_EQ(value("if function b").text, "minecraft:b");
    EXPECT_TRUE(value("if function #a:b/c").flag);
    EXPECT_EQ(value("if function #a:b/c").text, "a:b/c");
    // Which of several a part of one kind is.
    const auto which = [&](const char* line) { return k.read(line)->parts[0].which; };
    EXPECT_EQ(static_cast<cmd::Relation>(which("execute on passengers run list")), cmd::Relation::kPassengers);
    EXPECT_EQ(static_cast<cmd::Number>(which("execute store result storage a:b c short 1 run list")), cmd::Number::kShort);
    EXPECT_EQ(static_cast<cmd::Number>(which("execute store success entity @s c byte 1 run list")), cmd::Number::kByte);
    EXPECT_EQ(static_cast<cmd::Compare>(which("execute if score a b <= c d run list")), cmd::Compare::kLessOrEqual);
    EXPECT_EQ(static_cast<cmd::Compare>(which("execute if score a b > c d run list")), cmd::Compare::kGreater);
    EXPECT_EQ(which("execute if blocks 1 1 1 2 2 2 3 3 3 masked run list"), 1);
    EXPECT_EQ(which("execute store result bossbar a:b max run list"), 1);
}

// Another word for a command is the first of its line, and no stage: a handler finds its words where they were typed.
TEST(KeptLines, AnAliasIsTheCommandItStandsFor) {
    Kept k;
    const KeptLines::Line l = k.read("execute run tp @s Steve");
    ASSERT_TRUE(l);
    EXPECT_EQ(l->stages(), 0u);
    ASSERT_EQ(l->steps.size(), 3u);
    EXPECT_EQ(l->steps[0].name, "tp");
    EXPECT_EQ(l->steps[1].name, "targets");
    EXPECT_EQ(l->name.words.substr(l->begins), "tp @s Steve");
    // Whom it is about, and whom it only reads.
    ASSERT_EQ(l->selectors.size(), 2u);
    EXPECT_TRUE(l->selectors[0].about);
    EXPECT_FALSE(l->selectors[0].single);
    EXPECT_FALSE(l->selectors[1].about);
    EXPECT_TRUE(l->selectors[1].single);
}

// What is worked out as a line is read, for whoever runs it.
TEST(KeptLines, WhatALineIsAbout) {
    Kept k;
    EXPECT_TRUE(k.read("ban Steve", cmd::kAdmins)->in_turn);
    EXPECT_FALSE(k.read("say hi")->in_turn);
    EXPECT_TRUE(k.read("item replace entity @a hotbar.0 from block 1 2 3")->brings_stacks);
    using Quick = KeptLine::Quick;
    EXPECT_EQ(k.read("scoreboard players add @s x 1")->quick, Quick::kAdd);
    EXPECT_EQ(k.read("execute as @a run scoreboard players reset @s")->quick, Quick::kReset);
    EXPECT_EQ(k.read("scoreboard players get #a x")->quick, Quick::kGet);
    EXPECT_EQ(k.read("scoreboard players list @s")->quick, Quick::kNo);
    EXPECT_EQ(k.read("say hi")->quick, Quick::kNo);
    // The biomes of `if biome`, a bit each: of a tag all of its own.
    const auto biomes = [&](const char* which) {
        const KeptLines::Line l = k.read(std::string("execute if biome ~ ~ ~ ") + which);
        u32 n = 0;
        for (const u64 word : l->last.set) n += static_cast<u32>(std::popcount(word));
        return n;
    };
    EXPECT_EQ(biomes("minecraft:plains"), 1u);
    EXPECT_GT(biomes("#minecraft:is_ocean"), 5u);
}

// What cannot be read is no line, and what is wrong with it is said as ever.
TEST(KeptLines, WhatIsNoCommandIsNotKept) {
    Kept k;
    EXPECT_FALSE(k.read("say"));
    EXPECT_EQ(k.why.message.plain(), "Unknown or incomplete command. See below for error");
    EXPECT_FALSE(k.read("execute as @a"));
    EXPECT_FALSE(k.read("execute align xyx run say hi"));
    EXPECT_EQ(k.why.message.plain(), "Invalid swizzle: expected combination of 'x', 'y' and 'z'");
    EXPECT_EQ(k.why.cursor, 17);        // (behind the letter that came twice)
    EXPECT_FALSE(k.read("ban Steve"));  // (not with these rights)
    EXPECT_TRUE(k.read("ban Steve", cmd::kAdmins));
    // As many parts as a line may have, and one more.
    std::string many = "execute";
    for (u32 i = 0; i + 1 < cmd::Registry::kMostStages; ++i) many += " anchored eyes";
    EXPECT_TRUE(k.read(many + " run list")) << k.why.message.plain();
    EXPECT_FALSE(k.read(many + " anchored eyes anchored eyes run list"));
}

// A line that comes again is the one that was read, for as long as it comes: 4 of those that share a place are kept, and the one
// that was used longest ago goes first. One that is read with other rights is another.
TEST(KeptLines, ALineThatComesAgainIsNotReadAgain) {
    Kept k;
    const KeptLines::Line first = k.read("say hi");
    const std::string same = "say hi";
    EXPECT_EQ(k.read(same), first);
    EXPECT_NE(k.read("say hi", cmd::kAdmins), first);
    EXPECT_EQ(k.lines->find({"say hi", cmd::kGamemasters}), first);
    for (u32 i = 0; i < 5000; ++i) {
        ASSERT_TRUE(k.read("say " + std::to_string(i)));
        if (i % 3 == 0) {
            EXPECT_EQ(k.read("say hi"), first) << i;
        }
    }
    // The tree is another: every line is read anew. (Who holds one has it still.)
    k.registry.add("more", cmd::kAll, &nothing);
    EXPECT_NE(k.read("say hi"), first);
    EXPECT_EQ(first->text(), "say hi");
}

// What a command block has beside its command: a map has more of them than there are lines kept by their words.
TEST(KeptLines, WhatIsKeptBesideACommand) {
    Kept k;
    ReadLine beside;
    std::string words = "say 0";
    const auto read = [&](ReadLine& its, u8 level = cmd::kGamemasters) {
        k.why = {};
        return k.lines->read(words, level, k.why, &its);
    };
    const KeptLines::Line first = read(beside);
    ASSERT_TRUE(first);
    for (u32 i = 1; i < 5000; ++i) ASSERT_TRUE(k.read("say " + std::to_string(i)));
    EXPECT_NE(k.read(words), first);  // (by its words it is none that is kept any more)
    EXPECT_EQ(read(beside), first);

    // It is of those words, for that level, in that tree of commands, with those packs.
    words = "say something else";
    EXPECT_EQ(read(beside)->text(), words);
    words = "say 0";
    EXPECT_EQ(read(beside)->text(), words);
    const KeptLines::Line admins = read(beside, cmd::kAdmins);
    EXPECT_EQ(admins->name.level, cmd::kAdmins);
    EXPECT_EQ(read(beside)->name.level, cmd::kGamemasters);
    const KeptLines::Line before = read(beside);
    k.packs({"a:b", "say x"});
    const KeptLines::Line behind = read(beside);
    EXPECT_NE(behind, before);
    EXPECT_EQ(read(beside), behind);
    k.registry.add("more", cmd::kAll, &nothing);
    EXPECT_NE(read(beside), behind);

    // What is no command says so each time, until it is one.
    words = "frobnicate";
    for (u32 i = 0; i < 2; ++i) {
        EXPECT_FALSE(read(beside)) << i;
        EXPECT_EQ(k.why.message.plain(), "Unknown or incomplete command. See below for error") << i;
        EXPECT_EQ(k.why.cursor, 0) << i;
    }
    k.registry.add("frobnicate", cmd::kAll, &nothing);
    EXPECT_TRUE(read(beside));

    // A block that is made after this one (a clone of it) reads its own; one that is moved takes what it has along.
    const KeptLines::Line its = read(beside);
    ReadLine copy = beside, moved = std::move(beside);
    for (u32 i = 0; i < 5000; ++i) ASSERT_TRUE(k.read("say " + std::to_string(i)));
    EXPECT_EQ(read(moved), its);
    EXPECT_NE(read(copy), its);
    EXPECT_TRUE(read(beside));

    // A line of a thousand stages is read each time.
    words = "execute";
    for (u32 i = 0; i < 1000; ++i) words += " as @e[tag=t" + std::to_string(i) + "]";
    words += " run list";
    const KeptLines::Line long_one = read(copy);
    ASSERT_TRUE(long_one) << k.why.message.plain();
    EXPECT_NE(read(copy), long_one);
}

// PlainTextFunction: its lines, read when they are come to and then the same ones - whoever calls it, however often.
TEST(KeptLines, AFunctionIsReadOnce) {
    Kept k;
    k.packs({"a:b", "say hi", "scoreboard players add @s x 1", "scoreboard players set @s y 1", "", "a:c",
             "scoreboard players add @s x 1"});
    const KeptLines::Body b = k.function("a:b");
    ASSERT_TRUE(b);
    EXPECT_EQ(b->name(), "a:b");
    EXPECT_EQ(k.words(b), (Words{"say hi", "scoreboard players add @s x 1", "scoreboard players set @s y 1"}));
    EXPECT_EQ(k.function("a:b"), b);
    EXPECT_EQ(k.function("a:b", "{of:1}"), b);  // (arguments are nothing to one that is no macro)
    const KeptLines::Line add = b->line(1), set = b->line(2), other = k.function("a:c")->line(0);
    EXPECT_NE(add, other);  // (a line of another function is another, with its own name)
    EXPECT_EQ(add->name.function, 0u);
    EXPECT_EQ(add->name.number, 1u);
    EXPECT_EQ(k.lines->find(add->name), add);
    // The same words in the same kind of place are one value for all of them.
    EXPECT_EQ(add->steps[3].value, set->steps[3].value);
    EXPECT_EQ(add->steps[3].value, other->steps[3].value);
    EXPECT_EQ(add->steps[4].value, other->steps[4].value);
    EXPECT_NE(add->steps[4].value, set->steps[4].value);
    // ...but two of one line are two: whom each names is asked of each (Invocation::named_for).
    k.packs({"a:b", "tp @r @r"});
    const KeptLines::Line two = k.function("a:b")->line(0);
    EXPECT_NE(two->steps[1].value, two->steps[2].value);
}

// A reload: the functions are others. A run that has begun goes on with what it began with.
TEST(KeptLines, ARunGoesOnWithThePacksItBeganWith) {
    Kept k;
    k.packs({"a:b", "say old", "say older"});
    const KeptLines::Body b = k.function("a:b");
    EXPECT_EQ(b->line(0)->text(), "say old");
    const LineName name = b->line(0)->name;
    k.packs({"a:a", "say other", "", "a:b", "say new"});
    EXPECT_EQ(k.words(k.function("a:b")), (Words{"say new"}));
    EXPECT_EQ(b->line(1)->text(), "say older");  // (that one had not been read yet)
    // Asked for by another game that has the old ones still: by its words.
    const KeptLines::Line old = k.lines->find(name);
    ASSERT_TRUE(old);
    EXPECT_EQ(old->text(), "say old");
}

// MacroFunction: a line with a '$' is filled in with what the function is called with, and read then.
// Other packs: nothing keeps the old ones when they have been looked at - but for a run that is under way with them.
TEST(KeptLines, OldPacksAreLetGo) {
    Kept k;
    k.packs({"a:b", "say $", "", "a:m", "$say $(x)"});
    const std::weak_ptr<const packs::Library> old = k.library;
    ReadLine beside;
    cmd::Error why;
    ASSERT_TRUE(k.lines->read("execute if function a:b run list", cmd::kGamemasters, why, &beside));
    EXPECT_EQ(k.words(k.function("a:m", "{x:1}")), (Words{"say 1"}));
    KeptLines::Body under_way = k.function("a:b");
    EXPECT_EQ(under_way->line(0)->text(), "say $");
    const u32 edition = k.lines->edition();
    k.packs({"a:b", "say new"});
    k.lines->look();
    EXPECT_NE(k.lines->edition(), edition);
    EXPECT_FALSE(old.expired());
    under_way = {};
    EXPECT_TRUE(old.expired());
}

TEST(KeptLines, AMacroIsFilledIn) {
    Kept k;
    k.packs({"a:m", "say plain", "$say $(what) and $(n), $(what)", "$scoreboard players set @s x $(n)"});
    EXPECT_FALSE(k.function("a:m"));
    EXPECT_EQ(k.said.plain(), "Missing arguments to function a:m");
    EXPECT_FALSE(k.function("a:m", "{what:1}"));
    EXPECT_EQ(k.said.plain(), "Missing argument n to function a:m");
    const KeptLines::Body b = k.function("a:m", R"({what:"a word",n:3L,more:1})");
    ASSERT_TRUE(b) << k.said.plain();
    EXPECT_EQ(k.words(b), (Words{"say plain", "say a word and 3, a word", "scoreboard players set @s x 3"}));
    EXPECT_EQ(b->id(), "a:m");
    // A number as DecimalFormat has it, a list as SNBT.
    EXPECT_EQ(k.words(k.function("a:m", "{what:[1,2b],n:4.0d}"))[1], "say [1,2b] and 4, [1,2b]");
    // One line of it that is no command is all of it.
    EXPECT_FALSE(k.function("a:m", "{what:x,n:y}"));
    EXPECT_EQ(
        k.said.plain(),
        "While instantiating macro a:m: Command 'scoreboard players set @s x y' caused error: Expected integer at position 28: "
        "... set @s x <--[HERE]");
    // Those of the last eight calls are kept; the one that was asked for longest ago goes for another.
    const auto with = [&](int n) { return k.function("a:m", "{what:w,n:" + std::to_string(n) + "}"); };
    std::vector<KeptLines::Body> made;
    for (int n = 0; n < 8; ++n) made.push_back(with(n));
    for (int n = 0; n < 8; ++n) EXPECT_EQ(with(n), made[static_cast<usize>(n)]) << n;
    EXPECT_EQ(with(0), made[0]);  // (used again: now 1 is the oldest)
    with(8);
    EXPECT_EQ(with(0), made[0]);
    EXPECT_NE(with(1), made[1]);
}

// CommandFunction.checkCommandLineLength, of a line as it grows: an IllegalStateException, which 26.4 makes an error of the
// function's like any other ("catch (Exception e)": MacroFunction.substituteAndParse). (Letters are counted, not bytes, and each
// value once however often it stands there.)
TEST(KeptLines, AMacroThatGrowsTooLongCannotBeFilledIn) {
    Kept k;
    std::string line = "$say ", fits = "$say ", value, begins;
    for (u32 i = 0; i < 70; ++i) line += "$(a)";
    for (u32 i = 0; i < 1; ++i) fits += "$(a)";
    for (u32 i = 0; i < 30'000; ++i) value += "\xC3\xA9";
    for (u32 i = 0; i < 508; ++i) begins += "\xC3\xA9";
    k.packs({"a:fits", fits.c_str(), "", "a:long", line.c_str(), "say b"});  // (sorted, as a library is)
    EXPECT_FALSE(k.function("a:long", "{a:\"" + value + "\"}"));
    EXPECT_EQ(k.said.plain(),
              "While instantiating macro a:long: Some commands failed validation: Command too long: 2010004 characters, "
              "contents: say " +
                  begins + "...");
    EXPECT_TRUE(k.function("a:fits", "{a:\"x\"}"));
    EXPECT_TRUE(k.said.plain().empty());
}

// function-permission-level: what a function's lines may be is asked as they are read.
TEST(KeptLines, AFunctionIsReadWithTheRightsFunctionsHave) {
    Kept k;
    k.packs({"a:b", "ban Steve"}, cmd::kAdmins);
    EXPECT_TRUE(k.function("a:b")->line(0)->in_turn);
    EXPECT_EQ(k.function("a:b")->line(0)->name.level, cmd::kAdmins);
}
