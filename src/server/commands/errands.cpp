// SPDX-License-Identifier: GPL-3.0-or-later
// A command line that is run for more than this game: the game's side of server/commands/errand.hpp, which says what an
// Errand is and which way each kind goes. docs/conventions/dimensions.md, "Commands".
//
// What is vanilla's here and whose: EntitySelector.findEntities / findPlayers over every level - Game::asks (which
// games can have somebody the selector names), name_here (who it names in this one) and choose (the lists of all,
// in the order of vanilla's levels or of the list of who is online, then sortAndLimit); CommandSourceStack's
// sendSuccess, sendFailure and sendSystemMessage for a source that is elsewhere - relay; and the one sentence a
// command says of all it did - put_off, say_report.
//
// A line is held, and its answer comes a loop or two later, only when somebody it names may be elsewhere: a
// selector that looks around a place, a name of somebody who is here, `@a` while every player is here and `@e`
// while the other dimensions hold nothing are this game's alone, in the tick they are typed.
#include <algorithm>
#include <bit>
#include <unordered_set>

#include "base/log.hpp"
#include "server/commands/access.hpp"
#include "server/commands/errand.hpp"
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

constexpr u64 kErrandWaitsMs = 5000;  // an answer that has not come by then is none (a game that stopped)

constexpr u32 bit(u32 dimension) { return 1u << dimension; }

}  // namespace

// ---------------------------------------------------------------------------- the line's selectors

// The selectors of a line in the order they stand in it, a message's own among them - the same count in every
// game, which is what an Errand's lists go by. Whom a command is about and whom it only reads is its argument's
// name: a teleport's destination, what somebody is turned to, who dealt a `/damage`, whom a spectator watches, who the
// players of a bar are, whose stacks `/item` takes a copy of, whose tags are listed, whom `/spreadplayers` finds places for (it
// sends them there itself), whom a `/particle` is shown to that is near enough.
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
                                  name == "vehicle" || name == "computeTarget" || (root == "spectate" && name == "target") ||
                                  root == "bossbar" || ((root == "item" || root == "data") && name == "source") ||
                                  root == "spreadplayers" || lists_tags || (root == "loot" && name == "target") ||
                                  root == "particle";
                out.push_back({&s.value.selector, s.value.type == cmd::Type::kPlayer || s.value.type == cmd::Type::kPlayers,
                               s.value.type == cmd::Type::kEntity || s.value.type == cmd::Type::kPlayer, !read,
                               root == "bossbar"});
                out.back().tags = lists_tags;
                out.back().tag = root == "data" && name == "source";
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
            // ...and those a text shows (Game::Scores::resolve) - or whose data it does: that comes with who they are.
            case cmd::Type::kComponent:
                for (cmd::MessagePart& part : s.value.parts) {
                    out.push_back({&part.selector, false, false, false, !part.tag});
                    out.back().tag = part.tag;
                }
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
        return t.kind == Test::kTag || t.kind == Test::kNbt || t.kind == Test::kAlive || t.kind == Test::kAdvancements ||
               t.kind == Test::kPredicate;
    });
}

