// SPDX-License-Identifier: GPL-3.0-or-later
// The order of a run (server/commands/run_queue.hpp): ExecutionContext, BuildContexts, ExecuteCommand, CallFunction,
// ContinuationTask, FallthroughTask, IsolatedCall, FunctionCommand.queueFunctions, ReturnCommand and
// ExecuteCommand.scheduleFunctionConditionsAndTest, over lines of a few words and a host that writes down what is done. What each
// test expects was worked out by hand from those methods, as mcgen.py pseudo shows them.
#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "server/commands/run_queue.hpp"

using namespace server;
using run::Came;
using run::End;
using run::Way;

namespace {

// A line: stages with " | " between them, and a command behind the last.
//
//   as 3          three of each: "a" becomes "a1", "a2", "a3" (fork); copies 3: ...called the same
//   if x          those whose name has an x in it go on (fork)
//   pass          the same one (redirect)
//   wrong         a stage that fails (redirect), wrongs: ...that forks
//   run           nothing: `run`
//   return run
//   if f:name     those for whom the function returns a number go on; unless f:name
//
//   say x         done, and comes to 1; n 7: comes to 7
//   fail          cannot be done
//   throw         what no line is meant to come to: the run is over
//   return 5, return fail
//   call f g      `function`, of a tag that holds these
//   nest line; nest call f     something that runs a line, or a function, from inside a command: with `;` for its " | "
struct Line {
    struct Stage {
        Way way;
        bool forks;
        std::string what;
    };
    std::string words;
    std::vector<Stage> before;
    End last = End::kCommand;
    i32 number = 0;
    std::string command;

    u32 stages() const { return static_cast<u32>(before.size()); }
    Way way(u32 i) const { return before[i].way; }
    bool forks(u32 i) const { return before[i].forks; }
    bool wanted(u32 i) const { return before[i].what.starts_with("if"); }
    End end() const { return last; }
    i32 value() const { return number; }
    std::string_view text() const { return words; }

    explicit Line(const std::string& text) : words(text) {
        std::string rest = text;
        for (usize bar; (bar = rest.find(" | ")) != std::string::npos; rest = rest.substr(bar + 3)) {
            const std::string s = rest.substr(0, bar);
            const bool of_function = s.starts_with("if f:") || s.starts_with("unless f:");
            const Way way = s == "run"          ? Way::kPass
                            : s == "return run" ? Way::kReturnRun
                            : of_function       ? Way::kIfFunction
                                                : Way::kModify;
            before.push_back(
                {way, of_function || s.starts_with("as ") || s.starts_with("copies ") || s.starts_with("if ") || s == "wrongs",
                 s});
        }
        command = rest;
        if (rest == "return fail")
            last = End::kReturnFail;
        else if (rest.starts_with("return "))
            last = End::kReturn, number = std::stoi(rest.substr(7));
        else if (rest.starts_with("call "))
            last = End::kFunction;
    }
};

struct Body {
    std::string called;
    std::vector<std::unique_ptr<Line>> lines;
    u32 size() const { return static_cast<u32>(lines.size()); }
    const Line* line(u32 i) const { return lines[i].get(); }
    std::string_view name() const { return called; }
};

struct Types {
    struct Source {
        std::string name;
        bool silent = true;
    };
    using Line = const ::Line*;
    using Body = const ::Body*;
    struct Write {
        std::vector<std::string>* into = nullptr;
        std::string what;
        void clear() { into = nullptr; }
    };
};

struct Rig {
    using Source = Types::Source;
    using Runner = run::Runner<Types>;
    using Queue = run::Queue<Types, Rig>;

    std::map<std::string, Body> functions_;
    std::vector<std::unique_ptr<Line>> typed_;
    std::vector<std::string> log;
    std::vector<std::string> found_;
    i32 most_commands = 65536, most_forks = 65536;
    Queue queue;

