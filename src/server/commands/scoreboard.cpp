// SPDX-License-Identifier: GPL-3.0-or-later
// /scoreboard and /trigger: ScoreboardCommand, TriggerCommand - a method of theirs for each way of writing them: what it asks,
// in the order it asks, what it does, what it says and what it returns.
//
// The scoreboard is the server's (server/records/scoreboard.hpp), so one game runs the line, whomever it names: whose scores are
// meant is only read (Game::Scores::holders). What an argument names is looked up before the store is held, and all that a line
// writes is written while it is - no other dimension sees half of it, or comes between -; then this game's players are told of
// it, and behind that the source is answered, as in vanilla, where every write sends its packet there and then.
#include "server/commands/run.hpp"
#include "server/records/scores.hpp"

namespace server {

using cmd::Invocation;
using text::Color;
using text::Text;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

// ComponentUtils.formatList: the one, or all of them with grey commas between.
Text format_list(std::vector<Text> each) {
    if (each.size() == 1) return std::move(each[0]);
    Text all;
    for (usize i = 0; i < each.size(); ++i) {
        if (i) all.append(Text::literal(", ").color(Color::kGray));
        all.append(std::move(each[i]));
    }
    return all;
}

// Objective.getFormattedDisplayName: its title in brackets, with its name under the mouse.
Text formatted(const Objective& o) {
    return tr("chat.square_brackets").arg(Text::encoded(o.title).hover_text(Text::literal(o.name)));
}

// CommandResponseTracker: how many a line wrote something of, which one that was where it was one, and what they have in all. Of
// `any` they are counted whatever they have now, else only those whose number is not nought: "Set [x] for 0 entities to 0" is
// what vanilla says of a score that is set to nought.
struct Tracker {
    i32 total = 0;
    u32 count = 0, nonzero = 0;
    const ScoreHolder *only = nullptr, *only_nonzero = nullptr;
    void track(const ScoreHolder& who, i32 value = 1) {
        total = java_add(total, value);
        only = ++count == 1 ? &who : nullptr;
        if (value != 0) only_nonzero = ++nonzero == 1 ? &who : nullptr;
    }
    template <class One, class Many>
    i32 say(Invocation& in, bool any, One&& one, Many&& many) const {
        const ScoreHolder* const first = any ? only : only_nonzero;
        in.success(first ? one(first->shown) : many(any ? count : nonzero));
        return total;
    }
};

// ObjectiveArgument.getObjective, getWritableObjective: null, and what is said of it.
const Objective* objective(const Scoreboard::Held& held, const std::string& name, bool writable, Text& why) {
    const Objective* const o = held.objective(name);
    if (!o)
        why = tr("arguments.objective.notFound").arg(name);
    else if (writable && criterion::read_only(o->criterion))
        why = tr("arguments.objective.readonly").arg(name);
    else
        return o;
    return nullptr;
}

}  // namespace

// OperationArgument.getSimpleOperation, by the operation's place among cmd::kOperations. False: divided by nought.
bool Game::Scores::operate(u32 op, i32 a, i32 b, i32& out) {
    switch (op) {
        case 0: out = b; return true;
        case 1: out = java_add(a, b); return true;
        case 2: out = java_sub(a, b); return true;
        case 3: out = java_mul(a, b); return true;
        case 4:    // Mth.floorDiv
        case 5: {  // Mth.positiveModulo: Math.floorMod
            if (b == 0) return false;
            const i64 x = a, y = b;
            const i64 whole = x / y - ((x % y != 0 && (x < 0) != (y < 0)) ? 1 : 0);
            out = static_cast<i32>(op == 4 ? whole : x - whole * y);
            return true;
        }
        case 6: out = std::min(a, b); return true;
        default: out = std::max(a, b); return true;
    }
}

// ---------------------------------------------------------------------------- /scoreboard objectives

