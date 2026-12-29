// SPDX-License-Identifier: GPL-3.0-or-later
// Which field of the game is which rule (server/game_rules.hpp), and what a change of one sets off
// (MinecraftServer.onGameRuleChanged, 26.4.1).
#include "server/game_rules.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <utility>

#include "base/log.hpp"
#include "server/game.hpp"
#include "server/locator.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace server {

u32 game_rule_numbered(u32 number) {
    namespace jar = proto::gen::static_registry;
    static constexpr auto kRows = [] {
        std::array<u8, jar::kGameRuleCount> rows{};
        for (u32 i = 0; i < rows.size(); ++i) rows[i] = static_cast<u8>(game_rule_named(jar::kGameRuleNames[i]));
        return rows;
    }();
    // (Of the jar's this server has all but max_minecart_speed, which FeatureFlags.MINECART_IMPROVEMENTS brings.)
    static_assert(std::ranges::count_if(kRows, [](u8 row) { return row < kGameRuleCount; }) == kGameRuleCount,
                  "a row whose name the registry does not know");
    return number < kRows.size() ? kRows[number] : kGameRuleCount;
}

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
    {&Game::locator_bar_},
};

i32 Game::game_rule(u32 rule) const {
    const RuleField& f = kRuleFields[rule];
    DCHECK((f.flag != nullptr) == kGameRules[rule].flag);
    return f.flag ? this->*f.flag : this->*f.number;
}

// ...what a change of it says to a client, of one that a client hears of and no level tells it as it comes into that (login has
// all three): what the rule is now. So also to who was between two games as it was set (say_to).
void Game::tell_game_rule(u32 pi, Setting setting) {
    using proto::cb::EntityEvent;
    using proto::cb::GameEvent;
    switch (setting) {
        case Setting::kLimitedCrafting:  // (no client does anything with this one)
            return send(pi, GameEvent{GameEvent::kLimitedCrafting, limited_crafting_ ? 1.0f : 0.0f});
        case Setting::kImmediateRespawn:  // does its player wait for a click before it asks to come back?
            return send(pi, GameEvent{GameEvent::kImmediateRespawn, immediate_respawn_ ? 1.0f : 0.0f});
        case Setting::kReducedDebugInfo:  // what its debug screen shows: an event of its own player, "(byte)(value ? 22 : 23)"
            return send(pi, EntityEvent{ents_.net_id(pi),
                                        reduced_debug_info_ ? EntityEvent::kReducedDebugInfo : EntityEvent::kFullDebugInfo});
        default: return;
    }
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
    // MinecraftServer.onGameRuleChanged: every client is told of these -
    for (u32 pi = 0; pi < players_.size(); ++pi) tell_game_rule(pi, kGameRules[rule].setting);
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
    if (kGameRules[rule].setting == Setting::kLimitedCrafting && value && !has_.recipe_book && dimension_ == kOverworldDimension)
        LOG_WARN(
            "the game rule limited_crafting is on, and there is no recipe book (players.recipe_book): everybody may craft "
            "everything");
    // (The one rule that a body asks with every tick, however still it is: who rests by what it was is asked again.)
    if (kGameRules[rule].setting == Setting::kMaxEntityCramming)
        for (u32 slot = 0; slot < movers_.size(); ++slot) wake(slot);
    if (kGameRules[rule].setting == Setting::kLocatorBar) Locator::switched(*this, value != 0);
}

// ---------------------------------------------------------------------------- the screen of an operator's client

namespace {

// GameRule.serialize: "value.toString()"
std::string shown(const GameRuleRow& rule, i32 value) {
    return rule.flag ? std::string(value ? "true" : "false") : std::to_string(value);
}

// GameRule.deserialize, by the argument of the rule: all of the text, and what the rule may be. (A word in quotes is one to
// BoolArgumentType too: no client sends it, and here it is none.)
bool read_value(u32 rule, std::string_view text, i32& value) {
    if (kGameRules[rule].flag) {
        value = text == "true";
        return value || text == "false";
    }
    const char* const end = text.data() + text.size();
    const auto [p, ec] = std::from_chars(text.data(), end, value);
    return ec == std::errc() && p == end && game_rule_takes(rule, value);
}

}  // namespace

// (Said once of a player: vanilla writes a line for each such packet, and that is three bytes from anybody.)
void Game::refuse_game_rules(u32 pi, const char* what) {
    if (std::exchange(players_[pi].refused_rules, true)) return;
    LOG_WARN("Player %s tried to %s game rule values without required permissions", players_[pi].name.c_str(), what);
}

// ServerGamePacketListenerImpl.sendGameRuleValues: what every rule is, to an operator.
void Game::send_game_rules(u32 pi) {
    if (players_[pi].level < cmd::kGamemasters) return refuse_game_rules(pi, "request");
    std::vector<proto::cb::GameRuleValues::Rule> all;
    for (u32 rule = 0; rule < kGameRuleCount; ++rule)
        all.push_back({"minecraft:" + std::string(kGameRules[rule].name), shown(kGameRules[rule], game_rule(rule))});
    send(pi, proto::cb::GameRuleValues{all});
}

// handleSetGameRule: each as the command would set it - and set, and told, though it was that already ("gameRules.set(rule,
// parsedValue, this.server)"); one that is none, or is what it may not be, is passed over. Every operator reads of it, who set it
// as well (broadcastGameRuleChangeToOperators: a system message, which no rule and no colour is asked about).
void Game::on_set_game_rules(u32 pi, proto::sb::SetGameRule s) {
    if (players_[pi].level < cmd::kGamemasters) return refuse_game_rules(pi, "set");
    for (u32 n = 0; n < s.count; ++n) {
        const auto [number, text] = proto::sb::SetGameRule::next(s.entries);
        const u32 rule = game_rule_numbered(number);
        // (max_minecart_speed, which is of an experiment, and which no client is shown: "Tried to set invalid game rule" - and
        // vanilla tells the operators all the same that it is set. Here it is passed over.)
        if (rule == kGameRuleCount) continue;
        i32 value = 0;
        if (!read_value(rule, text, value)) continue;
        put_game_rule(rule, value);
        tell_hub(kGameRules[rule].setting, static_cast<i64>(value));
        text_scratch_.clear();
        text::Text::translatable("commands.gamerule.set")
            .arg(text::Text::literal(kGameRules[rule].name))
            .arg(text::Text::literal(shown(kGameRules[rule], value)))
            .encode(text_scratch_);
        scratch_.clear();
        proto::write_packet(scratch_, s_.compression_threshold,
                            proto::cb::SystemChatComponent{{text_scratch_.data, text_scratch_.len}});
        for (u32 i = 0; i < players_.size(); ++i)
            if (chat_visibility_[i] != proto::sb::ClientInformation::kChatHidden && find_op(players_[i].uuid) != kNone)
                out(i).append(scratch_.data, scratch_.len);
        tell_everyone(Tell::kOperators);
    }
}

}  // namespace server
