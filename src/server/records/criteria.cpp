// SPDX-License-Identifier: GPL-3.0-or-later
// The triggers of advancements, and what each asks (docs/conventions/records.md, "Triggers").
#include "server/records/criteria.hpp"

namespace server {

void Game::Criteria::player_killed_entity(Game&, u32, u32, const DamageSource&) {}
void Game::Criteria::entity_killed_player(Game&, u32, u32, const DamageSource&) {}
void Game::Criteria::enter_block(Game&, u32, world::BlockState) {}
void Game::Criteria::inventory_changed(Game&, u32, const ItemStack&) {}
void Game::Criteria::recipe_unlocked(Game&, u32, RecipeNumber) {}
void Game::Criteria::player_hurt_entity(Game&, u32, u32, const DamageSource&, float, float, bool) {}
void Game::Criteria::entity_hurt_player(Game&, u32, const DamageSource&, float, float, bool) {}
void Game::Criteria::enchanted_item(Game&, u32, const ItemStack&, i32) {}
void Game::Criteria::filled_bucket(Game&, u32, const ItemStack&) {}
void Game::Criteria::brewed_potion(Game&, u32, i32) {}
void Game::Criteria::construct_beacon(Game&, u32, i32) {}
void Game::Criteria::used_ender_eye(Game&, u32, proto::BlockPos) {}
void Game::Criteria::summoned_entity(Game&, u32, u32) {}
void Game::Criteria::bred_animals(Game&, u32, u32, u32, u32) {}
void Game::Criteria::location(Game&, u32) {}
void Game::Criteria::slept_in_bed(Game&, u32) {}
void Game::Criteria::cured_zombie_villager(Game&, u32, u32, u32) {}
void Game::Criteria::villager_trade(Game&, u32, u32, const ItemStack&) {}
void Game::Criteria::item_durability_changed(Game&, u32, const ItemStack&, i32) {}
void Game::Criteria::levitation(Game&, u32, const double (&)[3], i32) {}
void Game::Criteria::changed_dimension(Game&, u32, u8, u8) {}
void Game::Criteria::tick(Game&, u32) {}
void Game::Criteria::tame_animal(Game&, u32, u32) {}
void Game::Criteria::placed_block(Game&, u32, proto::BlockPos, const ItemStack&) {}
void Game::Criteria::consume_item(Game&, u32, const ItemStack&) {}
void Game::Criteria::effects_changed(Game&, u32, u32) {}
void Game::Criteria::used_totem(Game&, u32, const ItemStack&) {}
void Game::Criteria::nether_travel(Game&, u32, const double (&)[3]) {}
void Game::Criteria::fishing_rod_hooked(Game&, u32, const ItemStack&, u32, u32, std::span<const ItemStack>) {}
void Game::Criteria::channeled_lightning(Game&, u32, std::span<const u32>) {}
void Game::Criteria::shot_crossbow(Game&, u32, const ItemStack&) {}
void Game::Criteria::spear_mobs(Game&, u32, i32) {}
void Game::Criteria::killed_by_arrow(Game&, u32, std::span<const u32>, const ItemStack*) {}
void Game::Criteria::hero_of_the_village(Game&, u32) {}
void Game::Criteria::voluntary_exile(Game&, u32) {}
void Game::Criteria::slide_down_block(Game&, u32, world::BlockState) {}
void Game::Criteria::bee_nest_destroyed(Game&, u32, world::BlockState, const ItemStack&, i32) {}
void Game::Criteria::target_hit(Game&, u32, u32, const double (&)[3], i32) {}
void Game::Criteria::item_used_on_block(Game&, u32, proto::BlockPos, const ItemStack&) {}
void Game::Criteria::default_block_use(Game&, u32, proto::BlockPos) {}
void Game::Criteria::any_block_use(Game&, u32, proto::BlockPos, const ItemStack&) {}
void Game::Criteria::player_generates_container_loot(Game&, u32, std::string_view) {}
void Game::Criteria::thrown_item_picked_up_by_entity(Game&, u32, const ItemStack&, u32) {}
void Game::Criteria::thrown_item_picked_up_by_player(Game&, u32, const ItemStack&, u32) {}
void Game::Criteria::player_interacted_with_entity(Game&, u32, const ItemStack&, u32) {}
void Game::Criteria::player_sheared_equipment(Game&, u32, const ItemStack&, u32) {}
void Game::Criteria::started_riding(Game&, u32) {}
void Game::Criteria::lightning_strike(Game&, u32, u32, std::span<const u32>) {}
void Game::Criteria::using_item(Game&, u32, const ItemStack&) {}
void Game::Criteria::fall_from_height(Game&, u32, const double (&)[3]) {}
void Game::Criteria::ride_entity_in_lava(Game&, u32, const double (&)[3]) {}
void Game::Criteria::kill_mob_near_sculk_catalyst(Game&, u32, u32, const DamageSource&) {}
void Game::Criteria::allay_drop_item_on_block(Game&, u32, proto::BlockPos, const ItemStack&) {}
void Game::Criteria::avoid_vibration(Game&, u32) {}
void Game::Criteria::recipe_crafted(Game&, u32, RecipeNumber, std::span<const ItemStack>) {}
void Game::Criteria::crafter_recipe_crafted(Game&, u32, RecipeNumber, std::span<const ItemStack>) {}
void Game::Criteria::fall_after_explosion(Game&, u32, const double (&)[3], u32) {}

}  // namespace server