i32 Game::Scores::objectives(Invocation& in) {
    Game& g = in.game;
    Scoreboard& board = g.scoreboard();
    const std::string_view what = in.steps[2].name;
    Text why, said;
    i32 result = 0;
    if (what == "list") {
        std::vector<Text> each;
        Scoreboard::Held(board).each_objective([&](const Objective& o) { each.push_back(formatted(o)); });
        const i32 n = static_cast<i32>(each.size());
        in.success(n == 0 ? tr("commands.scoreboard.objectives.list.empty")
                          : tr("commands.scoreboard.objectives.list.success").arg(n).arg(format_list(std::move(each))),
                   false);
        return n;
    }
    if (what == "add") {
        Objective made;
        made.name = in.value("objective")->text;
        made.criterion = static_cast<criterion::Id>(in.integer("criteria"));
        made.hearts = criterion::hearts(made.criterion);  // getDefaultRenderType
        if (in.value("displayName")) {
            if (!resolved(in, "displayName", made.title)) return 0;
        } else {
            base::ByteBuf title;
            Text::literal(made.name).encode(title);
            made.title.assign(title.data, title.data + title.len);
        }
        said = tr("commands.scoreboard.objectives.add.success").arg(formatted(made));
        Scoreboard::Held held(board);
        if (!held.add_objective(std::move(made))) why = tr("commands.scoreboard.objectives.add.duplicate");
        result = static_cast<i32>(held.objectives());
    } else if (what == "remove") {
        Scoreboard::Held held(board);
        if (const Objective* const o = objective(held, in.value("objective")->text, false, why)) {
            said = tr("commands.scoreboard.objectives.remove.success").arg(formatted(*o));
            held.remove_objective(in.value("objective")->text);
            result = static_cast<i32>(held.objectives());
        }
    } else if (what == "setdisplay") {
        const u32 slot = static_cast<u32>(in.integer("slot"));
        const cmd::Value* const name = in.value("objective");
        Scoreboard::Held held(board);
        if (!name) {
            if (!held.shown(slot))
                why = tr("commands.scoreboard.objectives.display.alreadyEmpty");
            else
                held.show(slot, {}), said = tr("commands.scoreboard.objectives.display.cleared").arg(display_slot::kNames[slot]);
        } else if (const Objective* const o = objective(held, name->text, false, why)) {
            if (held.shown(slot) == o) {
                why = tr("commands.scoreboard.objectives.display.alreadySet");
            } else {
                said =
                    tr("commands.scoreboard.objectives.display.set").arg(display_slot::kNames[slot]).arg(Text::encoded(o->title));
                held.show(slot, name->text);
            }
        }
    } else {
        return modify(in);
    }
    g.tell_scoreboard();
    if (!why.empty()) return in.fail(why);
    in.success(said);
    return result;
}

// addNumberFormats: `blank`, `fixed <contents>`, `styled <style>`, or nothing, which is none. False: its text cannot be
// resolved - which is asked before anything else of the line is.
bool Game::Scores::number_format(Invocation& in, NumberFormat& out) {
    if (in.value("contents")) {
        out.kind = NumberFormat::kFixed;
        return resolved(in, "contents", out.tag);
    }
    if (const cmd::Value* const style = in.value("style"))
        out.kind = NumberFormat::kStyled, out.tag = style->tag;
    else if (in.steps.back().name == "blank" && !in.steps.back().value)
        out.kind = NumberFormat::kBlank;
    return true;
}

// `objectives modify <objective> ...`: what changes nothing says nothing (but a number's format, which is always written).
i32 Game::Scores::modify(Invocation& in) {
    Scoreboard& board = in.game.scoreboard();
    const std::string& name = in.value("objective")->text;
    const std::string_view what = in.steps[4].name;
    NumberFormat format;
    if (what == "numberformat" && !number_format(in, format)) return 0;
    Text why;
    {
        const Scoreboard::Held held(board);
        objective(held, name, false, why);
    }
    if (!why.empty()) return in.fail(why);
    std::vector<u8> title;
    if (what == "displayname" && !resolved(in, "displayName", title)) return 0;
    Text said;
    {
        Scoreboard::Held held(board);
        const Objective* const o = objective(held, name, false, why);
        if (!o) {
            // (another dimension took it away in between)
        } else if (what == "displayname") {
            if (o->title != title) {
                held.change_objective(name, [&](Objective& to) { to.title = title; });
                said = tr("commands.scoreboard.objectives.modify.displayname").arg(name).arg(formatted(*o));
            }
        } else if (what == "rendertype") {
            const bool hearts = in.steps[5].name == "hearts";
            if (o->hearts != hearts) {
                held.change_objective(name, [&](Objective& to) { to.hearts = hearts; });
                said = tr("commands.scoreboard.objectives.modify.rendertype").arg(formatted(*o));
            }
        } else if (what == "displayautoupdate") {
            const bool on = in.boolean("value");
            if (o->auto_update != on) {
                held.change_objective(name, [&](Objective& to) { to.auto_update = on; });
                said = tr(on ? "commands.scoreboard.objectives.modify.displayAutoUpdate.enable"
                             : "commands.scoreboard.objectives.modify.displayAutoUpdate.disable")
                           .arg(name)
                           .arg(formatted(*o));
            }
        } else {
            held.change_objective(name, [&](Objective& to) { to.format = format; });
            said = tr(format.kind != NumberFormat::kNone ? "commands.scoreboard.objectives.modify.objectiveFormat.set"
                                                         : "commands.scoreboard.objectives.modify.objectiveFormat.clear")
                       .arg(name);
        }
    }
    in.game.tell_scoreboard();
    if (!why.empty()) return in.fail(why);
    if (!said.empty()) in.success(said);
    return 0;
}

