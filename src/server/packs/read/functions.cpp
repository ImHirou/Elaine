// SPDX-License-Identifier: GPL-3.0-or-later
// `function/*.mcfunction` and `tags/function/*.json`: the functions, their lines each read once with the server's commands, and
// the tags of them (ServerFunctionLibrary.reload) - docs/conventions/data-packs.md, "What is read".
#include "server/packs/functions.hpp"

#include <algorithm>
#include <utility>

#include "base/log.hpp"
#include "server/commands/command.hpp"
#include "server/packs/read/readers.hpp"

namespace server::packs {

namespace {

using Resource = Resources::Resource;
using Stack = std::span<const Resource>;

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

void read_lines(const Reading& r, const Library& out, Functions& made) {
    const Resources& all = r.files;
    std::pair<cmd::Registry, u8> commands{{}, r.lines.level};
    // (A line may name a table, a predicate, a number of these very packs - this library's, which is not a game's yet. It is not
    // this one's to free.)
    const std::shared_ptr<const Library> names(std::shared_ptr<const Library>(), &out);
    LineCheck check;
    all.each("function", ".mcfunction", [&](std::string id, Stack stack) {
        if (r.lines.commands && !check.good) {  // (the first there is: a server without any makes none)
            r.lines.commands(commands.first);
            commands.first.names_of(&names);
            check = {&good_line, &commands};
        }
        Function function;
        std::string bytes, why;
        if (all.read(stack.back(), bytes, why) && read_function(bytes, check, all.may(), function, why) &&
            all.may().keep(2 * sizeof(Function) + id.size())) {
            function.id = std::move(id);
            made.all.push_back(std::move(function));
        } else if (!all.may().over()) {
            LOG_ERROR("Failed to load function %s: %s", id.c_str(), why.c_str());
        }
    });
    std::sort(made.all.begin(), made.all.end(), [](const Function& a, const Function& b) { return a.id < b.id; });
}

// TagLoader.load, then build
void read_tags(const Resources& all, Functions& made) {
    TagFiles tags;
    Allowance& may = all.may();
    std::vector<std::string> packs;
    for (const Pack& p : all.packs()) packs.push_back(p.id);
    all.each("tags/function", ".json", [&](const std::string& id, Stack stack) {
        for (const Resource& of : stack) {
            std::string bytes, why;
            std::vector<TagEntry> entries;
            bool replaces = false, began = false;
            const bool ok =
                all.read(of, bytes, why) && may.step(2 * bytes.size()) && read_tag(bytes, may, replaces, entries, began, why);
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
    if (!may.over()) build_tags(tags, made, packs, may, log);
    for (const std::string& line : log) LOG_ERROR("%s", line.c_str());
}

}  // namespace

// (Behind the registries: a line of a function may name what stands in one.)
void read_functions(const Reading& r, Library& out) {
    auto made = std::make_shared<Functions>();
    made->level = r.lines.level;
    read_lines(r, out, *made);
    read_tags(r.files, *made);
    if (!r.files.may().over()) out.functions = std::move(made);
}

}  // namespace server::packs
