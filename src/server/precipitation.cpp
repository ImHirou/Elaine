// SPDX-License-Identifier: GPL-3.0-or-later
// What the sky does to the highest block of a column: water that freezes, snow that lies down and grows, a cauldron that fills.
// Ports of (26.3):
//   ServerLevel (tickChunk, "iceandsnow"; tickPrecipitation), Biome (shouldFreeze, shouldSnow, getPrecipitationAt; how warm it is
//     somewhere: worldgen::warm_enough_to_rain), Level.getBlockRandomPos
// What a cauldron makes of what falls into it is server/blocks/cauldrons.cpp (handle_precipitation); that snow melts beside a
// light server/blocks/attached.cpp; the weather itself server/weather.cpp.
//
// Vanilla draws for every chunk that ticks, random_tick_speed times a tick, one time in forty-eight a column - under a clear sky
// as well, for water freezes in any weather - and nearly every column it looks at is one to which nothing can happen: the plains
// are nowhere cold. So the chunks to which something can are listed (sky_chunks_): where the biome is cold at some height, or a
// cauldron stands. The others are not drawn for, and of those that are listed the next to be looked at is drawn at once
// (draws_before_hit): in a world without one, and under a clear sky without a cold one, a tick asks one question.
//
// What is NOT here: the game events, ice that melts beside a light (IceBlock.randomTick: gen_game.RANDOM_TICK_GAPS).
#include "server/game.hpp"
#include "worldgen/material.hpp"

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;

namespace {

constexpr u32 kSnowMelts = 10;  // Biome.shouldFreeze, shouldSnow: "level.getBrightness(LightLayer.BLOCK, pos) < 10"
constexpr u32 kMostLayers = 8;  // SnowLayerBlock.MAX_HEIGHT

u64 chunk_key(i32 cx, i32 cz) { return (static_cast<u64>(static_cast<u32>(cx)) << 32) | static_cast<u32>(cz); }

}  // namespace

// ---------------------------------------------------------------------------- which chunks

// The chunk is among those the sky is asked about, for `why` (SkyWhy) beside whatever it is there for.
void Game::sky_chunk(i32 cx, i32 cz, u8 why) {
    const auto [at, fresh] = sky_at_.try_emplace(chunk_key(cx, cz), static_cast<u32>(sky_chunks_.size()));
    if (fresh) sky_chunks_.push_back({cx, cz, 0});
    SkyChunk& c = sky_chunks_[at->second];
    cold_chunks_ += (why & ~c.why & kSkyCold) != 0;
    c.why |= why;
}

// The chunk leaves the world.
void Game::sky_chunk_gone(i32 cx, i32 cz) {
    const auto at = sky_at_.find(chunk_key(cx, cz));
    if (at == sky_at_.end()) return;
    const u32 place = at->second;
    cold_chunks_ -= (sky_chunks_[place].why & kSkyCold) != 0;
    sky_at_.erase(at);
    if (place + 1 != sky_chunks_.size()) {
        sky_chunks_[place] = sky_chunks_.back();
        sky_at_[chunk_key(sky_chunks_[place].x, sky_chunks_[place].z)] = place;
    }
    sky_chunks_.pop_back();
}

// A chunk that has just entered the world: is it cold anywhere in it, is there a cauldron, a lightning rod? (By the palettes of
// its sections.) Which biome a block is in is asked of the cells about it, which may be the next chunk's (Game::biome_at): so the
// chunks around a cold one are listed with it.
void Game::look_at_new_chunk(const world::Chunk& c) {
    bool cold = false, cauldron = false, rod = false;
    for (u32 si = 0; si < c.sections_count; ++si) {
        const auto biome = [&](u16 id) { cold = cold || worldgen::may_freeze(id, world_.max_y(), sea_level_); };
        if (const world::BiomeSection* mixed = c.biomes ? &c.biomes[si] : nullptr; mixed && mixed->count != 0)
            for (u32 i = 0; i < mixed->count && !cold; ++i) biome(mixed->palette[i]);
        else if (!cold)
            biome(c.biome[si]);
        const auto block = [&](BlockState s) {
            const u8 kind = world::block_info_of(s).kind;
            cauldron = cauldron || kind == block_kind::kCauldron;
            rod = rod || kind == block_kind::kLightningRod;
        };
        const world::Section& s = c.sections[si];
        if (s.bits == 0) {
            block(s.single);
        } else if (s.bits == world::Section::kDirectBits) {
            for (u32 i = 0; i < world::Section::kVolume; ++i) block(s.get(i));
        } else {
            const u16* refs = s.refs();
            for (u32 i = 0; i < s.palette_len; ++i)
                if (refs[i]) block(s.palette[i]);
        }
    }
    if (rod) note_rod(c.x, c.z);
    if (cauldron) sky_chunk(c.x, c.z, kSkyCauldron);
    if (cold) sky_chunk(c.x, c.z, kSkyCold | kSkyColdItself);
    for (i32 dz = -1; dz <= 1; ++dz) {
        for (i32 dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dz == 0) continue;
            if (cold && world_.find(c.x + dx, c.z + dz)) sky_chunk(c.x + dx, c.z + dz, kSkyCold);
            if (cold || cold_chunks_ == 0) continue;
            const auto at = sky_at_.find(chunk_key(c.x + dx, c.z + dz));
            if (at != sky_at_.end() && (sky_chunks_[at->second].why & kSkyColdItself)) sky_chunk(c.x, c.z, kSkyCold);
        }
    }
}

