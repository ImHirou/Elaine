// SPDX-License-Identifier: GPL-3.0-or-later
// The order of a run held to vanilla's own classes: those of net.minecraft.commands.execution and .tasks, FunctionCommand's and
// ReturnCommand's (26.3) written out one by one as they stand - a queue of closures, which run_queue.hpp is not -, over the lines
// and the functions of run_rig.hpp. Both run what chance has put together, and have to write down the same.
//
// Where the two differ the test prints the functions and the line: read both in the jar (mcgen.py pseudo) before either is
// changed.
#include <deque>
#include <functional>
#include <random>

#include "run_rig.hpp"

using namespace run_rig;

namespace {

using Callback = std::function<void(bool, i32)>;  // CommandResultCallback; none: EMPTY

Callback chain(Callback first, Callback then) {
    if (!first) return then;
    if (!then) return first;
    return [=](bool success, i32 result) {
        first(success, result);
        then(success, result);
    };
}

struct Source {  // CommandSourceStack, with its callback
    std::string name;
    bool silent = true;
    Callback told;
};
struct Frame {
    i32 depth = 0;
    Callback back;                  // returnValueConsumer
    std::function<void()> discard;  // frameControl
};
struct Context;
using Action = std::function<void(Context&, const Frame&)>;  // EntryAction
struct Entry {                                               // CommandQueueEntry
    Frame frame;
    Action action;
};

struct Context {  // ExecutionContext
    Context(i32 commands, i32 forks, Rig& r, Log& l) : quota(commands), fork_limit(forks), rig(r), log(l) {}

    i32 quota;
    const i32 fork_limit;
    Rig& rig;
    Log& log;
    std::deque<Entry> queue;
    std::vector<Entry> fresh;  // newTopCommands
    i32 depth = 0;
    std::vector<std::unique_ptr<Line>> read;  // lines that a command has begun

