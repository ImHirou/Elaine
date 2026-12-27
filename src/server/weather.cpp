// SPDX-License-Identifier: GPL-3.0-or-later
// The weather: its cycle a tick, who is told of it and when, what a command and a night that is
// slept through make of it. The cycle itself and what is kept are server/weather.hpp; what rain
// takes from the sky's light is server/clock.cpp (sky_darken).
//
// The rules are vanilla's, read from the 26.3 jar; each function names what it follows:
//   ServerLevel (advanceWeatherCycle, resetWeatherCycle, prepareWeather), Level (isRaining,
//   isThundering, getRainLevel, getThunderLevel), MinecraftServer.setWeatherParameters,
//   PlayerList.sendLevelInfo, WeatherCommand, WeatherData.
//
// A client is told two numbers, how much it rains and how much it thunders, each time one moves:
// a hundredth a tick, so a change of weather is a hundred packets of five bytes to everyone. It
// draws the sky from them. When "it rains" (above a fifth) begins or ends it is told that too - at
// which it puts its rain at none, or at all of it - and so both numbers once more.
//
// Where rain falls is Level.isRainingAt (raining_at): fire asks it (server/blocks/fire.cpp), and whatever
// burns and stands in the rain (Entity.isInRain, through phys::World).
//
// What falls and what freezes is server/precipitation.cpp, lightning server/lightning.cpp.
#include "server/game.hpp"
#include "worldgen/material.hpp"

namespace server {

using namespace proto;

// Level.precipitationAt(pos), as far as it is not NONE: it rains; the sky is open over the block (canSeeSky: the sky's light
// there is whole); nothing that stops what moves stands at its height or above (the heightmap MOTION_BLOCKING); and its biome -
// which is the answer; kNone: nothing falls there - is one that has rain, or snow.
u32 Game::falls_in(BlockPos pos) const {
    if (!raining() || !world_.has_skylight()) return kNone;
    if (world_.light().light(world::LightEngine::kSky, pos.x, pos.y, pos.z) < 15) return kNone;
    // Level.getHeight: the first free block of the column - the lowest of the world, of a chunk that is not here.
    const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
    const i32 top =
        world_.min_y() +
        (chunk ? static_cast<i32>(chunk->motion_blocking.get(static_cast<u32>(pos.x & 15) + static_cast<u32>(pos.z & 15) * 16))
               : 0);
    if (top > pos.y) return kNone;
    const u16 biome = biome_at(pos.x, pos.y, pos.z);
    return worldgen::has_precipitation(biome) ? biome : kNone;
}

// Level.isRainingAt(pos) - precipitationAt(pos) is RAIN: ...and it is warm enough at that height for it not to be snow.
bool Game::raining_at(BlockPos pos) const {
    const u32 biome = falls_in(pos);
    return biome != kNone && worldgen::warm_enough_to_rain(static_cast<u16>(biome), pos.x, pos.y, pos.z, sea_level_);
}

// ServerLevel.advanceWeatherCycle, in a game that runs: the cycle if the rule lets it go - in the game that advances it, for all
// that have weather, and those are told when it turns (weather_owner) -, the two levels a step on, and whoever is here told of
// what moved - then, when "it rains" changed, of that and of both levels once more.
void Game::tick_weather() {
    if (!has_weather_) return;  // ("if (!this.canHaveWeather())": the levels stay at none, and nobody is told anything)
    const bool was_raining = raining();
    if (advance_weather_ && weather_steps_ != 0) {
        const bool rains = weather_.raining, thunders = weather_.thundering;
        for (u32 i = 0; i < weather_steps_; ++i)
            advance_weather(weather_, [this](WeatherSpan span) { return draw_weather(span); });
        if (UNLIKELY(weathers_ > 1) && (rains != weather_.raining || thunders != weather_.thundering)) tell_weather();
    }
    const float rain_before = rain_level_, thunder_before = thunder_level_;
    thunder_level_ = weather_level(thunder_level_, weather_.thundering);
    rain_level_ = weather_level(rain_level_, weather_.raining);
    if (LIKELY(rain_before == rain_level_ && thunder_before == thunder_level_)) return;
    // A level that moved: to the players of this dimension (broadcastAll(packet, dimension())).
    if (!players_.empty()) {
        if (rain_before != rain_level_) broadcast(cb::GameEvent{cb::GameEvent::kRainLevelChange, rain_level_});
        if (thunder_before != thunder_level_) broadcast(cb::GameEvent{cb::GameEvent::kThunderLevelChange, thunder_level_});
    }
    if (was_raining == raining()) return;
    // "It rains" began or ended: to every player of the server (broadcastAll(packet)) - in the nether too.
    broadcast_all(cb::GameEvent{was_raining ? cb::GameEvent::kStopRaining : cb::GameEvent::kStartRaining, 0});
    broadcast_all(cb::GameEvent{cb::GameEvent::kRainLevelChange, rain_level_});
    broadcast_all(cb::GameEvent{cb::GameEvent::kThunderLevelChange, thunder_level_});
}

// PlayerList.sendLevelInfo, of the weather: someone who comes into the rain is told so and how
// much - the thunder as getThunderLevel has it, by the rain (the cycle sends the level itself).
// Under a sky that is clear, or not yet rainy enough, nothing: the next step of a level says it.
void Game::send_weather(u32 pi) {
    if (!raining()) return;
    send(pi, cb::GameEvent{cb::GameEvent::kStartRaining, 0});
    send(pi, cb::GameEvent{cb::GameEvent::kRainLevelChange, rain_level_});
    send(pi, cb::GameEvent{cb::GameEvent::kThunderLevelChange, thunder_level_ * rain_level_});
}

// MinecraftServer.setWeatherParameters (/weather): the thunder's timer is the rain's.
// The weather is the server's: the hub is told, and whoever can have any (Level.canHaveWeather: the overworld's game, without a
// data pack) takes it, a loop later where the command was typed elsewhere.
void Game::set_weather(i32 clear_time, i32 rain_time, bool raining, bool thundering) {
    weather_ = {clear_time, rain_time, rain_time, raining, thundering};
    tell_weather();
}
void Game::tell_weather() {
    const Weather& w = weather_;
    const WeatherWord word{w.clear_time, w.rain_time, w.thunder_time, w.raining, w.thundering, {}};
    tell_hub(Setting::kWeather, {reinterpret_cast<const u8*>(&word), sizeof word});
}

// ServerLevel.resetWeatherCycle: off, and both timers drawn anew by the next tick.
void Game::reset_weather_cycle() {
    weather_.rain_time = 0;
    weather_.raining = false;
    weather_.thunder_time = 0;
    weather_.thundering = false;
    if (UNLIKELY(weathers_ > 1)) tell_weather();  // (who advances it may be another, and the others have to hear)
}

// Entity.isInWaterOrRain: in water as of its last tick, or in the rain (isInRain) - where its feet are, or the top of its box.
bool Game::in_water_or_rain(u32 row) const {
    if (in_water(row)) return true;
    if (LIKELY(!raining())) return false;
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const BlockPos feet{floor_int(x), floor_int(y), floor_int(z)};
    return raining_at(feet) || raining_at({feet.x, floor_int(y + static_cast<double>(size_of(row).height)), feet.z});
}

}  // namespace server
