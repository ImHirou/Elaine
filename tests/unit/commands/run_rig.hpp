// SPDX-License-Identifier: GPL-3.0-or-later
// Lines of a few words, and a host for the queue of a run (server/commands/run_queue.hpp) that writes down what is done:
// run_queue_test.cpp, run_vanilla_test.cpp.
#pragma once

#include <gtest/gtest.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "server/commands/run_queue.hpp"

namespace run_rig {

using namespace server;
using run::Came;
using run::End;
using run::Way;

// A line: stages with " | " between them, and a command behind the last.
//
//   as 3          three of each: "a" becomes "a1", "a2", "a3" (fork); copies 3: ...called the same
//   if x          those whose name has an x in it go on (fork)
//   pass          the same one (redirect)
//   wrong         a stage that fails (redirect), wrongs: ...that forks
//   store         what it comes to is written down as well (redirect: `execute store`)
//   pay 2         so much for each of them, of the ten that a line has (redirect)
//   run           nothing: `run`
//   return run
//   if f:name     those for whom the function returns a number go on; unless f:name
//
//   say x         done, and comes to 1; n 7: comes to 7
//   fail          cannot be done
//   throw         what no line is meant to come to: the run is over
//   return 5, return fail
//   call f g      `function`, of a tag that holds these
//   trace f g     `debug function`, of the same
//   nest line; nest call f     something that runs a line, or a function, from inside a command: with `;` for its " | "
//   pay 2; pay 2, nest line    so much of what the line has, and what is left of it - and then that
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
        else if (rest.starts_with("trace "))
            last = End::kTrace;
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
    using Line = const run_rig::Line*;
    using Body = const run_rig::Body*;
    struct Write {
        std::vector<std::string>* into = nullptr;
        std::string what;
        void clear() { into = nullptr; }
    };
    struct Purse {
        i32 left = 10;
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
    std::string wrong_;
    usize stops_after = ~usize{0};  // so many commands and stages, and all of it is to end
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
        if (c) c->write = {&log, who};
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
    std::string pay(const std::string& what, usize times) {
        queue.purse().left -= std::stoi(what.substr(4)) * static_cast<i32>(times);
        return " (" + std::to_string(queue.purse().left) + " left)";
    }
    bool modify(const Line* l, u32 stage, std::vector<Runner>& who, const Runner& original, bool forked, usize most) {
        const std::string& s = l->before[stage].what;
        if (s.starts_with("pay ")) return log.push_back(s + " each" + pay(s, who.size())), true;
        std::vector<Runner> next;
        for (const Runner& r : who) {
            if (s == "wrong" || s == "wrongs") {
                if (forked) continue;
                log.push_back(r.source.name + " is told: wrong");
                return false;
            }
            if (s == "store") {
                Queue::Callback stores = heard("stored");
                if (!stores) return true;  // (no more room)
                next.push_back(r);
                next.back().told = queue.both(r.told, stores);
                continue;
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
        std::string c = l->command;
        log.push_back(by.name + ": " + c + (wanted ? "" : " (nobody asks)"));
        if (c.starts_with("pay ")) {
            log.back() += pay(c, 1);
            if (const usize then = c.find(", "); then != std::string::npos) c = c.substr(then + 2);
        }
        if (c == "fail") {
            if (!forked) wrong_ = by.name + " is told: it cannot be done";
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
    // ---- `debug function`: who follows is made by `follows`, once a run.
    std::function<std::unique_ptr<run::Tracer>()> follows;
    bool traces(const Line* l, const Source& by, bool forked, bool returns, Types::Write& write) {
        if (returns || queue.tracer()) {
            if (queue.tracer()) queue.tracer()->on_error("no");
            if (!forked) log.push_back(by.name + (returns ? " is told: not behind return run" : " is told: followed already"));
            return false;
        }
        if (!functions(l, l->stages(), by, forked)) return false;
        queue.trace(follows());
        write = {&log, by.name + " is told of what was followed"};
        return true;
    }
    const Body* traced(u32 i, const Source& by, Types::Write&) { return function(i, by, false); }
    Source followed(const Source& s) const { return {s.name + "*", s.silent}; }
    bool hears(const Source& s) const { return !s.silent; }
    void report(Types::Write& write, const Source& s, const Body* f) { write = {&log, s.name + " is told of " + f->called}; }
    void write(Types::Write& w, bool success, i32 result) {
        w.into->push_back(w.what + " = " + (success ? std::to_string(result) : std::string("failed")));
    }
    void say_wrong(const Source&) {
        if (!wrong_.empty()) log.push_back(std::exchange(wrong_, {}));
    }
    bool stops(usize) { return stops_after-- == 0; }
    void out_of_commands() { log.push_back("no more commands"); }
    void out_of_room() { log.push_back("no more room"); }
};

using Log = std::vector<std::string>;

}  // namespace run_rig
