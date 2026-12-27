// SPDX-License-Identifier: GPL-3.0-or-later
// A loot table, run: what a block drops for the tool that broke it, what a mob leaves, what a
// container holds when it is first looked into (server/items/loot.cpp). A function of what it is given -
// the state, the tool, the place, the draws - so that it can be asked without a game.
#pragma once

#include <span>
#include <string_view>
#include <vector>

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
    u32 vehicle = ~0u;                   // the type of what it sits on (EntityPredicate.VehiclePredicate); ~0: nothing
    i32 slime_size = 1;                  // AbstractCubeMob.getSize, of what has one
    u8 sheep_color = 0;                  // DyeColor, by id
    bool sheared = false;
    u8 frog_variant = 0;  // 0 temperate, 1 warm, 2 cold, 3: another, which a data pack has
    u8 variant = 0;       // its own variant: a chicken's (its registry's id), a mooshroom's (red 0, brown 1)
    const item::ItemStack* mainhand = nullptr;  // what it holds: asked for its enchantments
    i8 open_water = -1;  // a FishingHook's isOpenWaterFishing, as 0 or 1 (FishingHookPredicate); less: it is none
    i8 raider = -1;      // a Raider's (RaiderPredicate): 1 it has a raid, and 2 it is a captain, more; less than 0: it is none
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
    // ---- of a container's table (LootContextParamSets.CHEST)
    bool (*next_bool)(void* user) = nullptr;  // RandomSource.nextBoolean
    // The biome at ORIGIN, where the container stands (worldgen/biome, by name); -1: there is no
    // ORIGIN, and what asks for one does not hold, or does nothing.
    i32 biome = -1;
    // ExplorationMapFunction, past its "is there an ORIGIN": the stack as a map to what
    // gen::loot::kMaps[map] says - or as it was, where there is no such place.
    item::ItemStack (*make_map)(void* user, u32 map, const item::ItemStack& stack) = nullptr;
    // LootContext.getLuck: how lucky whoever fishes is (LootParams.withLuck) - what an entry with a quality weighs goes by it.
    // Nobody else has any: no table but the one of what is fished asks for it.
    float luck = 0.0f;
    // ADDITIONAL_COST_COMPONENT_ALLOWED: a merchant asks, and what an enchantment makes a thing dearer by is said
    // (Drop::extra_cost).
    bool priced = false;
    // EXPLOSION_RADIUS: of an explosion whose drops decay; null: there is none, and all of it survives.
    const float* explosion_radius = nullptr;
};

// What a table made: so many of an item - not yet split into stacks, and nothing where the count
// is below one.
struct Drop {
    u32 item;
    i32 count;
    bool named;                     // CopyComponentsFunction: the block entity's CUSTOM_NAME goes onto it
    u16 copies = 0, copies_at = 0;  // ...and of a head or a banner: so many of its components, their types from kRefs[copies_at]
    u8 state_property = 0;          // CopyBlockState: the block's property of this index + 1 goes into its BLOCK_STATE
    u16 potion = 0xFFFF;            // SetPotionFunction: its POTION_CONTENTS are this potion
    i16 amplifier = -1;             // SetOminousBottleAmplifierFunction
    bool dynamic = false;           // DynamicLoot: no item - what the block entity makes (a pot's sherds: Game::block_drops)
    // What else the functions of a container's table gave it - enchantments, wear, a name: one of
    // the item with those components. Empty: nothing.
    item::ItemStack shaped = {};
    // ADDITIONAL_TRADE_COST, which a merchant takes off what it sells before anybody sees it (VillagerTrade.getOffer).
    i32 extra_cost = 0;
};
// One of what a drop is, with all it carries.
item::ItemStack stack_of(const Drop& d);
// ...and all of it, behind `out`: LootTable.createStackSplitter - more than a stack holds comes as several, and of none nothing.
void split(const Drop& d, std::vector<item::ItemStack>& out);

// LootParams.Builder, of whoever draws from a table: what a row of the jar's asks of it is in Context; a table that is read while
// the server runs - a data pack's in its place - may ask for all of it (Game::Tables). Entities by their rows.
struct Params {
    static constexpr u32 kNobody = ~0u;

    bool placed = false;  // ORIGIN
    double origin[3] = {0.0, 0.0, 0.0};
    u32 self = kNobody;                     // THIS_ENTITY
    u32 target = kNobody;                   // TARGET_ENTITY
    u32 interacting = kNobody;              // INTERACTING_ENTITY
    const item::ItemStack* tool = nullptr;  // TOOL
    float luck = 0.0f;                      // withLuck

    Params& at(double x, double y, double z) {
        placed = true, origin[0] = x, origin[1] = y, origin[2] = z;
        return *this;
    }
    template <class Pos>
    Params& middle_of(const Pos& pos) {  // Vec3.atCenterOf
        return at(pos.x + 0.5, pos.y + 0.5, pos.z + 0.5);
    }
};
// InstrumentItem.create(Items.GOAT_HORN, instrument): a goat horn, of an entry of minecraft:instrument by its id.
item::ItemStack goat_horn(u32 instrument);

inline constexpr u32 kMaxDrops = 8;  // (gen::loot::kMaxBlockDrops and kMaxEntityDrops are held to it)