    void next(Entry e) { fresh.push_back(std::move(e)); }  // queueNext
    std::function<void()> control(i32 d) {                 // createFrameControlForDepth: discardAtDepthOrHigher
        return [this, d] {
            while (!queue.empty() && queue.front().frame.depth >= d) queue.pop_front();
        };
    }
    Frame top_frame() {  // createTopFrame
        if (depth == 0) return {0, {}, [this] { queue.clear(); }};
        return {depth + 1, {}, control(depth + 1)};
    }
    void push() {  // pushNewCommands
        for (usize i = fresh.size(); i-- > 0;) queue.push_front(std::move(fresh[i]));
        fresh.clear();
    }
    void run() {  // runCommandQueue
        push();
        for (;;) {
            if (quota <= 0) {
                log.push_back("no more commands");
                break;
            }
            if (queue.empty()) return;
            const Entry e = std::move(queue.front());
            queue.pop_front();
            depth = e.frame.depth;
            e.action(*this, e.frame);
            push();
        }
        depth = 0;
    }
};

// ContinuationTask.schedule: one or two at once, else the first and, behind it, the task for the rest.
template <class T>
void schedule(Context& c, const Frame& f, std::vector<T> all, std::function<Entry(const Frame&, const T&)> wrap) {
    if (all.size() <= 2) {
        for (const T& one : all) c.next(wrap(f, one));
        return;
    }
    struct Task {
        std::vector<T> all;
        std::function<Entry(const Frame&, const T&)> wrap;
        usize index = 0;
    };
    const auto task = std::make_shared<Task>(Task{std::move(all), std::move(wrap)});
    struct Step {
        std::shared_ptr<Task> task;
        void operator()(Context& c, const Frame& f) const {
            c.next(task->wrap(f, task->all[task->index]));
            if (++task->index < task->all.size()) c.next({f, *this});
        }
    };
    c.next({f, Step{task}});
}

void build(Context& c, const Line* line, usize stage, const Source& original, std::vector<Source> sources, const Frame& f,
           bool forked, bool returns);

void fall_through(Context&, const Frame& f) {  // FallthroughTask
    if (f.back) f.back(false, 0);
    f.discard();
}

// CallFunction, of a function whose lines are run by `by`.
Action call(const Body* body, Callback told, bool returns_parent, const Source& by) {
    return [=](Context& c, const Frame& f) {
        --c.quota;
        const i32 depth = f.depth + 1;
        const Frame its{depth, told, returns_parent ? f.discard : c.control(depth)};
        std::vector<const Line*> lines;
        for (u32 i = 0; i < body->size(); ++i) lines.push_back(body->line(i));
        schedule<const Line*>(c, its, std::move(lines), [by](const Frame& frame, const Line* const& line) -> Entry {
            return {frame, [=](Context& x, const Frame& g) { build(x, line, 0, by, {by}, g, false, false); }};
        });
    };
}

// FunctionArgument.getFunctionCollection of the rig's: false, and what is wrong is said.
bool named(Context& c, std::string names, const Source& by, bool forked, std::vector<std::string>& out) {
    out.clear();
    for (usize space; !names.empty(); names = space == std::string::npos ? "" : names.substr(space + 1))
        space = names.find(' '), out.push_back(names.substr(0, space));
    if (out[0] == "-") out.clear();
    if (out.empty() || out[0] != "?") return true;
    if (!forked) c.log.push_back(by.name + " is told: unknown function");
    return false;
}
// CommandFunction.instantiate. Null: FunctionInstantiationException.
const Body* instantiated(Context& c, const std::string& name, const Source& by, bool forked) {
    if (name != "broken") return &c.rig.functions_.at(name);
    if (!forked) c.log.push_back(by.name + " is told: broken");
    return nullptr;
}

// FunctionCommand.FunctionCustomExecutor.runGuarded, in CustomCommandExecutor.WithErrorHandling.run.
void function_command(Context& c, const Line* line, const Source& by, const Frame& f, bool forked, bool returns) {
    std::vector<std::string> names;
    const auto failed = [&] {
        if (by.told) by.told(false, 0);
    };
    if (!named(c, line->command.substr(5), by, forked, names) || names.empty()) return failed();
    const Source inner{by.name, true, {}};
    const auto decorated = [&](const Body* body, Callback told) -> Callback {  // decorateOutputIfNeeded
        if (by.silent) return told;
        return [log = &c.log, what = by.name + " is told of " + body->called, told](bool success, i32 result) {
            log->push_back(what + " = " + (success ? std::to_string(result) : std::string("failed")));
            if (told) told(success, result);
        };
    };
    if (returns) {  // queueFunctionsAsReturn
        const Callback out = chain(by.told, f.back);
        for (const std::string& name : names) {
            const Body* const body = instantiated(c, name, by, forked);
            if (!body) return failed();
            c.next({f, call(body, decorated(body, out), true, inner)});
        }
        return c.next({f, &fall_through});
    }
    if (names.size() == 1 || !by.told) {  // queueFunctionsNoReturn
        for (const std::string& name : names) {
            const Body* const body = instantiated(c, name, by, forked);
            if (!body) return failed();
            c.next({f, call(body, decorated(body, by.told), false, inner)});
        }
        return;
    }
    struct Accumulator {
        bool any = false;
        i32 sum = 0;
    };
    const auto all = std::make_shared<Accumulator>();
    const Callback adds = [all](bool, i32 result) { all->any = true, all->sum += result; };
    for (const std::string& name : names) {
        const Body* const body = instantiated(c, name, by, forked);
        if (!body) return failed();
        c.next({f, call(body, decorated(body, adds), false, inner)});
    }
    c.next({f, [all, told = by.told](Context&, const Frame&) {
                if (all->any) told(true, all->sum);
            }});
}

// ExecuteCommand.execute, over ContextChain.runExecutable: the callback first, and then what was thrown is said.
void command(Context& c, const Line* line, const Source& by, bool forked) {
    --c.quota;
    const std::string& what = line->command;
    c.log.push_back(by.name + ": " + what + (by.told ? "" : " (nobody asks)"));
    if (what == "fail") {
        if (by.told) by.told(false, 0);
        if (!forked) c.log.push_back(by.name + " is told: it cannot be done");
        return;
    }
    if (what.starts_with("nest ")) {  // Commands.executeCommandInContext, where there is a context
        std::string begun = what.substr(5);
        for (usize at; (at = begun.find(';')) != std::string::npos;) begun.replace(at, 1, " | ");
        const Source its{by.name + "'", true, {}};
        if (begun.starts_with("call ")) {
            c.next({c.top_frame(), call(&c.rig.functions_.at(begun.substr(5)), {}, false, its)});
        } else {
            const Line* const read = c.read.emplace_back(std::make_unique<Line>(begun)).get();
            c.next({c.top_frame(), [=](Context& x, const Frame& f) { build(x, read, 0, its, {its}, f, false, false); }});
        }
    }
    if (by.told) by.told(true, what.starts_with("n ") ? std::stoi(what.substr(2)) : 1);
}

// BuildContexts.execute
void build(Context& c, const Line* line, usize stage, const Source& original, std::vector<Source> sources, const Frame& f,
           bool forked, bool returns) {
    for (; stage < line->before.size(); ++stage) {
        const Line::Stage& s = line->before[stage];
        forked |= s.forks;
        if (s.way == Way::kPass) continue;
        if (s.way == Way::kReturnRun) {  // ReturnFromCommandCustomModifier
            if (sources.empty()) {
                if (returns) c.next({f, &fall_through});
                return;
            }
            f.discard();
            return c.next({f, [=](Context& x, const Frame& g) {
                               build(x, line, stage + 1, original, sources, g, forked, true);  // Continuation
                           }});
        }
        if (s.way == Way::kIfFunction) {  // ExecuteIfFunctionCustomModifier: scheduleFunctionConditionsAndTest
            std::vector<std::string> names;
            if (!named(c, s.what.substr(s.what.find(':') + 1), original, forked, names) || names.empty()) return;
            std::vector<const Body*> bodies;
            for (const std::string& name : names) {
                const Body* const body = instantiated(c, name, original, forked);
                if (!body) break;
                bodies.push_back(body);
            }
            const bool wanted = s.what.starts_with("if");
            const auto kept = std::make_shared<std::vector<Source>>();
            for (const Source& by : sources) {
                const Source inner{by.name, true, {}};
                const Callback pick = [=](bool, i32 result) {
                    if ((result != 0) == wanted) kept->push_back(by);
                };
                c.next({f, [=](Context& x, const Frame& g) {  // IsolatedCall
                            const i32 depth = g.depth + 1;
                            const Frame its{depth, pick, x.control(depth)};
                            for (const Body* const body : bodies) x.next({its, call(body, pick, true, inner)});
                            x.next({its, &fall_through});
                        }});
            }
            return c.next(
                {f, [=](Context& x, const Frame& g) { build(x, line, stage + 1, original, *kept, g, forked, returns); }});
        }
        --c.quota;
        std::vector<Source> next;
        for (const Source& by : sources) {
            if (s.what == "wrong" || s.what == "wrongs") {
                if (forked) continue;
                c.log.push_back(by.name + " is told: wrong");
                return;
            }
            if (s.what == "store") {
                next.push_back(by);
                next.back().told = chain(by.told, [log = &c.log](bool success, i32 result) {
                    log->push_back("stored = " + (success ? std::to_string(result) : std::string("failed")));
                });
                continue;
            }
            const i32 n = s.what.starts_with("as ") || s.what.starts_with("copies ")
                              ? std::stoi(s.what.substr(s.what.find(' ') + 1))
                          : s.what.starts_with("if ") ? by.name.find(s.what.substr(3)) != std::string::npos
                                                      : 1;
            if (static_cast<i32>(next.size()) + n >= c.fork_limit) {
                if (!forked) c.log.push_back(original.name + " is told: too many");
                return;
            }
            for (i32 i = 1; i <= n; ++i) {
                next.push_back(by);
                if (s.what.starts_with("as ")) next.back().name += std::to_string(i);
            }
        }
        sources = std::move(next);
    }
    if (sources.empty()) {
        if (returns) c.next({f, &fall_through});
        return;
    }
    if (line->last == End::kReturn || line->last == End::kReturnFail) {  // ReturnValueCustomExecutor, ReturnFailCustomExecutor
        const bool good = line->last == End::kReturn;
        for (const Source& by : sources) {
            if (by.told) by.told(good, good ? line->number : 0);
            if (f.back) f.back(good, good ? line->number : 0);
            f.discard();
        }
        return;
    }
    if (line->last == End::kFunction) {
        for (const Source& by : sources) function_command(c, line, by, f, forked, returns);
        return;
    }
    if (returns) {
        Source first = sources[0];
        first.told = chain(first.told, f.back);
        sources = {first};
    }
    schedule<Source>(c, f, std::move(sources), [=](const Frame& g, const Source& by) -> Entry {
        return {g, [=](Context& x, const Frame&) { command(x, line, by, forked); }};
    });
}

// What chance puts together, of all that a line of the rig may be.
struct Dice {
    std::mt19937 bits;
    explicit Dice(u32 seed) : bits(seed) {}
    i32 up_to(i32 n) { return static_cast<i32>(bits() % static_cast<u32>(n)); }

