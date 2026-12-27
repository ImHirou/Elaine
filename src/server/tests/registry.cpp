// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/tests/registry.hpp"

#include <vector>

#include "proto/gen/current.hpp"

#include PROTO_GEN_BLOCK_INFO_HPP

namespace server {

using text::Text;

namespace {

std::vector<TestInstance> of_the_jar() {
    std::vector<TestInstance> out;
    for (const proto::gen::test_instance::Test& t : proto::gen::test_instance::kTests) {
        TestInstance& one = out.emplace_back();  // (its environment is `minecraft:default`, which is all of nothing: gen.py)
        one.id = t.name, one.function = t.function, one.environment = one.batch = t.environment, one.dimension = t.dimension;
        one.structure = t.structure, one.max_ticks = t.max_ticks, one.setup_ticks = t.setup_ticks, one.required = t.required;
        one.rotation = t.rotation, one.manual_only = t.manual_only, one.max_attempts = t.max_attempts;
        one.required_successes = t.required_successes, one.sky_access = t.sky_access, one.padding = t.padding;
    }
    return out;
}
std::vector<TestInstance>& tests() {
    static std::vector<TestInstance> all = of_the_jar();
    return all;
}

}  // namespace

std::span<const TestInstance> all_tests() { return tests(); }
void set_tests(std::vector<TestInstance> all) { tests() = std::move(all); }

const TestInstance* find_test(std::string_view id) {
    for (const TestInstance& t : all_tests())
        if (t.id == id) return &t;
    return nullptr;
}

std::string written_out(const TestEnvironment& e) {
    std::string out = std::to_string(e.kind) + "(";
    switch (e.kind) {
        case TestEnvironment::kAllOf:
            for (const auto& one : e.all) out += written_out(*one) + ",";
            break;
        case TestEnvironment::kClockTime: out += std::to_string(e.clock) + " " + std::to_string(e.time); break;
        case TestEnvironment::kDifficulty: out += std::to_string(e.difficulty); break;
        case TestEnvironment::kFunctions: out += e.setup + " " + e.teardown; break;
        case TestEnvironment::kGameRules:
            for (const auto& [rule, value] : e.rules) out += std::to_string(rule) + "=" + std::to_string(value) + ",";
            break;
        case TestEnvironment::kTimelines: out += std::to_string(e.timelines); break;
        case TestEnvironment::kWeather: out += std::to_string(e.weather); break;
    }
    return out + ")";
}

// (A star is tried at the least it can be, and is a character longer each time what follows it does not fit.)
bool test_matches(std::string_view id, std::string_view pattern) {
    std::string whole;
    if (pattern.find(':') == std::string_view::npos) pattern = whole = "minecraft:" + std::string(pattern);
    usize at = 0, p = 0, star = std::string_view::npos, from = 0;
    while (at < id.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++, from = at;
        } else if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == id[at])) {
            ++p, ++at;
        } else if (star != std::string_view::npos) {
            p = star + 1, at = ++from;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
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
