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
#include <vector>

#include "base/types.hpp"

namespace server {

enum class Setting : u8 {
    // ---- a number each (SetHeader, then an i64)
    kDifficulty,       // LevelData.getDifficulty: `/difficulty`
    kDefaultGameMode,  // MinecraftServer.getDefaultGameType: `/defaultgamemode`
    kIdleTimeout,      // DedicatedServer.playerIdleTimeout: `/setidletimeout`
    // The game rules `/gamerule` writes, by their names.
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
    kMaxCommandSequenceLength,
    kTickRate,  // `/tick rate`: a float's bits
    // ---- more than a number
    kWorldSpawn,  // SetHeader, then a WorldSpawn (server/world_info.hpp): `/setworldspawn`, a new world's first
    kOperator,    // SetHeader with the profile's UUID as its key, then an OpValue and the name: `/op`, `/deop`
    kPace,        // SetHeader, then a Pace: `/tick freeze | unfreeze | step | sprint` and their `stop`s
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

// An entry of ops.json (ServerOpListEntry).
struct Op {
    Uuid uuid;
    std::string name;
    u8 level;
    bool bypasses_player_limit;
};
// ops.json, as vanilla keeps it: [{"uuid": ..., "name": ..., "level": 4, "bypassesPlayerLimit": false}].
// No file: no operators. (server/hub.cpp: the file is the hub's.)
void load_ops(const std::string& path, std::vector<Op>& out);
void save_ops(const std::string& path, const std::vector<Op>& ops);

// A game's own changes that the hub has not passed back yet: which of the hub's words it applies.
class Unheard {
  public:
    // This game has changed the setting and told the hub.
    void changed(Setting setting, u64 key_hi = 0, u64 key_lo = 0) {
        for (Pending& p : pending_) {
            if (p.setting != setting || p.key_hi != key_hi || p.key_lo != key_lo) continue;
            ++p.count;
            return;
        }
        pending_.push_back({setting, key_hi, key_lo, 1});
    }
    // The hub's word of a setting has come; `own`: it is this game's change coming back. True: it
    // is to be applied here.
    bool heard(Setting setting, u64 key_hi, u64 key_lo, bool own) {
        for (usize i = 0; i < pending_.size(); ++i) {
            Pending& p = pending_[i];
            if (p.setting != setting || p.key_hi != key_hi || p.key_lo != key_lo) continue;
            // Something of this game's is on the way: what it has is newer than this word - its own,
            // which it has applied, or another's that the hub heard first.
            if (own && --p.count == 0) pending_.erase(pending_.begin() + static_cast<std::ptrdiff_t>(i));
            return false;
        }
        return !own;
    }
    bool settled() const { return pending_.empty(); }

  private:
    struct Pending {
        Setting setting;
        u64 key_hi, key_lo;
        u32 count;
    };
    std::vector<Pending> pending_;  // few, and cold: a command a player types
};

}  // namespace server
