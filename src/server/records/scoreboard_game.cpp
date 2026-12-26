// SPDX-License-Identifier: GPL-3.0-or-later
// The scoreboard, as a game has it (docs/conventions/records.md, "The scoreboard"): who of its players is told what, what of
// theirs an objective counts, and what a selector, a text and a client's suggestions ask of it.
#include <algorithm>
#include <cmath>
#include <limits>

#include "nbt/snbt.hpp"
#include "server/commands/data_access.hpp"
#include "server/game.hpp"
#include "server/items/loot_level.hpp"
#include "server/records/score_holders.hpp"
#include "server/records/scores.hpp"
#include "server/records/tracks.hpp"
#include "text/component.hpp"

namespace server {

using text::Text;
namespace cb = proto::cb;
using proto::frame_raw;

namespace {

// Mth.ceil(float): "return (int)Math.ceil((double)v)" - with Java's cast, which stops at either end and makes nought of NaN.
i32 mth_ceil(float v) {
    const double up = std::ceil(static_cast<double>(v));
    if (up != up) return 0;
    return up >= 2147483647.0 ? INT32_MAX : up <= -2147483648.0 ? INT32_MIN : static_cast<i32>(up);
}

}  // namespace

// ---------------------------------------------------------------------------- telling

// Every packet of a reading, framed once - every connection has one compression threshold - and then all of them to each at once.
void Game::Scores::tell(Game& g, Scoreboard::Reading& reading, u32 but) {
    if (UNLIKELY(reading.lost)) {
        for (u32 pi = 0; pi < g.players_.size(); ++pi)
            if (pi != but) forget(g, pi, g.scores_seen_);
        g.scores_seen_ = {};
    }
    g.scratch_.clear();
    reading.each([&](std::span<const u8> body) {
        g.scores_seen_.hear(body);
        frame_raw(g.scratch_, g.s_.compression_threshold, body);  // (one that no frame holds is none)
    });
    if (g.scratch_.len == 0) return;
    for (u32 pi = 0; pi < g.players_.size(); ++pi)
        if (pi != but) g.out(pi).append(g.scratch_.data, g.scratch_.len);
}

void Game::Scores::tell_one(Game& g, u32 pi, Scoreboard::Reading& reading) {
    reading.each([&](std::span<const u8> body) { frame_raw(g.out(pi), g.players_[pi].threshold, body); });
}

void Game::Scores::forget(Game& g, u32 pi, const ScoreboardSeen& seen) {
    for (const std::string& name : seen.objectives) g.send(pi, cb::SetObjective{name, cb::SetObjective::kRemove, {}, false, {}});
    for (const std::string& name : seen.teams)
        g.send(pi, cb::SetPlayerTeam{name, cb::SetPlayerTeam::kRemove, {}, {}, {}, 0, 0, cb::SetPlayerTeam::kNoColor, 0, {}});
}

// What changed since this game last looked, in any dimension, for every player here: as a loop ends, and behind a command that
// wrote something, so that the packets stand before what it answers. (A game nobody is in reads nothing: who comes is told where
// it comes.)
void Game::tell_scoreboard() {
    Scoreboard& board = scoreboard();
    if (LIKELY(board.logged() == scores_told_)) return;
    if (players_.empty()) return;
    Scoreboard::Reading reading;
    Scoreboard::Held(board).read(scores_told_, reading);
    scores_told_ = reading.to;
    Scores::tell(*this, reading, kNone);
}

// PlayerList.updateEntireScoreboard, to who has just joined. What the others here have not been told yet they are told first, as
// of the very moment the newcomer is told everything: from there on this game's players are all told the same.
void Game::send_scoreboard(u32 pi) {
    Scoreboard::Reading others, all;
    {
        Scoreboard& board = scoreboard();
        const Scoreboard::Held held(board);
        if (players_.size() > 1 && board.logged() != scores_told_) held.read(scores_told_, others);
        held.all(all);
    }
    if (others.to != 0) Scores::tell(*this, others, pi);
    if (players_.size() == 1) {
        scores_seen_ = {};
        all.each([&](std::span<const u8> body) { scores_seen_.hear(body); });
    }
    scores_told_ = all.to;
    Scores::tell_one(*this, pi, all);
}

// Who comes from another dimension was told up to `told` there: it is told the rest here, and this game's others theirs.
void Game::Scores::catch_up(Game& g, u32 pi, u64 told, const ScoreboardSeen& seen) {
    Scoreboard& board = g.scoreboard();
    const bool alone = g.players_.size() == 1;
    if (board.logged() == told && (alone || g.scores_told_ == told)) {  // nothing happened meanwhile, which is as good as always
        if (alone) g.scores_told_ = told, g.scores_seen_ = seen;
        return;
    }
    Scoreboard::Reading others, its;
    {
        const Scoreboard::Held held(board);
        if (!alone) held.read(g.scores_told_, others);
        held.read(told, its);
    }
    if (!alone) tell(g, others, pi);
    if (its.lost) forget(g, pi, seen);
    if (alone) {
        g.scores_seen_ = its.lost ? ScoreboardSeen{} : seen;
        its.each([&](std::span<const u8> body) { g.scores_seen_.hear(body); });
    }
    g.scores_told_ = its.to;
    tell_one(g, pi, its);
}

// ---------------------------------------------------------------------------- whose a score is

std::string Game::Scores::name_of(const Game& g, u32 row) {
    return row < g.players_.size() ? g.players_[row].name : text::uuid_string(g.ents_.uuid[row]);
}
std::vector<u8> Game::Scores::called(const Game& g, u32 row) {
    base::ByteBuf shown;
    g.display_name(row).encode(shown);
    return {shown.data, shown.data + shown.len};
}

std::vector<u8> Game::Scores::called_now(Game& g, std::string_view name) {
    for (u32 pi = 0; pi < g.players_.size(); ++pi)
        if (g.players_[pi].name == name) return called(g, pi);
    const Roster::Row* away = nullptr;
    g.others_.each([&](const Roster::Row& row) {
        if (row.name == name) away = &row;
    });
    if (away) {
        base::ByteBuf shown;
        g.player_display_name(away->name, away->uuid).encode(shown);
        return {shown.data, shown.data + shown.len};
    }
    u32 at = 0;
    Uuid uuid;
    cmd::Error none;
    if (name.size() != 36 || !cmd::parse_uuid_argument(name, at, uuid, none) || at != name.size()) return {};
    const u32 row = g.entity_with(uuid);
    return row != kNone ? called(g, row) : std::vector<u8>{};
}

// ---------------------------------------------------------------------------- what is counted

// Scoreboard.forAllObjectives(criterion, holder, ...), noted down. (What its holder is called is asked only where an objective
// of this criterion shows its scores under that: displayAutoUpdate.)
void Game::count_score(u32 row, criterion::Id of, i32 n, bool sets) {
    const std::vector<u8> called = shared_.scoreboard().wants_names(of) ? Scores::called(*this, row) : std::vector<u8>();
    if (LIKELY(row < players_.size())) return note_score(players_[row].name, called, of, n, sets);
    counted_uuids_ = true;
    note_score(text::uuid_string(ents_.uuid[row]), called, of, n, sets);
}
void Game::note_score(std::string_view holder, std::span<const u8> called, criterion::Id of, i32 n, bool sets) {
    counted_.push_back(
        {of, n, static_cast<u32>(counted_names_.len), static_cast<u32>(holder.size()), static_cast<u32>(called.size()), sets});
    counted_names_.append(reinterpret_cast<const u8*>(holder.data()), holder.size());
    counted_names_.append(called.data(), called.size());
}

// What was noted down, in its order, in one hold of the store. It is told of with the rest (tell_scoreboard): of a score that was
// written several times since, its last value alone.
void Game::write_counted() {
    if (counted_.empty()) return;
    {
        Scoreboard::Held held(shared_.scoreboard());
        for (const Counted& c : counted_) {
            const u8* const at = counted_names_.data + c.at;
            const std::string_view name(reinterpret_cast<const char*>(at), c.name);
            held.of_criterion(c.of, name, [&](Scoreboard::Held::Access& score) {
                if (c.sets)
                    score.set(c.n, {at + c.name, c.called});
                else
                    score.add(c.n, {at + c.name, c.called});
            });
        }
    }
    counted_.clear();
    counted_names_.clear();
    counted_uuids_ = false;
}

// ServerPlayer.doTick, between set_health and set_experience: each of six numbers that is another than it was when an objective
// last could have heard of it - whether one did or not: an objective that is made later hears of the next change, as in vanilla.
void Game::Scores::tick(Game& g, u32 pi) {
    Player& p = g.players_[pi];
    Player::Recorded& was = p.recorded;
    const u32 slot = g.ents_.slot[pi];
    const float health = g.health(pi) + g.ents_.absorption(pi);
    const i32 air = g.ents_.air(pi);
    const i32 armor = proto::floor_int(g.ents_.attrs.value(slot, entity::attr::kArmor));  // getArmorValue
    if (LIKELY(health == was.health && p.food.level == was.food && air == was.air && armor == was.armor && p.xp.total == was.xp &&
               p.xp.level == was.level))
        return;
    if (health != was.health) {
        was.health = health;
        g.score_set(pi, criterion::kHealth, mth_ceil(health));
    }
    // (updateScoreForCriteria(..., Mth.ceil((float)number)): through a float, which of a great number is another)
    const auto record = [&](i32& last, i32 now, criterion::Id of) {
        if (now == last) return;
        last = now;
        g.score_set(pi, of, mth_ceil(static_cast<float>(now)));
    };
    record(was.food, p.food.level, criterion::kFood);
    record(was.air, air, criterion::kAir);
    record(was.armor, armor, criterion::kArmor);
    record(was.xp, p.xp.total, criterion::kXp);
    record(was.level, p.xp.level, criterion::kLevel);
}

void Game::Scores::death(Game& g, u32 pi) { g.score_add(pi, criterion::kDeathCount, 1); }

// ServerPlayer.handleTeamKill, both ways: "ownTeam = scoreboard.getPlayersTeam(target.getScoreboardName()); if (ownTeam != null
// && ownTeam.getColor().isPresent()) {...}" - what counts is of the colour of the target's own team, and no owner's.
void Game::Scores::team_kill(Game& g, u32 killer, u32 victim) {
    const u32 victims = g.ents_.teams.of(g.ents_.slot[victim]), killers = g.ents_.teams.of(g.ents_.slot[killer]);
    if (LIKELY((victims | killers) == 0)) return;
    if (const Team* const t = g.team_at(victims); t && t->color < std::size(kTeamColors))
        g.score_add(killer, criterion::kTeamKill + t->color, 1);
    if (const Team* const t = g.team_at(killers); t && t->color < std::size(kTeamColors))
        g.score_add(victim, criterion::kKilledByTeam + t->color, 1);
}

// "killer.awardKillScore(this, source)" (Tracks::award_kill_score), of a player who has gone to another dimension since its hit:
// getKillCredit finds it there. What of that is the scoreboard's is counted here, by its name.
void Game::Scores::kill_from_afar(Game& g, u32 victim) {
    const entity::Ref& by = g.vitals_of(victim).by_player;
    const Roster::Row* const away = by.some ? g.others_.who(by.id) : nullptr;
    if (LIKELY(away == nullptr)) return;
    const Scoreboard& board = g.shared_.scoreboard();
    const auto count = [&](criterion::Id of) {
        if (!board.wants(of)) return;
        base::ByteBuf called;
        if (board.wants_names(of)) g.player_display_name(away->name, away->uuid).encode(called);
        g.note_score(away->name, {called.data, called.len}, of, 1, false);
    };
    count(criterion::kTotalKillCount);
    if (victim < g.players_.size()) count(criterion::kPlayerKillCount);
    if (const Team* const t = g.team_at(g.ents_.teams.of(g.ents_.slot[victim])); t && t->color < std::size(kTeamColors))
        count(criterion::kTeamKill + t->color);
    if (const Team* const t = g.team_at(g.team_of_player(away->name)); t && t->color < std::size(kTeamColors))
        g.score_add(victim, criterion::kKilledByTeam + t->color, 1);
}

// Scoreboard.entityRemoved, of who is no player and is gone for good: nobody's scores are kept by the UUID of who is no more. A
// server that keeps none pays a load for it.
void Game::Scores::gone(Game& g, u32 row) {
    if (row < g.players_.size()) return;
    g.remember_name(row);
    if (UNLIKELY(g.counted_uuids_)) g.write_counted();  // (what it was counted for in this loop goes with it)
    if (LIKELY(!g.shared_.scoreboard().knows_uuids())) return;
    const bool of_team = g.ents_.teams.of(g.ents_.slot[row]) != 0;
    Scoreboard::Held(g.scoreboard()).entity_gone(text::uuid_string(g.ents_.uuid[row]));
    if (of_team) g.follow_teams();  // (it is of none from here on: it may be there for a moment yet, and blow up)
}

// ---------------------------------------------------------------------------- what is asked

// EntitySelectorOptions, "scores": every objective there is, a score of it, and within what is asked - of all of them under one
// lock. False: nobody has what is asked for.
bool Game::Scores::scored(Game& g, const cmd::Selector& sel, const std::vector<std::string>& names, std::vector<bool>& fits) {
    fits.assign(names.size(), true);
    const Scoreboard::Held held(g.scoreboard());
    for (const auto& [objective, range] : sel.scores)
        if (!held.objective(objective)) return fits.assign(names.size(), false), false;
    for (usize i = 0; i < names.size(); ++i) {
        for (const auto& [objective, range] : sel.scores) {
            const Score* const score = held.score(names[i], objective);
            if (score && range.matches(score->value)) continue;
            fits[i] = false;
            break;
        }
    }
    return true;
}
void Game::Scores::keep_scored(Game& g, const cmd::Selector& sel, std::vector<u32>& rows) {
    if (rows.empty()) return;
    const Scoreboard::Held held(g.scoreboard());
    constexpr usize kFew = 8;
    const Objective* few[kFew];
    std::vector<const Objective*> many(sel.scores.size() > kFew ? sel.scores.size() : 0);
    const Objective** const of = many.empty() ? few : many.data();
    for (usize i = 0; i < sel.scores.size(); ++i)
        if (!(of[i] = held.objective(sel.scores[i].first))) return rows.clear();
    std::erase_if(rows, [&](u32 row) {
        char uuid[36];
        const std::string_view name =
            row < g.players_.size() ? std::string_view(g.players_[row].name) : text::uuid_letters(g.ents_.uuid[row], uuid);
        for (usize i = 0; i < sel.scores.size(); ++i) {
            const Score* const score = held.score(name, *of[i]);
            if (!score || !sel.scores[i].second.matches(score->value)) return true;
        }
        return false;
    });
}

// What a client that types is offered: the objectives (ObjectiveArgument), those that somebody's `/trigger` could write
// (ScoreboardCommand.suggestTriggers, TriggerCommand.suggestObjectives), who is online (SUGGEST_SCORE_HOLDERS).
void Game::Scores::suggest(Game& g, u32 pi, const cmd::Registry::Asked& asked, std::vector<std::string>& out) {
    using cmd::Type;
    if (asked.type == Type::kScoreHolder || asked.type == Type::kScoreHolders) {
        for (const Player& p : g.players_) out.push_back(p.name);
        g.others_.each([&](const Roster::Row& row) { out.push_back(row.name); });
        return;
    }
    Scoreboard& board = g.scoreboard();
    if (asked.type == Type::kObjective) {
        Scoreboard::Held(board).each_objective([&](const Objective& o) { out.push_back(o.name); });
        return;
    }
    // Of `scoreboard players enable <targets>`: one that is locked, or was never written, for one of them. Of `trigger`: one
    // that is not, for who types.
    std::vector<std::string> targets;
    const cmd::Value* whose = nullptr;
    for (const cmd::Parsed::Step& s : asked.steps)
        if (s.has_value && s.value.type == Type::kScoreHolders) whose = &s.value;
    if (whose) {
        std::vector<ScoreHolder> holders;
        Scores::holders(g, *whose, g.source_of(pi), nullptr, true, holders);
        for (ScoreHolder& h : holders) targets.push_back(std::move(h.name));
    } else {
        targets.push_back(g.players_[pi].name);
    }
    const Scoreboard::Held held(board);
    held.each_objective([&](const Objective& o) {
        if (o.criterion != criterion::kTrigger) return;
        const bool any = std::any_of(targets.begin(), targets.end(), [&](const std::string& name) {
            const Score* const score = held.score(name, o.name);
            return whose ? !score || score->locked : score && !score->locked;
        });
        if (any) out.push_back(o.name);
    });
}

// ---------------------------------------------------------------------------- who is meant

namespace {

// ScoreHolder.getFeedbackDisplayName, of somebody: what it is called, and under the mouse what it is kept by.
Text feedback_name(std::span<const u8> called, const std::string& name) {
    return Text::encoded(called).hover_text(Text::literal(name));
}

}  // namespace

ScoreHolder Game::Scores::holder(const Game& g, u32 row) {
    ScoreHolder h{name_of(g, row), {}, called(g, row)};
    h.shown = feedback_name(h.called, h.name);
    return h;
}

const Text* Game::Scores::holders(Game& g, const cmd::Value& v, const cmd::Source& source, const cmd::Invocation* in,
                                  bool wildcard, std::vector<ScoreHolder>& out) {
    static const Text kNobody = Text::translatable("argument.entity.notfound.entity"),
                      kNoScores = Text::translatable("argument.scoreHolder.empty");
    out.clear();
    const auto by_name = [&](std::string name) {  // ScoreHolder.forNameOnly
        Text shown = Text::literal(name);
        out.push_back({std::move(name), std::move(shown), {}});
    };
    if (v.text == "*") {
        if (wildcard) {
            // (Taken first: a temporary in the head of a loop lives as long as the loop, and this one holds the mutex.)
            std::vector<std::string> all = Scoreboard::Held(g.scoreboard()).tracked();
            for (std::string& name : all) by_name(std::move(name));
        }
        return out.empty() ? &kNoScores : nullptr;
    }
    const cmd::Selector& sel = v.selector;
    if (sel.by_name) {
        // "getPlayerList().getPlayerByName(text)", whatever the case: whoever is online, in whichever dimension
        if (g.nobody_called(sel.name)) return by_name(v.text), nullptr;
        std::vector<u32> slots;
        g.select(sel, source, false, slots);
        if (!slots.empty()) {
            out.push_back(holder(g, g.ents_.by_slot(slots[0])));
            return nullptr;
        }
        cmd::NamedList away;
        g.name_listed(sel, source, away);
        if (away.all.empty()) return by_name(v.text), nullptr;
        cmd::Named& n = away.all[0];
        out.push_back({n.name, feedback_name(n.shown, n.name), std::move(n.shown)});
        return nullptr;
    }
    if (!sel.uses_selector && !sel.by_uuid) return by_name(v.text), nullptr;  // "#anything"
    cmd::NamedList here;
    const cmd::NamedList* list = in ? in->named_for(sel) : nullptr;
    if (!list) {
        g.name_here(sel, source, false, here);
        g.name_listed(sel, source, here);
        g.choose(sel, source, false, here);
        list = &here;
    }
    for (const cmd::Named& n : list->all) {
        const std::string name = n.player ? n.name : text::uuid_string(n.uuid);
        out.push_back({name, feedback_name(n.shown, name), n.shown});
    }
    if (!out.empty()) return nullptr;
    if (sel.by_uuid) return by_name(v.text), nullptr;
    return &kNobody;
}

bool score_holders(cmd::Invocation& in, std::string_view argument, bool wildcard, std::vector<ScoreHolder>& out) {
    const Text* const why = Game::Scores::holders(in.game, *in.value(argument), in.source, &in, wildcard, out);
    if (why) in.fail(*why);
    return why == nullptr;
}

// ---------------------------------------------------------------------------- a score in a text

// ComponentUtils.resolve: ScoreContents.resolve is here; what a selector names and what somebody's data shows are
// Game::DataAccess::fill's.
bool Game::Scores::resolve(Game& g, std::vector<u8>& text, const cmd::Source& source, u32 reader, const cmd::Invocation* in,
                           Text* why, DataBudget* budget) {
    if (LIKELY(!text::needs_resolving(text))) return true;
    const Tables::Line pays(g, nullptr);  // (what a selector in it asks of the packs' conditions)
    nbt::Doc doc;
    if (doc.parse(text, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return true;
    const char* wrong = nullptr;  // what vanilla throws, at the first that is wrong: the text stays as it was
    DataBudget own;
    DataBudget& cost = budget ? *budget : own;
    cost.bytes = DataBudget::kMostShown;
    text::Fill shows;
    shows = [&](const text::Hole& hole, base::ByteBuf& out) {
        if (hole.kind != text::Hole::kScore) return DataAccess::fill(g, hole, source, in, shows, cost, wrong, out);
        const std::string &of = hole.of, &objective = hole.objective;
        nbt::Writer w(out);
        if (wrong || nbt::spent(&cost.work, DataBudget::kOfOne)) return w.root(nbt::kString), w.put_string("");
        // findTargetName: whom a selector names - several are an error, nobody is the selector's own text - or the very name
        std::string name = of;
        if (of == "*") {
            // ResolutionContext.Builder.withSource: "this.defaultScoreboardEntity = source.getEntity()", if it is not said who
            // reads it. (Entity.getScoreboardName, which is known of one that is in another dimension too.)
            if (const u32 row = reader != kNone ? reader : g.entity_of(source); row != kNone)
                name = name_of(g, row);
            else if (source.is_player)
                name = g.text_name(source);
            else if (source.entity != 0)
                name = text::uuid_string(source.uuid);
        } else {
            cmd::Value v;
            cmd::Error none;
            u32 at = 0;
            const bool read = of.starts_with('@') ? cmd::parse_selector(of, at, cmd::Type::kEntities, true, v.selector, none)
                                                  : cmd::parse_score_holder(of, at, false, true, v.text, v.selector, none);
            if (read && at == of.size()) {
                // EntitySelector.checkPermissions, before anybody is looked for: whoever opens a book need not be allowed to
                if (v.selector.uses_selector && source.level < cmd::kGamemasters) {
                    wrong = "argument.entity.selector.not_allowed";
                    return w.root(nbt::kString), w.put_string("");
                }
                v.text = v.selector.uses_selector ? "@" : of;
                usize found = 0;
                // (Whom a line's own selectors name everywhere was found before it was run: Invocation::lists.)
                const cmd::NamedList* list = nullptr;
                if (in && v.selector.uses_selector)
                    for (const cmd::Invocation::Step& s : in->steps) {
                        if (!s.value || s.value->type != cmd::Type::kComponent) continue;
                        for (const cmd::MessagePart& part : s.value->parts)
                            if (part.text == of) list = in->named_for(part.selector);
                    }
                if (list) {
                    found = list->all.size();
                    if (found == 1) name = list->all[0].player ? list->all[0].name : text::uuid_string(list->all[0].uuid);
                } else {
                    std::vector<ScoreHolder> all;
                    if (v.selector.uses_selector && nbt::spent(&cost.work, g.ents_.size()))
                        return w.root(nbt::kString), w.put_string("");
                    if (!holders(g, v, source, nullptr, false, all)) {
                        found = all.size();
                        if (found == 1) name = all[0].name;
                    }
                }
                if (found > 1) {
                    wrong = "argument.entity.toomany";
                    return w.root(nbt::kString), w.put_string("");
                }
            }
        }
        // getScore: "scoreInfo.formatValue(objective.numberFormatOrDefault(StyledFormat.NO_STYLE))"; without one, nothing
        const Scoreboard::Held held(g.scoreboard());
        const Score* const score = held.score(name, objective);
        const Objective* const o = held.objective(objective);
        static const NumberFormat kPlain;
        const NumberFormat& format = !score || !o                                  ? kPlain
                                     : score->format().kind != NumberFormat::kNone ? score->format()
                                                                                   : o->format;
        if (!score || format.kind == NumberFormat::kBlank) {
            w.root(nbt::kString), w.put_string("");
        } else if (format.kind == NumberFormat::kFixed) {
            out.append(format.tag.data(), format.tag.size());
        } else {
            const std::string number = std::to_string(score->value);
            nbt::Doc style;
            if (format.kind != NumberFormat::kStyled ||
                style.parse(format.tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone || style.root().size() == 0) {
                w.root(nbt::kString), w.put_string(number);
            } else {
                w.root(nbt::kCompound);
                w.put_string("text", number);
                for (const nbt::Tag e : style.root().entries()) w.put_raw(e.name(), e.type, e.bytes());
                w.end_compound();
            }
        }
    };
    base::ByteBuf out;
    const text::Result made = text::resolve(doc.root(), shows, out);
    if (wrong) {
        if (why) *why = Text::translatable(wrong);
        return false;
    }
    if (made == text::Result::kOk) text.assign(out.data, out.data + out.len);
    return true;
}

cmd::Source Game::Scores::source_at(const Game& g, proto::BlockPos pos, std::string_view name, u32 pi) {
    cmd::Source s;
    if (pi != kNone) s = g.source_of(pi);
    s.level = cmd::kGamemasters;
    s.dimension = static_cast<u8>(g.dimension_);
    s.x = pos.x + 0.5, s.y = pos.y + 0.5, s.z = pos.z + 0.5;
    s.yaw = s.pitch = 0;
    s.told = cmd::Source::kNobody;
    if (pi == kNone) s.name = name;
    return s;
}

bool Game::Scores::resolved(cmd::Invocation& in, std::string_view argument, std::vector<u8>& out, u32 reader) {
    out = in.value(argument)->tag;
    Text why;
    if (resolve(in.game, out, in.source, reader, &in, &why)) return true;
    return in.fail(why);
}

}  // namespace server
