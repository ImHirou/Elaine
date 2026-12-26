// SPDX-License-Identifier: GPL-3.0-or-later
// Which field of the game is which rule (server/game_rules.hpp), and what a change of one sets off
// (MinecraftServer.onGameRuleChanged, 26.3).
#include "server/game_rules.hpp"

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
    {&Game::advance_time_},
    {&Game::enters_nether_},
    {&Game::drowning_damage_},
    {&Game::pearls_vanish_},
    {&Game::fall_damage_},
    {&Game::fire_damage_},
    {&Game::freeze_damage_},
    {&Game::global_sound_events_},
    {&Game::immediate_respawn_},
    {&Game::keep_inventory_},
    {&Game::lava_source_conversion_},
    {nullptr, &Game::max_block_modifications_},
    {nullptr, &Game::max_command_forks_},
    {nullptr, &Game::portal_delay_creative_},
    {nullptr, &Game::portal_delay_},
    {&Game::reduced_debug_info_},
    {nullptr, &Game::respawn_radius_},
    {&Game::spectators_generate_chunks_},
    {&Game::spread_vines_},
    {&Game::water_source_conversion_},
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
    // (MinecraftServer.onGameRuleChanged: every client is told of it. None does anything with this one.)
    if (kGameRules[rule].setting == Setting::kLimitedCrafting)
        broadcast(proto::cb::GameEvent{proto::cb::GameEvent::kLimitedCrafting, value ? 1.0f : 0.0f});
    // ...whether its player waits for a click before it asks to come back,
    if (kGameRules[rule].setting == Setting::kImmediateRespawn)
        broadcast(proto::cb::GameEvent{proto::cb::GameEvent::kImmediateRespawn, value ? 1.0f : 0.0f});
    // ...what its debug screen shows: an event of each one's own player, "(byte)(value ? 22 : 23)",
    if (kGameRules[rule].setting == Setting::kReducedDebugInfo)
        for (u32 pi = 0; pi < players_.size(); ++pi)
            send(pi, proto::cb::EntityEvent{ents_.net_id(pi), value ? proto::cb::EntityEvent::kReducedDebugInfo
                                                                    : proto::cb::EntityEvent::kFullDebugInfo});
    // ...and how fast its clocks run: "broadcastAll(clockManager().createFullSyncPacket())".
    if (kGameRules[rule].setting == Setting::kAdvanceTime)
        for (u32 pi = 0; pi < players_.size(); ++pi) send_clocks(pi);
    // (A pearl asks with each of its ticks whether its owner lives - which the games it is in know by a word of the one that
    // died there, and only while the rule holds: who lies dead as it comes to hold is told of now.)
    if (kGameRules[rule].setting == Setting::kEnderPearlsVanishOnDeath && value)
        for (u32 pi = 0; pi < players_.size(); ++pi)
            if (dead_or_dying(pi)) tell_owner_died(pi);
    // (Who is asked for chunks is what the rule and each one's game mode say, whenever either changes.)
    if (kGameRules[rule].setting == Setting::kSpectatorsGenerateChunks)
        for (u32 pi = 0; pi < players_.size(); ++pi) view_asks_again(pi);
    // (The one rule that a body asks with every tick, however still it is: who rests by what it was is asked again.)
    if (kGameRules[rule].setting == Setting::kMaxEntityCramming)
        for (u32 slot = 0; slot < movers_.size(); ++slot) wake(slot);
}

}  // namespace server
