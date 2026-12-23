// SPDX-License-Identifier: GPL-3.0-or-later
// The scoreboard, as a game has it (docs/conventions/records.md, "The scoreboard"): who of its players is told what, what of
// theirs an objective counts, and what a selector, a text and a client's suggestions ask of it.
#include <algorithm>
#include <cmath>
#include <limits>

#include "nbt/snbt.hpp"
#include "server/game.hpp"
#include "server/records/score_holders.hpp"
#include "server/records/scores.hpp"
#include "text/component.hpp"

namespace server {

using text::Text;
namespace cb = proto::cb;
using proto::frame_raw;

namespace {

// Mth.ceil(float): "int i = (int)v; return v > (float)i ? i + 1 : i" - with Java's cast, which stops at either end.
i32 mth_ceil(float v) {
    if (v != v) return 0;
    const i32 whole = v >= 2147483648.0f ? INT32_MAX : v <= -2147483648.0f ? INT32_MIN : static_cast<i32>(v);
    return v > static_cast<float>(whole) ? java_add(whole, 1) : whole;
}

}  // namespace

// ---------------------------------------------------------------------------- telling

// Every packet of a reading, framed once: every connection has one compression threshold.
void Game::Scores::tell(Game& g, Scoreboard::Reading& reading, u32 but) {
    if (UNLIKELY(reading.lost))
        for (u32 pi = 0; pi < g.players_.size(); ++pi)
            if (pi != but) forget(g, pi, g.scores_seen_);
    if (UNLIKELY(reading.lost)) g.scores_seen_ = {};
    reading.each([&](std::span<const u8> body) {
        g.scores_seen_.hear(body);
        g.scratch_.clear();
        if (UNLIKELY(!frame_raw(g.scratch_, g.s_.compression_threshold, body))) return;
        for (u32 pi = 0; pi < g.players_.size(); ++pi)
            if (pi != but) g.out(pi).append(g.scratch_.data, g.scratch_.len);
    });
}

void Game::Scores::tell_one(Game& g, u32 pi, Scoreboard::Reading& reading) {
    reading.each([&](std::span<const u8> body) { frame_raw(g.out(pi), g.players_[pi].threshold, body); });
}

void Game::Scores::forget(Game& g, u32 pi, const ScoreboardSeen& seen) {
    for (const std::string& name : seen.objectives) g.send(pi, cb::SetObjective{name, cb::SetObjective::kRemove, {}, false, {}});
    for (const std::string& name : seen.teams)
        g.send(pi, cb::SetPlayerTeam{name, cb::SetPlayerTeam::kRemove, {}, {}, {}, 0, 0, cb::SetPlayerTeam::kNoColor, 0, {}});
}

// What changed since this game last looked, in any dimension, for every player here - once a loop, behind the mail, and behind
// whatever here changed something, so that the packets stand before what a command answers. (A game nobody is in reads nothing:
// who comes is told where it comes.)
void Game::tell_scoreboard() {
    Scoreboard& board = shared_.scoreboard();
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
        const Scoreboard::Held held(shared_.scoreboard());
        if (players_.size() > 1 && shared_.scoreboard().logged() != scores_told_) held.read(scores_told_, others);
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
    Scoreboard& board = g.shared_.scoreboard();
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

// ---------------------------------------------------------------------------- what is counted

// Scoreboard.forAllObjectives(criterion, holder, ...). (Whose name a score is shown under is made only where some objective
// shows one: displayAutoUpdate.)
void Game::score_add(u32 row, criterion::Id of, i32 n) {
    Scoreboard& board = shared_.scoreboard();
    if (LIKELY(!board.wants(of))) return;
    const std::string name = Scores::name_of(*this, row);
    const std::vector<u8> called = board.wants_names() ? Scores::called(*this, row) : std::vector<u8>();
    Scoreboard::Held(board).of_criterion(of, name, [&](Scoreboard::Held::Access& score) { score.add(n, called); });
    tell_scoreboard();
}
void Game::score_set(u32 row, criterion::Id of, i32 n) {
    Scoreboard& board = shared_.scoreboard();
    if (LIKELY(!board.wants(of))) return;
    const std::string name = Scores::name_of(*this, row);
    const std::vector<u8> called = board.wants_names() ? Scores::called(*this, row) : std::vector<u8>();
    Scoreboard::Held(board).of_criterion(of, name, [&](Scoreboard::Held::Access& score) { score.set(n, called); });
    tell_scoreboard();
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

// LivingEntity.die, ServerPlayer.die: "killer.awardKillScore(this, source)", what of ServerPlayer.awardKillScore is the
// scoreboard's. The killer is getKillCredit(): the player whose hit it remembers, in whichever dimension that one is by now -
// whose score is written from here, by its name -, else who hurt it last, if that is a player.
void Game::Scores::kill(Game& g, u32 victim) {
    Scoreboard& board = g.shared_.scoreboard();
    const bool player = victim < g.players_.size();
    std::string killer;
    std::vector<u8> called;
    u32 row = kNone;
    if (entity::Ref& by = g.vitals_of(victim).by_player; by.some) {
        row = g.referred(by);
        if (row >= g.players_.size()) {
            const Roster::Row* const away = g.others_.who(by.id);
            if (!away) return;
            row = kNone, killer = away->name;
            if (board.wants_names()) {
                base::ByteBuf shown;
                player_display_name(away->name, away->uuid).encode(shown);
                called.assign(shown.data, shown.data + shown.len);
            }
        }
    } else if ((row = g.last_hurt_by_mob(victim)) >= g.players_.size()) {
        return;
    }
    if (row == victim) return;  // "if (victim == this) return"
    // (No team, and nobody who counts kills: nothing is looked up.)
    const bool all = board.wants(criterion::kTotalKillCount), players = player && board.wants(criterion::kPlayerKillCount);
    bool teams = false;
    for (u32 c = 0; c < 32 && !teams; ++c) teams = board.wants(criterion::kTeamKill + c);
    if (LIKELY(!all && !players && !teams)) return;
    if (row != kNone) {
        killer = name_of(g, row);
        if (board.wants_names()) called = Scores::called(g, row);
    }
    const std::string dead = name_of(g, victim);
    const std::vector<u8> dead_called = board.wants_names() ? Scores::called(g, victim) : std::vector<u8>();
    {
        Scoreboard::Held held(board);
        const auto one_more = [&](criterion::Id of, const std::string& who, const std::vector<u8>& shown) {
            held.of_criterion(of, who, [&](Scoreboard::Held::Access& score) { score.add(1, shown); });
        };
        one_more(criterion::kTotalKillCount, killer, called);
        if (player) one_more(criterion::kPlayerKillCount, killer, called);
        // handleTeamKill(source, target, ...): what counts is of the colour of the target's team
        const auto of_team = [&](const std::string& target, criterion::Id first, const std::string& who,
                                 const std::vector<u8>& shown) {
            const Team* const team = held.team(held.team_of(target));
            if (team && team->color != Team::kNoColor) one_more(first + team->color, who, shown);
        };
        of_team(dead, criterion::kTeamKill, killer, called);
        of_team(killer, criterion::kKilledByTeam, dead, dead_called);
    }
    g.tell_scoreboard();
}

// Scoreboard.entityRemoved, of who is no player and is gone for good: nobody's scores are kept by the UUID of who is no more. A
// server that keeps none pays a load for it.
void Game::Scores::gone(Game& g, u32 row) {
    Scoreboard& board = g.shared_.scoreboard();
    if (LIKELY(!board.knows_uuids()) || row < g.players_.size()) return;
    Scoreboard::Held(board).entity_gone(text::uuid_string(g.ents_.uuid[row]));
    g.tell_scoreboard();
}

// ---------------------------------------------------------------------------- what is asked

// EntitySelectorOptions, "scores": every objective there is, a score of it, and within what is asked - of all of them under one
// lock. False: nobody has what is asked for.
bool Game::Scores::scored(const Game& g, const cmd::Selector& sel, const std::vector<std::string>& names,
                          std::vector<bool>& fits) {
    fits.assign(names.size(), true);
    const Scoreboard::Held held(g.shared_.scoreboard());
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
void Game::Scores::keep_scored(const Game& g, const cmd::Selector& sel, std::vector<u32>& rows) {
    std::vector<std::string> names;
    names.reserve(rows.size());
    for (const u32 row : rows) names.push_back(name_of(g, row));
    std::vector<bool> fits;
    scored(g, sel, names, fits);
    usize kept = 0;
    for (usize i = 0; i < rows.size(); ++i)
        if (fits[i]) rows[kept++] = rows[i];
    rows.resize(kept);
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
    Scoreboard& board = g.shared_.scoreboard();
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
        if (wildcard)
            for (std::string& name : Scoreboard::Held(g.shared_.scoreboard()).tracked()) by_name(std::move(name));
        return out.empty() ? &kNoScores : nullptr;
    }
    const cmd::Selector& sel = v.selector;
    if (sel.by_name) {
        // "getPlayerList().getPlayerByName(text)", whatever the case: whoever is online, in whichever dimension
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

// ScoreContents.resolve
bool Game::Scores::resolve(Game& g, std::vector<u8>& text, const cmd::Source& source, u32 reader, const cmd::Invocation* in,
                           Text* why) {
    if (LIKELY(!text::holds_score(text))) return true;
    nbt::Doc doc;
    if (doc.parse(text, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return true;
    bool several = false;
    const auto shows = [&](const std::string& of, const std::string& objective, base::ByteBuf& out) {
        // findTargetName: whom a selector names - several are an error, nobody is the selector's own text - or the very name
        std::string name = of;
        if (of == "*") {
            if (reader != kNone) name = name_of(g, reader);
        } else {
            cmd::Value v;
            cmd::Error none;
            u32 at = 0;
            const bool read = of.starts_with('@') ? cmd::parse_selector(of, at, cmd::Type::kEntities, true, v.selector, none)
                                                  : cmd::parse_score_holder(of, at, false, true, v.text, v.selector, none);
            if (read && at == of.size()) {
                v.text = v.selector.uses_selector ? "@" : of;
                // (Whom a line's own selectors name everywhere was found before it was run: Invocation::lists.)
                const cmd::NamedList* list = nullptr;
                if (in && v.selector.uses_selector)
                    for (const cmd::Invocation::Step& s : in->steps) {
                        if (!s.value || s.value->type != cmd::Type::kComponent) continue;
                        for (const cmd::MessagePart& part : s.value->parts)
                            if (part.text == of) list = in->named_for(part.selector);
                    }
                if (list) {
                    several |= list->all.size() > 1;
                    if (list->all.size() == 1)
                        name = list->all[0].player ? list->all[0].name : text::uuid_string(list->all[0].uuid);
                } else {
                    std::vector<ScoreHolder> found;
                    if (!holders(g, v, source, nullptr, false, found)) {
                        several |= found.size() > 1;
                        if (found.size() == 1) name = found[0].name;
                    }
                }
            }
        }
        // getScore: "scoreInfo.formatValue(objective.numberFormatOrDefault(StyledFormat.NO_STYLE))"; without one, nothing
        nbt::Writer w(out);
        const Scoreboard::Held held(g.shared_.scoreboard());
        const Score* const score = several ? nullptr : held.score(name, objective);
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
    const text::Result made = text::resolve_scores(doc.root(), shows, out);
    if (several) {
        if (why) *why = Text::translatable("argument.entity.toomany");
        return false;
    }
    if (made == text::Result::kOk) text.assign(out.data, out.data + out.len);
    return true;
}

bool Game::Scores::resolved(cmd::Invocation& in, std::string_view argument, std::vector<u8>& out, u32 reader) {
    out = in.value(argument)->tag;
    Text why;
    if (resolve(in.game, out, in.source, reader, &in, &why)) return true;
    return in.fail(why);
}

}  // namespace server
