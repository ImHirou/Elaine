// SPDX-License-Identifier: GPL-3.0-or-later
// Natural spawning (docs/conventions/spawning.md): NaturalSpawner, as ServerChunkCache.tickChunks runs it -
// what there is of each category is counted, and where a category is short of its cap every chunk near
// enough to a player tries a group of mobs at a place drawn in it - and as a chunk is generated with it
// (spawnMobsForChunkGeneration). What spawns is a biome's list, or a structure's own (proto::gen::spawning); where it may, is
// server/mobs/spawn_rules.cpp's. A type spawns when it has a mind (gen_mobs.PORTED_MOBS) and its rules are entered
// (gen_spawning.RULES): the others are drawn as vanilla draws them and make nothing.
#include <bit>
#include <cmath>

#include "server/game.hpp"

#include "base/live.hpp"
#include "server/mobs/spawn_counts.hpp"
#include "server/packs/environment.hpp"
#include "world/block.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_SPAWNING_HPP

namespace server {

using namespace proto;
namespace sp = proto::gen::spawning;
namespace mobs = proto::gen::mobs;
namespace cold = entity::cold;

namespace {

constexpr i32 kAreaRadius = 8;         // NaturalSpawner.SPAWN_DISTANCE_CHUNK: DistanceManager.naturalSpawnChunkCounter
constexpr u32 kMagicNumber = 17 * 17;  // NaturalSpawner.MAGIC_NUMBER: the chunks a category's cap is the cap of
constexpr double kNearSqr = 16384.0;   // ChunkMap.playerIsCloseEnoughForSpawning: 128 blocks, from the chunk's middle
constexpr i32 kGridShift = 8;          // the players' grid: squares of 256 blocks - two reach over 128 either way

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }

// Whether a type is made at all: its rules are entered, and it has a mind - without one it would stand
// where it spawned for ever, as nothing would take it away again (Mob.checkDespawn is a mind's).
constexpr bool natural(u32 type) { return (sp::kTypes[type].flags & sp::kNatural) && mobs::kMobOf[type] != mobs::kNoMob; }

// Whether a list - a biome's, a structure's - has a type that is made.
bool has_natural(const sp::List& list) {
    for (u32 i = 0; i < list.count; ++i)
        if (natural(sp::kEntries[list.first + i].type)) return true;
    return false;
}

// MobSpawnSettings.getMobsToSpawn(category) of the biome at a place: what a chunk is made with
// (spawnMobsForChunkGeneration asks the biome alone), and what a tick spawns where no structure has a say (Game::spawns_at).
ALWAYS_INLINE const sp::List* spawns_of(u32 biome, u32 category) {
    return biome < std::size(sp::kSpawns) ? &sp::kSpawns[biome][category] : nullptr;
}

// WeightedList.getRandom's walk: the entry a draw below the weights' sum lands in.
ALWAYS_INLINE const sp::Entry& weighted(const sp::List& list, i32 drawn) {
    const sp::Entry* e = &sp::kEntries[list.first];
    for (;; ++e) {
        drawn -= e->weight;
        if (drawn < 0) return *e;
    }
}

// MobSpawnSettings.getMobSpawnCost(type) of a biome: two of the nether's say that some types cost something. Null: nothing.
ALWAYS_INLINE const sp::Cost* cost_of(u32 biome, u32 type) {
    if (biome >= std::size(sp::kCostsOf)) return nullptr;
    const sp::Costs& its = sp::kCostsOf[biome];
    for (u32 i = 0; UNLIKELY(i < its.count); ++i)
        if (const sp::Cost& c = sp::kCosts[its.first + i]; c.type == type) return &c;
    return nullptr;
}

// What a chunk is made with is drawn until a number is no less than the biome's chance, and a file may make that all but certain
// (AttributeRange.UNIT_FLOAT_EPSILON ends at 0.9999999: ten million groups a chunk, which a vanilla server tries). Here it ends
// when so many places have been tried; of a chance of a half and groups of four it is some twenty.
constexpr i32 kMostTries = 4096;

}  // namespace

LIVE_TABLE constinit const SpawnCounts* spawn_counts = nullptr;

// ---------------------------------------------------------------------------- what spawns where