    std::string function(i32 functions) { return up_to(20) == 0 ? "broken" : "f" + std::to_string(up_to(functions)); }
    std::string stage(i32 functions) {
        switch (up_to(13)) {
            case 0: return "as 2";
            case 1: return "as 3";
            case 2: return "if " + std::to_string(1 + up_to(3));
            case 3: return "pass";
            case 4: return "run";
            case 5:
            case 6: return "return run";
            case 7: return "wrongs";
            case 8: return up_to(4) ? "store" : "wrong";
            case 9: return "copies " + std::to_string(up_to(3));
            case 10: return "store";
            default:
                return std::string(up_to(2) ? "if" : "unless") + " f:" + function(functions) +
                       (up_to(2) ? " " + function(functions) : std::string());
        }
    }
    std::string command(i32 functions) {
        switch (up_to(13)) {
            case 0: return "say x";
            case 1: return "n " + std::to_string(up_to(9));
            case 2: return "fail";
            case 3: return "return " + std::to_string(up_to(4));
            case 4: return "return fail";
            case 5: return "nest call f" + std::to_string(up_to(functions));
            case 6: return "nest return 3";
            case 7: return "nest as 2;say n";
            case 8: return "nest return run;call f" + std::to_string(up_to(functions));
            case 9: return "call ?";
            default: {
                std::string all = "call";
                for (i32 n = 1 + up_to(3); n > 0; --n) all += " " + function(functions);
                return all;
            }
        }
    }
    std::string line(i32 functions) {
        std::string all;
        for (i32 n = up_to(4); n > 0; --n) all += stage(functions) + " | ";
        return all + command(functions);
    }
};

}  // namespace

