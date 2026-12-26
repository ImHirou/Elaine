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
#include "server/dimensions.hpp"
#include "server/game.hpp"
#include "server/items/slots.hpp"
#include "server/names.hpp"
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
Game::ForAnother::ForAnother(Game& g) : g_(g), acting_(g.acting_), pays_(g.pays_) {
    g.acting_ = kNone;
    g.set_payer(0);
}
Game::ForAnother::~ForAnother() {
    g_.box_.holds(g_.ents_.size());
    const u32 row = pays_ ? g_.ents_.resolve(pays_) : kNone;
    g_.acting_ = acting_ == kNone ? kNone : row;  // (another row perhaps, or none)
    g_.set_payer(row == kNone ? 0 : pays_);
}

// A line that was read for another game, for as long as this lasts.
struct Game::LineRead {
    LineRead(Game& g, const LineThere& at) {
        constexpr usize kKept = 4;
        for (const std::unique_ptr<ReadLine>& r : g.lines_read_) {
            if (r->uses != 0) continue;
            if (r->level == at.level && r->version == g.commands_.version() && r->line == at.line) {
                line = r.get();
                line->uses = 1, line->last = ++g.line_reads_;
                return;
            }
            if (!line || r->last < line->last) line = r.get();  // (the one that was used longest ago makes room)
        }
        if (!line || g.lines_read_.size() < kKept) line = g.lines_read_.emplace_back(std::make_unique<ReadLine>()).get();
        line->last = ++g.line_reads_;
        line->line = at.line;
        line->level = at.level;
        line->version = g.commands_.version();
        line->uses = 1;
        line->parsed = {};
        g.commands_.parse(line->line, at.level, line->parsed);
    }
    ~LineRead() { --line->uses; }
    LineRead(const LineRead&) = delete;
    LineRead& operator=(const LineRead&) = delete;

    ReadLine* line = nullptr;
};

// ---------------------------------------------------------------------------- the line's selectors

// The selectors of a line in the order they stand in it, a message's own among them - the same count in every
// game, which is what the lists go by that are handed from one to another. Whom a command is about and whom it only reads is its
// argument's name: a teleport's destination, what somebody is turned to, who dealt a `/damage`, whom a spectator watches, who the
// players of a bar are, whose stacks `/item` takes a copy of, whose tags are listed, whom `/spreadplayers` finds places for (it
// sends them there itself).
void Game::selectors_of(cmd::Parsed& parsed, usize first, std::vector<LineSelector>& out) const {
    out.clear();
    if (first >= parsed.steps.size()) return;
    const std::string_view root = commands_.node_name(parsed.steps[first].node);
    const bool lists_tags = root == "tag" && commands_.node_name(parsed.steps.back().node) == "list";
    for (usize i = first; i < parsed.steps.size(); ++i) {
        cmd::Parsed::Step& s = parsed.steps[i];
        if (!s.has_value) continue;
        switch (s.value.type) {
            case cmd::Type::kEntity:
            case cmd::Type::kEntities:
            case cmd::Type::kPlayer:
            case cmd::Type::kPlayers: {
                const std::string_view name = commands_.node_name(s.node);
                const bool read = name == "destination" || name == "facingEntity" || name == "cause" || name == "entity" ||
                                  name == "vehicle" || (root == "spectate" && name == "target") || root == "bossbar" ||
                                  (root == "item" && name == "source") || root == "spreadplayers" || lists_tags;
                out.push_back({&s.value.selector, s.value.type == cmd::Type::kPlayer || s.value.type == cmd::Type::kPlayers,
                               s.value.type == cmd::Type::kEntity || s.value.type == cmd::Type::kPlayer, !read,
                               root == "bossbar"});
                out.back().tags = lists_tags;
                if (root == "item" && name == "source")  // (its slots stand behind it)
                    for (usize k = i + 1; k < parsed.steps.size() && !out.back().from; ++k)
                        if (parsed.steps[k].has_value) out.back().from = parsed.steps[k].value.slots.get();
                break;
            }
            // GameProfileArgument.SelectorResult: who they are is all that is read of them, wherever each is. (One that is a name
            // is no selector: whose it is, Game::Gate says.)
            case cmd::Type::kProfile:
                if (s.value.selector.uses_selector) out.push_back({&s.value.selector, true, false, false, true});
                break;
            case cmd::Type::kMessage:
                for (cmd::MessagePart& part : s.value.parts) out.push_back({&part.selector, false, false, false, false});
                break;
            // Whose scores: read, as a bar's players are. (A name is looked up where the line is run: Game::Scores::holders.)
            case cmd::Type::kScoreHolder:
            case cmd::Type::kScoreHolders:
                if (s.value.selector.uses_selector || s.value.selector.by_uuid)
                    out.push_back({&s.value.selector, false, false, false, true});
                break;
            // ...and those a text shows (Game::Scores::resolve).
            case cmd::Type::kComponent:
                for (cmd::MessagePart& part : s.value.parts) out.push_back({&part.selector, false, false, false, true});
                break;
            default: break;
        }
    }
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
        return t.kind == Test::kTag || t.kind == Test::kNbt || t.kind == Test::kAlive || t.kind == Test::kAdvancements;
    });
}