u32 natural_categories(const world::Chunk& c) {
    // (Asked once of a chunk, as it comes: the lists are looked through, each as far as the first that is made.)
    u32 mask = 0, last = ~0u;
    const auto add = [&](u32 biome) {
        if (biome == last || biome >= std::size(sp::kSpawns)) return;
        last = biome;
        for (u32 cat = 0; cat < sp::kCategories; ++cat)
            if (cat != sp::kMisc && !(mask >> cat & 1) && has_natural(sp::kSpawns[biome][cat])) mask |= 1u << cat;
    };
    const u16* const biomes = c.biome_row();
    for (u32 s = 0; s < c.sections_count; ++s) {
        const world::BiomeSection* many = c.biomes ? &c.biomes[s] : nullptr;
        if (LIKELY(!many || many->count == 0))
            add(biomes[s]);
        else
            for (u32 i = 0; i < many->count; ++i) add(many->palette[i]);
    }
    for (const world::StructureBox& b : world::boxes_of(c))
        if (const u16 row = sp::kOverrideOf[b.structure()]; row != sp::kNoOverride)
            for (u32 cat = 0; cat < sp::kCategories; ++cat)
                if (cat != sp::kMisc && has_natural(sp::kOverrides[row][cat].list)) mask |= 1u << cat;
    return mask;
}

const sp::List* structure_spawns(std::span<const world::StructureBox> boxes, u32 category, u32 x, i32 y, u32 z,
                                 bool on_nether_bricks) {
    // isInNetherFortressBounds, and "NetherFortressStructure.FORTRESS_ENEMIES": the same list as its pieces have.
    if (UNLIKELY(on_nether_bricks))
        for (const world::StructureBox& b : boxes)
            if (b.structure() == sp::kFortress && b.whole() && b.contains(x, y, z))
                return &sp::kOverrides[sp::kOverrideOf[sp::kFortress]][category].list;
    // ChunkGenerator.getMobsAt: the first structure that has a list for the category and holds the place - with a piece, or with
    // the box around them all, as the list says. (Which of two that overlap is first is where the JVM put them: here it is the
    // registry's order, which the boxes are in.)
    for (const world::StructureBox& b : boxes) {
        const u16 row = sp::kOverrideOf[b.structure()];
        if (row == sp::kNoOverride) continue;
        const sp::Override& own = sp::kOverrides[row][category];
        if (own.box == (b.whole() ? sp::kWholeBox : sp::kPieceBox) && b.contains(x, y, z)) return &own.list;
    }
    return nullptr;
}

// NaturalSpawner.mobsAt: what spawns of a category at a place in the chunk `c`. Null: nothing (there is no such biome).
const sp::List* Game::spawns_at(const world::Chunk& c, u32 category, BlockPos pos, u32 biome) const {
    if (UNLIKELY(c.structure_boxes.len != 0)) {
        const bool bricks = category == sp::kMonster &&
                            world::block_of(world_.block(pos.x, pos.y - 1, pos.z)) == world::block_of(gen::block::kNetherBricks);
        const u32 x = static_cast<u32>(pos.x) & 15, z = static_cast<u32>(pos.z) & 15;
        if (const sp::List* own = structure_spawns(world::boxes_of(c), category, x, pos.y, z, bricks)) return own;
    }
    return spawns_of(spawn_row(biome), category);
}

// Where what spawns in a biome stands: at its number - but in a dimension that has a say in it, by its type or its timelines
// (packs::Environment::Type::spawn_rows).
u32 Game::spawn_row(u32 biome) const {
    if (LIKELY(spawn_rows_ == 0)) return biome;
    return biome < proto::reg::worldgen_biome::count() ? spawn_rows_ + biome : ~0u;
}

// ---------------------------------------------------------------------------- who counts, and where

// DistanceManager.addPlayer / removePlayer (Game::move_simulation's caller): the chunks within eight of the
// chunk a player is in are where mobs spawn, and their number is what the caps are measured by. (Every
// player counts for whom chunks are loaded: a spectator by the game rule spectators_generate_chunks.)
void Game::move_spawn_area(bool had, i32 old_cx, i32 old_cz, bool has, i32 cx, i32 cz) {
    if (had && has && old_cx == cx && old_cz == cz) return;
    const auto in = [](i32 x, i32 z, i32 mx, i32 mz) {
        return std::abs(x - mx) <= kAreaRadius && std::abs(z - mz) <= kAreaRadius;
    };
    if (had)
        for (i32 z = old_cz - kAreaRadius; z <= old_cz + kAreaRadius; ++z)
            for (i32 x = old_cx - kAreaRadius; x <= old_cx + kAreaRadius; ++x)
                if (!has || !in(x, z, cx, cz)) spawn_area_.remove(x, z);
    if (has)
        for (i32 z = cz - kAreaRadius; z <= cz + kAreaRadius; ++z)
            for (i32 x = cx - kAreaRadius; x <= cx + kAreaRadius; ++x)
                if (!had || !in(x, z, old_cx, old_cz)) spawn_area_.add(x, z);
}

