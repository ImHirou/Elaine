// SPDX-License-Identifier: GPL-3.0-or-later
// A command line that reaches into other dimensions: the game's side of server/commands/errand.hpp, which says what one game asks
// another. docs/conventions/command-execution.md, "A line, with the floor".
//
// What is vanilla's here and whose: EntitySelector.findEntities / findPlayers over every level - Game::asks (which games can
// have somebody the selector names), name_here (who it names in this one) and choose (the lists of all, in the order of vanilla's
// levels or of the list of who is online, then sortAndLimit); CommandSourceStack's sendSuccess, sendFailure and sendSystemMessage
// for who is elsewhere - tell_elsewhere; and the one sentence a command says of all it did - say_parts.
//
// A line asks nobody while all it is about is here: a selector that looks around a place, a name of somebody who is here, `@a`
// while every player is here and `@e` while the other dimensions hold nothing are this game's alone.
#include <algorithm>
#include <bit>
#include <unordered_set>

#include "base/log.hpp"
#include "server/commands/access.hpp"
#include "server/commands/errand.hpp"
#include "server/commands/run.hpp"
#include "server/dimensions.hpp"
#include "server/game.hpp"
#include "server/items/loot_level.hpp"
#include "server/items/slots.hpp"
#include "server/names.hpp"
#include "server/packs/packs.hpp"
#include "server/records/scores.hpp"

