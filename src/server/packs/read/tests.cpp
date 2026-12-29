// SPDX-License-Identifier: GPL-3.0-or-later
// The tests that packs bring and the environments they run in: `test_environment/*.json` (TestEnvironmentDefinition.DIRECT_CODEC)
// and `test_instance/*.json` (GameTestInstance.DIRECT_CODEC, TestData.CODEC) - docs/conventions/game-tests.md, "The runner".
//
// Both by one reader: a test holds its environment, whether that is named or written out where it stands. An environment may name
// one whose file is read behind its own, so there is an object for each before the first is read, and whether one is made of
// itself, or of more than it may be, is asked when all have been.
#include <yyjson.h>

#include <algorithm>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "server/clock.hpp"
#include "server/game_mode.hpp"
#include "server/game_rules.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"
#include "server/tests/registry.hpp"

namespace server::packs {

namespace {

constexpr std::string_view kEnvironments = "test_environment", kTests = "test_instance";
constexpr u32 kDeepest = 64;  // environments in one another

using Environment = std::shared_ptr<TestEnvironment>;

struct Environments {
    const Reading& r;
    std::vector<Environment> all;  // by the numbers of their registry
    enum State : u8 { kUnread, kLooksAt, kGood, kWrong };
    std::unordered_map<const TestEnvironment*, State> states;

    explicit Environments(const Reading& reading) : r(reading) {
        for (u32 i = 0; i < r.numbers.of(kEnvironments).count() && keep(sizeof(TestEnvironment)); ++i)
            all.push_back(std::make_shared<TestEnvironment>());
    }
    // (Two that name one another hold one another as well.)
    ~Environments() {
        for (const Environment& e : all)
            if (states[e.get()] != kGood) e->all.clear();
    }

    // What is kept is asked for (Allowance): where it is refused the pack is, and nothing more of it is read.
    bool keep(usize bytes) const { return r.files.may().keep(bytes); }

    // TestEnvironmentDefinition.CODEC, of a value: the name of one, or one that is written out. `name`: Holder.getRegisteredName.
    Environment held(Record& in, Record::Both at, std::string& name, std::string& why, u32 deep) {
        if (yyjson_is_str(at.json)) {
            const u32 number = in.entry_of(at.json, kEnvironments);
            if (number >= all.size()) return nullptr;
            Record::is_id(at.json, name);
            return all[number];
        }
        name = kUnregistered;
        if (!keep(sizeof(TestEnvironment) + 64)) return in.no(r.files.may().why()), nullptr;
        auto made = std::make_shared<TestEnvironment>();
        Record its(r, at.json, at.tag, why);
        read(its, *made, why, deep + 1);
        if (!its.good()) in.no(why);
        return made;
    }

    void read(Record& in, TestEnvironment& out, std::string& why, u32 deep) {
        static constexpr std::string_view kKinds[] = {
            "minecraft:all_of",     "minecraft:clock_time",          "minecraft:difficulty", "minecraft:function",
            "minecraft:game_rules", "minecraft:timeline_attributes", "minecraft:weather"};
        const std::string kind = in.id("type");
        if (!in.good()) return;
        const auto at = std::find(std::begin(kKinds), std::end(kKinds), kind);
        if (at == std::end(kKinds))
            return void(in.no("Unknown registry key in minecraft:test_environment_definition_type: " + kind));
        if (deep > kDeepest) return void(in.no("it lies deeper in others than any is read"));
        out.kind = static_cast<TestEnvironment::Kind>(at - std::begin(kKinds));
        switch (out.kind) {
            case TestEnvironment::kAllOf:
                for (const Record::Both& one : in.elements("definitions")) {
                    std::string name;
                    if (Environment its = held(in, one, name, why, deep); in.good()) out.all.push_back(std::move(its));
                }
                break;
            case TestEnvironment::kClockTime: {
                const std::string clock = in.id("clock");
                out.time = in.whole("time", 0);  // ExtraCodecs.NON_NEGATIVE_INT
                if (!in.good()) break;
                out.clock = find_clock(clock);
                if (out.clock == ~0u) in.no("there is no world clock " + clock);
                break;
            }
            case TestEnvironment::kDifficulty: out.difficulty = static_cast<u8>(in.one_of("difficulty", kDifficultyNames)); break;
            case TestEnvironment::kFunctions:  // (whether there is such a function is asked when it is to run)
                out.setup = in.id_or("setup", ""), out.teardown = in.id_or("teardown", "");
                break;
            case TestEnvironment::kGameRules: in.within("rules", [&](Record& rules) { read_rules(in, rules, out); }); break;
            case TestEnvironment::kTimelines:
                for (const Record::Both& one : in.elements("timelines")) {
                    std::string id;
                    const u32 timeline = Record::is_id(one.json, id) ? find_timeline(id) : ~0u;
                    if (timeline != ~0u && out.timelines.size() < TestEnvironment::kMostInOne)
                        out.timelines.push_back(timeline);
                    else
                        in.no("there is no timeline " + id);
                }
                break;
            case TestEnvironment::kWeather: {
                static constexpr std::string_view kNames[] = {"clear", "rain", "thunder"};
                out.weather = static_cast<TestEnvironment::Weather>(in.one_of("weather", kNames));
                break;
            }
        }
    }

