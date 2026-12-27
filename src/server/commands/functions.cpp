// SPDX-License-Identifier: GPL-3.0-or-later
// `/function` (FunctionCommand) and `execute if function`: which functions are meant, what their macros are filled in with, and
// what is said of it. In what order they run, who is told what they return, and `/return`, is the queue's
// (server/commands/run_queue.hpp); what a function is made of, server/commands/kept_lines.hpp.
#include <algorithm>
#include <utility>

#include "base/log.hpp"
#include "server/commands/lists.hpp"
#include "server/commands/run.hpp"
#include "server/packs/packs.hpp"

namespace server {

using cmd::Stage;
using text::Text;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

// TagType.getName, by the type.
constexpr std::string_view kTagNames[] = {"END",    "BYTE",   "SHORT", "INT",      "LONG",  "FLOAT", "DOUBLE",
                                          "BYTE[]", "STRING", "LIST",  "COMPOUND", "INT[]", "LONG[]"};

}  // namespace

// FunctionCommand.FunctionCustomExecutor.runGuarded up to where it queues them: FunctionArgument.getFunctionCollection, then what
// they are given, then the answer. For a condition: getFunctions, and nothing said but what is wrong.
bool Game::Run::functions(const KeptLines::Line& line, u32 stage, const cmd::Source& source, bool forked) {
    g.packs_->typed = nullptr;  // (what comes from here on nobody has typed)
    called_by_line_ = stage == line->stages();
    const KeptLine::Part& part = called_by_line_ ? line->last : line->parts[stage];
    const cmd::Value& name = *part.v[0];
    if (called_of_ != g.library_) called_of_ = g.library_;  // (counted by three threads: not with every call)
    const packs::Library& library = *called_of_;
    called_.clear();
    arguments_ = {};
    if (name.flag) {  // (ServerFunctionLibrary.getTag: of a tag there is not, no functions)
        if (const packs::FunctionTag* const tag = library.function_tag(name.text)) called_ = tag->functions;
    } else {
        const packs::Function* const function = library.function(name.text);
        if (!function) {
            if (!forked || UNLIKELY(traced())) wrong(source, tr("arguments.function.unknown").arg(name.text), forked);
            return false;
        }
        called_.push_back(static_cast<u32>(function - library.functions->all.data()));
    }
    if (!called_by_line_ || part.stage == Stage::kTrace) return true;
    if (called_.empty()) {
        if (!forked || UNLIKELY(traced())) wrong(source, tr("commands.function.scheduled.no_functions").arg(name.text), forked);
        return false;
    }
    if (part.v[1]) {
        Text why;
        if (!arguments_of(part, source, why)) {
            const bool spent = overspent();
            if (UNLIKELY(spent)) why = Text::literal(Tables::kTooMuch);
            wrong(source, why, forked && !spent);
            return false;
        }
    }
    if (source.silent) return true;
    if (called_.size() == 1) {
        g.command_success(source, tr("commands.function.scheduled.single").arg(library.functions->all[called_[0]].id), true);
        return true;
    }
    std::vector<Text> ids;
    ids.reserve(called_.size());
    for (const u32 i : called_) ids.push_back(Text::literal(library.functions->all[i].id));
    g.command_success(source, tr("commands.function.scheduled.multiple").arg(format_list(std::move(ids))), true);
    return true;
}

