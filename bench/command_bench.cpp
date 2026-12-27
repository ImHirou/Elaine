// SPDX-License-Identifier: GPL-3.0-or-later
// Command benchmarks: what a typed line costs before its handler runs, and what its answer
// costs to put on the wire: a line is typed by a person, and ten in a row disconnect - the
// numbers say that it may allocate as it does. And what a line of a data pack costs, which runs
// thousands of them a tick ("run: ..."): there it may not. (A game is not here: a command that
// does nothing stands for what a line does, and what is measured is all the rest. The whole of
// it, beside vanilla's, is tools/vanilla/record_steps/engine_speed.py's.)
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "bench.hpp"

#include "server/commands/command.hpp"
#include "server/commands/execute_tree.hpp"
#include "server/commands/kept_lines.hpp"
#include "server/commands/run_queue.hpp"
#include "server/records/scoreboard.hpp"
#include "text/text.hpp"

namespace benchmark {

namespace {

i32 nothing(server::cmd::Invocation&) { return 1; }

// Whoever runs a line of a pack as the server has it, but that a stage only copies sources and a command does nothing.
struct Idle {
    struct Write {
        void clear() {}
    };
    struct Types {
        using Source = server::cmd::Source;
        using Line = server::KeptLines::Line;
        using Body = server::KeptLines::Body;
        using Write = Idle::Write;
        struct Purse {  // (as large as the server's: Game::Run::Purse)
            i64 left = 1 << 18;
            bool spent = false, told = false;
        };
    };
    using Queue = server::run::Queue<Types, Idle>;
    using Runner = server::run::Runner<Types>;

    explicit Idle(server::KeptLines& kept) : lines(kept) {}

    bool modify(const Types::Line& line, u32 stage, std::vector<Runner>& who, const Runner&, bool, usize) {
        if (line->parts[stage].stage == server::cmd::Stage::kAs) {
            next.clear();
            for (const Runner& r : who)
                for (u32 i = 0; i < forks; ++i) next.push_back(r), next.back().source.entity = i + 1;
            who.swap(next);
            next.clear();
        } else {
            for (Runner& r : who) r.source.x = static_cast<double>(r.source.entity);
        }
        return true;
    }
    server::run::Came command(const Types::Line& line, const Types::Source& source, bool, bool) {
        g_sink += line->steps.size() + static_cast<u64>(source.x);
        return {true, 1};
    }
    bool functions(const Types::Line&, u32, const Types::Source&, bool) { return true; }
    u32 called() const { return 1; }
    Types::Body function(u32, const Types::Source&, bool) {
        text::Text why;
        std::string thrown;
        return lines.function(callee, {}, why, thrown);
    }
    Types::Source inner(Types::Source source) const { return source.silent = true, source; }
    bool hears(const Types::Source&) const { return false; }
    void report(Write&, const Types::Source&, const Types::Body&) {}
    void write(Write&, bool, i32) {}
    void say_wrong(const Types::Source&) {}
    bool stops(usize) { return false; }
    void out_of_commands() {}
    void out_of_room() {}

