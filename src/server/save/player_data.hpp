// SPDX-License-Identifier: GPL-3.0-or-later
// What is kept of a player between two visits: where it stood, how it looked about, what it had.
//
// One file a player, `<level-name>/playerstate/<uuid>.bin` (vanilla keeps its own under
// `players/`, which an imported world brings along and this server leaves alone):
//
//     u8      version (23)
//     u8      the dimension it is in, by its number in a file (dimension_in_file)   - not before version 12: the overworld
//     be16    the data version whose numbers it has (world/older.hpp)                               - not before version 23
//     u8      flags: 1 on the ground, 2 flying, 4 gliding                - the last not before version 14
//     u8      the game mode (GameType's id)                              - not in version 1
//     u8      the game mode before it, + 1; 0: there was none            - not in version 1
//     f64 x3  position
//     f32 x2  yaw, pitch
//     u8      the selected hotbar slot
//     varint  n, at most inv::kSize
//     n x     a stack of the inventory, by inventory index, in the form item::read_kept takes
//     varint  m, then m bytes: its attributes, as entity::Attributes keeps them      - not before version 3
//     f32     health                                                                 - this and what follows
//     i16     air (Entity.getAirSupply)                                                   not before version 4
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
//     u8      Player.sleepCounter (SleepTimer), at most 110                          - this and what follows
//     u8      where it comes back to (ServerPlayer.respawnConfig): 0 nowhere of its     not before version 7
//             own, 1 a place, 3 a place a command forced; and of a place
//               u8 the dimension it is in, likewise (not before version 12: the overworld),
//               i32 x3 the block, f32 x2 the yaw and pitch it had there
//     i32     its level (Player.experienceLevel)                                    - this and what follows
//     f32     ...how far into it (experienceProgress), 0 to 1                         not before version 8
//     i32     ...all its experience (totalExperience)
//     i32     its score (Player.DATA_SCORE_ID)
//     u8      p, at most 32; then p of the pearls it has in the air (ServerPlayer.enderPearls:   - not before version 9
//             they leave with it and come back with it), each
//               the entity's uuid, f64 x3 where it is, f64 x3 how it moves, f32 x2 how it is turned,
//               u8 flags (1 clear of who threw it, 2 it has had a tick, 4 nothing pulls it down), the stack it is shown as
//     27 x    a stack of its ender chest (Player.enderChestInventory), by slot, as the inventory's are  - not before version 10
//     i32     the enchanting table's seed (Player.enchantmentSeed, XpSeed)                         - not before version 11
//     u8      1: it has seen the credits (ServerPlayer.seenCredits)                                 - this and what follows
//     i32     for how many ticks no portal takes it (Entity.portalCooldown)                           not before version 13
//     u8      who hurt it (LivingEntity): 1 a player that it remembers, 2 whoever hurt it last      - this and what follows
//             of the first: its uuid, i32 for how many ticks more (lastHurtByPlayerMemoryTime)        not before version 14
//             of the second: its uuid, i32 how many ticks ago (ticks_since_last_hurt_by_mob)
//     i32 x3  its warden_spawn_tracker (WardenSpawnTracker): ticks_since_last_warning, warning_level,   - not before version 15
//             cooldown_ticks
//     VarInt n + n bytes   what it sat on, if nobody else did who is a player (RootVehicle); n = 0: nothing. The version of a
//             chunk's entities and what goes with it (record::Of), the uuid of whom of them it sat on itself (Attach), then the
//             vehicle and whoever else rides it as a chunk's bytes have them (server/save/persist.cpp) not before version 16
//     u8      1: where a raid omen came of (ServerPlayer.raidOmenPosition), i32 x3 the block; 0: none  not before version 17
//     2 x     who sits on its left and on its right shoulder (ShoulderEntityLeft, ShoulderEntityRight):  - not before version 17
//             VarInt n + n bytes, the entity as vanilla's tag has it, `id` and all; n = 0: nobody
//     i32     for how many ticks it has not slept (Stats.TIME_SINCE_REST), not negative            - not before version 17
//     3 x     its statistics, its advancements, its recipe book (server/records/records.hpp):            - this and what follows
//             VarInt n + n bytes, which begin with a version of their own; n = 0: a new player's            not before version 18
//     u8      which places it keeps, a bit each: 1 where it left for the nether (ServerPlayer's entered_nether_pos), 2 where a
//             blast threw it (last_explosion_impact_pos), 4 from where its fall counts (LivingEntity's
//             current_explosion_impact_pos); then f64 x3 of each of them, in that order
//     u8      for how many ticks that last one is not to be forgotten (current_impulse_context_reset_grace_time)
//     VarInt n, at most 1024, then n x (VarInt length + bytes)   its tags (Entity.tags: `/tag`)       - not before version 19
//     VarInt e, then e x (VarInt n + n bytes)   its post effects (post_effects), an identifier each   - not before version 20
//     u8      its icon on a locator bar (LivingEntity's locator_bar_icon): 1 a style, 2 a colour;    - not before version 21
//             then of the first VarInt n + its n bytes, of the second an i32
//     u8      1: where it died last (Player.lastDeathLocation), u8 the dimension by its number, i32 x3  - not before version 22
//             the block; 0: it never did
//   (No server was released that wrote version 18 without those places: such a file is refused, as any that ends too soon.)
//
// Big-endian, like everything else that is kept (server/save/persist.cpp). Its numbers are those of the data version it says -
// what it sat on and its statistics say their own -, and become this one's as it is read. The cursor and the crafting grids are
// not here: a player who leaves drops them (Player.remove), and vanilla saves before that too.
#pragma once