// LootTable.getRandomItemsRaw of the block's table: how many of `out` were made.
u32 block_loot(const Context& ctx, Drop out[kMaxDrops]);
// ...and of the table of the entity type ctx.who[0] is of.
u32 entity_loot(const Context& ctx, Drop out[kMaxDrops]);
// ...and a table by itself (a row of gen::loot::kTables): what a click on a block gives.
u32 table_loot(const Context& ctx, u32 table, Drop out[kMaxDrops]);
// Drop::copies: the types of the components a drop takes from its block entity.
std::span<const u16> copied_types(u32 at, u32 count);
extern const u32 kCarvePumpkin;                             // BuiltInLootTables.CARVE_PUMPKIN: what shears take out of a pumpkin
extern const u32 kHarvestCaveVine, kHarvestSweetBerryBush;  // ...HARVEST_*: the berries a hand picks
u32 interact_table(u32 index);  // a block transform's own (gen::BlockTransform::loot), as what table_loot takes

// LootItemFunctions.compose: the `n` functions of gen::loot::kRefs from `funcs`, on what is no table's (what a merchant sells).
// False: they left nothing of it (ItemStack.isEmpty).
bool shape(const Context& ctx, u32 funcs, u32 n, Drop& d);

// A table that fills a container ("minecraft:chests/simple_dungeon"), as what fill() takes; -1: the
// jar has none by that name.
i32 chest_table(std::string_view name);
std::string_view chest_table_name(u32 index);  // ...and the tables there are, from 0: "" past the last
bool makes_maps(u32 index);                    // one of its functions makes a map to a structure (ctx.make_map)
// LootTable.fill: what the table makes, shuffled and split, into the slots of `slots` that are
// empty - in the order the context's source says. (A stack too many is left out, as vanilla
// leaves it.) The table's functions that make a map or ask for the biome want ctx.biome and
// ctx.make_map.
void fill(const Context& ctx, u32 table, item::ItemStack* slots, u32 n);
// ...and such a table as what table_loot takes (LootTable.getRandomItems: what a brush brings out of a block).
u32 chest_table_row(u32 index);
// A table that something names by itself - one of a container's, or one a mob is dressed from ("minecraft:equipment/...":
// EquipmentTable) - as what table_loot takes; 0: the jar has none by that name that is read here.
u32 named_table(std::string_view name);
std::string_view equipment_table_name(u32 index);  // ...the ones that dress a mob, from 0: "" past the last
// LootTable.getRandomItems of such a table: its stacks in their order, none larger than its item stacks (createStackSplitter).
void table_stacks(const Context& ctx, u32 table, std::vector<item::ItemStack>& out);

// ---- choosing enchantments (EnchantmentHelper): a table's function, an enchanting table
// EnchantmentInstance: an enchantment and its level.
struct Chosen {
    u16 enchantment;
    u8 level;
};
// How many one stack is given at once. (Whether there is another is asked of half the cost each time: from the thirtieth on the
// odds are one in fifty.)
inline constexpr u32 kMostChosen = 64;
// The random source it draws from: a loot table's, an enchanting table's.
struct Draws {
    void* user;
    i32 (*next_int)(void* user, i32 bound);  // RandomSource.nextInt(bound)
    float (*next_float)(void* user);         // RandomSource.nextFloat
};
// LootTable.fill, behind what it is filled with: getAvailableSlots, shuffleAndSplitItems and setItem - `stacks`, none of them
// empty, into the slots that are, as the source says.
void spread(std::vector<item::ItemStack>&& stacks, const Draws& r, bool (*next_bool)(void* user), item::ItemStack* slots, u32 n);
// EnchantmentHelper.selectEnchantment(random, stack, cost, options): what an `item` whose ENCHANTABLE is worth `value`
// (0: it has none - nothing, and no draw) gets for `cost` levels, out of gen::loot::kLists[`list`] in its order.
// How many of `out` (kMostChosen at the most), the first chosen first.
u32 select_enchantments(const Draws& r, u32 item, u32 value, i32 cost, u32 list, Chosen* out);
// ...out of these, in their order (what a command names).
u32 select_enchantments(const Draws& r, u32 item, u32 value, i32 cost, std::span<const u16> options, Chosen* out);
// ItemStack.enchant: the higher of the level the stack has of it and this one (a book that is enchanted keeps them as
// its STORED_ENCHANTMENTS).
void enchant_stack(item::ItemStack& s, u32 enchantment, i32 level);
// SetEnchantmentsFunction, of one: that level, or that many more (`add`); nought takes it away.
void set_enchantment(item::ItemStack& s, u32 enchantment, i32 level, bool add);

// ---- what an anvil asks of an enchantment (Enchantment.definition), and of an item
bool enchantment_supports(u32 enchantment, u32 item);  // Enchantment.canEnchant: supportedItems has the item
bool enchantments_compatible(u32 a, u32 b);            // Enchantment.areCompatible: false of one and itself
u32 enchantment_max_level(u32 enchantment);
u32 enchantment_anvil_cost(u32 enchantment);
// Repairable.isValidRepairItem of the item's own REPAIRABLE: `with` is one of what mends it.
bool repairs(u32 item, u32 with);
// ItemStack.isValidRepairItem: by the stack's REPAIRABLE - what its patch says, or its item's own.
bool mends(const item::ItemStack& stack, const item::ItemStack& with);

// EnchantmentHelper.has(stack, EnchantmentEffectComponents.PREVENT_EQUIPMENT_DROP), the curse of vanishing: what dies or
// breaks with it on leaves it to nobody.
bool never_drops(const item::ItemStack& stack);

}  // namespace server::loot