// The players a spawn may be near - no spectator, nobody whose death is over - by the square of 256 blocks
// they stand in: who is within 128 blocks of a chunk, and who is nearest to a place, is asked of a few
// squares and not of everybody. Made anew on a tick that spawns.
void Game::build_spawn_grid() {
    const u32 np = static_cast<u32>(players_.size());
    const usize size = std::bit_ceil<usize>(std::max<usize>(16, np * 2));
    if (spawn_grid_.size() != size) spawn_grid_.assign(size, SpawnGridCell{});
    spawn_next_.resize(np);
    const u32 mask = static_cast<u32>(size - 1);
    for (u32 pi = 0; pi < np; ++pi) {
        if (players_[pi].spectator() || (ents_.flags[pi] & entity::flag::kGone)) continue;
        const i32 gx = floor_i(ents_.x[pi]) >> kGridShift, gz = floor_i(ents_.z[pi]) >> kGridShift;
        u32 i = (static_cast<u32>(gx) * 0x9E3779B1u ^ static_cast<u32>(gz) * 0x85EBCA6Bu) >> 12 & mask;
        while (spawn_grid_[i].pass == spawn_pass_ && (spawn_grid_[i].gx != gx || spawn_grid_[i].gz != gz)) i = (i + 1) & mask;
        if (spawn_grid_[i].pass != spawn_pass_) spawn_grid_[i] = {gx, gz, kNone, spawn_pass_};
        spawn_next_[pi] = spawn_grid_[i].head;
        spawn_grid_[i].head = pi;
    }
}

// The first player of a square of the grid, kNone for a square nobody is in; the next is spawn_next_'s.
u32 Game::spawn_grid_head(i32 gx, i32 gz) const {
    const u32 mask = static_cast<u32>(spawn_grid_.size() - 1);
    u32 i = (static_cast<u32>(gx) * 0x9E3779B1u ^ static_cast<u32>(gz) * 0x85EBCA6Bu) >> 12 & mask;
    for (; spawn_grid_[i].pass == spawn_pass_; i = (i + 1) & mask)
        if (spawn_grid_[i].gx == gx && spawn_grid_[i].gz == gz) return spawn_grid_[i].head;
    return kNone;
}

// ChunkMap.getPlayersCloseForSpawning: the players within 128 blocks of the middle of a chunk, flat. Found
// once a tick a chunk that is asked about (LocalMobCapCalculator.playersNearChunk).
void Game::spawn_near(SpawnArea::Cell& cell) {
    if (cell.near_tick == spawn_pass_) return;
    cell.near_tick = spawn_pass_;
    cell.near_first = static_cast<u32>(spawn_near_.size());
    const i32 bx = cell.x * 16 + 8, bz = cell.z * 16 + 8;
    for (i32 gz = (bz - 128) >> kGridShift; gz <= (bz + 128) >> kGridShift; ++gz) {
        for (i32 gx = (bx - 128) >> kGridShift; gx <= (bx + 128) >> kGridShift; ++gx) {
            for (u32 pi = spawn_grid_head(gx, gz); pi != kNone; pi = spawn_next_[pi]) {
                const double dx = static_cast<double>(bx) - ents_.x[pi], dz = static_cast<double>(bz) - ents_.z[pi];
                if (dx * dx + dz * dz < kNearSqr) spawn_near_.push_back(pi);
            }
        }
    }
    cell.near_count = static_cast<u32>(spawn_near_.size()) - cell.near_first;
}

// "level.getNearestPlayer(x, y, z, -1.0, false)": how far, squared, the nearest player that is no spectator
// is - below nought where there is none. The squares around the place hold whoever is within 256 blocks;
// with nobody that near, everybody is asked.
double Game::nearest_spawn_player(double x, double y, double z) const {
    double best = -1.0;
    const auto look = [&](u32 pi) {
        const double dx = ents_.x[pi] - x, dy = ents_.y[pi] - y, dz = ents_.z[pi] - z;
        const double d = dx * dx + dy * dy + dz * dz;
        if (best < 0.0 || d < best) best = d;
    };
    const i32 cx = floor_i(x) >> kGridShift, cz = floor_i(z) >> kGridShift;
    for (i32 gz = cz - 1; gz <= cz + 1; ++gz)
        for (i32 gx = cx - 1; gx <= cx + 1; ++gx)
            for (u32 pi = spawn_grid_head(gx, gz); pi != kNone; pi = spawn_next_[pi]) look(pi);
    if (LIKELY(best >= 0.0 && best <= 256.0 * 256.0)) return best;
    for (u32 pi = 0; pi < players_.size(); ++pi)
        if (!players_[pi].spectator() && !(ents_.flags[pi] & entity::flag::kGone)) look(pi);
    return best;
}