// ---------------------------------------------------------------------------- a tick of them

// ServerLevel.tickChunk, "iceandsnow", of every chunk that is simulated: "for (i = 0; i < tickSpeed; i++) if (random.nextInt(48)
// == 0) tickPrecipitation(getBlockRandomPos(minX, 0, minZ, 15))".
void Game::tick_precipitation() {
    const bool rains = raining();
    if (LIKELY(cold_chunks_ == 0) && LIKELY(!rains || sky_chunks_.empty())) return;
    const u64 speed = static_cast<u64>(random_tick_speed_), draws = sky_chunks_.size() * speed;
    for (; settles_in_ < draws; settles_in_ += 1 + draws_before_hit(random_double(), kSettlesOneIn)) {
        const SkyChunk at = sky_chunks_[settles_in_ / speed];
        if (!rains && !(at.why & kSkyCold)) continue;
        const world::Chunk* c = world_.find(at.x, at.z);
        if (c && world_.ticks_at_random(*c)) precipitate(*c, random_column(), rains);
    }
    settles_in_ -= draws;
}

// ServerLevel.tickPrecipitation, of a column of the chunk. (The questions are asked in an order of our own, the cheap ones first:
// nothing is drawn for any of them.)
void Game::precipitate(const world::Chunk& c, u32 column, bool rains) {
    // getHeightmapPos(MOTION_BLOCKING, pos): over the highest block that stops what moves, or holds a fluid
    const BlockPos top{c.x * 16 + static_cast<i32>(column & 15), world_.min_y() + static_cast<i32>(c.motion_blocking.get(column)),
                       c.z * 16 + static_cast<i32>(column >> 4)};
    const BlockPos below{top.x, top.y - 1, top.z};
    if (below.y < world_.min_y()) return;  // (a column of nothing: neither is a place, and nothing stands on it)
    u32 asked = world::kNoId;
    const auto biome = [&] {  // "getBiome(topPos)", for all of it
        if (asked == world::kNoId) asked = biome_at(top.x, top.y, top.z);
        return static_cast<u16>(asked);
    };
    const auto cold = [&](BlockPos at) { return !worldgen::warm_enough_to_rain(biome(), at.x, at.y, at.z, sea_level_); };
    const auto dark = [&](BlockPos at) {
        return world_.light().light(world::LightEngine::kBlock, at.x, at.y, at.z) < kSnowMelts;
    };
    const auto wet = [&](i32 dx, i32 dz) { return world::holds_water(state_for_client({below.x + dx, below.y, below.z + dz})); };

    // Biome.shouldFreeze(level, belowPos): a source of water, as a block of it ("blockState.getBlock() instanceof LiquidBlock"),
    // that does not have water on all four sides.
    const BlockState under = world_.block(below.x, below.y, below.z);
    if (world::block_info_of(under).kind == block_kind::kLiquid && world::holds_water_source(under) &&
        !(wet(-1, 0) && wet(1, 0) && wet(0, -1) && wet(0, 1)) && dark(below) && cold(below))
        set_block(below, static_cast<BlockState>(gen::block::kIce));
    if (!rains) return;

    // Biome.shouldSnow(level, topPos): where what falls there is snow, on air or on snow that lies already - as far as the rule
    // has it grow. Whoever stands in a layer that is laid is lifted out of it (Block.pushEntitiesUp).
    const u32 most = std::min(static_cast<u32>(std::max(max_snow_height_, 0)), kMostLayers);
    if (most != 0 && top.y <= world_.max_y()) {
        constexpr BlockState kLayer = static_cast<BlockState>(gen::block::kSnow);  // (its first state: one layer)
        const BlockState there = world_.block(top.x, top.y, top.z);
        const bool lies = world::block_of(there) == world::block_of(kLayer);
        if ((lies || world::is_air(there)) && worldgen::has_precipitation(biome()) && dark(top) && cold(top) &&
            can_survive(kLayer, top)) {
            const u32 layers = there - kLayer + 1u;
            if (!lies) {
                set_block(top, kLayer);
            } else if (layers < most) {
                // (SnowLayerBlock.getCollisionShape: a layer less than is seen of it.)
                push_entities_up({{static_cast<double>(top.x), top.y + (layers - 1) * 0.125, static_cast<double>(top.z)},
                                  {top.x + 1.0, top.y + layers * 0.125, top.z + 1.0}});
                set_block(top, static_cast<BlockState>(there + 1));
            }
        }
    }
    // "belowState.getBlock().handlePrecipitation(...)", which only a cauldron's does anything about: rain, or snow.
    const BlockState now = world_.block(below.x, below.y, below.z);
    if (world::block_info_of(now).kind == block_kind::kCauldron && worldgen::has_precipitation(biome()))
        handle_precipitation(now, below, cold(below));
}

}  // namespace server
