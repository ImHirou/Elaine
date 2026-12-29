// SPDX-License-Identifier: GPL-3.0-or-later
// The game rules there are (net.minecraft.world.level.gamerules.GameRules, 26.4.1): one row each, for whoever asks for a
// rule by its name - `/gamerule`, world.json, the import of a vanilla world. What the game goes by is a plain field of
// `Game` (`g.mob_griefing_`), a copy in every dimension's game; how a change of one travels is server/setting.hpp's.
//
// A new rule: a Setting among the rules', a row here in the same place, a field of `Game` in the same place of
// `Game::kRuleFields` (server/game_rules.cpp) - and everything vanilla asks it for: a rule that is told and does nothing
// is worse than none.
#pragma once

#include <limits>
#include <string_view>

#include "base/types.hpp"
#include "server/setting.hpp"

namespace server {

struct GameRuleRow {
    std::string_view name;  // GameRule.id(): its path
    Setting setting;        // what the hub and the other games hear it as
    bool flag;              // GameRuleType.BOOL; else INT
    i32 standard;           // GameRule.defaultValue()
    // What a rule that is a number may be (its IntegerArgumentType, and its codec's Codec.intRange).
    i32 least = 0, most = 1;
};
inline constexpr i32 kAnyMost = std::numeric_limits<i32>::max();
inline constexpr GameRuleRow kGameRules[] = {
    {"natural_health_regeneration", Setting::kNaturalHealthRegeneration, true, 1},
    {"advance_weather", Setting::kAdvanceWeather, true, 1},
    {"players_sleeping_percentage", Setting::kPlayersSleepingPercentage, false, 100, 0, kAnyMost},
    {"random_tick_speed", Setting::kRandomTickSpeed, false, 3, 0, kAnyMost},
    {"fire_spread_radius_around_player", Setting::kFireSpreadRadiusAroundPlayer, false, 128, -1, kAnyMost},
    {"command_blocks_work", Setting::kCommandBlocksWork, true, 1},
    {"command_block_output", Setting::kCommandBlockOutput, true, 1},
    {"send_command_feedback", Setting::kSendCommandFeedback, true, 1},
    {"log_admin_commands", Setting::kLogAdminCommands, true, 1},
    {"spawner_blocks_work", Setting::kSpawnerBlocksWork, true, 1},
    {"spawn_mobs", Setting::kSpawnMobs, true, 1},
    {"spawn_monsters", Setting::kSpawnMonsters, true, 1},
    {"player_movement_check", Setting::kPlayerMovementCheck, true, 1},
    {"elytra_movement_check", Setting::kElytraMovementCheck, true, 1},
    {"max_command_sequence_length", Setting::kMaxCommandSequenceLength, false, 65536, 0, kAnyMost},
    {"spawn_wardens", Setting::kSpawnWardens, true, 1},
    {"max_snow_accumulation_height", Setting::kMaxSnowAccumulationHeight, false, 1, 0, 8},
    {"pvp", Setting::kPvp, true, 1},
    {"mob_griefing", Setting::kMobGriefing, true, 1},
    {"universal_anger", Setting::kUniversalAnger, true, 0},
    {"forgive_dead_players", Setting::kForgiveDeadPlayers, true, 1},
    {"max_entity_cramming", Setting::kMaxEntityCramming, false, 24, 0, kAnyMost},
    {"mob_drops", Setting::kMobDrops, true, 1},
    {"block_drops", Setting::kBlockDrops, true, 1},
    {"entity_drops", Setting::kEntityDrops, true, 1},
    {"block_explosion_drop_decay", Setting::kBlockExplosionDropDecay, true, 1},
    {"mob_explosion_drop_decay", Setting::kMobExplosionDropDecay, true, 1},
    {"tnt_explosion_drop_decay", Setting::kTntExplosionDropDecay, true, 0},
    {"tnt_explodes", Setting::kTntExplodes, true, 1},
    {"projectiles_can_break_blocks", Setting::kProjectilesCanBreakBlocks, true, 1},
    {"show_death_messages", Setting::kShowDeathMessages, true, 1},
    {"raids", Setting::kRaids, true, 1},
    {"spawn_patrols", Setting::kSpawnPatrols, true, 1},
    {"spawn_phantoms", Setting::kSpawnPhantoms, true, 1},
    {"spawn_wandering_traders", Setting::kSpawnWanderingTraders, true, 1},
    {"limited_crafting", Setting::kLimitedCrafting, true, 0},
    {"show_advancement_messages", Setting::kShowAdvancementMessages, true, 1},
    {"advance_time", Setting::kAdvanceTime, true, 1},
    {"allow_entering_nether_using_portals", Setting::kAllowEnteringNetherUsingPortals, true, 1},
    {"drowning_damage", Setting::kDrowningDamage, true, 1},
    {"ender_pearls_vanish_on_death", Setting::kEnderPearlsVanishOnDeath, true, 1},
    {"fall_damage", Setting::kFallDamage, true, 1},
    {"fire_damage", Setting::kFireDamage, true, 1},
    {"freeze_damage", Setting::kFreezeDamage, true, 1},
    {"global_sound_events", Setting::kGlobalSoundEvents, true, 1},
    {"immediate_respawn", Setting::kImmediateRespawn, true, 0},
    {"keep_inventory", Setting::kKeepInventory, true, 0},
    {"lava_source_conversion", Setting::kLavaSourceConversion, true, 0},
    {"max_block_modifications", Setting::kMaxBlockModifications, false, 32768, 1, kAnyMost},
    {"max_command_forks", Setting::kMaxCommandForks, false, 65536, 0, kAnyMost},
    {"players_nether_portal_creative_delay", Setting::kPlayersNetherPortalCreativeDelay, false, 0, 0, kAnyMost},
    {"players_nether_portal_default_delay", Setting::kPlayersNetherPortalDefaultDelay, false, 80, 0, kAnyMost},
    {"reduced_debug_info", Setting::kReducedDebugInfo, true, 0},
    {"respawn_radius", Setting::kRespawnRadius, false, 10, 0, kAnyMost},
    {"spectators_generate_chunks", Setting::kSpectatorsGenerateChunks, true, 1},
    {"spread_vines", Setting::kSpreadVines, true, 1},
    {"water_source_conversion", Setting::kWaterSourceConversion, true, 1},
    {"locator_bar", Setting::kLocatorBar, true, 1},
};
inline constexpr u32 kGameRuleCount = static_cast<u32>(std::size(kGameRules));
inline constexpr u32 kFirstGameRule = static_cast<u32>(Setting::kNaturalHealthRegeneration);
static_assert(
    [] {
        for (u32 i = 0; i < kGameRuleCount; ++i)
            if (static_cast<u32>(kGameRules[i].setting) != kFirstGameRule + i) return false;
        return kFirstGameRule + kGameRuleCount == static_cast<u32>(Setting::kTickRate);
    }(),
    "a row a rule, in the order of Setting");

// The rule a setting is, by its row: kGameRuleCount for a setting that is none.
constexpr u32 game_rule_of(Setting setting) {
    const u32 i = static_cast<u32>(setting) - kFirstGameRule;
    return i < kGameRuleCount ? i : kGameRuleCount;
}
// ...and by its name, with the namespace or without: kGameRuleCount for a name there is none of.
constexpr u32 game_rule_named(std::string_view name) {
    constexpr std::string_view kSpace = "minecraft:";
    if (name.starts_with(kSpace)) name.remove_prefix(kSpace.size());
    u32 i = 0;
    while (i < kGameRuleCount && kGameRules[i].name != name) ++i;
    return i;
}
// ...and by its number in the registry `game_rule`, which has them in another order (set_game_rule): kGameRuleCount for one that
// has no row.
u32 game_rule_numbered(u32 number);
constexpr bool game_rule_takes(u32 rule, i64 value) { return value >= kGameRules[rule].least && value <= kGameRules[rule].most; }

// What a world keeps of its rules (GameRuleMap, a world's saved data): those that somebody has set. One that nobody has
// is what server.properties says of it, where that has a word for it, or as it is made.
struct KeptRules {
    i32 value[kGameRuleCount] = {};
    bool has[kGameRuleCount] = {};

    void set(u32 rule, i32 v) { value[rule] = v, has[rule] = true; }
};

}  // namespace server
