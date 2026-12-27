// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/tests/registry.hpp"

#include <algorithm>
#include <memory>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "proto/gen/current.hpp"

#include PROTO_GEN_BLOCK_INFO_HPP

namespace server {

using text::Text;

namespace {

// The tests, and where each is by its name.
struct Tests {
    std::vector<TestInstance> all;
    std::unordered_map<std::string_view, u32> by_name;

    explicit Tests(std::vector<TestInstance> of) : all(std::move(of)) {
        for (u32 i = 0; i < all.size(); ++i) by_name.emplace(all[i].id, i);
    }
};

std::vector<TestInstance> of_the_jar() {
    std::vector<TestInstance> out;
    BatchNumbers batches;
    for (const proto::gen::test_instance::Test& t : proto::gen::test_instance::kTests) {
        TestInstance& one = out.emplace_back();  // (its environment is `minecraft:default`, which is all of nothing: gen.py)
        one.id = t.name, one.function = t.function, one.environment = t.environment, one.dimension = t.dimension;
        one.structure = t.structure, one.max_ticks = t.max_ticks, one.setup_ticks = t.setup_ticks, one.required = t.required;
        one.rotation = t.rotation, one.manual_only = t.manual_only, one.max_attempts = t.max_attempts;
        one.required_successes = t.required_successes, one.sky_access = t.sky_access, one.padding = t.padding;
        one.batch = batches.of(one.environment, *one.with);
    }
    return out;
}
std::unique_ptr<Tests>& tests() {
    static std::unique_ptr<Tests> all = std::make_unique<Tests>(of_the_jar());
    return all;
}

}  // namespace

std::span<const TestInstance> all_tests() { return tests()->all; }
void set_tests(std::vector<TestInstance> all) { tests() = std::make_unique<Tests>(std::move(all)); }

const TestInstance* find_test(std::string_view id) {
    const Tests& t = *tests();
    const auto at = t.by_name.find(id);
    return at == t.by_name.end() ? nullptr : &t.all[at->second];
}

u32 BatchNumbers::of(std::string_view name, const TestEnvironment& e) {
    std::string key(name);
    if (name == kUnregistered) key += written_out(e);
    return all_.try_emplace(std::move(key), static_cast<u32>(all_.size())).first->second;
}

std::string written_out(const TestEnvironment& e) {
    std::string out = std::to_string(e.kind) + "(";
    switch (e.kind) {
        case TestEnvironment::kAllOf:
            for (const auto& one : e.all) out += (one->name.empty() ? written_out(*one) : one->name) + ",";
            break;
        case TestEnvironment::kClockTime: out += std::to_string(e.clock) + " " + std::to_string(e.time); break;
        case TestEnvironment::kDifficulty: out += std::to_string(e.difficulty); break;
        case TestEnvironment::kFunctions: out += e.setup + " " + e.teardown; break;
        case TestEnvironment::kGameRules:
            for (const auto& [rule, value] : e.rules) out += std::to_string(rule) + "=" + std::to_string(value) + ",";
            break;
        case TestEnvironment::kTimelines:
            for (const u32 t : e.timelines) out += std::to_string(t) + ",";
            break;
        case TestEnvironment::kWeather: out += std::to_string(e.weather); break;
    }
    return out + ")";
}

// FilenameUtils.wildcardMatch: a word behind a star is tried where it is found first, and where it is found next when what
// follows does not fit. (Many words over a long name would be tried for ever: so many steps, and it is none.)
bool test_matches(std::string_view id, std::string_view pattern) {
    std::string whole;
    if (pattern.find(':') == std::string_view::npos) pattern = whole = "minecraft:" + std::string(pattern);
    std::vector<std::string_view> tokens;  // splitOnTokens: "*" and "?" by themselves, stars in a row as one, and what is between
    for (usize at = 0; at < pattern.size();) {
        const char c = pattern[at];
        const usize end = c == '*' || c == '?' ? at + 1 : std::min(pattern.find_first_of("*?", at), pattern.size());
        if (c != '*' || at == 0 || pattern[at - 1] != '*') tokens.push_back(pattern.substr(at, end - at));
        at = end;
    }
    std::vector<std::pair<usize, usize>> backtrack;
    bool any = false;
    usize text = 0, token = 0;
    u32 steps = 100'000;
    do {
        if (!backtrack.empty()) {
            std::tie(token, text) = backtrack.back();
            backtrack.pop_back();
            any = true;
        }
        for (; token < tokens.size(); ++token) {
            if (steps-- == 0) return false;
            const std::string_view t = tokens[token];
            if (t == "?") {
                if (++text > id.size()) break;
                any = false;
            } else if (t == "*") {
                any = true;
                if (token == tokens.size() - 1) text = id.size();
            } else {
                if (any) {
                    text = id.find(t, text);
                    if (text == std::string_view::npos) break;
                    if (const usize next = id.find(t, text + 1); next != std::string_view::npos)
                        backtrack.emplace_back(token, next);
                } else if (!id.substr(std::min(text, id.size())).starts_with(t)) {
                    break;
                }
                text += t.size();
                any = false;
            }
        }
        if (token == tokens.size() && text == id.size()) return true;
    } while (!backtrack.empty());
    return false;
}

namespace {

// GameTestInstance.descriptionRow: "<key>: <value>" (the value blue), and a line's end.
Text row(std::string_view key, Text value) {
    return std::move(Text::translatable(key).arg(std::move(value.color(text::Color::kBlue)))).append("\n");
}
Text row(std::string_view key, std::string_view value) { return row(key, Text::literal(value)); }

}  // namespace

// describeType, of a function its name (FunctionGameTestInstance.describe), then describeInfo - its structure, its batch and its
// dimension -: each a row appended to the one before it, as vanilla builds it.
Text describe(const TestInstance& t) {
    Text info = row("test_instance.description.structure", t.structure);
    info.append(row("test_instance.description.batch", t.environment));
    info.append(row("test_instance.description.dimension", t.dimension));
    const bool blocks = t.function.empty();
    Text out = row("test_instance.description.type",
                   Text::translatable(blocks ? "test_instance.type.block_based" : "test_instance.type.function"));
    if (!blocks) out.append(row("test_instance.description.function", t.function));
    out.append(std::move(info));
    return out;
}

}  // namespace server
