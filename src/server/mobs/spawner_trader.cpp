// SPDX-License-Identifier: GPL-3.0-or-later
// WanderingTraderSpawner (net.minecraft.world.entity.npc.wanderingtrader, 26.3): once in a day, if at all, a trader comes to
// somebody of the overworld, with two llamas on its lead, and stays two days. Its state is custom_spawners.hpp's, and what of it
// is the world's is in world.json.
//
// Vanilla asks a random of the spawner's own; here it is the game's, as everywhere (docs/conventions/spawning.md).
#include <algorithm>

#include "server/game.hpp"
#include "server/mobs/class_hooks.hpp"
#include "world/poi.hpp"

#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace poi = world::poi;

namespace {
constexpr u32 kNone = entity::kNone;
constexpr i32 kTickDelay = 1200;                                      // DEFAULT_TICK_DELAY
constexpr i32 kSpawnDelay = 24000;                                    // WanderingTraderData.DEFAULT_SPAWN_DELAY
constexpr i32 kLeastChance = 25, kMostChance = 75, kChanceMore = 25;  // MIN_SPAWN_CHANCE, MAX_SPAWN_CHANCE, SPAWN_CHANCE_INCREASE
constexpr i32 kStays = 48000;                                         // "trader.setDespawnDelay(48000)"
constexpr i32 kFar = 48, kLlamasFar = 4;  // how far from the bell or the player it comes, and they from it
constexpr i32 kHomeRadius = 16;           // "trader.setHomeTo(referencePos, 16)"
}  // namespace

struct TraderVisitor;
template <>
struct ClassCode<TraderVisitor> {
    // findSpawnPositionNear: ten columns drawn about `ref`, the first whose top a trader may stand on - and its llamas come to
    // such a place too ("wanderingTraderSpawnType", for either).
    static bool place_near(Game& g, BlockPos ref, i32 radius, BlockPos& at) {
        for (u32 i = 0; i < 10; ++i) {
            const i32 x = java_add(ref.x, static_cast<i32>(g.random_int(static_cast<u32>(radius) * 2)) - radius);
            const i32 z = java_add(ref.z, static_cast<i32>(g.random_int(static_cast<u32>(radius) * 2)) - radius);
            // Level.getHeight: the first free block over the column (MOTION_BLOCKING_NO_LEAVES), and of a chunk that is not there
            // the bottom of the world, where nobody stands.
            const world::Chunk* const c = g.world_.find(x >> 4, z >> 4);
            if (!c) continue;
            const u32 column = (static_cast<u32>(x) & 15) | (static_cast<u32>(z) & 15) << 4;
            const BlockPos top{x, g.world_.min_y() + static_cast<i32>(c->motion_blocking_no_leaves.get(column)), z};
            if (!g.spawn_position_ok(gen::entity_type::kWanderingTrader, top)) continue;
            at = top;
            return true;
        }
        return false;
    }

    // hasEnoughSpace: nothing with a shape to run into in the two by three by two blocks from `at` on.
    static bool has_room(const Game& g, BlockPos at) {
        for (i32 y = at.y; y <= at.y + 2; ++y)
            for (i32 z = at.z; z <= at.z + 1; ++z)
                for (i32 x = at.x; x <= at.x + 1; ++x) {
                    bool dynamic = false;
                    const world::BlockState s = g.world_.block(x, y, z);
                    if (!world::collision_boxes(s, dynamic).empty() || dynamic) return false;
                }
        return true;
    }