    explicit Rig(usize most_queued = Queue::kMostQueued) : queue(*this, most_queued) {}

    void function(const std::string& name, std::initializer_list<const char*> lines) {
        Body& b = functions_[name];
        b.called = name;
        for (const char* line : lines) b.lines.push_back(std::make_unique<Line>(line));
    }
    const Line* read(const std::string& line) { return typed_.emplace_back(std::make_unique<Line>(line)).get(); }
    Queue::Callback heard(const std::string& who = "told") {
        Queue::Callback c = queue.writes();
        c->write = {&log, who};
        return c;
    }

    // What was done of a line, in order, with what its callback was told.
    std::vector<std::string> of(const std::string& line, const std::string& by = "a", bool silent = true) {
        log.clear();
        queue.begin(read(line), {by, silent}, heard());
        queue.run(most_commands, most_forks);
        EXPECT_TRUE(queue.holds_nothing()) << line;
        return log;
    }

    // ---- the host
    bool modify(const Line* l, u32 stage, std::vector<Runner>& who, const Runner& original, bool forked, usize most) {
        const std::string& s = l->before[stage].what;
        std::vector<Runner> next;
        for (const Runner& r : who) {
            if (s == "wrong" || s == "wrongs") {
                if (forked) continue;
                log.push_back(r.source.name + " is told: wrong");
                return false;
            }
            const u32 n = s.starts_with("as ") || s.starts_with("copies ")
                              ? static_cast<u32>(std::stoi(s.substr(s.find(' ') + 1)))
                          : s.starts_with("if ") ? r.source.name.find(s.substr(3)) != std::string::npos
                                                 : 1;
            if (next.size() + n >= most) {
                if (!forked) log.push_back(original.source.name + " is told: too many");
                return false;
            }
            for (u32 i = 1; i <= n; ++i) {
                next.push_back(r);
                if (s.starts_with("as ")) next.back().source.name += std::to_string(i);
            }
        }
        who = std::move(next);
        return true;
    }
    Came command(const Line* l, const Source& by, bool forked, bool wanted) {
        const std::string& c = l->command;
        log.push_back(by.name + ": " + c + (wanted ? "" : " (nobody asks)"));
        if (c == "fail") {
            if (!forked) log.push_back(by.name + " is told: it cannot be done");
            return {};
        }
        if (c == "throw") return queue.end(), Came{true, 1};
        if (c.starts_with("nest ")) {
            std::string what = c.substr(5);
            for (usize at; (at = what.find(';')) != std::string::npos;) what.replace(at, 1, " | ");
            if (what.starts_with("call "))
                queue.begin(&functions_.at(what.substr(5)), {by.name + "'", true});
            else
                queue.begin(read(what), {by.name + "'", true});
        }
        return {true, c.starts_with("n ") ? std::stoi(c.substr(2)) : 1};
    }
    // "f g": a tag of those. "-": one of nothing. "?": there is none of that name. "broken": one that a macro of cannot be filled
    // in.
    bool functions(const Line* l, u32 stage, const Source& by, bool forked) {
        std::string names = stage < l->stages() ? l->before[stage].what : l->command;
        names = names.substr(names.find(stage < l->stages() ? ':' : ' ') + 1);
        found_.clear();
        for (usize space; !names.empty(); names = space == std::string::npos ? "" : names.substr(space + 1))
            space = names.find(' '), found_.push_back(names.substr(0, space));
        if (found_[0] == "-") found_.clear();
        if (!found_.empty() && found_[0] == "?") {
            if (!forked) log.push_back(by.name + " is told: unknown function");
            return false;
        }
        return true;
    }
    u32 called() const { return static_cast<u32>(found_.size()); }
    const Body* function(u32 i, const Source& by, bool forked) {
        if (found_[i] != "broken") return &functions_.at(found_[i]);
        if (!forked) log.push_back(by.name + " is told: broken");
        return nullptr;
    }
    Source inner(const Source& s) const { return {s.name, true}; }
    bool hears(const Source& s) const { return !s.silent; }
    void report(Types::Write& write, const Source& s, const Body* f) { write = {&log, s.name + " is told of " + f->called}; }
    void write(Types::Write& w, bool success, i32 result) {
        w.into->push_back(w.what + " = " + (success ? std::to_string(result) : std::string("failed")));
    }
    void out_of_commands() { log.push_back("no more commands"); }
    void out_of_room() { log.push_back("no more room"); }
};

using Log = std::vector<std::string>;

}  // namespace