// ---------------------------------------------------------------------------- /scoreboard players

i32 Game::Scores::players(Invocation& in) {
    Game& g = in.game;
    Scoreboard& board = g.scoreboard();
    const std::string_view what = in.steps[2].name;
    if (what == "operation") return operation(in);
    Text why;
    std::vector<ScoreHolder> whose;

    if (what == "list") {
        if (!in.value("target")) {
            std::vector<Text> each;
            // (Taken first: a temporary in the head of a loop lives as long as the loop, and this one holds the mutex.)
            const std::vector<std::string> all = Scoreboard::Held(board).tracked();
            for (const std::string& name : all) each.push_back(Text::literal(name));
            const i32 n = static_cast<i32>(each.size());
            in.success(n == 0 ? tr("commands.scoreboard.players.list.empty")
                              : tr("commands.scoreboard.players.list.success").arg(n).arg(format_list(std::move(each))),
                       false);
            return n;
        }
        if (!score_holders(in, "target", false, whose)) return 0;
        std::vector<Text> lines;
        Scoreboard::Held(board).scores_of(whose[0].name, [&](const Objective& o, const Score& s) {
            lines.push_back(tr("commands.scoreboard.players.list.entity.entry").arg(formatted(o)).arg(s.value));
        });
        const i32 n = static_cast<i32>(lines.size());
        in.success(n == 0 ? tr("commands.scoreboard.players.list.entity.empty").arg(whose[0].shown)
                          : tr("commands.scoreboard.players.list.entity.success").arg(whose[0].shown).arg(n),
                   false);
        for (const Text& line : lines) in.success(line, false);
        return n;
    }

    NumberFormat format;
    const bool shows = what == "display", names = shows && in.steps[3].name == "name";
    if (shows && !names && !number_format(in, format)) return 0;
    if (!score_holders(in, what == "get" ? "target" : "targets", what != "get", whose)) return 0;
    const cmd::Value* const of = in.value("objective");
    std::vector<u8> name;
    if (names && in.value("name")) {
        {
            const Scoreboard::Held held(board);
            objective(held, of->text, false, why);
        }
        if (!why.empty()) return in.fail(why);
        if (!resolved(in, "name", name)) return 0;
    }

    Tracker done;
    Text title;  // the objective's formatted name
    const i32 n = in.integer("score");
    i32 result = 0;
    {
        Scoreboard::Held held(board);
        const Objective* o = nullptr;
        if (of) {
            o = objective(held, of->text, what == "set" || what == "add" || what == "remove", why);
            if (o) title = formatted(*o);
        }
        if (of && !o) {
            // (said below)
        } else if (what == "get") {
            const Score* const s = held.score(whose[0].name, o->name);
            if (!s)
                why = tr("commands.scoreboard.players.get.null").arg(o->name).arg(whose[0].shown);
            else
                result = s->value;
        } else if (what == "reset") {
            for (const ScoreHolder& h : whose) {
                if (o)
                    held.reset(h.name, o->name);
                else
                    held.reset(h.name);
                done.track(h);
            }
        } else if (what == "enable") {
            if (o->criterion != criterion::kTrigger) {
                why = tr("commands.scoreboard.players.enable.invalid");
            } else {
                for (const ScoreHolder& h : whose) {
                    Scoreboard::Held::Access score = held.access(h.name, *o);
                    if (!score.locked()) continue;
                    score.lock(false);
                    done.track(h);
                }
                if (done.nonzero == 0) why = tr("commands.scoreboard.players.enable.failed");
            }
        } else {
            for (const ScoreHolder& h : whose) {
                Scoreboard::Held::Access score = held.access(h.name, *o);
                if (what == "set") {
                    score.set(n, h.called);
                    done.track(h, n);
                } else if (what == "add" || what == "remove") {
                    score.set(what == "add" ? java_add(score.get(), n) : java_sub(score.get(), n), h.called);
                    done.track(h, score.get());
                } else {
                    if (names)
                        score.display(name);
                    else
                        score.format(format);
                    done.track(h);
                }
            }
        }
    }
    g.tell_scoreboard();
    if (!why.empty()) return in.fail(why);

    if (what == "get") {
        in.success(tr("commands.scoreboard.players.get.success").arg(whose[0].shown).arg(result).arg(title), false);
        return result;
    }
    if (what == "reset" && !of)
        return done.say(
            in, false, [&](const Text& who) { return tr("commands.scoreboard.players.reset.all.single").arg(who); },
            [&](u32 count) { return tr("commands.scoreboard.players.reset.all.multiple").arg(count); });
    if (what == "reset" || what == "enable") {
        const std::string key =
            what == "reset" ? "commands.scoreboard.players.reset.specific." : "commands.scoreboard.players.enable.success.";
        return done.say(
            in, false, [&](const Text& who) { return tr(key + "single").arg(title).arg(who); },
            [&](u32 count) { return tr(key + "multiple").arg(title).arg(count); });
    }
    if (what == "set")
        return done.say(
            in, false,
            [&](const Text& who) { return tr("commands.scoreboard.players.set.success.single").arg(title).arg(who).arg(n); },
            [&](u32 count) { return tr("commands.scoreboard.players.set.success.multiple").arg(title).arg(count).arg(n); });
    if (what == "add" || what == "remove") {
        const std::string key = "commands.scoreboard.players." + std::string(what) + ".success.";
        return done.say(
            in, true, [&](const Text& who) { return tr(key + "single").arg(n).arg(title).arg(who).arg(done.total); },
            [&](u32 count) { return tr(key + "multiple").arg(n).arg(title).arg(count); });
    }
    if (names && !name.empty()) {
        const std::string key = "commands.scoreboard.players.display.name.set.success.";
        const Text shown = Text::encoded(name);
        return done.say(
            in, false, [&](const Text& who) { return tr(key + "single").arg(shown).arg(who).arg(title); },
            [&](u32 count) { return tr(key + "multiple").arg(shown).arg(count).arg(title); });
    }
    const std::string key = std::string("commands.scoreboard.players.display.") +
                            (names                                ? "name.clear"
                             : format.kind != NumberFormat::kNone ? "numberFormat.set"
                                                                  : "numberFormat.clear") +
                            ".success.";
    return done.say(
        in, false, [&](const Text& who) { return tr(key + "single").arg(who).arg(title); },
        [&](u32 count) { return tr(key + "multiple").arg(count).arg(title); });
}

