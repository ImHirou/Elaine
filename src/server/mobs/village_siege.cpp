// SPDX-License-Identifier: GPL-3.0-or-later
// VillageSiege (26.3): at midnight it is drawn whether this night is one of a siege, as one in ten is; then, until it is day,
// twenty zombies come to the first village a player is in - one every three ticks, about the place where one was found to stand.
// (A custom spawner: docs/conventions/spawning.md; what a village is: villages.md.)
//
// A zombie is finished before it is put where it goes, as vanilla has it: how hard its place is, it asks of (0, 0, 0)
// (SpawnGroup::unplaced) - so that one of a siege is seldom armed where players have lived for long. What differs is a young
// one's chicken, which vanilla looks for, or makes, about (0, 0, 0) as well: villages.md, "Where this differs from vanilla".
#include <cmath>

#include "server/game.hpp"

#include "phys/mth.hpp"
#include "server/mobs/spawning.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_SPAWNING_HPP

namespace server {

using namespace proto;
namespace sp = proto::gen::spawning;
namespace entity_type = proto::gen::entity_type;

void Game::tick_village_siege(bool enemies) {
    VillageSiege& s = custom_spawners_.siege;
    if (LIKELY(!enemies || bright_outside())) {
        s.tonight = s.set_up = false;
        return;
    }
    const u32 clock = default_clock(dim_.type);
    if (clock < kClocks && at_marker(clocks_[clock], clock, "minecraft:roll_village_siege")) s.tonight = random_int(10) == 0;
    if (LIKELY(!s.tonight)) return;
    if (!s.set_up) {
        if (!set_up_siege()) return;
        s.set_up = true;
    }
    if (s.next_spawn > 0) {
        --s.next_spawn;
        return;
    }
    s.next_spawn = 2;
    if (s.zombies > 0) {
        send_siege_zombie();
        --s.zombies;
    } else {
        s.tonight = false;
    }
}

// tryToSetupSiege: about the first player that is in a village, on a circle of thirty-two blocks, the first of ten places with a
// way in. (With none of the ten it is set up all the same: what there is to send is what the dawn kept back of the last siege,
// nearly always none, and then the night is over.)
bool Game::set_up_siege() {
    VillageSiege& s = custom_spawners_.siege;
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (players_[pi].spectator()) continue;
        const BlockPos center{floor_int(ents_.x[pi]), floor_int(ents_.y[pi]), floor_int(ents_.z[pi])};
        if (!is_village(center)) continue;
        const u32 biome = biome_at(center.x, center.y, center.z);
        if (biome < sp::kBiomes && (sp::kWithoutSieges[biome >> 6] >> (biome & 63) & 1)) continue;
        for (i32 i = 0; i < 10; ++i) {
            const double angle = static_cast<double>(random_float() * 6.2831855f);
            s.at = {center.x + floor_int(static_cast<double>(phys::mth_cos(angle) * 32.0f)), center.y,
                    center.z + floor_int(static_cast<double>(phys::mth_sin(angle) * 32.0f))};
            if (double to[3]; siege_pos(to)) {
                s.next_spawn = 0;
                s.zombies = 20;
                break;
            }
        }
        return true;
    }
    return false;
}

// findRandomSpawnPos: ten columns within eight blocks of the place, and of them the first whose top is in a village and where a
// monster could stand (Monster.checkMonsterSpawnRules).
bool Game::siege_pos(double out[3]) {
    const BlockPos about = custom_spawners_.siege.at;
    for (i32 i = 0; i < 10; ++i) {
        const i32 x = about.x + static_cast<i32>(random_int(16)) - 8, z = about.z + static_cast<i32>(random_int(16)) - 8;
        // Level.getHeight(WORLD_SURFACE, x, z): over the highest block; the bottom of the world where the chunk is not there
        const world::Chunk* c = world_.find(x >> 4, z >> 4);
        const u32 up = c ? c->world_surface.get((static_cast<u32>(x) & 15) | (static_cast<u32>(z) & 15) << 4) : 0;
        const BlockPos at{x, world_.min_y() + static_cast<i32>(up), z};
        if (!is_village(at) || !check_spawn_rules(entity_type::kZombie, SpawnReason::kEvent, at)) continue;
        out[0] = x + 0.5, out[1] = at.y, out[2] = z + 0.5;  // Vec3.atBottomCenterOf
        return true;
    }
    return false;
}

// trySpawn
void Game::send_siege_zombie() {
    double at[3];
    if (!siege_pos(at) || ents_.full()) return;
    const u32 slot = summon(entity_type::kZombie, at[0], at[1], at[2], ai::wrap_degrees(random_float() * 360.0f));
    if (slot == kNone) return;
    SpawnGroup alone;
    alone.unplaced = true;
    finalize_spawn(slot, &alone, SpawnReason::kEvent);
}

}  // namespace server
