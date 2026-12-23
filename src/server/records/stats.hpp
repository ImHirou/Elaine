// SPDX-License-Identifier: GPL-3.0-or-later
// What a player has done, counted: ServerStatsCounter (docs/conventions/records.md, "Statistics").
//
// A statistic is named by one number (stat::Id): its kind and which of it - so many blocks of stone mined, so many jumps.
// Whatever counts one says so through Game::award_stat and Game::reset_stat and in no other way: they are what an objective of
// the scoreboard hears it by (ServerPlayer.awardStat: "getScoreboard().forAllObjectives(stat, this, ...)").
#pragma once

#include <span>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include PROTO_GEN_STATS_HPP

namespace server {

namespace stat {

namespace gen = proto::gen::stats;

// Stat: StatType.get(value) - the kind in the upper half, the value's id in the lower.
using Id = u32;
constexpr Id of(gen::Type type, u32 value) { return static_cast<u32>(type) << 16 | value; }
constexpr u32 type_of(Id id) { return id >> 16; }
constexpr u32 value_of(Id id) { return id & 0xFFFF; }
constexpr bool valid(Id id) { return type_of(id) < gen::kTypeCount && value_of(id) < gen::kTypeValues[type_of(id)]; }

constexpr Id custom(gen::Custom which) { return of(gen::kCustom, which); }  // Stats.CUSTOM.get(Stats.JUMP): custom(gen::kJump)
constexpr Id mined(u32 block) { return of(gen::kMined, block); }            // Stats.BLOCK_MINED.get(block), by the block's id
constexpr Id crafted(u32 item) { return of(gen::kCrafted, item); }          // ...ITEM_CRAFTED, by the item's
constexpr Id used(u32 item) { return of(gen::kUsed, item); }
constexpr Id broken(u32 item) { return of(gen::kBroken, item); }
constexpr Id picked_up(u32 item) { return of(gen::kPickedUp, item); }
constexpr Id dropped(u32 item) { return of(gen::kDropped, item); }
constexpr Id killed(u32 entity_type) { return of(gen::kKilled, entity_type); }
constexpr Id killed_by(u32 entity_type) { return of(gen::kKilledBy, entity_type); }

}  // namespace stat

// One player's: it goes along when the player crosses to another dimension, and is no life's but the player's.
class Stats {
  public:
    i32 get(stat::Id id) const;
    void set(stat::Id id,
             i32 value);  // StatsCounter.setValue; whoever asks for the statistics is told of it (ServerStatsCounter.dirty)
    i32 add(stat::Id id, i32 n);  // StatsCounter.increment: "(int)Math.min((long)getValue(stat) + (long)count, 2147483647L)"

    // ---- as the player's file keeps it (PlayerData::stats): bytes that begin with a version of their own; none: a new player's.
    void save(base::ByteBuf& out) const;
    bool load(std::span<const u8> bytes);
};

}  // namespace server
