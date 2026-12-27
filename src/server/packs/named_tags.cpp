// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/named_tags.hpp"

#include <algorithm>
#include <unordered_map>
#include <utility>

#include "base/log.hpp"
#include "nbt/nbt.hpp"
#include "server/packs/reading.hpp"
#include "server/packs/tags.hpp"

namespace server::packs {

namespace {
constexpr usize kNamed = 20;    // of the mistakes in one registry's tags, so many are named
constexpr u64 kNameSteps = 16;  // of an Allowance: a file looked up by its name
}  // namespace

const NamedTags::One* NamedTags::find(std::string_view name) const {
    const auto at = std::ranges::lower_bound(all, name, {}, &One::name);
    return at != all.end() && at->name == name ? &*at : nullptr;
}

NamedTags read_named_tags(const Reading& r, std::string_view folder) {
    NamedTags out;
    const std::string of = "tags/" + std::string(folder);
    if (LIKELY(!r.files.touched(of))) return out;
    Allowance& may = r.files.may();
    const TagFiles said = load_tags(r.files, of);
    // The entries that a tag names, each with a number for as long as this takes.
    std::unordered_map<std::string_view, u32> numbers;
    std::vector<std::string_view> names;
    std::string missing;
    usize lost = 0;
    for (const auto& [id, entries] : said)
        for (const TagEntry& e : entries) {
            if (e.tag) continue;
            may.of(e.pack);
            if (!may.step(kNameSteps)) return {};
            const usize colon = e.id.find(':');
            if (!r.files.stack(e.id.substr(0, colon), std::string(folder) + "/" + e.id.substr(colon + 1) + ".json").empty()) {
                if (numbers.try_emplace(e.id, static_cast<u32>(names.size())).second) names.push_back(e.id);
            } else if (e.required && ++lost <= kNamed) {
                missing.append(missing.empty() ? "" : ", ").append(e.id).append(" (of the tag #").append(id).append(")");
            }
        }
    if (lost > kNamed) missing += ", and " + std::to_string(lost - kNamed) + " more";
    if (lost) r.problems.wrong(folder, "Unbound values in registry: " + missing);

    const auto number = [&](std::string_view id) {
        const auto at = numbers.find(id);
        return at != numbers.end() ? at->second : kLeftOutEntry;
    };
    std::vector<std::string> log;
    for (ResolvedTag& t : resolve_tags(said, number, static_cast<u32>(names.size()), names_of_packs(r.files), may, log)) {
        NamedTags::One& one = out.all.emplace_back();
        one.name = std::move(t.id), one.count = static_cast<u32>(t.holds.size());
        usize bytes = 6;
        for (const u32 n : t.holds) bytes += 2 + names[n].size();
        if (!may.keep(bytes)) return {};
        one.entries.reserve(bytes);
        const auto put = [&](std::initializer_list<u32> all) {
            for (const u32 b : all) one.entries.push_back(static_cast<u8>(b));
        };
        put({nbt::kList, nbt::kString, one.count >> 24, one.count >> 16, one.count >> 8, one.count});
        for (const u32 n : t.holds) {
            const std::string_view name = names[n];  // (an identifier: each of its letters is a byte, and a file's path is short)
            put({static_cast<u32>(name.size() >> 8), static_cast<u32>(name.size())});
            one.entries.insert(one.entries.end(), name.begin(), name.end());
        }
    }
    for (const std::string& line : log) LOG_ERROR("%s", line.c_str());
    return may.over() ? NamedTags{} : out;
}

}  // namespace server::packs
