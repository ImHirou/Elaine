// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/reader.hpp"

#include <algorithm>
#include <utility>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "nbt/nbt.hpp"
#include "server/commands/command.hpp"
#include "server/items/item_modifier.hpp"
#include "server/items/loot_table.hpp"
#include "server/packs/functions.hpp"
#include "server/packs/json.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/own.hpp"

namespace server::packs {

namespace {

using Resource = Resources::Resource;
using Stack = std::span<const Resource>;

// ---------------------------------------------------------------------------- registries

void by_id(auto& entries) {
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
}

// A registry's entries, each by its codec (ResourceManagerRegistryLoadTask): JSON, as the tag it stands for. A pack's that lies
// under one the jar has of that name is none.
template <class T>
void read_registry(const Resources& all, std::string_view registry, bool (*read)(nbt::Tag, T&, std::string&),
                   std::vector<Entry<T>>& out, u32& broken) {
    all.each(registry, ".json", [&](std::string id, Stack stack) {
        const Resource& top = stack.back();
        if (!all.over_own(top) && jar_has(registry, id)) return;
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
    by_id(out);
}

// A registry whose codec is a TYPED_CODEC - "RegistryData(Registries.ITEM_MODIFIER, LootItemFunctions.TYPED_CODEC)", and
// SLOT_SOURCE's -: one of them, where what somebody types may be a list too (DIRECT_CODEC, which is what `Read` reads).
template <class T, bool (*Read)(nbt::Tag, T&, std::string&)>
bool read_typed(nbt::Tag tag, T& out, std::string& why) {
    if (tag.type == nbt::kCompound) return Read(tag, out, why);
    why = "Not a JSON object";
    return false;
}

// What a filter has taken away of the jar's own and no pack has another of; and in the place of a table, one that makes nothing.
void read_what_is_gone(const Resources& all, Library& out) {
    if (!all.filters_own()) return;
    for (const std::string_view registry : {"loot_table", "predicate", "context_int_provider", "context_float_provider"})
        each_of_jar(registry, [&](std::string id) {
            const std::string folder = std::string(registry) + "/", file = folder + id.substr(id.find(':') + 1) + ".json";
            // (What a pack beneath the filter had of that name is gone as well: what is there still lies over it.)
            if (!all.own_is_blocked("minecraft", file) || !all.stack("minecraft", file).empty()) return;
            out.gone.push_back(folder + id);
            if (registry == "loot_table") out.loot_tables.push_back({std::move(id), std::make_shared<const LootTable>()});
        });
    std::sort(out.gone.begin(), out.gone.end());
    by_id(out.loot_tables);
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
    out->level = lines.level;
    warn_of_unread(all, When::kReload);
    read_registry(all, "loot_table", &read_loot_table, out->loot_tables, broken);
    read_registry(all, "predicate", &read_loot_condition, out->predicates, broken);
    read_registry(all, "item_modifier", &read_typed<ItemModifier, &read_item_modifier>, out->modifiers, broken);
    read_what_is_gone(all, *out);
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
