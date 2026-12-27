// SPDX-License-Identifier: GPL-3.0-or-later
// The triggers of advancements: CriteriaTriggers (docs/conventions/records.md, "Triggers").
//
// Whatever happens to a player that an advancement may ask for says so here, where vanilla's code says
// `CriteriaTriggers.X.trigger(...)` and with what it says there:
//
//     Criteria::consume_item(*this, pi, stack);          // CriteriaTriggers.CONSUME_ITEM.trigger(serverPlayer, stack)
//
// The first thing each does is a bit test (`heard`): is anything of this trigger still open for this player? For nearly everybody
// nearly always nothing is, and what a call costs then is that load - so a call may stand in a tick. What is worked out only to
// be handed over (a list, a stack that is made) stands behind the caller's own `if (Criteria::heard(...))`.
//
// Who takes part is named by rows of the entity table (kNobody: null), as they are at the moment of the call: nobody's row is
// kept. Whom vanilla still holds as an object though it is gone by then is named by what is left of it to ask: its type
// (`Victim`, `cause`). A stack is read before anything is awarded, and never after. A call
// may award: experience and recipes are given there and then; it adds no row and takes none away (experience of an advancement is
// given and not dropped). What a data pack's advancement gives besides - loot, a function, either of which may do anything - is
// owed (Game::rewards_owed_) and given at the next place where a command may run: behind the packet, the players' ticks, the
// command that this happened in.
//
// What a criterion asks is a table (tools/mcgen/gen_criteria.py; of a data pack's: server/records/asks.hpp), and conditions.hpp
// what it means. A trigger is told all that vanilla tells it, though no criterion of the jar asks for some of it.
#pragma once

#include <span>
#include <string_view>

#include "server/game.hpp"

namespace server {

struct Game::Criteria {
    static constexpr u32 kNobody = Game::kNone;

    // PlayerPredicate.lookingAt, up to whom it is asked of: whoever the look of the player in this row comes upon first, if it
    // sees them; kNobody. (A loot table's predicate asks it too: server/items/loot_level.cpp.)
    static u32 looked_at(const Game& g, u32 row, u32 types = ~0u);

    // Somebody a trigger is told of behind its death: what it was, and its row where that is there still (kNobody).
    struct Victim {
        u32 type;
        u32 row = kNobody;
    };

    static bool heard(const Game& g, u32 pi, trigger::Trigger which) { return (g.players_[pi].listens >> which & 1) != 0; }

