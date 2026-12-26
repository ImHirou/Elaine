// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/tests/registry.hpp"

#include <vector>

#include "proto/gen/current.hpp"

#include PROTO_GEN_BLOCK_INFO_HPP

namespace server {

using text::Text;

std::span<const TestInstance> all_tests() {
    static const std::vector<TestInstance> all = [] {
        std::vector<TestInstance> out;
        for (const proto::gen::test_instance::Test& t : proto::gen::test_instance::kTests)
            out.push_back({t.name, t.function, t.environment, t.dimension, t.structure, t.max_ticks, t.setup_ticks, t.required,
                           t.rotation, t.manual_only, t.max_attempts, t.required_successes, t.sky_access, t.padding});
        return out;
    }();
    return all;
}

const TestInstance* find_test(std::string_view id) {
    for (const TestInstance& t : all_tests())
        if (t.id == id) return &t;
    return nullptr;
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
