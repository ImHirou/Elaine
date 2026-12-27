// SPDX-License-Identifier: GPL-3.0-or-later
// Who begins a run, the command at the end of each of its lines, and what its callbacks write (server/commands/run.hpp).
#include "server/commands/run.hpp"

#include <utility>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "base/platform.hpp"
#include "proto/entity_codec.hpp"
#include "server/custom_bars.hpp"
#include "server/dimensions.hpp"
#include "server/items/loot_level.hpp"
#include "server/records/scores.hpp"

namespace server {

using text::Text;

namespace {
Text tr(std::string_view key) { return Text::translatable(key); }
}  // namespace

// ---------------------------------------------------------------------------- who begins one

// Commands.performCommand: the line read as this source may, then carried out - or what is wrong with it said, and where. Where
// it goes on in another dimension that one stands still for it, and all of it is done when this returns (server/floor.hpp).
Outcome Game::run_command(const cmd::Source& source, std::string_view line, bool wanted, ReadLine* beside) {
    // What a command has others hear and see is not counted against the player whose packet it came with (may_be_loud), be it
    // typed or on a sign. What is counted is how often one is run: a line by detect_spam, a click by use_sign.
    const u32 acting = std::exchange(acting_, kNone);
    const entity::Handle who = acting < players_.size() ? ents_.handle(acting) : 0;
    Outcome came;
    {
        const InOneGo whole(*this);
        came = run_->line(source, line, wanted, beside);
    }
    acting_ = ents_.resolve(who);  // (another row perhaps, or none: a command may take players out)
    return came;
}

// A line that is a command and nothing more, done here and now: no part of a run that is under way, and counted by none. `level`:
// what it is read with, which is not always what its source may.
Outcome Game::do_command(const cmd::Source& source, std::string_view words, u8 level, bool forked) {
    cmd::Error why;
    const KeptLines::Line line = run_->lines.read(words, level, why);
    if (!line) return unreadable(source, words, why), Outcome{};
    const InOneGo whole(*this);
    const Tables::Line pays(*this, &source);
    Fault fault;
    const Outcome came = carry_out(*line, source, forked, false, fault);
    if (fault) command_failure(source, *fault);
    return came;
}

// The packs are others: what was read of the old ones goes now, and they with it.
void Game::packs_changed() { run_->lines.look(); }

// Commands.finishParsing: what is wrong with a line, and the line up to there.
void Game::unreadable(const cmd::Source& source, std::string_view words, const cmd::Error& why) {
    command_failure(source, why.message);
    if (why.cursor >= 0) command_failure(source, cmd::error_context(words, why.cursor));
}

// (`words`, and what is beside them, are looked at before anything is run: a command block may take itself away.)
Outcome Game::Run::line(const cmd::Source& source, std::string_view words, bool wanted, ReadLine* beside) {
    cmd::Error why;
    KeptLines::Line read = lines.read(words, source.level, why, beside);
    if (!read) return g.unreadable(source, words, why), Outcome{};
    if (UNLIKELY(begun != nullptr)) return begun->push_back({source, std::string(words)}), Outcome{};
    Outcome came;
    Queue::Callback told;
    if (wanted && !running) {
        told = queue.writes();
        told->write.kind = Write::kCounts;
        told->write.came = &came;
    }
    queue.begin(std::move(read), source, std::move(told));
    if (running) return came;
    go();
    if (UNLIKELY(!broken.empty())) {
        g.command_failure(source, tr("command.failed").hover_text(Text::literal(broken)));
        broken.clear();
    }
    // (As Game::not_done says it of a line that was not begun: an answer of nothing is what one gets that was done.)
    if (UNLIKELY(broken_off_) && (source.told == cmd::Source::kPlayer || source.told == cmd::Source::kRemote))
        g.command_failure(source, Text::literal("The server stops, and this is not carried out to its end"));
    return came;
}
void Game::Run::begin(Begun&& what) {
    if (UNLIKELY(begun != nullptr)) return begun->push_back(std::move(what));
    if (!what.function) return line(what.source, what.what, false, nullptr), void();
    // (By its name, which is the same in every game.)
    if (const packs::Function* const f = g.library_->function(what.what))
        call(static_cast<u32>(f - g.library_->functions->all.data()), what.source);
}

void Game::Run::go() {
    running = true;
    worked_ = 0, began_ns_ = 0, told_of_ = false, broken_off_ = false;
    LootWork* const outer = std::exchange(g.loot_work_, &queue.purse());
    queue.run(g.max_command_sequence_length_, g.max_command_forks_);
    g.loot_work_ = outer;
    running = false;
    commands += queue.ran();
    fault.reset();
    // (Whatever a run has kept is somebody's who waits for it to be let go: an answer by RCON goes out with the last source of
    // its line.)
    DCHECK(queue.holds_nothing());
    empty_all();
    // (One in ten thousand has taken that much, and was no moment: the machine has it back.)
    if (UNLIKELY(queue.let_go() > usize{32} << 20)) base::give_memory_back();
}
void Game::Run::empty_all() {
    constexpr usize kKept = usize{256} << 10;
    run::empty(next_, kKept), run::empty(found_, kKept), run::empty(slots_, kKept), run::empty(answers_, kKept);
    run::empty(counts_, kKept), run::empty(name_ends_, kKept);
    if (UNLIKELY(names_.capacity() > kKept)) names_ = {};
    called_of_.reset();  // (a library that is another's by then would be kept by this alone)
}

void Game::Run::stopped() {
    const std::string_view what = queue.at();
    LOG_WARN("the server stops, and this is not carried out to its end: %.*s", static_cast<int>(what.size()), what.data());
    broken_off_ = true;
}
// (From the first look on: what a run did before that is no time.)
void Game::Run::look_at_the_clock() {
    worked_ = 0;
    const u64 now = base::now_ns();
    if (began_ns_ == 0) began_ns_ = now;
    if (told_of_ || now - began_ns_ < 10 * base::kNsPerSec) return;
    told_of_ = true;
    const std::string_view what = queue.at();
    LOG_WARN("%.*s has held the tick of %.*s for ten seconds, and goes on: max_command_sequence_length is %d",
             static_cast<int>(what.size()), what.data(), static_cast<int>(kDimensions[g.dimension_].name.size()),
             kDimensions[g.dimension_].name.data(), g.max_command_sequence_length_);
}
void Game::Run::broke(std::string_view what) {
    if (!running) return;  // (the command of another game's run, or none: it has failed, and that is all)
    broken = what;
    queue.end();
}

void Game::Run::out_of_commands() {
    LOG_INFO("Command execution stopped due to limit (executed %d commands)", std::max(1, g.max_command_sequence_length_));
}
void Game::Run::out_of_room() {
    LOG_ERROR("Command execution stopped due to command queue overflow (max %zu)", Queue::kMostQueued);
}

// ---------------------------------------------------------------------------- the command

run::Came Game::Run::command(const KeptLines::Line& line, const cmd::Source& source, bool forked, bool wanted) {
    if (UNLIKELY(put_off)) return {};  // (by the first of its sources)
    run::Came came;
    if (UNLIKELY(line->last.stage != cmd::Stage::kNothing)) {
        came = tested(line, source, forked);
    } else {
        if (line->quick != KeptLine::Quick::kNo && source.silent && !traced() && quick(*line, source, came)) return came;
        if (UNLIKELY(line->in_turn) && g.waits_its_turn(*line, source)) return {};
        const Outcome all = g.carry_out(*line, source, forked, wanted, fault);
        came = {all.success, all.result};
    }
    // (Instead of what the command made of it, "No entity was found".)
    if (UNLIKELY(overspent())) fault = Text::literal(Tables::kTooMuch);
    if (UNLIKELY(came.success && fault)) say_wrong(source);  // (done in one dimension, and in another not)
    return came;
}

// ---------------------------------------------------------------------------- what is told

void Game::Run::report(Write& w, const cmd::Source& source, const KeptLines::Body& function) {
    w.kind = Write::kSays;
    w.says = std::make_unique<Write::Says>(source, function);
}

void Game::Run::write(Write& w, bool success, i32 result) {
    if (UNLIKELY(put_off)) return;
    switch (w.kind) {
        case Write::kNothing: break;
        case Write::kCounts: {
            Outcome& came = *w.came;
            came.success = success, came.result = result;
            if (success) came.count = java_add(came.count, 1);
            break;
        }
        case Write::kSays:  // (whatever it returned, a failure too: of that it says nought)
            g.command_success(w.says->source, tr("commands.function.result").arg(w.says->function->id()).arg(result), true);
            break;
        case Write::kTraces: {  // RESPONSE_TRACE, of "tracker.dispatch(CommandResponseTracker.ElementType.ANY, ...)"
            const Write::Says& says = *w.says;
            Text said =
                tr(says.functions == 1 ? "commands.debug.function.success.single" : "commands.debug.function.success.multiple");
            said.arg(result);
            if (says.functions == 1)
                said.arg(says.function->id());
            else
                said.arg(says.functions);
            g.command_success(says.source, said.arg(w.words), true);
            break;
        }
        case Write::kScores: store_scores(w, w.result ? result : success ? 1 : 0); break;
        case Write::kBar: {  // CustomBossEvent.setValue, setMax. (One that is gone by now is in vanilla's hand, and nobody's.)
            CustomBar* const bar = g.custom_bars_.find(w.part->v[0]->text);
            if (!bar) break;
            const i32 to = w.result ? result : success ? 1 : 0;
            i32& now = w.part->which == 0 ? bar->value : bar->max;
            if (now == to) break;
            now = to;
            g.write_bar(*bar, w.part->which == 0 ? Setting::kBossBarValue : Setting::kBossBarMax, to);
            break;
        }
        case Write::kData: {
            DataThere there{&w, w.result ? result : success ? 1 : 0};
            g.have(w.game, &store_there, there);
            break;
        }
    }
}

// ExecuteCommand.storeValue: "scoreboard.getOrCreatePlayerScore(name, objective).set(value)", of each.
void Game::Run::store_scores(const Write& w, i32 value) {
    const auto name = [&](usize i) { return std::string_view(w.words).substr(w.ends[i - 1], w.ends[i] - w.ends[i - 1]); };
    bool named = false;  // displayAutoUpdate: under what its holder is called now
    {
        Scoreboard::Held held(g.scoreboard());
        const Objective* const of = held.objective(w.objective());
        if (!of) return;  // (taken away since: vanilla writes into one that nobody has)
        named = of->auto_update;
        if (LIKELY(!named)) {
            for (usize i = 1; i < w.ends.size(); ++i)
                if (UNLIKELY(!held.access(name(i), *of).set(value))) return broke("Cannot modify read-only score");
        }
    }
    if (UNLIKELY(named)) {
        std::vector<std::vector<u8>> called;
        for (usize i = 1; i < w.ends.size(); ++i) called.push_back(Scores::called_now(g, name(i)));
        Scoreboard::Held held(g.scoreboard());
        const Objective* const of = held.objective(w.objective());
        for (usize i = 1; i < w.ends.size() && of; ++i)
            if (UNLIKELY(!held.access(name(i), *of).set(value, called[i - 1]))) return broke("Cannot modify read-only score");
    }
    if (!w.quiet) g.tell_scoreboard();
}

// ExecuteCommand.storeData, of what the target has now: "path.set(data, constructor.apply(value))".
void Game::Run::store_there(Game& g, DataThere& there) {
    const Write& w = *there.write;
    DataTarget target;
    target.kind = w.of, target.pos = w.pos, target.slot = w.slot;
    if (target.kind == DataTarget::kStorage) target.storage = w.words;
    if (target.kind == DataTarget::kEntity) {
        const u32 row = g.ents_.by_slot(target.slot),
                  now = row != kNone && g.ents_.uuid[row] == w.who ? row : g.entity_with(w.who);
        if (now == kNone) return;
        target.slot = g.ents_.slot[now];
    }
    double v = static_cast<double>(there.value) * w.part->v[2]->number;
    u8 tag[1 + 8];
    u8* p = tag + 1;
    switch (static_cast<cmd::Number>(w.part->which)) {
        case cmd::Number::kInt: tag[0] = nbt::kInt, p = proto::put_be32(p, static_cast<u32>(proto::java_int(v))); break;
        case cmd::Number::kFloat: {
            const float f = static_cast<float>(v);
            tag[0] = nbt::kFloat, p = proto::put_f32(p, f == 0.0f ? 0.0f : f);  // (FloatTag.valueOf: of two noughts one)
            break;
        }
        case cmd::Number::kShort:
            tag[0] = nbt::kShort, p = proto::put_be16(p, static_cast<u16>(proto::java_int(v)));  // "(short) (int) (...)"
            break;
        case cmd::Number::kLong: {
            const i64 whole = v != v                        ? 0
                              : v >= 9223372036854775808.0  ? INT64_MAX
                              : v <= -9223372036854775808.0 ? INT64_MIN
                                                            : static_cast<i64>(v);
            tag[0] = nbt::kLong, p = proto::put_be64(p, static_cast<u64>(whole));
            break;
        }
        case cmd::Number::kDouble: tag[0] = nbt::kDouble, p = proto::put_f64(p, v == 0.0 ? 0.0 : v); break;
        case cmd::Number::kByte: tag[0] = nbt::kByte, p = proto::put_u8(p, static_cast<u8>(proto::java_int(v))); break;
    }
    nbt::Doc doc;
    if (doc.parse({tag, static_cast<usize>(p - tag)}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return;
    DataAccess::store(g, target, w.part->v[1]->path, doc.root());
}

}  // namespace server
