// SPDX-License-Identifier: GPL-3.0-or-later
// Game events: what is done is told to whoever listens about - a sculk sensor, a shrieker, a catalyst.
//
// From the 26.3 jar, each function names the method it follows:
//   GameEventDispatcher (post, handleGameEventMessagesInQueue), EuclideanGameEventListenerRegistry
//   (visitInRangeListeners, getPostableListenerPosition), GameEvent and its Context
//   LevelDebugSynchronizers.broadcastEventToTracking (the debug subscription game_events)
//
// Whoever does something posts it with Game::game_event (or game_event_of, where vanilla says "this.gameEvent(event)"), at the
// place and in the turn its vanilla method does; docs/conventions/game-events.md has the table of who posts what, and
// tools/mcgen/gen_events.py holds it to the jar. With no listener in the dimension that is one test (Listeners::any); with
// listeners elsewhere, a look at a map of chunks (Listeners::about).
//
// What is NOT here:
//   * listeners that move with an entity (DynamicGameEventListener: an allay, a warden), of which none has a mind here yet;
//   * the debug subscription game_event_listeners (where they are: a client's debug screen).
#include "server/game_events.hpp"

#include <cmath>

#include "server/game.hpp"

#include PROTO_GEN_GAME_EVENTS_HPP

namespace server {

using namespace proto;
// GameEvent.Context's entity, with what may be asked of it when it is gone (EventSource).
EventSource Game::event_source(u32 row) {
    EventSource s;
    if (row == kNone) return s;
    s.there = true;
    s.entity = ents_.handle(row);
    s.uuid = ents_.uuid[row];
    const u32 player = player_behind(row);
    if (player != kNone) s.has_player = true, s.player = ents_.uuid[player];
    // VibrationInfo.getProjectileOwner: "entity instanceof Projectile projectile && projectile.getOwner() != null"
    if (const u32 slot = ents_.slot[row]; is_shot(slot))
        if (const u32 owner = shot_owner(slot); owner != kNone) s.has_owner = true, s.owner = ents_.uuid[owner];
    return s;
}

// GameEventDispatcher.post, where somebody listens in this dimension. `source`: who did it, where that is no entity of the
// table any more (a sensor passes on whom it heard).
void Game::post_game_event(u32 event, double x, double y, double z, u32 who, world::BlockState state, const EventSource* source) {
    const events::Row& how = events::kRows[event];
    const BlockPos at{floor_int(x), floor_int(y), floor_int(z)};  // BlockPos.containing
    const i32 r = how.radius;
    const i32 cx0 = java_sub(at.x, r) >> 4, cz0 = java_sub(at.z, r) >> 4, cx1 = java_add(at.x, r) >> 4,
              cz1 = java_add(at.z, r) >> 4;
    // (A place beyond every int is nobody's near.)
    if (UNLIKELY(cx1 < cx0 || cz1 < cz0) || LIKELY(!listeners_.about(cx0, cz0, cx1, cz1))) return;
    const i32 sy0 = java_sub(at.y, r) >> 4, sy1 = java_add(at.y, r) >> 4;
    bool applicable = false;
    EventSource made;                     // (asked of `who` once somebody minds)
    std::vector<Listeners::One> in_turn;  // DeliveryMode.BY_DISTANCE (allocated where a catalyst hears a death, and nowhere else)
    for (i32 cx = cx0; cx <= cx1; ++cx) {
        for (i32 cz = cz0; cz <= cz1; ++cz) {
            for (const Listeners::One& one : listeners_.column(cx, cz)) {
                if ((one.x >> 4) != cx || (one.z >> 4) != cz || (one.y >> 4) < sy0 || (one.y >> 4) > sy1) continue;
                // getPostableListenerPosition: from block to block
                const i64 dx = i64{one.x} - at.x, dy = i64{one.y} - at.y, dz = i64{one.z} - at.z;
                if (dx * dx + dy * dy + dz * dz > i64{one.radius} * one.radius) continue;
                applicable = true;
                if (one.catalyst) {
                    if (event == events::kEntityDie) in_turn.push_back(one);  // (CatalystListener hears nothing else)
                    continue;
                }
                if (!ear_minds(one.gadget, event, at, who, state, source)) continue;
                if (!source) made = event_source(who), source = &made;
                ear_hears(one.gadget, event, x, y, z, *source);
            }
        }
    }
    // handleGameEventMessagesInQueue: sorted by the distance from where it was to the middle of who hears it, in doubles; of
    // two as near the one that was met first.
    if (UNLIKELY(!in_turn.empty())) {
        const auto distance = [&](const Listeners::One& o) {
            const double dx = x - (o.x + 0.5), dy = y - (o.y + 0.5), dz = z - (o.z + 0.5);
            return dx * dx + dy * dy + dz * dz;
        };
        std::stable_sort(in_turn.begin(), in_turn.end(),
                         [&](const Listeners::One& a, const Listeners::One& b) { return distance(a) < distance(b); });
        for (const Listeners::One& one : in_turn) {
            // (One that bloomed may have set off anything: is the next still there?)
            const Gadget& g = gadgets_[one.gadget];
            if (g.alive && g.x == one.x && g.y == one.y && g.z == one.z) catalyst_hears_death(one.gadget, who, x, y, z);
        }
    }
    if (UNLIKELY(applicable && (debug_enabled_ >> gen::debug_subscription::kGameEvents & 1))) tell_game_event(event, at, x, y, z);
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
