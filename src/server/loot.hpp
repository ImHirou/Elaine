// SPDX-License-Identifier: GPL-3.0-or-later
// A block's loot table, run: what it drops for the tool that broke it (server/loot.cpp). A function
// of what it is given - the state, the tool, the draws - so that it can be asked without a game.
#pragma once

#include "base/types.hpp"
#include "item/stack.hpp"
#include "world/block.hpp"

namespace server::loot {

// What a table of an entity asks about an entity: the one that died, who killed it, what hit it
// (LootContext.EntityTarget). Nobody: a null pointer.
struct Who {
    u32 type = 0;                        // entity type id
    bool living = false;                 // a LivingEntity: its main hand can be enchanted
    bool on_fire = false, baby = false;  // EntityFlagsPredicate
    i32 slime_size = 1;                  // AbstractCubeMob.getSize, of what has one
    u8 sheep_color = 0;                  // DyeColor, by id
    bool sheared = false;
    u8 frog_variant = 0;                        // 0 temperate, 1 warm, 2 cold
    const item::ItemStack* mainhand = nullptr;  // what it holds: asked for its enchantments
};

// LootContext, of what the tables read: for a block LootContextParams.BLOCK_STATE, TOOL, whether
// there is a THIS_ENTITY, the level at ORIGIN; for an entity THIS_ENTITY, ATTACKING_ENTITY,
// DIRECT_ATTACKING_ENTITY, DAMAGE_SOURCE (its type's tags) and whether there is a
// LAST_DAMAGE_PLAYER; and the level's random source.
struct Context {
    world::BlockState state;
    const item::ItemStack* tool;  // ItemStack.EMPTY where nobody held one
    bool entity;                  // somebody broke the block: a player, what set an explosion off
    void* user;
    world::BlockState (*block_above)(void* user, i32 dy);  // the block `dy` above the one that drops (LocationCheck)
    float (*next_float)(void* user);                       // RandomSource.nextFloat
    u32 (*next_int)(void* user, u32 bound);                // RandomSource.nextInt(bound)
    // ---- of an entity's table
    const Who* who[3] = {nullptr, nullptr, nullptr};  // this, attacker, direct attacker
    u64 damage_tags = 0;                              // gen::damage::kTag* of what it died of
    bool by_player = false;                           // LootItemKilledByPlayerCondition
};

// What a table made: so many of an item - not yet split into stacks, and nothing where the count
// is below one.
struct Drop {
    u32 item;
    i32 count;
    bool named;           // CopyComponentsFunction: the block entity's CUSTOM_NAME goes onto it
    u16 potion = 0xFFFF;  // SetPotionFunction: its POTION_CONTENTS are this potion
    i16 amplifier = -1;   // SetOminousBottleAmplifierFunction
};

inline constexpr u32 kMaxDrops = 8;  // (gen::loot::kMaxBlockDrops and kMaxEntityDrops are held to it)

// LootTable.getRandomItemsRaw of the block's table: how many of `out` were made.
u32 block_loot(const Context& ctx, Drop out[kMaxDrops]);
// ...and of the table of the entity type ctx.who[0] is of.
u32 entity_loot(const Context& ctx, Drop out[kMaxDrops]);
// ...and a table by itself (a row of gen::loot::kTables): what a click on a block gives.
u32 table_loot(const Context& ctx, u32 table, Drop out[kMaxDrops]);
extern const u32 kCarvePumpkin;  // BuiltInLootTables.CARVE_PUMPKIN: what shears take out of a pumpkin
u32 interact_table(u32 index);   // a block transform's own (gen::BlockTransform::loot), as what table_loot takes

}  // namespace server::loot