#include <span>
#include <string>
#include <vector>

#include "base/buf.hpp"
#include "entity/effects.hpp"
#include "entity/identity.hpp"
#include "entity/waypoint_icon.hpp"
#include "server/game_events.hpp"
#include "server/game_mode.hpp"
#include "server/items/food.hpp"
#include "server/items/inventory.hpp"
#include "server/records/deeds.hpp"

namespace server {

struct PlayerData {
    // Which dimension it is in: the first thing after the version, so that the hub - which hands a
    // file on unread - can say whose player it is (player_dimension). kNoDimension: one that the world knows nothing of.
    u8 dimension = 0;
    double x = 0, y = 0, z = 0;
    float yaw = 0, pitch = 0;
    bool on_ground = false;
    bool flying = false;
    bool glides = false;  // LivingEntity.isFallFlying; not in a file of a version before 14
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
    // Sleep, and where it comes back to: as a new player's where the file says nothing (of a version before 7).
    u8 sleep_counter = 0;
    bool respawn_set = false, respawn_forced = false;
    u8 respawn_dimension = 0;
    i32 respawn_pos[3] = {0, 0, 0};
    float respawn_yaw = 0, respawn_pitch = 0;
    // Its experience and its score: none where the file says nothing of them (of a version before 8).
    i32 xp_level = 0, xp_total = 0, score = 0;
    float xp_progress = 0;
    // The pearls it threw that have not landed: none where the file says nothing of them (of a version before 9).
    struct Pearl {
        Uuid uuid{};
        double pos[3] = {0, 0, 0}, velocity[3] = {0, 0, 0};
        float yaw = 0, pitch = 0;
        u8 flags = 0;  // record::kPearl*
        ItemStack item;
    };
    std::vector<Pearl> pearls;
    // What its ender chest holds: nothing where the file says nothing of it (of a version before 10).
    ItemStack ender[Chest::kSlots];
    // Its enchanting table's seed; 0 where the file says nothing of it (of a version before 11) - which, as vanilla's
    // XpSeed of 0, is drawn anew when the player comes back.
    i32 enchant_seed = 0;
    // ServerPlayer's seenCredits and Entity's PortalCooldown; neither where the file says nothing of them (of a
    // version before 13).
    bool seen_credits = false;
    i32 portal_cooldown = 0;
    // LivingEntity's `last_hurt_by_player` and for how long it is that one's yet, `last_hurt_by_mob` and how many of its
    // ticks ago that was - by their UUIDs, found or not when somebody asks. Nobody, where the file says nothing of them (of a
    // version before 14).
    entity::Ref hurt_by_player, hurt_by_mob;
    i32 hurt_by_player_time = 0, hurt_by_mob_ago = 0;
    Warnings warnings;  // as a new player's where the file says nothing of them (of a version before 15)
    // What it came on and goes on, as the file has it - read where it is made again (Game::bring_vehicle). Nothing, where the
    // file says nothing of it (of a version before 16).
    std::vector<u8> vehicle;
    // ServerPlayer.raidOmenPosition. None where the file says nothing of it (of a version before 17).
    bool has_raid_omen_at = false;
    proto::BlockPos raid_omen_at{};
    // Who sits on its shoulders, left and right: the whole of each as a compound (Player::Shoulder::tag). Nobody, where the file
    // says nothing of it (of a version before 17).
    std::vector<u8> shoulders[2];
    // For how many ticks it has not slept, nor died: what the statistic time_since_rest says, which a file of version 17 has
    // alone, without the others. 0 where the file says nothing of it (of a version before 17).
    i32 since_rest = 0;
    // What is kept of what it did, each as its own class writes it (server/records/records.hpp). Nothing - a new player's -,
    // where the file says nothing of it (of a version before 18).
    std::vector<u8> stats, advancements, recipes;
    // Deeds::left_for_nether and thrown_at, and Player::impulse with its grace: none where the file says nothing of them (of a
    // version before 18).
    Deeds::Place left_for_nether, thrown_at, impulse;
    u8 impulse_grace = 0;
    // Entity.tags: each once. None where the file says nothing of them (of a version before 19).
    std::vector<std::string> tags;
    // ServerPlayer.postEffects: none where the file says nothing of them (of a version before 20).
    std::vector<std::string> post_effects;
    // LivingEntity's `locator_bar_icon`: none where the file says nothing of it (of a version before 21).
    entity::WaypointIcon icon;
    // Player.lastDeathLocation. It never died, where the file says nothing of it (of a version before 22), or names a dimension
    // that the world knows nothing of.
    bool died = false;
    u8 death_dimension = 0;
    proto::BlockPos death_at{};
    // (Not in the file.) It is not where the file has it, but in another dimension, and so is what it came on: whose clock is so
    // far ahead of the one that wrote the file (Game::begin_at_spawn).
    bool moved = false;
    i64 ahead = 0;
};

namespace record {
inline constexpr u8 kPlayerVersion = 23;
inline constexpr u32 kPlayerPearls = 32;  // the most pearls a file holds: what more there were are not kept
inline constexpr u8 kPearlLeftOwner = 1, kPearlHasBeenShot = 2, kPearlNoGravity = 4;
inline constexpr u8 kPlayerRespawnSet = 1, kPlayerRespawnForced = 2;
inline constexpr u32 kPlayerHiddenEffects = 16;      // the most that lie under one effect in a file
inline constexpr u32 kPlayerAttributeBytes = 65536;  // the most of them a file may hold
inline constexpr u32 kPlayerTags = 1024;             // MAX_ENTITY_TAG_COUNT
inline constexpr u32 kPlayerTagBytes = 32767;        // the longest one a file may hold
inline constexpr u8 kPlayerOnGround = 1, kPlayerFlying = 2, kPlayerGlides = 4;
inline constexpr u8 kPlayerHurtByPlayer = 1, kPlayerHurtByMob = 2;
inline constexpr u8 kPlayerLeftForNether = 1, kPlayerThrown = 2, kPlayerImpulse = 4;
inline constexpr u8 kPlayerIconStyle = 1, kPlayerIconColor = 2;
}  // namespace record

void write_player(base::ByteBuf& out, const PlayerData& d);
// False: not a file this server can take a player from - another version, a place no player can
// be, bytes that are not a stack. `out` is then not to be used: a player is whole or new. A stack
// with a component this server has no reader for (any more) leaves its slot empty.
bool read_player(std::span<const u8> bytes, PlayerData& out);
// The dimension a player's file says it is in, without reading the rest: for the hub, which gives
// the player to that dimension's game. The overworld, of a file that says none or cannot be read
// (its game then finds that out, and the player begins anew). kNoDimension: one that the world knows nothing of.
u32 player_dimension(std::span<const u8> bytes);
// Whether a newer version of the game wrote it than this server is of, or a newer server of this one: it is whole, and no more to
// be read than to be written over - whose it is does not come in (Hub::route).
bool player_is_newer(std::span<const u8> bytes);

}  // namespace server
