// SPDX-License-Identifier: GPL-3.0-or-later
// Game events: what is done is told to whoever listens about - a sculk sensor, a shrieker, a catalyst, a mob.
//
// From the 26.3 jar, each function names the method it follows:
//   GameEventDispatcher (post, handleGameEventMessagesInQueue), EuclideanGameEventListenerRegistry
//   (visitInRangeListeners, getPostableListenerPosition), GameEvent and its Context; DynamicGameEventListener
//   LevelDebugSynchronizers.broadcastEventToTracking (the debug subscription game_events)
//
// Whoever does something posts it with Game::game_event (or game_event_of, where vanilla says "this.gameEvent(event)"), at the
// place and in the turn its vanilla method does; docs/conventions/game-events.md has the table of who posts what, and
// tools/mcgen/gen_events.py holds it to the jar. With no listener in the dimension that is one test (Listeners::any); with
// listeners elsewhere, a look at a map of chunks (Listeners::about). A field of them is asked no more than a tick can bear
// (Game::may_ask): the one place where fewer hear than in vanilla.
//
// What is NOT here:
//   * the debug subscription game_event_listeners (where they are: a client's debug screen).
#include "server/game_events.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <tuple>

#include "server/game.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/records/criteria.hpp"

#include PROTO_GEN_GAME_EVENTS_HPP