namespace server {

using text::Text;

namespace {

constexpr u32 bit(u32 dimension) { return 1u << dimension; }

}  // namespace

// ---------------------------------------------------------------------------- the others

// (One that hangs has been waited for by the time watch_games says that it stands. It is asked all the same, for a moment: it
// may be one that sleeps because nobody plays, and answers at once.)
bool Game::call_there(u32 dimension, FloorEnd::Work work, void* what) {
    const InOneGo whole(*this);
    const u32 owner = owner_of_dimension(dimension);
    if (!floor_.reach(owner, game_stands(dimension) ? FloorEnd::kMomentNs : FloorEnd::kPatienceNs)) return false;
    floor_.call(owner, work, what);
    return true;
}

// (Behind it the others are told how many entities this game has now: a line that is asked for `@e` goes by it - Game::asks.)
Game::ForAnother::ForAnother(Game& g, LootWork* pays, std::vector<Begun>& begun)
    : g_(g),
      acting_(g.acting_),
      pays_(g.pays_),
      waited_(Tables::carrying_out(g, nullptr)),
      work_(std::exchange(g.loot_work_, pays)),
      begun_(std::exchange(g.run_->begun, &begun)) {
    g.acting_ = kNone;
    g.set_payer(0);
}
Game::ForAnother::~ForAnother() {
    g_.box_.holds(g_.ents_.size());
    Tables::carrying_out(g_, waited_);
    g_.loot_work_ = work_;
    g_.run_->begun = begun_;
    const u32 row = pays_ ? g_.ents_.resolve(pays_) : kNone;
    g_.acting_ = acting_ == kNone ? kNone : row;  // (another row perhaps, or none)
    g_.set_payer(row == kNone ? 0 : pays_);
}

void Game::begin_here(std::vector<Begun>&& begun) {
    for (Begun& b : begun) run_->begin(std::move(b));
}

// Whether all the selector asks of a player is what the list of who is online says of one: then this game knows by itself whom
// it names of those that are elsewhere (name_listed).
static bool roster_says(const cmd::Selector& sel) {
    using Test = cmd::Selector::Test;
    if (sel.by_name || sel.by_uuid) return true;  // (these name one, and test nothing)
    const bool nearest = sel.order == cmd::Selector::kNearest || sel.order == cmd::Selector::kFurthest;
    if (sel.world_limited || sel.has_level || sel.has_rot_x || sel.has_rot_y || (nearest && sel.max_results != INT32_MAX) ||
        (sel.type != cmd::kNone && sel.type != proto::entity_type::kPlayer))
        return false;
    return std::none_of(sel.tests.begin(), sel.tests.end(), [](const Test& t) {
        return t.kind == Test::kTag || t.kind == Test::kNbt || t.kind == Test::kAlive || t.kind == Test::kAdvancements ||
               t.kind == Test::kPredicate;
    });
}

// The dimensions - a bit each, never this one's - in which the selector may name somebody: those are asked.
// None: whom it names is here, or nowhere - or, of a `listed` one, on the list of who is online: a line about the scores of
// players needs nobody.
u32 Game::asks(const cmd::Selector& sel, const cmd::Source& now, bool players_only, bool listed) {
    if (LIKELY(sel.current_entity && !elsewhere(now))) return 0;
    u32 others = 0;
    for (const u32 d : there_)
        if (d != dimension_ && floor_.is_there(owner_of_dimension(d))) others |= bit(d);
    if (others == 0) return 0;
    // "@s": the source's own entity, where that is.
    if (sel.current_entity && listed && now.is_player && roster_says(sel)) return 0;
    if (sel.current_entity) return elsewhere(now) ? bit(entity::handle_dimension(now.entity)) & others : 0;
    // "if (isWorldLimited()) addEntities(result, sender.getLevel(), ...)": the source's level alone.
    if (sel.world_limited) return now.dimension != dimension_ ? bit(now.dimension) & others : 0;
    const bool players = players_only || !sel.includes_entities;
    u32 where = 0;
    if (sel.by_name && nobody_called(sel.name)) return 0;
    if (sel.by_name || sel.by_uuid) {
        std::vector<u32> slots;
        select(sel, now, players_only, slots);
        if (!slots.empty()) return 0;
        others_.each([&](const Roster::Row& row) {
            if (row.dimension != dimension_ && (sel.by_name ? same_name(row.name, sel.name) : row.uuid == sel.uuid))
                where |= bit(row.dimension);
        });
        if (where != 0 && listed) return 0;
        if (where != 0 || players || sel.by_name) return where & others;
        // (A UUID that is no player's: an entity of any game that has one.)
    } else if (players) {
        if (listed && roster_says(sel)) return 0;
        others_.each([&](const Roster::Row& row) {
            if (row.dimension != dimension_) where |= bit(row.dimension);
        });
        return where & others;
    }
    for (const u32 d : there_)
        if ((others & bit(d)) && box_.held_by(owner_of_dimension(d)) > 0) where |= bit(d);
    return where;
}

cmd::Named Game::named(u32 row) const {
    cmd::Named n;
    n.uuid = ents_.uuid[row];
    n.entity = ents_.handle(row);
    n.game = static_cast<u8>(dimension_);
    n.player = row < players_.size();
    n.slot = ents_.slot[row];
    n.order = n.player ? players_[row].listed_ns : 0;
    n.type = ents_.type[row];
    n.x = ents_.x[row], n.y = ents_.y[row], n.z = ents_.z[row];
    n.yaw = ents_.yaw[row], n.pitch = ents_.pitch[row];
    n.eyes = size_of(row).eyes;  // Entity.getEyeHeight(), as it is now
    if (n.player) n.name = players_[row].name;
    base::ByteBuf shown;
    display_name(row).encode(shown);
    n.shown.assign(shown.data, shown.data + shown.len);
    return n;
}

// ...and of who is no more in the world (gone_self): where it was, and what it is called. (Its slot is nobody's that is meant.)
cmd::Named Game::named(const Gone& gone) const {
    cmd::Named n;
    n.uuid = gone.uuid;
    n.entity = gone.who;
    n.game = static_cast<u8>(dimension_);
    n.player = !gone.player.empty();
    n.slot = static_cast<u32>(gone.who & entity::kMaxEntities);
    n.type = gone.type;
    n.x = gone.x, n.y = gone.y, n.z = gone.z;
    n.yaw = gone.yaw, n.pitch = gone.pitch, n.eyes = gone.eyes;
    n.name = gone.player;
    base::ByteBuf shown;
    called(gone).shown.encode(shown);
    n.shown.assign(shown.data, shown.data + shown.len);
    return n;
}

// Whom the selector names in this game, in this game's order - sorted and cut as if there were no other (which loses nobody the
// whole list would keep), but for a random order, of which every one is needed.
void Game::name_here(const cmd::Selector& sel, const cmd::Source& now, bool players_only, cmd::NamedList& out) {
    std::vector<u32> slots;
    select(sel, now, players_only, slots, sel.order == cmd::Selector::kRandom);
    out.all.clear();
    out.all.reserve(slots.size());
    for (const u32 slot : slots) out.all.push_back(named(ents_.by_slot(slot)));
    if (UNLIKELY(slots.empty()))
        if (const Gone* const gone = gone_self(sel, now, players_only)) out.all.push_back(named(*gone));
}

// ...for another game, and of whom the line reads the data (`/data ... from entity`) what they save as, and of whom it takes
// stacks what lies in their slots now; nothing at all, not even how many they are, of those that are more than a line may bring.
// (Those of who runs the line - a source's `this` - are not asked for here:
// where somebody runs it, a line that does is refused.)
void Game::name_here(const LineSelector& s, const cmd::Source& now, cmd::NamedList& out) {
    name_here(*s.sel, now, s.players_only, out);
    if (UNLIKELY(s.tags))
        for (cmd::Named& n : out.all)
            if (const entity::Cold* c = ents_.cold(ents_.by_slot(n.slot))) n.tags = c->tags;
    if (!s.from && !s.tag) return;
    usize left = Slots::kMostPacked;
    if (s.tag) {  // (it is one of them in the end, or an error)
        constexpr usize kMostOfThem = 256;
        base::ByteBuf saved;
        for (usize i = 0; i < std::min(out.all.size(), kMostOfThem); ++i) {
            saved.clear();
            save_entity(ents_.by_slot(out.all[i].slot), saved);
            if (saved.len > left) break;
            left -= saved.len;
            out.all[i].stacks.assign(saved.data, saved.data + saved.len);
        }
        return;
    }
    for (cmd::Named& n : out.all) {
        std::vector<ItemStack> stacks;
        Slots::OfEntity its(*this, n.slot);
        SlotCollection(*s.from, SlotOwners{library_.get(), &its, nullptr, {}, nullptr, loot_work_}).copies(stacks);
        if (!Slots::pack(stacks, n.stacks, left)) break;
        left -= n.stacks.size();
    }
}

// Who is online and in no game just now - it waits for a portal's other side, or its traveller is in the mail - is in
// PlayerList.players all the while. No game has it to say that a selector names it, but this one's roster has its row: added
// to those `list` has already, where the selector asks for nothing that a row does not say. (For a command that reads who
// they are and no more: where such a one stands nobody knows.)
void Game::name_listed(const cmd::Selector& sel, const cmd::Source& now, cmd::NamedList& list) {
    // (Who crossed between two games' answers is named by both.)
    std::unordered_set<Uuid, UuidHash> there;
    std::erase_if(list.all, [&](const cmd::Named& n) { return !there.insert(n.uuid).second; });
    each_listed(sel, now, [&](u32 seat, const Roster::Row& row) {
        if (there.contains(row.uuid)) return;
        cmd::Named& n = list.all.emplace_back();
        n.uuid = row.uuid;
        n.game = row.dimension;
        n.player = true;
        n.name = row.name;
        n.slot = seat;
        n.order = row.listed_ns;
        n.type = proto::entity_type::kPlayer;
        base::ByteBuf shown;
        player_display_name(row.name, row.uuid).encode(shown);
        n.shown.assign(shown.data, shown.data + shown.len);
    });
}
void Game::each_listed(const cmd::Selector& sel, const cmd::Source& now, const std::function<void(u32, const Roster::Row&)>& fn) {
    using Test = cmd::Selector::Test;
    constexpr u32 kPlayer = proto::entity_type::kPlayer;
    if (others_.count() == 0) return;
    if (sel.current_entity && !(now.is_player && elsewhere(now))) return;
    if (!roster_says(sel)) return;
    const auto names = [&](const Roster::Row& row) {
        if (sel.current_entity && row.uuid != now.uuid) return false;
        if (sel.by_name) return same_name(row.name, sel.name);
        if (sel.by_uuid) return row.uuid == sel.uuid;
        for (const Test& t : sel.tests) {
            const bool is = t.kind == Test::kName       ? row.name == t.text
                            : t.kind == Test::kGamemode ? t.id == row.mode
                            : t.kind == Test::kType     ? t.id == kPlayer
                            : t.kind == Test::kTypeTag  ? std::find(t.ids.begin(), t.ids.end(), kPlayer) != t.ids.end()
                                                        : t.text == team_name(team_of_player(row.name));  // kTeam
            if (is == t.inverted) return false;
        }
        return true;
    };
    std::vector<const Roster::Row*> scored;  // `scores`: of all whom the rest of it names, at once
    if (UNLIKELY(!sel.scores.empty())) {
        std::vector<std::string> who;
        others_.each([&](const Roster::Row& row) {
            if (names(row)) scored.push_back(&row), who.push_back(row.name);
        });
        std::vector<bool> fits;
        Scores::scored(*this, sel, who, fits);
        for (usize i = 0; i < fits.size(); ++i)
            if (!fits[i]) scored[i] = nullptr;
    }
    const auto fits = [&](const Roster::Row& row) {
        return LIKELY(sel.scores.empty()) || std::find(scored.begin(), scored.end(), &row) != scored.end();
    };
    others_.each_seat([&](u32 seat, const Roster::Row& row) {
        if (names(row) && fits(row)) fn(seat, row);
    });
}

// `list`: whom the selector names in each game, one game's behind the other's in the order of the dimensions
// (MinecraftServer.getAllLevels: the overworld first). What EntitySelector.findEntities makes of it: players that
// are looked for anywhere in the order of the list of who is online, then sortAndLimit.
void Game::choose(const cmd::Selector& sel, const cmd::Source& now, bool players_only, cmd::NamedList& list) {
    std::vector<cmd::Named>& all = list.all;
    if (sel.by_name || sel.by_uuid || sel.current_entity) {
        if (all.size() > 1) all.resize(1);
        return;
    }
    if ((players_only || !sel.includes_entities) && !sel.world_limited) {
        std::stable_sort(all.begin(), all.end(), [](const cmd::Named& a, const cmd::Named& b) {
            return a.order != b.order ? a.order < b.order : a.slot < b.slot;
        });
    }
    if (all.size() > 1 && sel.order == cmd::Selector::kRandom) {  // Collections.shuffle
        for (usize i = all.size(); i > 1; --i) std::swap(all[i - 1], all[random_int(static_cast<u32>(i))]);
    } else if (all.size() > 1 && sel.order != cmd::Selector::kArbitrary) {
        const double at[3] = {sel.has_pos[0] ? sel.pos[0] : now.x, sel.has_pos[1] ? sel.pos[1] : now.y,
                              sel.has_pos[2] ? sel.pos[2] : now.z};
        const auto distance2 = [&](const cmd::Named& n) {
            const double dx = n.x - at[0], dy = n.y - at[1], dz = n.z - at[2];
            return dx * dx + dy * dy + dz * dz;
        };
        const bool nearest = sel.order == cmd::Selector::kNearest;
        std::stable_sort(all.begin(), all.end(), [&](const cmd::Named& a, const cmd::Named& b) {
            return nearest ? distance2(a) < distance2(b) : distance2(a) > distance2(b);
        });
    }
    if (all.size() > static_cast<usize>(sel.max_results)) all.resize(static_cast<usize>(sel.max_results));
}

// Whom each selector of a line names in every dimension: the others' own answers (`ask`: a bit for each that is asked) and this
// game's made one list, in vanilla's order, and cut as one.
bool Game::name_everywhere(const LineThere& at, const std::vector<LineSelector>& selectors, u32 ask,
                           std::vector<cmd::NamedList>& named) {
    const cmd::Source& source = *at.source;
    named.resize(selectors.size());
    // (The others first: this game may have waited for the floor when they have answered, and finds its own as they are then.)
    std::vector<NamesThere> theirs(ask != 0 ? dimension_count() : 0);
    if (std::popcount(ask) > 1) {  // (all of them at once: this one waits for the slowest, and not for one after the other)
        u32 hang = 0;
        for (const u32 d : there_)
            if ((ask & bit(d)) && game_stands(d)) hang |= bit(owner_of_dimension(d));
        floor_.reach_all(ask << owner_of_dimension(0), hang);
    }
    for (const u32 d : there_) {
        if (!(ask & bit(d))) continue;
        theirs[d].at = at;
        if (have(d, &find_there, theirs[d]) && UNLIKELY(!theirs[d].read)) return false;
    }
    for (usize i = 0; i < selectors.size(); ++i) {
        const LineSelector& s = selectors[i];
        cmd::NamedList mine;
        if (source.dimension != dimension_)
            name_here(s, source, mine);  // (what the line takes from them it needs where its level is)
        else
            name_here(*s.sel, source, s.players_only, mine);
        for (const u32 d : there_) {
            std::vector<cmd::Named>* const from = d == dimension_                                  ? &mine.all
                                                  : (ask & bit(d)) && i < theirs[d].named.size() ? &theirs[d].named[i].all
                                                                                                   : nullptr;
            if (!from) continue;
            for (cmd::Named& n : *from) named[i].all.push_back(std::move(n));
        }
        if (s.listed) name_listed(*s.sel, source, named[i]);
        choose(*s.sel, source, s.players_only, named[i]);
    }
    return true;
}
void Game::find_there(Game& g, NamesThere& ask) {
    const KeptLines::Line line = g.run_->lines.find(ask.at.name);
    if (UNLIKELY(!line)) return;
    ask.read = true;
    ask.named.resize(line->selectors.size());
    for (usize i = 0; i < line->selectors.size(); ++i) g.name_here(line->selectors[i], *ask.at.source, ask.named[i]);
}

// ---------------------------------------------------------------------------- running a line

// A line about who may come in that names somebody only Mojang knows, and any of those behind it, is held (docs/conventions/
// access.md, "Lines that wait"). True: it waits, or its source was told that it cannot. What waits is the command and who runs it
// by then - what stands in front of it in its line, or in its function, is done.
bool Game::waits_its_turn(const KeptLine& line, const cmd::Source& source) {
    const std::string_view stranger = Gate::stranger(*this, line);
    if (held_.empty() && stranger.empty()) return false;
    Held held;
    // (Who typed it, though a trace hears it: what that one may do is asked again when the line is done - Gate::still_may.)
    const cmd::Source& typed = source.asker ? *source.asker : source;
    if (typed.told == cmd::Source::kPlayer)
        if (const u32 pi = ents_.resolve(typed.ear); pi < players_.size())
            held.who = players_[pi].uuid, held.address = players_[pi].address, held.name = players_[pi].name;
    if (Gate::too_many(*this, held.who)) {
        command_failure(source, Text::literal("Too many lines wait for Mojang to say who somebody is: this one is not done"));
        return true;
    }
    held.source = for_later(source, true);
    held.line = line.name.words.substr(line.begins);
    held.level = line.name.level;
    if (!stranger.empty()) {
        held.asked = stranger;
        // (One question for one name, however many lines wait for it.)
        const auto same = std::find_if(held_.begin(), held_.end(), [&](const Held& h) { return same_name(h.asked, stranger); });
        held.question = same != held_.end() ? same->question : shared_.names().ask(stranger);
    }
    held_.push_back(std::move(held));
    return true;
}

// What is said to who is elsewhere while a command runs, for as long as this lasts.
struct Game::Saying {
    Saying(Game& g, std::vector<Said>& list) : g_(g), before_(g.saying_) { g.saying_ = &list; }
    ~Saying() { g_.saying_ = before_; }
    Saying(const Saying&) = delete;
    Saying& operator=(const Saying&) = delete;

