// SPDX-License-Identifier: GPL-3.0-or-later
// By class and method (26.3): ServerWaypointManager (its callers: ServerLevel.EntityCallbacks, Entity.setPosRaw,
// ServerChunkCache.move, LivingEntity and ServerPlayer.onAttributeUpdated, LivingEntity.onRemoval, ServerScoreboard,
// MinecraftServer.onGameRuleChanged), Waypoint.Icon.
#include "server/locator.hpp"

#include <bit>

#include "proto/identifier.hpp"
#include "server/save/tag_values.hpp"

namespace server {

namespace attr = entity::attr;
using entity::WaypointIcon;

namespace {

constexpr u8 kTransmits = 1, kReceives = 2;  // Attributes::take_ranges

double transmit_range(const entity::Store& ents, u32 row) {
    const u32 slot = ents.slot[row];
    return ents.attrs.has(slot, attr::kWaypointTransmitRange) ? ents.attrs.value(slot, attr::kWaypointTransmitRange) : 0.0;
}
double receive_range(const entity::Store& ents, u32 pi) { return ents.attrs.value(ents.slot[pi], attr::kWaypointReceiveRange); }

// What a team is, as one number: of another something is another - its colour or anything else that `/team modify` writes.
u64 mark_of(const Team* team) {
    if (!team) return 0;
    u64 hash = 0xCBF29CE484222325ull;
    const auto byte = [&](u8 b) { hash = (hash ^ b) * 0x100000001B3ull; };
    const auto run = [&](auto const& bytes) {
        for (const auto b : bytes) byte(static_cast<u8>(b));
        byte(0xFF);
    };
    run(team->name), run(team->display_name), run(team->prefix), run(team->suffix);
    for (const u8 b : {team->color, static_cast<u8>(team->friendly_fire), static_cast<u8>(team->see_friendly_invisibles),
                       team->name_tags, team->death_messages, team->collision})
        byte(b);
    return hash | 1;
}

}  // namespace

// ---------------------------------------------------------------------------- who is transmitted

// trackWaypoint: it is one of those, from now on if it was none, and everybody hears of it anew.
void Game::Locator::track(Game& g, u32 row) {
    Waypoints& w = g.waypoints_;
    const u32 slot = g.ents_.slot[row];
    if (slot >= g.waypoint_of_.size()) g.waypoint_of_.resize(slot + 1, 0);
    u32 s = column(g, slot);
    if (s == Waypoints::kNone) {
        const bool player = row < g.players_.size();
        s = w.add(g.ents_.handle(row), g.ents_.uuid[row], g.ents_.x[row], g.ents_.y[row], g.ents_.z[row],
                  player ? row : Waypoints::kNone);
        g.waypoint_of_[slot] = s + 1;
        w.set_transmit_range(s, transmit_range(g.ents_, row));
    }
    dress(g, s, row);
    w.remake(s);
}

void Game::Locator::untrack(Game& g, u32 slot) {
    const u32 s = column(g, slot);
    if (s == Waypoints::kNone) return;
    g.waypoint_of_[slot] = 0;
    g.waypoints_.remove(s, g.out_.data(), g.s_.compression_threshold);
}

// Waypoint.Icon.cloneAndAssignStyle: its own colour, or that of its team - of black, which nobody would see, "0xFF303030".
void Game::Locator::dress(Game& g, u32 s, u32 row) {
    constexpr u32 kForBlack = static_cast<u32>(-13619152);
    const WaypointIcon* const icon = g.ents_.icons.find(g.ents_.slot[row]);
    const Team* const team = g.team_at(g.team_of(row));
    bool has_color = icon && icon->has_color;
    u32 rgb = has_color ? static_cast<u32>(icon->color) : 0;
    if (!has_color && team && team->color < std::size(kTeamColors)) {
        const auto color = static_cast<text::Color>(team->color);  // (TeamColor's sixteen are TextColor's, in the same order)
        has_color = true, rgb = color == text::Color::kBlack ? kForBlack : text::rgb_of(color);
    }
    g.waypoints_.dress(s, icon ? icon->shown_style() : WaypointIcon::kDefaultStyle, has_color, rgb);
    if (row < g.players_.size()) g.waypoints_.mark(s) = mark_of(team);  // (teams_changed: of nobody else it asks)
}

// ---------------------------------------------------------------------------- into the level, and out of it

// "if (player.isReceivingWaypoints()) getWaypointManager().addPlayer(player)", and "if (waypoint.isTransmittingWaypoint())
// getWaypointManager().trackWaypoint(waypoint)".
void Game::Locator::admit(Game& g, u32 pi) {
    Waypoints& w = g.waypoints_;
    w.set_enters(pi, false);
    w.set_receive_range(pi, receive_range(g.ents_, pi));
    if (w.receive_range(pi) > 0) w.receive(pi);
    if (transmit_range(g.ents_, pi) > 0) track(g, pi);
}

void Game::Locator::leaves(Game& g, u32 pi) {
    g.waypoints_.set_enters(pi, false);
    g.waypoints_.deafen(pi, g.out(pi), g.s_.compression_threshold);
    untrack(g, g.ents_.slot[pi]);
}

// ---------------------------------------------------------------------------- what changes

void Game::Locator::range_written(Game& g, u32 row, u32 attribute) {
    if (attribute == attr::kWaypointTransmitRange) {
        if (const u32 s = column(g, g.ents_.slot[row]); s != Waypoints::kNone)
            g.waypoints_.set_transmit_range(s, transmit_range(g.ents_, row));
    } else if (row < g.players_.size()) {
        g.waypoints_.set_receive_range(row, receive_range(g.ents_, row));
    }
}

// ServerPlayer.onAttributeUpdated, of the range within which it receives: "if (getAttributes().getValue(attribute) > 0.0)
// waypointManager.addPlayer(this); else waypointManager.removePlayer(this)" - who receives nobody is nobody's waypoint either,
// until something else makes it one again. Then LivingEntity's, of the range within which it is transmitted:
// "trackWaypoint(this)" or "untrackWaypoint(this)". (Which of the two comes first vanilla leaves to the order of a hash set.)
void Game::Locator::changed(Game& g, u32 row) {
    const u32 slot = g.ents_.slot[row];
    const u8 which = g.ents_.attrs.take_ranges(slot);
    if (which == 0) return;
    if (row < g.players_.size()) {
        // (Who is out of the level has no tick there; who came into it in this one is looked at whole: admit.)
        if ((g.ents_.flags[row] & entity::flag::kGone) || g.waypoints_.enters(row)) return;
        if (which & kReceives) {
            if (receive_range(g.ents_, row) > 0) {
                g.waypoints_.receive(row);
                if (transmit_range(g.ents_, row) > 0) track(g, row);
            } else {
                leaves(g, row);
            }
        }
    }
    if (which & kTransmits) {
        if (transmit_range(g.ents_, row) > 0)
            track(g, row);
        else
            untrack(g, slot);
    }
}

// ServerScoreboard: a player that joined a team or left one, and every player of a team that is another in anything, is made
// known anew ("remakeConnections"): in the colour it has by then. Of what is no player nobody hears so: it has its new colour for
// whoever comes to know of it from here on. (Vanilla makes a player of a changed team known in every dimension there is, as if it
// were in all of them at once. Not here: docs/conventions/waypoints.md.)
void Game::Locator::teams_changed(Game& g) {
    Waypoints& w = g.waypoints_;
    w.each([&](u32 s) {
        const u32 row = g.ents_.resolve(w.whose(s));
        if (row == kNone) return;
        const u64 was = w.mark(s);
        dress(g, s, row);
        if (row < g.players_.size() && w.mark(s) != was) w.remake(s);
    });
}

// "if (value) level.players().forEach(waypointManager::updatePlayer); else waypointManager.breakAllConnections()"
void Game::Locator::switched(Game& g, bool on) {
    if (!on) return g.waypoints_.silence(g.out_.data(), g.s_.compression_threshold);
    for (u32 pi = 0; pi < g.players_.size(); ++pi)
        if (!(g.ents_.flags[pi] & entity::flag::kGone)) g.waypoints_.ask(pi);
}

// ---------------------------------------------------------------------------- a tick

void Game::Locator::tick(Game& g) {
    Waypoints& w = g.waypoints_;
    const u32 n = static_cast<u32>(g.players_.size());
    if (UNLIKELY(w.any_enters()))
        for (u32 pi = 0; pi < n; ++pi)
            if (w.enters(pi)) admit(g, pi);
    if (UNLIKELY(!g.locator_bar_) || w.count() == 0) return;  // (isLocatorBarEnabledFor)
    for (u32 pi = 0; pi < n; ++pi) {
        const u16 flags = g.ents_.flags[pi];
        if (UNLIKELY(flags & entity::flag::kGone)) continue;
        w.hear(pi, g.ents_.x[pi], g.ents_.y[pi], g.ents_.z[pi], g.pcx_[pi], g.pcz_[pi], g.pview_[pi],
               (flags & entity::flag::kSpectator) != 0);
        if (UNLIKELY(flags & entity::flag::kMounted))
            for (u32 on = g.ents_.riding.vehicle(g.ents_.slot[pi]); on != kNone; on = g.ents_.riding.vehicle(on))
                if (const u32 s = column(g, on); s != Waypoints::kNone) w.carriers(pi).push_back(s);
    }
    w.each([&](u32 s) {
        const u32 row = g.ents_.resolve(w.whose(s));
        DCHECK(row != kNone);  // (whoever goes says so: gone, leaves)
        if (UNLIKELY(row == kNone)) return;
        w.place(s, g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]);
        // A connection is made with the icon as it is then (cloneAndAssignStyle), and the team of what is tame is its owner's
        // (TamableAnimal.getTeam) - who tames it, joins the server or leaves it without a word to anybody here.
        if (UNLIKELY(row >= n && !g.ents_.teams.none() && g.is_tame(row))) dress(g, s, row);
        if (LIKELY(row < n)) w.set_spectator(s, (g.ents_.flags[row] & entity::flag::kSpectator) != 0);
        if (LIKELY(w.ticked(s))) return;
        // Entity.firstTick. A player's ends with the ranges it was made with, which are news to it: "trackWaypoint(this)".
        if (row < n ? (g.dirty_[row] & kAttrFresh) != 0 : g.tick_count(row) == 0) return;
        w.set_ticked(s);
        if (row < n) w.remake(s);
    });
    w.pass(g.out_.data(), g.s_.compression_threshold);
}