    server::KeptLines& lines;
    std::vector<Runner> next;
    u32 forks = 100;
    u32 callee = 0;  // what is called, whatever a line says
    Queue queue{*this};
};

void run_benchmarks() {
    using namespace server;
    cmd::Registry r;
    enter_execute(r);
    enter_function(r);
    enter_return(r);
    r.add("say <message:message>", cmd::kGamemasters, &nothing);
    for (u32 i = 0; i < 100; ++i)  // (the server has so many, and a line's first word is looked for among them)
        r.add("command" + std::to_string(i), cmd::kGamemasters, &nothing);
    r.add("scoreboard players add <targets:score_holders> <objective:objective> <score:int(0)>", cmd::kGamemasters, &nothing);
    auto functions = std::make_shared<packs::Functions>();  // (by their places: Idle::callee)
    functions->all.push_back({"a:hundred", {}, {}});
    for (u32 i = 0; i < 100; ++i) functions->all[0].lines.push_back("scoreboard players add @s timer " + std::to_string(i % 10));
    functions->all.push_back({"a:macro", {"$scoreboard players add $(who) timer $(n)"}, {}});
    functions->all.push_back({"a:calls", std::vector<std::string>(100, "function a:one"), {}});
    functions->all.push_back({"a:one", {"scoreboard players add @s timer 1"}, {}});
    auto library = std::make_shared<packs::Library>();
    library->functions = functions;
    const std::shared_ptr<const packs::Library> packs = library;
    KeptLines lines(r, packs);
    cmd::Error error;
    text::Text why;
    std::string thrown;

    Idle idle(lines);
    cmd::Source source;
    source.level = cmd::kGamemasters;
    const KeptLines::Body hundred = lines.function(0, {}, why, thrown);
    bench("run: a function of a hundred lines", 100, "M lines/s", [&] {
        idle.queue.begin(hundred, source);
        idle.queue.run(65536, 65536);
    });
    const KeptLines::Line call = lines.read("function a:hundred", cmd::kGamemasters, error);
    bench("run: ...that a line calls", 100, "M lines/s", [&] {
        idle.queue.begin(call, source);
        idle.queue.run(65536, 65536);
    });
    const KeptLines::Body calls = lines.function(2, {}, why, thrown);
    bench("run: a call of a function of one line", 100, "M calls/s", [&] {
        idle.callee = 3;
        idle.queue.begin(calls, source);
        idle.queue.run(65536, 65536);
        idle.callee = 0;
    });
    const std::string words = "execute as @e[tag=x] at @s if block ~ ~-1 ~ stone run scoreboard players add @s timer 1";
    const KeptLines::Line forks = lines.read(words, cmd::kGamemasters, error);
    bench("run: a line of 3 stages for a hundred", 100, "M sources/s", [&] {
        idle.queue.begin(forks, source);
        idle.queue.run(65536, 65536);
    });
    bench("kept lines: a line that comes again", 1, "M lines/s",
          [&] { g_sink += lines.read(words, cmd::kGamemasters, error)->stages(); });
    cmd::Parsed parsed;
    bench("command parse: a line of 3 stages", 1000, "k lines/s", [&] {
        r.parse(words, cmd::kGamemasters, parsed);
        g_sink += parsed.steps.size();
    });
    std::vector<nbt::Doc> given(16);
    std::vector<std::vector<u8>> tags(16);
    for (u32 i = 0; i < 16; ++i) {
        u32 at = 0;
        cmd::parse_nbt("{who:\"#timer" + std::to_string(i) + "\",n:" + std::to_string(i) + "}", at, true, tags[i], error);
        given[i].parse(tags[i]);
    }
    bench("macro: a line filled in as before", 1, "M lines/s",
          [&] { g_sink += lines.function(1, given[0].root(), why, thrown)->size(); });
    u32 turn = 0;
    bench("macro: a line filled in anew, and read", 1000, "k lines/s",
          [&] { g_sink += lines.function(1, given[++turn & 15].root(), why, thrown)->size(); });

    Scoreboard board;
    {
        Objective o;
        o.name = "timer";
        o.criterion = criterion::kDummy;
        Scoreboard::Held(board).add_objective(std::move(o));
    }
    bench("scoreboard: one is added to a score", 1, "M lines/s", [&] {
        Scoreboard::Held held(board);
        Scoreboard::Held::Access score = held.access("#timer", *held.objective("timer"));
        score.set(java_add(score.get(), 1));
    });
}

}  // namespace

void command_benchmarks() {
    using namespace server;
    using text::Text;
    cmd::Registry r;
    r.add("fill <from:block_pos> <to:block_pos> <block:block_state> [(outline|hollow|destroy|strict)]", cmd::kGamemasters,
          &nothing);
    r.add("fill <from:block_pos> <to:block_pos> <block:block_state> replace [<filter:block_predicate>]", cmd::kGamemasters,
          &nothing);
    r.add("give <targets:players> <item:item> [<count:int(1)>]", cmd::kGamemasters, &nothing);
    r.add("setblock <pos:block_pos> <block:block_state> [(destroy|keep|replace|strict)]", cmd::kGamemasters, &nothing);
    r.add("teleport <location:vec3>", cmd::kGamemasters, &nothing);
    r.add("teleport <destination:entity>", cmd::kGamemasters, &nothing);
    r.add("teleport <targets:entities> <location:vec3> [<rotation:rotation>]", cmd::kGamemasters, &nothing);
    r.add("teleport <targets:entities> <destination:entity>", cmd::kGamemasters, &nothing);
    r.alias("tp", "teleport", cmd::kGamemasters);

    cmd::Parsed parsed;
    const auto parse = [&](const char* name, std::string_view line) {
        bench(name, 1, "M lines/s", [&] {
            r.parse(line, cmd::kOwners, parsed);
            g_sink += parsed.steps.size();
        });
    };
    parse("command parse: setblock", "setblock ~ ~1 ~ minecraft:chest[facing=east,type=left] replace");
    parse("command parse: tp with a selector", "tp @e[type=!player,distance=..16,sort=nearest,limit=3] ~ ~10 ~ 90 0");
    parse("command parse: fill with a tag filter", "fill 0 -60 0 15 -50 15 stone replace #minecraft:logs[axis=y]");
    parse("command parse: a syntax error", "give Steve minecraft:nonsense 3");

    base::ByteBuf out;
    const Uuid id{0x0123456789abcdefull, 0xfedcba9876543210ull};
    bench("command answer: built and encoded", 1, "M texts/s", [&] {
        const Text who = Text::literal("Steve")
                             .suggest_command("/tell Steve ")
                             .hover_entity("minecraft:player", id, Text::literal("Steve"))
                             .insertion("Steve");
        const Text item = Text::translatable("chat.square_brackets")
                              .arg(Text().append(Text::translatable("item.minecraft.diamond")))
                              .color(text::Color::kWhite)
                              .hover_item("minecraft:diamond", 1);
        out.clear();
        Text::translatable("commands.give.success.single").arg(3).arg(item).arg(who).encode(out);
        g_sink += out.len;
    });
    base::ByteBuf tree;
    bench("command tree: encoded for a client", 1, "M trees/s", [&] {
        tree.clear();
        r.encode_tree(cmd::kOwners, tree);
        g_sink += tree.len;
    });
    run_benchmarks();
}

}  // namespace benchmark