// ExecuteCommand and its callback: what it returned, or that it failed - and of a line that has forked each of them, with nobody
// told what is wrong.
TEST(RunQueue, ACommandIsRunForEachThatIsLeft) {
    Rig rig;
    EXPECT_EQ(rig.of("n 7"), (Log{"a: n 7", "told = 7"}));
    EXPECT_EQ(rig.of("fail"), (Log{"a: fail", "a is told: it cannot be done", "told = failed"}));
    EXPECT_EQ(rig.of("as 2 | say x"), (Log{"a1: say x", "told = 1", "a2: say x", "told = 1"}));
    EXPECT_EQ(rig.of("as 2 | fail"), (Log{"a1: fail", "told = failed", "a2: fail", "told = failed"}));
    EXPECT_EQ(rig.of("as 3 | if 2 | run | pass | n 4"), (Log{"a2: n 4", "told = 4"}));
    EXPECT_EQ(rig.of("as 2 | as 2 | say x"),
              (Log{"a11: say x", "told = 1", "a12: say x", "told = 1", "a21: say x", "told = 1", "a22: say x", "told = 1"}));
    // Nobody is left: nothing is run, and nobody is told that.
    EXPECT_EQ(rig.of("as 0 | say x"), Log{});
    EXPECT_EQ(rig.of("if x | say x"), Log{});
    // "runModifier(..., resultConsumer, forkedMode)": the callback of BuildContexts does nothing with a stage's error.
    EXPECT_EQ(rig.of("wrong | say x"), (Log{"a is told: wrong"}));
    EXPECT_EQ(rig.of("wrongs | say x"), Log{});
    EXPECT_EQ(rig.of("as 2 | wrong | say x"), Log{});
}

// "(nextSources.size() + newSources.size()) < forkLimit": a limit of so many is one less than that, whatever the stage is.
TEST(RunQueue, ALineThatComesToTooManySourcesIsNotRun) {
    Rig rig;
    rig.most_forks = 4;
    EXPECT_EQ(rig.of("as 3 | say x").size(), 6u);
    EXPECT_EQ(rig.of("as 2 | as 2 | say x"), Log{});  // (it has forked: nobody is told)
    rig.most_forks = 1;
    EXPECT_EQ(rig.of("pass | say x"), (Log{"a is told: too many"}));
    EXPECT_EQ(rig.of("run | say x"), (Log{"a: say x", "told = 1"}));  // (a redirect without a modifier is no stage)
}

TEST(RunQueue, AFunctionIsRunWhereItIsCalled) {
    Rig rig;
    rig.function("in", {"say 1", "as 2 | say 2", "say 3"});
    rig.function("out", {"say a", "call in", "say b", "call in", "say c"});
    EXPECT_EQ(rig.of("call out"),
              (Log{"a: say a (nobody asks)", "a: say 1 (nobody asks)", "a1: say 2 (nobody asks)", "a2: say 2 (nobody asks)",
                   "a: say 3 (nobody asks)", "a: say b (nobody asks)", "a: say 1 (nobody asks)", "a1: say 2 (nobody asks)",
                   "a2: say 2 (nobody asks)", "a: say 3 (nobody asks)", "a: say c (nobody asks)"}));
    // Of several, each whole; of a line that has forked, for one source after the other. All of them were looked up first.
    rig.function("one", {"say 1"});
    rig.function("two", {"say 2"});
    EXPECT_EQ(rig.of("as 2 | call one two"),
              (Log{"a1: say 1 (nobody asks)", "a1: say 2 (nobody asks)", "a2: say 1 (nobody asks)", "a2: say 2 (nobody asks)"}));
    EXPECT_EQ(rig.of("call ?"), (Log{"a is told: unknown function", "told = failed"}));
    EXPECT_EQ(rig.of("as 2 | call ?"), (Log{"told = failed", "told = failed"}));
    // "instantiateAndQueueFunctions": those before the one that cannot be are queued by then, and are run.
    EXPECT_EQ(rig.of("call one broken two"), (Log{"a is told: broken", "told = failed", "a: say 1 (nobody asks)"}));
}