// `<arguments>`, or `with (entity|block|storage) <source> [<path>]`: getData, or getArgumentTag at the path.
bool Game::Run::arguments_of(const KeptLine::Part& part, const cmd::Source& source, Text& why) {
    given_.clear();
    if (part.v[1]->type == cmd::Type::kNbtCompound) {
        given_.append(part.v[1]->tag.data(), part.v[1]->tag.size());
    } else {
        ArgumentsThere there;
        there.path = part.v[2] ? &part.v[2]->path : nullptr;
        there.out = &given_;
        wants_.clear();
        for (const u32 i : called_)
            for (const std::string& name : lines.parameters(i))
                if (std::find(wants_.begin(), wants_.end(), name) == wants_.end()) wants_.push_back(name);
        there.names = wants_;
        u8 game;
        Uuid entity{};
        if (const Text* const wrong = target_of(*part.v[1], {source, {}}, there.target, game, entity)) {
            why = *wrong;
            return false;
        }
        there.why = Text::literal("That dimension does not tick: nothing is known of it");
        g.have(game, &arguments_there, there);
        if (!there.found) {
            why = std::move(there.why);
            return false;
        }
    }
    if (given_doc_.parse({given_.data, given_.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) {
        why = Text::literal("The arguments could not be read");
        return false;
    }
    arguments_ = given_doc_.root();
    return true;
}
void Game::Run::arguments_there(Game& g, ArgumentsThere& ask) {
    DataRead read;
    if (!DataAccess::members(g, ask.target, ask.path, ask.names, read, *ask.out, ask.why)) return;
    if (read.count == 0)
        ask.why = tr("arguments.nbtpath.nothing_found").arg(read.missing);
    else if (read.count > 1)  // DataCommands.getSingleTag
        ask.why = tr("commands.data.get.multiple");
    else if (read.type != nbt::kCompound)
        ask.why = tr("commands.function.error.argument_not_compound").arg(kTagNames[read.type]);
    else
        ask.found = true;
}

// CommandFunction.instantiate, and what either of its callers says of one that cannot be.
KeptLines::Body Game::Run::function(u32 i, const cmd::Source& source, bool forked) {
    Text why;
    std::string thrown;
    const std::string& id = called_of_->functions->all[called_[i]].id;
    u32 at = called_[i];
    if (UNLIKELY(called_of_ != g.library_)) {  // (read anew while it was waited for: the one of that name there is now)
        const packs::Function* const now = g.library_->function(id);
        at = now ? static_cast<u32>(now - g.library_->functions->all.data()) : ~0u;
        if (!now) why = tr("arguments.function.unknown").arg(id);
    }
    KeptLines::Body body = at != ~0u ? lines.function(at, arguments_, why, thrown) : KeptLines::Body();
    if (UNLIKELY(!thrown.empty())) return broke(thrown), KeptLines::Body();
    if (UNLIKELY(!body) && (!forked || traced()))
        wrong(source,
              tr(called_by_line_ ? "commands.function.instantiationFailure" : "commands.execute.function.instantiationFailure")
                  .arg(id)
                  .arg(why),
              forked);
    return body;
}

// ---------------------------------------------------------------------------- a function that something calls

// ServerFunctionManager.execute, of each of them, one after the other: the tick's functions, one that was put off, an
// advancement's reward. Nobody is told what they return, nor that one wants arguments ("catch (FunctionInstantiationException)
// {}"). From inside a command they come behind that (server/commands/run.hpp).
void Game::run_functions(std::span<const u32> functions, const cmd::Source& source) {
    if (functions.empty()) return;
    const u32 acting = std::exchange(acting_, kNone);
    const entity::Handle who = acting < players_.size() ? ents_.handle(acting) : 0;
    // (Whose places these are, whatever a line brings: another library comes between two loops, and in no other place.)
    const std::shared_ptr<const packs::Library> library = library_;
    {
        const InOneGo whole(*this);
        for (const u32 at : functions) run_->call(at, source);
    }
    acting_ = ents_.resolve(who);
}
// ...of those there are.
void Game::run_functions(std::span<const std::string> ids, const cmd::Source& source) {
    std::vector<u32> functions;
    for (const std::string& id : ids)
        if (const packs::Function* const f = library_->function(id))
            functions.push_back(static_cast<u32>(f - library_->functions->all.data()));
    run_functions(std::span<const u32>(functions), source);
}
void Game::Run::call(u32 function, const cmd::Source& source) {
    if (UNLIKELY(begun != nullptr)) return begun->push_back({source, g.library_->functions->all[function].id, true});
    if (UNLIKELY(stopping())) return;
    Text why;
    std::string thrown;
    KeptLines::Body body = lines.function(function, {}, why, thrown);
    if (!body) return;
    queue.begin(std::move(body), source);
    if (running) return;
    go();
    if (LIKELY(broken.empty())) return;
    LOG_WARN("Failed to execute function %s: %s", g.library_->functions->all[function].id.c_str(), broken.c_str());
    broken.clear();
}

}  // namespace server