// The dimensions - a bit each, never this one's - in which the selector may name somebody: those are asked.
// None: whom it names is here, or nowhere - or, of a `listed` one, on the list of who is online. So a line about the scores of
// players waits for nobody, and is done before the one that was typed behind it, as in vanilla.
u32 Game::asks(const cmd::Selector& sel, const cmd::Source& now, bool players_only, bool listed) {
    u32 others = 0;  // (a game that stands is not asked: it would not answer)
    for (u32 d = 0; d < kDimensionCount; ++d)
        if (d != dimension_ && !game_stands(d)) others |= bit(d);
    if (others == 0) return 0;
    // "@s": the source's own entity, where that is.
    if (sel.current_entity && listed && now.player != cmd::kNone && roster_says(sel)) return 0;
    if (sel.current_entity) return remote(now) && (now.player != cmd::kNone || now.cart) ? bit(now.home) & others : 0;
    // "if (isWorldLimited()) addEntities(result, sender.getLevel(), ...)": the source's level alone - which is
    // another game's only for the command that is run here for another dimension (`execute in ... run tp`).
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

// Whom the selector names in this game, in this game's order - sorted and cut as if there were no other
// (which loses nobody the whole list would keep), but for a random order, of which every one is needed, and where scores are
// asked for, which may be others by the time the lists are one (run_found).
void Game::name_here(const cmd::Selector& sel, const cmd::Source& now, bool players_only, cmd::NamedList& out) {
    std::vector<u32> slots;
    select(sel, now, players_only, slots, sel.order == cmd::Selector::kRandom || !sel.scores.empty());
    out.all.clear();
    out.all.reserve(slots.size());
    for (const u32 slot : slots) out.all.push_back(named(ents_.by_slot(slot)));
}

// ...for another game, and of whom the line reads the data (`/data ... from entity`) what they save as, and of whom it takes
// stacks what lies in their slots now; nothing at all, not even how many they
// are, of those that are more than one errand brings. (Those of who runs the line - a source's `this` - are not asked for here:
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

// The line is one that brings stacks, or tags, from somewhere (`/item ... from`, `/loot`, `/data modify ... from`): what a game
// that has no part in that is told.
bool Game::brings_stacks(const cmd::Parsed& parsed, usize first) const {
    if (first >= parsed.steps.size()) return false;
    const std::string_view root = commands_.node_name(parsed.steps[first].node);
    if (root == "loot") return true;  // (what the table gives: drawn once)
    if (root != "item" && root != "data") return false;
    for (usize i = first; i < parsed.steps.size(); ++i) {
        const std::string_view name = commands_.node_name(parsed.steps[i].node);
        // (What is computed is computed once, and where the line is run: of its level, by who runs it.)
        if (parsed.steps[i].has_value && (name == "source" || name == "provider")) return true;
    }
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
    if (sel.current_entity && !(remote(now) && now.player != cmd::kNone)) return;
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

// ---------------------------------------------------------------------------- running a line

// An errand to the hub, which hands it on. Its source travels with it and says, from here on, which game it is
// of and who it is (cmd::Source::home): that is known where it is at hand, once.
void Game::send_errand(std::unique_ptr<Errand> e, const cmd::Source& source) {
    e->from = static_cast<u8>(dimension_);
    e->source = source;
    if (e->source.home == cmd::Source::kHere) {
        e->source.home = static_cast<u8>(dimension_);
        if (const u32 pi = player_of(source); pi != kNone) {
            e->source.uuid = players_[pi].uuid;
            base::ByteBuf shown;
            display_name(pi).encode(shown);
            e->source.shown.assign(shown.data, shown.data + shown.len);
        } else if (const u32 cart = source.cart ? entity_of(source) : kNone; cart != kNone) {
            base::ByteBuf shown;
            display_name(cart).encode(shown);
            e->source.shown.assign(shown.data, shown.data + shown.len);
            e->source.uuid = ents_.uuid[cart];
        }
    }
    // Who is only asked whom it has tells the source nothing: its answer does not wait for a game that is slow to read this.
    if (e->kind == Errand::kFind) e->source.listener.reset();
    box_.send(kHub, MailKind::kErrand, {}, std::move(e));
}

// Commands.performCommand. A line is this game's to run unless its level is another's (`execute in`: the line
// goes there, kRun) - and it is held when whom it names may be elsewhere (kFind), until the others have said.
// `share`: it was neither typed nor sent here to be run whole - whom its selectors name is known (run_found, kAct).
bool Game::run_line(const cmd::Source& source, std::string_view line, const Share* share, bool asked) {
    const Tables::Line pays(*this, &source);
    cmd::Parsed parsed;
    cmd::Source now;
    usize first = 0;
    if (!read_line(source, line, parsed, now, first, share == nullptr)) return false;
    std::vector<LineSelector> selectors;
    selectors_of(parsed, first, selectors);
    if (share) return run_parsed(source, now, line, parsed, first, selectors, share);
    // (`/teleport` is run where it is typed whatever its level: it sends its targets there itself - teleport_across.)
    if (now.dimension != dimension_ && !reaches_across(parsed.run)) {
        if (game_stands(now.dimension)) {
            command_failure(source, Text::literal("That dimension does not tick: no command is run there"));
            return false;
        }
        auto e = std::make_unique<Errand>();
        e->kind = Errand::kRun;
        e->to = now.dimension;
        e->line = line;
        send_errand(std::move(e), source);
        return false;  // (what it does is another game's to know: a command block counts no success)
    }
    const bool in_turn = Gate::in_turn(*this, parsed, first);
    Uuid who{}, address{};
    if (UNLIKELY(in_turn) && source.player != cmd::kNone) {
        const u32 pi = player_of(source);
        who = pi != kNone ? players_[pi].uuid : source.uuid;
        const Roster::Row* row = pi != kNone ? nullptr : others_.who(who);
        address = pi != kNone ? players_[pi].address : row ? row->address : Uuid{};
    }
    if (UNLIKELY(in_turn) && !asked) {
        const bool behind = std::any_of(held_.begin(), held_.end(), [](const Held& h) { return h.in_turn; });
        const std::string_view stranger = Gate::stranger(*this, parsed, first);
        if (behind || !stranger.empty()) {
            if (Gate::too_many(*this, who)) {
                command_failure(source,
                                Text::literal("Too many lines wait for Mojang to say who somebody is: this one is not done"));
                return false;
            }
            Held held;
            held.id = ++errand_ids_;
            held.source = source;
            held.line = line;
            held.in_turn = true;
            held.who = who, held.address = address;
            if (!stranger.empty()) {
                held.asked = stranger;
                // (One question for one name, however many lines wait for it.)
                const auto same =
                    std::find_if(held_.begin(), held_.end(), [&](const Held& h) { return same_name(h.asked, stranger); });
                held.question = same != held_.end() ? same->question : shared_.names().ask(stranger);
            }
            held_.push_back(std::move(held));
            return false;
        }
    }
    u32 ask = 0;
    for (const LineSelector& s : selectors) ask |= asks(*s.sel, now, s.players_only, s.listed);
    if (ask == 0) return run_parsed(source, now, line, parsed, first, selectors, nullptr);
    // (A line that is run in its turn is the first of those, and stays ahead of them.)
    Held& held = in_turn ? *held_.emplace(held_.begin()) : held_.emplace_back();
    held.id = ++errand_ids_;
    held.source = source;
    held.line = line;
    held.in_turn = in_turn;
    held.who = who, held.address = address;
    held.sent = true;
    held.waits = ask;
    held.since_ms = tick_ms_;
    // Who has the scores it asks for is who has them now: `/give @a[scores={coins=10..}] ...`, and the line behind it that takes
    // the coins, which waits for nobody. (A line about scores is asked again as it is run, behind those that wait ahead of it.)
    held.scored.resize(selectors.size());
    for (usize i = 0; i < selectors.size(); ++i)
        if (UNLIKELY(!selectors[i].sel->scores.empty()) && !selectors[i].listed)
            held.scored[i] = Scores::who_has(*this, *selectors[i].sel);
    for (u32 d = 0; d < kDimensionCount; ++d) {
        if (!(ask & bit(d))) continue;
        auto e = std::make_unique<Errand>();
        e->kind = Errand::kFind;
        e->to = static_cast<u8>(d);
        e->id = held.id;
        e->line = line;
        e->scored = held.scored;
        send_errand(std::move(e), source);
    }
    return false;
}

// What a handler is given: the nodes of the line, and - with a share - whom its selectors name, and who speaks.
cmd::Invocation Game::invocation(const cmd::Source& now, std::string_view line, const cmd::Parsed& parsed, usize first,
                                 const std::vector<LineSelector>& selectors, const Share* share) {
    cmd::Invocation in{*this, now, parsed.user, line, {}, false, false, {}};
    in.steps.reserve(parsed.steps.size() - first);
    for (usize i = first; i < parsed.steps.size(); ++i) {
        const cmd::Parsed::Step& s = parsed.steps[i];
        in.steps.push_back({std::string(commands_.node_name(s.node)), s.has_value ? &s.value : nullptr});
    }
    if (share && share->named && share->named->size() == selectors.size()) {
        for (usize i = 0; i < selectors.size(); ++i) in.lists.push_back({selectors[i].sel, &(*share->named)[i]});
        in.share = share->share;
        in.voice = share->voice, in.counts = share->counts;
        in.errand_from = share->from, in.errand_id = share->id;
        in.stacks = share->stacks;
    }
    return in;
}

// The handler, here. With a share: on those of its targets that are here, and what it counts goes to the voice
// or waits with it.
bool Game::run_parsed(const cmd::Source& source, const cmd::Source& now, std::string_view line, cmd::Parsed& parsed, usize first,
                      const std::vector<LineSelector>& selectors, const Share* share) {
    cmd::Invocation in = invocation(now, line, parsed, first, selectors, share);
    parsed.run(in);
    if (in.share == cmd::Invocation::kQuiet && !in.reported) {  // (the voice waits for a count from every game)
        auto e = std::make_unique<Errand>();
        e->kind = Errand::kActed;
        e->to = in.voice;
        e->asker = in.errand_from;
        e->id = in.errand_id;
        send_errand(std::move(e), {});
    }
    // The command is about its source, which is of another game (`execute in the_nether run kill`): nothing was
    // done here, and the line is run there, whole - with whom its selectors name, as this game found them.
    if (in.away && !in.failed && remote(source) && in.share == cmd::Invocation::kWhole) {
        auto e = std::make_unique<Errand>();
        e->kind = Errand::kAct;
        e->to = source.home;
        e->asker = static_cast<u8>(dimension_);
        e->voice = source.home;
        e->line = line;
        if (share && share->named) {
            e->named = *share->named;
        } else {
            e->named.resize(selectors.size());
            for (usize i = 0; i < selectors.size(); ++i) {
                name_here(*selectors[i].sel, now, selectors[i].players_only, e->named[i]);
                choose(*selectors[i].sel, now, selectors[i].players_only, e->named[i]);
            }
        }
        send_errand(std::move(e), source);
    }
    return !in.failed;
}

// Every game that was asked has said whom the line's selectors name there: the lists are made one, and the
// handler is run where those it is about are - here, if they all are (or there is nobody: it says so); else in
// each such game, and one of them says what was done.
void Game::run_found(Held& held) {
    const Tables::Line pays(*this, &held.source);
    cmd::Parsed parsed;
    cmd::Source now;
    usize first = 0;
    if (!read_line(held.source, held.line, parsed, now, first, true)) return;
    std::vector<LineSelector> selectors;
    selectors_of(parsed, first, selectors);
    std::vector<cmd::NamedList> named(selectors.size());
    u32 acting = 0;
    bool here = false;
    for (usize i = 0; i < selectors.size(); ++i) {
        const LineSelector& s = selectors[i];
        if (i < held.scored.size()) s.sel->scored = held.scored[i];
        cmd::NamedList mine;
        name_here(*s.sel, now, s.players_only, mine);
        for (u32 d = 0; d < kDimensionCount; ++d) {
            std::vector<cmd::Named>* from = d == dimension_            ? &mine.all
                                            : i < held.found[d].size() ? &held.found[d][i].all
                                                                       : nullptr;
            if (!from) continue;
            for (cmd::Named& n : *from) named[i].all.push_back(std::move(n));
        }
        if (s.listed) name_listed(*s.sel, now, named[i]);
        // What a game said of their scores was so when it was asked: a line ahead of this one may have written them since.
        if (UNLIKELY(!s.sel->scores.empty()) && !s.sel->scored && !named[i].all.empty()) {
            std::vector<std::string> who;
            for (const cmd::Named& n : named[i].all) who.push_back(n.player ? n.name : text::uuid_string(n.uuid));
            std::vector<bool> fits;
            Scores::scored(*this, *s.sel, who, fits);
            usize at = 0;
            std::erase_if(named[i].all, [&](const cmd::Named&) { return !fits[at++]; });
        }
        choose(*s.sel, now, s.players_only, named[i]);
        // (EntityArgument.getEntity: more than one is an error, which is said once - here.)
        if (s.single && named[i].all.size() > 1) here = true;
        if (s.about)
            for (const cmd::Named& n : named[i].all) acting |= bit(n.game);
    }
    Share share{&named, cmd::Invocation::kWhole, static_cast<u8>(dimension_), 0, static_cast<u8>(dimension_), held.id};
    if (here || (acting & ~bit(dimension_)) == 0) {
        run_parsed(held.source, now, held.line, parsed, first, selectors, &share);
        return;
    }
    // What the line brings is found once, here - what it takes it from is in this game or was asked of the others - and what is
    // wrong with that is said once.
    std::vector<u8> stacks;
    if (brings_stacks(parsed, first)) {
        cmd::Invocation in = invocation(now, held.line, parsed, first, selectors, &share);
        if (!line_stacks(in, stacks)) return;
        share.stacks = &stacks;
        for (cmd::NamedList& list : named)  // (they are in those)
            for (cmd::Named& n : list.all) n.stacks = {};
    }
    const u32 games = static_cast<u32>(std::popcount(acting));
    const u8 voice = static_cast<u8>(acting & bit(dimension_) ? dimension_ : static_cast<u32>(std::countr_zero(acting)));
    for (u32 d = 0; d < kDimensionCount; ++d) {
        if (d == dimension_ || !(acting & bit(d))) continue;
        auto e = std::make_unique<Errand>();
        e->kind = Errand::kAct;
        e->to = static_cast<u8>(d);
        e->asker = static_cast<u8>(dimension_);
        e->id = held.id;
        e->line = held.line;
        e->named = named;
        e->stacks = stacks;
        e->voice = voice;
        e->counts = d == voice ? static_cast<u8>(games - 1) : 0;
        send_errand(std::move(e), held.source);
    }
    if (acting & bit(dimension_)) {
        if (games > 1) share.share = cmd::Invocation::kVoice, share.counts = static_cast<u8>(games - 1);
        run_parsed(held.source, now, held.line, parsed, first, selectors, &share);
    }
}

// A held line has what it waited for.
void Game::carry_on(Held held) {
    if (held.in_turn && !Gate::still_may(*this, held)) return;
    if (held.sent)
        run_found(held);
    else
        run_line(held.source, held.line, nullptr, true);
}

void Game::not_done(const cmd::Source& source, std::string_view line) {
    LOG_WARN("the server stops, and this is not done: /%.*s", static_cast<int>(line.size()), line.data());
    if (source.player != cmd::kNone || source.listener)
        command_failure(source, Text::literal("The server stops, and this is not done: /" + std::string(line)));
}

// Vanilla has done every line that was typed before `/stop` when it reads that: it stands still for Mojang, and has one thread.
// Here one may be held, or be in this game's mail. A line about who may come in is done all the same - a ban that is lost is
// somebody let in -, if whom it names is known by now: nobody answers any more. The log has every other by its whole line.
void Game::run_last_lines() {
    const auto last = [&](const cmd::Source& source, std::string_view line) {
        if (line.starts_with('/')) line.remove_prefix(1);
        cmd::Parsed parsed;
        cmd::Source now;
        usize first = 0;
        if (!read_line(source, line, parsed, now, first, false)) return not_done(source, line);
        if (first < parsed.steps.size() && commands_.node_name(parsed.steps[first].node) == "stop") return;
        if (now.dimension == dimension_ && Gate::in_turn(*this, parsed, first))
            run_line(source, line, nullptr);
        else
            not_done(source, line);
    };
    std::vector<std::unique_ptr<Errand>> errands;
    errands.swap(errands_in_);
    for (std::unique_ptr<Errand>& e : errands) {
        if (e->kind == Errand::kRun)
            last(e->source, e->line);
        else
            errands_in_.push_back(std::move(e));
    }
    for (const auto& [source, line] : Packs::take_lines(*this)) last(source, line);  // (typed ahead of those of this loop)
    std::vector<cmd::ConsoleLine> lines;
    lines.swap(console_lines_);
    for (const cmd::ConsoleLine& line : lines) last(console_source(line), line.line);

    std::vector<Held> held;
    held.swap(held_);
    for (Held& h : held) {
        if (!h.in_turn) {
            not_done(h.source, h.line);
            continue;
        }
        if (!Gate::still_may(*this, h)) continue;
        cmd::Parsed parsed;
        cmd::Source now;
        usize first = 0;
        if (read_line(h.source, h.line, parsed, now, first, false) && !Gate::stranger(*this, parsed, first).empty())
            not_done(h.source, h.line);
        else
            run_found(h);  // (whom a selector names: those that are here, and whom the list of who is online tells of)
    }
    say_too_late();
    // What was done here of a line that others did too is said as far as they have told of it.
    std::vector<Report> reports;
    reports.swap(reports_);
    for (Report& r : reports) say_report(r);
}

// This game has done its last line. What another answers one of its sources is said still, and whoever sends one more is told
// that it is not done: an answer of nothing is what a line gets that was. (A line for another game the hub hands on no more:
// Hub::read_mail.)
void Game::say_too_late() {
    if (errands_in_.empty() && console_lines_.empty()) return;
    std::vector<std::unique_ptr<Errand>> errands;
    errands.swap(errands_in_);
    for (const std::unique_ptr<Errand>& e : errands) {
        if (e->kind == Errand::kSay || e->kind == Errand::kActed)
            on_errand(*e);
        else if (e->kind == Errand::kAct && e->voice == dimension_)
            not_done(e->source, e->line);
    }
    std::vector<cmd::ConsoleLine> lines;
    lines.swap(console_lines_);
    for (const cmd::ConsoleLine& l : lines) {
        std::string_view line = l.line;
        if (line.starts_with('/')) line.remove_prefix(1);
        if (line != "stop") not_done(console_source(l), line);
    }
    box_.flush();
}

// ---------------------------------------------------------------------------- what comes by mail

void Game::on_errand(Errand& e) {
    switch (e.kind) {
        case Errand::kRun: run_line(e.source, e.line, nullptr); break;
        case Errand::kFind: {
            auto found = std::make_unique<Errand>();
            found->kind = Errand::kFound;
            found->to = e.from;
            found->id = e.id;
            cmd::Parsed parsed;
            cmd::Source now;
            usize first = 0;
            if (read_line(e.source, e.line, parsed, now, first, false)) {
                const Tables::Line pays(*this, &e.source);
                std::vector<LineSelector> selectors;
                selectors_of(parsed, first, selectors);
                found->named.resize(selectors.size());
                for (usize i = 0; i < selectors.size(); ++i) {
                    if (i < e.scored.size()) selectors[i].sel->scored = e.scored[i];
                    name_here(selectors[i], now, found->named[i]);
                    if (selectors[i].listed) named_for_another(found->named[i]);
                }
            }
            send_errand(std::move(found), {});
            break;
        }
        case Errand::kFound:
            for (usize i = 0; i < held_.size(); ++i) {
                if (held_[i].id != e.id || e.from >= kDimensionCount) continue;
                held_[i].found[e.from] = std::move(e.named);
                held_[i].waits &= ~bit(e.from);
                if (held_[i].waits == 0) {
                    Held held = std::move(held_[i]);
                    held_.erase(held_.begin() + static_cast<std::ptrdiff_t>(i));
                    carry_on(std::move(held));
                }
                break;
            }
            break;
        case Errand::kAct: {
            const Share share{&e.named,
                              e.voice != dimension_ ? cmd::Invocation::kQuiet
                              : e.counts            ? cmd::Invocation::kVoice
                                                    : cmd::Invocation::kWhole,
                              e.voice,
                              e.counts,
                              e.asker,
                              e.id,
                              e.stacks.empty() ? nullptr : &e.stacks};
            run_line(e.source, e.line, &share);
            break;
        }
        case Errand::kActed:
            for (usize i = 0; i < reports_.size(); ++i) {
                Report& r = reports_[i];
                if (r.from != e.asker || r.id != e.id) continue;
                r.count += e.count;
                r.amount += static_cast<u32>(e.amount);
                if (e.count == 1 && r.one.empty()) r.one = std::move(e.single);
                if (r.waits > 0 && --r.waits == 0) {
                    Report report = std::move(r);
                    reports_.erase(reports_.begin() + static_cast<std::ptrdiff_t>(i));
                    say_report(report);
                }
                break;
            }
            break;
        case Errand::kSay: {
            if (remote(e.source)) break;  // (handed on once: its source is this game's or nobody's)
            if (e.how == Errand::kChat) {
                const u32 pi = player_of(e.source);
                if (pi == kNone) break;  // (it has left since)
                ChatMessage m;
                m.sender = e.sender;
                m.proof = std::move(e.proof);
                m.content = std::move(e.line);
                m.decorated = e.decorated;
                if (m.decorated) m.shown = Text::encoded(e.text);
                const Text target = Text::encoded(e.target);
                send_chat(pi, m, e.chat_type, Text::encoded(e.name), e.target.empty() ? nullptr : &target);
                break;
            }
            // (Its player has come here since the line was typed: Assorted::found_again.)
            if (e.source.player != cmd::kNone && e.source.uuid != Uuid{} && player_of(e.source) == kNone)
                if (const u32 row = ents_.find(e.source.uuid); row < players_.size())
                    e.source.player = row, e.source.entity = ents_.handle(row);
            const Text message = Text::encoded(e.text);
            if (e.how == Errand::kSuccess)
                command_success(e.source, message, e.broadcast);
            else if (e.how == Errand::kFailure)
                command_failure(e.source, message);
            else
                command_message(e.source, message);
            break;
        }
        default: break;
    }
}

// Another game was told of these for a line that writes what is kept of somebody by their UUID - a score, a team - and writes it
// a loop or two later: one that dies meanwhile, and has been struck off (Scores::gone), would have it for ever. So who is no
// player is remembered for as long as such a line may wait, and whoever went is struck off again behind it. (Nobody is in here on
// a server that has no such line: a test a loop, and one for each that goes.)
void Game::named_for_another(const cmd::NamedList& list) {
    for (const cmd::Named& n : list.all)
        if (!n.player) named_away_[n.uuid].until_ms = tick_ms_ + 2 * kErrandWaitsMs;
}
void Game::named_is_gone(const Uuid& who) {
    if (const auto at = named_away_.find(who); at != named_away_.end()) at->second.gone = true;
}
void Game::strike_named() {
    if (tick_ms_ < strikes_at_ms_) return;
    strikes_at_ms_ = tick_ms_ + 250;
    std::vector<std::string> names;
    std::erase_if(named_away_, [&](const auto& one) {
        if (one.second.gone && ents_.find(one.first) == kNone) names.push_back(text::uuid_string(one.first));
        return tick_ms_ > one.second.until_ms;
    });
    if (names.empty() || !shared_.scoreboard().knows_uuids()) return;
    Scoreboard::Held held(scoreboard());
    for (const std::string& name : names) held.entity_gone(name);
}

// The loop's errands, where the console's lines are run - and what has waited too long for a game that does not
// answer goes on without it.
void Game::run_errands() {
    if (UNLIKELY(!errands_in_.empty())) {
        std::vector<std::unique_ptr<Errand>> errands;
        errands.swap(errands_in_);
        for (const std::unique_ptr<Errand>& e : errands) on_errand(*e);
    }
    if (UNLIKELY(!named_away_.empty())) strike_named();
    if (LIKELY(held_.empty() && reports_.empty())) return;
    bool turn = true;  // no line about who may come in waits ahead of this one
    for (usize i = 0; i < held_.size();) {
        Held& h = held_[i];
        for (u32 d = 0; d < kDimensionCount; ++d)
            if ((h.waits & bit(d)) && (game_stands(d) || tick_ms_ - h.since_ms > kErrandWaitsMs)) h.waits &= ~bit(d);
        // (Mojang's answer has a time of its own, ten seconds from when it is asked - behind what others ask: Gate::too_many.)
        if (h.waits != 0 || (h.in_turn && !(turn && (h.question == 0 || shared_.names().answered(h.question))))) {
            turn &= !h.in_turn;
            ++i;
            continue;
        }
        Held held = std::move(h);
        held_.erase(held_.begin() + static_cast<std::ptrdiff_t>(i));
        const bool in_turn = held.in_turn;
        carry_on(std::move(held));
        if (in_turn) i = 0, turn = true;  // (it may ask the other games now, and is the first of them again)
    }
    for (usize i = 0; i < reports_.size();) {
        if (tick_ms_ - reports_[i].since_ms <= kErrandWaitsMs) {
            ++i;
            continue;
        }
        Report report = std::move(reports_[i]);
        reports_.erase(reports_.begin() + static_cast<std::ptrdiff_t>(i));
        say_report(report);
    }
}

// ---------------------------------------------------------------------------- what a command answers

// CommandSourceStack.sendSuccess / sendFailure / sendSystemMessage for a source of another game: that game
// carries it out - its player is told, its operators read it, its command block keeps it.
void Game::relay(const cmd::Source& source, u8 how, const Text& message, bool broadcast) {
    auto e = std::make_unique<Errand>();
    e->kind = Errand::kSay;
    e->to = source.home;
    e->how = how;
    e->broadcast = broadcast;
    base::ByteBuf buf;
    message.encode(buf);
    e->text.assign(buf.data, buf.data + buf.len);
    send_errand(std::move(e), source);
}

// CommandSourceStack.sendChatMessage for a source of another game: its player is sent the message there.
void Game::relay_chat(const cmd::Source& source, const ChatMessage& m, u32 chat_type, const Text& name, const Text* target) {
    auto e = std::make_unique<Errand>();
    e->kind = Errand::kSay;
    e->to = source.home;
    e->how = Errand::kChat;
    e->sender = m.sender;
    e->proof = m.proof;
    e->line = m.content;
    e->decorated = m.decorated;
    e->chat_type = chat_type;
    base::ByteBuf buf;
    if (m.decorated) {
        m.shown.encode(buf);
        e->text.assign(buf.data, buf.data + buf.len);
    }
    buf.clear();
    name.encode(buf);
    e->name.assign(buf.data, buf.data + buf.len);
    if (target) {
        buf.clear();
        target->encode(buf);
        e->target.assign(buf.data, buf.data + buf.len);
    }
    send_errand(std::move(e), source);
}

// What a handler counted (Commands::feedback), in a run that is one of several: told to the voice, or - the
// voice's own - kept until the others' counts are in.
void Game::put_off(cmd::Invocation& in, u32 count, Text single, Text multiple, const Text* failed, i32 amount, const Text* none) {
    in.reported = true;
    if (in.share == cmd::Invocation::kQuiet) {
        auto e = std::make_unique<Errand>();
        e->kind = Errand::kActed;
        e->to = in.voice;
        e->asker = in.errand_from;
        e->id = in.errand_id;
        e->count = count;
        e->amount = amount;
        if (count == 1) {
            base::ByteBuf buf;
            single.encode(buf);
            e->single.assign(buf.data, buf.data + buf.len);
        }
        send_errand(std::move(e), {});
        return;
    }
    Report& r = reports_.emplace_back();
    r.from = in.errand_from;
    r.id = in.errand_id;
    r.source = in.source;
    r.count = r.own = count;
    r.amount = static_cast<u32>(amount);  // (summed as Java's int adds: it wraps)
    r.waits = in.counts;
    r.since_ms = tick_ms_;
    r.single = std::move(single);
    r.multiple = std::move(multiple);
    if (failed) r.has_failed = true, r.failed = *failed;
    if (none) r.has_none = true, r.none = *none;
}

// One sentence of all the games did: of one by its name - as the game that has it wrote it - of more by their
// number; of none, the command's failure where it has one.
void Game::say_report(Report& r) {
    if (r.count == 0 && r.amount == 0 && r.has_none)
        command_failure(r.source, r.none);
    else if (r.count == 0 && r.has_failed)
        command_failure(r.source, r.failed);
    else if (r.count == 1)
        command_success(r.source, r.own == 1 ? r.single : Text::encoded(r.one), true);
    else
        command_success(r.source, r.multiple.fill(static_cast<i32>(r.count), static_cast<i32>(r.amount)), true);
}

}  // namespace server
