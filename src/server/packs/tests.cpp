// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/tests.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <utility>

#include "base/log.hpp"
#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "proto/identifier.hpp"
#include "server/clock.hpp"
#include "server/game_mode.hpp"
#include "server/game_rules.hpp"
#include "server/packs/json.hpp"

namespace server::packs {

namespace {

constexpr std::string_view kEnvironments = "test_environment", kTests = "test_instance", kJson = ".json";
constexpr u64 kJsonByteSteps = 8, kJsonByteKept = 16, kEntryKept = 1024;  // of an Allowance, as server/packs/reader.cpp has them
constexpr u32 kDeepest = 64;                                              // environments in one another

bool no(std::string& why, std::string what) {
    why = std::move(what);
    return false;
}

// Identifier.CODEC, ResourceKey.codec: in full. Empty: it is none.
std::string identifier_of(nbt::Tag tag) {
    proto::Identifier id;
    if (tag.type != nbt::kString) return {};
    const std::string text = nbt::to_utf8(tag.str());
    if (!proto::parse_identifier(text, id)) return {};
    return std::string(id.ns) + ":" + std::string(id.path);
}
bool identifier(nbt::Tag in, std::string_view key, std::string& out, std::string& why) {
    out = identifier_of(in.get(key));
    return !out.empty() || no(why, in.get(key) ? "not an identifier: " + std::string(key) : "No key " + std::string(key));
}

// Codec.INT within bounds, a field that may be left out where there is a value for that.
bool whole(nbt::Tag in, std::string_view key, const i32* fallback, i32 least, i32 most, i32& out, std::string& why) {
    const nbt::Tag t = in.get(key);
    if (!t) return fallback ? (out = *fallback, true) : no(why, "No key " + std::string(key));
    if (!t.numeric()) return no(why, "Not a number: " + std::string(key));
    out = t.int_value();
    return (out >= least && out <= most) ||
           no(why, "Value " + std::to_string(out) + " outside of range [" + std::to_string(least) + ":" + std::to_string(most) +
                       "]: " + std::string(key));
}
bool flag(nbt::Tag in, std::string_view key, bool& out, std::string& why) {
    const nbt::Tag t = in.get(key);
    if (!t) return true;
    if (!t.numeric()) return no(why, "Not a boolean: " + std::string(key));
    out = t.byte_value() != 0;
    return true;
}
template <usize N>
bool one_of(nbt::Tag in, std::string_view key, const std::string_view (&names)[N], bool needed, u32& out, std::string& why) {
    const nbt::Tag t = in.get(key);
    if (!t) return !needed || no(why, "No key " + std::string(key));
    const std::string text = t.type == nbt::kString ? nbt::to_utf8(t.str()) : std::string();
    const auto at = std::find(std::begin(names), std::end(names), text);
    if (at == std::end(names)) return no(why, "Unknown " + std::string(key) + ": " + text);
    out = static_cast<u32>(at - std::begin(names));
    return true;
}

// ExtraCodecs.POSITIVE_INT, NON_NEGATIVE_INT
constexpr i32 kAnyInt = 0x7FFFFFFF;

// TestEnvironmentDefinition.CODEC: the name of one, or one that is written out.
bool environment_of(nbt::Tag tag, NamedEnvironment named, void* ctx, std::shared_ptr<const TestEnvironment>& out,
                    std::string& name, std::string& why, u32 deep);

bool read_one(nbt::Tag tag, TestEnvironment& out, NamedEnvironment named, void* ctx, std::string& why, u32 deep) {
    if (tag.type != nbt::kCompound) return no(why, "Not a JSON object");
    if (deep > kDeepest) return no(why, "it is made of more environments than are read");
    static constexpr std::string_view kKinds[] = {"minecraft:all_of",   "minecraft:clock_time", "minecraft:difficulty",
                                                  "minecraft:function", "minecraft:game_rules", "minecraft:timeline_attributes",
                                                  "minecraft:weather"};
    std::string kind;
    if (!identifier(tag, "type", kind, why)) return false;
    const auto at = std::find(std::begin(kKinds), std::end(kKinds), kind);
    if (at == std::end(kKinds)) return no(why, "Unknown registry key in minecraft:test_environment_definition_type: " + kind);
    out = TestEnvironment();
    out.kind = static_cast<TestEnvironment::Kind>(at - std::begin(kKinds));
    switch (out.kind) {
        case TestEnvironment::kAllOf: {
            const nbt::Tag all = tag.get("definitions");
            if (all.type != nbt::kList) return no(why, all ? "Not a list: definitions" : "No key definitions");
            for (const nbt::Tag one : all.elements()) {
                std::string name;
                if (!environment_of(one, named, ctx, out.all.emplace_back(), name, why, deep + 1)) return false;
                out.of_all += out.all.back()->of_all;  // (one that names itself twice over, and that twice: it doubles)
                if (out.of_all > TestEnvironment::kMostInOne) return no(why, "it is made of more environments than are read");
            }
            return true;
        }
        case TestEnvironment::kClockTime: {
            std::string clock;
            if (!identifier(tag, "clock", clock, why)) return false;
            out.clock = find_clock(clock);
            if (out.clock == ~0u) return no(why, "there is no world clock " + clock);
            return whole(tag, "time", nullptr, 0, kAnyInt, out.time, why);
        }
        case TestEnvironment::kDifficulty: {
            u32 difficulty = 0;
            if (!one_of(tag, "difficulty", kDifficultyNames, true, difficulty, why)) return false;
            out.difficulty = static_cast<u8>(difficulty);
            return true;
        }
        case TestEnvironment::kFunctions:
            return (!tag.get("setup") || identifier(tag, "setup", out.setup, why)) &&
                   (!tag.get("teardown") || identifier(tag, "teardown", out.teardown, why));
        case TestEnvironment::kGameRules: {
            const nbt::Tag rules = tag.get("rules");
            if (rules.type != nbt::kCompound) return no(why, rules ? "Not a map: rules" : "No key rules");
            for (const nbt::Tag rule : rules.entries()) {
                std::string id(rule.name());
                if (id.find(':') == std::string::npos) id.insert(0, "minecraft:");
                u32 row = 0;
                while (row < std::size(kGameRules) && "minecraft:" + std::string(kGameRules[row].name) != id) ++row;
                if (row == std::size(kGameRules)) return no(why, "Unknown registry key in minecraft:game_rule: " + id);
                i32 value = 0;
                const GameRuleRow& of = kGameRules[row];
                if (of.flag) {
                    if (!rule.numeric()) return no(why, "Not a boolean: " + id);
                    value = rule.byte_value() != 0;
                } else if (!whole(rules, rule.name(), nullptr, of.least, of.most, value, why)) {
                    return false;
                }
                out.rules.emplace_back(row, value);
            }
            std::ranges::sort(out.rules);
            return true;
        }
        case TestEnvironment::kTimelines: {
            const nbt::Tag all = tag.get("timelines");
            if (all.type != nbt::kList) return no(why, all ? "Not a list: timelines" : "No key timelines");
            for (const nbt::Tag one : all.elements()) {
                const std::string id = identifier_of(one);
                const u32 timeline = id.empty() ? ~0u : find_timeline(id);
                if (timeline >= 32) return no(why, "there is no timeline " + id);
                out.timelines |= 1u << timeline;
            }
            return true;
        }
        case TestEnvironment::kWeather: {
            static constexpr std::string_view kNames[] = {"clear", "rain", "thunder"};
            u32 weather = 0;
            if (!one_of(tag, "weather", kNames, true, weather, why)) return false;
            out.weather = static_cast<TestEnvironment::Weather>(weather);
            return true;
        }
    }
    return false;
}

bool environment_of(nbt::Tag tag, NamedEnvironment named, void* ctx, std::shared_ptr<const TestEnvironment>& out,
                    std::string& name, std::string& why, u32 deep) {
    if (tag.type != nbt::kString) {
        auto made = std::make_shared<TestEnvironment>();
        if (!read_one(tag, *made, named, ctx, why, deep)) return false;
        name = kUnregistered;
        out = std::move(made);
        return true;
    }
    name = identifier_of(tag);
    if (!name.empty()) out = named(ctx, name);
    return out != nullptr || no(why, "there is no test environment " + (name.empty() ? nbt::to_utf8(tag.str()) : name));
}

}  // namespace

bool read_environment(nbt::Tag tag, TestEnvironment& out, NamedEnvironment named, void* ctx, std::string& why) {
    return read_one(tag, out, named, ctx, why, 0);
}

bool read_test(nbt::Tag tag, TestInstance& out, NamedEnvironment named, void* ctx, std::string& why) {
    if (tag.type != nbt::kCompound) return no(why, "Not a JSON object");
    std::string type;
    if (!identifier(tag, "type", type, why)) return false;
    if (type ==
        "minecraft:function") {  // FunctionGameTestInstance.CODEC. (Whether there is such a function is asked when it runs.)
        if (!identifier(tag, "function", out.function, why)) return false;
    } else if (type != "minecraft:block_based") {
        return no(why, "Unknown registry key in minecraft:test_instance_type: " + type);
    }
    // TestData.CODEC
    static constexpr std::string_view kTurns[] = {"none", "clockwise_90", "180", "counterclockwise_90"};
    static constexpr i32 kNought = 0, kOne = 1;
    if (!tag.get("environment")) return no(why, "No key environment");
    out.dimension = "minecraft:overworld";
    if (!environment_of(tag.get("environment"), named, ctx, out.with, out.environment, why, 0)) return false;
    out.batch = out.environment == kUnregistered ? out.environment + written_out(*out.with) : out.environment;
    return (!tag.get("dimension") || identifier(tag, "dimension", out.dimension, why)) &&
           identifier(tag, "structure", out.structure, why) && whole(tag, "max_ticks", nullptr, 1, kAnyInt, out.max_ticks, why) &&
           whole(tag, "setup_ticks", &kNought, 0, kAnyInt, out.setup_ticks, why) && flag(tag, "required", out.required, why) &&
           one_of(tag, "rotation", kTurns, false, out.rotation, why) && flag(tag, "manual_only", out.manual_only, why) &&
           whole(tag, "max_attempts", &kOne, 1, kAnyInt, out.max_attempts, why) &&
           whole(tag, "required_successes", &kOne, 1, kAnyInt, out.required_successes, why) &&
           flag(tag, "sky_access", out.sky_access, why) && whole(tag, "padding", &kNought, 0, 128, out.padding, why);
}

bool read_tests(const Resources& all, std::vector<TestInstance>& out) {
    if (!all.touched(kEnvironments) && !all.touched(kTests)) return false;
    // What one of a kind says, whosever it is, for as long as `with` looks at it.
    const auto each = [&](std::string_view folder, const std::function<bool(const std::string&, nbt::Tag, std::string&)>& with) {
        all.each(folder, kJson, [&](const std::string& id, std::span<const Resources::Resource> stack) {
            const Resources::Resource& top = stack.back();
            Allowance& may = all.may();
            std::string bytes, why;
            Json json;
            base::ByteBuf tag;
            nbt::Doc doc;
            const bool ok = all.read(top, bytes, why) &&
                            (all.own(top) ||
                             (may.step(kJsonByteSteps * bytes.size()) && may.keep(kEntryKept + kJsonByteKept * bytes.size())) ||
                             no(why, may.why())) &&
                            json.parse(bytes, why) && to_tag(json.root(), tag, why) &&
                            (doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone ||
                             no(why, "it is too deep")) &&
                            with(id, doc.root(), why);
            if (ok || may.over()) return;
            LOG_ERROR("Registry loading errors: in registry minecraft:%.*s, element %s (%s of %s): %s",
                      static_cast<int>(folder.size()), folder.data(), id.c_str(), top.file.path.c_str(),
                      all.pack_of(top).id.c_str(), why.c_str());
        });
    };

    // An environment may name one whose file comes behind its own: those that are named first are read first, and one that comes
    // back to itself is none.
    struct Known {
        base::ByteBuf tag;
        std::shared_ptr<const TestEnvironment> made;
        enum : u8 { kUnread, kBeingRead, kRead } state = kUnread;
        std::string why;
        u32 deep = 0;
    };
    struct Environments {
        std::map<std::string, Known, std::less<>> all;
        u32 deep = 0;
        static std::shared_ptr<const TestEnvironment> named(void* ctx, std::string_view id) {
            Environments& e = *static_cast<Environments*>(ctx);
            const auto at = e.all.find(id);
            return at == e.all.end() ? nullptr : e.read(at->second);
        }
        std::shared_ptr<const TestEnvironment> read(Known& k) {
            if (k.state != Known::kUnread) return k.made;  // (null of one that is being read)
            if (deep >= kDeepest) return nullptr;
            k.state = Known::kBeingRead;
            ++deep;
            nbt::Doc doc;
            auto made = std::make_shared<TestEnvironment>();
            if (doc.parse({k.tag.data, k.tag.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
                read_environment(doc.root(), *made, &named, this, k.why))
                k.made = std::move(made);
            --deep;
            k.state = Known::kRead;
            return k.made;
        }
    } environments;
    each(kEnvironments, [&](const std::string& id, nbt::Tag tag, std::string&) {
        const std::span<const u8> payload = tag.bytes();
        base::ByteBuf& own = environments.all[id].tag;
        const u8 type = tag.type;
        own.append(&type, 1);
        own.append(payload.data(), payload.size());
        return true;
    });
    for (auto& [id, known] : environments.all)
        if (!environments.read(known) && !all.may().over())
            LOG_ERROR("Registry loading errors: in registry minecraft:test_environment, element %s: %s", id.c_str(),
                      known.why.c_str());
    each(kTests, [&](const std::string& id, nbt::Tag tag, std::string& why) {
        TestInstance test;
        test.id = id;
        if (!read_test(tag, test, &Environments::named, &environments, why)) return false;
        out.push_back(std::move(test));
        return true;
    });
    return true;
}

}  // namespace server::packs