// The dimensions - a bit each, never this one's - in which the selector may name somebody: those are asked.
// None: whom it names is here, or nowhere - or, of a `listed` one, on the list of who is online: a line about the scores of
// players needs nobody.
u32 Game::asks(const cmd::Selector& sel, const cmd::Source& now, bool players_only, bool listed) {
    u32 others = 0;
    for (u32 d = 0; d < kDimensionCount; ++d)
        if (d != dimension_ && floor_.is_there(owner_of_dimension(d))) others |= bit(d);
    if (others == 0) return 0;
    // "@s": the source's own entity, where that is.
    if (sel.current_entity && listed && now.is_player && roster_says(sel)) return 0;
    if (sel.current_entity) return elsewhere(now) ? bit(entity::handle_dimension(now.entity)) & others : 0;
    // "if (isWorldLimited()) addEntities(result, sender.getLevel(), ...)": the source's level alone.
    if (sel.world_limited) return now.dimension != dimension_ ? bit(now.dimension) & others : 0;
    const bool players = players_only || !sel.includes_entities;
    u32 where = 0;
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
    for (u32 d = 0; d < kDimensionCount; ++d)
        if ((others & bit(d)) && box_.held_by(owner_of_dimension(d)) > 0) where |= bit(d);
    return where;
}

cmd::Named Game::named(u32 row) const {
    cmd::Named n;
    n.uuid = ents_.uuid[row];
    n.game = static_cast<u8>(dimension_);
    n.player = row < players_.size();
    if (n.player) n.name = players_[row].name;
    n.slot = ents_.slot[row];
    n.order = n.player ? players_[row].listed_ns : 0;
    n.type = ents_.type[row];
    n.x = ents_.x[row], n.y = ents_.y[row], n.z = ents_.z[row];
    n.yaw = ents_.yaw[row], n.pitch = ents_.pitch[row];
    n.eyes = size_of(row).eyes;  // Entity.getEyeHeight(), as it is now
    base::ByteBuf shown;
    display_name(row).encode(shown);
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
}

// ...for another game, and of whom the line takes stacks what lies in their slots now; nothing at all, not even how many they
// are, of those that are more than a line may bring. (Those of who runs the line - a source's `this` - are not asked for here:
// where somebody runs it, a line that does is refused.)
void Game::name_here(const LineSelector& s, const cmd::Source& now, cmd::NamedList& out) {
    name_here(*s.sel, now, s.players_only, out);
    if (UNLIKELY(s.tags))
        for (cmd::Named& n : out.all)
            if (const entity::Cold* c = ents_.cold(ents_.by_slot(n.slot))) n.tags = c->tags;
    if (!s.from) return;
    usize left = Slots::kMostPacked;
    for (cmd::Named& n : out.all) {
        std::vector<ItemStack> stacks;
        Slots::OfEntity its(*this, n.slot);
        SlotCollection(*s.from, its, nullptr).copies(stacks);
        if (!Slots::pack(stacks, n.stacks, left)) break;
        left -= n.stacks.size();
    }
}

// The line is one that brings stacks from somewhere (`/item ... from`): what a game that has no part in that is told.
bool Game::brings_stacks(const cmd::Parsed& parsed, usize first) const {
    if (first >= parsed.steps.size() || commands_.node_name(parsed.steps[first].node) != "item") return false;
    for (usize i = first; i < parsed.steps.size(); ++i)
        if (parsed.steps[i].has_value && commands_.node_name(parsed.steps[i].node) == "source") return true;
    return false;
}

