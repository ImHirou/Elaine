// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/reader.hpp"

#include <algorithm>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/of_the_start.hpp"
#include "server/packs/tag_tables.hpp"
#include "server/packs/tags.hpp"

namespace server::packs {

namespace {

// What of it is the packs' own, for the log.
void say(const Library& made, u64 ns) {
    const auto count = [](const auto& of) {  // (without those that are the jar's)
        return static_cast<usize>(std::count_if(of.all.begin(), of.all.end(), [](const auto& e) { return e.what != nullptr; }));
    };
    const Loot& loot = *made.loot;
    const usize functions = made.functions->all.size(), tags = made.functions->tags.size(), tables = count(loot.tables),
                predicates = count(loot.predicates), modifiers = count(loot.modifiers),
                others = count(loot.slot_sources) + count(loot.ints) + count(loot.floats);
    if (functions + tags + tables + predicates + modifiers + others == 0) return;
    LOG_INFO(
        "Loaded %zu functions, %zu tags of them, %zu loot tables, %zu predicates, %zu item modifiers and %zu numbers and slot "
        "sources of data packs in %llu ms",
        functions, tags, tables, predicates, modifiers, others, static_cast<unsigned long long>(ns / base::kNsPerMs));
}

}  // namespace

std::shared_ptr<const Library> read_library(const Resources* all, const Compilation& lines, u32 version, u32& broken,
                                            const Library* last, std::shared_ptr<const proto::Tags> tags) {
    const u64 began = base::now_ns();
    broken = 0;
    auto out = std::make_shared<Library>();
    out->version = version;
    const Numbers numbers;  // (the registries are as they were when the server started)
    out->tags = last ? read_tags(all, numbers, last) : std::move(tags);
    if (all) {
        warn_of_unread(*all, When::kReload);
        Problems problems(*all);
        read_kinds(Reading{*all, numbers, problems, lines, last, out->tags.get()}, *out);
        if (all->may().over()) return nullptr;
        broken = static_cast<u32>(problems.all().size());
        for (const std::string& tag : out->tags ? missing_for_items(*out->tags) : std::vector<std::string>()) {
            LOG_ERROR("Missing tag %s, which items have in their own components", tag.c_str());
            ++broken;
        }
        say(*out, base::now_ns() - began);
    }
    follow_tags(out->tags.get(), last, *out, all ? &all->may() : nullptr);
    if (all && all->may().over()) return nullptr;
    out->tables = tables_of(out->tags.get(), last);
    if (last) out->parts = parts_of(*last, *out);
    return out;
}

}  // namespace server::packs
