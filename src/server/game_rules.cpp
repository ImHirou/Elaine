// SPDX-License-Identifier: GPL-3.0-or-later
// Which field of the game is which rule (server/game_rules.hpp), and what a change of one sets off
// (MinecraftServer.onGameRuleChanged, 26.3).
#include "server/game_rules.hpp"

#include "base/log.hpp"

#include "server/game.hpp"

namespace server {

// In the order of kGameRules.
constinit const Game::RuleField Game::kRuleFields[kGameRuleCount] = {
    {&Game::natural_regeneration_},
    {&Game::advance_weather_},
    {nullptr, &Game::sleeping_percentage_},
    {nullptr, &Game::random_tick_speed_},
    {nullptr, &Game::fire_spread_radius_},
    {&Game::command_blocks_work_},
    {&Game::command_block_output_},
    {&Game::send_command_feedback_},
    {&Game::log_admin_commands_},
    {&Game::spawner_blocks_work_},
    {&Game::spawn_mobs_},
    {&Game::spawn_monsters_},
    {&Game::player_movement_check_},
    {&Game::elytra_movement_check_},
    {nullptr, &Game::max_command_sequence_length_},
    {&Game::spawn_wardens_},
    {nullptr, &Game::max_snow_height_},
    {&Game::pvp_},
    {&Game::mob_griefing_},
    {&Game::universal_anger_},
    {&Game::forgive_dead_players_},
    {nullptr, &Game::max_entity_cramming_},
    {&Game::mob_drops_},
    {&Game::block_drops_},
    {&Game::entity_drops_},
    {&Game::block_explosion_drop_decay_},
    {&Game::mob_explosion_drop_decay_},
    {&Game::tnt_explosion_drop_decay_},
    {&Game::tnt_explodes_},
    {&Game::projectiles_can_break_blocks_},
    {&Game::show_death_messages_},
    {&Game::raids_on_},
    {&Game::spawn_patrols_},
    {&Game::spawn_phantoms_},
    {&Game::spawn_wandering_traders_},
    {&Game::limited_crafting_},
    {&Game::show_advancement_messages_},
};

i32 Game::game_rule(u32 rule) const {
    const RuleField& f = kRuleFields[rule];
    DCHECK((f.flag != nullptr) == kGameRules[rule].flag);
    return f.flag ? this->*f.flag : this->*f.number;
}

// This game's copy of a rule, and what comes of it here. (That it was set is the caller's to say, and to hand to the other
// games.)
void Game::put_game_rule(u32 rule, i32 value) {
    const RuleField& f = kRuleFields[rule];
    DCHECK((f.flag != nullptr) == kGameRules[rule].flag);
    if (f.flag)
        this->*f.flag = value != 0;
    else
        this->*f.number = value;
    if (kGameRules[rule].setting == Setting::kSpawnMonsters) update_mob_spawning_flags();
    // (MinecraftServer.onGameRuleChanged: every client is told of it. None does anything with it.)
    if (kGameRules[rule].setting == Setting::kLimitedCrafting)
        broadcast(proto::cb::GameEvent{proto::cb::GameEvent::kLimitedCrafting, value ? 1.0f : 0.0f});
    if (kGameRules[rule].setting == Setting::kLimitedCrafting && value && !has_.recipe_book && dimension_ == kOverworldDimension)
        LOG_WARN(
            "the game rule limited_crafting is on, and there is no recipe book (players.recipe_book): everybody may craft "
            "everything");
    // (The one rule that a body asks with every tick, however still it is: who rests by what it was is asked again.)
    if (kGameRules[rule].setting == Setting::kMaxEntityCramming)
        for (u32 slot = 0; slot < movers_.size(); ++slot) wake(slot);
}

}  // namespace server
