// SPDX-License-Identifier: GPL-3.0-or-later
// Natural spawning: what it keeps between its steps (server/mobs/spawning.cpp, server/mobs/spawn_rules.cpp;
// docs/conventions/spawning.md).
#pragma once

#include <cmath>
#include <limits>
#include <span>
#include <vector>

#include "base/types.hpp"
#include "entity/bucketed.hpp"
#include "proto/wire.hpp"

namespace proto::gen::spawning {
struct List;
}
namespace world {
struct Chunk;
class Dimension;
struct StructureBox;
}  // namespace world

namespace server {

// EntitySpawnReason, of the reasons a rule or a class asks about.
enum class SpawnReason : u8 {
    kNatural,          // NaturalSpawner, a tick of a chunk
    kChunkGeneration,  // ...and what a chunk is made with
    kSpawner,          // a spawner (SPAWNER): no light is asked of a monster's place but what the block gives
    kConversion,       // a mob that another became (CONVERSION: Mob.convertTo)
    kOther,            // a command, an egg, a block that makes one
    kReinforcement,    // a zombie that another called when it was hurt (REINFORCEMENT: Zombie.hurtServer)
    // STRUCTURE: one a nether portal lets out, and those of a structure somebody places (`/place`). (Of one that generates they
    // are finalized with the chunk: worldgen/mobs.hpp.)
    kStructure,
    kTrialSpawner,  // a trial spawner (TRIAL_SPAWNER): a spawner, and of the light nothing is asked (ignoresLightRequirements)
    kBucket,        // who comes out of a bucket (BUCKET: MobBucketItem.spawn), of which an axolotl's class asks
    kPatrol,        // one of a patrol (PATROL: PatrolSpawner)...
    kEvent,         // ...and of a raid's wave (EVENT: Raid.joinRaid), of which a raider's class asks
    kTriggered,     // a warden that a shrieker calls up (TRIGGERED), of which its class asks
};

// SpawnUtil.Strategy: on what Game::try_spawn_mob puts somebody.
enum class SpawnStrategy : u8 {
    kLegacyIronGolem,     // LEGACY_IRON_GOLEM: something solid under air or a liquid, and no glass, leaves, ice, ...
    kOnCollider,          // ON_TOP_OF_COLLIDER: a whole top under what nothing runs into
    kOnColliderNoLeaves,  // ON_TOP_OF_COLLIDER_NO_LEAVES
};

// BlockState.isValidSpawn(level, pos, type): the predicate its block was given (server/mobs/spawn_rules.cpp).
bool valid_spawn(u16 state, u32 type);
// EntityType.isBlockDangerous(state): what hurts one of the type that stands on it or in it - fire, lava, magma, a campfire to
// what burns; a wither rose, a berry bush, a cactus, powder snow - and it is not immune to.
bool block_dangerous(u16 state, u32 type);
// NaturalSpawner.isValidEmptySpawnBlock: a mob of the type may have its feet in it.
bool valid_empty_spawn_block(u16 state, u32 type);
// "WorldgenRandom.seedSlimeChunk(chunkPos.x(), chunkPos.z(), level.getSeed(), 987234911L).nextInt(10) == 0": one chunk of ten of
// a world, by its seed, in which slimes come deep down.
bool slime_chunk(u64 seed, i32 cx, i32 cz);

// NaturalSpawner.getTopNonCollidingPos, of a dimension with a ceiling: from `y`, the top of the column, down through whatever is
// no air - the roof -, and through the air under it to the first block that is none, or to the bottom of the world: that block.
i32 under_the_roof(const world::Dimension& blocks, i32 x, i32 y, i32 z);

// NaturalSpawner.mobsAt, as far as it asks the structures: of the boxes a chunk has of them, the list that one has for the
// category instead of the biome's, at a block of the chunk (x and z within it) - an empty one, and nothing spawns there. Null:
// the biome's holds. `on_nether_bricks`: what a monster would stand on, which a fortress's come on wherever it lies in the box
// around it all; of another category it is false.
const proto::gen::spawning::List* structure_spawns(std::span<const world::StructureBox> boxes, u32 category, u32 x, i32 y, u32 z,
                                                   bool on_nether_bricks);

// The categories, a bit each, of which something may come in this chunk by itself: by the lists of its biomes and of the
// structures in it, and of these what is made here at all (a mind, its rules).
u32 natural_categories(const world::Chunk& c);

// What a mob of a type that costs something in the biome it is in weighs on the others (PotentialCalculator.PointCharge).
struct SpawnCharge {
    proto::BlockPos at;
    double charge;
};
// PotentialCalculator.getPotentialEnergyChange(pos, charge): of every charge that is there its own over how far off it is -
// without end where it is in the very block -, all of it times the new one's.
inline double potential_energy_change(std::span<const SpawnCharge> there, proto::BlockPos pos, double charge) {
    if (charge == 0.0) return 0.0;
    double sum = 0.0;
    for (const SpawnCharge& c : there) {
        const double dx = static_cast<double>(c.at.x) - pos.x, dy = static_cast<double>(c.at.y) - pos.y,
                     dz = static_cast<double>(c.at.z) - pos.z;
        const double sqr = dx * dx + dy * dy + dz * dz;  // Vec3i.distSqr
        sum += sqr == 0.0 ? std::numeric_limits<double>::infinity() : c.charge / std::sqrt(sqr);
    }
    return sum * charge;
}

// SpawnGroupData: what the first mob of a group that spawns together decides for the others. One of a kind -
// a group is of one type, and the classes that keep one do not meet (AgeableMob's, Zombie's, Spider's, Axolotl's).
struct SpawnGroup {
    enum Kind : u8 { kNone, kAgeable, kZombie, kSpider, kSchool, kTropicalFish, kAxolotl } kind = kNone;
    u8 size = 0;  // AgeableMobGroupData.groupSize
    // ...babySpawnChance: AgeableMobGroupData(true)'s; a polar bear's and a rabbit's group, 1; 0: AgeableMobGroupData(false)
    // (mob_animals.cpp)
    float baby_chance = 0.05f;
    bool baby = false;  // ZombieGroupData.isBaby
    // ZombieGroupData.canSpawnJockey: true of every one Zombie.finalizeSpawn makes, and not of who is a jockey itself
    // (mob_strider.cpp)
    bool can_spawn_jockey = true;
    // Whoever makes it finishes it before it is put where it goes (CatSpawner, VillageSiege: "finalizeSpawn(...)", then
    // "snapTo(...)"): what its class asks of the place it is at, it asks of (0, 0, 0). Asked by asks_at.
    bool unplaced = false;
    proto::BlockPos asks_at(proto::BlockPos at) const { return unplaced ? proto::BlockPos{0, 0, 0} : at; }
    i16 effect = -1;  // SpiderEffectsGroupData.effect: a mob effect's id, or none
    // HorseGroupData.variant, LlamaGroupData.variant, WolfPackData.type, RabbitGroupData.variant: every one of a herd has the
    // first one's
    i16 coat = -1;
    u8 pair[2] = {};  // AxolotlGroupData.types: each of the group is one of these two
    // SchoolSpawnGroupData.leader, as an entity handle: whom the others of a school swim behind; TropicalFishGroupData.variant
    // (mob_fish.cpp)
    u64 leader = 0;
    i32 fish = 0;
    bool full = false;  // the mob it was last given says that no other comes to it (Mob.isMaxGroupSizeReached)
};

// AbstractSchoolingFish.finalizeSpawn: whom one that is made with a group follows, by its handle - nobody (0), the first of it,
// whom the others will ("new SchoolSpawnGroupData(this)"). `self`: its own.
inline u64 school_joins(SpawnGroup& group, u64 self) {
    if (group.kind != SpawnGroup::kNone) return group.leader;
    group.kind = SpawnGroup::kSchool;
    group.leader = self;
    return 0;
}
// TropicalFish.finalizeSpawn, behind the school's: which of them it is, and what its group is from then on. A school is of one
// kind, which the first of a common one draws - and leads from there (TropicalFishGroupData). One that is of no common kind gives
// the others nothing, and ends its group ("isSchool = false").
template <class NextFloat, class NextInt>
i32 tropical_fish_joins(SpawnGroup& group, u64 self, NextFloat&& next_float, NextInt&& next_int) {
    group.full = false;
    if (group.kind == SpawnGroup::kTropicalFish) return group.fish;
    bool common = false;
    const i32 fish = entity::tropical_fish_drawn(next_float, next_int, common);
    if (common) group.kind = SpawnGroup::kTropicalFish, group.leader = self, group.fish = fish;
    group.full = !common;
    return fish;
}

// DistanceManager.naturalSpawnChunkCounter: the chunks within eight of the chunk a player is in, each with how
// many players have it so - loaded or not: their number is what the caps are measured by. An open-addressing
// table by chunk (a chunk is looked up for every mob that is counted), counted a player at a time when one
// crosses into another chunk.
class SpawnArea {
  public:
    struct Cell {
        i32 x = 0, z = 0;
        u32 players = 0;  // 0: the slot is free
        // The players near enough for it to spawn (ChunkMap.getPlayersCloseForSpawning), found once a tick
        // it is asked in: rows of Game::spawn_near_.
        u32 near_first = 0, near_count = 0;
        u64 near_tick = ~0ull;
    };

