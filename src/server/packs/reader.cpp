// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/reader.hpp"

#include <algorithm>
#include <utility>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "nbt/nbt.hpp"
#include "server/commands/command.hpp"
#include "server/items/item_modifier.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot_table.hpp"
#include "server/items/slot_source.hpp"
#include "server/packs/functions.hpp"
#include "server/packs/json.hpp"
#include "server/packs/kinds.hpp"

namespace server::packs {

namespace {

using Resource = Resources::Resource;
using Stack = std::span<const Resource>;

// What a file of JSON costs, in steps of an Allowance: read, made a tag, read again as what it is. And what may be kept of it.
constexpr u64 kJsonByteSteps = 8, kJsonByteKept = 16, kEntryKept = 256;

// ---------------------------------------------------------------------------- registries

void by_id(auto& entries) {
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
}

// Its folder, under a namespace.
std::string_view folder_of(LootRegistry which) { return loot_registry_name(which).substr(std::string_view("minecraft:").size()); }

// A registry's entries, each by its codec (ResourceManagerRegistryLoadTask): JSON, as the tag it stands for. Those that are the
// jar's own are not read here.
template <class T>
void read_registry(const Resources& all, LootRegistry which, bool (*read)(nbt::Tag, T&, std::string&), std::vector<Entry<T>>& out,
                   u32& broken) {
    all.each(folder_of(which), ".json", [&](std::string id, Stack stack) {
        const Resource& top = stack.back();
        if (all.own(top)) return;  // (named_loot_table and its like find it: server/items/jar_loot.cpp)
        Allowance& may = all.may();
        auto made = std::make_shared<T>();
        std::string bytes, why;
        Json json;
        base::ByteBuf tag;
        nbt::Doc doc;
        const bool ok = all.read(top, bytes, why) &&
                        ((may.step(kJsonByteSteps * bytes.size()) && may.keep(kEntryKept + kJsonByteKept * bytes.size())) ||
                         (why = may.why(), false)) &&
                        json.parse(bytes, why) && to_tag(json.root(), tag, why) &&
                        (doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone ||
                         (why = "it is too deep", false)) &&
                        read(doc.root(), *made, why);
        if (ok) {
            out.push_back({std::move(id), std::move(made)});
            return;
        }
        if (may.over()) return;  // (that is said once, of the pack)
        ++broken;
        const std::string registry(loot_registry_name(which));
        LOG_ERROR("Registry loading errors: in registry %s, element %s (%s of %s): %s", registry.c_str(), id.c_str(),
                  top.file.path.c_str(), all.pack_of(top).id.c_str(), why.c_str());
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

template <bool Whole>
bool read_number(nbt::Tag tag, LootNumber& out, std::string& why) {
    return read_loot_number(tag, Whole, out, why);
}

// What a filter has taken away of the jar's own and no pack has another of; and in the place of a table, one that makes nothing.
void read_what_is_gone(const Resources& all, Library& out) {
    if (!all.has_own()) return;
    for (const LootRegistry which : {LootRegistry::kTable, LootRegistry::kPredicate, LootRegistry::kInt, LootRegistry::kFloat})
        each_loot_name(nullptr, which, [&](std::string_view id) {
            const std::string folder = std::string(folder_of(which)) + "/",
                              file = folder + std::string(id.substr(id.find(':') + 1)) + ".json";
            // (What a pack beneath the filter had of that name is gone as well: what is there still lies over it.)
            if (!all.stack("minecraft", file).empty()) return;
            out.gone.push_back(folder + std::string(id));
            if (which == LootRegistry::kTable) out.loot_tables.push_back({std::string(id), std::make_shared<const LootTable>()});
        });
    std::sort(out.gone.begin(), out.gone.end());
    by_id(out.loot_tables);
}

// ReloadableServerRegistries: all of them, and then whether what they name is there (ValidationContext) - which is asked when all
// have been read, for a file may name one that is read behind it.
void read_registries(const Resources& all, Library& out, u32& broken) {
    read_registry(all, LootRegistry::kTable, &read_loot_table, out.loot_tables, broken);
    read_registry(all, LootRegistry::kPredicate, &read_loot_condition, out.predicates, broken);
    read_registry(all, LootRegistry::kFloat, &read_number<false>, out.float_providers, broken);
    read_registry(all, LootRegistry::kInt, &read_number<true>, out.int_providers, broken);
    read_registry(all, LootRegistry::kModifier, &read_typed<ItemModifier, &read_item_modifier>, out.modifiers, broken);
    read_registry(all, LootRegistry::kSlotSource, &read_typed<SlotSource, &read_slot_source>, out.slot_sources, broken);
    read_what_is_gone(all, out);
    if (all.may().over()) return;
    std::vector<std::string> problems;
    if (!loot_problems(out, problems)) ++broken;
    out.tables_changed = tables_changed_by(out);
    for (const std::string& problem : problems) LOG_WARN("Found loot table element validation problem in %s", problem.c_str());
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
    // (A line may name a table, a predicate, a number of these very packs - this library's, which is not a game's yet. It is not
    // this one's to free.)
    const std::shared_ptr<const Library> names(std::shared_ptr<const Library>(), &out);
    LineCheck check;
    all.each("function", ".mcfunction", [&](std::string id, Stack stack) {
        if (lines.commands && !check.good) {  // (the first there is: a server without any makes none)
            lines.commands(commands.first);
            commands.first.names_of(&names);
            check = {&good_line, &commands};
        }
        Function function;
        std::string bytes, why;
        if (all.read(stack.back(), bytes, why) && read_function(bytes, check, all.may(), function, why) &&
            all.may().keep(2 * sizeof(Function) + id.size())) {
            function.id = std::move(id);
            out.functions.push_back(std::move(function));
        } else if (!all.may().over()) {
            LOG_ERROR("Failed to load function %s: %s", id.c_str(), why.c_str());
        }
    });
    by_id(out.functions);
}

// TagLoader.load, then build
void read_function_tags(const Resources& all, Library& out) {
    TagFiles tags;
    Allowance& may = all.may();
    std::vector<std::string> packs;
    for (const Pack& p : all.packs()) packs.push_back(p.id);
    all.each("tags/function", ".json", [&](const std::string& id, Stack stack) {
        for (const Resource& of : stack) {
            std::string bytes, why;
            std::vector<TagEntry> entries;
            bool replaces = false, began = false;
            const bool ok = all.read(of, bytes, why) && may.step(kJsonByteSteps * bytes.size() / 4) &&
                            read_tag(bytes, may, replaces, entries, began, why);
            if (may.over()) return;
            if (!ok)
                LOG_ERROR("Couldn't read tag list %s from %s in data pack %s: %s", id.c_str(), of.file.path.c_str(),
                          packs[of.pack].c_str(), why.c_str());
            if (!ok && !began) continue;
            std::vector<TagEntry>& all_of_it = tags[id];
            if (!ok) continue;
            if (replaces) all_of_it.clear();
            for (TagEntry& e : entries) e.pack = of.pack;
            if (all_of_it.empty())
                all_of_it = std::move(entries);
            else
                all_of_it.insert(all_of_it.end(), std::make_move_iterator(entries.begin()),
                                 std::make_move_iterator(entries.end()));
        }
    });
    std::vector<std::string> log;
    if (!may.over()) build_tags(tags, out, packs, may, out.function_tags, log);
    for (const std::string& line : log) LOG_ERROR("%s", line.c_str());
}

}  // namespace

// ReloadableServerResources.loadResources: the registries first - a line of a function may name what stands in one -, then the
// functions.
std::shared_ptr<const Library> read_library(const Resources* packs, const Compilation& lines, u32 version, u32& broken,
                                            const Library* last) {
    const u64 began = base::now_ns();
    broken = 0;
    auto out = std::make_shared<Library>();
    out->version = version;
    out->level = lines.level;
    if (!packs) {
        if (last) out->parts = parts_of(*last, *out);
        return out;
    }
    const Resources& all = *packs;
    warn_of_unread(all, When::kReload);
    read_registries(all, *out, broken);
    read_functions(all, lines, *out);
    read_function_tags(all, *out);
    if (all.may().over()) return nullptr;
    if (last) out->parts = parts_of(*last, *out);
    const usize others = out->predicates.size() + out->modifiers.size() + out->slot_sources.size() + out->int_providers.size() +
                         out->float_providers.size();
    if (!out->functions.empty() || !out->function_tags.empty() || !out->loot_tables.empty() || others != 0)
        LOG_INFO(
            "Loaded %zu functions, %zu tags of them, %zu loot tables, %zu predicates, %zu item modifiers and %zu numbers and "
            "slot "
            "sources of data packs in %llu ms",
            out->functions.size(), out->function_tags.size(), out->loot_tables.size(), out->predicates.size(),
            out->modifiers.size(), others - out->predicates.size() - out->modifiers.size(),
            static_cast<unsigned long long>((base::now_ns() - began) / base::kNsPerMs));
    return out;
}

}  // namespace server::packs