    // ---- a trigger each, in the order of CriteriaTriggers
    static void player_killed_entity(Game& g, u32 pi, u32 entity, const DamageSource& blow);  // (pi: who killed)
    static void entity_killed_player(Game& g, u32 pi, u32 entity, const DamageSource& blow);  // (pi: who died)
    static void enter_block(Game& g, u32 pi, world::BlockState state);
    // (`look` says this, and nobody else. `whole`: those that ask for several stacks at once, or how many slots have any, are
    // asked too.)
    static void inventory_changed(Game& g, u32 pi, const ItemStack& changed, bool whole = true);
    static void recipe_unlocked(Game& g, u32 pi, RecipeNumber recipe);
    static void player_hurt_entity(Game& g, u32 pi, u32 entity, const DamageSource& source, float dealt, float taken,
                                   bool blocked);
    static void entity_hurt_player(Game& g, u32 pi, const DamageSource& source, float dealt, float taken, bool blocked);
    static void enchanted_item(Game& g, u32 pi, const ItemStack& stack, i32 levels);
    static void filled_bucket(Game& g, u32 pi, const ItemStack& bucket);
    static void brewed_potion(Game& g, u32 pi, i32 potion);  // PotionContents.potion, by its id; -1: it names none
    static void construct_beacon(Game& g, u32 pi, i32 levels);
    static void used_ender_eye(Game& g, u32 pi, proto::BlockPos stronghold);
    static void summoned_entity(Game& g, u32 pi, u32 entity);
    static void bred_animals(Game& g, u32 pi, u32 parent, u32 partner,
                             u32 child);  // (of eggs that are laid no child yet: kNobody)
    static void location(Game& g, u32 pi);
    static void slept_in_bed(Game& g, u32 pi);
    static void cured_zombie_villager(Game& g, u32 pi, u32 zombie, u32 villager);
    static void villager_trade(Game& g, u32 pi, u32 merchant, const ItemStack& bought);
    static void item_durability_changed(Game& g, u32 pi, const ItemStack& stack,
                                        i32 damage);  // (the stack before it; what its damage is now)
    static void levitation(Game& g, u32 pi, const double (&from)[3], i32 ticks);
    static void changed_dimension(Game& g, u32 pi, u8 from, u8 to);
    static void tick(Game& g, u32 pi);
    static void tame_animal(Game& g, u32 pi, u32 animal);
    static void placed_block(Game& g, u32 pi, proto::BlockPos pos, const ItemStack& tool);
    static void consume_item(Game& g, u32 pi, const ItemStack& stack);
    static void effects_changed(Game& g, u32 pi, u32 source);  // (kNobody: nobody gave it)
    static void used_totem(Game& g, u32 pi, const ItemStack& stack);
    static void nether_travel(Game& g, u32 pi, const double (&from)[3]);
    static void fishing_rod_hooked(Game& g, u32 pi, const ItemStack& rod, u32 hook, u32 hooked,
                                   std::span<const ItemStack> caught);
    static void channeled_lightning(Game& g, u32 pi, std::span<const Victim> victims);
    static void shot_crossbow(Game& g, u32 pi, const ItemStack& crossbow);
    static void spear_mobs(Game& g, u32 pi, i32 count);
    static void killed_by_arrow(Game& g, u32 pi, std::span<const Victim> victims, const ItemStack* weapon);
    static void hero_of_the_village(Game& g, u32 pi);  // RAID_WIN
    static void voluntary_exile(Game& g, u32 pi);      // RAID_OMEN
    static void slide_down_block(Game& g, u32 pi, world::BlockState state);
    static void bee_nest_destroyed(Game& g, u32 pi, world::BlockState state, const ItemStack& tool, i32 bees);
    static void target_hit(Game& g, u32 pi, u32 projectile, const double (&at)[3], i32 signal);
    static void item_used_on_block(Game& g, u32 pi, proto::BlockPos pos, const ItemStack& tool);
    static void default_block_use(Game& g, u32 pi, proto::BlockPos pos);
    static void any_block_use(Game& g, u32 pi, proto::BlockPos pos, const ItemStack& tool);
    static void player_generates_container_loot(Game& g, u32 pi, std::string_view table);  // "minecraft:chests/simple_dungeon"
    static void thrown_item_picked_up_by_entity(Game& g, u32 pi, const ItemStack& stack, u32 entity);  // (pi: who threw it)
    static void thrown_item_picked_up_by_player(Game& g, u32 pi, const ItemStack& stack, u32 thrower);
    static void player_interacted_with_entity(Game& g, u32 pi, const ItemStack& stack, u32 entity);
    static void player_sheared_equipment(Game& g, u32 pi, const ItemStack& stack, u32 entity);
    static void started_riding(Game& g, u32 pi);
    static void lightning_strike(Game& g, u32 pi, u32 bolt, std::span<const u32> bystanders);
    static void using_item(Game& g, u32 pi, const ItemStack& stack);
    static void fall_from_height(Game& g, u32 pi, const double (&from)[3]);
    static void ride_entity_in_lava(Game& g, u32 pi, const double (&from)[3]);
    static void kill_mob_near_sculk_catalyst(Game& g, u32 pi, u32 entity, const DamageSource& blow);
    static void allay_drop_item_on_block(Game& g, u32 pi, proto::BlockPos pos, const ItemStack& stack);
    static void avoid_vibration(Game& g, u32 pi);
    static void recipe_crafted(Game& g, u32 pi, RecipeNumber recipe, std::span<const ItemStack> ingredients);
    static void crafter_recipe_crafted(Game& g, u32 pi, RecipeNumber recipe, std::span<const ItemStack> ingredients);
    // (`cause`: what blew up, which is gone by then as a rule, or who called the blast; of no type: nothing.)
    static void fall_after_explosion(Game& g, u32 pi, const double (&from)[3], const Victim& cause);

    // ---- INVENTORY_CHANGED, as a menu has it: whoever changes what a player has marks its menu (Game::kMenuDirty), or tells it,
    // and is done. Every look at the menu that is open (docs/conventions/menus.md) - or at the player's own beneath it: `own` -
    // begins with this one: each slot of the player's own inventory whose stack is another than it was when it was last looked
    // at.
    static void look(Game& g, u32 pi, bool own = false);

    // Whether the criteria this thread has ask for a block that physics does not name by itself, as one that does something to
    // who is in it (phys::World::names_all).
    static bool enters_any_block();

  private:
    struct World;  // what the game answers (criteria.cpp)
};

}  // namespace server