// ---------------------------------------------------------------------------- a tick

// ServerChunkCache.tickChunks, of what is NaturalSpawner's: its state, the categories that may spawn, and
// every chunk that spawns - before the chunks' own ticks (the snow, the random ticks).
void Game::tick_spawning() {
    if (spawn_area_.size() == 0) return;
    ++spawn_pass_;
    spawn_near_.clear();
    build_spawn_grid();
    count_inhabited();
    if (!spawn_mobs_) return;
    // (By the option mobs.spawn_every only every so manieth tick has a round of it.)
    const Options& how = s_.options;
    const u64 every = static_cast<u64>(how.mobs.spawn_every);
    if (UNLIKELY(every != 1) && time_ % every != 0) return;
    // NaturalSpawner.createState: what there is of each category - of everything but a mob that is to stay
    // (isPersistenceRequired; requiresCustomPersistence: one that rides, one on a lead, an enderman that carries a block, a
    // raider of a raid). Counted, not kept: a tag makes a mob persistent, and takes it back, wherever it likes.
    u32 counts[sp::kCategories] = {};
    const u32 np = static_cast<u32>(players_.size()), n = static_cast<u32>(ents_.size());
    const auto category_of = [&](u32 row) -> u32 {
        const sp::Type& t = sp::kTypes[ents_.type[row]];
        if (t.category == sp::kMisc) return sp::kMisc;
        if (t.flags & sp::kMob) {
            if (persistent(row)) return sp::kMisc;
        }
        return t.category;
    };
    for (u32 row = np; row < n; ++row) ++counts[category_of(row)];
    // NaturalSpawner.getFilteredSpawningCategories: no enemy where the rules keep them out, what is persistent
    // (the animals) on one tick in four hundred, and nothing that is at its cap - seventy monsters to 289
    // chunks, as many more or fewer as there are chunks about the players. (So many by the options mobs.caps, which are
    // vanilla's unless somebody says otherwise. And of fewer rounds than one a tick the first of each four hundred ticks is that
    // of the animals.)
    const u32 most[sp::kCategories] = {static_cast<u32>(how.mobs.caps.monster),
                                       static_cast<u32>(how.mobs.caps.creature),
                                       static_cast<u32>(how.mobs.caps.ambient),
                                       static_cast<u32>(how.mobs.caps.axolotls),
                                       static_cast<u32>(how.mobs.caps.underground_water_creature),
                                       static_cast<u32>(how.mobs.caps.water_creature),
                                       static_cast<u32>(how.mobs.caps.water_ambient),
                                       0};
    static_assert(sp::kMonster == 0 && sp::kCreature == 1 && sp::kAmbient == 2 && sp::kAxolotls == 3 &&
                  sp::kUndergroundWaterCreature == 4 && sp::kWaterCreature == 5 && sp::kWaterAmbient == 6 && sp::kMisc == 7);
    if (UNLIKELY(places_ != nullptr)) {
        spawn_rows_ = places_->spawn_rows();
        if (spawn_rows_)
            spawn_categories_ |= ((1u << sp::kCategories) - 1) & ~(1u << sp::kMisc);  // (what an hour brings no chunk says)
    }
    const bool enemies = spawn_enemies_;
    const bool persistent = time_ % 400 < every;
    u32 open = 0;
    for (u32 c = 0; c < sp::kCategories; ++c) {
        const sp::Category& cat = sp::kCategory[c];
        if (!(spawn_categories_ >> c & 1)) continue;  // (nothing would ever fill it)
        if ((!enemies && !cat.friendly) || (!persistent && cat.persistent)) continue;
        if (counts[c] >= most[c] * spawn_area_.size() / kMagicNumber) continue;
        open |= 1u << c;
    }
    if (LIKELY(!open)) return;
    spawn_first_new_ = n;  // (spawn_energy: who is here as the tick begins)
    spawn_charges_known_ = false;

    // LocalMobCapCalculator: of the categories that are open, how many each player has near - a mob counts
    // for every player within 128 blocks of its chunk.
    spawn_local_.assign(static_cast<usize>(np) * sp::kCategories, 0);
    const auto add_mob = [&](i32 cx, i32 cz, u32 category) {
        SpawnArea::Cell* cell = spawn_area_.find(cx, cz);
        if (!cell) return;
        spawn_near(*cell);
        for (u32 k = 0; k < cell->near_count; ++k) ++spawn_local_[spawn_near_[cell->near_first + k] * sp::kCategories + category];
    };
    for (u32 row = np; row < n; ++row) {
        const u32 c = category_of(row);
        if ((open >> c & 1) && (sp::kTypes[ents_.type[row]].flags & sp::kMob))
            add_mob(chunk_of(ents_.x[row]), chunk_of(ents_.z[row]), c);
    }

    // ChunkMap.collectSpawningChunks and "Util.shuffle(spawningChunks, level.random)": every chunk of the
    // area that ticks and has a player near, in an order that is another every tick. The order decides who
    // has the last places under a player's cap, and nothing else - so the table is walked by a stride drawn
    // for the tick, which visits each slot once, where a shuffle would be a draw and a swap a chunk.
    std::vector<SpawnArea::Cell>& cells = spawn_area_.cells();
    const u32 mask = static_cast<u32>(cells.size() - 1);
    const u32 stride = static_cast<u32>(random()) | 1u, offset = static_cast<u32>(random());
    const i32 min_y = world_.min_y();
    for (u32 k = 0; k <= mask; ++k) {
        SpawnArea::Cell& cell = cells[(k * stride + offset) & mask];
        if (!cell.players) continue;
        world::Chunk* chunk = world_.find(cell.x, cell.z);
        if (!chunk || !chunk->ticking) continue;  // "holder.getTickingChunk() == null"
        spawn_near(cell);
        if (!cell.near_count) continue;  // anyPlayerCloseEnoughForSpawningInternal
        // ServerChunkCache.tickSpawningChunk. (Its "chunk.incrementInhabitedTime()": count_inhabited.)
        // ServerLevel.canSpawnEntitiesInChunk: it ticks its entities, and all of it is within the world border.
        if (!chunk->sim_refs || UNLIKELY(!world_.border().within_chunk(chunk->x, chunk->z))) continue;
        for (u32 left = open; left; left &= left - 1) {
            const u32 c = static_cast<u32>(std::countr_zero(left));
            // SpawnState.canSpawnForCategoryLocal: a player near the chunk who has fewer than a cap of them.
            bool room = false;
            for (u32 i = 0; i < cell.near_count && !room; ++i)
                room = spawn_local_[spawn_near_[cell.near_first + i] * sp::kCategories + c] < most[c];
            if (!room) continue;
            // NaturalSpawner.spawnCategoryForChunk, getRandomPosWithin: a column of the chunk, and a height
            // in it from the bottom of the world to one over its highest block.
            const i32 x = chunk->x * 16 + static_cast<i32>(random_int(16)), z = chunk->z * 16 + static_cast<i32>(random_int(16));
            const u32 top = chunk->world_surface_at((static_cast<u32>(x) & 15) | (static_cast<u32>(z) & 15) << 4);
            const i32 y = min_y + static_cast<i32>(random_int(top + 1));
            if (y < min_y + 1) continue;
            spawn_category_at(c, *chunk, {x, y, z});
        }
    }
}