    // tryToSpawnLlamaFor: one more of what it leads, near it, if there is a place.
    static void bring_llama(Game& g, u32 trader) {
        const u32 row = g.ents_.by_slot(trader);
        if (row == kNone) return;
        BlockPos at{};
        if (!place_near(g, {floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])}, kLlamasFar, at))
            return;
        const u32 llama = g.spawn_type(gen::entity_type::kTraderLlama, at, SpawnReason::kEvent);
        if (llama == kNone || g.ents_.by_slot(trader) == kNone) return;
        g.lead_to(llama, g.ents_.by_slot(trader));  // setLeashedTo(trader, true)
    }

    // spawn: true, it came - or there is nobody to come to.
    static bool come(Game& g) {
        // ServerLevel.getRandomPlayer: one of who lives, a spectator too
        u32 living = 0, who = kNone;
        const u32 np = static_cast<u32>(g.players_.size());
        for (u32 pi = 0; pi < np; ++pi) living += g.alive(pi);
        if (living == 0) return true;
        u32 nth = g.random_int(living);
        for (u32 pi = 0; pi < np && who == kNone; ++pi)
            if (g.alive(pi) && nth-- == 0) who = pi;
        if (g.random_int(10) != 0) return false;  // SPAWN_ONE_IN_X_CHANCE
        // The bell of a village within 48 blocks of that one, held by anybody or not; else to where they are.
        const BlockPos at{floor_int(g.ents_.x[who]), floor_int(g.ents_.y[who]), floor_int(g.ents_.z[who])};
        const BlockPos ref =
            g.poi_.find(poi::only(poi::kMeeting), at, kFar, poi::Occupancy::kAny, [](const auto&...) { return true; })
                .value_or(at);
        BlockPos place{};
        if (!place_near(g, ref, kFar, place) || !has_room(g, place)) return false;
        if (std::ranges::binary_search(mobs::trader::kNoneIn, g.biome_at(place.x, place.y, place.z))) return false;
        const u32 trader = g.spawn_type(gen::entity_type::kWanderingTrader, place, SpawnReason::kEvent);
        if (trader == kNone) return false;
        for (u32 i = 0; i < 2; ++i) bring_llama(g, trader);
        const u32 row = g.ents_.by_slot(trader);
        if (row == kNone) return true;
        g.trader_sent(row, kStays, ref);
        entity::Home& home = g.ents_.homes.make(trader);
        home.at[0] = ref.x, home.at[1] = ref.y, home.at[2] = ref.z;
        home.radius = kHomeRadius;
        return true;
    }
};

// tick: once in 1200 ticks the count of days goes on, and when it is out a trader is thought of - as likely each time more as it
// did not come, a quarter to three.
void Game::tick_trader_spawner(bool) {
    if (!spawn_wandering_traders_) return;
    TraderSpawner& s = custom_spawners_.trader;
    if (LIKELY(--s.tick_delay > 0)) return;
    s.tick_delay = kTickDelay;
    TraderVisits& v = s.visits;
    v.spawn_delay = java_sub(v.spawn_delay, kTickDelay);
    if (v.spawn_delay > 0) return;
    v.spawn_delay = kSpawnDelay;
    const i32 chance = v.spawn_chance;
    v.spawn_chance = std::clamp(java_add(chance, kChanceMore), kLeastChance, kMostChance);
    if (static_cast<i32>(random_int(100)) > chance) return;
    if (ClassCode<TraderVisitor>::come(*this)) v.spawn_chance = kLeastChance;
}

// EntityType.spawn(level, pos, reason): create, "snapTo(x + 0.5, y, z + 0.5, wrapDegrees(random.nextFloat() * 360.0f), 0.0f)",
// its head and its body as it is turned, finalizeSpawn, addFreshEntityWithPassengers, playAmbientSound. (Of a kind that peace
// allows: EntityType.canSpawn is the caller's.)
u32 Game::spawn_type(u32 type, BlockPos at, SpawnReason why) {
    if (ents_.full()) return kNone;
    const float yaw = ai::wrap_degrees(random_float() * 360.0f);
    const u32 slot =
        summon(type, static_cast<double>(at.x) + 0.5, static_cast<double>(at.y), static_cast<double>(at.z) + 0.5, yaw);
    if (slot == kNone) return kNone;
    finalize_spawn(slot, nullptr, why);
    const u32 row = ents_.by_slot(slot);
    if (row == kNone) return kNone;
    if (const ai::Mind* m = mind_of(slot)) play_ambient_sound(row, *m);
    return slot;
}

}  // namespace server