// CommandResultCallback of a function: told what it returns, and nothing where it does not.
TEST(RunQueue, AFunctionTellsWhatItReturns) {
    Rig rig;
    rig.function("five", {"say 1", "return 5", "say 2"});
    rig.function("fails", {"return fail", "say 2"});
    rig.function("none", {"say 1"});
    rig.function("empty", {});
    EXPECT_EQ(rig.of("call five"), (Log{"a: say 1 (nobody asks)", "told = 5"}));
    EXPECT_EQ(rig.of("call fails"), (Log{"told = failed"}));
    EXPECT_EQ(rig.of("call none"), (Log{"a: say 1 (nobody asks)"}));
    EXPECT_EQ(rig.of("call empty"), Log{});
    // Several: all of them, whatever one returns, and then what they came to together - of a failure nought -, once.
    EXPECT_EQ(rig.of("call five fails five none"),
              (Log{"a: say 1 (nobody asks)", "a: say 1 (nobody asks)", "a: say 1 (nobody asks)", "told = 10"}));
    EXPECT_EQ(rig.of("call none none"), (Log{"a: say 1 (nobody asks)", "a: say 1 (nobody asks)"}));
    // decorateOutputIfNeeded: a source that is not silent hears of each, ahead of its callback.
    EXPECT_EQ(rig.of("call five", "a", false), (Log{"a: say 1 (nobody asks)", "a is told of five = 5", "told = 5"}));
    EXPECT_EQ(rig.of("call five fails", "a", false),
              (Log{"a: say 1 (nobody asks)", "a is told of five = 5", "a is told of fails = failed", "told = 5"}));
    // `return` as it is typed: "sender.callback().onSuccess", and a frame that nobody listens to.
    EXPECT_EQ(rig.of("return 3"), (Log{"told = 3"}));
    EXPECT_EQ(rig.of("return fail"), (Log{"told = failed"}));
}

// A `return` in the middle ends its own function and no other: what calls it goes on. One that has forked returns for each of
// them, one after the other, though the function is over with the first.
TEST(RunQueue, AReturnEndsItsFunctionAlone) {
    Rig rig;
    rig.function("deep", {"say 1", "as 2 | return 4", "say no"});
    rig.function("mid", {"call deep", "say 2", "call deep"});
    rig.function("top", {"call mid", "say 3", "return 9", "say no"});
    EXPECT_EQ(rig.of("call top"), (Log{"a: say 1 (nobody asks)", "a: say 2 (nobody asks)", "a: say 1 (nobody asks)",
                                       "a: say 3 (nobody asks)", "told = 9"}));
    EXPECT_EQ(rig.of("call deep"), (Log{"a: say 1 (nobody asks)", "told = 4", "told = 4"}));
}

