// SPDX-License-Identifier: GPL-3.0-or-later
// What a trial spawner keeps (26.3): how many mobs and which (TrialSpawnerConfig, of the registry minecraft:trial_spawner or
// written out in its tag), how far it sees and how long it rests (TrialSpawner.FullConfig), and how far it has come
// (TrialSpawnerStateData). Plain data, read from a tag and written into one as the codecs do it - for the block entity
// (server/blocks/trial_spawners.cpp) and the unit tests (tests/unit/trial_test.cpp).
//
// A number of a tag is what its codec lets through, or its default: a range of 1 to 128, floats and ticks from nought. (The
// codec complains of any other, and TagValueInput.read goes on with what it made of the rest: docs/conventions/nbt.md.)
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "base/types.hpp"
#include "item/stack.hpp"
#include "nbt/nbt.hpp"
#include "server/blocks/spawn_data.hpp"

namespace server {

// TrialSpawnerState, by ordinal: what the block's `trial_spawner_state` says.
enum class TrialState : u8 { kInactive, kWaitingForPlayers, kActive, kWaitingForReward, kEjectingReward, kCooldown };

struct WeightedTable {
    std::string table;  // LootTable.KEY_CODEC
    i32 weight = 1;
};

// TrialSpawnerConfig, whose defaults are DEFAULT's.
struct TrialConfig {
    TrialConfig();
    i32 spawn_range = 4;
    float total_mobs = 6.0f, simultaneous_mobs = 2.0f;
    float total_added = 2.0f, simultaneous_added = 1.0f;  // ...by each player but the first
    i32 ticks_between_spawn = 40;
    std::vector<WeightedSpawn> potentials;
    std::vector<WeightedTable> eject;
    std::string ominous_items;  // itemsToDropWhenOminous

    // calculateTargetTotalMobs, calculateTargetSimultaneousMobs
    i32 target_total(u32 additional_players) const;
    i32 target_simultaneous(u32 additional_players) const;
    bool is_default() const;
};
inline constexpr i64 kTicksBetweenItemSpawners = 160;  // ticksBetweenItemSpawners

// TrialSpawnerConfig.DIRECT_CODEC. False: no compound.
bool read_trial_config(nbt::Tag t, TrialConfig& out);
void write_trial_config(const TrialConfig& c, nbt::Writer& w);  // ...as the entries of the compound that is open

// The registry as data packs have it, where one says something of it: every entry by its number. (An entry whose file is wrong
// keeps its name, and is a config that spawns nothing - TrialSpawnerConfig.DEFAULT's -; one that a filter has taken has none, and
// nobody finds it.) Null: it is the jar's. Set as the server starts, before there is another thread.
struct TrialConfigs {
    struct One {
        std::string name;
        TrialConfig config;
    };
    std::vector<One> all;
    std::unordered_map<std::string_view, u32> by_name;
};
void set_trial_configs(std::shared_ptr<const TrialConfigs> all);

// The registry: its entries by their numbers - the jar's in their names' order -; -1: none by that name.
u32 trial_configs();
std::string_view trial_config_name(u32 entry);
const TrialConfig& trial_config(u32 entry);
i32 find_trial_config(std::string_view name);

// Holder<TrialSpawnerConfig>: an entry of the registry, or one of its own.
struct TrialConfigRef {
    i32 entry = -1;
    TrialConfig own;
    const TrialConfig& value() const { return entry >= 0 ? trial_config(static_cast<u32>(entry)) : own; }
};

// A trial spawner (TrialSpawnerBlockEntity and its TrialSpawner), beside its Gadget - whose `value` is its entry of
// Game::trial_spawners_ and one, and whose kept tag holds its components.
struct TrialSpawner {
    static constexpr i32 kCooldownLength = 36000, kPlayerRange = 14;
    u32 gadget = ~0u;  // its Gadget; ~0: a free entry
    // ---- FullConfig
    TrialConfigRef normal, ominous;
    i32 cooldown_length = kCooldownLength, player_range = kPlayerRange;
    // ---- TrialSpawnerStateData
    std::vector<Uuid> detected, mobs;  // detectedPlayers, currentMobs: each once
    i64 cooldown_ends_at = 0, next_mob_spawns_at = 0;
    i32 total_spawned = 0;  // totalMobsSpawned
    bool has_next = false;  // nextSpawnData
    SpawnData next;
    std::string ejecting;  // ejectingLootTable; empty: none
    // ---- ...and what is not saved: that it has something to turn in its cage (displayEntity: once there is one it stays), and
    // the stacks it may drop on its players while it is ominous (dispensing: rolled once, kept for good), each weighing what
    // the table made of it. `no_dispensing`: the table was asked and gives nothing.
    bool displays = false, no_dispensing = false;
    struct Dispensed {
        item::ItemStack stack;
        i32 weight = 1;
    };
    std::vector<Dispensed> dispensing;

    void reset_statistics() {  // resetStatistics
        detected.clear();
        total_spawned = 0;
        next_mob_spawns_at = cooldown_ends_at = 0;
    }
    void reset() {  // reset
        mobs.clear();
        has_next = false, next = {};
        reset_statistics();
    }
};

// TrialSpawner.load: all of it is what the tag says, or its default. `store`: as it is saved. getUpdateTag: what its clients
// are told - what it makes next, and when, while it is `active`.
void read_trial_spawner(nbt::Tag tag, TrialSpawner& s);
void write_trial_spawner(const TrialSpawner& s, nbt::Writer& w);
void write_trial_update(const TrialSpawner& s, bool active, nbt::Writer& w);

// ---- the two times of a reward (TrialSpawnerStateData), which vanilla works out in floats
// isReadyToOpenShutter: "(float) gameTime >= (float) cooldownStartedAt + delayBeforeOpen"
bool ready_to_open_shutter(i64 now, i64 cooldown_ends_at, i32 cooldown_length);
// isReadyToEjectItems: "(float) (gameTime - cooldownStartedAt) % timeBetweenEjections == 0"
bool ready_to_eject(i64 now, i64 cooldown_ends_at, i32 cooldown_length);
// tryDetectPlayers' isThrottled, turned round: "(pos.asLong() + level.getGameTime()) % 20L == 0"
bool scans_now(i64 packed_pos, i64 now);
// lowResolutionPosition: what the stacks an ominous one drops are rolled by - the same for all that stand near one another.
i64 dispensing_seed(i64 world_seed, i32 x, i32 y, i32 z);

}  // namespace server
