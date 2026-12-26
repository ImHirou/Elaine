// SPDX-License-Identifier: GPL-3.0-or-later
// The lines a pack has most of - `/scoreboard players set | add | remove | get | reset | operation` - where nobody hears what
// comes of them (server/commands/run.hpp: KeptLine::quick).
//
// They are what server/commands/scoreboard.cpp has them be, in the same order and with the same results, less what only somebody
// who reads the answer needs: what each holder and the objective are called, as they are shown. That is most of what such a line
// costs. The scoreboard is the server's, so it is done in the game that has the run, wherever its source is; the players are told
// what became of a score they are shown as the loop ends, once, however often it was written.
#include "server/commands/run.hpp"
#include "server/records/scores.hpp"

namespace server {

// False: it is not for here - an objective that shows its scores under what their holders are called now, more of them than are
// quickly gone through -, and nothing was done.
bool Game::Run::quick(const KeptLine& line, const cmd::Source& source, run::Came& came) {
    using Quick = KeptLine::Quick;
    const std::span<const cmd::Invocation::Step> steps = line.steps;  // scoreboard players <what> <targets> <objective> ...
    came = {};
    names_.clear();
    name_ends_.clear();
    if (score_names(*steps[3].value, source, line.quick != Quick::kGet, line.quick == Quick::kGet, names_, name_ends_))
        return true;
    const usize targets = name_ends_.size();
    if (UNLIKELY(line.quick == Quick::kOperation)) {
        if (score_names(*steps[6].value, source, true, false, names_, name_ends_)) return true;
        if (targets * (name_ends_.size() - targets) > 64) return false;
    }
    const auto name = [&](usize i) {
        const u32 from = i ? name_ends_[i - 1] : 0;
        return std::string_view(names_).substr(from, name_ends_[i] - from);
    };
    Scoreboard::Held held(g.scoreboard());
    if (line.quick == Quick::kReset && steps.size() == 4) {
        for (usize i = 0; i < targets; ++i) held.reset(name(i));
        came = {true, static_cast<i32>(targets)};
        return true;
    }
    const Objective* const o = held.objective(steps[4].value->text);
    const bool writes = line.quick != Quick::kGet && line.quick != Quick::kReset;
    if (!o || (writes && criterion::read_only(o->criterion))) return true;  // ObjectiveArgument.getWritableObjective
    if (writes && UNLIKELY(o->auto_update)) return false;
    i32 total = 0;
    switch (line.quick) {
        case Quick::kGet: {
            const Score* const s = held.score(name(0), *o);
            if (!s) return true;
            total = s->value;
            break;
        }
        case Quick::kReset:
            for (usize i = 0; i < targets; ++i) held.reset(name(i), o->name);
            total = static_cast<i32>(targets);
            break;
        case Quick::kSet:
        case Quick::kAdd:
        case Quick::kRemove: {
            const i32 n = steps[5].value->integer;
            for (usize i = 0; i < targets; ++i) {
                Scoreboard::Held::Access score = held.access(name(i), *o);
                score.set(line.quick == Quick::kSet   ? n
                          : line.quick == Quick::kAdd ? java_add(score.get(), n)
                                                      : java_sub(score.get(), n));
                total = java_add(total, score.get());
            }
            break;
        }
        default: {  // <targets> <targetObjective> <operation> <source> <sourceObjective>
            const Objective* const from = held.objective(steps[7].value->text);
            if (!from) return true;
            const u32 op = static_cast<u32>(steps[5].value->integer);
            const bool swaps = cmd::kOperations[op] == "><";
            if (swaps && (from->auto_update || criterion::read_only(from->criterion))) return false;
            for (usize i = 0; i < targets; ++i) {
                Scoreboard::Held::Access a = held.access(name(i), *o);
                for (usize k = targets; k < name_ends_.size(); ++k) {
                    Scoreboard::Held::Access b = held.access(name(k), *from);
                    const i32 was = a.get();
                    i32 now = b.get();
                    if (!swaps && !Scores::operate(op, was, now, now)) return true;  // (divided by nought: what is done stays)
                    a.set(now);
                    if (swaps) b.set(was);
                }
                total = java_add(total, a.get());
            }
            break;
        }
    }
    came = {true, total};
    return true;
}

}  // namespace server
