// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/reader.hpp"

#include <algorithm>
#include <utility>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "nbt/nbt.hpp"
#include "server/commands/command.hpp"
#include "server/items/item_modifier.hpp"
#include "server/items/loot.hpp"
#include "server/items/loot_table.hpp"
#include "server/packs/functions.hpp"
#include "server/packs/json.hpp"
#include "server/packs/kinds.hpp"
#include "world/block.hpp"

namespace server::packs {

namespace {

using Resource = Resources::Resource;
using Stack = std::span<const Resource>;

// ---------------------------------------------------------------------------- registries

// The loot tables that are the jar's (gen::loot), as far as a pack below it, or a filter above it, asks after them.
bool own_table(std::string_view id) {
    if (!id.starts_with("minecraft:")) return false;
    const std::string_view path = id.substr(10);
    const auto named = [&](std::string_view folder, u32 (*find)(std::string_view)) {
        return path.starts_with(folder) && find("minecraft:" + std::string(path.substr(folder.size()))) != world::kNoId;
    };
    return named("blocks/", &world::find_block) || named("entities/", &world::find_entity_type) || loot::named_table(id) != 0;
}
template <class F>
void each_own_table(F&& fn) {
    for (u32 b = 0; world::block_name(b) != "?"; ++b) fn("minecraft:blocks/" + std::string(world::block_name(b).substr(10)));
    for (u32 t = 0; world::entity_type_name(t) != "?"; ++t)
        fn("minecraft:entities/" + std::string(world::entity_type_name(t).substr(10)));
    for (u32 i = 0; !loot::chest_table_name(i).empty(); ++i) fn(std::string(loot::chest_table_name(i)));
    for (u32 i = 0; !loot::equipment_table_name(i).empty(); ++i) fn(std::string(loot::equipment_table_name(i)));
}

// A registry's entries, each by its codec (ResourceManagerRegistryLoadTask): JSON, as the tag it stands for. `own`: whether the
// jar has one of that name - of the kinds this server has as tables -: a pack's that lies under it is none.
template <class T>
void read_registry(const Resources& all, std::string_view registry, bool (*read)(nbt::Tag, T&, std::string&),
                   std::vector<Entry<T>>& out, u32& broken, bool (*own)(std::string_view) = nullptr) {
    all.each(registry, ".json", [&](std::string id, Stack stack) {
        const Resource& top = stack.back();
        if (own && !all.over_own(top) && own(id)) return;
        auto made = std::make_shared<T>();
        std::string bytes, why;
        Json json;
        base::ByteBuf tag;
        nbt::Doc doc;
        const bool ok = all.read(top, bytes, why) && json.parse(bytes, why) && to_tag(json.root(), tag, why) &&
                        (doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone ||
                         (why = "it is too deep", false)) &&
                        read(doc.root(), *made, why);
        if (ok) {
            out.push_back({std::move(id), std::move(made)});
            return;
        }
        ++broken;
        LOG_ERROR("Registry loading errors: in registry minecraft:%.*s, element %s (%s of %s): %s",
                  static_cast<int>(registry.size()), registry.data(), id.c_str(), top.file.path.c_str(),
                  all.pack_of(top).id.c_str(), why.c_str());
    });
}

void by_id(auto& entries) {
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
}

// The tables of the packs; and where a pack has taken one of the jar's away, one that makes nothing.
void read_loot_tables(const Resources& all, Library& out, u32& broken) {
    std::vector<Entry<LootTable>>& tables = out.loot_tables;
    read_registry(all, "loot_table", &read_loot_table, tables, broken, &own_table);
    by_id(tables);
    if (!all.filters_own()) return;
    std::vector<Entry<LootTable>> gone;
    each_own_table([&](std::string id) {
        if (all.own_is_blocked("minecraft", "loot_table/" + id.substr(10) + ".json") && !out.loot_table(id))
            gone.push_back({std::move(id), std::make_shared<const LootTable>()});
    });
    tables.insert(tables.end(), std::make_move_iterator(gone.begin()), std::make_move_iterator(gone.end()));
    by_id(tables);
}

// ---------------------------------------------------------------------------- functions

// Commands.validateParseResults, and that there is a command at the end of it: what a line that is wrong is told, as
// CommandSyntaxException.getMessage puts it.
bool good_line(void* ctx, std::string_view line, std::string& why) {
    const auto& [registry, level] = *static_cast<const std::pair<cmd::Registry, u8>*>(ctx);
    cmd::Parsed parsed;
    registry.parse(line, level, parsed);
    if (parsed.run) return true;
    why = parsed.error.message.plain();
    if (parsed.error.cursor < 0) return false;
    const usize at = std::min(static_cast<usize>(parsed.error.cursor), line.size());
    why += " at position " + std::to_string(at) + ": ";
    if (at > 10) why += "...";
    const usize from = at > 10 ? at - 10 : 0;
    why += std::string(line.substr(from, at - from)) + "<--[HERE]";
    return false;
}

void read_functions(const Resources& all, const Compilation& lines, Library& out) {
    std::pair<cmd::Registry, u8> commands{{}, lines.level};
    LineCheck check;
    all.each("function", ".mcfunction", [&](std::string id, Stack stack) {
        if (lines.commands && !check.good) {  // (the first there is: a server without any makes none)
            lines.commands(commands.first);
            check = {&good_line, &commands};
        }
        Function function;
        std::string bytes, why;
        if (all.read(stack.back(), bytes, why) && read_function(bytes, check, function, why)) {
            function.id = std::move(id);
            out.functions.push_back(std::move(function));
        } else {
            LOG_ERROR("Failed to load function %s: %s", id.c_str(), why.c_str());
        }
    });
    by_id(out.functions);
}

// TagLoader.load, then build
void read_function_tags(const Resources& all, Library& out) {
    TagFiles tags;
    all.each("tags/function", ".json", [&](const std::string& id, Stack stack) {
        for (const Resource& of : stack) {
            std::string bytes, why;
            std::vector<TagEntry> entries;
            bool replaces = false, began = false;
            const std::string& pack = all.pack_of(of).id;
            const bool ok = all.read(of, bytes, why) && read_tag(bytes, replaces, entries, began, why);
            if (!ok)
                LOG_ERROR("Couldn't read tag list %s from %s in data pack %s: %s", id.c_str(), of.file.path.c_str(), pack.c_str(),
                          why.c_str());
            if (!ok && !began) continue;
            std::vector<TagEntry>& all_of_it = tags[id];
            if (!ok) continue;
            if (replaces) all_of_it.clear();
            for (TagEntry& e : entries) {
                e.pack = pack;
                all_of_it.push_back(std::move(e));
            }
        }
    });
    std::vector<std::string> log;
    build_tags(tags, out, out.function_tags, log);
    for (const std::string& line : log) LOG_ERROR("%s", line.c_str());
}

}  // namespace

// ReloadableServerResources.loadResources: the registries first - a line of a function may name what stands in one -, then the
// functions.
std::shared_ptr<const Library> read_library(const Resources& all, const Compilation& lines, u32 version, u32& broken) {
    const u64 began = base::now_ns();
    broken = 0;
    auto out = std::make_shared<Library>();
    out->version = version;
    warn_of_unread(all, When::kReload);
    read_loot_tables(all, *out, broken);
    read_registry(all, "predicate", &read_loot_condition, out->predicates, broken);
    by_id(out->predicates);
    read_registry(all, "item_modifier", &read_item_modifier, out->modifiers, broken);
    by_id(out->modifiers);
    read_functions(all, lines, *out);
    read_function_tags(all, *out);
    if (!out->functions.empty() || !out->function_tags.empty() || !out->predicates.empty() || !out->modifiers.empty() ||
        !out->loot_tables.empty())
        LOG_INFO(
            "Loaded %zu functions, %zu tags of them, %zu loot tables, %zu predicates and %zu item modifiers of data packs in "
            "%llu ms",
            out->functions.size(), out->function_tags.size(), out->loot_tables.size(), out->predicates.size(),
            out->modifiers.size(), static_cast<unsigned long long>((base::now_ns() - began) / base::kNsPerMs));
    return out;
}

}  // namespace server::packs
