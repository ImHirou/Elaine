// SPDX-License-Identifier: GPL-3.0-or-later
// What the server is set to while it runs, and how a change of it travels - docs/conventions/
// dimensions.md, "What everyone hears, and what the server is set to".
//
// A setting - a game rule, the difficulty, the world's spawn, an operator, how fast the game ticks -
// is the hub's, and every game has a copy: the plain fields it reads, so that nothing on a hot path
// asks anybody. The game a command is typed in writes its own copy at once - the command answers
// as vanilla's does, and what runs next reads what it wrote - and tells the hub (MailKind::kSet).
// The hub passes every change on to every game, in the order it heard them: that order is what
// holds. A game applies the hub's word unless it is its own coming back, or another's that the hub
// heard before one this game has still on the way (Unheard) - so two games that change one setting in
// the same loop end with the same value, the one the hub heard last, and a game with nobody to
// contradict it never sees its own setting flicker.
#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "base/types.hpp"

namespace server {

enum class Setting : u8 {
    // ---- a number each (SetHeader, then an i64)
    kDifficulty,       // LevelData.getDifficulty: `/difficulty`
    kDefaultGameMode,  // MinecraftServer.getDefaultGameType: `/defaultgamemode`
    kIdleTimeout,      // DedicatedServer.playerIdleTimeout: `/setidletimeout`
    // The game rules `/gamerule` writes, by their names: one after another, in the order of kGameRules (server/game_rules.hpp).
    kNaturalHealthRegeneration,
    kAdvanceWeather,
    kPlayersSleepingPercentage,
    kRandomTickSpeed,
    kFireSpreadRadiusAroundPlayer,
    kCommandBlocksWork,
    kCommandBlockOutput,
    kSendCommandFeedback,
    kLogAdminCommands,
    kSpawnerBlocksWork,
    kSpawnMobs,
    kSpawnMonsters,
    kPlayerMovementCheck,
    kElytraMovementCheck,
    kMaxCommandSequenceLength,
    kSpawnWardens,
    kMaxSnowAccumulationHeight,
    kPvp,
    kMobGriefing,
    kUniversalAnger,
    kForgiveDeadPlayers,
    kMaxEntityCramming,
    kMobDrops,
    kBlockDrops,
    kEntityDrops,
    kBlockExplosionDropDecay,
    kMobExplosionDropDecay,
    kTntExplosionDropDecay,
    kTntExplodes,
    kProjectilesCanBreakBlocks,
    kShowDeathMessages,
    kRaids,
    kSpawnPatrols,
    kSpawnPhantoms,
    kSpawnWanderingTraders,
    kLimitedCrafting,
    kShowAdvancementMessages,
    kAdvanceTime,
    kAllowEnteringNetherUsingPortals,
    kDrowningDamage,
    kEnderPearlsVanishOnDeath,
    kFallDamage,
    kFireDamage,
    kFreezeDamage,
    kGlobalSoundEvents,
    kImmediateRespawn,
    kKeepInventory,
    kLavaSourceConversion,
    kMaxBlockModifications,
    kMaxCommandForks,
    kPlayersNetherPortalCreativeDelay,
    kPlayersNetherPortalDefaultDelay,
    kReducedDebugInfo,
    kRespawnRadius,
    kSpectatorsGenerateChunks,
    kSpreadVines,
    kWaterSourceConversion,
    kLocatorBar,
    kTickRate,  // `/tick rate`: a float's bits
    kAutosave,  // MinecraftServer.setAutoSave: `/save-off`, `/save-on`. Nothing that is kept
    // ---- more than a number
    kWorldSpawn,  // SetHeader, then a WorldSpawn (server/save/world_info.hpp): `/setworldspawn`, a new world's first
    // Where it is instead while the world border leaves it out: SetHeader, then a SpawnMoved - from the game of the dimension it
    // is in, whose border that is and whose ground (Game::tend_world_spawn). Nothing that is kept.
    kSpawnMoved,
    kOperator,  // SetHeader with the profile's UUID as its key, then an OpValue and the name: `/op`, `/deop`
    kPace,      // SetHeader, then a Pace: `/tick freeze | unfreeze | step | sprint` and their `stop`s
    // A world clock, with its index as the key: SetHeader, then a ClockWord - `/time`, a night that
    // was slept through (ServerClockManager.modifyClock). Every game has every clock and runs it by
    // itself; the game that owns it (clock_owner) is whose world.json keeps, and says how it stands
    // every twentieth tick (MailKind::kClockSync), for a game that fell behind.
    kClock,
    // The weather: SetHeader, then a WeatherWord - `/weather` (MinecraftServer.setWeatherParameters).
    // The games that can have weather (can_have_weather) take it; the others have none to set. Where that is more than one, the
    // one that advances it (weather_owner) says so too when it turns.
    kWeather,
    // Who may come in (server/access.hpp: what follows the SetHeader of each). The hub writes the files, and puts out who is in
    // another dimension than the one the command was typed in.
    kBanned,           // the profile's UUID as its key: `/ban`, `/pardon`
    kBannedIp,         // the address as its key: `/ban-ip`, `/pardon-ip`
    kWhitelisted,      // the profile's UUID as its key: `/whitelist add`, `remove`
    kUseWhitelist,     // a number: `/whitelist on`, `off`
    kReloadWhitelist,  // a number, for the hub: `/whitelist reload`. What comes of it is...
    kWhitelist,        // ...the list whole, as the hub read it: from the hub alone
    // The bars of `/bossbar` (server/custom_bars.hpp: what follows the SetHeader of each, and what its key is): that there is
    // one of an id, or none - and what is set of one, each by itself. They travel as MailKind::kBar.
    kBossBar,
    kBossBarName,
    kBossBarColor,
    kBossBarStyle,
    kBossBarValue,
    kBossBarMax,
    kBossBarVisible,
    kBossBarPlayers,
    kCount,
};

// MailKind::kSet begins with this.
struct SetHeader {
    Setting setting;
    u8 from = 0;  // the owner whose game changed it: the hub writes it as it passes the change on
    u8 pad[6] = {};
    u64 key_hi = 0, key_lo = 0;  // which, of a setting there are many of (an operator's UUID); 0 for the rest
};

// Setting::kOperator: an entry of ops.json as it is now. Followed by the profile's name.
struct OpValue {
    u8 op;     // 0: no operator any more
    u8 level;  // PermissionLevel, of one that is
    u8 bypasses_player_limit;
};

// Setting::kPace: what of the tick rate a `/tick` command writes - whether the game stands, the
// ticks it is still to step, a sprint - whole, as the game that was asked has it after the command.
// Each game counts its steps and its sprint down by itself from where it hears this (a loop later
// than the game that was asked), and what its players are told of it is `told`.
struct Pace {
    enum Told : u8 {
        kState,  // ticking_state: the rate, and whether the game stands (setFrozen: told whether it changed or not)
        kStep,   // ticking_step: the ticks it is to step
    };
    i64 scheduled_sprint_ticks;
    i64 remaining_sprint_ticks;
    i32 frozen_ticks_to_run;
    u8 frozen;
    u8 previous_frozen;
    u8 sprint_by;  // the owner whose game was asked to sprint: who says how fast it was
    u8 told;
};

// Setting::kClock: the clock as the game that changed it has it after the change.
struct ClockWord {
    i64 total_ticks;
    float partial_tick;
    float rate;
    u8 paused;
    u8 pad[7] = {};
};
// MailKind::kClockSync: a clock as its owner has it, with how many changes of it (Setting::kClock, as
// the hub passed them on) the owner had heard when it said so. A game takes it only where its own
// copy has heard as many - what is older than a change must not undo the change - has none of its
// own on the way, and is more than a second away: a copy that keeps the pace is never touched, so a
// game that is conducted counts on by itself, the same on every run.
struct ClockSync {
    u32 clock;
    u32 changes;
    ClockWord state;
};
// Setting::kSpawnMoved: MinecraftServer.effectiveRespawnData, where it is another than the world's spawn.
struct SpawnMoved {
    u8 dimension = 0;  // the one that says so: of a spawn that is in another by then it is no more
    u8 moved = 0;
    u8 pad[2] = {};
    i32 pos[3] = {0, 0, 0};
    bool operator==(const SpawnMoved&) const = default;
};
// Setting::kWeather: WeatherData, whole.
struct WeatherWord {
    i32 clear_time, rain_time, thunder_time;
    u8 raining, thundering;
    u8 pad[2] = {};
};

// An entry of ops.json (ServerOpListEntry).
struct Op {
    Uuid uuid;
    std::string name;
    u8 level;
    bool bypasses_player_limit;
};

// A game's own changes that the hub has not passed back yet: which of the hub's words it applies.
class Unheard {
  public:
    // This game has changed the setting and told the hub.
    void changed(Setting setting, u64 key_hi = 0, u64 key_lo = 0) { ++pending_[{setting, key_hi, key_lo}]; }
    // The hub's word of a setting has come; `own`: it is this game's change coming back. True: it
    // is to be applied here.
    bool heard(Setting setting, u64 key_hi, u64 key_lo, bool own) {
        if (LIKELY(pending_.empty())) return !own;
        const auto at = pending_.find({setting, key_hi, key_lo});
        if (at == pending_.end()) return !own;
        // Something of this game's is on the way: what it has is newer than this word - its own,
        // which it has applied, or another's that the hub heard first.
        if (own && --at->second == 0) pending_.erase(at);
        return false;
    }
    bool settled() const { return pending_.empty(); }
    // A change of this game's to that setting is still on its way to the hub or back.
    bool on_the_way(Setting setting, u64 key_hi = 0, u64 key_lo = 0) const {
        return pending_.contains({setting, key_hi, key_lo});
    }

  private:
    struct Key {
        Setting setting;
        u64 hi, lo;
        bool operator==(const Key&) const = default;
    };
    struct Hash {
        usize operator()(const Key& k) const { return UuidHash{}({k.hi, k.lo}) ^ static_cast<usize>(k.setting); }
    };
    // How many of each. Cold: what a player types - or, of the bars of /bossbar, a thousand lines of command blocks in one loop.
    std::unordered_map<Key, u32, Hash> pending_;
};

}  // namespace server
