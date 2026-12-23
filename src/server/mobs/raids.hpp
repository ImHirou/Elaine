// SPDX-License-Identifier: GPL-3.0-or-later
// A raid: net.minecraft.world.entity.raid.Raid (26.3), of which Raids is what a dimension has. docs/conventions/raids.md is the
// rule of this file: who asks what of one, what a raider's class says of itself, what is kept on disk.
//
// A raid is its dimension's (Game::raids_) and stays where it was made, for its boss bar may not move (server/boss_bars.hpp).
// Whoever is of one, or remembers one, keeps its number - Raid::id - and asks for the raid by it (Game::raid_by_id): no two of a
// dimension ever have the same one, so a number that names none is a raid that was stopped. That is an answer too: vanilla's
// raider goes on holding the Raid object, which is in no list any more - it looks for no other, though one whose raiders pass by
// may take it along (PathfindToRaidGoal.recruitNearby).
#pragma once

#include <memory>
#include <span>
#include <vector>

#include "base/buf.hpp"
#include "entity/store.hpp"
#include "proto/wire.hpp"
#include "server/boss_bars.hpp"

#include PROTO_GEN_RAIDS_HPP

namespace server {

// Raid.RaidStatus, by its ordinal.
enum class RaidStatus : u8 { kOngoing = 0, kVictory = 1, kLoss = 2, kStopped = 3 };

// What of a raid outlives the server: Raid.MAP_CODEC, and the number Raids has it under.
struct KeptRaid {
    i32 id = 0;
    bool started = false;  // a wave has come, or was about to
    bool active = true;    // somebody has the chunk of its centre: what is not is not asked anything, and joined by nobody
    RaidStatus status = RaidStatus::kOngoing;
    i64 ticks_active = 0;
    i32 omen_level = 0;       // raidOmenLevel, 0..5
    i32 groups_spawned = 0;   // the waves that have come
    i32 cooldown = 300;       // raidCooldownTicks: until the next one
    i32 post_raid_ticks = 0;  // since the last of the last one died
    float total_health = 0;   // of the wave that is here, as it came
    i32 groups = 0;           // numGroups, by the difficulty it began on; 0..7
    proto::BlockPos center{};
    std::vector<Uuid> heroes;  // heroesOfTheVillage: whoever killed a raider of it
};

struct Raid : KeptRaid {
    static constexpr i32 kMaxOmenLevel = 5;         // MAX_RAID_OMEN_LEVEL
    static constexpr double kReachSqr = 9216.0;     // VALID_RAID_RADIUS_SQR: whom it is there for, 96 blocks about its centre
    static constexpr double kRemovalSqr = 12544.0;  // RAID_REMOVAL_THRESHOLD_SQR: ...and who is of it no more, 112
    static constexpr i32 kPreRaidTicks = 300;       // DEFAULT_PRE_RAID_TICKS
    static constexpr i32 kPostRaidTicks = 40;       // POST_RAID_TICK_LIMIT
    static constexpr i32 kCelebrationTicks = 600;   // MAX_CELEBRATION_TICKS
    static constexpr i64 kTimeout = 48000;          // RAID_TIMEOUT_TICKS
    static constexpr i32 kMaxNoAction = 2400;       // MAX_NO_ACTION_TIME
    static constexpr i32 kOutsideTimeout = 30;      // OUTSIDE_RAID_BOUNDS_TIMEOUT: of its turns, one a second
    static constexpr i32 kHeroTicks = 48000;        // HERO_OF_THE_VILLAGE_DURATION
    static constexpr i32 kLowMobs = 2;              // LOW_MOB_THRESHOLD: so few are counted in the bar's name

    // One of a wave (groupRaiderMap). Whoever is gone - unloaded, in another dimension - is one until the raid next looks
    // (updateRaiders), with what it was when it went, as the removed object is in vanilla.
    struct Member {
        entity::Handle who;
        Uuid id;
        i32 wave;
        float health;  // as it was last seen
        bool leader;   // isPatrolLeader, of one that is gone
    };
    std::vector<Member> members;
    // Who leads a wave (groupToLeaderMap): the banner's bearer.
    struct Leader {
        i32 wave;
        entity::Handle who;
    };
    std::vector<Leader> leaders;

    BossBar bar;  // raidEvent
    // ...and what is not kept: how long it has been over, and where the next wave will come.
    i32 celebration_ticks = 0;
    bool has_wave_pos = false;
    proto::BlockPos wave_pos{};

