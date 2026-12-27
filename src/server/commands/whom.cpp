// SPDX-License-Identifier: GPL-3.0-or-later
// Whom the selectors in front of a line's command name (server/commands/run.hpp): EntitySelector.findEntities over every level,
// for all the sources that a stage has at once; and ScoreHolderArgument's names.
//
// `execute as @e at @e` is so many times so many. What another game has to say of it is therefore asked in lots - for as many
// sources at once as keep the answer to some megabytes -, and no more is asked for once the line has come to more than it may
// have. Of a selector that says the same whoever asks (`@e[tag=boss]`, and not `@e[distance=..5]` or `@s`) one list is made for
// all of them. And who is only counted - `if entity` - is looked for until there is one.
//
// "@s" is who its source says it is: also one that this very run has taken out of the world (server/commands/gone.hpp).
#include <algorithm>
#include <bit>
#include <numeric>
#include <utility>

#include "server/commands/around.hpp"
#include "server/commands/run.hpp"
#include "server/dimensions.hpp"
#include "server/packs/packs.hpp"
#include "server/records/scores.hpp"

namespace server {

using text::Text;

namespace {

constexpr u32 bit(u32 dimension) { return 1u << dimension; }

// "@s", and nothing more is asked of who that is.
bool plainly_self(const cmd::Selector& s) {
    return s.current_entity && s.tests.empty() && s.scores.empty() && s.type == cmd::kNone && !s.has_distance && !s.has_level &&
           !s.has_rot_x && !s.has_rot_y && !s.has_delta[0] && !s.has_delta[1] && !s.has_delta[2];
}
// Whom it names is the same whoever asks: nothing of it is about who that is, or where.
bool same_for_all(const cmd::Selector& s) {
    return !s.current_entity && !s.world_limited && (s.order == cmd::Selector::kArbitrary || s.order == cmd::Selector::kRandom);
}
// ...and in which order: that of the list of who is online, where they are players of every level.
bool by_the_list(const cmd::Selector& s) { return !s.includes_entities && !s.world_limited; }

// Another game is asked for so many sources at once, and for fewer where that would be more answers than this: two megabytes.
constexpr usize kSourcesAtOnce = 512, kAnswersAtOnce = 32768;

// `n` of those from `first` on in an order of chance (Collections.shuffle, of which the first are kept).
template <class T, class Random>
void draw(std::vector<T>& of, usize first, usize n, Random&& below) {
    for (usize i = first; i < first + n; ++i) std::swap(of[i], of[i + below(static_cast<u32>(of.size() - i))]);
}

}  // namespace

// ---------------------------------------------------------------------------- one of them

Game::Run::Whom Game::Run::whom_at(const Game& g, u32 row, u32 of) {
    const entity::Store& e = g.ents_;
    Whom w;
    w.entity = e.handle(row);
    w.uuid = e.uuid[row];
    w.x = e.x[row], w.y = e.y[row], w.z = e.z[row];
    w.yaw = e.yaw[row], w.pitch = e.pitch[row];
    w.eyes = g.size_of(row).eyes;
    w.of = of;
    w.game = static_cast<u8>(g.dimension_);
    w.player = row < g.players_.size();
    w.listed = w.player ? g.players_[row].listed_ns : 0;
    return w;
}
Game::Run::Whom Game::Run::whom_at(const Game& g, const Gone& gone, u32 of) {
    Whom w;
    w.entity = gone.who;
    w.uuid = gone.uuid;
    w.x = gone.x, w.y = gone.y, w.z = gone.z;
    w.yaw = gone.yaw, w.pitch = gone.pitch, w.eyes = gone.eyes;
    w.of = of;
    w.game = static_cast<u8>(g.dimension_);
    w.player = !gone.player.empty();
    return w;
}

// "if (this.currentEntity) return sender.getEntity() != null && predicate.test(sender.getEntity()) ? List.of(sender.getEntity())
// : List.of()": whether it is still in a level is not asked. Of what a selector may ask of it, what it saves as (`nbt`), what a
// predicate of a pack's says of it, and what a player is and has done beside its name are not kept: it is none that is asked for
// so.
const Gone* Game::gone_self(const cmd::Selector& sel, const cmd::Source& s, bool players_only) const {
    using Test = cmd::Selector::Test;
    if (LIKELY(!sel.current_entity)) return nullptr;
    const Gone* const gone = gone_.find(s.entity);
    if (LIKELY(!gone)) return nullptr;
    const bool player = !gone->player.empty();
    if ((players_only || !sel.includes_entities) && !player) return nullptr;
    if ((sel.type != cmd::kNone && sel.type != gone->type) || sel.has_level) return nullptr;
    const auto has = [&](std::string_view tag) {
        return std::find(gone->tags.begin(), gone->tags.end(), tag) != gone->tags.end();
    };
    for (const Test& t : sel.tests) {
        bool is;
        switch (t.kind) {
            case Test::kName: is = (player ? gone->player : name_as(gone->type, gone->kind, gone->name).plain()) == t.text; break;
            case Test::kType: is = gone->type == t.id; break;
            case Test::kTypeTag: is = std::find(t.ids.begin(), t.ids.end(), gone->type) != t.ids.end(); break;
            case Test::kTag: is = t.text.empty() ? gone->tags.empty() : has(t.text); break;
            case Test::kTeam: is = team_name(gone->team) == t.text; break;
            case Test::kAlive: is = false; break;
            default: return nullptr;
        }
        if (is == t.inverted) return nullptr;
    }
    if (sel.has_rot_x && !turned_within(sel.rot_x, gone->pitch)) return nullptr;
    if (sel.has_rot_y && !turned_within(sel.rot_y, gone->yaw)) return nullptr;
    const auto box = [&] { return world::entity_box(gone->x, gone->y, gone->z, gone->width, gone->height); };
    if (!Around(sel, s).has(gone->x, gone->y, gone->z, box)) return nullptr;
    if (!sel.scores.empty()) {
        std::vector<bool> fits;
        if (!Scores::scored(const_cast<Game&>(*this), sel, {player ? gone->player : text::uuid_string(gone->uuid)}, fits) ||
            !fits[0])
            return nullptr;
    }
    return gone;
}

// ---------------------------------------------------------------------------- in one game

// Whom it names in this game for one source, in this game's order: sorted and cut as if there were no other game (which loses
// nobody whom all of them together keep). Of a random order it is as many as are wanted, drawn of all there are - and how many
// those are is what is returned, for who puts the lists together. `whole`: all of them, in no order of chance.
u32 Game::Run::names_here(Game& g, const cmd::Selector& sel, const cmd::Source& s, u32 of, bool whole, std::vector<u32>& slots,
                          std::vector<Whom>& out) {
    const bool random = sel.order == cmd::Selector::kRandom;
    g.select(sel, s, false, slots, random);
    if (UNLIKELY(slots.empty())) {
        const Gone* const gone = g.gone_self(sel, s);
        if (gone) out.push_back(whom_at(g, *gone, of));
        return gone != nullptr;
    }
    const u32 all = static_cast<u32>(slots.size());
    usize n = all;
    if (random && !whole) {
        n = std::min(n, static_cast<usize>(sel.max_results));
        draw(slots, 0, n, [&](u32 bound) { return g.random_int(bound); });
    }
    for (usize i = 0; i < n; ++i) out.push_back(whom_at(g, g.ents_.by_slot(slots[i]), of));
    return all;
}

struct Game::Run::SelvesThere {
    std::span<const Runner> who;
    u32 first;  // of the first of them
    std::vector<Whom>* out;
};
void Game::Run::selves_there(Game& g, SelvesThere& ask) {
    for (u32 k = 0; k < ask.who.size(); ++k) {
        const cmd::Source& s = ask.who[k].source;
        if (const u32 row = g.entity_of(s); LIKELY(row != kNone))
            ask.out->push_back(whom_at(g, row, ask.first + k));
        else if (const Gone* const gone = g.gone_.find(s.entity))
            ask.out->push_back(whom_at(g, *gone, ask.first + k));
    }
}
// "@s" of each of them.
void Game::Run::selves(std::span<const Runner> who, std::vector<Whom>& out) {
    for (u32 k = 0, end; k < who.size(); k = end) {
        end = k + 1;
        if (who[k].source.entity == 0) continue;
        const u32 d = entity::handle_dimension(who[k].source.entity);
        while (end < who.size() && who[end].source.entity != 0 && entity::handle_dimension(who[end].source.entity) == d) ++end;
        SelvesThere ask{who.subspan(k, end - k), k, &out};
        g.have(d, &selves_there, ask);
    }
}

// ---------------------------------------------------------------------------- in every game

// For so many of a stage's sources: whom each of those at the places `of` names there.
struct Game::Run::WhomThere {
    const cmd::Selector* sel = nullptr;
    std::span<const Runner> who;
    bool whole = false;
    bool goes_on = false;  // though the server stops
    usize most = 0;        // more than so many of them and the line is over: nobody looks for the rest
    std::vector<u32> of;
    struct Each {
        u32 n, all;  // how many follow of one, and of how many those were drawn
    };
    std::vector<Each> each;  // (answered)
    std::vector<Whom> found;
};
void Game::Run::whom_there(Game& g, WhomThere& ask) {
    std::vector<u32> slots;
    for (const u32 k : ask.of) {
        if (ask.found.size() > ask.most || enough(g, ask.goes_on)) return;
        const usize before = ask.found.size();
        const u32 all = names_here(g, *ask.sel, ask.who[k].source, k, ask.whole, slots, ask.found);
        ask.each.push_back({static_cast<u32>(ask.found.size() - before), all});
    }
}

// Several games' lists for one source made one, as EntitySelector.sortAndLimit makes it of all there are.
void Game::Run::put_together(const cmd::Selector& sel, const cmd::Source& s, std::span<const Piece> pieces, bool whole, u32 of,
                             std::vector<Whom>& out) {
    using cmd::Selector;
    const usize first = out.size();
    const auto done = [&] {
        for (usize i = first; i < out.size(); ++i) out[i].of = of;
    };
    if (sel.by_name || sel.by_uuid || sel.current_entity) {
        for (const Piece& p : pieces)
            if (p.n != 0) return out.push_back(p.at[0]), done();
        return;
    }
    const usize limit = whole ? ~usize{0} : static_cast<usize>(sel.max_results);
    if (sel.order == Selector::kRandom && !whole) {
        // Each game has drawn of its own: the next is somebody's of one of them, as likely as that one has them left.
        std::vector<Piece> left(pieces.begin(), pieces.end());
        u32 all = 0;
        for (const Piece& p : left) all += p.all;
        for (usize i = 0; i < limit && all != 0; ++i, --all) {
            u32 which = g.random_int(all);
            usize p = 0;
            while (which >= left[p].all) which -= left[p++].all;
            if (left[p].n == 0) return done();  // (it has given all that are wanted of it)
            out.push_back(*left[p].at++);
            --left[p].n, --left[p].all;
        }
        return done();
    }
    for (const Piece& p : pieces) out.insert(out.end(), p.at, p.at + p.n);
    const auto begin = out.begin() + static_cast<std::ptrdiff_t>(first);
    if (by_the_list(sel))
        std::stable_sort(begin, out.end(), [](const Whom& a, const Whom& b) {
            return a.listed != b.listed ? a.listed < b.listed
                                        : (a.entity & entity::kMaxEntities) < (b.entity & entity::kMaxEntities);
        });
    if (sel.order == Selector::kNearest || sel.order == Selector::kFurthest) {
        const double at[3] = {sel.has_pos[0] ? sel.pos[0] : s.x, sel.has_pos[1] ? sel.pos[1] : s.y,
                              sel.has_pos[2] ? sel.pos[2] : s.z};
        const auto distance2 = [&](const Whom& w) {
            const double dx = w.x - at[0], dy = w.y - at[1], dz = w.z - at[2];
            return dx * dx + dy * dy + dz * dz;
        };
        const bool nearest = sel.order == Selector::kNearest;
        std::stable_sort(begin, out.end(), [&](const Whom& a, const Whom& b) {
            return nearest ? distance2(a) < distance2(b) : distance2(a) > distance2(b);
        });
    }
    if (out.size() - first > limit) out.resize(first + limit);
    done();
}

// One lot of them, `first` the place of the first: asked of the others and of this game, and put together. How many answers one
// source had of one game at the most.
usize Game::Run::lot_of(const cmd::Selector& sel, std::span<const Runner> who, u32 first, bool whole, usize most,
                        std::vector<Whom>& out) {
    struct Theirs {
        WhomThere there;
        usize asked = 0, answers = 0;  // how many of its answers have been taken, and of whom they name
    };
    std::vector<Theirs> all(dimension_count());
    u32 any = 0, hang = 0;
    for (u32 k = 0; k < who.size(); ++k) {
        const u32 ask = g.asks(sel, who[k].source, false, false);
        any |= ask;
        for (u32 left = ask; left != 0; left &= left - 1) all[static_cast<u32>(std::countr_zero(left))].there.of.push_back(k);
    }
    for (const u32 d : g.there_)
        if ((any & bit(d)) && g.game_stands(d)) hang |= bit(owner_of_dimension(d));
    if (std::popcount(any) > 1) g.floor_.reach_all(any << owner_of_dimension(0), hang);
    // (The others first: this game may have waited for the floor when they have answered, and has whoever is here as they are
    // then.)
    for (const u32 d : g.there_) {
        if (!(any & bit(d))) continue;
        WhomThere& there = all[d].there;
        there.sel = &sel, there.who = who;
        there.whole = whole, there.goes_on = last, there.most = most;
        g.have(d, &whom_there, there);
    }
    usize largest = 0;
    std::vector<Piece> pieces(all.size());
    std::vector<Whom> mine;
    for (u32 k = 0; k < who.size() && out.size() <= most && !enough(g, last); ++k) {
        mine.clear();
        const u32 here = names_here(g, sel, who[k].source, k, whole, slots_, mine);
        largest = std::max(largest, mine.size());
        for (u32 d = 0; d < all.size(); ++d) {  // MinecraftServer.getAllLevels
            Theirs& its = all[d];
            pieces[d] = {};
            if (d == g.dimension_) {
                pieces[d] = {mine.data(), static_cast<u32>(mine.size()), here};
            } else if (its.asked < its.there.of.size() && its.there.of[its.asked] == k) {
                if (its.asked < its.there.each.size()) {
                    const WhomThere::Each& e = its.there.each[its.asked];
                    pieces[d] = {its.there.found.data() + its.answers, e.n, e.all};
                    its.answers += e.n;
                    largest = std::max(largest, static_cast<usize>(e.n));
                }
                ++its.asked;
            }
        }
        put_together(sel, who[k].source, pieces, whole, first + k, out);
    }
    return largest;
}

// EntityArgument.getOptionalEntities, for each of them.
void Game::Run::whom(const cmd::Selector& sel, std::span<const Runner> who, usize most, std::vector<Whom>& out) {
    out.clear();
    if (LIKELY(plainly_self(sel))) return selves(who, out);
    whom_anywhere(sel, who, most, out);
    if (undone() && out.empty() && !enough(g, last)) Packs::waits_for(g, sel);
}
void Game::Run::whom_anywhere(const cmd::Selector& sel, std::span<const Runner> who, usize most, std::vector<Whom>& out) {
    if (who.size() > 1 && same_for_all(sel)) {
        std::vector<Whom> all;
        lot_of(sel, who.first(1), 0, true, ~usize{0}, all);
        const usize n = std::min(all.size(), static_cast<usize>(sel.max_results));
        const bool random = sel.order == cmd::Selector::kRandom;
        for (u32 k = 0; k < who.size() && out.size() <= most; ++k) {
            if (random) draw(all, 0, n, [&](u32 bound) { return g.random_int(bound); });
            for (usize i = 0; i < n; ++i) out.push_back(all[i]), out.back().of = k;
        }
        return;
    }
    bool alone = true;
    for (u32 k = 0; k < who.size() && alone; ++k) alone = g.asks(sel, who[k].source, false, false) == 0;
    if (LIKELY(alone)) {
        for (u32 k = 0; k < who.size() && out.size() <= most && !enough(g, last); ++k)
            names_here(g, sel, who[k].source, k, false, slots_, out);
        return;
    }
    usize largest = g.ents_.size();
    for (const u32 d : g.there_)
        if (d != g.dimension_) largest = std::max<usize>(largest, g.box_.held_by(owner_of_dimension(d)));
    for (usize first = 0; first < who.size() && out.size() <= most && !enough(g, last);) {
        const usize lot = std::clamp<usize>(kAnswersAtOnce / (largest + 1), 1, kSourcesAtOnce);
        const std::span<const Runner> part = who.subspan(first, std::min(lot, who.size() - first));
        largest = lot_of(sel, part, static_cast<u32>(first), false, most, out);
        first += part.size();
    }
}

// ---------------------------------------------------------------------------- is there anybody?

struct Game::Run::AnybodyThere {
    const cmd::Selector* sel;
    std::span<const Runner> who;
    bool goes_on;
    std::vector<u32> of;  // the places of those that have found nobody yet
    Answer* answers;
};
void Game::Run::anybody_there(Game& g, AnybodyThere& ask) {
    std::vector<u32> slots;
    for (const u32 k : ask.of) {
        if (enough(g, ask.goes_on)) return;
        const cmd::Source& s = ask.who[k].source;
        g.select(*ask.sel, s, false, slots, false, true);
        if (!slots.empty() || g.gone_self(*ask.sel, s)) ask.answers[k] = Answer::kYes;
    }
}
// "getOptionalEntities(c, "entities").isEmpty()", for each of them: answers_.
void Game::Run::anybody(const cmd::Selector& sel, std::span<const Runner> who) {
    const bool one_for_all = who.size() > 1 && same_for_all(sel);
    AnybodyThere ask{&sel, one_for_all ? who.first(1) : who, last, {}, answers_.data()};
    std::vector<std::pair<u32, u32>> left;  // who has found nobody here, and in which others there may be somebody
    for (u32 k = 0; k < ask.who.size() && !enough(g, last); ++k) {
        const cmd::Source& s = ask.who[k].source;
        bool is = false;
        if (LIKELY(!sel.current_entity || !g.elsewhere(s))) {
            g.select(sel, s, false, slots_, false, true);
            is = !slots_.empty() || g.gone_self(sel, s);
        }
        answers_[k] = is ? Answer::kYes : Answer::kNo;
        if (is) continue;
        if (const u32 where = g.asks(sel, s, false, false)) left.push_back({k, where});
    }
    for (u32 d = 0; d < dimension_count() && UNLIKELY(!left.empty()); ++d) {
        ask.of.clear();
        for (const auto& [k, where] : left)
            if ((where & bit(d)) && answers_[k] == Answer::kNo) ask.of.push_back(k);
        if (!ask.of.empty()) g.have(d, &anybody_there, ask);
    }
    if (one_for_all) std::fill(answers_.begin(), answers_.end(), Answer{answers_[0]});
    if (undone() && !enough(g, last) && std::find(answers_.begin(), answers_.end(), Answer::kYes) == answers_.end())
        Packs::waits_for(g, sel);
}

// ---------------------------------------------------------------------------- whose scores

const Text* Game::Run::score_names(const cmd::Value& v, const cmd::Source& who, bool wildcard, bool one, std::string& words,
                                   std::vector<u32>& ends) {
    static const Text kNobody = Text::translatable("argument.entity.notfound.entity"),
                      kNoScores = Text::translatable("argument.scoreHolder.empty");
    const usize before = ends.size();
    const auto add = [&](std::string_view name) {
        words += name;
        ends.push_back(static_cast<u32>(words.size()));
    };
    const cmd::Selector& sel = v.selector;
    // "@s": who that is its source says, wherever it is
    if (sel.current_entity && plainly_self(sel)) {
        if (who.entity == 0) return &kNobody;
        char uuid[36];
        if (!who.is_player) return add(text::uuid_letters(who.uuid, uuid)), nullptr;
        if (const u32 row = g.player_of(who); LIKELY(row != kNone)) return add(g.players_[row].name), nullptr;
        if (const Roster::Row* const away = g.others_.who(who.uuid)) return add(away->name), nullptr;
        const Gone* const gone = g.gone_.find(who.entity);
        return gone ? (add(gone->player), nullptr) : &kNobody;
    }
    if (UNLIKELY(v.text == "*")) {
        if (wildcard) {
            const std::vector<std::string> all = Scoreboard::Held(g.scoreboard()).tracked();
            for (const std::string& name : all) add(name);
        }
        return ends.size() == before ? &kNoScores : nullptr;
    }
    if (sel.by_name) {
        // "getPlayerList().getPlayerByName(text)", whatever the case: whoever is online, in whichever dimension
        if (LIKELY(g.nobody_called(sel.name))) return add(v.text), nullptr;
        g.select(sel, who, false, slots_);
        if (!slots_.empty()) return add(g.players_[g.ents_.by_slot(slots_[0])].name), nullptr;
        const std::string* away = nullptr;
        g.others_.each([&](const Roster::Row& row) {
            if (!away && same_name(row.name, sel.name)) away = &row.name;
        });
        return add(away ? *away : v.text), nullptr;
    }
    if (!sel.uses_selector && !sel.by_uuid) return add(v.text), nullptr;  // "#anything"
    // Players, of whom no more is asked than the list of who is online says - `@a`, which is what a pack counts by with every
    // tick -: that list is every game's, so nobody stands still for it, and who is between two games is on it as well.
    if (sel.uses_selector && !sel.includes_entities && !sel.current_entity && UNLIKELY(g.others_.count() != 0) &&
        g.asks(sel, who, false, true) == 0) {
        struct Listed {
            u64 since;
            u32 seat;
            const std::string* name;
        };
        std::vector<Listed> listed;
        g.select(sel, who, false, slots_, true);
        for (const u32 slot : slots_) {
            const Player& p = g.players_[g.ents_.by_slot(slot)];
            listed.push_back({p.listed_ns, slot, &p.name});
        }
        g.each_listed(sel, who, [&](u32 seat, const Roster::Row& row) {
            if (g.ents_.find(row.uuid) == kNone) listed.push_back({row.listed_ns, seat, &row.name});
        });
        std::sort(listed.begin(), listed.end(),
                  [](const Listed& a, const Listed& b) { return a.since != b.since ? a.since < b.since : a.seat < b.seat; });
        const usize n = std::min(listed.size(), one ? 1 : static_cast<usize>(sel.max_results));
        if (sel.order == cmd::Selector::kRandom) draw(listed, 0, n, [&](u32 bound) { return g.random_int(bound); });
        for (usize i = 0; i < n; ++i) add(*listed[i].name);
        return ends.size() == before ? &kNobody : nullptr;
    }
    const Runner runs{who, {}};
    whom(sel, {&runs, 1}, queue.kMostQueued, found_);
    if (UNLIKELY(Tables::come_to_an_end(g))) return &kNobody;  // (they may be those of one dimension alone: command() says why)
    for (const Whom& w : found_) {
        char uuid[36];
        const u32 row = w.player ? g.ents_.resolve(w.entity) : kNone;
        const Roster::Row* const away = w.player && row == kNone ? g.others_.who(w.uuid) : nullptr;
        const Gone* const gone = w.player && row == kNone && !away ? g.gone_.find(w.entity) : nullptr;
        add(row != kNone ? std::string_view(g.players_[row].name)
            : away       ? std::string_view(away->name)
            : gone       ? std::string_view(gone->player)
                         : text::uuid_letters(w.uuid, uuid));
        if (one) break;
    }
    if (ends.size() != before) return nullptr;
    if (sel.by_uuid) return add(v.text), nullptr;
    return &kNobody;
}

}  // namespace server