// `players operation <targets> <targetObjective> <operation> <source> <sourceObjective>`: each target's with each source's, one
// behind the other. A score that is asked for is there from then on, a source's as well. What goes wrong - a division by nought,
// a swap with what is read-only - does so in the middle: what was done until then stays done.
i32 Game::Scores::operation(Invocation& in) {
    Game& g = in.game;
    Scoreboard& board = g.scoreboard();
    std::vector<ScoreHolder> targets, sources;
    Text why;
    if (!score_holders(in, "targets", true, targets)) return 0;
    const std::string &to = in.value("targetObjective")->text, &from = in.value("sourceObjective")->text;
    {
        const Scoreboard::Held held(board);
        objective(held, to, true, why);
    }
    if (!why.empty()) return in.fail(why);
    if (!score_holders(in, "source", true, sources)) return 0;
    u32 op = 0;  // (a literal and an argument are both called `operation`)
    for (const Invocation::Step& s : in.steps)
        if (s.value && s.value->type == cmd::Type::kOperation) op = static_cast<u32>(s.value->integer);
    const bool swaps = cmd::kOperations[op] == "><";
    bool broke = false;
    Tracker done;
    Text title;
    {
        Scoreboard::Held held(board);
        const Objective* const o = objective(held, to, true, why);
        const Objective* const s = o ? objective(held, from, false, why) : nullptr;
        if (s) title = formatted(*o);
        // A source's score is looked up once, in the first target's round and in its turn there - one that is never come to is
        // never made -, and not by every target anew. Of another objective, and not swapped, none of them changes meanwhile: the
        // later targets take the numbers alone, and are written once. (All of it is one hold, which every dimension waits out.
        // Measured over the store alone, 1000 entities += 1000 entities: 0.5 ms, 0.7 where the objective is shown; with a score
        // looked up for each pair it was 150 ms and more.)
        std::vector<Scoreboard::Held::Access> theirs;
        std::vector<i32> numbers;
        const bool apart = !swaps && from != to;
        theirs.reserve(sources.size());
        for (const ScoreHolder& target : targets) {
            if (!why.empty()) break;
            Scoreboard::Held::Access a = held.access(target.name, *o);
            if (apart && !theirs.empty()) {
                i32 now = a.get();
                usize i = 0;
                while (i < numbers.size() && operate(op, now, numbers[i], now)) ++i;
                if (i > 0) a.set(now, target.called);
                if (i < numbers.size())
                    why = tr("arguments.operation.div0");
                else
                    done.track(target, now);
                continue;
            }
            for (usize i = 0; i < sources.size(); ++i) {
                const ScoreHolder& source = sources[i];
                if (i == theirs.size())
                    theirs.push_back(held.access(source.name, *s));
                else
                    theirs[i].asked_again();
                Scoreboard::Held::Access& b = theirs[i];
                const i32 was = a.get();
                i32 now = b.get();
                if (apart) numbers.push_back(now);
                if (!swaps && !operate(op, was, now, now)) {
                    why = tr("arguments.operation.div0");
                    break;
                }
                a.set(now, target.called);
                if (swaps && !b.set(was, source.called)) {
                    // (an exception nobody expects: it ends the run, and Commands.performCommand says "An unexpected error ..."
                    // with what it says)
                    why = tr("command.failed").hover_text(Text::literal("Cannot modify read-only score"));
                    broke = true;
                    break;
                }
            }
            if (why.empty()) done.track(target, a.get());
        }
    }
    g.tell_scoreboard();
    if (broke && g.run_->running) {
        g.run_->broke("Cannot modify read-only score");
        in.failed = true;
        return 0;
    }
    if (!why.empty()) return in.fail(why);
    return done.say(
        in, true,
        [&](const Text& who) {
            return tr("commands.scoreboard.players.operation.success.single").arg(title).arg(who).arg(done.total);
        },
        [&](u32 count) { return tr("commands.scoreboard.players.operation.success.multiple").arg(title).arg(count); });
}