// "chunk.incrementInhabitedTime()" (ServerChunkCache.tickSpawningChunk): every chunk that ticks and has a player near enough for
// mobs to spawn grows a tick older with each - whether the rules let any come or not. Counted here by turns, a sixty-fourth of
// the area's table in a tick and sixty-four ticks at once: up to so many off each time somebody comes or goes, and right on the
// average, of a number that is asked for as a part of fifty hours.
void Game::count_inhabited() {
    constexpr usize kTurns = 64;
    std::vector<SpawnArea::Cell>& cells = spawn_area_.cells();
    const usize turn = static_cast<usize>(time_ % kTurns);
    for (usize i = cells.size() * turn / kTurns; i < cells.size() * (turn + 1) / kTurns; ++i) {
        SpawnArea::Cell& cell = cells[i];
        if (!cell.players) continue;
        world::Chunk* c = world_.find(cell.x, cell.z);
        if (!c || !c->ticking) continue;
        spawn_near(cell);  // ChunkMap.anyPlayerCloseEnoughForSpawning
        if (cell.near_count) c->inhabited += kTurns;
    }
}

// What one more with this charge brings at a place (potential_energy_change). Who has one already (NaturalSpawner.createState: of
// everything that counts for its category, what its type costs in the biome it is in) is looked for as a tick first asks,
// which no tick does outside two biomes of the nether; whoever this tick has made since is entered as it is made.
double Game::spawn_energy(BlockPos pos, double charge) {
    if (!spawn_charges_known_) {
        spawn_charges_known_ = true;
        spawn_charges_.clear();
        u64 costs_somewhere[(entity_type::kCount + 63) / 64] = {};
        for (const sp::Cost& c : sp::kCosts) costs_somewhere[c.type >> 6] |= u64{1} << (c.type & 63);
        for (u32 row = static_cast<u32>(players_.size()); row < spawn_first_new_; ++row) {
            const u32 type = ents_.type[row];
            if (LIKELY(!(costs_somewhere[type >> 6] >> (type & 63) & 1)) || sp::kTypes[type].category == sp::kMisc ||
                persistent(row))
                continue;
            const BlockPos at{floor_i(ents_.x[row]), floor_i(ents_.y[row]), floor_i(ents_.z[row])};
            if (!world_.find(at.x >> 4, at.z >> 4)) continue;
            if (const sp::Cost* cost = cost_of(spawn_row(biome_at(at.x, at.y, at.z)), type))
                spawn_charges_.push_back({at, cost->charge});
        }
    }
    return potential_energy_change(spawn_charges_, pos, charge);
}