namespace server {

using namespace proto;
// GameEvent.Context's entity, with what may be asked of it when it is gone (EventSource).
EventSource Game::event_source(u32 row) {
    EventSource s;
    if (row == kNone) return s;
    s.there = true;
    s.living = living(row);
    s.entity = ents_.handle(row);
    s.uuid = ents_.uuid[row];
    const u32 player = player_behind(row);
    if (player != kNone) s.has_player = true, s.player = ents_.uuid[player];
    // VibrationInfo.getProjectileOwner: "entity instanceof Projectile projectile && projectile.getOwner() != null"
    if (const u32 slot = ents_.slot[row]; is_shot(slot))
        if (const u32 owner = shot_owner(slot); owner != kNone) s.has_owner = true, s.owner = ents_.uuid[owner];
    return s;
}

// Does this tick ask so much more of those who listen? A tick asks so much and no more, for a field of sensors is as large as
// somebody builds it, and what there is to hear in it as much as they do. What is beyond it nobody hears - vanilla's server asks
// them all, and stands still for it.
bool Game::may_ask(u32 weight) {
    if (UNLIKELY(asked_tick_ != tick_)) asked_tick_ = tick_, asked_ = 0;
    if (UNLIKELY(asked_ >= kMostAsked)) return false;
    asked_ += weight;
    return true;
}

// GameEventDispatcher.post, where somebody listens in this dimension. `source`: who did it, where that is no entity of the
// table any more (a sensor passes on whom it heard).
void Game::post_game_event(u32 event, double x, double y, double z, u32 who, world::BlockState state, const EventSource* source) {
    using Kind = Listeners::Kind;
    const events::Row& how = events::kRows[event];
    const bool shown = UNLIKELY(debug_enabled_ >> gen::debug_subscription::kGameEvents & 1);
    // Who could hear this at all? (GameEventListenerRegistry asks each that is near; most of what a sensor posts itself is for
    // shriekers alone, and what a shrieker posts for nobody.)
    bool hear[Listeners::kKinds];
    hear[Kind::kSensors] = (how.flags & events::kVibration) && how.frequency != 0;
    hear[Kind::kShriekers] = (how.flags & events::kShriekerHears) != 0;
    hear[Kind::kCatalysts] = event == events::kEntityDie;  // (CatalystListener hears nothing else)
    hear[Kind::kWardens] = (how.flags & events::kWardenHears) != 0;
    // (An allay's two listeners hear nothing both of them do: a note block is a vibration, a jukebox is told of at once.)
    const bool at_once = event == events::kJukeboxPlay || event == events::kJukeboxStopPlay;
    hear[Kind::kAllays] = (how.flags & events::kAllayHears) || at_once;
    const BlockPos at{floor_int(x), floor_int(y), floor_int(z)};  // BlockPos.containing
    const i32 r = how.radius;
    bool any = false;
    for (u32 k = 0; k < Listeners::kKinds; ++k) {
        const Kind kind = static_cast<Kind>(k);
        hear[k] = hear[k] && listeners_.count(kind) != 0 && listeners_.about_block(kind, at.x, at.z, r);
        any |= hear[k];
    }
    if (LIKELY(!any && !shown)) return;
    if (UNLIKELY(who < players_.size() && (how.flags & events::kIgnoredSneaking) && players_[who].shift) &&
        !players_[who].spectator() && Criteria::heard(*this, who, trigger::kAvoidVibration))
        sneaks_by(who, at, r, hear[Kind::kSensors], hear[Kind::kWardens]);
    if (any && !vibration_audible(how.flags, who, state)) {
        hear[Kind::kSensors] = hear[Kind::kShriekers] = hear[Kind::kWardens] = false;
        hear[Kind::kAllays] = hear[Kind::kAllays] && at_once;
    }
    // (canReceiveVibration of a shrieker: is a player behind it? The same one, whichever of them asks.)
    if (hear[Kind::kShriekers] && !shriekers_mind(who, source)) hear[Kind::kShriekers] = false;
    // (Somebody who was heard, and is told of again - by a sensor, by who it was -, and has gone since.)
    const Told told{event, x, y, z, at, who, who == kNone && source && source->living};
    // What a class is told at once is what it does from there on, and not only heard: an allay that was not told that the music
    // is over would dance on without it. So that is told whatever this tick, or whoever's packet it is, has had others told
    // already.
    if (UNLIKELY(hear[Kind::kAllays] && at_once)) {
        const MobListener& one = kMobListeners[Kind::kAllays - Listeners::kFirstMob];
        listeners_.mobs(Kind::kAllays, at.x, at.z, r, [&](u32 slot) {
            if (mob_in_reach(slot, one, at, r, true)) tell_mob(slot, told);
            return true;
        });
        hear[Kind::kAllays] = false;
    }
    // (So much of what a client's packets do is told, as so much is heard and seen of it.)
    if (UNLIKELY(!may_be_loud())) return;
    EventSource made;  // (asked of `who` once somebody is near)
    i8 wool = -1;
    for (const Kind kind : {Kind::kSensors, Kind::kShriekers}) {
        if (!hear[kind]) continue;
        listeners_.sections(kind, at.x, at.y, at.z, r, [&](Listeners::Section& s, const i32(&from)[3]) {
            if (!may_ask(1 + s.n / 64)) return false;
            for (u32 i = 0; i < s.n; i += Listeners::kLanes) {
                for (u32 near = Listeners::near(s, i, from); near != 0; near &= near - 1) {
                    if (!may_ask(kAskEar)) return false;
                    const u32 gadget = s.gadget[i + static_cast<u32>(std::countr_zero(near))];
                    if (!source) made = event_source(who), source = &made;
                    ear_hears(gadget, event, x, y, z, *source, wool);
                }
            }
            return true;
        });
    }
    for (const MobListener& one : kMobListeners) {
        const Kind kind = static_cast<Kind>(Listeners::kFirstMob + (&one - kMobListeners));
        if (LIKELY(!hear[kind])) continue;
        listeners_.mobs(kind, at.x, at.z, r, [&](u32 slot) {
            if (!may_ask(kAskEar)) return false;
            if (!mob_in_reach(slot, one, at, r, false)) return true;
            if (!source) made = event_source(who), source = &made;
            mob_hears(slot, one, told, *source, wool);
            return true;
        });
    }
    if (UNLIKELY(hear[Kind::kCatalysts])) catalysts_hear(at, x, y, z, r, who);
    if (UNLIKELY(shown) && somebody_near(at, r)) tell_game_event(event, at, x, y, z);
}

// EuclideanGameEventListenerRegistry.getPostableListenerPosition, of one that goes about with a mob: from the block its ears are
// in to the block it was in, no further than it listens (`at_once`: what its class is told at once) - if it is on record in a
// section that is looked through (MobEar::listed).
bool Game::mob_in_reach(u32 slot, const MobListener& how, BlockPos at, i32 r, bool at_once) {
    const u32 row = ents_.by_slot(slot);
    // "entity.position().add(0.0, (double) yOffset, 0.0)"
    const i32 ex = floor_int(ents_.x[row]), ey = floor_int(ents_.y[row] + static_cast<double>(how.up)),
              ez = floor_int(ents_.z[row]);
    MobEar& ear = *hooks_of(how.type).ear(*mind_of(slot));
    ear.goes(floor_int(ents_.y[row]) >> 4, ey >> 4);
    if (ear.listed < java_sub(at.y, r) >> 4 || ear.listed > java_add(at.y, r) >> 4) return false;
    const double dx = static_cast<double>(ex) - at.x, dy = static_cast<double>(ey) - at.y, dz = static_cast<double>(ez) - at.z;
    const i32 radius = at_once ? how.told_radius : how.radius;
    return dx * dx + dy * dy + dz * dz <= static_cast<double>(radius * radius);
}

// GameEventListener.handleGameEvent, of what the class of a mob has beside its vibrations: Allay.JukeboxListener.
void Game::tell_mob(u32 slot, const Told& told) {
    const u32 row = ents_.by_slot(slot);
    stir(slot);
    if (const auto fn = hooks_of(ents_.type[row]).told) fn(*this, row, *mind_of(slot), told);
}

// Who listens and goes about is listed by its column for as long as it is in the push grid - which knows whenever it comes into
// another (enter_push_grid, move_in_push_grid, leave_push_grid) -: DynamicGameEventListener.add, move, remove.
void Game::enter_mob_ears(u32 slot, Listeners::Kind kind) {
    DCHECK(kind < Listeners::kKinds);  // (whose class has an ear has a row of kMobListeners)
    Mover& mv = movers_[slot];
    mv.ear = listeners_.add_mob(kind, slot, mv.gx >> 2, mv.gz >> 2);
    hooks_of(kMobListeners[kind - Listeners::kFirstMob].type).ear(*mind_of(slot))->feet = MobEar::kNowhere;  // (another section)
}
void Game::leave_mob_ears(u32 slot, Listeners::Kind kind) {
    Mover& mv = movers_[slot];
    const u32 filler = listeners_.remove_mob(kind, mv.gx >> 2, mv.gz >> 2, mv.ear);
    if (filler != ~0u) movers_[filler].ear = mv.ear;
    mv.ear = kNone;
}

// DeliveryMode.BY_DISTANCE, handleGameEventMessagesInQueue: sorted by the distance from where it was to the middle of who hears
// it, in doubles; of two as near the one that was met first - by the sections' columns, from below, and in one as they came.
void Game::catalysts_hear(BlockPos at, double x, double y, double z, i32 r, u32 who) {
    struct Turn {
        double far;
        i32 cx, cz, sy;
        u64 came;
        u32 gadget;
        BlockPos pos;
    };
    std::vector<Turn> in_turn;  // (allocated where a catalyst hears a death, and nowhere else)
    listeners_.sections(Listeners::kCatalysts, at.x, at.y, at.z, r, [&](Listeners::Section& s, const i32(&from)[3]) {
        if (!may_ask(1 + s.n / 64)) return false;
        for (u32 i = 0; i < s.n; i += Listeners::kLanes) {
            for (u32 near = Listeners::near(s, i, from); near != 0; near &= near - 1) {
                if (!may_ask(kAskEar)) return false;
                const u32 k = i + static_cast<u32>(std::countr_zero(near));
                const BlockPos pos{(s.cx << 4) + s.x[k], (s.sy << 4) + s.y[k], (s.cz << 4) + s.z[k]};
                const double dx = x - (pos.x + 0.5), dy = y - (pos.y + 0.5), dz = z - (pos.z + 0.5);
                in_turn.push_back({dx * dx + dy * dy + dz * dz, s.cx, s.cz, s.sy, s.came[k], s.gadget[k], pos});
            }
        }
        return true;
    });
    std::sort(in_turn.begin(), in_turn.end(), [](const Turn& a, const Turn& b) {
        return std::tie(a.far, a.cx, a.cz, a.sy, a.came) < std::tie(b.far, b.cx, b.cz, b.sy, b.came);
    });
    for (const Turn& one : in_turn) {
        // (One that bloomed may have set off anything: is the next still there?)
        const Gadget& g = gadgets_[one.gadget];
        if (g.alive && g.x == one.pos.x && g.y == one.pos.y && g.z == one.pos.z) catalyst_hears_death(one.gadget, who, x, y, z);
    }
}

// Is anybody near enough to be asked, whatever he makes of it?
bool Game::somebody_near(BlockPos at, i32 r) {
    bool found = false;
    for (const Listeners::Kind kind : {Listeners::kSensors, Listeners::kShriekers, Listeners::kCatalysts}) {
        listeners_.sections(kind, at.x, at.y, at.z, r, [&](Listeners::Section& s, const i32(&from)[3]) {
            for (u32 i = 0; i < s.n && !found; i += Listeners::kLanes) found = Listeners::near(s, i, from, true) != 0;
            return !found;
        });
        if (found) break;
    }
    for (u32 k = 0; k < std::size(kMobListeners) && !found; ++k)
        listeners_.mobs(static_cast<Listeners::Kind>(Listeners::kFirstMob + k), at.x, at.z, r, [&](u32 slot) {
            found = mob_in_reach(slot, kMobListeners[k], at, r, false);  // (as far as the further of its two listeners hears)
            return !found;
        });
    return found;
}

// LevelDebugSynchronizers.broadcastEventToTracking(BlockPos.containing(position), GAME_EVENTS, new DebugGameEventInfo(event,
// position)): an operator who has asked for it, and has been sent the chunk, is told of every event that somebody was near
// enough to hear - which is how this server's are held to vanilla's (tools/vanilla/block_probe.py, `sculk`).
void Game::tell_game_event(u32 event, BlockPos at, double x, double y, double z) {
    const i32 cx = at.x >> 4, cz = at.z >> 4;
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (LIKELY(!(players_[pi].debug_subscriptions >> gen::debug_subscription::kGameEvents & 1))) continue;
        const bool sent = chunk_tracked(pi, cx, cz) && !(senders_[pi].pending != 0 && senders_[pi].test(cx, cz));
        if (sent && find_op(ents_.uuid[pi]) != kNone)
            send(pi, cb::DebugGameEvent{gen::debug_subscription::kGameEvents, event, x, y, z});
    }
}

}  // namespace server