// `return run`: the function is over there and then, whatever comes of the command; what it came to is what the function returns.
TEST(RunQueue, AReturnRunHandsOnWhatTheCommandCameTo) {
    Rig rig;
    rig.function("runs", {"return run | n 6", "say no"});
    rig.function("fails", {"return run | fail", "say no"});
    EXPECT_EQ(rig.of("call runs"), (Log{"a: n 6", "told = 6"}));
    EXPECT_EQ(rig.of("call fails"), (Log{"a: fail", "a is told: it cannot be done", "told = failed"}));
    // "returningSource = currentSources.get(0)": of many the first alone runs the command.
    rig.function("first", {"as 3 | return run | n 6", "say no"});
    rig.function("behind", {"return run | as 3 | n 6", "say no"});
    EXPECT_EQ(rig.of("call first"), (Log{"a1: n 6", "told = 6"}));
    EXPECT_EQ(rig.of("call behind"), (Log{"a1: n 6", "told = 6"}));
    // Nobody is left behind it: FallthroughTask - a failure. Nobody was left ahead of it: it is no return at all.
    rig.function("nobody", {"return run | as 0 | n 6", "say no"});
    rig.function("not", {"as 0 | return run | n 6", "say yes"});
    EXPECT_EQ(rig.of("call nobody"), (Log{"told = failed"}));
    EXPECT_EQ(rig.of("call not"), (Log{"a: say yes (nobody asks)"}));
    rig.function("twice", {"return run | return run | return 8", "say no"});
    EXPECT_EQ(rig.of("call twice"), (Log{"told = 8"}));
    // A stage behind it that is wrong: the function is over, and nobody is told what it came to.
    rig.function("wrong", {"return run | wrong | n 6", "say no"});
    EXPECT_EQ(rig.of("call wrong"), (Log{"a is told: wrong"}));
}

// queueFunctionsAsReturn: the first of them that returns is what is returned, and the rest are not run; none: a failure.
TEST(RunQueue, AReturnRunOfFunctionsIsTheFirstThatReturns) {
    Rig rig;
    rig.function("four", {"say 4", "return 4", "say no"});
    rig.function("none", {"say 0"});
    rig.function("a", {"return run | call none four four", "say no"});
    rig.function("b", {"return run | call none none", "say no"});
    rig.function("c", {"call a", "say on"});
    EXPECT_EQ(rig.of("call a"), (Log{"a: say 0 (nobody asks)", "a: say 4 (nobody asks)", "told = 4"}));
    EXPECT_EQ(rig.of("call b"), (Log{"a: say 0 (nobody asks)", "a: say 0 (nobody asks)", "told = failed"}));
    EXPECT_EQ(rig.of("call c"), (Log{"a: say 0 (nobody asks)", "a: say 4 (nobody asks)", "a: say on (nobody asks)"}));
    // Typed: chain(callback, the frame's), which is nobody's.
    EXPECT_EQ(rig.of("return run | call four"), (Log{"a: say 4 (nobody asks)", "told = 4"}));
    // For two sources what the first one's function returned throws away the second's.
    rig.function("d", {"return run | as 2 | call four", "say no"});
    EXPECT_EQ(rig.of("call d"), (Log{"a1: say 4 (nobody asks)", "told = 4"}));
}