TEST(RunVanilla, WhateverIsRunIsRunInItsOrder) {
    Dice dice(20261226);
    usize lines = 0, ended = 0;
    for (u32 round = 0; round < 20'000; ++round) {
        Rig rig;
        std::string all;
        const i32 functions = 2 + dice.up_to(4);
        for (i32 i = 0; i < functions; ++i) {
            const std::string name = "f" + std::to_string(i);
            Body& body = rig.functions_[name];
            body.called = name;
            for (i32 n = dice.up_to(6); n > 0; --n) {
                body.lines.push_back(std::make_unique<Line>(dice.line(functions)));
                all += name + ": " + body.lines.back()->words + "\n";
            }
        }
        const std::string typed = dice.line(functions);
        rig.most_commands = dice.up_to(3) ? 300 : 1 + dice.up_to(40);
        rig.most_forks = dice.up_to(4) ? 1000 : 1 + dice.up_to(6);
        const bool silent = dice.up_to(2) != 0;
        const Log ours = rig.of(typed, "a", silent);

        Log theirs;
        Context c(rig.most_commands, rig.most_forks, rig, theirs);
        const Line line(typed);
        const Source by{"a", silent, [&theirs](bool success, i32 result) {
                            theirs.push_back("told = " + (success ? std::to_string(result) : std::string("failed")));
                        }};
        c.next({c.top_frame(), [&](Context& x, const Frame& f) { build(x, &line, 0, by, {by}, f, false, false); }});
        c.run();

        lines += ours.size();
        ended += !ours.empty() && ours.back() == "no more commands";
        ASSERT_EQ(ours, theirs) << "round " << round << ", " << rig.most_commands << " commands, " << rig.most_forks << " forks, "
                                << (silent ? "silent" : "heard") << "\n"
                                << all << typed;
    }
    // (Chance has put together enough to say something.)
    EXPECT_GT(lines, 100'000u);
    EXPECT_GT(ended, 1'500u);
}
