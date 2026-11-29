// SPDX-License-Identifier: GPL-3.0-or-later
// GameType: the four game modes, and what each makes of a player's abilities.
#pragma once

#include <string_view>

#include "base/types.hpp"

namespace server {

enum class GameType : u8 { kSurvival = 0, kCreative = 1, kAdventure = 2, kSpectator = 3 };

inline constexpr std::string_view kGameTypeNames[] = {"survival", "creative", "adventure", "spectator"};  // by id

inline constexpr std::string_view name_of(GameType t) { return kGameTypeNames[static_cast<u8>(t)]; }

// GameType.byName(name, null): false where there is no such mode.
inline constexpr bool game_type_by_name(std::string_view name, GameType& out) {
    for (u8 i = 0; i < 4; ++i)
        if (name == kGameTypeNames[i]) {
            out = static_cast<GameType>(i);
            return true;
        }
    return false;
}

// GameType.byId: ByIdMap.continuous(..., ZERO) - an id there is no mode of is survival.
inline constexpr GameType game_type_by_id(u32 id) { return id < 4 ? static_cast<GameType>(id) : GameType::kSurvival; }

// Abilities, of what a mode decides (GameType.updatePlayerAbilities): the four flags a client is
// told (player_abilities has these bits) and mayBuild, which it is not.
struct Abilities {
    static constexpr u8 kInvulnerable = 1, kFlying = 2, kMayFly = 4, kInstabuild = 8;
    u8 flags = 0;
    bool may_build = true;
};

// A creative player goes on flying or not as it did, a spectator flies, and nobody else does.
inline constexpr Abilities abilities_of(GameType t, bool flying) {
    Abilities a;
    switch (t) {
        case GameType::kCreative:
            a.flags = Abilities::kMayFly | Abilities::kInstabuild | Abilities::kInvulnerable | (flying ? Abilities::kFlying : 0);
            break;
        case GameType::kSpectator: a.flags = Abilities::kMayFly | Abilities::kInvulnerable | Abilities::kFlying; break;
        default: break;
    }
    a.may_build = !(t == GameType::kAdventure || t == GameType::kSpectator);  // isBlockPlacingRestricted
    return a;
}

}  // namespace server