    Game& g_;
    std::vector<Said>* const before_;
};

// The command at the end of a line, for one source: where whom it is about are, each game on its own - in the order of the
// dimensions, MinecraftServer.getAllLevels - or, if it is about nobody by name, where its level is. What it is about may also be
// who runs it (Commands::self), and only the handler knows that: one that finds its source's entity elsewhere has done nothing
// yet, and is run there. A line about who may come in, or about scores, is about what the server has one of, whatever its level:
// this game does it.
Outcome Game::carry_out(const KeptLine& line, const cmd::Source& source, bool forked, bool wanted, Fault& fault) {
    const u32 level = line.in_turn || line.of_server ? dimension_ : source.dimension;
    // Who may do no more than anybody has no dimension stand still for it, or everybody could (dimensions.md: "a dimension that
    // falls behind falls behind alone"): whom a name means is what the list of who is online says, and who is elsewhere is told
    // by mail (Commands::msg).
    const bool waits = source.level >= cmd::kGamemasters;
    std::vector<LineSelector> as_listed;
    if (UNLIKELY(!waits)) {
        as_listed = line.selectors;
        for (LineSelector& s : as_listed) s.listed = true, s.about = false;
    }
    const std::vector<LineSelector>& selectors = waits ? line.selectors : as_listed;
    u32 ask = 0;
    if (LIKELY(waits))
        for (const LineSelector& s : selectors) ask |= asks(*s.sel, source, s.players_only, s.listed);
    const auto no = [&](std::string_view why) {
        if (!forked) fault = Text::literal(why);
        return Outcome{};
    };
    // (For a loop behind a reload a game may have other packs than the one that has the run: what the line names is not there
    // then.)
    const auto other_packs = [&] { return no("The data packs are others there by now: this is no command"); };
    const LineThere at{line.name, &source, forked, wanted, run_->traced()};
    DeedThere deed;
    deed.at = at;
    std::vector<cmd::NamedList> named;
    u32 acting = bit(level);
    if (UNLIKELY(ask != 0 || ((level != dimension_ || !waits) && !selectors.empty()))) {
        if (UNLIKELY(!name_everywhere(at, selectors, ask, named))) return other_packs();
        if (UNLIKELY(Tables::come_to_an_end(*this))) return {};
        deed.named = &named;
        u32 about = 0;
        for (usize i = 0; i < selectors.size(); ++i) {
            // (EntityArgument.getEntity: more than one is an error, which is said once.)
            if (selectors[i].single && named[i].all.size() > 1) {
                about = 0;
                break;
            }
            if (selectors[i].about)
                for (const cmd::Named& n : named[i].all) about |= bit(n.game);
        }
        if (about != 0) acting = about;
    }
    if (run_->undone()) {
        std::vector<u32> here;
        for (usize i = 0; i < selectors.size(); ++i) {
            const LineSelector& s = selectors[i];
            if (s.listed || !(s.sel->by_name || s.sel->by_uuid)) continue;  // (`listed`: found on the list, wherever they are)
            if (!deed.named) select(*s.sel, source, s.players_only, here);
            if ((deed.named ? named[i].all.empty() : here.empty()) && Packs::waits_for(*this, *s.sel)) return {};
        }
        run_->something_is_done();
    }
    const auto not_there = [&] { return no("That dimension does not tick: no command is run there"); };
    const auto done_in = [&](u32 d) {
        bool there = true;
        if (LIKELY(d == dimension_)) {
            const Saying list(*this, deed.said);
            act(line, selectors, deed);
        } else {
            there = have(d, &do_there, deed);
        }
        if (UNLIKELY(!deed.said.empty())) say_all(deed.said);
        // (What it has begun comes behind it: in this game's run - or, where this one acts for another itself, in that one's.)
        for (Begun& b : deed.begun) run_->begin(std::move(b));
        deed.begun.clear();
        return there;
    };
    // What the line takes from somewhere for everybody it is given to is found once, where its level is: what is wrong with it is
    // said once, and what a modifier draws is drawn once.
    StacksThere stacks;
    if (UNLIKELY(acting != bit(level)) && line.brings_stacks) {
        stacks.at = at;
        stacks.named = &named;
        if (!have(level, &stacks_there, stacks)) return not_there();
        say_all(stacks.said);
        if (!stacks.found) return fault = std::move(stacks.fault), Outcome{};
        deed.stacks = &stacks.stacks;
    }
    if (LIKELY(std::has_single_bit(acting))) {
        if (!done_in(static_cast<u32>(std::countr_zero(acting)))) return not_there();
        if (UNLIKELY(deed.away)) {
            if (!deed.named && !selectors.empty()) {
                if (!name_everywhere(at, selectors, ask, named)) return other_packs();
                if (Tables::come_to_an_end(*this)) return {};
                deed.named = &named;
            }
            deed.away = false;
            if (!done_in(entity::handle_dimension(source.entity))) return not_there();
        }
        if (UNLIKELY(deed.fault.has_value())) fault = std::move(deed.fault);
        return deed.came;
    }
    std::vector<cmd::Part> parts;
    parts.reserve(static_cast<usize>(std::popcount(acting)));
    Outcome all;
    for (const u32 d : there_) {
        if (!(acting & bit(d))) continue;
        deed.part = &parts.emplace_back();
        deed.came = {};
        done_in(d);  // (it was there a moment ago, to say whom the line names)
        if (UNLIKELY(deed.fault.has_value())) {
            deed.part->has_fault = true, deed.part->fault = std::move(*deed.fault);
            deed.fault.reset();
        }
        if (deed.came.success) all.success = true, all.result = java_add(all.result, deed.came.result);
    }
    return say_parts(source, parts, all, forked, fault);
}

// What a handler is given: the nodes of the line, whom its selectors name, and what the line brings.
cmd::Invocation Game::invocation(const KeptLine& line, const std::vector<LineSelector>& selectors, const DeedThere& deed) {
    cmd::Invocation in{*this, *deed.at.source, line.user, line.name.words, line.steps, false, deed.at.forked, deed.at.wanted, {}};
    if (deed.named && deed.named->size() == selectors.size())
        for (usize i = 0; i < selectors.size(); ++i) in.lists.push_back({selectors[i].sel, &(*deed.named)[i]});
    in.traced = deed.at.traced;
    in.wanted |= in.traced;  // (who follows it reads what it came to where it stands)
    in.part = deed.part;
    in.stacks = deed.stacks;
    return in;
}

// The handler, here: on those of whom the command is about that are.
void Game::act(const KeptLine& line, const std::vector<LineSelector>& selectors, DeedThere& deed) {
    const entity::Handle was = std::exchange(running_as_, deed.at.source->entity);
    for (bool twice = false;; twice = true) {
        cmd::Invocation in = invocation(line, selectors, deed);
        const i32 result = line.run(in);
        if (UNLIKELY(in.again)) continue;
        deed.away = in.away && !in.failed;
        if (!in.failed && !in.away) deed.came = {true, result};
        if (UNLIKELY(in.fault.has_value())) deed.fault = std::move(in.fault);
        if (UNLIKELY(twice)) Tables::forget_at_once(*this);
        break;
    }
    running_as_ = was;
    if (owes_rewards()) give_owed_rewards();  // (a function comes behind the command, in its run)
}
void Game::do_there(Game& g, DeedThere& deed) {
    const KeptLines::Line line = g.run_->lines.find(deed.at.name);
    if (UNLIKELY(!line)) {
        if (!deed.at.forked) deed.fault = Text::literal("The data packs are others there by now: this is no command");
        return;
    }
    const Saying list(g, deed.said);
    const Run::ForAnother run(*g.run_, deed.begun);
    g.act(*line, line->selectors, deed);
}
void Game::stacks_there(Game& g, StacksThere& ask) {
    const KeptLines::Line line = g.run_->lines.find(ask.at.name);
    if (!line) return;
    const Saying list(g, ask.said);
    DeedThere deed;
    deed.at = ask.at;
    deed.named = ask.named;
    for (bool twice = false;; twice = true) {  // (as Game::act does)
        cmd::Invocation in = g.invocation(*line, line->selectors, deed);
        ask.found = g.line_stacks(in, ask.stacks);
        if (UNLIKELY(in.again)) continue;
        ask.fault = std::move(in.fault);
        if (UNLIKELY(twice)) Tables::forget_at_once(g);
        break;
    }
}

// What several games did of one line, said as one: of one by its name - as the game that has it wrote it -, of more by their
// number; of none, the command's failure where it has one. What is wrong with the line itself is said once, and so is what each
// of them says in the same words. (`forked`: what is wrong is said to nobody.)
Outcome Game::say_parts(const cmd::Source& source, std::vector<cmd::Part>& parts, Outcome came, bool forked, Fault& fault) {
    std::vector<std::vector<u8>> words;
    base::ByteBuf buf;
    for (const cmd::Part& p : parts) {
        const usize before = words.size();  // (what another game said, not what this one says twice)
        for (const auto& [text, broadcast] : p.said) {
            buf.clear();
            text.encode(buf);
            std::vector<u8> bytes(buf.data, buf.data + buf.len);
            const auto others = words.begin() + static_cast<std::ptrdiff_t>(before);
            if (std::find(words.begin(), others, bytes) != others) continue;
            words.push_back(std::move(bytes));
            command_success(source, text, broadcast);
        }
    }
    u32 count = 0;
    i32 amount = 0;
    cmd::Part *first = nullptr, *one = nullptr, *wrong = nullptr;
    for (cmd::Part& p : parts) {
        if (p.has_fault && !wrong) wrong = &p;
        if (!p.counted) continue;
        if (!first) first = &p;
        if (p.count == 1 && !one) one = &p;
        count += p.count;
        amount = java_add(amount, p.amount);
    }
    if (first && count == 0 && !wrong && (first->has_failed || (amount == 0 && first->has_none))) {
        if (!forked) fault = amount == 0 && first->has_none ? first->none : first->failed;
        return {};
    }
    if (first && (count != 0 || !wrong))
        command_success(source, count == 1 ? one->single : first->multiple.fill(static_cast<i32>(count), amount),
                        first->broadcast);
    if (wrong && !forked) fault = std::move(wrong->fault);
    return wrong && first && count == 0 ? Outcome{} : came;
}

// ---------------------------------------------------------------------------- what a command answers

// CommandSourceStack.sendSuccess, sendFailure, sendSystemMessage, sendChatMessage, for who is in another dimension: that game
// carries it out - its player is told, its operators read it, its command block keeps it.
void Game::tell_elsewhere(Said&& said) { (saying_ ? *saying_ : owed_words_).push_back(std::move(said)); }

void Game::say_all(std::vector<Said>& said) {
    std::vector<Said> now;
    now.swap(said);
    for (Said& s : now) {
        const bool whoever_runs_it = (s.how == Said::kMessage || s.how == Said::kChat) && s.source.is_player;
        have(whoever_runs_it ? entity::handle_dimension(s.source.entity) : told_in(s.source), &say_there, s);
    }
}
void Game::say_there(Game& g, Said& said) {
    switch (said.how) {
        case Said::kSuccess: g.command_success(said.source, said.text, said.broadcast); break;
        case Said::kFailure: g.command_failure(said.source, said.text); break;
        case Said::kMessage: g.command_message(said.source, said.text); break;
        case Said::kChat:
            g.command_chat(said.source,
                           {said.sender, std::move(said.content), said.decorated, std::move(said.text), std::move(said.proof)},
                           said.chat_type, said.name, said.has_target ? &said.target : nullptr);
            break;
        case Said::kLater: g.run_->answered_later(said.source); break;
        default: break;
    }
}
// What a search that ended says to who asked for it from another dimension (server/commands/locate.cpp), and the like: no command
// runs then, and the thread may stand in the middle of anything.
void Game::say_owed() {
    if (LIKELY(owed_words_.empty())) return;
    const InOneGo whole(*this);
    say_all(owed_words_);
}

// ---------------------------------------------------------------------------- the lines that wait

// In the order they were typed: the first of them waits for what it asks itself, and those behind it for that one. (Mojang's
// answer has a time of its own, ten seconds from when it is asked - behind what others ask: Gate::too_many.)
void Game::run_held() {
    if (LIKELY(held_.empty())) return;
    const InOneGo whole(*this);
    while (!held_.empty()) {
        if (held_.front().question != 0 && !shared_.names().answered(held_.front().question)) return;
        Held held = std::move(held_.front());
        held_.erase(held_.begin());
        if (Gate::still_may(*this, held)) do_command(held.source, held.line, held.level);
    }
}

void Game::not_done(const cmd::Source& source, std::string_view line) {
    LOG_WARN("the server stops, and this is not done: /%.*s", static_cast<int>(line.size()), line.data());
    if (source.told == cmd::Source::kPlayer || source.told == cmd::Source::kRemote)
        command_failure(source, Text::literal("The server stops, and this is not done: /" + std::string(line)));
}

// Vanilla has done every line that was typed before `/stop` when it reads that: it stands still for Mojang, and has one thread.
// Here one may be held, or be in this game's mail. A line about who may come in is done all the same - a ban that is lost is
// somebody let in -, if whom it names is known by now: nobody answers any more. The log has every other by its whole line.
void Game::run_last_lines() {
    const InOneGo whole(*this);
    run_->last = true;
    const auto last = [&](const cmd::Source& source, std::string_view line) {
        if (line.starts_with('/')) line.remove_prefix(1);
        cmd::Error why;
        const KeptLines::Line read = run_->lines.read(line, source.level, why);
        if (read && read->steps[0].name == "stop") return;
        if (read && read->in_turn)
            run_command(source, line);
        else
            not_done(source, line);
    };
    for (const auto& [source, line] : Packs::take_lines(*this)) last(source, line);  // (typed ahead of those of this loop)
    std::vector<cmd::ConsoleLine> lines;
    lines.swap(console_lines_);
    for (const cmd::ConsoleLine& line : lines) last(console_source(line), line.line);

    std::vector<Held> held;
    held.swap(held_);
    for (Held& h : held) {
        if (!Gate::still_may(*this, h)) continue;
        cmd::Error why;
        const KeptLines::Line read = run_->lines.read(h.line, h.level, why);
        if (read && !Gate::stranger(*this, *read).empty())
            not_done(h.source, h.line);
        else
            do_command(h.source, h.line, h.level);
    }
    say_too_late();
}

// This game has done its last line, and whoever sends one more is told that it is not done: an answer of nothing is what a line
// gets that was.
void Game::say_too_late() {
    if (console_lines_.empty()) return;
    std::vector<cmd::ConsoleLine> lines;
    lines.swap(console_lines_);
    for (const cmd::ConsoleLine& l : lines) {
        std::string_view line = l.line;
        if (line.starts_with('/')) line.remove_prefix(1);
        if (line != "stop") not_done(console_source(l), line);
    }
    box_.flush();
}

}  // namespace server
