// SPDX-License-Identifier: GPL-3.0-or-later
// PhantomSpawner.tick (net.minecraft.world.level.levelgen, 26.3): every minute or two, while it is dark, the phantoms look for
// who has not slept for three days and stands under the open sky. How long that is, is a statistic (Stats.TIME_SINCE_REST:
// Game::tick_stats), which is nought again with a sleep and a death. What a phantom does then is server/mobs/mob_phantom.cpp's.
#include <algorithm>

#include "server/dimensions.hpp"
#include "server/game.hpp"
#include "server/mobs/spawning.hpp"

namespace server {

using namespace proto;

void Game::tick_phantom_spawner(bool enemies) {
    if (!enemies || !spawn_phantoms_) return;  // (the rule spawn_phantoms)
    i32& next = custom_spawners_.phantoms.next_tick;
    if (--next > 0) return;
    next += (60 + static_cast<i32>(random_int(60))) * 20;
    const bool sky = world_.has_skylight();  // "level.dimensionType().hasSkyLight()"
    if (sky_darken_ < 5 && sky) return;
    constexpr u32 kPhantom = gen::entity_type::kPhantom;
    constexpr u32 kSleepless = 72000;  // three days
    // (What is made stands behind the players' rows: theirs stay.)
    for (u32 pi = 0; pi < static_cast<u32>(players_.size()); ++pi) {
        if (players_[pi].spectator() || (ents_.flags[pi] & entity::flag::kGone)) continue;
        const BlockPos at{floor_int(ents_.x[pi]), floor_int(ents_.y[pi]), floor_int(ents_.z[pi])};
        if (sky && (at.y < sea_level_ || !sees_sky(at))) continue;
        // "difficulty.isHarderThan(random.nextFloat() * 3.0f)"
        if (!(effective_difficulty(at) > random_float() * 3.0f)) continue;
        // "random.nextInt(Math.clamp(<the statistic>, 1, Integer.MAX_VALUE)) >= 72000": the longer, the likelier.
        const i32 awake = players_[pi].records.stats.get(stat::gen::kTimeSinceRest);
        if (random_int(static_cast<u32>(std::max(awake, 1))) < kSleepless) continue;
        BlockPos place = at;
        place.y += 20 + static_cast<i32>(random_int(15));
        place.x += -10 + static_cast<i32>(random_int(21));
        place.z += -10 + static_cast<i32>(random_int(21));
        if (!world_.find(place.x >> 4, place.z >> 4)) continue;  // (vanilla has the chunk loaded for the question)
        if (!valid_empty_spawn_block(world_.block(place.x, place.y, place.z), kPhantom)) continue;
        SpawnGroup group;
        const u32 count = 1 + random_int(static_cast<u32>(difficulty_) + 1);
        for (u32 i = 0; i < count && !ents_.full(); ++i) {
            const u32 slot = summon(kPhantom, static_cast<double>(place.x) + 0.5, static_cast<double>(place.y),
                                    static_cast<double>(place.z) + 0.5, 0.0f);
            finalize_spawn(slot, &group, SpawnReason::kNatural);
        }
    }
}

}  // namespace server
