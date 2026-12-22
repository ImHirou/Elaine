// SPDX-License-Identifier: GPL-3.0-or-later
// A cart (AbstractMinecart and the seven below it): what the game keeps of one beside its row and what it shows (entity::Hull).
// server/entities/minecarts.cpp; docs/conventions/riding.md.
#pragma once

#include <memory>
#include <optional>

#include "base/types.hpp"
#include "server/blocks/block_entity.hpp"
#include "server/entities/vehicles.hpp"

namespace server {

// By entity slot (Game::carts_). A record of all seven: there are few carts, and what one kind has beside the others is small -
// but for a command block and a spawner, which are the block's own state, somewhere else.
struct Cart {
    bool on_rails = false;  // onRails
    bool flipped = false;   // flipped: it goes the other way than it looks
    // Entity.lastKnownPosition - unless it is null: not `was_somewhere` - and lastKnownSpeed: where it was as its last tick
    // began, and how far it had come since the one before (computeSpeed). A rail takes a cart no further in a tick than it lets
    // it, however much velocity it has.
    bool was_somewhere = false;
    double was_at[3] = {0, 0, 0};
    double went[3] = {0, 0, 0};
    // MinecartHopper.enabled: an activator rail with a signal shuts it.
    bool enabled = true;
    // MinecartTNT: it is on its way out (Game::explode_cart), and nothing it does itself hurts it.
    bool exploding = false;
    // MinecartFurnace.fuel and push (which way it goes by itself, as hard as it does).
    i32 fuel = 0;
    double push[3] = {0, 0, 0};
    // MinecartTNT.fuse (-1: not lit), explosionPowerBase, explosionSpeedFactor, and ignitionSource: who lit it first, if anything
    // that somebody was behind did (`lit`; 0: nobody).
    i32 fuse = -1;
    float power = 4.0f, speed_factor = 1.0f;
    bool lit = false;
    u64 lit_by = 0;  // entity::Handle
    // MinecartCommandBlock.commandBlock and lastActivated (a tickCount); MinecartSpawner.spawner. Null: of any other.
    i32 activated = 0;
    std::unique_ptr<CommandBlockState> command;
    std::unique_ptr<SpawnerState> spawner;
};

// What a tag says of one that is nobody else's to read (readAdditionalSaveData of its classes; what it does not say is as they
// have it then).
struct CartTag {
    HoldTag hold;
    u32 display = 0;  // DisplayState (0: none)
    i32 display_offset = 0;
    bool has_offset = false;
    bool flipped = false;
    bool first_tick = false;  // HasTicked - which is Entity.firstTick
    bool enabled = true;
    i32 fuel = 0;
    double push[2] = {0, 0};  // PushX, PushZ
    i32 fuse = -1;
    float power = 4.0f, speed_factor = 1.0f;
    std::optional<CommandBlockState> command;
    std::optional<SpawnerState> spawner;
};

// Which carts a detector rail asks for (Game::cart_on_rail).
enum class CartKind : u8 {
    kAny,
    kCommand,  // MinecartCommandBlock
    kHolds,    // EntitySelector.CONTAINER_ENTITY_SELECTOR
};

}  // namespace server