    u32 size() const { return count_; }  // getNaturalSpawnChunkCount
    std::vector<Cell>& cells() { return cells_; }

    Cell* find(i32 x, i32 z) {
        if (cells_.empty()) return nullptr;
        for (u32 i = hash(x, z) & mask_;; i = (i + 1) & mask_) {
            Cell& c = cells_[i];
            if (!c.players) return nullptr;
            if (c.x == x && c.z == z) return &c;
        }
    }

    void add(i32 x, i32 z) {
        if ((count_ + 1) * 2 > cells_.size()) grow();
        u32 i = hash(x, z) & mask_;
        for (; cells_[i].players; i = (i + 1) & mask_) {
            if (cells_[i].x == x && cells_[i].z == z) {
                ++cells_[i].players;
                return;
            }
        }
        cells_[i] = Cell{x, z, 1};
        ++count_;
    }

    void remove(i32 x, i32 z) {
        Cell* c = find(x, z);
        if (!c || --c->players) return;
        // Linear probing without tombstones: what stands behind the hole and belongs before it moves up.
        u32 hole = static_cast<u32>(c - cells_.data());
        for (u32 j = (hole + 1) & mask_; cells_[j].players; j = (j + 1) & mask_) {
            const u32 home = hash(cells_[j].x, cells_[j].z) & mask_;
            const bool stays = hole <= j ? (home > hole && home <= j) : (home > hole || home <= j);
            if (stays) continue;
            cells_[hole] = cells_[j];
            cells_[j].players = 0;
            hole = j;
        }
        --count_;
    }

  private:
    static u32 hash(i32 x, i32 z) {
        u32 h = static_cast<u32>(x) * 0x9E3779B1u ^ static_cast<u32>(z) * 0x85EBCA6Bu;
        return h ^ h >> 15;
    }
    void grow() {
        std::vector<Cell> old;
        old.swap(cells_);
        cells_.resize(old.empty() ? 1024 : old.size() * 2);
        mask_ = static_cast<u32>(cells_.size() - 1);
        for (const Cell& c : old) {
            if (!c.players) continue;
            u32 i = hash(c.x, c.z) & mask_;
            while (cells_[i].players) i = (i + 1) & mask_;
            cells_[i] = c;
        }
    }

    std::vector<Cell> cells_;
    u32 count_ = 0, mask_ = 0;
};

}  // namespace server
