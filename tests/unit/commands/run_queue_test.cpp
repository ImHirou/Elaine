// SPDX-License-Identifier: GPL-3.0-or-later
// The order of a run (server/commands/run_queue.hpp): ExecutionContext, BuildContexts, ExecuteCommand, CallFunction,
// ContinuationTask, FallthroughTask, IsolatedCall, FunctionCommand.queueFunctions, ReturnCommand and
// ExecuteCommand.scheduleFunctionConditionsAndTest, over lines of a few words and a host that writes down what is done. What each
// test expects was worked out by hand from those methods, as mcgen.py pseudo shows them.
#include "run_rig.hpp"

using namespace run_rig;

// ExecuteCommand and its callback: what it returned, or that it failed - and of a line that has forked each of them, with nobody
// told what is wrong.
TEST(RunQueue, ACommandIsRunForEachThatIsLeft) {
    Rig rig;
    EXPECT_EQ(rig.of("n 7"), (Log{"a: n 7", "told = 7"}));
    // "catch (CommandSyntaxException) { resultConsumer.onCommandComplete(ctx, false, 0); throw }": what is wrong is said last.
    EXPECT_EQ(rig.of("fail"), (Log{"a: fail", "told = failed", "a is told: it cannot be done"}));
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
    EXPECT_EQ(rig.of("call fails"), (Log{"a: fail", "told = failed", "a is told: it cannot be done"}));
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

// ...and so are the callbacks it hangs on its sources, and the functions of a tag that is called for many: looked at as they
// come, not when all are there. Behind it nothing is left of any.
TEST(RunQueue, StoresAndCallsAreCounted) {
    Rig rig(1000);
    EXPECT_EQ(rig.of("as 100 | store | store | store | say x").size(), 100u * 5);
    EXPECT_EQ(rig.of("as 100 | store | store | store | store | store | store | say x"), Log{"no more room"});
    rig.function("f", {"say x"});
    EXPECT_EQ(rig.of("as 100 | call f f f f f").size(), 500u);
    EXPECT_EQ(rig.of("as 100 | call f f f f f f f f f f f f"), Log{"no more room"});
}

// `return run execute store ... run function <itself>`: every level hangs what it stores before what its caller is told, and
// nothing of all that waits in the queue. As long as a run may be, it is told, and let go, without a call inside of a call.
TEST(RunQueue, AChainOfCallbacksHasNoEnd) {
    Rig rig;
    rig.function("f", {"return run | store | call f"});
    rig.most_commands = 600'000;
    EXPECT_EQ(rig.of("call f"), Log{"no more commands"});
    Rig::Queue::Callback all;
    for (u32 i = 0; i < 300'000; ++i) all = rig.queue.both(rig.heard("one"), all);
    rig.log.clear();
    rig.queue.begin(rig.read("n 3"), {"a", true}, std::move(all));
    rig.queue.run(65536, 65536);
    EXPECT_EQ(rig.log.size(), 300'001u);
    EXPECT_EQ(rig.log.back(), "one = 3");
    EXPECT_TRUE(rig.queue.holds_nothing());
}

// What a line may spend is one thing for all of its stages and sources. A line that comes between - of a function it calls, of a
// command that runs one - has its own, and takes nothing of it.
TEST(RunQueue, ALineHasOnePurse) {
    Rig rig;
    EXPECT_EQ(rig.of("as 3 | pay 1 | pay 2"), (Log{"pay 1 each (7 left)", "a1: pay 2 (5 left)", "told = 1", "a2: pay 2 (3 left)",
                                                   "told = 1", "a3: pay 2 (1 left)", "told = 1"}));
    rig.function("f", {"pay 3", "pay 4", "return 1"});
    EXPECT_EQ(rig.of("as 2 | pay 1, nest call f"),
              (Log{"a1: pay 1, nest call f (9 left)", "told = 1", "a1': pay 3 (nobody asks) (7 left)",
                   "a1': pay 4 (nobody asks) (6 left)", "a2: pay 1, nest call f (8 left)", "told = 1",
                   "a2': pay 3 (nobody asks) (7 left)", "a2': pay 4 (nobody asks) (6 left)"}));
    EXPECT_EQ(rig.of("pay 1 | if f:f | pay 2"), (Log{"pay 1 each (9 left)", "a: pay 3 (nobody asks) (7 left)",
                                                     "a: pay 4 (nobody asks) (6 left)", "a: pay 2 (7 left)", "told = 1"}));
    // (...and one whose first source is run where the line stands, in the middle of a function that goes on behind it.)
    rig.function("g", {"as 2 | pay 1, nest pay 5", "pay 6"});
    EXPECT_EQ(rig.of("call g"), (Log{"a1: pay 1, nest pay 5 (nobody asks) (9 left)", "a1': pay 5 (nobody asks) (5 left)",
                                     "a2: pay 1, nest pay 5 (nobody asks) (8 left)", "a2': pay 5 (nobody asks) (5 left)",
                                     "a: pay 6 (nobody asks) (4 left)"}));
}

// The host may say that all of it is to end - the server stops -, wherever a run is: nobody is told anything more.
TEST(RunQueue, ARunCanBeStopped) {
    Rig rig;
    rig.function("ever", {"say x", "call ever"});
    rig.stops_after = 5;
    EXPECT_EQ(rig.of("call ever"), (Log{"a: say x (nobody asks)", "a: say x (nobody asks)"}));
    rig.stops_after = 2;
    EXPECT_EQ(rig.of("as 3 | say x"), (Log{"a1: say x", "told = 1"}));
    rig.stops_after = ~usize{0};
    EXPECT_EQ(rig.of("say x"), (Log{"a: say x", "told = 1"}));
}