// ExecuteIfFunctionCustomModifier: who goes on is found out for each of them, by functions run for each, before anything of the
// rest of the line.
TEST(RunQueue, AConditionMayBeAFunction) {
    Rig rig;
    rig.function("yes", {"say y", "return 1", "say no"});
    rig.function("nought", {"say n", "return 0"});
    rig.function("no", {"return fail"});
    rig.function("silent", {"say s"});
    rig.function("two", {"if 2 | return 1"});
    EXPECT_EQ(rig.of("if f:yes | n 3"), (Log{"a: say y (nobody asks)", "a: n 3", "told = 3"}));
    EXPECT_EQ(rig.of("unless f:yes | n 3"), (Log{"a: say y (nobody asks)"}));
    EXPECT_EQ(rig.of("if f:nought | n 3"), (Log{"a: say n (nobody asks)"}));
    EXPECT_EQ(rig.of("unless f:nought | n 3"), (Log{"a: say n (nobody asks)", "a: n 3", "told = 3"}));
    EXPECT_EQ(rig.of("unless f:no | n 3"), (Log{"a: n 3", "told = 3"}));
    EXPECT_EQ(rig.of("unless f:silent | n 3"), (Log{"a: say s (nobody asks)", "a: n 3", "told = 3"}));  // (it fell through)
    // Of several the first that returns; and of sources each by itself.
    EXPECT_EQ(rig.of("if f:silent yes nought | n 3"),
              (Log{"a: say s (nobody asks)", "a: say y (nobody asks)", "a: n 3", "told = 3"}));
    EXPECT_EQ(rig.of("as 3 | if f:two | say x"), (Log{"a2: say x", "told = 1"}));
    EXPECT_EQ(rig.of("as 3 | unless f:two | as 2 | say x"),
              (Log{"a11: say x", "told = 1", "a12: say x", "told = 1", "a31: say x", "told = 1", "a32: say x", "told = 1"}));
    // The function's `return` ends nothing but the function; the line, and the function it stands in, go on.
    rig.function("asks", {"as 2 | if f:two | say x", "say then"});
    EXPECT_EQ(rig.of("call asks"), (Log{"a2: say x (nobody asks)", "a: say then (nobody asks)"}));
    // It is a fork: what is wrong with it is told to nobody. Of a tag that has none the line ends there, a `return run` and all.
    EXPECT_EQ(rig.of("if f:? | n 3"), Log{});
    rig.function("hollow", {"return run | if f:- | n 3", "say no"});
    EXPECT_EQ(rig.of("call hollow"), Log{});
    // ...and none that goes on is a function that failed.
    rig.function("falls", {"return run | if f:nought | n 3", "say no"});
    EXPECT_EQ(rig.of("call falls"), (Log{"a: say n (nobody asks)", "told = failed"}));
    // One that cannot be is left out, and those behind it: there is no `return` in vanilla's handler.
    EXPECT_EQ(rig.of("if f:yes broken nought | n 3"), (Log{"a: say y (nobody asks)", "a: n 3", "told = 3"}));
    EXPECT_EQ(rig.of("unless f:broken yes | n 3"), (Log{"a: n 3", "told = 3"}));
}