// NaturalSpawner.spawnCategoryForPosition: three groups from a place, each some steps of a walk that begins
// there; what the first step that is far enough from everybody draws of the list there (spawns_at) is what the
// group is of, and each step makes one where the type may be.
void Game::spawn_category_at(u32 category, world::Chunk& chunk, BlockPos start) {
    if (sp::kState[world_.block(start.x, start.y, start.z)] & sp::kConductor) return;
    const i32 y = start.y;
    const cb::SetDefaultSpawnPosition respawn = spawn_position();
    const bool begins_here = world_spawn_.dimension == dimension_;  // "respawnData.dimension() == level.dimension()"
    u32 cluster = 0;
    for (u32 group = 0; group < 3; ++group) {
        i32 x = start.x, z = start.z;
        const sp::Entry* entry = nullptr;
        SpawnGroup data;
        i32 steps = static_cast<i32>(std::ceil(static_cast<double>(random_float() * 4.0f)));
        for (i32 step = 0; step < steps; ++step) {
            const i32 ax = static_cast<i32>(random_int(6)), bx = static_cast<i32>(random_int(6));
            const i32 az = static_cast<i32>(random_int(6)), bz = static_cast<i32>(random_int(6));
            x += ax - bx, z += az - bz;
            const BlockPos pos{x, y, z};
            const double xx = static_cast<double>(x) + 0.5, yy = static_cast<double>(y), zz = static_cast<double>(z) + 0.5;
            const double nearest = nearest_spawn_player(xx, yy, zz);
            if (nearest < 0.0) continue;
            // isRightDistanceToPlayerAndSpawnPoint: over 24 blocks from everybody and - in the dimension it is in -
            // from where the world begins, and in a chunk that ticks its entities.
            if (nearest <= 576.0) continue;
            const double sx = static_cast<double>(respawn.x) + 0.5 - xx, sy = static_cast<double>(respawn.y) + 0.5 - yy,
                         sz = static_cast<double>(respawn.z) + 0.5 - zz;
            if (begins_here && sx * sx + sy * sy + sz * sz < 576.0) continue;
            const i32 cx = x >> 4, cz = z >> 4;
            const world::Chunk* in = &chunk;
            if (cx != chunk.x || cz != chunk.z) {
                in = world_.find(cx, cz);
                if (!in || !in->ticking || !in->sim_refs || UNLIKELY(!world_.border().within_chunk(cx, cz))) continue;
            }
            const u32 biome = biome_at(x, y, z);
            const sp::List* list = spawns_at(*in, category, pos, biome);
            if (!entry) {
                // getRandomSpawnMobAt: of the list by weight - and of what is small and swims, in a biome that has
                // less of it, on one try in fifty.
                if (category == sp::kWaterAmbient && base::among(sp::kReducedWaterAmbient, biome) && random_float() < 0.98f)
                    break;
                if (!list || !list->total) break;
                entry = &weighted(*list, static_cast<i32>(random_int(list->total)));
                steps = spawn_count(*entry, provider_draws());
                // A type that is not made: vanilla walks on and makes its mobs. Nothing of this group, then.
                if (!natural(entry->type)) break;
            }
            // isValidSpawnPostitionForType
            const u32 type = entry->type;
            const sp::Type& t = sp::kTypes[type];
            const double far = static_cast<double>(sp::kCategory[t.category].despawn_distance);
            if (!(t.flags & sp::kFar) && nearest > far * far) continue;
            if (!(t.flags & sp::kSummon)) continue;
            // canSpawnMobAt: the list here - the walk may have left the biome, or the structure, it began in - has it too
            // (WeightedList.contains: the type and how many at a time, whatever it weighs there).
            bool listed = false;
            for (u32 i = 0; list && i < list->count && !listed; ++i) {
                const sp::Entry& e = sp::kEntries[list->first + i];
                listed = e.type == entry->type && e.count == entry->count && e.min == entry->min && e.max == entry->max;
            }
            if (!listed) continue;
            if (!spawn_position_ok(type, pos) || !check_spawn_rules(type, SpawnReason::kNatural, pos)) continue;
            if (!spawn_box_free(type, SpawnReason::kNatural, xx, yy, zz)) continue;
            // SpawnState.canSpawn: what one more of it brings to those that are here, in a biome where it costs something.
            const sp::Cost* cost = cost_of(spawn_row(biome), type);
            if (UNLIKELY(cost != nullptr) && !(spawn_energy(pos, cost->charge) <= cost->budget)) continue;
            // getMobForSpawn, "mob.snapTo(xx, y, zz, random.nextFloat() * 360, 0)", and isValidPositionForMob -
            // what the mob says of its place is asked of its type, and the mob made only where it stays. (Its
            // "type.create(level, NATURAL)" makes one in peace too: a monster was refused by the rules above -
            // SpawnPlacements.checkSpawnRules: "!type.isAllowedInPeaceful() && difficulty == PEACEFUL -> false".)
            const float yaw = random_float() * 360.0f;
            if (nearest > far * far && !mobs::kMobs[mobs::kMobOf[type]].stays) continue;  // removeWhenFarAway
            if (!mob_may_spawn(type, SpawnReason::kNatural, xx, yy, zz)) continue;
            if (ents_.full()) return;
            const u32 slot = summon(type, xx, yy, zz, yaw);
            finalize_spawn(slot, &data, SpawnReason::kNatural);
            ++cluster;
            // SpawnState.afterSpawn: its charge, and it counts for whoever is near the chunk it is in - from the next chunk on.
            if (UNLIKELY(cost != nullptr)) spawn_charges_.push_back({pos, cost->charge});
            if (SpawnArea::Cell* cell = spawn_area_.find(cx, cz)) {
                spawn_near(*cell);
                for (u32 k = 0; k < cell->near_count; ++k)
                    ++spawn_local_[spawn_near_[cell->near_first + k] * sp::kCategories + t.category];
            }
            if (cluster >= t.cluster) return;  // getMaxSpawnClusterSize
            if (data.full) break;              // isMaxGroupSizeReached: the next group, elsewhere
        }
    }
}