    // ---- what is asked of it, by the names vanilla has for it
    bool victory() const { return status == RaidStatus::kVictory; }                              // isVictory
    bool loss() const { return status == RaidStatus::kLoss; }                                    // isLoss
    bool over() const { return victory() || loss(); }                                            // isOver
    bool stopped() const { return status == RaidStatus::kStopped; }                              // isStopped
    bool first_wave_spawned() const { return groups_spawned > 0; }                               // hasFirstWaveSpawned
    i32 alive() const { return static_cast<i32>(members.size()); }                               // getTotalRaidersAlive
    bool between_waves() const { return first_wave_spawned() && alive() == 0 && cooldown > 0; }  // isBetweenWaves
    bool final_wave() const { return groups_spawned == groups; }                                 // isFinalWave
    bool has_bonus_wave() const { return omen_level > 1; }                                       // hasBonusWave
    bool has_spawned_bonus_wave() const { return groups_spawned > groups; }
    bool has_more_waves() const { return has_bonus_wave() ? !has_spawned_bonus_wave() : !final_wave(); }
    bool should_spawn_bonus_group() const { return final_wave() && alive() == 0 && has_bonus_wave(); }
    bool should_spawn_group() const {
        return cooldown == 0 && (groups_spawned < groups || should_spawn_bonus_group()) && alive() == 0;
    }
    double distance_sqr(proto::BlockPos p) const {  // "center.distSqr(pos)"
        const double dx = static_cast<double>(center.x) - static_cast<double>(p.x);
        const double dy = static_cast<double>(center.y) - static_cast<double>(p.y);
        const double dz = static_cast<double>(center.z) - static_cast<double>(p.z);
        return dx * dx + dy * dy + dz * dz;
    }
    entity::Handle leader_of(i32 wave) const {  // getLeader; 0: null
        for (const Leader& l : leaders)
            if (l.wave == wave) return l.who;
        return 0;
    }
};

// Raid.getEnchantOdds: the chance that what a raider comes with is enchanted, by the omen.
constexpr float raid_enchant_odds(i32 omen_level) {
    return omen_level == 2 ? 0.1f : omen_level == 3 ? 0.25f : omen_level == 4 ? 0.5f : omen_level == 5 ? 0.75f : 0.0f;
}

// What its bar says, as a bar holds its name: RAID_NAME_COMPONENT - and, of one of whom so few are left,
// "RAID_NAME_COMPONENT.copy() .append(" - ").append(Component.translatable("event.minecraft.raid.raiders_remaining",
// raidersAlive))" (nought: nothing of that).
std::vector<u8> raid_name(i32 left = 0);

// The row of an entity type among the raiders (gen::raids::kRaiderRows); null: its class is no Raider.
constexpr const proto::gen::raids::RaiderRow* raider_row(u32 type) {
    for (const proto::gen::raids::RaiderRow& r : proto::gen::raids::kRaiderRows)
        if (r.type == type) return &r;
    return nullptr;
}

// How many of a type (gen::raids::kWaveRows[kind]) come with a wave: Raid.getDefaultNumSpawns, and getPotentialBonusSpawns, which
// draws. `difficulty`: Difficulty's id, as it is now; `next_int(bound)`: RandomSource.nextInt.
constexpr i32 raid_default_spawns(u32 kind, i32 wave, i32 groups, bool bonus) {
    const i32 at = bonus ? groups : wave;
    return at >= 0 && at < static_cast<i32>(proto::gen::raids::kWaves) ? proto::gen::raids::kWaveRows[kind].spawns[at] : 0;
}
template <class NextInt>
i32 raid_bonus_spawns(u32 kind, i32 wave, u32 difficulty, bool bonus, NextInt&& next_int) {
    namespace type = proto::gen::entity_type;
    const bool easy = difficulty == 1, normal = difficulty == 2;
    i32 most;
    switch (proto::gen::raids::kWaveRows[kind].type) {
        case type::kVindicator:
        case type::kPillager: most = easy ? static_cast<i32>(next_int(2u)) : normal ? 1 : 2; break;
        case type::kWitch:
            if (easy || wave <= 2 || wave == 4) return 0;
            most = 1;
            break;
        case type::kRavager: most = !easy && bonus ? 1 : 0; break;
        default: return 0;  // (an evoker)
    }
    return most > 0 ? static_cast<i32>(next_int(static_cast<u32>(most + 1))) : 0;
}

// raids.bin, beside the dimension's chunks (docs/conventions/raids.md, "What is kept"): Raids.CODEC's fields, the raids as
// KeptRaid has them. False: no such file, or a number in it that no raid has.
struct KeptRaids {
    i32 next_id = 1;
    i32 tick = 0;
    std::vector<KeptRaid> raids;
};
void write_raids(const KeptRaids& raids, base::ByteBuf& out);
bool read_raids(std::span<const u8> bytes, i32 min_y, i32 max_y, KeptRaids& raids);

}  // namespace server