i32 Game::Scores::scoreboard(Invocation& in) { return in.steps[1].name == "objectives" ? objectives(in) : players(in); }

// ---------------------------------------------------------------------------- /trigger

// TriggerCommand.getScore, then add(1), add(value) or set(value): what somebody enabled for this player, once.
i32 Game::Scores::trigger(Invocation& in, u32 pi) {
    Game& g = in.game;
    Scoreboard& board = g.scoreboard();
    const std::string who = name_of(g, pi);
    const std::vector<u8> shown = board.wants_names(criterion::kTrigger) ? called(g, pi) : std::vector<u8>();
    const cmd::Value* const value = in.value("value");
    const bool sets = value && in.steps[2].name == "set";
    const i32 n = value ? value->integer : 1;
    Text why, title;
    i32 result = 0;
    {
        Scoreboard::Held held(board);
        const Objective* const o = objective(held, in.value("objective")->text, false, why);
        const Score* const s = o ? held.score(who, o->name) : nullptr;
        if (!o) {
            // (said below)
        } else if (o->criterion != criterion::kTrigger) {
            why = tr("commands.trigger.failed.invalid");
        } else if (!s || s->locked) {
            why = tr("commands.trigger.failed.unprimed");
        } else {
            title = formatted(*o);
            Scoreboard::Held::Access score = held.access(who, *o);
            score.lock(true);
            if (sets)
                score.set(n, shown);
            else
                score.add(n, shown);
            result = score.get();
        }
    }
    g.tell_scoreboard();
    if (!why.empty()) return in.fail(why);
    if (!value)
        in.success(tr("commands.trigger.simple.success").arg(title));
    else
        in.success(tr(sets ? "commands.trigger.set.success" : "commands.trigger.add.success").arg(title).arg(n));
    return result;
}

}  // namespace server
