// SPDX-License-Identifier: GPL-3.0-or-later
// What a game event is told to, and what a vibration is on its way: the data of server/game_events.cpp (GameEventDispatcher)
// and server/vibrations.cpp (VibrationSystem). docs/conventions/game-events.md says how the two are used.
#pragma once

#include <algorithm>
#include <bit>
#include <span>
#include <vector>

#include "base/types.hpp"
#include "entity/store.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

namespace events = proto::gen::game_event;  // the ids: game_event(events::kStep, ...)

// GameEvent.Context.sourceEntity, as whoever heard of it may ask of it later. Vanilla keeps the entity itself, gone or not:
// a snowball is no more by the time its landing has reached a sensor, and the shrieker the sensor wakes asks who threw it.
// So what may be asked of one that is gone is taken down as the event is posted.
struct EventSource {
    bool there = false;         // (else null: nobody did it)
    bool has_owner = false;     // VibrationInfo.projectileOwnerUuid: whose shot it is
    bool has_player = false;    // SculkShriekerBlockEntity.tryGetPlayer of it: it, or whose shot or whose item it is
    entity::Handle entity = 0;  // 0: read from a tag, and looked up by its uuid
    Uuid uuid{}, owner{}, player{};
};

// VibrationInfo: something that was heard.
struct Vibration {
    static constexpr u8 kNone = 0xFF;
    u8 event = kNone;    // proto::gen::game_event, kNone: null
    float distance = 0;  // from where it was to who heard it
    double pos[3] = {0, 0, 0};
    EventSource source;
    bool any() const { return event != kNone; }
};

// VibrationSystem.Data: what is on its way to one that listens, and what it will take next.
struct Vibrations {
    Vibration now;        // currentVibration
    i32 travel = 0;       // travelTimeInTicks: the ticks until it is there
    bool reload = false;  // reloadVibrationParticle: it was read from a tag, and nobody has been shown it yet
    // VibrationSelector: of what one tick brings the nearest is taken, and of two as near the one of the higher frequency.
    Vibration next;
    i64 next_tick = 0;
};

// WardenSpawnTracker: how often a player has been warned that a warden comes (server/blocks/sculk_shriekers.cpp), and is kept.
struct Warnings {
    i32 since = 0;     // ticksSinceLastWarning
    i32 level = 0;     // warningLevel: nought to four - but what a file said, until it changes
    i32 cooldown = 0;  // cooldownTicks: the ticks until he may be warned again
};

// The block entity of a sculk sensor or a sculk shrieker (SculkSensorBlockEntity, SculkShriekerBlockEntity), beside its Gadget -
// whose `value` is its entry of Game::ears_ and one, and whose kept tag holds its components.
struct Ear {
    u32 gadget = ~0u;    // its Gadget; ~0: a free entry
    bool awake = false;  // something is on its way to it, or will be: it is ticked (Game::awake_ears_)
    i32 number = 0;      // lastVibrationFrequency; a shrieker's warningLevel (each any int: a tag says it)
    u64 made = 0;        // block entities tick in the order they were made
    Vibrations heard;
};

// Who listens, by where they are (EuclideanGameEventListenerRegistry: a list a section). Asked with every step anybody takes, so
// the answer "nobody about" is three words of a map of 64 by 64 chunks, folded over the world; the lists behind it are folded
// likewise, and each listener is asked how far it is away in any case.
class Listeners {
  public:
    struct One {
        u32 gadget;
        i32 x, y, z;
        i32 radius;     // GameEventListener.getListenerRadius
        bool catalyst;  // GameEventListener.DeliveryMode.BY_DISTANCE: told in the order of distance, after the others
    };
    static constexpr u32 kSide = 64;

    bool any() const { return count_ != 0; }
    u32 count() const { return count_; }

    void add(const One& one) {
        if (cells_.empty()) cells_.resize(kSide * kSide);
        const u32 cx = static_cast<u32>(one.x >> 4) % kSide, cz = static_cast<u32>(one.z >> 4) % kSide;
        std::vector<One>& cell = cells_[cz * kSide + cx];
        // A section's in the order they came, the sections from below (GameEventDispatcher.post walks them so).
        cell.insert(std::upper_bound(cell.begin(), cell.end(), one.y >> 4, [](i32 s, const One& o) { return s < o.y >> 4; }),
                    one);
        rows_[cz] |= 1ull << cx;
        ++count_;
    }
    void remove(u32 gadget, i32 x, i32 z) {
        if (cells_.empty()) return;
        const u32 cx = static_cast<u32>(x >> 4) % kSide, cz = static_cast<u32>(z >> 4) % kSide;
        std::vector<One>& cell = cells_[cz * kSide + cx];
        const auto it = std::find_if(cell.begin(), cell.end(), [&](const One& o) { return o.gadget == gadget; });
        if (it == cell.end()) return;
        cell.erase(it);
        if (cell.empty()) rows_[cz] &= ~(1ull << cx);
        --count_;
    }
    // May anybody listen in these columns of chunks (no more than 64 either way)?
    bool about(i32 cx0, i32 cz0, i32 cx1, i32 cz1) const {
        const u64 columns = std::rotl((2ull << static_cast<u32>(cx1 - cx0)) - 1, static_cast<i32>(static_cast<u32>(cx0) % kSide));
        u64 found = 0;
        for (i32 cz = cz0; cz <= cz1; ++cz) found |= rows_[static_cast<u32>(cz) % kSide];
        return (found & columns) != 0;
    }
    // Those of one column - and of the columns a multiple of 64 chunks away.
    std::span<const One> column(i32 cx, i32 cz) const {
        return cells_[static_cast<u32>(cz) % kSide * kSide + static_cast<u32>(cx) % kSide];
    }

  private:
    u32 count_ = 0;
    u64 rows_[kSide] = {};
    std::vector<std::vector<One>> cells_;  // (none before the first listener)
};

}  // namespace server
