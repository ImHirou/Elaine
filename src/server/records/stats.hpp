// SPDX-License-Identifier: GPL-3.0-or-later
// What a player has done, counted: ServerStatsCounter (docs/conventions/records.md, "Statistics").
//
// A statistic is named by one number (stat::Id): its kind and which of it - so many blocks of stone mined, so many jumps.
// Whatever counts one says so through Game::award_stat and Game::reset_stat and in no other way: they are what an objective of
// the scoreboard hears it by (ServerPlayer.awardStat: "getScoreboard().forAllObjectives(stat, this, ...)").
#pragma once

#include <array>
#include <span>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "proto/packets.hpp"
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

// ServerPlayer.checkRidingStatistics: which statistic a way on this type of entity counts for ("vehicle instanceof
// AbstractMinecart", ...); kCustomCount: on this one none.
u32 ridden(u32 entity_type);

// A way as the statistics count it, in hundredths of a block: "Math.round((float) Math.sqrt(square) * 100.0f)". (Of a client that
// says it is at the other end of the world: an int's most.)
i32 centimetres(double square);
// "(int) Math.round(blocks * 100.0d)": the nearest long, a half up, and of that the low half, which is what Java's cast leaves -
// so forty million blocks are a number below nought.
i32 hundredths(double blocks);

}  // namespace stat

// One player's: it goes along when the player crosses to another dimension, and is no life's but the player's.
//
// The statistics that are of nothing in particular (minecraft:custom) are an array, for a player's every tick counts four of
// them; the others - of ten thousand that there are a player has some hundreds - a flat table with open addressing: nothing is
// taken off it, and nothing is allocated where a number that is there goes up. One that was set to nought is one that it has, and
// its client is told of (Object2IntMap.put): that is not the same as none.
class Stats {
  public:
    i32 get(stat::Id id) const;  // StatsCounter.getValue; 0: it has none
    void set(stat::Id id,
             i32 value);  // StatsCounter.setValue; whoever asks for the statistics is told of it (ServerStatsCounter.dirty)
    i32 add(stat::Id id, i32 n);  // StatsCounter.increment: "(int)Math.min((long)getValue(stat) + (long)count, 2147483647L)"

    // (Of one of Custom by its name, which is a number too, and not a stat::Id.)
    i32 get(stat::gen::Custom which) const { return get(stat::custom(which)); }
    void set(stat::gen::Custom which, i32 value) { set(stat::custom(which), value); }
    i32 add(stat::gen::Custom which, i32 n) { return add(stat::custom(which), n); }

    u32 size() const;  // how many it has
    // ServerStatsCounter.getDirty: what was set since this was asked last, or since it was read from its file, with what it is
    // now. Costs a look at a few words where nothing was.
    void take_changed(std::vector<proto::cb::AwardStats::Count>& out);

    // ---- as the player's file keeps it (PlayerData::stats): bytes that begin with a version of their own; none: a new player's.
    //
    //     u8      version (2), then a big-endian u16: the data version whose ids these are (1 said none: 26.3's)
    //     9 x     the statistics of a kind (gen::Type), in the order of the kinds' ids:
    //             VarInt n, then n x { VarInt how many values lie between the one before (at first: the first there is) and its
    //             own, VarInt its number }
    //
    // so nearly every one is two bytes, or three.
    void save(base::ByteBuf& out) const;
    // False, and nothing changed: another version, a value its kind has not, more or less than there is. All of what is read is
    // news to its client ("markAllDirty", PlayerList.placeNewPlayer).
    bool load(std::span<const u8> bytes);

  private:
    struct Entry {
        u32 key = kFree;  // its stat::Id, and kChanged
        i32 count = 0;
    };
    static constexpr u32 kChanged = 1u << 31, kFree = ~0u;
    static_assert((stat::gen::kTypeCount << 16) <= kChanged, "a statistic's number leaves its uppermost bit alone");
    static constexpr u32 kWords = (stat::gen::kCustomCount + 63) / 64;
    static constexpr u32 kLeast = 32;  // entries of the table, once there is one: a power of two
    static constexpr u8 kVersion = 2, kVersionWithoutDataVersion = 1;

    u32 slot_of(stat::Id id) const;  // where in the table it is, or would be
    Entry* entry(stat::Id id);       // the entry of it, made if there is none; null: there is no such statistic
    void changed(Entry& e) {
        others_changed_ += (e.key & kChanged) == 0;
        e.key |= kChanged;
    }
    void changed_custom(u32 which) {
        const u64 bit = u64{1} << (which % 64);
        has_[which / 64] |= bit;
        changed_[which / 64] |= bit;
    }

    std::array<i32, stat::gen::kCustomCount> custom_{};
    std::array<u64, kWords> has_{}, changed_{};  // a bit a custom statistic: it was set once; its client has yet to be told
    std::vector<Entry> others_;                  // at the most three quarters of it are taken
    u32 others_count_ = 0, others_changed_ = 0;
};

}  // namespace server