// Who is online and in no game just now - it waits for a portal's other side, or its traveller is in the mail - is in
// PlayerList.players all the while. No game has it to say that a selector names it, but this one's roster has its row: added
// to those `list` has already, where the selector asks for nothing that a row does not say. (For a command that reads who
// they are and no more: where such a one stands nobody knows.)
void Game::name_listed(const cmd::Selector& sel, const cmd::Source& now, cmd::NamedList& list) {
    using Test = cmd::Selector::Test;
    constexpr u32 kPlayer = proto::entity_type::kPlayer;
    // (Who crossed between two games' answers is named by both.)
    std::unordered_set<Uuid, UuidHash> there;
    std::erase_if(list.all, [&](const cmd::Named& n) { return !there.insert(n.uuid).second; });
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
            if (!there.contains(row.uuid) && names(row)) scored.push_back(&row), who.push_back(row.name);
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
        if (there.contains(row.uuid) || !names(row) || !fits(row)) return;
        cmd::Named& n = list.all.emplace_back();
        n.uuid = row.uuid;
        n.game = row.dimension;
        n.player = true;
        n.name = row.name;
        n.slot = seat;
        n.order = row.listed_ns;
        n.type = kPlayer;
        base::ByteBuf shown;
        player_display_name(row.name, row.uuid).encode(shown);
        n.shown.assign(shown.data, shown.data + shown.len);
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
void Game::name_everywhere(const LineThere& at, const std::vector<LineSelector>& selectors, u32 ask,
                           std::vector<cmd::NamedList>& named) {
    const cmd::Source& source = *at.source;
    named.resize(selectors.size());
    // (The others first: this game may have waited for the floor when they have answered, and finds its own as they are then.)
    NamesThere theirs[kDimensionCount];
    if (std::popcount(ask) > 1) {  // (all of them at once: this one waits for the slowest, and not for one after the other)
        u32 hang = 0;
        for (u32 d = 0; d < kDimensionCount; ++d)
            if ((ask & bit(d)) && game_stands(d)) hang |= bit(owner_of_dimension(d));
        floor_.reach_all(ask << owner_of_dimension(0), hang);
    }
    for (u32 d = 0; d < kDimensionCount; ++d) {
        if (!(ask & bit(d))) continue;
        theirs[d].at = at;
        have(d, &find_there, theirs[d]);
    }
    for (usize i = 0; i < selectors.size(); ++i) {
        const LineSelector& s = selectors[i];
        cmd::NamedList mine;
        if (source.dimension != dimension_)
            name_here(s, source, mine);  // (what the line takes from them it needs where its level is)
        else
            name_here(*s.sel, source, s.players_only, mine);
        for (u32 d = 0; d < kDimensionCount; ++d) {
            std::vector<cmd::Named>* const from = d == dimension_              ? &mine.all
                                                  : i < theirs[d].named.size() ? &theirs[d].named[i].all
                                                                               : nullptr;
            if (!from) continue;
            for (cmd::Named& n : *from) named[i].all.push_back(std::move(n));
        }
        if (s.listed) name_listed(*s.sel, source, named[i]);
        choose(*s.sel, source, s.players_only, named[i]);
    }
}
void Game::find_there(Game& g, NamesThere& ask) {
    const LineRead read(g, ask.at);
    std::vector<LineSelector> selectors;
    g.selectors_of(read.line->parsed, ask.at.first, selectors);
    ask.named.resize(selectors.size());
    for (usize i = 0; i < selectors.size(); ++i) g.name_here(selectors[i], *ask.at.source, ask.named[i]);
}

// ---------------------------------------------------------------------------- running a line

// Commands.performCommand: read and carried out, here and now - but for one about who may come in that names somebody only Mojang
// knows, and any of those behind it: that is held (docs/conventions/access.md, "Lines that wait").
Outcome Game::run_line(const cmd::Source& source, std::string_view line, bool asked) {
    cmd::Parsed parsed;
    cmd::Source now;
    usize first = 0;
    if (!read_line(source, line, parsed, now, first, true)) return {};
    const bool in_turn = Gate::in_turn(*this, parsed, first);
    if (UNLIKELY(in_turn) && !asked && waits_its_turn(source, line, parsed, first)) return {};
    return carry_out({line, source.level, first, &now}, parsed, in_turn);
}

// True: the line waits, or its source was told that it cannot.
bool Game::waits_its_turn(const cmd::Source& source, std::string_view line, const cmd::Parsed& parsed, usize first) {
    const std::string_view stranger = Gate::stranger(*this, parsed, first);
    if (held_.empty() && stranger.empty()) return false;
    Held held;
    if (source.told == cmd::Source::kPlayer)
        if (const u32 pi = ents_.resolve(source.ear); pi < players_.size())
            held.who = players_[pi].uuid, held.address = players_[pi].address, held.name = players_[pi].name;
    if (Gate::too_many(*this, held.who)) {
        command_failure(source, Text::literal("Too many lines wait for Mojang to say who somebody is: this one is not done"));
        return true;
    }
    held.source = source;
    held.line = line;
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

// The command of a line whose source is known: where whom it is about are, each game on its own - in the order of the dimensions,
// MinecraftServer.getAllLevels - or, if it is about nobody by name, where its level is. What it is about may also be who runs it
// (Commands::self), and only the handler knows that: one that finds its source's entity elsewhere has done nothing yet, and is
// run there.
// `here_alone`: it is about what the server has one of, whatever its level, and this game does it.
Outcome Game::carry_out(const LineThere& at, cmd::Parsed& parsed, bool here_alone) {
    const cmd::Source& source = *at.source;
    std::vector<LineSelector> selectors;
    selectors_of(parsed, at.first, selectors);
    const u32 level = here_alone ? dimension_ : source.dimension;
    // Who may do no more than anybody has no dimension stand still for it, or everybody could (dimensions.md: "a dimension that
    // falls behind falls behind alone"): whom a name means is what the list of who is online says, and who is elsewhere is told
    // by mail (Commands::msg).
    const bool waits = source.level >= cmd::kGamemasters;
    u32 ask = 0;
    for (LineSelector& s : selectors)
        if (LIKELY(waits))
            ask |= asks(*s.sel, source, s.players_only, s.listed);
        else
            s.listed = true, s.about = false;
    DeedThere deed;
    deed.at = at;
    std::vector<cmd::NamedList> named;
    u32 acting = bit(level);
    if (UNLIKELY(ask != 0 || ((level != dimension_ || !waits) && !selectors.empty()))) {
        name_everywhere(at, selectors, ask, named);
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
    const auto not_there = [&] {
        command_failure(source, Text::literal("That dimension does not tick: no command is run there"));
        return Outcome{};
    };
    const auto done_in = [&](u32 d) {
        bool there = true;
        if (LIKELY(d == dimension_)) {
            const Saying list(*this, deed.said);
            act(parsed, selectors, deed);
        } else {
            there = have(d, &do_there, deed);
        }
        if (UNLIKELY(!deed.said.empty())) say_all(deed.said);
        return there;
    };
    // What the line takes from somewhere for everybody it is given to is found once, where its level is: what is wrong with it is
    // said once, and what a modifier draws is drawn once.
    StacksThere stacks;
    if (UNLIKELY(acting != bit(level)) && brings_stacks(parsed, at.first)) {
        stacks.at = at;
        stacks.named = &named;
        if (!have(level, &stacks_there, stacks)) return not_there();
        say_all(stacks.said);
        if (!stacks.found) return {};
        deed.stacks = &stacks.stacks;
    }
    if (LIKELY(std::has_single_bit(acting))) {
        if (!done_in(static_cast<u32>(std::countr_zero(acting)))) return not_there();
        if (LIKELY(!deed.away)) return deed.came;
        if (!deed.named && !selectors.empty()) {
            name_everywhere(at, selectors, ask, named);
            deed.named = &named;
        }
        deed.away = false;
        return done_in(entity::handle_dimension(source.entity)) ? deed.came : not_there();
    }
    std::vector<cmd::Part> parts;
    parts.reserve(kDimensionCount);
    Outcome all;
    for (u32 d = 0; d < kDimensionCount; ++d) {
        if (!(acting & bit(d))) continue;
        deed.part = &parts.emplace_back();
        deed.came = {};
        done_in(d);  // (it was there a moment ago, to say whom the line names)
        if (deed.came.success) all.success = true, all.result = java_add(all.result, deed.came.result);
    }
    return say_parts(source, parts, all);
}

// What a handler is given: the nodes of the line, whom its selectors name, and what the line brings.
cmd::Invocation Game::invocation(const cmd::Parsed& parsed, const std::vector<LineSelector>& selectors, const DeedThere& deed) {
    cmd::Invocation in{*this, *deed.at.source, parsed.user, deed.at.line, {}, false, false, {}};
    in.steps.reserve(parsed.steps.size() - deed.at.first);
    for (usize i = deed.at.first; i < parsed.steps.size(); ++i) {
        const cmd::Parsed::Step& s = parsed.steps[i];
        in.steps.push_back({std::string(commands_.node_name(s.node)), s.has_value ? &s.value : nullptr});
    }
    if (deed.named && deed.named->size() == selectors.size())
        for (usize i = 0; i < selectors.size(); ++i) in.lists.push_back({selectors[i].sel, &(*deed.named)[i]});
    in.part = deed.part;
    in.stacks = deed.stacks;
    return in;
}

// The handler, here: on those of whom the command is about that are.
void Game::act(cmd::Parsed& parsed, const std::vector<LineSelector>& selectors, DeedThere& deed) {
    cmd::Invocation in = invocation(parsed, selectors, deed);
    const entity::Handle was = std::exchange(running_as_, deed.at.source->entity);
    const i32 result = parsed.run(in);
    running_as_ = was;
    deed.away = in.away && !in.failed;
    if (!in.failed && !in.away) deed.came = {true, result};
}
void Game::do_there(Game& g, DeedThere& deed) {
    const LineRead read(g, deed.at);
    std::vector<LineSelector> selectors;
    g.selectors_of(read.line->parsed, deed.at.first, selectors);
    const Saying list(g, deed.said);
    g.act(read.line->parsed, selectors, deed);
}
void Game::stacks_there(Game& g, StacksThere& ask) {
    const LineRead read(g, ask.at);
    std::vector<LineSelector> selectors;
    g.selectors_of(read.line->parsed, ask.at.first, selectors);
    const Saying list(g, ask.said);
    DeedThere deed;
    deed.at = ask.at;
    deed.named = ask.named;
    cmd::Invocation in = g.invocation(read.line->parsed, selectors, deed);
    ask.found = g.line_stacks(in, ask.stacks);
}

// What several games did of one line, said as one: of one by its name - as the game that has it wrote it -, of more by their
// number; of none, the command's failure where it has one. What is wrong with the line itself is said once, and so is what each
// of them says in the same words.
Outcome Game::say_parts(const cmd::Source& source, std::vector<cmd::Part>& parts, Outcome came) {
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
    cmd::Part *first = nullptr, *one = nullptr, *fault = nullptr;
    for (cmd::Part& p : parts) {
        if (p.has_fault && !fault) fault = &p;
        if (!p.counted) continue;
        if (!first) first = &p;
        if (p.count == 1 && !one) one = &p;
        count += p.count;
        amount = java_add(amount, p.amount);
    }
    if (first && count == 0 && !fault && (first->has_failed || (amount == 0 && first->has_none))) {
        command_failure(source, amount == 0 && first->has_none ? first->none : first->failed);
        return {};
    }
    if (first && (count != 0 || !fault))
        command_success(source, count == 1 ? one->single : first->multiple.fill(static_cast<i32>(count), amount), true);
    if (fault) command_failure(source, fault->fault);
    return fault && first && count == 0 ? Outcome{} : came;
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
            g.command_chat(said.source, {said.sender, std::move(said.content), said.decorated, std::move(said.text)},
                           said.chat_type, said.name, said.has_target ? &said.target : nullptr);
            break;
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
        if (Gate::still_may(*this, held)) run_line(held.source, held.line, true);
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
    const auto last = [&](const cmd::Source& source, std::string_view line) {
        if (line.starts_with('/')) line.remove_prefix(1);
        cmd::Parsed parsed;
        cmd::Source now;
        usize first = 0;
        if (!read_line(source, line, parsed, now, first, false)) return not_done(source, line);
        if (first < parsed.steps.size() && commands_.node_name(parsed.steps[first].node) == "stop") return;
        if (Gate::in_turn(*this, parsed, first))
            run_line(source, line);
        else
            not_done(source, line);
    };
    std::vector<cmd::ConsoleLine> lines;
    lines.swap(console_lines_);
    for (const cmd::ConsoleLine& line : lines) last(console_source(line), line.line);

    std::vector<Held> held;
    held.swap(held_);
    for (Held& h : held) {
        if (!Gate::still_may(*this, h)) continue;
        cmd::Parsed parsed;
        cmd::Source now;
        usize first = 0;
        if (read_line(h.source, h.line, parsed, now, first, false) && !Gate::stranger(*this, parsed, first).empty())
            not_done(h.source, h.line);
        else
            run_line(h.source, h.line, true);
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