// `commandQuota`: one for each stage that is one, for each command, for each function - and when there are none left all of it
// ends, wherever it is, with nobody told.
TEST(RunQueue, ARunEndsWhenItHasRunSoMany) {
    Rig rig;
    rig.function("f", {"say 1", "say 2", "say 3", "return 7"});
    rig.most_commands = 5;
    EXPECT_EQ(rig.of("call f"), (Log{"a: say 1 (nobody asks)", "a: say 2 (nobody asks)", "a: say 3 (nobody asks)", "told = 7"}));
    rig.most_commands = 3;
    EXPECT_EQ(rig.of("call f"), (Log{"a: say 1 (nobody asks)", "a: say 2 (nobody asks)", "no more commands"}));
    // (The last that may be run is told what it came to, and the log says that it was: the count is looked at before the queue.)
    rig.most_commands = 1;
    EXPECT_EQ(rig.of("say x"), (Log{"a: say x", "told = 1", "no more commands"}));
    rig.most_commands = 2;
    EXPECT_EQ(rig.of("say x"), (Log{"a: say x", "told = 1"}));
    // A stage counts once, for however many it is.
    rig.most_commands = 4;
    EXPECT_EQ(rig.of("as 2 | if a | say x"), (Log{"a1: say x", "told = 1", "a2: say x", "told = 1", "no more commands"}));
    rig.most_commands = 1;
    EXPECT_EQ(rig.of("as 2 | say x"), (Log{"no more commands"}));
    rig.most_commands = 0;  // "Math.max(1, ...)"
    EXPECT_EQ(rig.of("say x"), (Log{"a: say x", "told = 1", "no more commands"}));
    // One that calls itself for ever is ended by it, with the queue no longer than it was.
    rig.function("ever", {"say x", "call ever"});
    rig.most_commands = 10'000;
    const Log all = rig.of("call ever");
    EXPECT_EQ(all.size(), 5'001u);
    EXPECT_EQ(all.back(), "no more commands");
}

// A command that runs a line or a function from inside is in the same run (Commands.executeCommandInContext): what it began comes
// behind it, before the next source of its line and before the next line of its function, a level deeper: its `return` ends
// nothing of who it stands in.
TEST(RunQueue, WhatACommandBeginsComesBehindIt) {
    Rig rig;
    rig.function("g", {"say g", "return 3", "say no"});
    rig.function("f", {"as 2 | nest call g", "say then"});
    EXPECT_EQ(rig.of("call f"), (Log{"a1: nest call g (nobody asks)", "a1': say g (nobody asks)", "a2: nest call g (nobody asks)",
                                     "a2': say g (nobody asks)", "a: say then (nobody asks)"}));
    rig.function("h", {"nest return 3", "say then", "nest as 2;say n", "say end"});
    EXPECT_EQ(rig.of("call h"),
              (Log{"a: nest return 3 (nobody asks)", "a: say then (nobody asks)", "a: nest as 2;say n (nobody asks)",
                   "a'1: say n (nobody asks)", "a'2: say n (nobody asks)", "a: say end (nobody asks)"}));
    // ...but from a line that is no function's: "currentFrameDepth != 0" does not hold, and what it returns throws away all there
    // is.
    EXPECT_EQ(rig.of("as 2 | nest return 3"), (Log{"a1: nest return 3", "told = 1"}));
}

// An exception that is no CommandSyntaxException goes through everything: nobody is told what anything came to, and nothing that
// waits is done.
TEST(RunQueue, WhatIsThrownEndsAllOfIt) {
    Rig rig;
    rig.function("f", {"say 1", "as 2 | throw", "say 2"});
    rig.function("g", {"return run | call f", "say no"});
    EXPECT_EQ(rig.of("as 2 | call g"), (Log{"a1: say 1 (nobody asks)", "a11: throw (nobody asks)"}));
    EXPECT_EQ(rig.of("as 2 | throw"), (Log{"a1: throw"}));
    EXPECT_EQ(rig.of("say x"), (Log{"a: say x", "told = 1"}));  // (the next run is none the worse for it)
}

// Who follows it line by line.
TEST(RunQueue, ATracerIsToldEveryLine) {
    struct Follows final : run::Tracer {
        explicit Follows(Log& l) : log(l) {}
        ~Follows() override { log.push_back("closed"); }
        void on_command(u32 depth, std::string_view line) override {
            log.push_back(std::to_string(depth) + " " + std::string(line));
        }
        void on_return(u32 depth, std::string_view, i32 result) override {
            log.push_back(std::to_string(depth) + " = " + std::to_string(result));
        }
        void on_error(std::string_view) override {}
        void on_call(u32 depth, std::string_view f, u32 n) override {
            log.push_back(std::to_string(depth) + " " + std::string(f) + " of " + std::to_string(n));
        }
        Log& log;
    };
    Rig rig;
    rig.function("f", {"n 7", "as 2 | n 8", "fail"});
    Log said;
    rig.queue.trace(std::make_unique<Follows>(said));
    rig.of("call f");
    EXPECT_EQ(said, (Log{"0 call f", "0 f of 3", "1 n 7", "1 = 7", "1 as 2 | n 8", "1 = 1", "1 = 1", "1 fail", "closed"}));
    EXPECT_EQ(rig.queue.tracer(), nullptr);
}

// What waits is bounded: ten times a function for each of a hundred sources is more than there is room for.
TEST(RunQueue, ARunThatWantsTooMuchAtOnceEnds) {
    Rig rig(1000);
    rig.function("f", {"copies 100 | call f"});
    const Log all = rig.of("call f");
    ASSERT_EQ(all.size(), 1u);
    EXPECT_EQ(all[0], "no more room");
}