// ---------------------------------------------------------------------------- a chunk that is new

// The chunks whose generation's mobs are still to be made, and that tick now (world::Dimension::to_spawn): first those its
// structures came with - which were in the chunk before its herds were, ChunkStatus.FEATURES before SPAWN -, then the herds.
void Game::spawn_pending_chunks() {
    std::vector<world::Chunk*>& chunks = world_.to_spawn();
    base::ByteBuf left;
    for (usize i = 0; i < chunks.size(); ++i) {
        world::Chunk& c = *chunks[i];
        if (!c.ticking) {  // it stopped again before its turn: listed anew when it ticks
            c.spawn_listed = false;
            continue;
        }
        left.clear();
        if (c.made_entities.len) make_generated_entities(c, left);  // (server/mobs/structure_mobs.cpp)
        if (c.spawn_pending) spawn_generation_mobs(c);
        world_.spawned(c, {left.data, left.len});
    }
    chunks.clear();
}

// NaturalSpawner.spawnMobsForChunkGeneration, as NoiseBasedChunkGenerator.spawnOriginalMobs calls it: the
// animals a chunk is made with. Which, how many and where is drawn from the seed and the chunk's place
// (WorldgenRandom.setDecorationSeed), and so they are vanilla's own - the same herd on the same hill - as far
// as every type the biome lists has its rules entered: one whose rules are not is drawn as if it found no
// place. What a mob is made as (its colour, its young) is the level's random, as in vanilla.
// (A world of layers has none, nor one of every state: their spawnOriginalMobs is empty. A chunk of layers alone is not marked;
// of one on which something grows the preset says it, below.)
void Game::spawn_generation_mobs(world::Chunk& c) {
    if (!spawn_mobs_) return;
    // (NoiseGeneratorSettings.disableMobGeneration: the end's chunks are made with nobody in them.)
    if (noise_generator_ && !noise_generator_->world().preset().mob_generation) return;
    const i32 xo = c.x * 16, zo = c.z * 16;
    // "sourcePos = center.getWorldPosition().atY(worldGenRegion.getMaxY())": the chunk's corner, at the top.
    const u32 biome = biome_at(xo, world_.max_y(), zo);
    // (A dimension's own word, under the biome's: addStaticLayers.)
    const u32 rows = UNLIKELY(places_ != nullptr) ? places_->spawn_rows_as_made() : 0;
    const sp::List* list = spawns_of(rows + biome, sp::kCreature);
    if (!list || !list->total) return;
    const u32 chance_biome = rows + noise_biome_at(xo, world_.max_y(), zo);
    const float chance = chance_biome < std::size(sp::kCreatureChance) ? sp::kCreatureChance[chance_biome] : 0.1f;
    worldgen::WorldgenRandom<worldgen::LegacyRandom> random{worldgen::LegacyRandom(0)};
    random.set_decoration_seed(info_.seed, xo, zo);
    using Random = decltype(random);
    const packs::Draws draws{&random, [](void* r, i32 bound) { return static_cast<Random*>(r)->next_int(bound); },
                             [](void* r) { return static_cast<Random*>(r)->next_float(); },
                             [](void* r) { return static_cast<Random*>(r)->next_gaussian(); }};
    i32 tries = 0;
    while (random.next_float() < chance && tries < kMostTries) {
        ++tries;
        const sp::Entry& entry = weighted(*list, random.next_int(static_cast<i32>(list->total)));
        const i32 count = spawn_count(entry, draws);
        const u32 type = entry.type;
        const sp::Type& t = sp::kTypes[type];
        const bool known = (t.flags & sp::kNatural) && (t.flags & sp::kSummon);
        SpawnGroup data;
        i32 x = xo + random.next_int(16), z = zo + random.next_int(16);
        const i32 start_x = x, start_z = z;
        for (i32 i = 0; i < count && tries < kMostTries; ++i) {
            bool made = false;
            for (i32 attempt = 0; !made && attempt < 4; ++attempt, ++tries) {
                const BlockPos pos = top_spawn_pos(type, c, x, z);
                if (known && spawn_position_ok(type, pos)) {
                    const double width = static_cast<double>(t.width);
                    // Mth.clamp, "value < min ? min : Math.min(value, max)": of whoever is wider than half a chunk the ends are
                    // the other way round.
                    const auto within = [&](i32 at, i32 from) {
                        const double v = static_cast<double>(at), least = static_cast<double>(from) + width;
                        return v < least ? least : std::min(v, static_cast<double>(from) + 16.0 - width);
                    };
                    const double fx = within(x, xo), fz = within(z, zo);
                    const double fy = static_cast<double>(pos.y);
                    // (Neither of these moves on before the next attempt: the same place is asked again.)
                    if (!spawn_box_free(type, SpawnReason::kChunkGeneration, fx, fy, fz)) continue;
                    if (!check_spawn_rules(type, SpawnReason::kChunkGeneration, {floor_i(fx), pos.y, floor_i(fz)})) continue;
                    const float yaw = random.next_float() * 360.0f;
                    if (mob_may_spawn(type, SpawnReason::kChunkGeneration, fx, fy, fz)) {
                        if (natural(type) && !ents_.full())
                            finalize_spawn(summon(type, fx, fy, fz, yaw), &data, SpawnReason::kChunkGeneration);
                        made = true;
                    }
                }
                const i32 ax = random.next_int(5), bx = random.next_int(5);
                x += ax - bx;
                const i32 az = random.next_int(5), bz = random.next_int(5);
                z += az - bz;
                while (x < xo || x >= xo + 16 || z < zo || z >= zo + 16) {
                    const i32 cx = random.next_int(5), dx = random.next_int(5);
                    x = start_x + cx - dx;
                    const i32 cz = random.next_int(5), dz = random.next_int(5);
                    z = start_z + cz - dz;
                }
            }
        }
    }
}

}  // namespace server
