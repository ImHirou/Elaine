// SPDX-License-Identifier: GPL-3.0-or-later
// What is kept of a player between two visits: where it stood, how it looked about, what it had.
//
// One file a player, `<level-name>/playerstate/<uuid>.bin` (vanilla keeps its own under
// `players/`, which an imported world brings along and this server leaves alone):
//
//     u8      version (6)
//     u8      flags: 1 on the ground, 2 flying
//     u8      the game mode (GameType's id)                              - not in version 1
//     u8      the game mode before it, + 1; 0: there was none            - not in version 1
//     f64 x3  position
//     f32 x2  yaw, pitch
//     u8      the selected hotbar slot
//     varint  n, at most inv::kSize
//     n x     a stack of the inventory, by inventory index, in the form item::read_untrusted takes
//     varint  m, then m bytes: its attributes, as entity::Attributes keeps them      - not before version 3
//     f32     health                                                                 - this and what follows
//     i16     air (Entity.airSupply)                                                   not before version 4
//     i16     the ticks it burns for yet (remainingFireTicks; negative: it does not)
//     f64     how far it has fallen (fallDistance)
//     i32     how frozen it is (ticksFrozen)
//     i32     its food (FoodData.foodLevel)                                          - this and what follows
//     f32     ...its saturation (saturationLevel)                                      not before version 5
//     f32     ...its exhaustion (exhaustionLevel)
//     i32     ...and the timer of what its food does to its health (tickTimer)
//     f32     the hits it has in store (absorptionAmount)                            - this and what follows
//     u8      k, at most the number of effects there are; then k of its effects        not before version 6
//             (LivingEntity.activeEffects, in their order), each
//               u8 the effect, u8 its amplifier, u8 how it is shown (entity::Effect::flags), i32 the ticks it
//               lasts yet (-1: for ever), u8 h (at most 16) and h x (u8, u8, i32) the same of what lies under it
//
// Big-endian, like everything else that is kept (server/persist.cpp). Ids are this data version's
// (world.json says which). The cursor and the crafting grids are not here: a player who leaves
// drops them (Player.remove), and vanilla saves before that too.
#pragma once

#include <span>

#include "base/buf.hpp"
#include "entity/effects.hpp"
#include "server/food.hpp"
#include "server/game_mode.hpp"
#include "server/inventory.hpp"

namespace server {

struct PlayerData {
    double x = 0, y = 0, z = 0;
    float yaw = 0, pitch = 0;
    bool on_ground = false;
    bool flying = false;
    // playerGameType, previousPlayerGameType; -1: the file says none (of a version before 2, the
    // first: the player is given a mode as a new one is).
    i8 mode = -1, prev_mode = -1;
    u8 selected = 0;
    ItemStack items[inv::kSize];
    std::vector<u8> attributes;  // entity::Attributes::save's bytes; none: of a version before 3
    // What a hit, the water and a fire left of it. Below 0: the file says nothing of its health
    // (of a version before 4) - it has all it may have, as one that is new.
    float health = -1.0f;
    i16 air = 300, fire = 0;
    double fall_distance = 0;
    i32 frozen = 0;
    Food food;  // FoodData; as a new one's where the file says nothing of it (of a version before 5)
    float absorption = 0.0f;
    std::vector<entity::Active> effects;  // none where the file says nothing of them (of a version before 6)
};

namespace record {
inline constexpr u8 kPlayerVersion = 6;
inline constexpr u32 kPlayerHiddenEffects = 16;      // the most that lie under one effect in a file
inline constexpr u32 kPlayerAttributeBytes = 65536;  // the most of them a file may hold
inline constexpr u8 kPlayerOnGround = 1, kPlayerFlying = 2;
}  // namespace record

void write_player(base::ByteBuf& out, const PlayerData& d);
// False: not a file this server can take a player from - another version, a place no player can
// be, bytes that are not a stack. `out` is then not to be used: a player is whole or new. A stack
// with a component this server has no reader for (any more) leaves its slot empty.
bool read_player(std::span<const u8> bytes, PlayerData& out);

}  // namespace server