    // GameRuleMap.CODEC: by the rule's name, what a rule of its kind may be.
    static void read_rules(Record& in, Record& rules, TestEnvironment& out) {
        usize i, n;
        yyjson_val *key, *value;
        yyjson_obj_foreach(in.json("rules"), i, n, key, value) {
            std::string id;
            const std::string name(yyjson_get_str(key), yyjson_get_len(key));
            u32 row = 0;
            if (Record::is_id(key, id))
                while (row < std::size(kGameRules) && "minecraft:" + std::string(kGameRules[row].name) != id) ++row;
            if (id.empty() || row == std::size(kGameRules))
                return void(rules.no("Unknown registry key in minecraft:game_rule: " + name));
            const GameRuleRow& of = kGameRules[row];
            const i32 is = of.flag ? rules.flag(name) : rules.whole(name);
            if (!rules.good()) return;
            if (!of.flag && (is < of.least || is > of.most))  // (ExtraCodecs.inRange, in the words of Guava's Range)
                return void(rules.no("Value must be within range [" + std::to_string(of.least) + ".." +
                                     (of.most == INT32_MAX ? "+\u221e)" : std::to_string(of.most) + "]") + ": " +
                                     std::to_string(is)));
            out.rules.emplace_back(row, is);
        }
        std::ranges::sort(out.rules);
    }

    // Whether one is what it is to be, now that all have been read: `of_all`. False, with `why`.
    bool good(TestEnvironment& e, std::string& why, u32 deep = 0) {
        State& state = states[&e];
        if (state == kGood) return true;
        if (state == kWrong) return why = "it names one that is wrong", false;
        if (state == kLooksAt) return why = "it is made of itself", false;
        if (deep > kDeepest) return why = "it lies deeper in others than any is read", false;
        state = kLooksAt;  // (a map's values stay where they are)
        u32 of_all = 1;
        bool ok = true;
        for (usize i = 0; ok && i < e.all.size(); ++i) {
            TestEnvironment& one = const_cast<TestEnvironment&>(*e.all[i]);  // (they are this reader's own until it is through)
            ok = good(one, why, deep + 1);
            of_all += one.of_all;
            // (One of two of the one before it, and that of two: it doubles.)
            if (ok && of_all > TestEnvironment::kMostInOne) why = "it is made of more environments than are read", ok = false;
        }
        e.of_all = of_all;
        states[&e] = ok ? kGood : kWrong;
        return ok;
    }
};

bool read_test(Environments& environments, BatchNumbers& batches, Record& in, TestInstance& out, std::string& why) {
    const std::string type = in.id("type");
    if (!in.good()) return false;
    if (type == "minecraft:function")  // FunctionGameTestInstance.CODEC. (Whether there is one is asked when it is to run.)
        out.function = in.id("function");
    else if (type != "minecraft:block_based")
        return in.no("Unknown registry key in minecraft:test_instance_type: " + type);
    static constexpr std::string_view kTurns[] = {"none", "clockwise_90", "180", "counterclockwise_90"};
    if (!in.has("environment")) return in.no("No key environment");
    const Environment with = environments.held(in, {in.json("environment"), in.tag("environment")}, out.environment, why, 0);
    if (!in.good() || !with) return false;
    if (!environments.good(*with, why)) return false;
    out.with = with;
    out.batch = batches.of(out.environment, *with);
    out.dimension = in.id_or("dimension", "minecraft:overworld");
    out.structure = in.id("structure");
    out.max_ticks = in.whole("max_ticks", 1);
    out.setup_ticks = in.whole_or("setup_ticks", 0, 0);
    out.required = in.flag_or("required", true);
    out.rotation = in.one_of_or("rotation", kTurns, 0);
    out.manual_only = in.flag_or("manual_only", false);
    out.max_attempts = in.whole_or("max_attempts", 1, 1);
    out.required_successes = in.whole_or("required_successes", 1, 1);
    out.sky_access = in.flag_or("sky_access", false);
    out.padding = in.whole_or("padding", 0, 0, 128);
    return in.good();
}

}  // namespace

void read_tests(const Reading& r, Once& out) {
    if (!r.wants(kEnvironments) && !r.wants(kTests)) return;
    Environments environments(r);
    struct File {
        std::string id;
        const Resources::Resource* file;
        TestEnvironment* what;
    };
    std::vector<File> read;
    r.each(kEnvironments, [&](const Element& e, std::string& why) {
        const u32 number = r.numbers.of(kEnvironments).find(e.id);
        if (number >= environments.all.size()) return why = "it has no number", false;
        TestEnvironment& its = *environments.all[number];
        its.name = e.id;
        environments.states[&its] = Environments::kWrong;  // (until it is read)
        Record in(r, e, why);
        environments.read(in, its, why, 0);
        if (!in.good()) return false;
        environments.states[&its] = Environments::kUnread;
        read.push_back({std::string(e.id), &e.file, &its});
        return true;
    });
    for (const File& f : read)
        if (std::string why; !environments.good(*f.what, why)) r.problems.wrong(kEnvironments, *f.file, f.id, why);
    auto made = std::make_shared<std::vector<TestInstance>>();
    BatchNumbers batches;
    r.each(kTests, [&](const Element& e, std::string& why) {
        TestInstance test;
        test.id = e.id;
        Record in(r, e, why);
        if (!read_test(environments, batches, in, test, why)) return false;
        if (!environments.keep(sizeof(TestInstance) + 2 * (test.id.size() + test.structure.size() + test.function.size())))
            return why = r.files.may().why(), false;
        made->push_back(std::move(test));
        return true;
    });
    out.tests = std::move(made);
}

}  // namespace server::packs