// ---------------------------------------------------------------------------- the icon in a tag

// "input.read("locator_bar_icon", Waypoint.Icon.CODEC)": {style: an identifier, color: ExtraCodecs.RGB_COLOR_CODEC}, the second
// of which may be missing - and one that is there and is none leaves the style what it is ("error.partialValue()"). A colour is
// an int, or three floats of which each is a channel.
void Game::Locator::read_icon(nbt::Tag tag, WaypointIcon& out) {
    out = {};
    if (tag.type != nbt::kCompound) return;
    const nbt::Tag style = tag.get("style"), color = tag.get("color");
    proto::Identifier id;
    if (style.type != nbt::kString) return;
    const std::string name = nbt::to_utf8(style.str());
    if (!proto::parse_identifier(name, id) || id.size() > WaypointIcon::kMostStyle) return;
    std::string whole(id.ns);
    whole += ':';
    whole += id.path;
    out.set_style(whole);
    if (color.numeric()) {
        out.has_color = true, out.color = color.as_int();
    } else if (double v[3]; doubles_of(color, v)) {
        const auto channel = [](double f) {  // ARGB.as8BitChannel: "Mth.floor(value * 255.0F)", of which eight bits are taken
            return static_cast<u32>(proto::floor_int(static_cast<double>(static_cast<float>(f) * 255.0f))) & 0xFF;
        };
        out.has_color = true;
        out.color = static_cast<i32>(0xFF000000u | channel(v[0]) << 16 | channel(v[1]) << 8 | channel(v[2]));
    }
}

void Game::Locator::write_icon(const Game& g, u32 row, nbt::Writer& w) {
    const WaypointIcon* const icon = g.ents_.icons.find(g.ents_.slot[row]);
    if (LIKELY(!icon) || !icon->has_data()) return;
    w.begin_compound("locator_bar_icon");
    w.put_string("style", icon->shown_style());
    if (icon->has_color) w.put_int("color", icon->color);
    w.end_compound();
}

// (Whoever knows of it goes on seeing what it was told; whoever comes to know of it sees this.)
void Game::Locator::take_icon(Game& g, u32 row, const WaypointIcon& icon) {
    const u32 slot = g.ents_.slot[row];
    if (LIKELY(!icon.has_data()))
        g.ents_.icons.drop(slot);
    else
        g.ents_.icons.make(slot) = icon;
    if (const u32 s = column(g, slot); UNLIKELY(s != Waypoints::kNone)) dress(g, s, row);
}

}  // namespace server
