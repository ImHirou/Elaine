// SPDX-License-Identifier: GPL-3.0-or-later
// /schedule (ScheduleCommand): a function, or a tag of them, some ticks from now.
//
// The time is the overworld's, whichever dimension the line is run in: vanilla's levels have one game time between them, and what
// is put off is run by the overworld's tick (server/packs/timers.hpp).
#include "server/packs/functions.hpp"
#include "server/packs/packs.hpp"
#include "server/packs/timers.hpp"

namespace server {

using cmd::Invocation;
using text::Text;

namespace {
Text tr(std::string_view key) { return Text::translatable(key); }
}  // namespace

i32 Game::Packs::schedule(Invocation& in) {
    Game& g = in.game;
    const cmd::Value& named = *in.value("function");
    // FunctionArgument.getFunctionOrTag.
    if (named.flag && !g.library_->function_tag(named.text)) return in.fail(tr("arguments.function.tag.unknown").arg(named.text));
    const packs::Function* const function = named.flag ? nullptr : g.library_->function(named.text);
    if (!named.flag && !function) return in.fail(tr("arguments.function.unknown").arg(named.text));
    const i32 time = in.integer("time");
    if (time == 0) return in.fail(tr("commands.schedule.same_tick"));
    if (function && function->macro) return in.fail(tr("commands.schedule.macro"));
    TimerQueue& timers = g.shared_.timers();
    const i64 due = java_add(timers.now(), i64{time});  // (an imported world may be as old as a long can say)
    if (!timers.schedule({due, (named.flag ? "#" : "") + named.text, named.text, named.flag}, !in.has("append")))
        return in.fail(Text::literal("As much is put off already as this server keeps: this is not"));
    in.success(tr(named.flag ? "commands.schedule.created.tag" : "commands.schedule.created.function")
                   .arg(named.text)
                   .arg(time)
                   .arg_long(due));
    // "Math.floorMod(tickTime, Integer.MAX_VALUE)"
    constexpr i64 kMost = 2147483647;
    return static_cast<i32>((due % kMost + kMost) % kMost);
}

// `clear` takes an identifier: a tag that was put off, which is known by "#...", cannot be named by it.
i32 Game::Packs::schedule_clear(Invocation& in) {
    const std::string id(in.string("function"));
    const u32 count = in.game.shared_.timers().remove(id);
    if (count == 0) return in.fail(tr("commands.schedule.cleared.failure").arg(id));
    in.success(tr("commands.schedule.cleared.success").arg(count).arg(id));
    return static_cast<i32>(count);
}

void Game::Packs::suggest_functions(Game& g, std::string_view typed, std::vector<std::string>& out) {
    // SharedSuggestionProvider.suggestResource(tags, p, "#"): all of them for nothing typed, else what is typed behind its own
    // '#'
    if (typed.empty() || typed[0] == '#')
        for (const packs::FunctionTag& tag : g.library_->functions->tags)
            if (cmd::suggests_resource(typed.substr(typed.empty() ? 0 : 1), tag.id)) out.push_back("#" + tag.id);
    for (const packs::Function& f : g.library_->functions->all)
        if (cmd::suggests_resource(typed, f.id)) out.push_back(f.id);
}

}  // namespace server
