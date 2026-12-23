// SPDX-License-Identifier: GPL-3.0-or-later
// CatSpawner (26.3): once a minute a cat about one of the players - where a village has more than four beds that somebody holds
// and fewer than five cats, and in a witch's hut that has none. (A custom spawner: docs/conventions/spawning.md.)
//
// The cat is finished before it is put where it goes, as vanilla has it: what its class asks of a place it asks of (0, 0, 0)
// (SpawnGroup::unplaced).
#include "server/game.hpp"

#include "server/mobs/spawning.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_SPAWNING_HPP

namespace server {

using namespace proto;
namespace poi = world::poi;
namespace sp = proto::gen::spawning;
namespace entity_type = proto::gen::entity_type;

namespace {

constexpr i32 kEvery = 1200;  // TICK_DELAY
// A cat without a mind would stand where it was put for ever: none comes before it thinks.
constexpr bool kCatsThink = gen::mobs::kMobOf[entity_type::kCat] != gen::mobs::kNoMob;
// The hut's pieces are what a chunk keeps the boxes of.
static_assert(sp::kOverrides[sp::kOverrideOf[sp::kSwampHut]][sp::kMonster].box == sp::kPieceBox);

}  // namespace

void Game::tick_cat_spawner(bool) {
    CatSpawner& s = custom_spawners_.cats;
    if (LIKELY(--s.next_tick > 0)) return;
    s.next_tick = kEvery;
    if (!kCatsThink) return;
    // ServerLevel.getRandomPlayer: of those who live, a spectator too
    u32 alive_ones = 0;
    const u32 np = static_cast<u32>(players_.size());
    for (u32 pi = 0; pi < np; ++pi) alive_ones += alive(pi);
    if (alive_ones == 0) return;
    u32 left = random_int(alive_ones), player = 0;
    for (;; ++player)
        if (alive(player) && left-- == 0) break;
    // "(8 + random.nextInt(24)) * (random.nextBoolean() ? -1 : 1)"
    const auto off = [&] {
        const i32 far = 8 + static_cast<i32>(random_int(24));
        return random() >> 63 ? -far : far;
    };
    BlockPos at{floor_int(ents_.x[player]), floor_int(ents_.y[player]), floor_int(ents_.z[player])};
    at.x = java_add(at.x, off());
    at.z = java_add(at.z, off());
    if (!chunks_about(at.x, at.z, 10) || !spawn_position_ok(entity_type::kCat, at)) return;
    const auto cats_within = [&](double xz) {
        const world::Aabb about{{at.x - xz, at.y - 8.0, at.z - xz}, {at.x + 1.0 + xz, at.y + 1.0 + 8.0, at.z + 1.0 + xz}};
        entities_in(about, village_rows_);
        return std::count_if(village_rows_.begin(), village_rows_.end(),
                             [&](u32 row) { return ents_.type[row] == entity_type::kCat; });
    };
    bool stays = false;
    if (close_to_village(at, 2)) {
        // spawnInVillage
        if (poi_.count_in_range(poi::only(poi::kHome), at, 48, poi::Occupancy::kOccupied) <= 4 || cats_within(48.0) >= 5) return;
    } else {
        // "level.structureManager().getStructureWithPieceAt(spawnPos, StructureTags.CATS_SPAWN_IN).isValid()", then spawnInHut:
        // that one is to stay ("setPersistenceRequired()")
        const world::Chunk* c = world_.find(at.x >> 4, at.z >> 4);
        const u32 x = static_cast<u32>(at.x) & 15, z = static_cast<u32>(at.z) & 15;
        bool in_hut = false;
        for (const world::StructureBox& b : world::boxes_of(*c))
            in_hut |= b.structure == sp::kSwampHut && !b.whole && b.contains(x, at.y, z);
        if (!in_hut || cats_within(16.0) != 0) return;
        stays = true;
    }
    if (ents_.full()) return;
    // spawnCat: "cat.snapTo(spawnPos, 0.0f, 0.0f)", in the middle of the block
    const u32 slot = summon(entity_type::kCat, at.x + 0.5, at.y, at.z + 0.5);
    if (slot == kNone) return;
    SpawnGroup alone;
    alone.unplaced = true;
    finalize_spawn(slot, &alone, SpawnReason::kNatural);
    if (const u32 row = ents_.by_slot(slot); stays && row != kNone) ents_.make_cold(row).bits |= entity::cold::kPersistent;
}

}  // namespace server
