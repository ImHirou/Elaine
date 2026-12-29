// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/game.hpp"
#include "server/entities/enchantment_effects.hpp"

#include <cmath>
#include <ctime>
#include <filesystem>
#include <thread>

#include "ai/navigation.hpp"
#include "base/aligned.hpp"
#include "base/clock.hpp"
#include "base/log.hpp"
#include "proto/body_limits.hpp"
#include "proto/packets.hpp"
#include "server/commands/assorted.hpp"
#include "server/commands/perf.hpp"
#include "server/commands/run.hpp"
#include "server/custom_click.hpp"
#include "server/items/loot_level.hpp"
#include "server/locator.hpp"
#include "server/mobs/goals.hpp"
#include "server/packs/environment.hpp"
#include "server/packs/packs.hpp"
#include "server/records/criteria.hpp"
#include "server/records/scores.hpp"
#include "server/records/teams.hpp"
#include "server/save/persist.hpp"
#include "server/structures.hpp"
#include "server/tests/runner.hpp"
#include "text/text.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_BLOBS_HPP
#include PROTO_GEN_DIMENSION_TYPES_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using net::InHeader;
using net::InKind;
using net::OutKind;
using net::OutMsg;
using text::Text;

namespace {
// ServerGamePacketListenerImpl: a client that never sends player_loaded counts as loaded after 60 ticks.
constexpr u64 kClientLoadTimeoutTicks = 60;
constexpr std::string_view kServerStops = "multiplayer.disconnect.server_shutdown";  // disconnectForShutdown
}  // namespace

// MinecraftServer.setInitialSpawn, for a world whose generator says where it begins (a world of
// terrain) and that has no spawn yet: the chunk the generator names, then the ones around it in a
// spiral five chunks out, until one has a block to stand on (PlayerSpawnFinder.getSpawnPosInChunk) -
// and where none has, the middle of the first at the generator's height. The chunks are the
// world's own, as they are made: with their trees. Asked once; the world has its spawn from then on.
void Game::find_spawn() {
    i32 origin_x = 0, origin_z = 0;
    if (!generator_.spawn_origin(origin_x, origin_z)) return find_spawn_in_files();
    const i32 cx = origin_x >> 4, cz = origin_z >> 4;
    world_spawn_.pos[0] = cx * 16 + 8;
    world_spawn_.pos[1] = generator_.spawn_height();
    world_spawn_.pos[2] = cz * 16 + 8;
    i32 dx = 0, dz = 0, step_x = 0, step_z = -1;
    for (i32 i = 0; i < 11 * 11; ++i) {
        if (dx >= -5 && dx <= 5 && dz >= -5 && dz <= 5) {
            const i32 x0 = (cx + dx) * 16, z0 = (cz + dz) * 16;
            world_.load(cx + dx, cz + dz);
            if (worldgen::spawn_in_chunk(
                    cx + dx, cz + dz, world_.min_y(), static_cast<i32>(world_.sections() * 16),
                    [&](i32 x, i32 y, i32 z) { return world_.block(x0 + x, y, z0 + z); }, world_spawn_.pos))
                break;
        }
        if (dx == dz || (dx < 0 && dx == -dz) || (dx > 0 && dx == 1 - dz)) {
            const i32 old = step_x;
            step_x = -step_z;
            step_z = old;
        }
        dx += step_x;
        dz += step_z;
    }
    world_begins_here();
}

// A world over nothing - an import -, whose own spawn lies in a dimension that this server leaves out: whoever is new would come
// to the middle of the first chunk, whether there is one or not, and fall. So the overworld begins in the nearest of the chunks
// its files have that has a block to stand on - near to where vanilla would have it, which is at the numbers the spawn has in the
// other dimension (MinecraftServer.findRespawnDimension).
void Game::find_spawn_in_files() {
    if (!info_.spawn_elsewhere.has || generator_.is_flat()) return;
    const i32* const at = info_.spawn_elsewhere.pos;
    constexpr usize kMost = 256;  // (chunks that are looked at: each is read for it)
    for (const auto& [cx, cz] : world_.store().nearest_in_files(at[0] >> 4, at[2] >> 4, kMost)) {
        const i32 x0 = cx * 16, z0 = cz * 16;
        world_.load(cx, cz);
        if (worldgen::spawn_in_chunk(
                cx, cz, world_.min_y(), static_cast<i32>(world_.sections() * 16),
                [&](i32 x, i32 y, i32 z) { return world_.block(x0 + x, y, z0 + z); }, world_spawn_.pos))
            return world_begins_here();
    }
    LOG_WARN(
        "the overworld has nothing to stand on near %d, %d: whoever is new falls, until /setworldspawn says where the world "
        "begins",
        at[0], at[2]);
}

// world_spawn_.pos is where the world begins from now on, for nobody has said so yet.
void Game::world_begins_here() {
    world_spawn_.has = true;
    world_spawn_.dimension = static_cast<u8>(dimension_);
    world_spawn_.stands_in = info_.spawn_elsewhere.has;
    LOG_INFO("the world begins at %d, %d, %d", world_spawn_.pos[0], world_spawn_.pos[1], world_spawn_.pos[2]);
    // The spawn is the world's from now on: the hub is told, and world.json has it at once.
    tell_hub(Setting::kWorldSpawn, {reinterpret_cast<const u8*>(&world_spawn_), sizeof world_spawn_});
    save_time();
}

// LevelData.RespawnData.pos: the world's spawn - and of a world that has none (a flat one, a void) a block over the floor that
// the overworld's generator makes, in the middle of the first chunk.
BlockPos Game::world_begins() const {
    if (world_spawn_.has) return {world_spawn_.pos[0], world_spawn_.pos[1], world_spawn_.pos[2]};
    return {8, dimension_ == kOverworldDimension ? generator_.spawn_height() : info_.spawn_height(), 8};
}

// PlayerSpawnFinder.noCollisionNoLiquid: is there room for a player who stands in this block's middle - among the blocks, a
// liquid's own as whole as any (LiquidBlock.getCollisionShape: "context.alwaysCollideWithFluid()"), and beside who is a wall?
bool Game::room_to_appear(BlockPos at) const {
    for (const i32 y : {at.y, at.y + 1})
        if (world::block_info_of(world_.block(at.x, y, at.z)).kind == gen::block_kind::kLiquid) return false;
    const gen::entity_type::Info& player = gen::entity_type::kInfo[gen::entity_type::kPlayer];
    return no_collision(world::entity_box(at.x + 0.5, at.y, at.z + 0.5, player.width, player.height));
}

// Where players appear: PlayerSpawnFinder.findSpawn. One of the columns within respawn_radius of the world's spawn, in the
// order SpawnSearch has them in: on the ground of the first that has some and room on it (getLevelRespawnPos); where none
// has, and where players are adventurers from the start, on what is under the first place with room from the spawn itself up
// (fixupSpawnHeight). False: the chunk of the column it has come to is not in the world - it is asked for, and `search` goes on
// with it when it is asked again (vanilla waits for each where it stands).
//
// `about`: whoever has never been here appears where the spawn was set, though the world border may leave that out by now
// (PrepareSpawnTask: "server.getWorldData().overworldData().getRespawnData()": world_begins); who comes back, where it is
// within it (spawn_now).
bool Game::find_spawn_place(SpawnSearch& search, BlockPos about, double out[3]) {
    // The world's spawn is a place in one dimension: who is new, and who comes back without a place of its own, is that
    // dimension's game's (Hub::game_of, Game::respawn). A game of another has one use for it - a player whose file names this
    // dimension and cannot be read begins anew here - and reads no chunk for that: the same column, at the spawn's own height.
    if (world_spawn_.dimension != dimension_) {
        out[0] = about.x + 0.5, out[1] = about.y, out[2] = about.z + 0.5;
        return true;
    }
    // "if (level.getServer().getWorldData().getGameType() == GameType.SPECTATOR) return completedFuture(atBottomCenterOf(
    // spawnSuggestion))": who looks on from the start needs neither ground nor room.
    if (default_mode_ == GameType::kSpectator) {
        out[0] = about.x + 0.5, out[1] = about.y, out[2] = about.z + 0.5;
        return true;
    }
    if (default_mode_ != GameType::kAdventure) {
        if (!search.begun())
            search = SpawnSearch::begin(about, respawn_radius_, world_.border().distance(about.x, about.z),
                                        [this](u32 n) { return random_int(n); });
        const i32 under_ceiling = dim_type_.has_ceiling ? generator_.spawn_height() : worldgen::kNoCeiling;
        const auto block = [this](i32 x, i32 y, i32 z) { return world_.block(x, y, z); };
        for (; !search.over(); ++search.next) {
            BlockPos at{};
            search.column(at.x, at.z);
            if (!spawn_chunk_ready(at)) return false;
            const world::Chunk& c = *world_.find(at.x >> 4, at.z >> 4);
            const u32 column = (static_cast<u32>(at.x) & 15) | (static_cast<u32>(at.z) & 15) << 4;
            const worldgen::ColumnTops tops{world_.min_y() + static_cast<i32>(c.motion_blocking_at(column)) - 1,
                                            world_.min_y() + static_cast<i32>(c.world_surface_at(column)) - 1};
            if (!worldgen::spawn_in_column(at.x, at.z, world_.min_y(), static_cast<i32>(world_.sections() * 16), under_ceiling,
                                           block, at.y, tops) ||
                !room_to_appear(at))
                continue;
            out[0] = at.x + 0.5, out[1] = at.y, out[2] = at.z + 0.5;
            return true;
        }
        about = search.about;
    }
    if (!spawn_chunk_ready(about)) return false;
    BlockPos at = about;
    // (The way down from a spawn that somebody put a million blocks over the world begins where there is anything in it: over
    // what reaches out of the highest block that is nobody but who is a wall.)
    if (const i32 over = world_.max_y() + 2; UNLIKELY(at.y > over)) {
        const gen::entity_type::Info& player = gen::entity_type::kInfo[gen::entity_type::kPlayer];
        world::Aabb column = world::entity_box(at.x + 0.5, over, at.z + 0.5, player.width, player.height);
        column.max[1] = at.y + 2.0;
        std::vector<world::Aabb>& walls = phys_scratch_.walls;
        walls.clear();
        walls_in(column, kNone, &walls);
        i32 from = over;
        for (const world::Aabb& wall : walls) from = std::max(from, floor_int(wall.max[1]) + 1);
        at.y = std::min(at.y, from);
    }
    while (!room_to_appear(at) && at.y < world_.max_y()) ++at.y;
    while (at.y > world_.min_y() + 1 && room_to_appear({at.x, at.y - 1, at.z})) --at.y;
    out[0] = at.x + 0.5, out[1] = at.y, out[2] = at.z + 0.5;
    return true;
}

// The chunk of that column is in the world; if not, it is asked for - in every loop, as whoever waits for one does: a view
// that goes takes with it what it wanted too (forget_view).
bool Game::spawn_chunk_ready(BlockPos at) {
    const i32 cx = at.x >> 4, cz = at.z >> 4;
    if (world_.find(cx, cz)) return true;
    world_.request(cx, cz);
    return false;
}

// MinecraftServer.setRespawnData (/setworldspawn): a spawn that differs from what it was, in its
// place or its angle (RespawnData.equals: Float.compare - so -0 is not 0), is the world's from
// now on, everyone is told (it is what a compass points at), and newcomers appear there. The hub
// is told: the spawn is the server's, and world.json has it with the next save, as level.dat does.
void Game::set_world_spawn(BlockPos pos, float yaw, float pitch) {
    const cb::SetDefaultSpawnPosition was = spawn_position(world_begins());
    // (One that stands in for another - WorldInfo::spawn_elsewhere - is not the world's until somebody says so: here.)
    const bool stands_in = info_.spawn_elsewhere.has && (!world_spawn_.has || world_spawn_.stands_in);
    if (!stands_in && world_spawn_.dimension == dimension_ && was.x == pos.x && was.y == pos.y && was.z == pos.z &&
        std::bit_cast<u32>(was.yaw) == std::bit_cast<u32>(yaw) && std::bit_cast<u32>(was.pitch) == std::bit_cast<u32>(pitch))
        return;
    world_spawn_.has = true;
    world_spawn_.dimension = static_cast<u8>(dimension_);  // (RespawnData.of(level.dimension(), ...): where it was typed)
    world_spawn_.pos[0] = pos.x, world_spawn_.pos[1] = pos.y, world_spawn_.pos[2] = pos.z;
    world_spawn_.yaw = yaw, world_spawn_.pitch = pitch;
    world_spawn_.stands_in = false;
    spawn_moved_ = {};
    broadcast(spawn_position());  // PlayerList.broadcastAll: as it was set, wherever the world border is
    tell_hub(Setting::kWorldSpawn, {reinterpret_cast<const u8*>(&world_spawn_), sizeof world_spawn_});
    tend_world_spawn();
}

// LevelData.RespawnData as a client is told it: the world's spawn and how one faces there.
cb::SetDefaultSpawnPosition Game::spawn_position(BlockPos at) const {
    return {kDimensions[world_spawn_.dimension].name, at.x, at.y, at.z, world_spawn_.yaw, world_spawn_.pitch};
}

// (By these numbers a dimension finds its terrain, and what a tree that grows in it asks of one: blocks/trees.cpp.)
static_assert(kOwnDimensions[kOverworldDimension].preset == worldgen::settings::preset::kOverworld &&
              kOwnDimensions[kNetherDimension].preset == worldgen::settings::preset::kNether &&
              kOwnDimensions[kEndDimension].preset == worldgen::settings::preset::kEnd);

namespace {

// Whether its chunks are made in stages, as far as its row says: not in the void, nor of layers on which its file has nothing
// grow or stand.
bool in_stages(const WorldInfo& world, const DimensionRow& dim) {
    if (dim.generator != DimensionRow::kFlat) return world.has_terrain(dim) || dim.generator == DimensionRow::kDebug;
    const world::FlatSettings& its = *dim.flat;
    return its.features || !its.lakes.empty() || !its.own_sets || !its.sets.empty();
}

// generator_of, where there is anything for it to make: null of the void, and of layers alone.
std::unique_ptr<worldgen::NoiseGenerator> staged_generator(const WorldInfo& world, const DimensionRow& dim) {
    if (!in_stages(world, dim)) return nullptr;
    auto made = generator_of(dim, world.seed, world.structures_of(dim));
    if (made->only_layers()) made.reset();
    return made;
}

}  // namespace

Game::Game(const Settings& s, std::vector<std::unique_ptr<net::Reactor>>& reactors, Mail& mail, u32 dimension,
           const WorldInfo& world, base::Workers& workers, Shared& shared, std::vector<Op> ops)
    : s_(s),
      has_(s.options),
      item_life_(i64{s.options.entities.item_seconds} * 20),
      arrow_life_(s.options.entities.arrow_seconds * 20),
      orb_life_(s.options.entities.orb_seconds * 20),
      awake_chunks_((s.options.mobs.awake_within + 15) / 16),
      reactors_(reactors),
      workers_(workers),
      info_(world),
      shared_(shared),
      dim_(kDimensions[dimension]),
      dim_type_(type_of(dim_)),
      dimension_(dimension),
      has_weather_(can_have_weather(dimension)),
      there_(DimensionSet::of_owners(mail.there())),
      weathers_(static_cast<u8>(weathers(there_))),
      weather_steps_(weather_owner(there_) == dimension ? weathers_ : u8{0}),
      box_(mail.box(owner_of_dimension(dimension))),
      owner_(owner_of_dimension(dimension)),
      floor_(mail, owner_of_dimension(dimension), this, &Game::take_finished, &Packs::behind),
      others_(s.seats()),
      world_spawn_(world.spawn),
      // What makes this dimension's chunks: the world's own generator - flat layers, the overworld's
      // terrain, or nothing - or, of the nether and the end, their own terrain in a world that has
      // it, and nothing in one that has not: what an import brought lies over the void. Or what a data pack says.
      made_by_world_(dim_.generator == DimensionRow::kWorld),
      flat_generator_(dim_type_.min_y, static_cast<u32>(dim_type_.height) / 16, dim_.flat ? dim_.flat->layers : world.layers,
                      dim_.flat ? dim_.flat->biome : world.biome, dim_.flat != nullptr),
      empty_generator_(made_by_world_ ? world.sea_level : dim_.sea_level, made_by_world_ ? world.biome : dim_.biome),
      noise_generator_(staged_generator(world, dim_)),
      generator_(noise_generator_                                         ? static_cast<world::ChunkGenerator&>(*noise_generator_)
                 : dim_.flat != nullptr || (made_by_world_ && world.flat) ? static_cast<world::ChunkGenerator&>(flat_generator_)
                                                                          : empty_generator_),
      sea_level_(generator_.sea_level()),
      world_(dim_.type, std::string(dim_.name), generator_, s.compression_threshold, &workers, world.chunk_dir(dimension),
             s.sync_chunk_writes, world.writes),
      poi_(dim_type_.min_y / 16, static_cast<u32>(dim_type_.height) / 16, lowest_section_unsaid(dimension)),
      ents_(s.seats(), dimension),
      tracker_(ents_, s.compression_threshold, s.entity_broadcast_range),
      files_(workers, s.sync_chunk_writes, world.writes),
      rng_(base::now_ns() | 1) {
    DCHECK(owner_ < mail.owners() && there_.has(dimension));
    generator_.seed_of_zoom = zoom_seed_;
    DCHECK(std::all_of(reactors_.begin(), reactors_.end(), [&](const auto& r) { return owner_ < r->owners(); }));
    ops_ = std::move(ops);
    access_ = shared.door().look()->access;
    ask_who_sees();
    rate_.set_rate(s.tick_rate);
    environment_ = world.once.environment;
    if (UNLIKELY(environment_ && environment_->beyond_the_rows)) surroundings();
    world_.set_moving_shapes(&Game::moving_shape_of, this);  // (what a piston is moving, a shulker box's lid)
    world_.random_ticks_go_further(s.simulation_distance > s.view_distance);
    default_mode_ = s.gamemode;
    idle_timeout_ = s.player_idle_timeout;
    difficulty_ = s.difficulty;
    natural_regeneration_ = s.natural_health_regeneration;
    pvp_ = s.pvp;
    sleeping_percentage_ = s.players_sleeping_percentage;
    random_tick_speed_ = static_cast<i32>(s.random_tick_speed);
    advance_weather_ = s.advance_weather;
    spawn_mobs_ = s.spawn_mobs, spawn_monsters_ = s.spawn_monsters;
    advance_time_ = s.advance_time;
    water_source_conversion_ = s.water_source_conversion, lava_source_conversion_ = s.lava_source_conversion;
    respawn_radius_ = s.respawn_radius;
    // What /gamerule has set is the world's (GameRuleMap), and stands over what the settings say.
    for (u32 rule = 0; rule < kGameRuleCount; ++rule)
        if (world.kept.rules.has[rule]) put_game_rule(rule, world.kept.rules.value[rule]);
    update_mob_spawning_flags();
    if (!s.options.world.vibrations) listeners_.deafen();
    look_at_the_date();
    if (world::GenPipeline* generation = world_.store().generation()) {
        // (All together keep no more than three do, however many a world's data packs bring.)
        u32 made = 0;
        for (const u32 d : there_) made += in_stages(world, kDimensions[d]) ? 1 : 0;
        generation->set_budget((usize{s.generation_cache_mb} << 20) * 3 / std::max(made, 3u));
        generation->set_keep(ticks_of(600));  // what nobody came near in ten minutes
    }
    random_value_ = static_cast<u32>(random());  // Level.randValue: RandomSource.create().nextInt()
    thunder_in_ = draws_before_hit(random_double(), kStrikesOneIn);
    settles_in_ = draws_before_hit(random_double(), kSettlesOneIn);
    // Each game counts its own ticks; all begin where the world was saved (a dimension that has
    // none of its own yet: at the overworld's).
    time_ = static_cast<u64>(world.kept.game_time(dimension));
    for (u32 i = 0; i < clock_count(); ++i) clocks_[i] = world.kept.time.clocks[i];
    // ServerLevel.prepareWeather: a world that was left in the rain begins in all of it - where
    // there is weather.
    weather_ = world.kept.time.weather;
    custom_spawners_.trader.visits = world.kept.trader;
    if (has_weather_ && weather_.raining) {
        rain_level_ = 1.0f;
        if (weather_.thundering) thunder_level_ = 1.0f;
    }
    world_.border().restore(world.kept.of(dimension).border);  // ServerLevel.getWorldBorder: applyInitialSettings
    update_sky_brightness();
    world_.set_time(time_);
    world_.keep_adopted(true);
    load_maps();
    load_portals();
    load_poi();
    load_raids();  // (before any chunk is: a raider's tag names the raid it is of)
    // ServerLevel's constructor: "if (dimensionType().hasEnderDragonFight()) dragonFight = ..." - whichever dimension is of such
    // a type, for a data pack may bring several -, but not of the world's own end where nothing makes it: over the void there is
    // no arena, and nothing to win (docs/conventions/end.md).
    if (dim_type_.dragon_fight && (world.nether_and_end || dim_.generator != DimensionRow::kOwn)) begin_fight();
    load_bars(world.kept.bars);
    // (setInitialSpawn is of the overworld: a world begins there.)
    if (!world_spawn_.has && dimension == kOverworldDimension) find_spawn();
    // (The spawn's chunk is here before anybody is, and so waited for by nobody who comes soon.)
    if (world_spawn_.dimension == dimension_) world_.load(world_begins().x >> 4, world_begins().z >> 4);
    load_forced(world.kept.of(dimension).forced);
    pump_chunks(0);  // (what it holds of the game's)
    pcx_.reserve(s.seats());
    pcz_.reserve(s.seats());
    pview_.reserve(s.seats());
    pload_.reserve(s.seats());
    ack_.reserve(s.seats());
    chat_to_.reserve(s.seats());
    chat_visibility_.reserve(s.seats());
    dirty_.reserve(s.seats());
    out_.reserve(s.seats());
    players_.reserve(s.seats());
    viewers_.reserve(s.seats());
    border_.reserve(s.seats());
    for (auto& r : reactors_) slot_to_player_.emplace_back(r->max_conns(), kNone);
    touched_.assign(reactors_.size(), 0);
    carry_.resize(reactors_.size());
    init_titles();
    init_commands();
    run_ = std::make_unique<Run>(*this);
    Packs::begin(*this);
}

// update_recipes - the property sets and what a stonecutter cuts -: the same for every client, framed once for each lot of
// recipes.
void Game::frame_recipes() {
    const std::span<const u8> told = item::recipes_told();
    recipes_frame_.clear();
    [[maybe_unused]] const bool framed =
        frame_raw(recipes_frame_, s_.compression_threshold,
                  told.empty() ? std::span<const u8>{gen::kUpdateRecipesBlob, sizeof gen::kUpdateRecipesBlob} : told);
    DCHECK(framed);  // (the packs' reader takes no more of it than a frame holds)
}

Game::~Game() {
    for (base::ByteBuf* b : out_) delete b;
    for (ai::Mind* m : minds_) {
        ai::nav_stop(m->nav, path_pool_);
        end_brain(*m);  // (what its lists hold is the heap's)
        end_own(*m);    // (...and what it carries, the thread's: item::Patches)
    }
    for (u8* block : mind_blocks_) base::aligned_delete(block);
}

void Game::post(u32 ri, const OutMsg& m) {
    net::Reactor& r = *reactors_[ri];
    while (UNLIKELY(!r.post(owner_, m))) {  // outbox full: the reactor is behind; let it catch up
        r.wake();
        std::this_thread::yield();
    }
    touched_[ri] = 1;
}

// ---------------------------------------------------------------------------- tick loop

void Game::run() {
    constexpr u64 kStatsEvery = 100;  // ticks: 5 s
    // The world is open. Every game begins its first loop when all of them have come this far: the
    // games count their ticks - and run every clock - from the same moment.
    await_start();
    // (ServerLevel: "getGeneratorState().ensureStructuresGenerated()". They are what an eye of ender flies to, and lead to the
    // end: where there is none, it finds nothing.)
    if (there_.has(kEndDimension)) find_strongholds();
    u64 next = base::now_ns();
    // (What is recorded of a loop - `/perf` - is how long each of its phases took: the time is asked where one ends.)
    using profile::Phase;
    const auto over = [this](Phase phase) {
        if (UNLIKELY(profiling_ != nullptr)) profiling_->end(phase);
    };
    u64 busy_ns = 0, worst_ns = 0, track_ns = 0, move_ns = 0, flush_ns = 0, block_ns = 0, sent_bytes = 0;
    while (!stop_requested_) {
        box_.looped();  // (a count anybody may read: a game that stands does not count on)
        box_.holds(ents_.size());
        // MinecraftServer.runServer: a tick of a sprint is not waited for - and the first loop
        // after the last of them is where the sprint ends, before anything of that tick.
        const bool sprinting = rate_.sprinting() && check_should_sprint_this_tick();
        if (sprinting || UNLIKELY(s_.tick_on_ping)) next = base::now_ns();
        next += sprinting ? 0 : rate_.ns_per_tick;
        if (UNLIKELY(profiling_ != nullptr || shared_.recorder().word() != profiling_word_)) Profiling::loop_begins(*this);
        const u64 t0 = base::now_ns();
        // Same order as MinecraftServer.processPacketsAndTick, tickServer and tickChildren: what the
        // hub mailed (who arrives, what the console and the other games say), packets, then - if the
        // game is not frozen - the clocks; the level - its time, the
        // scheduled ticks of blocks and of fluids, the chunks' random ticks, block and light changes go out to
        // whoever sees them (ServerChunkCache.broadcastChangedChunks), who sees which entity is looked at (ChunkMap.tick),
        // block events are sent, the entities tick (items, primed TNT; ServerPlayer.tick, which
        // is the menu), then the block entities (furnaces), and what all of that did to the entities is told
        // (ChunkMap.sendEntityChanges) - then the per-connection tick (block
        // change acks, the player's own tick), the console, and one flush per player at the end.
        entities_ticked_ = false;
        tick_ms_ = t0 / base::kNsPerMs;
        awards_ = 0;
        gone_.clear();  // (of what other games had done here since the last loop)
        ents_.clock_ms = static_cast<u32>(tick_ms_);
        watch_games();
        pump_chunks(t0);  // the chunks the workers have ready enter the world
        follow_teams();   // (who is of which team, as any dimension has written it: records/teams.cpp)
        read_mail();
        if (UNLIKELY(hub_stop_)) break;  // the server stops: a signal, or `/stop` in another game
        if (UNLIKELY(packs_->news())) Packs::see_to_news(*this);
        over(Phase::kMail);
        reading_ = true;
        {
            // (Where a line of these needs another dimension, that one stands until the last of them is done: ten wait for it
            // once.)
            const InOneGo packets(*this);
            for (u32 ri = 0; ri < reactors_.size(); ++ri) drain(ri);
        }
        reading_ = false;
        if (UNLIKELY(jumps_wait_)) run_waiting_jumps();
        if (UNLIKELY(!strongholds_.waiting.empty()) && strongholds_known()) throw_waiting_eyes();
        if (UNLIKELY(views_behind_)) update_views();  // ...and the views follow whom they took into another chunk
        // Who the hub handed over become players where those whose files had come did: behind this
        // loop's packets. Then whoever the hub wants out goes (a second login of one that is here).
        if (UNLIKELY(!arrivals_.empty())) admit_arrivals();
        if (UNLIKELY(!came_across_.empty())) place_crossers(false);  // ...and what is no player an entity of this world
        if (UNLIKELY(!locals_.empty() || !gateway_searches_.empty()))
            place_locals();  // ...and what a portal moves within this one
        if (UNLIKELY(!for_one_.empty())) run_hub_words();
        if (UNLIKELY(!hub_kicks_.empty())) run_hub_kicks();
        // Who asked to come back and could not yet asks again where its client_command was read - among the
        // packets, before the level ticks (PlayerList.respawn: what the tracker then says of the new player comes
        // before what its own tick does).
        if (UNLIKELY(respawn_waits_)) run_waiting_respawns();
        if (UNLIKELY(views_behind_)) update_views();  // (what somebody who arrived just now had sent ahead moved it on)
        over(Phase::kPackets);
        if (UNLIKELY(!rewards_late_.empty())) give_late_rewards();  // (what was too much for the last tick)
        if (owes_rewards()) give_owed_rewards();                    // (of who has arrived, and what came of that)
        listen();  // (behind this loop's own commands, with everybody here who has come)
        over(Phase::kOthers);
        if (UNLIKELY(!suggestion_requests_.empty())) answer_suggestions();
        if (UNLIKELY(!world_.to_spawn().empty())) spawn_pending_chunks();  // (ChunkStatus.SPAWN, of a chunk that is lit)
        if (UNLIKELY(!world_.to_post_process().empty())) post_process_chunks();
        // TickRateManager.tick, the first thing of tickServer: a `/tick freeze` among this tick's
        // packets holds this tick already, one from the console (below) the next. What a frozen
        // game leaves out is what ServerLevel.tick and Level.tickBlockEntities ask runsNormally()
        // for; a player is no frozen entity (isEntityFrozen), nor is what one rides (tick_steered_frozen).
        // (...and one that nobody is on - Hub::watch_empty - leaves out as much, and its own ticks: a loop of it is there for
        // what somebody typed.)
        if (LIKELY(!paused_)) {
            rate_.tick();
            if (UNLIKELY(profiling_ != nullptr) && profiling_->clock) shared_.recorder().tick();
        }
        over(Phase::kFresh);
        const bool runs = rate_.runs_normally() && !paused_;
        // MinecraftServer.tickChildren begins with "getFunctions().tick()": what the packs' `load` and `tick` name.
        if (UNLIKELY(functions_tick_) && runs) Packs::tick(*this);
        over(Phase::kFunctions);
        tick_clocks(runs);                // MinecraftServer.tickChildren: the clocks, then (every 20th tick) the time to everyone
        tend_world_spawn();               // ...then updateEffectiveRespawnData, and the level
        if (LIKELY(runs)) tick_border();  // ServerLevel.tick begins with it: getWorldBorder().tick()
        if (LIKELY(runs)) tick_weather();                        // ...then advanceWeatherCycle
        if (UNLIKELY(sleep_.sleeping > 0)) tick_sleep_status();  // ...then a night that is slept through - frozen or not
        update_sky_brightness();                                 // ...then Level.updateSkyBrightness
        over(Phase::kTime);
        const u64 t_blocks = base::now_ns();
        if (LIKELY(runs)) {
            // ServerLevel.tick: tickTime - what packets scheduled was scheduled by the tick before -
            // then the block ticks that are due, the fluids' after them, then
            // (ServerChunkCache.tickChunks) the random ticks.
            world_.set_time(++time_);
            handling_tick_ = true;
            // (tickTime ends with it: "this.server.getScheduledEvents().tick(this.server, time)" - of the one level whose time it
            // is.)
            if (dimension_ == kOverworldDimension && shared_.timers().due(static_cast<i64>(time_))) Packs::tick_timers(*this);
            run_block_ticks();
            // (By the option world.fluids nothing flows: what asked for its tick waits for it, in its chunk's file too.)
            if (LIKELY(has_.fluids)) run_fluid_ticks();
            over(Phase::kBlockTicks);
            tick_raids();                                     // ("if (runs) raids.tick(this)", ahead of the chunks')
            if (UNLIKELY(!tickets_.empty())) tend_tickets();  // (ServerChunkCache.tick: "purge")
            tick_thunder();   // (ServerChunkCache.tickSpawningChunk: lightning, ahead of a chunk's mobs)
            tick_spawning();  // (ServerChunkCache.tickChunks: the chunks that spawn, before the chunks' own ticks)
            over(Phase::kSpawning);
            tick_precipitation();  // (ServerLevel.tickChunk: "iceandsnow", then the random ticks)
            run_random_ticks();
            over(Phase::kRandomTicks);
            if (spawn_mobs_) tick_custom_spawners(spawn_enemies_);  // (tickChunks ends with it)
            over(Phase::kSpawning);
        }
        block_ns += base::now_ns() - t_blocks;
        broadcast_changes();
        settle_debts();  // ...and behind them what is owed: of block entities, and what entities show
        over(Phase::kChanges);
        if (UNLIKELY(!saves_.waiting.empty())) begin_saves();
        tend_chunks();  // ChunkMap.tick: what nobody needs is saved and leaves (the change lists are empty here)
        if (UNLIKELY(!saves_.running.empty())) tend_saves();
        over(Phase::kKeeping);
        const u64 t1 = base::now_ns();
        prepare_tracker();
        update_dirty_effects();  // LivingEntity.updateDataBeforeSync: what effects show, for who comes to see it
        tracker_.look(out_.data());
        tell_shown();
        track_ns += base::now_ns() - t1;
        over(Phase::kTracker);
        if (LIKELY(runs)) run_block_events();  // ...block events after the chunks and the tracker, before the entities
        handling_tick_ = false;                // (ServerLevel.handlingTick: over, from here to the next tick's scheduled ticks)
        over(Phase::kBlockEvents);
        const u64 t_entities = base::now_ns();
        if (LIKELY(runs)) {
            if (UNLIKELY(fight_ != nullptr)) tick_fight();  // ServerLevel.tick: dragonFight.tick(), ahead of the entities
            if (UNLIKELY(in_portal_.size() != portal_players_)) handle_portals(false);  // Entity.baseTick begins with it
            tick_entities();
            // The pass is done: counted at once, so that whoever asks afterwards - a player that
            // picks an item up, in this loop or in one of a game that stands - counts the ticks
            // an entity has had.
            ++entity_tick_;
            entities_ticked_ = false;
        } else if (UNLIKELY(!ents_.riding.none())) {
            if (UNLIKELY(in_portal_.size() != portal_players_)) handle_portals(false, true);  // (its tick begins so here too)
            tick_steered_frozen();
        }
        move_ns += base::now_ns() - t_entities;
        over(Phase::kEntities);
        tick_mining();  // ServerPlayer.tick begins with its game mode's tick - in a game that stands too
        sync_menus();
        // What the entities' ticks and the players' own have earned and a data pack gives by a function: ahead of what is told,
        // for the function of one that is awarded with every tick takes it back.
        if (owes_rewards()) give_owed_rewards();
        // ...and what is told of its advancements comes when all else of that tick has happened (flushDirty): TICK, LEVITATION,
        // from where it falls and what it rides through are asked in sync_menus, each player's behind its menu.
        if (UNLIKELY(!advancements_changed_.empty())) tell_advancements();
        if (UNLIKELY(post_effects_changed_)) tell_post_effects();  // "if (postEffectsDirty) sendPostEffects()", the last of it
        over(Phase::kPlayers);
        if (LIKELY(runs)) {
            tick_furnaces();  // block entities tick after the entities
            if (UNLIKELY(!conduits_.empty())) tick_conduits();
            if (UNLIKELY(!spreads_.empty())) tick_catalysts();
            if (UNLIKELY(!awake_ears_.empty() || !waking_ears_.empty())) tick_ears();
            if (UNLIKELY(!geysers_.empty())) tick_geysers();
            if (UNLIKELY(!beacons_.empty())) tick_beacons();
            if (UNLIKELY(!vaults_.empty())) tick_vaults();
            if (UNLIKELY(!hives_.empty())) tick_hives();
            if (UNLIKELY(!spawners_.empty())) tick_spawners();
            if (UNLIKELY(!trial_spawners_.empty())) tick_trial_spawners();
            if (UNLIKELY(!gateways_.empty())) tick_gateways();
            if (UNLIKELY(!bells_.empty())) tick_bells();
            if (UNLIKELY(!hearts_.empty())) tick_hearts();
            if (UNLIKELY(!gadgets_.empty())) tick_daylight_detectors();
            if (UNLIKELY(!hopper_order_.empty() || !tickers_.empty())) tick_hoppers();  // (and what ticks between them)
            if (UNLIKELY(!crafter_order_.empty())) tick_crafters();
            if (UNLIKELY(!lids_.empty())) tick_shulker_boxes();
            if (UNLIKELY(!moving_order_.empty())) tick_moving_pistons();
            if (UNLIKELY(!sign_editors_.open.empty())) tick_signs();
        }
        over(Phase::kBlockEntities);
        // "entityTracking": what the tick did is told in the tick - in a game that stands too. (Whoever went meanwhile has moved
        // the rows of others: who looks through whom is asked again.)
        const u64 t_told = base::now_ns();
        prepare_tracker();
        update_dirty_effects();
        tracker_.show_new(out_.data());
        tell_shown();
        tracker_.tell(out_.data());
        track_ns += base::now_ns() - t_told;
        over(Phase::kTracker);
        // LevelDebugSynchronizers.tick: behind the level's entities, in a game that stands too.
        if (UNLIKELY(debug_enabled_ != 0 || debug_awake_ || debug_asked_)) tell_minds();
        if (UNLIKELY(!put_out_.empty())) let_go();                 // the connections' tick: who is told to go is gone
        if (UNLIKELY(portal_players_ != 0)) handle_portals(true);  // (a player's own tick, in a game that stands too)
        tick_players();
        if (owes_rewards()) give_owed_rewards();       // (LOCATION, ENTER_BLOCK...)
        if (UNLIKELY(idle_timeout_ > 0)) kick_idle();  // (ServerGamePacketListenerImpl.tick: after the player's own)
        if (UNLIKELY(!unheard_from_.empty())) kick_unheard();
        if (UNLIKELY(++latencies_told_ > 600)) tell_latencies();
        // DedicatedServer.tickConnection: the console's lines after the connections' tick - so
        // what a line changes is shown by the next tick, and a `/tick` typed there is that tick's.
        over(Phase::kPlayers);
        run_console();
        over(Phase::kCommands);
        listen();
        over(Phase::kOthers);
        run_held();  // (the lines that waited for Mojang: server/commands/errands.cpp)
        if (UNLIKELY(Tables::lines_ready(*this))) Tables::run_lines(*this);  // (...and for the places of their maps)
        if (UNLIKELY(tests_ != nullptr)) TestRunner::tick(*this, runs);  // ("gameTests": behind the players, ahead of the chunks)
        say_owed();
        if (UNLIKELY(assorted_ != nullptr)) Assorted::tend(*this);
        over(Phase::kCommands);
        if (UNLIKELY(!notes_in_.empty())) run_notes();
        if (UNLIKELY(!loot_waits_.empty())) begin_waiting_loot();
        if (UNLIKELY(!copies_.empty())) tend_copies();
        if (UNLIKELY(!watched_.empty())) tend_watched();
        if (UNLIKELY(!framed_.empty() || !tracker_.frames_shown().empty())) tend_framed();
        autosave_players();
        if (UNLIKELY((tick_ + 1) % ticks_of(s_.autosave_seconds) == 0)) save_time();  // (with the autosave: what time it is)
        if (UNLIKELY(poi_.writing())) tend_poi_file();
        if (++tick_ % ticks_of(1) == 0) keepalives(base::now_ns());  // looked at once a second
        // The date once a minute: it changes once a day, and localtime_r takes glibc's lock of the time zone - in each
        // game's loop, a lock for nothing every second. (A mob made in the minute after midnight is made as the day
        // before would have made it.)
        if (UNLIKELY(tick_ % ticks_of(60) == 0)) look_at_the_date();
        if (UNLIKELY(commands_.version() != commands_sent_)) {  // a command was added or removed: everyone's tree is stale
            for (u32 pi = 0; pi < players_.size(); ++pi) send_commands(pi);
            commands_sent_ = commands_.version();
        }
        tell_scoreboard();  // what this loop counted, and what the other dimensions wrote of it since the last
        Locator::tick(*this);
        over(Phase::kHouse);
        if (UNLIKELY(!put_out_.empty())) let_go();  // (...and whoever a line of the console, or its own tick, has put out)
        // Who was marked to go to another dimension goes, as it is now: taken out of this world, the bytes of
        // this loop its last from here, and behind them the connection is the other game's (server/travel.cpp).
        if (owes_rewards()) give_owed_rewards();  // (what somebody's menu gave back as it was marked: run_notes)
        if (UNLIKELY(!departures_.empty())) leave_marked();
        mail_crossers();  // (and what is no player and left in this loop: the hub's to hand on)
        settle_debts();   // (before the chunks: who is sent one has what its block entities show with it)
        tracker_.purses().next_tick();
        send_chunks();  // MinecraftServer.tickChildren ends with "send chunks"
        workers_.kick();
        over(Phase::kChunksSent);
        const u64 t2 = base::now_ns();
        const u64 sent = flush();
        sent_bytes += sent;
        // ...and when the reactor has said so, the hub is handed the rest of each (the reactors were woken by
        // the flush: as a rule no wait at all).
        if (UNLIKELY(!departed_.empty())) finish_departures();
        over(Phase::kFlush);
        if (UNLIKELY(profiling_ != nullptr)) Profiling::loop_ends(*this, sent);
        const u64 t3 = base::now_ns();
        flush_ns += t3 - t2;
        const u64 took = t3 - t0;
        u64& sample = tick_times_[tick_ % kTickSamples];  // MinecraftServer.tickServer, "tallying"
        tick_times_sum_ += took - sample;
        sample = took;
        busy_ns += took;
        worst_ns = std::max(worst_ns, took);
        if (tick_ % kStatsEvery == 0) {
            LOG_DEBUG(
                "%s: %.3f ms avg, %.3f ms worst, %.3f ms of it the entity tracker, %.3f ms the entities' own ticks, %.3f ms "
                "flush, %.3f ms block ticks; "
                "%.1f KiB/tick sent; %zu players, %u entities (%u at rest), %zu chunks (%zu on their way, %zu to be written, "
                "%zu with random ticks to run), %llu scheduled ticks, %.1f MiB of world, %.1f MiB of chunks half made and %u "
                "tasks out that make more; %zu mobs doze; %u players sent on, %u of them a loop late",
                dim_.thread, static_cast<double>(busy_ns) / kStatsEvery / 1e6, static_cast<double>(worst_ns) / 1e6,
                static_cast<double>(track_ns) / kStatsEvery / 1e6, static_cast<double>(move_ns) / kStatsEvery / 1e6,
                static_cast<double>(flush_ns) / kStatsEvery / 1e6, static_cast<double>(block_ns) / kStatsEvery / 1e6,
                static_cast<double>(sent_bytes) / kStatsEvery / 1024.0, players_.size(), ents_.size(), asleep_,
                world_.chunk_count(), world_.loading_count(), world_.store().waiting(), world_.random_chunks().size(),
                static_cast<unsigned long long>(world_.block_ticks().count() + world_.fluid_ticks().count()),
                static_cast<double>(world_.memory_bytes()) / (1024.0 * 1024.0),
                static_cast<double>(world_.store().generation() ? world_.store().generation()->kept_bytes() : 0) /
                    (1024.0 * 1024.0),
                world_.store().generation() ? world_.store().generation()->running() : 0u, dozing_.size(), sent_on_,
                sent_on_late_);
            busy_ns = worst_ns = track_ns = move_ns = flush_ns = block_ns = sent_bytes = 0;
        }

        const u64 now = base::now_ns();
        if (UNLIKELY(sprinting)) rate_.sprint_time_spent += now - rate_.sprint_tick_start;  // ServerTickRateManager.endTickWork
        // When the next loop begins. A game that runs says so itself: at its rate. One that stands
        // or sprints is led by the hub - which begins every game's loop together, so that a frozen
        // server is one sequence of loops whatever its threads do (docs/conventions/dimensions.md,
        // "Time") - and is told when this game's own next loop would be due: at once after a tick
        // of a sprint, at its rate otherwise. With one game that is when it begins.
        u64 due = 0;
        if (!sprinting) {
            if (now < next)
                due = next;
            else if (now - next > base::kNsPerSec)
                next = now;  // fell more than a second behind: do not try to replay the backlog
        }
        if (UNLIKELY(s_.tick_on_ping && !sprinting))
            due = now + rate_.ns_per_tick;  // (as long after this one: none is made up for)
        led_ = (rate_.frozen || rate_.sprinting() || paused_ || s_.tick_on_ping) && !stop_requested_;
        if (UNLIKELY(led_)) {
            await_begin(due);
            if (UNLIKELY(paused_)) next = base::now_ns();  // (that was no tick that took long: nothing is made up for)
        } else if (due) {
            rest(next);
        }
    }
    stop_with_the_hub();
    while (!players_.empty()) {  // (disconnectForShutdown: "this.connection.handleDisconnectionOnShutdown()", on the spot)
        const u32 last = static_cast<u32>(players_.size()) - 1;
        if (LIKELY(!players_[last].put_out)) tell_to_go(last, Text::translatable(kServerStops));
        remove_player(last);
    }
    for (auto& r : reactors_) r->wake();
    world_.store().stop_generation();  // what is not made yet is not waited for
    // (Both are told before either is waited for: a wait is for whatever is out, and what comes back must send nothing more.)
    locating_.stopped = strongholds_.stopped = true;
    stop_locating();
    stop_strongholds();
    Structures::finish(*this);
    Profiling::stop(*this);
    save_world();
    // The hub has it all - who left with what, what world.json keeps - and is told that nothing
    // more comes: it writes the files, and the server ends when they are written.
    box_.send(kHub, MailKind::kStopped);
    box_.flush();
    while (UNLIKELY(!box_.settled())) {  // (a ring was full: the hub is reading)
        std::this_thread::yield();
        box_.flush();
    }
}

// Behind whatever the tracker has just shown: what somebody has to say of who sees it, and what was heard and said of it as it
// was made, which is nothing to a client that has not been told of it.
void Game::tell_shown() {
    if (UNLIKELY(!tracker_.sightings().empty())) tell_seen();  // (whose bar goes with it)
    if (UNLIKELY(!entity_sounds_.empty())) send_entity_sounds();
    if (UNLIKELY(!new_entity_events_.empty())) send_new_entity_events();
}

// The hub's mail: read at the top of a loop, acted on where the loop has always done what it
// asks for - a player joins behind the loop's packets, the console's lines run after the
// connections' tick. A loop the hub began reads what was mailed before it began and no more
// (server/mail.hpp); one this game began by itself reads everything there is.
// What the tracker reads of the players beside the entity table, as of now: which chunks each still waits
// for, and who looks through whom, or sits on what.
void Game::prepare_tracker() {
    pending_views_.resize(players_.size());
    u32 elsewhere = 0;
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        const ChunkSender& cs = senders_[pi];
        pending_views_[pi] = {cs.bits, cs.x0, cs.z0, cs.side, cs.pending};
        elsewhere |= ents_.flags[pi] & (entity::flag::kCameraAway | entity::flag::kMounted);
        if (ents_.flags[pi] & entity::flag::kMoved) waypoints_.nudge(pi);  // (ServerChunkCache.move, before the tracker forgets)
    }
    tracker_.set_pending_chunks(pending_views_.data());
    // Who looks through whom, or rides whom, for the tracker - which tells such a one of an entity's
    // attributes what the entity's own client is told. Looked up only while somebody does.
    if (UNLIKELY(elsewhere)) {
        camera_rows_.resize(players_.size());
        for (u32 pi = 0; pi < players_.size(); ++pi)
            camera_rows_[pi] = players_[pi].camera == Player::kNoCamera ? vehicle_of(pi)
                               : players_[pi].camera_part               ? kNone  // (a part has no attributes to be told of)
                                                                        : ents_.resolve(players_[pi].camera);
    }
    tracker_.set_cameras(elsewhere ? camera_rows_.data() : nullptr, (elsewhere & entity::flag::kCameraAway) != 0);
}

void Game::read_mail() {
    box_.read(kHub, led_ ? begun_ : Mail::kEverything,
              [&](MailKind kind, std::span<const u8> bytes, std::unique_ptr<Parcel>& parcel) {
                  switch (kind) {
                      case MailKind::kArrival:
                          if (!parcel) break;
                          arrivals_.emplace_back(static_cast<Traveller*>(parcel.release()));
                          arrivals_.back()->owed_from = static_cast<u32>(owed_.size());
                          arrivals_.back()->said_at = said_;
                          break;
                      case MailKind::kCrossed:
                          if (parcel) take_crossers(std::unique_ptr<Crossers>(static_cast<Crossers*>(parcel.release())));
                          break;
                      case MailKind::kNote: notes_in_.emplace_back(bytes.begin(), bytes.end()); break;
                      case MailKind::kFor: for_one_.push_back({kind, {bytes.begin(), bytes.end()}}); break;
                      case MailKind::kConsole:
                          console_lines_.push_back({{reinterpret_cast<const char*>(bytes.data()), bytes.size()},
                                                    parcel ? static_cast<cmd::Listening&>(*parcel).listener : nullptr});
                          break;
                      case MailKind::kKick: {
                          Kick kick;
                          if (bytes.size() < sizeof kick) break;
                          std::memcpy(&kick, bytes.data(), sizeof kick);
                          hub_kicks_.push_back({kick.conn, std::string(reinterpret_cast<const char*>(bytes.data()) + sizeof kick,
                                                                       bytes.size() - sizeof kick)});
                          break;
                      }
                      // What everyone hears: counted (heard_), said to this game's players - and owed to whoever
                      // this very mail has brought from another dimension and is no player yet (admit_arrivals):
                      // the hub passed it on behind that arrival, so the game it left never said it to it.
                      case MailKind::kSet:
                      case MailKind::kTell:
                      case MailKind::kChat:
                          ++heard_;
                          if (kind == MailKind::kSet)
                              hear_setting(bytes);
                          else if (kind == MailKind::kTell)
                              hear_tell(bytes);
                          else
                              hear_chat(bytes);
                          if (UNLIKELY(!arrivals_.empty())) owed_.push_back({kind, {bytes.begin(), bytes.end()}});
                          break;
                      case MailKind::kBar: hear_bar(bytes); break;
                      case MailKind::kRoster: hear_roster(bytes); break;
                      case MailKind::kClockSync: hear_clocks(bytes); break;
                      case MailKind::kSaveAll:
                      case MailKind::kSavedAll: {
                          SaveWord word;
                          if (bytes.size() != sizeof word) break;
                          std::memcpy(&word, bytes.data(), sizeof word);
                          hear_save(kind, word);
                          break;
                      }
                      case MailKind::kPause:
                          paused_ = !bytes.empty() && bytes[0] != 0;
                          if (paused_)
                              save_all_ = true;
                          else
                              look_at_the_date();  // (it may be another day by now)
                          break;
                      case MailKind::kPacks:
                          if (parcel) Packs::hear(*this, std::unique_ptr<PackWord>(static_cast<PackWord*>(parcel.release())));
                          break;
                      case MailKind::kStop: hub_stop_ = true; break;
                      case MailKind::kLast: hub_last_ = true; break;
                      default: break;
                  }
              });
}

// Until the next tick. What the workers finish meanwhile is taken as it comes: a chunk that is made in stages goes on to its next
// stage now, not a tick later - which would be a tick a stage, with the workers idle in between.
void Game::rest(u64 until_ns) {
    base::Bell& bell = box_.bell();
    for (;;) {
        const u32 seen = bell.seen();  // (the count first, then the look: base/bell.hpp)
        // (Ahead of whoever may ask for this game: one that is asked for again and again has its own tick between.)
        if (base::now_ns() >= until_ns) return;
        floor_.wait(seen, until_ns, true);
    }
}

// FloorEnd::Meanwhile. A worker stands where a game has not taken what it finished, so whoever stands still takes it.
bool Game::take_finished(void* game, u64 until_ns) {
    Game& g = *static_cast<Game*>(game);
    base::Workers& workers = g.workers_;
    if (LIKELY(workers.in_flight() == 0 || !workers.ready())) return false;
    workers.poll(until_ns);
    if (UNLIKELY(g.s_.tick_on_ping) && workers.in_flight() == 0)
        g.box_.ring_hub();  // (it may wait for just that: Hub::when_asked)
    return true;
}

// This game is ready to tick: the hub is told, and begins every game's first loop together.
void Game::await_start() {
    box_.send(kHub, MailKind::kReady);
    box_.flush();
    base::Bell& bell = box_.bell();
    for (;;) {
        const u32 seen = bell.seen();
        if (box_.begun() != begun_) break;
        floor_.wait(seen, base::now_ns() + 250 * base::kNsPerMs, true);
    }
    begun_ = box_.begun();
    box_.set_loop(begun_);
}

// This loop is over, and the next begins when the hub says so. What the workers finish before
// it is due is taken as it comes, as in a loop that waits by itself.
void Game::await_begin(u64 due_ns) {
    const bool busy = UNLIKELY(paused_) && unsettled();
    // (Nobody is on, and nothing goes on: what is kept here to be quick with the next one is not worth keeping.)
    if (UNLIKELY(paused_) && !busy) {
        world_.shrink();
        pool_.drop();
    }
    box_.send_as(kHub, MailKind::kLoopEnded, LoopEnded{due_ns, busy});
    box_.flush();
    base::Bell& bell = box_.bell();
    for (;;) {
        const u32 seen = bell.seen();
        if (box_.begun() != begun_) break;
        const u64 now = base::now_ns();
        // (That this loop has ended may stand behind more than the hub's ring had room for: what this loop said is flushed until
        // the hub has all of it, or it would never hear that, and begin nobody.)
        const u64 most = box_.before_sleep(now < due_ns       ? due_ns - now
                                           : paused_ && !busy ? base::Bell::kUntilRung
                                                              : 250 * base::kNsPerMs);
        floor_.wait(seen, now + most, true);
    }
    begun_ = box_.begun();
    box_.set_loop(begun_);  // (what this game mails from here on is this loop's)
}

// Something is under way here that a later loop has to go on with - a chunk is asked for or is being written, a line waits for
// its answer, somebody waits for a place: a server that nobody is on loops for it until it is done (Hub::sleeps).
bool Game::unsettled() {
    // (What the others did for a line of this one - mail, what they asked their workers for - they see to in a loop: one more is
    // begun for all, behind which each says for itself. Asked first: it is asked once.)
    return floor_.had() || workers_.in_flight() != 0 || world_.store().busy() || world_.loading_count() != 0 || save_all_ ||
           (save_now_ && writes_level()) || saving() || !console_lines_.empty() || !held_.empty() || !owed_words_.empty() ||
           !notes_in_.empty() || !arrivals_.empty() || !came_across_.empty() || !locals_.empty() || !gateway_searches_.empty() ||
           !loot_waits_.empty() || !routed_.none() || poi_.writing() || assorted_ != nullptr || !packs_->lines.empty() ||
           packs_->news() || Tables::lines_ready(*this) || TestRunner::unsettled(*this) || shared_.recorder().waits();
}

// The server stops - `/stop` was run here, which the hub is told now, or the hub has said so. This game has
// left its loop: it sends nobody on any more, and says so (kQuiet) when whoever it had sent on is mailed. Who
// is handed over to it from here on is its all the same - somebody who joined as the hub heard of the stop,
// somebody another game sent on in its last loop: the hub says when nobody more comes (MailKind::kLast, its
// last word, when every game is quiet), and who came is turned away - with what is kept of it, which the hub
// writes: nobody is lost between two dimensions.
void Game::stop_with_the_hub() {
    floor_.leave();  // (before anything else: nobody waits for a game that has no loop)
    // (Who was marked to leave when this loop ended has left; who was marked in a loop that did not end stays - with what it
    // rides -, and is put out with the others.)
    for (const Departure& d : departures_)
        if (const u32 pi = ents_.resolve(d.who); pi < players_.size() && d.arrival.rides) sit_again(pi, d);
    departures_.clear();
    while (UNLIKELY(!departed_.empty())) {
        finish_departures();
        if (!departed_.empty()) std::this_thread::yield();
    }
    mail_crossers();  // (what left in a loop that did not end)
    stop_telling_places();
    stop_saves();
    Assorted::stop(*this);
    Tables::stop_lines(*this);
    run_last_lines();  // (what they change is the hub's to write: ahead of this game's last word)
    say_owed();
    if (!hub_stop_) box_.send(kHub, MailKind::kStopAsked);
    box_.send(kHub, MailKind::kQuiet);
    box_.flush();
    led_ = false;  // (everything is read)
    base::Bell& bell = box_.bell();
    for (;;) {
        const u32 seen = bell.seen();
        read_mail();
        say_too_late();
        if (hub_last_) break;
        if (take_finished(this, 0)) continue;
        bell.sleep(seen, box_.before_sleep(50 * base::kNsPerMs));
    }
    for (const auto& t : arrivals_) turn_away(*t, kServerStops);
    arrivals_.clear();
    // What is no player and came from another dimension is this world's to keep: placed now, its chunks read
    // here (it has left the other world, and nobody writes it but this one).
    if (!came_across_.empty()) place_crossers(true);
    run_notes(true);
}

void Game::drain(u32 ri) {
    net::Reactor& r = *reactors_[ri];
    base::ByteBuf* b;
    while (r.recycled(owner_).pop(b)) pool_.put(b);

    // What the last loop's end read ahead of this ring, on its way to a Routed (finish_departures): first, so
    // that every connection's records are acted on in the order they came.
    if (UNLIKELY(!carry_[ri].empty())) {
        std::vector<u8> ahead;
        ahead.swap(carry_[ri]);
        for (usize at = 0; at + sizeof(u32) <= ahead.size();) {
            u32 n;
            std::memcpy(&n, ahead.data() + at, sizeof n);
            at += sizeof n;
            InHeader h;
            std::memcpy(&h, ahead.data() + at, sizeof h);
            on_record(ri, h, ahead.data() + at + sizeof h, n - static_cast<u32>(sizeof h));
            at += n;
        }
    }
    base::SpscBytes& in = r.inbound(owner_);
    const u8* rec;
    u32 n;
    while (in.front(rec, n)) {
        InHeader h;
        std::memcpy(&h, rec, sizeof h);
        on_record(ri, h, rec + sizeof h, n - static_cast<u32>(sizeof h));
        in.pop(n);
    }
    in.release();
}

// One record of a reactor's port: a packet of a player of this game's, or what a connection does that changes
// hands - towards this game (routed_: its player follows by mail) or away from it (departed_).
void Game::on_record(u32 ri, const InHeader& h, const u8* payload, u32 plen) {
    if (LIKELY(h.kind == InKind::Packet)) {
        const u32 pi = slot_to_player_[ri][h.slot];
        if (LIKELY(pi != kNone && players_[pi].gen == h.gen)) {
            take_packet(pi, payload, plen);
        } else if (UNLIKELY(!departed_.empty()) && departed_record(ri, h, payload, plen)) {
            // Of one that has left for another dimension: it goes along, and is run where it arrives.
        } else if (UNLIKELY(!routed_.none()) && routed_.packet({ri, h.slot, h.gen}, payload, plen) == Routed::Kept::kFull) {
            // Nobody's - a player that was put out - or of one on its way here, for whom it is
            // kept: and one that sends more than is kept is closed (Strays::kMaxBytes).
            LOG_WARN("a connection sent too much before its player was here: it is closed");
            post(ri, {h.slot, h.gen, OutKind::SendClose, 0, nullptr});
        }
    } else if (h.kind == InKind::Routed) {
        // The reactor's word of a handover: of one that left here (its traveller may be mailed), or the
        // connection is this game's - its player follows by mail, or is here.
        if (LIKELY(departed_.empty()) || !departed_record(ri, h, payload, plen)) routed_.begin({ri, h.slot, h.gen});
    } else if (h.kind == InKind::Leave) {
        if (UNLIKELY(!departed_.empty()) && departed_record(ri, h, payload, plen)) return;  // (the game it goes to lets go of it)
        on_leave(ri, h);
    }
}

// What this loop wrote for each player is handed over, plain: its connection's reactor enciphers it (net::Reactor::encipher).
u64 Game::flush() {
    u64 bytes = 0;
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        base::ByteBuf* b = out_[pi];
        if (b->len == 0) continue;
        const Player& p = players_[pi];
        bytes += b->len;
        b->tag = net::buf_tag(owner_);
        post(p.reactor, {p.slot, p.gen, OutKind::Send, 0, b});
        out_[pi] = pool_.get(kOutInitial);
    }
    for (u32 ri = 0; ri < reactors_.size(); ++ri) {
        if (touched_[ri]) reactors_[ri]->wake();
        touched_[ri] = 0;
    }
    box_.flush();  // what this loop mailed becomes visible together, as what it sent does
    return bytes;
}

// ---------------------------------------------------------------------------- join / leave

// Somebody the hub handed over does not become a player: its connection is closed - told why, if
// there is something to tell - and the hub has its seat back.
void Game::turn_away(const Traveller& t, std::string_view key) {
    base::ByteBuf* b = nullptr;
    if (!key.empty()) {
        text_scratch_.clear();
        Text::translatable(key).encode(text_scratch_);
        b = pool_.get(256);
        write_packet(*b, t.transport.threshold, cb::DisconnectComponent{{text_scratch_.data, text_scratch_.len}});
        b->tag = net::buf_tag(owner_);
    }
    post(t.conn.reactor, {t.conn.slot, t.conn.gen, OutKind::SendClose, 0, b});
    if (t.session)
        for (const Crossing& c = static_cast<const Crossing&>(*t.session); const WaitingLine& w : c.waiting)
            LOG_INFO("%s has left, and this is not done: /%s", c.player.name.c_str(), w.line.c_str());
    // One that was a player in another dimension a loop ago has a file that no disk holds: it is written as it
    // left there - it never arrived. (One that joins has what the disk has.)
    std::unique_ptr<Bytes> kept;
    if (t.session && keeps_players()) {
        kept = std::make_unique<Bytes>();
        kept->data = t.file;
    }
    box_.send_as(kHub, MailKind::kLeft, Left{t.seat, t.conn}, {}, std::move(kept));
}

// Those the hub handed over become players, in the order they came to the server in. Who comes from another
// dimension comes in two steps (server/travel.cpp): all of them are in this level before any is told what was
// said behind its teleport - as a command that sends several says what it did when all of them are there.
void Game::admit_arrivals() {
    // Who comes by a portal is nobody here until the other side is found - which may wait for chunks (in vanilla
    // the tick that sent it reads them where it stands): it stays a traveller for those loops, and what everyone
    // hears is kept for it with the rest (owed_).
    // (And who comes with what it rides, for as long as that takes: it is not there without that.)
    bool ridden = false;
    for (const auto& t : arrivals_) {
        if (!t->session) {
            t->waits = newcomer_waits(*t);
            continue;
        }
        const bool rides = t->arrival.rides, asks = t->arrival.by_portal() || ((rides || t->arrival.beside) && !t->found);
        t->waits = asks && place_traveller(*t) == Found::kWaits;
        ridden |= rides;
    }
    if (UNLIKELY(ridden))
        for (const auto& t : arrivals_)
            if (!t->waits && !t->goes_on && mount_is_coming(*t)) t->waits = true, ++t->waited;
    bound_strays(arrivals_);
    for (const auto& t : arrivals_)
        if (!t->waits) admit(*t);
    if (UNLIKELY(ridden)) arrive_mounted();
    for (const auto& t : arrivals_)
        if (!t->waits && t->session) settle(*t);
    // What each sent on the way, in the order it sent it: what whoever had its connection before read of it, then what this game
    // did. When all of them have been told what they missed: what one says here now, everybody hears once, and behind that. The
    // gates that are there do the rest - a move is ignored while its teleport is not confirmed.
    for (const auto& t : arrivals_) {
        if (t->waits || t->strays.full || t->kept.full) continue;  // (more than is kept: it is being closed)
        run_strays(t->conn, t->strays);
        run_strays(t->conn, t->kept);
    }
    std::erase_if(arrivals_, [](const std::unique_ptr<Traveller>& t) { return !t->waits; });
    // (What is owed is kept from the first that still waits on: where somebody always does, it would grow for as long.)
    u32 told = static_cast<u32>(owed_.size());
    for (const auto& t : arrivals_) told = std::min(told, t->owed_from);
    owed_.erase(owed_.begin(), owed_.begin() + told);
    for (const auto& t : arrivals_) t->owed_from -= told;
}

// A join of somebody who has never been here: it waits until its place is found (PrepareSpawnTask: "loadedPosition.position()
// ... .orElseGet(() -> PlayerSpawnFinder.findSpawn(spawnLevel, respawnData.pos()))", for whose future the configuration
// waits). It is nobody's player meanwhile: whom the hub wants out - its profile logs in once more, is banned -, and one whose
// connection is gone, waits for nothing, and admit lets go of it (PrepareSpawnTask.close; handleConfigurationFinished asks
// whether it may be here behind that task, and nobody ever hears that it was).
// So does one whose file has it in a dimension that this server leaves out (begin_at_spawn).
bool Game::newcomer_waits(Traveller& t) {
    if ((t.has_file && LIKELY(there_.has(player_dimension(t.file)))) || t.closed || t.strays.full || t.found ||
        !t.kicks.empty() || routed_.gone(t.conn))
        return false;
    double at[3];
    if (!find_spawn_place(t.arrival.search, world_begins(), at)) return true;
    t.found = true;
    t.placed.x = at[0], t.placed.y = at[1], t.placed.z = at[2];
    return false;
}

// Where one that came by a portal will stand (find_place), as its arrival says from here on.
Game::Found Game::place_traveller(Traveller& t) {
    const Crossing& c = static_cast<const Crossing&>(*t.session);
    // (Of who rides, or looks through one that does: it is what that rides whose place is looked for, and the player's is behind
    // it.)
    const bool rides = t.arrival.rides, behind_it = rides || t.arrival.beside;
    Placed at;
    Coming who = coming(t.arrival, !behind_it, behind_it ? nullptr : &c.player.respawn);
    who.spectator = !behind_it && c.player.spectator();
    Found found = find_place(t.arrival, who, false, at);
    if (found == Found::kWaits) return found;
    if (found == Found::kBounces) {  // (it has a place where it left: back it goes)
        at = {};
        at.on = t.arrival.from, at.on_kind = Arrival::kBounce;
        found = t.arrival.from == dimension_ ? Found::kPlaced : Found::kGoesOn;
        at.as_saved = found == Found::kPlaced;
    }
    if (UNLIKELY(rides)) t.vehicle_at = at;
    if (UNLIKELY(behind_it) && found == Found::kPlaced && !at.as_saved) at = behind(t.arrival.seat, at);
    t.found = true;
    t.placed = at;
    t.goes_on = found == Found::kGoesOn;
    if (t.goes_on) return found;
    Arrival& a = t.arrival;
    if (at.as_saved) {
        a.kind = Arrival::kBounce;  // (arrive reads the place out of its file)
        return found;
    }
    a.kind = Arrival::kExact;
    a.x = at.x, a.y = at.y, a.z = at.z;
    a.yaw = at.yaw, a.pitch = at.pitch;
    a.vx = at.vx, a.vy = at.vy, a.vz = at.vz;
    a.on_ground = at.on_ground;
    a.told_yaw = at.told_yaw, a.told_pitch = at.told_pitch, a.relatives = at.relatives;
    return found;
}

// One whose `respawn_waiting` is set: asked again with the next loop.
void Game::wait_to_respawn(u32 pi) {
    players_[pi].respawn_waiting = true;
    respawn_waits_ = true;
}

void Game::run_waiting_respawns() {
    respawn_waits_ = false;  // (respawn sets it again for whoever still waits)
    for (u32 pi = 0; pi < players_.size(); ++pi)
        if (players_[pi].respawn_waiting) respawn(pi);
}

void Game::admit(Traveller& t) {
    if (t.session) return arrive(t);  // from another dimension (server/travel.cpp)
    const bool gone = t.closed || !t.kicks.empty() || routed_.gone(t.conn);
    JoinInfo info;
    const bool known = decode_join(t.join.data(), static_cast<u32>(t.join.size()), info);
    // PlayerList.loadPlayerData. A file that cannot be read is not half taken: the player starts anew, and the file is set aside
    // before it is next saved (PlayerDataStorage.backup: "_corrupted_").
    PlayerData data;
    const bool has_data = t.has_file && known && !gone && read_player(t.file, data);
    if (t.has_file && known && !gone && !has_data) {
        LOG_WARN("what is kept of %s cannot be read: it joins as a new player", info.name.c_str());
        t.has_file = false;
        box_.send_as(kHub, MailKind::kNotRead, Save{info.uuid.hi, info.uuid.lo});
        if ((t.waits = newcomer_waits(t))) return;  // (...and as one it waits for its place, among the arrivals)
    }
    Strays& kept = t.kept;
    routed_.take(t.conn, kept);
    if (t.closed || kept.left) {
        // Gone before anybody held it: it never was a player. The slot is this game's to give back.
        post(t.conn.reactor, {t.conn.slot, t.conn.gen, OutKind::Release, 0, nullptr});
        box_.send_as(kHub, MailKind::kLeft, Left{t.seat, t.conn});
        return;
    }
    if (!t.kicks.empty()) return turn_away(t, t.kicks.front());  // (the hub wanted it out while it waited for its place)
    if (t.strays.full || kept.full) return turn_away(t, {});     // it sent more than is kept for one who is no player yet
    if (!known) return turn_away(t, "multiplayer.disconnect.generic");
    DCHECK(has_data || t.found);
    if (has_data && UNLIKELY(!there_.has(data.dimension))) begin_at_spawn(data, info.name, t.placed);
    finish_join(t, info, has_data ? &data : nullptr);
}

void Game::run_strays(ConnId conn, const Strays& strays) {
    reading_ = true;
    strays.each([&](const u8* body, u32 n) {
        // (A packet may put its player out: what it sent behind that is nobody's.)
        const u32 pi = slot_to_player_[conn.reactor][conn.slot];
        if (pi == kNone || players_[pi].gen != conn.gen) return false;
        take_packet(pi, body, n);  // (one of them may send it on to another dimension: the rest goes along)
        return true;
    });
    reading_ = false;
}

// The hub wants these out: somebody logs in under the profile of one that is here. One that is not
// here may have left by itself - which has been reported, and is all the hub waits for - or gone to
// another dimension: the hub is told that it is not here, and says it to the game the roster names.
// (Behind the traveller: of one whose traveller is not mailed yet, the kick waits with it.)
void Game::run_hub_kicks() {
    for (HubKick& k : hub_kicks_) {
        const u32 pi = slot_to_player_[k.conn.reactor][k.conn.slot];
        if (pi != kNone && players_[pi].gen == k.conn.gen) {
            kick(pi, k.reason);
            continue;
        }
        if (const auto waits = std::find_if(arrivals_.begin(), arrivals_.end(), [&](const auto& t) { return t->conn == k.conn; });
            waits != arrivals_.end()) {
            (*waits)->kicks.push_back(k.reason);  // (it came by a portal and has no place yet: when it is a player)
            continue;
        }
        const auto on_its_way =
            std::find_if(departed_.begin(), departed_.end(), [&](const Departed& d) { return d.traveller->conn == k.conn; });
        std::vector<u8> record(sizeof(Kick) + k.reason.size());
        const Kick kick{k.conn};
        std::memcpy(record.data(), &kick, sizeof kick);
        copy_bytes(record.data() + sizeof kick, k.reason.data(), k.reason.size());
        if (on_its_way != departed_.end())
            on_its_way->held.push_back({MailKind::kKick, std::move(record)});
        else
            box_.send(kHub, MailKind::kKick, record);
    }
    hub_kicks_.clear();
}

// What the hub says to one player of what everyone heard (MailKind::kFor): it was between two games when it
// was said. One that is not here was sent on, or has left: as a kick for it, back to the hub.
void Game::run_hub_words() {
    for (HubWord& word : for_one_) {
        For f;
        if (word.bytes.size() < sizeof f) continue;
        std::memcpy(&f, word.bytes.data(), sizeof f);
        const u32 pi = f.conn.reactor < slot_to_player_.size() ? slot_to_player_[f.conn.reactor][f.conn.slot] : kNone;
        if (pi != kNone && players_[pi].gen == f.conn.gen) {
            say_to(pi, static_cast<MailKind>(f.kind), std::span<const u8>(word.bytes).subspan(sizeof f));
            continue;
        }
        if (const auto waits = std::find_if(arrivals_.begin(), arrivals_.end(), [&](const auto& t) { return t->conn == f.conn; });
            waits != arrivals_.end()) {
            (*waits)->words.push_back(std::move(word.bytes));  // (said when it is a player: settle)
            continue;
        }
        const auto on_its_way =
            std::find_if(departed_.begin(), departed_.end(), [&](const Departed& d) { return d.traveller->conn == f.conn; });
        if (on_its_way != departed_.end())
            on_its_way->held.push_back(std::move(word));
        else
            box_.send(kHub, MailKind::kFor, word.bytes);
    }
    for_one_.clear();
}

// A record of what everyone hears, to one player: what hear_tell, hear_chat and hear_setting do for all. (It was between two
// games when they did, and hears it now, each game's words in their order.)
void Game::say_to(u32 pi, MailKind kind, std::span<const u8> record) {
    switch (kind) {
        case MailKind::kTell: {
            Tell tell;
            if (record.size() <= sizeof tell) break;
            std::memcpy(&tell, record.data(), sizeof tell);
            tell_one(pi, tell, record.subspan(sizeof tell));
            break;
        }
        case MailKind::kChat:
            if (begin_heard_chat(record, chat::Relay::Reach::kLate)) chat_one(pi);
            break;
        case MailKind::kSet: {
            // Of what the server is set to, a player is told by the level it arrives in (its difficulty, its
            // clocks, how it ticks: Game::arrive) and by its game's copy (who is an operator). What is left is what
            // a setting does to every player there is - a default game mode that is forced on everyone - and what a game rule
            // tells every client.
            SetHeader h;
            i64 number;
            if (record.size() != sizeof h + sizeof number) break;
            std::memcpy(&h, record.data(), sizeof h);
            std::memcpy(&number, record.data() + sizeof h, sizeof number);
            if (h.setting == Setting::kDefaultGameMode && s_.force_gamemode) set_game_mode(pi, static_cast<GameType>(number));
            tell_game_rule(pi, h.setting);
            break;
        }
        default: break;
    }
}

// The row of a player that is this game's from here on. A player's row in the entity table is its
// index here (the store keeps players in front), and its seat - its slot in every entity table, the id
// its client is told - is the one the hub gave it. Whoever is near is shown it by the tracker at the
// end of this tick, behind its tab-list entry - a client drops an add_entity for a player it has no
// entry for.
u32 Game::seat_player(Player&& made, u32 seat, double x, double y, double z, float yaw, float pitch, i32 view, u8 chat_visibility,
                      bool body) {
    // ServerLevel.addPlayer: whatever is in the level with its UUID - a pig that a command gave it while the player was not
    // here - is put out ("Force-added player with duplicate UUID", remove(DISCARDED)): two of one UUID are one to a client,
    // which would not be shown the player. (Not copied: vanilla means the player's older self and casts it to one, so with
    // a pig there it throws - "Couldn't place player in world" -, and nobody of that UUID gets in for as long as it is.)
    if (const u32 other = ents_.find(made.uuid); UNLIKELY(other != kNone) && other >= players_.size()) {
        LOG_WARN("%s has the UUID of an entity of type %u that is here: that one is put out", made.name.c_str(),
                 ents_.type[other]);
        remove_entity(ents_.slot[other]);
    }
    const u32 pi = static_cast<u32>(players_.size());
    ++people_changes_;
    players_.push_back(std::move(made));
    const Player& p = players_[pi];
    entity::Store::Moves moved;
    const u32 ei = tracker_.spawn(entity_type::kPlayer, true, p.uuid, x, y, z, yaw, pitch, moved, seat);
    DCHECK(ei == pi && ents_.slot[pi] == seat);
    (void)ei;
    ents_.teams.put(seat, static_cast<u16>(team_of_player(p.name)));
    if (seat < movers_.size()) movers_[seat] = {};  // (whose slot it was is gone)
    if (body) {
        enter_push_grid(seat, x, z, entity_type::kInfo[entity_type::kPlayer].width);
    } else {
        if (movers_.size() <= seat) movers_.resize(static_cast<usize>(seat) + 1);
        ents_.flags[pi] |= entity::flag::kGone;  // out of the level: shown to nobody, and nothing to it
    }
    movers_[seat].born = entity_tick_;
    movers_[seat].order = static_cast<u32>(tick_order_.size());  // (entityTickList.add: behind whoever is in the level)
    Locator::seated(*this, body);
    pcx_.push_back(chunk_of(x));
    pcz_.push_back(chunk_of(z));
    forget_near();  // (players_near's lists are of the rows there were)
    pview_.push_back(view);
    pload_.push_back(0);  // (it has no view yet: apply_view)
    tracker_.set_view_distance(pi, static_cast<u32>(view));
    senders_.emplace_back();
    ack_.push_back(-1);
    chat_to_.emplace_back();
    chat_visibility_.push_back(chat_visibility);
    // Its attributes are looked at with its first tick (ServerPlayer.tick: how far it reaches;
    // LivingEntity.aiStep: its speed).
    dirty_.push_back(kAttrDirty | kAttrFresh);
    out_.push_back(pool_.get(kOutInitial));
    slot_to_player_[p.reactor][p.slot] = pi;
    return pi;
}

// What a player's file says of it (ServerPlayer.load, readAdditionalSaveData). `joining`: a new ServerPlayer
// reads it - else it is the ServerPlayer that was in another dimension a loop ago (server/travel.cpp), which
// has in its Player what a file says a second time, and is no new one: what vanilla does to a player because
// it was read from a tag is not done to it.
void Game::take_saved(u32 pi, PlayerData& saved, bool joining) {
    Player& p = players_[pi];
    const u32 slot = ents_.slot[pi];
    if (saved.on_ground) ents_.flags[pi] |= entity::flag::kOnGround;
    tracker_.created_on_ground(pi);
    if (joining) {
        p.flying = saved.flying;
        // "setSharedFlag(7, input.getBooleanOr("FallFlying", false))": its client, a new one, glides when it hears of that.
        p.own.glides = saved.glides;
        ents_.set_shared_flag(pi, entity::shared_flag::kFallFlying, saved.glides);
    }
    for (u32 i = 0; i < inv::kSize; ++i) p.menu.inv.items[i] = std::move(saved.items[i]);
    if (!joining) p.menu.looked_at_all();  // (the same InventoryMenu: what it had was found where it left, Game::take_out)
    for (u32 i = 0; i < Chest::kSlots; ++i) p.ender[i] = std::move(saved.ender[i]);
    p.menu.inv.selected = saved.selected;
    if (UNLIKELY(!saved.tags.empty())) ents_.make_cold(pi).tags = std::move(saved.tags);  // Entity.load: Tags
    // LivingEntity.readAdditionalSaveData: the attributes it had (read_player has seen that
    // they can be read) - and Player's, after it: "getAttribute(MOVEMENT_SPEED).setBaseValue(
    // abilities.getWalkingSpeed())", so the base of a player's speed is its abilities'
    // 0.1f again with every visit. A modifier on it stays.
    Reader kept(saved.attributes.data(), saved.attributes.size());
    if (!saved.attributes.empty()) ents_.attrs.load(slot, kept);
    Locator::take_icon(*this, pi, saved.icon);
    if (joining) ents_.attrs.set_base(slot, entity::attr::kMovementSpeed, static_cast<double>(0.1f));
}

// It was in a dimension that this server leaves out (elaine.json), and the hub has sent it here: it stands where a newcomer does,
// with all it has, and with what it rode. That is where it is from now on - its file says so when it is written -, also when the
// server has that dimension again. What was about the place it was in is over: how it fell, the pearls it had in the air there.
// (Its own place to come back to stays its own, wherever that is: respawn.)
// In vanilla it would stand in the spawn's level at the numbers it had in the other, whatever is there - PrepareSpawnTask.start:
// "loadedPosition.position().map(CompletableFuture::completedFuture).orElseGet(...)".
void Game::begin_at_spawn(PlayerData& d, const std::string& name, const Placed& at) {
    const u32 left = d.dimension;
    const std::string_view was = left != kNoDimension ? kDimensions[left].name : std::string_view("a dimension nobody knows");
    LOG_INFO("%s was in %.*s, which this server does not have: it comes to the world's spawn", name.c_str(),
             static_cast<int>(was.size()), was.data());
    d.dimension = static_cast<u8>(dimension_);
    d.x = at.x, d.y = at.y, d.z = at.z;
    d.yaw = world_spawn_.yaw, d.pitch = world_spawn_.pitch;
    d.on_ground = d.glides = false;
    d.fall_distance = 0;
    d.sleep_counter = 0;
    d.pearls.clear();
    d.has_raid_omen_at = false;
    d.left_for_nether = d.thrown_at = d.impulse = {};
    d.impulse_grace = 0;
    d.moved = true;
    // (That one's clock stands where it stood when the world was last written with it, which was as this file was or behind it.)
    d.ahead = static_cast<i64>(time_) - info_.kept.game_time(left);
}

// `saved`: what is kept of this player from its last visit, null for a first one.
void Game::finish_join(const Traveller& t, JoinInfo& j, PlayerData* saved) {
    record::Unread unread;  // of its file
    const u32 ri = t.conn.reactor, seat = t.seat;
    Player made;
    if (UNLIKELY(!has_.advancements)) made.records.advancements = Advancements::none();
    made.records.recipes.begin(library_->recipes);
    made.reactor = ri;
    made.slot = t.conn.slot;
    made.gen = t.conn.gen;
    made.address = address_of_remote(j.remote);
    made.uuid = j.uuid;
    made.name = std::move(j.name);
    {
        std::vector<ProfileProperty> props;
        for (const auto& pr : j.props) props.push_back({pr.name, pr.value, pr.signature});
        made.profile_wire.resize(profile_wire_bound(made.name, props) + base::ByteBuf::kSlack);
        const u8* end = put_profile_wire(made.profile_wire.data(), made.uuid, made.name, props);
        made.profile_wire.resize(static_cast<usize>(end - made.profile_wire.data()));
    }
    made.threshold = t.transport.threshold;
    made.listed_ns = base::now_ns();  // PlayerList.placeNewPlayer: "players.add(player)"
    made.keepalive_due_ns = made.listed_ns + kKeepAliveEveryNs;
    made.last_action_ms = tick_ms_;  // (new ServerPlayer: "lastActionTime = Util.getMillis()")
    made.loaded_at_tick = tick_ + kClientLoadTimeoutTicks;
    if (const u32 op = find_op(made.uuid); op != kNone) made.level = ops_[op].level;  // MinecraftServer.getProfilePermissions
    made.saved_tick = tick_;
    // ServerPlayer.calculateGameModeForNewPlayer: the forced mode, or the one it had, or the
    // default. (What it flew as is set below, when the rest of its file is taken.)
    made.mode = default_mode_;
    if (saved && saved->mode >= 0 && !s_.force_gamemode) {
        made.mode = static_cast<GameType>(saved->mode);
        made.prev_mode = saved->prev_mode;
    }
    // ServerPlayer.load: where it was and how it looked about, or the world's spawn and the way
    // one faces there (PrepareSpawnTask: "new Vec2(respawnData.yaw(), respawnData.pitch())").
    const double x = saved ? saved->x : t.placed.x, y = saved ? saved->y : t.placed.y, z = saved ? saved->z : t.placed.z;
    const float yaw = saved ? saved->yaw : world_spawn_.yaw, pitch = saved ? saved->pitch : world_spawn_.pitch;
    // ChunkMap.getPlayerViewDistance: what the client asked for, within 2 and the server's own.
    const i32 view = std::min<i32>(std::max<i32>(j.view_distance, 2), static_cast<i32>(s_.view_distance));
    const u32 pi = seat_player(std::move(made), seat, x, y, z, yaw, pitch, view, j.chat_visibility, true);
    Player& p = players_[pi];
    ents_.set_skin_parts(pi, j.skin_parts);  // ServerPlayer.updateOptions
    ents_.set_main_hand(pi, j.main_hand);
    p.said = j.said;
    if (saved) {
        take_saved(pi, *saved, true);
        attributes_loaded(pi);
        // Nobody sees it yet: what it wears is known before anybody does - and what that gives
        // its attributes comes over the ones it was saved with (detectEquipmentUpdates, in its first tick).
        show_equipment(pi);
    }
    // LivingEntity's constructor: setHealth(getMaxHealth()) - then readAdditionalSaveData: the
    // health it left with, held to what it may have now. One that left dead comes back dead: its
    // client shows the death screen, and it waits to be asked back.
    set_health(pi, saved && saved->health >= 0.0f ? saved->health : max_health(pi));
    if (health(pi) <= 0.0f) p.dead = true;
    if (saved && LIKELY(has_.hunger)) p.food = saved->food;  // FoodData.readAdditionalSaveData
    if (saved) {  // Player.readAdditionalSaveData: XpP, XpLevel, XpTotal, XpSeed, Score
        p.xp.level = saved->xp_level, p.xp.progress = saved->xp_progress, p.xp.total = saved->xp_total;
        // "if (enchantmentSeed == 0) enchantmentSeed = random.nextInt()" - of a file; a player that is new has 0
        p.enchant_seed = saved->enchant_seed != 0 ? saved->enchant_seed : static_cast<i32>(static_cast<u32>(random()));
        ents_.set_score(pi, saved->score);
        p.seen_credits = saved->seen_credits;  // ServerPlayer.readAdditionalSaveData: seenCredits
        p.warnings = saved->warnings;          // ...and warden_spawn_tracker
        p.post_effects = saved->post_effects;  // ...post_effects
        p.has_raid_omen_at = saved->has_raid_omen_at, p.raid_omen_at = saved->raid_omen_at;  // raid_omen_position
        p.has_death_pos = saved->died, p.death_dimension = saved->death_dimension,
        p.death_pos = saved->death_at;  // LastDeathLocation
        // ...entered_nether_pos and last_explosion_impact_pos (what blew up is in no file: null), and LivingEntity's impulse
        p.deeds.left_for_nether = saved->left_for_nether, p.deeds.thrown_at = saved->thrown_at;
        p.impulse = saved->impulse.set, p.impulse_grace = saved->impulse_grace;
        p.impulse_x = saved->impulse.at[0], p.impulse_y = saved->impulse.at[1], p.impulse_z = saved->impulse.at[2];
        for (u32 side = 0; side < 2; ++side)  // ...ShoulderEntityLeft, ShoulderEntityRight
            if (UNLIKELY(!saved->shoulders[side].empty())) put_on_shoulder(pi, side, std::move(saved->shoulders[side]));
        // What it did (server/records/records.hpp). One of the three that cannot be read is begun anew, and the others stay.
        const auto keep = [&](auto& into, std::span<const u8> bytes, const char* what) {
            if (bytes.empty() || into.load(bytes)) return;
            LOG_ERROR("the %s of %s cannot be read: they begin anew", what, p.name.c_str());
            into = {};
            unread.add(what);
        };
        // What the options leave out is not read, and kept for its next file (Records::Kept).
        if (LIKELY(has_.statistics)) keep(p.records.stats, saved->stats, "statistics");
        // (PlayerData::since_rest says the same as the statistic - but in a file from before there were any, and in one that was
        // written while they were switched off: that one goes on being counted then.)
        if (std::max(p.records.stats.get(stat::gen::kTimeSinceRest), 0) != saved->since_rest)
            p.records.stats.set(stat::gen::kTimeSinceRest, saved->since_rest);
        if (LIKELY(has_.advancements)) keep(p.records.advancements, saved->advancements, "advancements");
        if (LIKELY(has_.recipe_book)) keep(p.records.recipes, saved->recipes, "known recipes");
        if (UNLIKELY(p.records.recipes.of() != library_->recipes)) p.records.recipes.begin(library_->recipes);  // (begun anew)
        if (UNLIKELY(!has_.statistics || !has_.advancements || !has_.recipe_book || !has_.hunger)) {
            p.records.kept = std::make_unique<Records::Kept>();
            Records::Kept& as_read = *p.records.kept;
            if (!has_.statistics) as_read.stats = std::move(saved->stats);
            if (!has_.advancements) as_read.advancements = std::move(saved->advancements);
            if (!has_.recipe_book) as_read.recipes = std::move(saved->recipes);
            as_read.food = saved->food;
        }
    }
    begin_advancements(pi);
    if (saved) {  // LivingEntity.readAdditionalSaveData: who hurt it - looked for by the UUID when somebody asks
        entity::Vitals& v = movers_[ents_.slot[pi]].vitals;
        v.by_player = saved->hurt_by_player, v.by_player_time = saved->hurt_by_player_time;
        v.by_mob = saved->hurt_by_mob, v.by_mob_tick = java_sub(tick_count(pi), saved->hurt_by_mob_ago);
    }
    if (saved && saved->portal_cooldown > 0) {  // Entity.load: PortalCooldown
        ents_.make_cold(pi).portal_cooldown = saved->portal_cooldown;
        watch_portal(pi);
    }
    if (saved) {  // Player.readAdditionalSaveData: SleepTimer; ServerPlayer's: respawn
        p.sleep_counter = saved->sleep_counter;
        p.respawn = {
            saved->respawn_set, saved->respawn_forced, {saved->respawn_pos[0], saved->respawn_pos[1], saved->respawn_pos[2]},
            saved->respawn_yaw, saved->respawn_pitch,  saved->respawn_dimension};
    }
    // ...the hits it had in store, and its effects - put back with no hook (their modifiers are
    // among its attributes); its client hears of them below.
    if (saved && saved->absorption != 0.0f)
        ents_.set_absorption(pi, saved->absorption);  // (synchronized data: its client is told)
    if (saved && !saved->effects.empty()) load_effects(pi, std::move(saved->effects));
    // Entity.load: the breath it had left, the fire it was on (a player's rest at -getFireImmuneTicks()),
    // how far it had fallen.
    {
        phys::Body& body = movers_[ents_.slot[pi]].body;
        body.fire_ticks = saved ? saved->fire : -20;
        body.fall_distance = saved ? saved->fall_distance : 0.0;
        body.on_ground = saved && saved->on_ground;
        ents_.set_air(pi, saved ? std::min<i32>(saved->air, ents_.max_air(pi)) : ents_.max_air(pi));
        if (saved && saved->frozen > 0) ents_.set_frozen(pi, std::min(saved->frozen, 140));
    }
    // readAdditionalSaveData: the abilities as they were saved, then what the mode says of them.
    p.flying = (p.abilities().flags & Abilities::kFlying) != 0;
    // ServerPlayer.loadAndSpawnEnderPearls: the pearls it had in the air are there again, and its own. (One that
    // is in the world already - of a file older than the chunk that kept it - is that one: no two of one UUID.)
    if (saved) {
        for (PlayerData::Pearl& pearl : saved->pearls) {
            if (ents_.full() || ents_.find(pearl.uuid) != kNone) continue;
            const u32 slot = add_shot(entity_type::kEnderPearl, pearl.uuid, pearl.pos[0], pearl.pos[1], pearl.pos[2],
                                      pearl.velocity, pearl.yaw, pearl.pitch, std::move(pearl.item), pi);
            // placeEnderPearlTicket: it may be far from here
            place_ticket(chunk_of(pearl.pos[0]), chunk_of(pearl.pos[2]), 2, 40);
            shots_[slot].left_owner = (pearl.flags & record::kPearlLeftOwner) != 0;
            shots_[slot].has_been_shot = (pearl.flags & record::kPearlHasBeenShot) != 0;
            if (pearl.flags & record::kPearlNoGravity) {
                ents_.set_no_gravity(ents_.by_slot(slot), true);
                movers_[slot].body.no_gravity = true;
            }
        }
    }
    LOG_INFO("%s (%s) joined [%zu online]", p.name.c_str(), j.remote.c_str(), players_.size());

    // Same order as vanilla's PlayerList.placeNewPlayer, minus what we do not simulate yet.
    // (MinecraftServer.levelKeys: every level there is, in the order they were made.)
    std::string_view dims[kMostDimensions];
    usize levels = 0;
    for (const u32 d : there_) dims[levels++] = kDimensions[d].name;
    cb::Login login{};
    login.entity_id = ents_.net_id(pi);
    login.dimensions = {dims, levels};
    login.max_players = s_.max_players;
    login.view_distance = s_.view_distance;
    login.simulation_distance = s_.simulation_distance;
    login.reduced_debug_info = reduced_debug_info_;
    login.show_death_screen = !immediate_respawn_;
    login.limited_crafting = limited_crafting_;
    login.dimension_type = dim_.type;
    login.dimension = dim_.name;
    login.game_mode = static_cast<u8>(p.mode);
    login.previous_game_mode = p.prev_mode;
    login.portal_cooldown = static_cast<u32>(portal_cooldown(pi));  // (CommonPlayerSpawnInfo: Entity.getPortalCooldown)
    login.is_flat =
        info_.is_flat();  // (ServerLevel.isFlat: "server.getWorldData().isFlatWorld()" - of the world, in every level)
    login.has_death = p.has_death_pos;
    login.death_dimension = kDimensions[p.death_dimension].name;
    login.death_pos = p.death_pos;
    login.sea_level = static_cast<u32>(generator_.sea_level());  // a VarInt; -63 for the flat generator
    login.online_mode = s_.authenticates();
    login.enforces_secure_chat = enforces_secure_profile();
    send(pi, login);
    send(pi, cb::ChangeDifficulty{static_cast<u8>(difficulty_)});

    ents_.set_shared_flag(pi, entity::shared_flag::kInvisible, p.spectator());  // updateInvisibilityStatus
    if (p.spectator()) ents_.flags[pi] |= entity::flag::kSpectator;
    send(pi, cb::PlayerAbilities{p.abilities().flags});
    send(pi, cb::SetHeldSlot{p.menu.inv.selected});
    // What a client's screens ask about recipes: which items a furnace takes (the shift-click
    // it predicts), and so on.
    out(pi).append(recipes_frame_.data, recipes_frame_.len);
    send_permission_level(pi);  // its permission level, and the commands it may use
    send_recipe_book(pi);
    if (UNLIKELY(!has_.advancements)) send_no_advancements(pi);
    p.packs_told = library_->parts;  // (but for the tags, which it was told as it was configured, perhaps before a reload)
    p.packs_told.tags = j.tags;
    if (UNLIKELY(p.packs_told != library_->parts)) packs_->telling = true;
    send_scoreboard(pi);
    // "Steve joined the game", to those who are here: vanilla says it before the newcomer is
    // one of the players it speaks to.
    // ("if (player.getGameProfile().name().equalsIgnoreCase(oldName))": who has taken another name since it was here last.)
    if (LIKELY(s_.options.players.join_messages)) {
        const bool renamed = !t.known_as.empty() && !same_name(t.known_as, p.name);
        Text joined = Text::translatable(renamed ? "multiplayer.player.joined.renamed" : "multiplayer.player.joined");
        joined.arg(display_name(pi));
        if (renamed) joined.arg(t.known_as);
        broadcast_system(std::move(joined).color(text::Color::kYellow), pi);
    }

    await_answer(pi);  // (the first: 1)
    reset_position(pi);
    send(pi, cb::PlayerPosition{p.teleport_id, ents_.x[pi], ents_.y[pi], ents_.z[pi], 0, 0, 0, yaw, pitch, 0});

    // Tab list, as vanilla does it: one packet with everyone already here for the newcomer, then
    // the newcomer to everyone (itself included). Entries reuse each player's pre-encoded profile.
    // "Everyone" is the server's players (PlayerList.players): this game's, and the roster's rows
    // of those in the other dimensions - who are told of the newcomer by their own games, when
    // the hub has passed the row on.
    if (pi > 0 || others_.count() > 0) {
        std::vector<cb::PlayerInfoEntry> others;
        others.reserve(pi + others_.count());
        for (u32 i = 0; i < pi; ++i)
            others.push_back({players_[i].profile_wire, static_cast<u8>(players_[i].mode), true, players_[i].latency_ms});
        others_.each([&](const Roster::Row& row) { others.push_back({row.profile, row.mode, true, row.latency_ms}); });
        send(pi, cb::PlayerInfoAdd{others});
        send_chat_sessions(pi);
    }
    const cb::PlayerInfoEntry self{p.profile_wire, static_cast<u8>(p.mode), true, 0};
    broadcast(cb::PlayerInfoAdd{{&self, 1}});
    report_roster(pi, RosterWord::kArrived);

    send_level_info(pi);
    // ServerLevel.addNewPlayer -> ChunkMap.updatePlayerStatus: the view is the player's from here
    // on. Its chunks go out batch by batch, from the end of this tick on (send_chunks).
    apply_view(pi, pcx_[pi], pcz_[pi], pview_[pi]);
    // PrepareSpawnTask.Ready.keepAlive: the chunks about whoever comes are held for it as it comes and for a second more
    // (TicketType.PLAYER_SPAWN, three about the one it stands in) - which who watches has of them without the game rule
    // spectators_generate_chunks, and its client keeps what it is sent. (Vanilla's ticket loads, and runs nothing in them.)
    if (UNLIKELY(!asks_for_chunks(pi))) place_ticket(pcx_[pi], pcz_[pi], 3, 20);
    bars_for(pi);             // "server.getCustomBossEvents().onPlayerConnect(player)"
    send_active_effects(pi);  // PlayerList.sendActivePlayerEffects
    send_post_effects(pi);    // "player.sendPostEffects()"
    // ServerPlayer.initInventoryMenu: the whole menu - and first, as its listener is added, everything that is in it.
    Criteria::look(*this, pi);
    p.menu.send_all(out(pi), p.threshold);
    update_sleeping_player_list();  // ServerLevel.EntityCallbacks.onTrackingStart
    // PrepareSpawnTask.Ready.spawn, behind placeNewPlayer: what it rode is there again, and it rides that.
    if (saved && UNLIKELY(!saved->vehicle.empty())) {
        Placed at;
        at.x = x, at.y = y, at.z = z, at.yaw = yaw, at.pitch = pitch;
        unread_ = &unread;
        bring_vehicle(pi, saved->vehicle, saved->moved ? &at : nullptr, saved->ahead);
        unread_ = nullptr;
    }
    // The file as it was is set aside, for the next one is without that. (Who comes from another dimension has none that a disk
    // holds.)
    if (UNLIKELY(unread.count && !t.session)) {
        LOG_ERROR("not all of what is kept of %s can be read (%u: %s)", p.name.c_str(), unread.count, unread.first.c_str());
        auto file = std::make_unique<Bytes>();
        file->data = t.file;
        box_.send_as(kHub, MailKind::kNotRead, Save{p.uuid.hi, p.uuid.lo}, {}, std::move(file));
    }
}

// What a player's file, or a player that comes from another dimension, has with it as what it rides (PlayerData::vehicle), with
// everybody else on it: its slot, and whom of them the player sat on. kNone: it is not made. `at`, `ahead`: read_group's.
u32 Game::make_vehicle(u32 pi, std::span<const u8> kept, const Placed* at, i64 ahead, Uuid& attach) {
    Reader r(kept.data(), kept.size());
    record::Of of;
    const bool known = record::read_of(r, record::kEntitiesVersion, of);
    attach = r.uuid();
    if (!r.ok || !known) {
        LOG_ERROR("what %s rode is of a version this server does not read", players_[pi].name.c_str());
        if (unread_) unread_->add("what it rode");
        return kNone;
    }
    u32 slot = kNone;
    if (!read_group(r, of, at, slot, ahead)) {
        LOG_ERROR("what %s rode ends too early", players_[pi].name.c_str());
        if (unread_) unread_->add("what it rode");
    }
    return slot;
}

// ServerPlayer.loadAndSpawnParentVehicle. One that is in the world already - of a file older than the chunk that kept it - is
// that one, and its rider is on its feet ("!serverLevel.addWithUUID(e) ? null : e"). `at`: where it is, if that is not where it
// was (begin_at_spawn).
void Game::bring_vehicle(u32 pi, std::span<const u8> kept, const Placed* at, i64 ahead) {
    Uuid attach{};
    const u32 slot = make_vehicle(pi, kept, at, ahead, attach);
    if (slot == kNone) return;
    std::vector<u32> all;
    group_of(slot, all);
    std::vector<Uuid>& has = players_[pi].kept_vehicle;  // (its file has them)
    for (const u32 who : all) has.push_back(ents_.uuid[ents_.by_slot(who)]);
    if (const auto on = std::find(has.begin(), has.end(), attach); on != has.end())
        start_riding(pi, ents_.by_slot(all[static_cast<usize>(on - has.begin())]), true, false);
    if (is_passenger(pi)) return;
    LOG_WARN("Couldn't reattach entity to player");
    for (usize i = all.size(); i-- > 0;) remove_entity(all[i]);  // "discard", of them all
}

// PlayerList.sendLevelInfo: every clock, then the spawn, then the rain if there is any, that the level
// begins to load - and ServerTickRateManager.updateJoiningPlayer, at its end: how fast the world ticks,
// whether it stands still, and how many ticks it is still to step.
void Game::send_level_info(u32 pi) {
    send_border(pi);
    send_clocks(pi);
    send(pi, spawn_position());
    send_weather(pi);
    send(pi, cb::GameEvent{cb::GameEvent::kLevelChunksLoadStart, 0});
    send(pi, cb::TickingState{rate_.rate, rate_.frozen});
    send(pi, cb::TickingStep{static_cast<u32>(rate_.frozen_ticks_to_run)});
}

// ServerPlayer.createCommonSpawnInfo(level), as a `respawn` packet carries it: this game's level, for `p`.
void Game::fill_respawn(cb::Respawn& packet, const Player& p, u8 data_to_keep) const {
    // CommonPlayerSpawnInfo: "player.getPortalCooldown()" - its client counts it down along.
    packet.portal_cooldown = static_cast<u32>(portal_cooldown(static_cast<u32>(&p - players_.data())));
    packet.dimension_type = dim_.type;
    packet.dimension = dim_.name;
    packet.game_mode = static_cast<u8>(p.mode);
    packet.previous_game_mode = p.prev_mode;
    packet.is_flat = info_.is_flat();
    packet.has_death = p.has_death_pos;
    packet.death_dimension = kDimensions[p.death_dimension].name;
    packet.death_pos = p.death_pos;
    packet.sea_level = static_cast<u32>(generator_.sea_level());
    packet.data_to_keep = data_to_keep;
}

// PlayerList.respawn(player, keepAllPlayerData: false, KILLED), with what handleClientCommand
// does around it: who died is a new player in the old one's place - the same entity id, the game
// mode it had, the bases of its attributes; nothing else of what it was. Its client makes a new
// level of the `respawn` packet, so everything it was shown is forgotten here too: the entities
// (Tracker::vanish, when it was taken out of the level), the chunks of its view (restart_view).
// It stands beside its bed, or where a command said - or where a newcomer does: about the world's spawn.
void Game::respawn(u32 pi) {
    // findRespawnPositionAndUseSpawnBlock, before anything: where it comes back to - the bed it last
    // lay down in or the place a command said, if that is still one, else where a newcomer stands.
    // The blocks there are asked: a place whose chunks are not in the world waits for them
    // (vanilla loads them where it stands; here a worker does, and the player's tick asks again).
    // (TeleportTransition.createDefault, missingRespawnBlock: turned as the world's spawn says.)
    double place[3] = {};
    bool placed = false;
    float place_yaw = world_spawn_.yaw, place_pitch = world_spawn_.pitch;
    bool missing_respawn_block = players_[pi].no_respawn_block;  // (said by the dimension its place was in)
    // "respawnLevel = server.getLevel(RespawnConfig.getDimensionOrDefault(respawnConfig))": the place is in a
    // dimension - its own, or the world's spawn's. One that is another's is that game's to find: the player
    // goes there as it is - dead, out of the level - and asks again where it arrives (server/travel.cpp:
    // Arrival::kRespawn; a loop later than vanilla has it there, by docs/conventions/dimensions.md). A game
    // that stands takes nobody: the player waits, and asks again with its next tick.
    const auto send_on = [&](u32 dimension, Arrival::Kind kind) {
        Arrival arrival;
        arrival.kind = kind;
        players_[pi].respawn_waiting = false;
        players_[pi].spawn_search = {};
        if (!mark_leaving(pi, dimension, arrival)) wait_to_respawn(pi);
    };
    if (UNLIKELY(dirty_[pi] & kLeaving)) return;  // (on its way already: asked twice in one loop)
    const u32 spawn_dimension = there_.has(world_spawn_.dimension) ? world_spawn_.dimension : kOverworldDimension;
    // ("if (respawnLevel != null && respawnConfig != null)": one that is in a dimension the server leaves out is no place, and is
    // kept - createDefault, which says of nothing that it is missing.)
    if (players_[pi].respawn.set && there_.has(players_[pi].respawn.dimension)) {
        const u32 in = players_[pi].respawn.dimension;
        if (in != dimension_) return send_on(in, Arrival::kRespawn);
        if (!respawn_chunks_ready(players_[pi].respawn.pos)) return wait_to_respawn(pi);
        // (PlayerList.respawn: "if (!missingRespawnBlock) copyRespawnPosition" - a place that is none is forgotten.)
        placed = find_respawn_place(players_[pi].respawn, !players_[pi].respawn_whole, place, place_yaw, place_pitch);
        if (!placed) {
            missing_respawn_block = true;
            players_[pi].respawn = {};
            // TeleportTransition.missingRespawnBlock: "level = server.findRespawnDimension()" - the world's spawn,
            // which may be in yet another dimension: on it goes, and is told there what was missing.
            if (spawn_dimension != dimension_) return send_on(spawn_dimension, Arrival::kSpawn);
        }
    } else if (spawn_dimension != dimension_) {
        // TeleportTransition.createDefault: where a newcomer stands, which is in the dimension of the world's spawn.
        return send_on(spawn_dimension, missing_respawn_block ? Arrival::kSpawn : Arrival::kRespawn);
    }
    if (!placed && !find_spawn_place(players_[pi].spawn_search, spawn_now(), place)) {
        players_[pi].no_respawn_block = missing_respawn_block;  // (what it asked for its own place it does not ask again)
        return wait_to_respawn(pi);
    }
    players_[pi].spawn_search = {};
    players_[pi].respawn_waiting = false;
    players_[pi].no_respawn_block = false;
    // "players.remove(player) ... players.add(newPlayer)": who comes back is the last of who is online.
    players_[pi].listed_ns = base::now_ns();
    report_roster(pi, RosterWord::kListed);                         // (the other games' rows of it: `/list` is typed there too)
    if (!(ents_.flags[pi] & entity::flag::kGone)) player_gone(pi);  // ServerLevel.removePlayerImmediately, if it died just now
    // Who comes back from the credits comes back whole (PlayerList.respawn(player, keepAllPlayerData = true, ...):
    // restoreFrom(old, true)) - its health, what it ate, its effects, what it carries, its experience.
    let_go_of_rockets(pi);     // (what it glided with is attached to the ServerPlayer it was)
    holder_leaves(pi, false);  // (...and so is whom it led)
    const bool whole = players_[pi].respawn_whole;
    players_[pi].respawn_whole = false;
    if (!whole) effects_of_the_dead(pi, false);  // (remove(DISCARDED), then: no effect makes anything of that)
    const u32 slot = ents_.slot[pi];
    Player& p = players_[pi];
    Mover& mv = movers_[slot];
    // ---- a new ServerPlayer, restoreFrom(old, false)
    if (UNLIKELY(!maps_.empty())) leave_maps(pi);  // (a map it kept is one it begins to carry)
    p.flying = (abilities_of(p.mode, false).flags & Abilities::kFlying) != 0;
    send(pi, cb::PlayerAbilities{p.abilities().flags});  // onUpdateAbilities
    // AttributeMap.assignBaseValues: the instances it had, each with its base and nothing on it - and, of one that
    // comes back whole, assignPermanentModifiers: with the modifiers that are kept.
    for (u64 touched = ents_.attrs.touched(slot); touched; touched &= touched - 1) {
        const u32 a = static_cast<u32>(std::countr_zero(touched));
        change_attribute(pi, a, [&](entity::Attributes& at, u32 s) {
            std::vector<std::string> ids, kept;
            if (whole) at.each_modifier(s, a, true, [&](std::string_view id, double, u32) { kept.emplace_back(id); });
            at.each_modifier(s, a, false, [&](std::string_view id, double, u32) {
                if (std::find(kept.begin(), kept.end(), id) == kept.end()) ids.emplace_back(id);
            });
            for (const std::string& id : ids) at.remove_modifier(s, a, id);
            at.resync(s, a);
        });
    }
    const float health_was = health(pi);
    if (!whole) p.back_tick = tick_, p.back_pass = entity_tick_;
    mv.vitals = {};
    mv.body = {};
    mv.body.fire_ticks = -20;  // Entity.remainingFireTicks: -getFireImmuneTicks()
    mv.chimed = 0, mv.chime = 0;
    mv.hisses_from = std::numeric_limits<i32>::min();  // (its count of ticks begins anew)
    mv.born = entity_tick_;
    mv.order = static_cast<u32>(tick_order_.size());  // (a new entity's, behind all there are)
    mv.attr_update = 0;
    mv.boots = mv.quick = 0;  // (its boots are a new one's: Game::show_equipment, with its first tick)
    if (UNLIKELY(enchants_ != nullptr)) Enchants::forget(*this, ents_.slot[pi]);
    p.mining = {};            // (a new ServerPlayerGameMode: what it was breaking it breaks no more)
    p.container_counter = 0;  // (ServerPlayer.containerCounter is the new player's: the next window it opens is 1 again)
    p.leg_count = 0, p.heard = 0, p.climbed = 0;
    p.dusty = false;
    p.known[0] = p.known[1] = p.known[2] = 0;
    p.combat.clear();
    p.taking_damage = p.in_combat = false;
    p.shift = false;
    p.in_water = p.eyes_in_water = false;
    p.sent_health = -1.0f;    // lastSentHealth
    if (!whole) p.food = {};  // a new FoodData: death keeps nothing of what it ate
    // ServerPlayer.restoreFrom: "if (level().getGameRules().get(GameRules.KEEP_INVENTORY) || oldPlayer.isSpectator())
    // transferInventoryXpAndScore(oldPlayer)" - what it carries, its experience and its score are the old player's only then,
    // and with one that comes back whole. (The rule is asked twice: as it died, whether anything falls - player_dies -, and
    // here.)
    const bool keeps = whole || keep_inventory_ || p.spectator();
    if (!keeps) {
        p.xp = {};
        ents_.set_score(pi, 0);
    }
    p.take_xp_delay = 0;
    p.shouldered_at = 0;  // (who sits on it, it keeps: setShoulderEntityLeft(oldPlayer.getShoulderEntityLeft()), and the right)
    p.sent_food = -1;     // lastSentFood
    p.recorded = {};      // (restoreFrom takes none of the lastRecorded...: the new player's are told anew)
    p.sent_saturation_zero = true;
    p.support_sent -= p.ticks;  // (the connection's, which goes on counting)
    p.ticks = 0;
    // What counts by those begins again with them, whatever it keeps of the old one: its arm has not rested
    // (attackStrengthTicker) and does not swing (swingState), nobody has heard it level up (lastLevelUpTime: no part of
    // the experience restoreFrom hands on), and no blow carries it (currentImpulseImpactPos and its time of grace).
    p.attack_reset = 0;
    p.swing_tick = kNever;
    p.xp.last_level_up = 0;
    reset_impulse(pi);
    p.deeds.next_life();  // (...what it was in the middle of; but where it left for the nether from it goes on knowing)
    // Nor do the portals let it be (portalCooldown), and it is in none (portalProcess, which restoreFrom hands on to one
    // that comes back whole).
    ents_.make_cold(pi).portal_cooldown = 0;
    if (InPortal* st = in_portal(pi); st && !whole) st->process = false;
    forget_exit(pi);
    p.sleep_counter = 0;
    p.has_raid_omen_at = false;  // (raidOmenPosition: restoreFrom hands it on to nobody, not to one that comes back whole)
    if (UNLIKELY(p.fishing != 0)) let_go_of_hook(pi);
    p.use = {};  // (a new LivingEntity uses nothing, and has no cooldowns: its client is not told they ended)
    p.spin = {};
    p.cooldowns.clear();
    ents_.set_living_flags(pi, 0);
    ents_.set_air(pi, ents_.max_air(pi));
    ents_.set_frozen(pi, 0);
    ents_.make_cold(pi).fire = 0;
    ents_.make_cold(pi).arrows = 0;  // (...which is what whoever sees it is shown of its vitals)
    ents_.make_cold(pi).stingers = 0;
    ents_.make_cold(pi).absorption = 0.0f;  // (a new entity's, like its flags below: nobody is told it changed)
    ents_.make_cold(pi).bits &= static_cast<u16>(~entity::cold::kEffectAmbience);
    set_health(pi, whole ? health_was : max_health(pi));
    // (A new entity's data: its health is told once more whatever it is - "setHealth(getMaxHealth())" of its
    // making, over the 1.0 the data begins with. Compared with a vanilla server: command_probe, section dimension.)
    if (whole) ents_.dirty[pi] |= 1u << proto::gen::entity_data::living_entity::kHealth;
    if (whole) effects_come_along(pi);
    // (...and who sits on it, who are told of as the new player is given them: restoreFrom.)
    if (UNLIKELY(p.shouldered))
        for (u32 side = 0; side < 2; ++side)
            if (ents_.make_cold(pi).shoulder_parrot[side])
                ents_.dirty[pi] |= 1u << (proto::gen::entity_data::player::kShoulderParrotLeft + side);
    // Its inventory fell where it died (Player.dropEquipment). (Who has died can have what lies in its grid, or on its cursor,
    // put into the inventory behind that - a recipe asked for, a menu shut -: gone.)
    if (!keeps) p.menu.forget();
    // What it wears and holds is new to the new player (LivingEntity.lastEquipmentItems: nothing): with its first tick all of
    // it gives its attributes what it gives - which was taken off them above - and is shown.
    tracker_.wears_nothing_yet(pi);
    if (!p.menu.inv.selected_item().empty()) p.attack_reset = 1;  // (Player.lastItemInMainHand, of that tick: nothing either)
    // (A new entity's flags, which nobody was told: its client has made a new player too, and
    // whoever sees it again sees it appear.)
    ents_.shared_flags[pi] = 0;
    ents_.set_shared_flag(pi, entity::shared_flag::kInvisible, p.spectator());
    ents_.set_pose(pi, pose::kStanding);
    p.camera = Player::kNoCamera;
    ents_.flags[pi] &= static_cast<u16>(
        ~(entity::flag::kCameraAway | entity::flag::kOnGround | entity::flag::kSyncVelocity | entity::flag::kNeedsSync));
    // ---- where it stands again (snapTo), and back into the level
    const double x = place[0], y = place[1], z = place[2];
    ents_.x[pi] = x, ents_.y[pi] = y, ents_.z[pi] = z;
    p.own = {};
    put_down(pi);
    ents_.yaw[pi] = ents_.head_yaw[pi] = place_yaw;
    ents_.pitch[pi] = place_pitch;
    tracker_.created_with_velocity(pi);  // (a new ServerEntity: no velocity anybody was told, and it is in the air)
    tracker_.created_on_ground(pi);
    // "Your home bed was missing or obstructed", which its client says of this event.
    if (missing_respawn_block) send(pi, cb::GameEvent{cb::GameEvent::kNoRespawnBlockAvailable, 0});
    cb::Respawn packet{};
    fill_respawn(packet, p, whole ? 1 : 0);  // "keepAllPlayerData ? KEEP_ATTRIBUTE_MODIFIERS : 0"
    send(pi, packet);
    await_answer(pi);  // connection.teleport
    reset_position(pi);
    send(pi, cb::PlayerPosition{p.teleport_id, x, y, z, 0, 0, 0, place_yaw, place_pitch, 0});
    send(pi, spawn_position());
    send(pi, cb::ChangeDifficulty{static_cast<u8>(difficulty_)});
    send_experience(pi);            // (the new player's: none)
    p.sent_xp = Player::kXpUnsent;  // restoreFrom: "lastSentExp = -1" - its first tick tells it once more
    // (sendActivePlayerEffects: one that died has none.)
    if (whole) send_active_effects(pi);
    send_post_effects(pi);  // ("player.addPostEffect(postEffect)", of each it had: it keeps them)
    send_level_info(pi);    // the clocks, the spawn once more, the rain, the level begins to load, how it ticks
    send_permission_level(pi);
    // ServerLevel.addRespawnedPlayer: seen again, and shown the world around it anew.
    ents_.flags[pi] = static_cast<u16>((ents_.flags[pi] & ~entity::flag::kGone) | entity::flag::kMoved);
    enter_push_grid(slot, x, z, entity_type::kInfo[entity_type::kPlayer].width);
    Locator::enters(*this, pi);
    restart_view(pi, chunk_of(x), chunk_of(z));
    // initInventoryMenu, of a new InventoryMenu: whatever its player has kept is found once more.
    p.menu.forget_looks();
    Criteria::look(*this, pi);
    p.menu.send_all(out(pi), p.threshold);
    dirty_[pi] |= kAttrDirty | kAttrFresh | kEquipDirty;
    // restartClientLoadTimerAfterRespawn: it waits no more, and nothing hurts it until its client has its level.
    p.dead = false;
    p.loaded_at_tick = tick_ + kClientLoadTimeoutTicks;
    // "if (!keepAllPlayerData && respawnConfig != null)": the block of its own place is an anchor, and its client hears that it
    // is used.
    if (const Player::Respawn& r = p.respawn;
        !whole && r.set && r.dimension == dimension_ &&
        world::block_info_of(world_.block(r.pos.x, r.pos.y, r.pos.z)).kind == proto::gen::block_kind::kRespawnAnchor)
        send(pi, cb::Sound{proto::gen::sound::kBlockRespawnAnchorDeplete, cb::Sound::kSourceBlocks, static_cast<double>(r.pos.x),
                           static_cast<double>(r.pos.y), static_cast<double>(r.pos.z), 1.0f, 1.0f, random()});
    // handleClientCommand, behind it, of one whose credits are over: "CHANGED_DIMENSION.trigger(player, Level.END,
    // Level.OVERWORLD)" - whatever dimension it stands in now.
    if (whole) Criteria::changed_dimension(*this, pi, kEndDimension, kOverworldDimension);
}

void Game::on_leave(u32 ri, const InHeader& h) {
    const u32 pi = slot_to_player_[ri][h.slot];
    if (pi != kNone && players_[pi].gen == h.gen) {
        LOG_INFO("%s left", players_[pi].name.c_str());
        remove_player(pi);
    } else if (routed_.left({ri, h.slot, h.gen}) == Routed::Kept::kYes) {
        return;  // gone before its player was here: whoever brings that is told, and gives the slot back then (admit)
    }
    post(ri, {h.slot, h.gen, OutKind::Release, 0, nullptr});  // the slot is ours to give back either way
}

void Game::kick(u32 pi, std::string_view key) { kick(pi, Text::translatable(key)); }

void Game::remove_player(u32 pi) {
    Player& p = players_[pi];
    const Uuid uuid = p.uuid;
    if (LIKELY(!p.put_out)) slot_to_player_[p.reactor][p.slot] = kNone;  // (else it is nobody's already: kick)
    remember(pi);                                                        // (`/kick @s` names who it was behind that)
    // removePlayerFromWorld: "Steve left the game" first.
    if (LIKELY(s_.options.players.join_messages))
        broadcast_system(Text::translatable("multiplayer.player.left").arg(display_name(pi)).color(text::Color::kYellow), pi);
    // PlayerList.remove: the player is saved, then taken out of the level - and Player.remove
    // takes its menus away: what was on a cursor or in a crafting grid falls where it stood,
    // and a chest loses an opener.
    // (ServerPlayer.disconnect, before it: who slept is beside its bed again, and the bed is free.)
    if (UNLIKELY(sleeping(pi))) stop_sleep_in_bed(pi, true, false);
    // The hub is told: it writes what is kept of the player - one owner of the file, so that whoever
    // comes back under this profile reads what was written - and the seat is free when it has heard.
    vehicle_let_go(pi);  // (what it got off goes into its chunk's bytes with the next loop: this file waits for nothing)
    award_stat(pi, stat::gen::kLeaveGame);  // (PlayerList.remove begins with it, ahead of "save(player)")
    box_.send_as(kHub, MailKind::kLeft, Left{ents_.slot[pi], {p.reactor, p.slot, p.gen}}, {}, save_player(pi));
    // "if (player.getRootVehicle().hasExactlyOnePlayerPassenger()) { player.stopRiding(); vehicle.getPassengersAndSelf()
    // .forEach(e -> e.setRemoved(UNLOADED_WITH_PLAYER)); }": it is in the file, and leaves with it - and of anybody,
    // "player.unRide()": what was ridden stays, and has been got off (a happy ghast holds still, a cushion is heard).
    if (UNLIKELY(is_passenger(pi))) {
        const u32 root = ents_.riding.root(ents_.slot[pi]);
        const bool alone = keeps_players() && only_player_on(root) == pi;
        remove_vehicle(pi);
        if (alone) take_group(root);
    }
    // "for (ThrownEnderpearl pearl : player.getEnderPearls()) pearl.setRemoved(UNLOADED_WITH_PLAYER)": its pearls
    // leave with it - they are in its file - and are in the air again when it comes back.
    if (UNLIKELY(!shot_slots_.empty())) {
        for (usize i = shot_slots_.size(); i-- > 0;) {
            const Shot& s = shots_[shot_slots_[i]];
            if (s.kind == kShotPearl && s.has_owner && s.owner_uuid == uuid) remove_shot(shot_slots_[i], true);
        }
    }
    if (UNLIKELY(!maps_.empty())) leave_maps(pi);  // (it is the holder of no map: one that comes back is told everything anew)
    if (UNLIKELY(p.fishing != 0)) let_go_of_hook(pi);
    const bool chest_open = p.menu.kind() == Menu::Kind::kChest;
    const entity::Handle merchant = p.menu.kind() == Menu::Kind::kMerchant ? p.open_entity : entity::Handle{0};
    p.menu.leave(effects_);
    apply_effects(pi);
    if (UNLIKELY(merchant != 0)) merchant_menu_closed(merchant, pi);
    if (chest_open && p.counted_down()) {
        for (const u32 chest : p.open_data)
            if (chest != kNone && chests_[chest].alive) chest_closed(chest, pi);
    }

    // PlayerList.remove: the entity goes first - whoever saw it gets remove_entities - then the
    // tab-list entry.
    drop_player_row(pi);
    broadcast(cb::PlayerInfoRemove{uuid});  // (the other games' players: by the hub's word that it is gone - hear_roster)
    update_sleeping_player_list();          // ServerLevel.EntityCallbacks.onTrackingEnd
}

// The row of a player that is this game's no more - it left the server, or goes to another dimension - out of
// every table: whoever saw it is told that its entity is gone, its view is given up. The store fills the
// row with its last player, as we do with ours.
void Game::drop_player_row(u32 pi) {
    unride(pi, true);
    const bool had_view = senders_[pi].has_view;
    const i32 view_x = pcx_[pi], view_z = pcz_[pi], view = pview_[pi];
    if (had_view && pload_[pi] != 0) move_simulation(true, pcx_[pi], pcz_[pi], false, 0, 0);  // DistanceManager.removePlayer

    if (UNLIKELY(!shown_bars_.empty())) drop_from_bars(pi);
    Locator::unseated(*this, pi);
    const u32 last = static_cast<u32>(players_.size()) - 1;
    leave_push_grid(ents_.slot[pi]);
    entity::Store::Moves moved;
    tracker_.despawn(pi, out_.data(), moved);
    DCHECK(pi == last ? (moved.n == 0 || moved.m[0].from > last) : (moved.m[0].from == last && moved.m[0].to == pi));
    pool_.put(out_[pi]);
    chat_relay_.forget(chat_to_[pi]);
    if (pi != last) {
        players_[pi] = std::move(players_[last]);
        pcx_[pi] = pcx_[last];
        pcz_[pi] = pcz_[last];
        pview_[pi] = pview_[last];
        pload_[pi] = pload_[last];
        senders_[pi] = senders_[last];
        ack_[pi] = ack_[last];
        chat_to_[pi] = std::move(chat_to_[last]);
        chat_visibility_[pi] = chat_visibility_[last];
        dirty_[pi] = dirty_[last];
        out_[pi] = out_[last];
        if (LIKELY(!players_[pi].put_out)) slot_to_player_[players_[pi].reactor][players_[pi].slot] = pi;
    }
    forget_near();  // (players_near's lists are of rows)
    ++people_changes_;
    players_.pop_back();
    pcx_.pop_back();
    pcz_.pop_back();
    pview_.pop_back();
    pload_.pop_back();
    senders_.pop_back();
    ack_.pop_back();
    chat_to_.pop_back();
    chat_visibility_.pop_back();
    dirty_.pop_back();
    out_.pop_back();
    if (had_view) forget_view(view_x, view_z, view);
}

// What is kept of a player, as its file holds it (write_player) - or nothing, where the file holds
// these very bytes already.
std::unique_ptr<Bytes> Game::save_player(u32 pi) {
    if (!keeps_players()) return nullptr;
    Player& p = players_[pi];
    p.saved_tick = tick_;
    PlayerData d;
    fill_player_data(pi, d, true);
    p.kept_vehicle.clear();
    if (UNLIKELY(!d.vehicle.empty())) {
        group_of(ents_.riding.root(ents_.slot[pi]), aboard_);
        for (const u32 who : aboard_) p.kept_vehicle.push_back(ents_.uuid[ents_.by_slot(who)]);
    }
    player_scratch_.clear();
    write_player(player_scratch_, d);
    u64 hash = 0xCBF29CE484222325ull;  // FNV-1a: only ever compared with the one before
    for (u32 i = 0; i < player_scratch_.len; ++i) hash = (hash ^ player_scratch_.data[i]) * 0x100000001B3ull;
    hash |= 1;  // (0: never saved)
    if (hash == p.saved_hash) return nullptr;
    p.saved_hash = hash;
    auto bytes = std::make_unique<Bytes>();
    bytes->data.assign(player_scratch_.data, player_scratch_.data + player_scratch_.len);
    return bytes;
}

// A player as its file has it (ServerPlayer.saveWithoutId). `pearls`: with the pearls of its that are in the
// air - which leave the world with it when it leaves the server, and stay when it goes to another dimension - and with what it
// rides, if that is its alone (saveParentVehicle: RootVehicle).
void Game::fill_player_data(u32 pi, PlayerData& d, bool pearls) {
    const Player& p = players_[pi];
    d.dimension = static_cast<u8>(dimension_);
    const u32 on = vehicle_of(pi);  // ("Pos": "new Vec3(vehicle.getX(), getY(), vehicle.getZ())" of who rides)
    d.x = ents_.x[on == kNone ? pi : on];
    d.y = ents_.y[pi];
    d.z = ents_.z[on == kNone ? pi : on];
    if (const Departure* leaves = departure_of(pi); UNLIKELY(leaves != nullptr) && pearls)
        d.vehicle = leaves->vehicle;  // (it leaves the server in the loop that was to send it to another dimension, with this)
    if (const u32 root = ents_.riding.root(ents_.slot[pi]); pearls && UNLIKELY(on != kNone) && only_player_on(root) == pi) {
        player_scratch_.clear();
        u8* const head = player_scratch_.reserve(record::kOfBytes + 16);
        player_scratch_.commit(put_uuid(record::put_of(head, record::kEntitiesVersion), ents_.uuid[on]));
        write_group(root, player_scratch_);
        d.vehicle.assign(player_scratch_.data, player_scratch_.data + player_scratch_.len);
    }
    d.yaw = ents_.yaw[pi];
    d.pitch = ents_.pitch[pi];
    d.on_ground = ents_.flags[pi] & entity::flag::kOnGround;
    d.flying = p.flying;
    d.glides = p.own.glides;
    d.mode = static_cast<i8>(p.mode);
    d.prev_mode = p.prev_mode;
    d.selected = p.menu.inv.selected;
    for (u32 i = 0; i < inv::kSize; ++i) d.items[i] = p.menu.inv.items[i];
    for (u32 i = 0; i < Chest::kSlots; ++i) d.ender[i] = p.ender[i];
    player_scratch_.clear();
    ents_.attrs.save(ents_.slot[pi], player_scratch_);  // (borrowed for a moment: AttributeMap.pack)
    d.attributes.assign(player_scratch_.data, player_scratch_.data + player_scratch_.len);
    d.health = health(pi);
    d.food = LIKELY(has_.hunger) ? p.food : p.records.kept ? p.records.kept->food : Food{};
    d.absorption = ents_.absorption(pi);
    d.sleep_counter = p.sleep_counter;
    d.xp_level = p.xp.level, d.xp_progress = p.xp.progress, d.xp_total = p.xp.total, d.score = ents_.score(pi);
    d.enchant_seed = p.enchant_seed;
    d.seen_credits = p.seen_credits;
    d.warnings = p.warnings;
    d.post_effects = p.post_effects;
    d.has_raid_omen_at = p.has_raid_omen_at, d.raid_omen_at = p.raid_omen_at;
    d.died = p.has_death_pos, d.death_dimension = p.death_dimension, d.death_at = p.death_pos;
    d.left_for_nether = p.deeds.left_for_nether, d.thrown_at = p.deeds.thrown_at;
    if (p.impulse) d.impulse.put(p.impulse_x, p.impulse_y, p.impulse_z);
    d.impulse_grace = p.impulse_grace;
    if (const entity::WaypointIcon* const icon = ents_.icons.find(ents_.slot[pi])) d.icon = *icon;
    for (u32 side = 0; side < 2; ++side) d.shoulders[side] = p.shoulders[side].tag;
    d.since_rest = std::max(p.records.stats.get(stat::gen::kTimeSinceRest), 0);  // (its statistics have it too)
    // (What the options leave out goes back as it was read: nothing, of a player whose file had none of it.)
    const auto keep = [&](std::vector<u8>& into, const auto& of, bool has, std::vector<u8> Records::Kept::* as_read) {
        if (UNLIKELY(!has)) {
            if (p.records.kept) into = p.records.kept.get()->*as_read;
            return;
        }
        player_scratch_.clear();
        of.save(player_scratch_);
        into.assign(player_scratch_.data, player_scratch_.data + player_scratch_.len);
    };
    keep(d.stats, p.records.stats, has_.statistics, &Records::Kept::stats);
    keep(d.advancements, p.records.advancements, has_.advancements, &Records::Kept::advancements);
    keep(d.recipes, p.records.recipes, has_.recipe_book, &Records::Kept::recipes);
    d.portal_cooldown = portal_cooldown(pi);
    if (const entity::Cold* c = ents_.cold(pi)) d.tags = c->tags;
    {
        last_hurt_by_mob(pi);  // (one that has died since is forgotten)
        const entity::Vitals& v = vitals_of(pi);
        d.hurt_by_player = {v.by_player.id, 0, v.by_player.some}, d.hurt_by_player_time = v.by_player_time;
        d.hurt_by_mob_ago = java_sub(tick_count(pi), v.by_mob_tick);
        d.hurt_by_mob = {v.by_mob.id, 0, v.by_mob.some && d.hurt_by_mob_ago <= 100};
    }
    d.respawn_set = p.respawn.set, d.respawn_forced = p.respawn.forced;
    d.respawn_pos[0] = p.respawn.pos.x, d.respawn_pos[1] = p.respawn.pos.y, d.respawn_pos[2] = p.respawn.pos.z;
    d.respawn_yaw = p.respawn.yaw, d.respawn_pitch = p.respawn.pitch;
    d.respawn_dimension = p.respawn.dimension;
    {
        const std::span<const entity::Active> effects = ents_.effects.list(ents_.slot[pi]);
        d.effects.assign(effects.begin(), effects.end());
    }
    {
        const phys::Body& body = movers_[ents_.slot[pi]].body;
        d.air = static_cast<i16>(ents_.air(pi));
        d.fire = static_cast<i16>(body.fire_ticks);
        d.fall_distance = body.fall_distance;
        d.frozen = ents_.frozen(pi);
    }
    // ServerPlayer.addAdditionalSaveData: "ender_pearls" - the pearls of its that are in the air.
    for (const u32 slot : shot_slots_) {
        const Shot& s = shots_[slot];
        if (!pearls || s.kind != kShotPearl || !s.has_owner || !(s.owner_uuid == p.uuid)) continue;
        const u32 row = ents_.by_slot(slot);
        PlayerData::Pearl& pearl = d.pearls.emplace_back();
        pearl.uuid = ents_.uuid[row];
        pearl.pos[0] = ents_.x[row], pearl.pos[1] = ents_.y[row], pearl.pos[2] = ents_.z[row];
        pearl.velocity[0] = ents_.vx[row], pearl.velocity[1] = ents_.vy[row], pearl.velocity[2] = ents_.vz[row];
        pearl.yaw = ents_.yaw[row], pearl.pitch = ents_.pitch[row];
        pearl.flags =
            static_cast<u8>((s.left_owner ? record::kPearlLeftOwner : 0) | (s.has_been_shot ? record::kPearlHasBeenShot : 0) |
                            ((ents_.flags[row] & entity::flag::kNoGravity) ? record::kPearlNoGravity : 0));
        pearl.item = ents_.item[row];
    }
}

// PlayerList.saveAll, spread out: one player a tick is looked at, and saved when its last save
// is autosave-seconds old. (The cold Player is touched for one of them, not for all.)
void Game::autosave_players() {
    if (players_.empty() || !keeps_players()) return;
    if (UNLIKELY(!ents_.riding.none()) && tick_ % ticks_of(1) == 0) keep_vehicles();
    if (++autosave_at_ >= players_.size()) autosave_at_ = 0;
    if (tick_ - players_[autosave_at_].saved_tick < ticks_of(s_.autosave_seconds)) return;
    // (While saving is off no chunk is written that could have the vehicle first, and nobody's file waits for it:
    // PlayerList.saveAll asks for no level's noSave. Where the server is lost then, what was got off is where the disk had it
    // last.)
    if (LIKELY(vehicle_let_go(autosave_at_))) mail_player(autosave_at_);
}

void Game::mail_player(u32 pi) {
    const Uuid uuid = players_[pi].uuid;
    if (std::unique_ptr<Bytes> bytes = save_player(pi))
        box_.send_as(kHub, MailKind::kSave, Save{uuid.hi, uuid.lo}, {}, std::move(bytes));
}

// Is what it rides in its file, as that was last written - that one, and everybody else who is on it now? Then it is in no
// chunk's bytes (collect_entities); until then its chunk keeps it, as it keeps what nobody rides.
bool Game::file_has_vehicle(u32 pi) {
    const std::vector<Uuid>& has = players_[pi].kept_vehicle;
    if (has.empty()) return false;
    group_of(ents_.riding.root(ents_.slot[pi]), aboard_);
    return std::equal(aboard_.begin(), aboard_.end(), has.begin(), has.end(),
                      [&](u32 who, const Uuid& id) { return ents_.uuid[ents_.by_slot(who)] == id; });
}

// Vanilla writes all chunks and all players in one go; here each has a time of its own, minutes apart. So whoever got on
// something has its file written soon - but not oftener than every five seconds, for who gets on and off all day.
void Game::keep_vehicles() {
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (LIKELY(!is_passenger(pi)) || tick_ - players_[pi].saved_tick < ticks_of(5)) continue;
        if (only_player_on(ents_.riding.root(ents_.slot[pi])) == pi && !file_has_vehicle(pi) && vehicle_let_go(pi))
            mail_player(pi);
    }
}

// Its file is about to be written without whom it has as what this player rode: are they in a chunk's bytes? False: with the next
// loop, whose own ask again. (In both for a while, then: whoever is read second is passed over, for there is one of a UUID.
// And one that walks from chunk to chunk meanwhile is kept as any other that does.)
bool Game::vehicle_let_go(u32 pi) {
    if (!writes_level()) return true;
    Player& p = players_[pi];
    const u64 asked = std::exchange(p.let_go_tick, 0);
    for (const Uuid& id : p.kept_vehicle) {
        const u32 row = ents_.find(id);
        if (row == kNone) continue;  // (it is dead, or in another dimension)
        const u32 root = ents_.riding.root(ents_.slot[row]), at = ents_.by_slot(root);
        if (const u32 one = only_player_on(root); one != kNone && (one == pi || file_has_vehicle(one))) continue;
        world::Chunk* const c = world_.find(chunk_of(ents_.x[at]), chunk_of(ents_.z[at]));
        if (!c || (asked && c->saved_tick >= asked && c->saved_tick != world::Chunk::kSaveNow)) continue;
        c->saved_tick = world::Chunk::kSaveNow, save_now_ = true;
        p.let_go_tick = tick_ + 1;
    }
    return p.let_go_tick == 0;
}

// ---------------------------------------------------------------------------- what everyone hears

// The packet that was just framed into scratch_ and given to this game's players is for the players
// of the other games too: the hub passes the same bytes on (server/everyone.hpp).
void Game::tell_everyone(Tell::Audience audience) {
    if (UNLIKELY(sizeof(Tell) + scratch_.len > kMaxSaid)) {
        LOG_WARN("a packet of %u bytes for everyone is not passed on to the other dimensions: more than a record holds",
                 scratch_.len);
        return;
    }
    const Tell tell{audience};
    say(MailKind::kTell, {reinterpret_cast<const u8*>(&tell), sizeof tell}, {scratch_.data, scratch_.len});
}

// A record of what everyone hears, to the hub - counted, and kept for a while (said_log_).
void Game::say(MailKind kind, std::span<const u8> head, std::span<const u8> tail) {
    HubWord word{kind, {}};
    word.bytes.reserve(head.size() + tail.size());
    word.bytes.assign(head.begin(), head.end());
    word.bytes.insert(word.bytes.end(), tail.begin(), tail.end());
    box_.send(kHub, kind, word.bytes);
    // (Who arrives and is no player yet is told it with what the hub says behind the arrival, in the order all of it happened.)
    if (UNLIKELY(!arrivals_.empty())) owed_.push_back(word);
    said_log_.put(++said_, std::move(word));
}

// What another game told its players and everyone else is to be told: the same bytes, to whoever
// of this game's players it is for.
void Game::hear_tell(std::span<const u8> record) {
    Tell tell;
    if (record.size() <= sizeof tell) return;
    std::memcpy(&tell, record.data(), sizeof tell);
    const std::span<const u8> frame = record.subspan(sizeof tell);
    if (UNLIKELY(tell.audience == Tell::kTeamChat)) return Teams::hear_words(*this, frame);
    for (u32 pi = 0; pi < players_.size(); ++pi) tell_one(pi, tell, frame);
}

void Game::tell_one(u32 pi, const Tell& tell, std::span<const u8> frame) {
    constexpr u8 kFull = sb::ClientInformation::kChatFull, kHidden = sb::ClientInformation::kChatHidden;
    const u8 chat = chat_visibility_[pi];
    if (tell.audience == Tell::kChatShown && chat == kHidden) return;
    if (tell.audience == Tell::kChatFull && chat != kFull) return;
    if (tell.audience == Tell::kOperators && (chat == kHidden || find_op(players_[pi].uuid) == kNone)) return;
    if (tell.audience == Tell::kLevelEvent) {
        i32 event[2];
        if (frame.size() != sizeof event) return;
        std::memcpy(event, frame.data(), sizeof event);
        // "soundPos = player.position()", "BlockPos.containing(soundPos)"
        send(pi, cb::LevelEvent{static_cast<u32>(event[0]), floor_int(ents_.x[pi]), floor_int(ents_.y[pi]),
                                floor_int(ents_.z[pi]), event[1], true});
        return;
    }
    if (tell.audience >= Tell::kTeamShown) return Teams::hear(*this, pi, tell.audience, frame);
    out(pi).append(frame.data(), frame.size());
}

// This game says of a player of its what the roster keeps: it is one now, its mode changed, its
// latency was measured. The hub writes the roster and tells the other games.
void Game::report_roster(u32 pi, RosterWord::What what) {
    const Player& p = players_[pi];
    RosterWord w{};
    w.what = what;
    w.mode = static_cast<u8>(p.mode);
    w.seat = ents_.slot[pi];
    w.latency_ms = p.latency_ms;
    w.uuid_hi = p.uuid.hi, w.uuid_lo = p.uuid.lo;
    w.listed_ns = p.listed_ns;
    w.seen_credits = p.seen_credits;
    if (what == RosterWord::kChatSession)
        return box_.send(kHub, MailKind::kRoster, word_with(w, p.chat_session ? p.chat_session->told() : std::span<const u8>()));
    if (what != RosterWord::kArrived) return box_.send_as(kHub, MailKind::kRoster, w);
    w.address_hi = p.address.hi, w.address_lo = p.address.lo;
    w.name_len = static_cast<u32>(p.name.size());
    box_.send(kHub, MailKind::kRoster, word_with(w, {reinterpret_cast<const u8*>(p.name.data()), p.name.size()}, p.profile_wire));
}

// The hub's word of a player that is in another game: this game's copy of its row is brought up to
// date, and this game's players are told what that game's were (the tab list is the server's).
void Game::hear_roster(std::span<const u8> record) {
    RosterWord w;
    if (record.size() < sizeof w) return;
    std::memcpy(&w, record.data(), sizeof w);
    const Roster::Row* row = others_.hear(w, record.subspan(sizeof w));
    if (!row) return;
    switch (w.what) {
        case RosterWord::kArrived: {
            const cb::PlayerInfoEntry entry{row->profile, row->mode, true, row->latency_ms};
            broadcast(cb::PlayerInfoAdd{{&entry, 1}});
            break;
        }
        case RosterWord::kGone:
            broadcast(cb::PlayerInfoRemove{row->uuid});
            holder_is_lost(row->uuid);  // (whom it led here is let go of: server/entities/leashes.cpp)
            break;
        case RosterWord::kChatSession: say_chat_session(row->uuid, row->chat_session); break;
        case RosterWord::kMode:
            broadcast(cb::PlayerInfoGameMode{row->uuid, row->mode});
            // (Entity.canInteractWithLevel, which a lead asks of who holds it wherever that is: who watches holds none.)
            if (static_cast<GameType>(row->mode) == GameType::kSpectator) holder_is_lost(row->uuid);
            break;
        default: break;  // (a latency: tell_latencies)
    }
}

// PlayerList.tick, behind the connections': "if (++sendAllPlayerInfoIn > 600) { broadcastAll(new
// ClientboundPlayerInfoUpdatePacket( EnumSet.of(UPDATE_LATENCY), players)); sendAllPlayerInfoIn = 0; }" - the bars beside the
// names in the list, of everyone on the server. Each game counts its own ticks, and tells its own players.
void Game::tell_latencies() {
    latencies_told_ = 0;
    if (players_.empty()) return;
    std::vector<cb::PlayerLatency> all;
    all.reserve(players_.size() + others_.count());
    for (const Player& p : players_) all.push_back({p.uuid, p.latency_ms});
    others_.each([&](const Roster::Row& row) { all.push_back({row.uuid, row.latency_ms}); });
    broadcast(cb::PlayerInfoLatency{all});
}

// ---------------------------------------------------------------------------- what the server is set to

// This game has changed its copy of a setting: the hub is told, and tells every game (server/setting.hpp).
void Game::tell_hub(Setting setting, i64 value) { tell_hub(setting, {reinterpret_cast<const u8*>(&value), sizeof value}); }

void Game::tell_hub(Setting setting, std::span<const u8> value, Uuid key) {
    SetHeader h{};
    h.setting = setting;
    h.from = static_cast<u8>(owner_);
    h.key_hi = key.hi, h.key_lo = key.lo;
    say(MailKind::kSet, {reinterpret_cast<const u8*>(&h), sizeof h}, value);
    unheard_.changed(setting, key.hi, key.lo);
    ++sets_said_;
}

// The hub's word of a setting: what another game changed is changed here, and this game's players
// are told what that game's were. This game's own changes come back too, and are only counted.
void Game::hear_setting(std::span<const u8> record) {
    SetHeader h;
    if (record.size() < sizeof h) return;
    std::memcpy(&h, record.data(), sizeof h);
    if (h.from < sets_heard_.size()) ++sets_heard_[h.from];
    // (Every change of a clock is counted, this game's own too: what its owner says of it later is
    // weighed by how many it had heard - ClockSync.)
    if (h.setting == Setting::kClock && h.key_lo < clock_count()) ++clock_changes_[h.key_lo];
    if (!unheard_.heard(h.setting, h.key_hi, h.key_lo, h.from == owner_)) return;
    const std::span<const u8> value = record.subspan(sizeof h);
    switch (h.setting) {
        case Setting::kClock: {  // ServerClockManager.modifyClock, in another game: everyone is told of the clock
            ClockWord word;
            if (value.size() != sizeof word || h.key_lo >= clock_count()) break;
            std::memcpy(&word, value.data(), sizeof word);
            const u32 clock = static_cast<u32>(h.key_lo);
            clocks_[clock] = {word.total_ticks, word.partial_tick, word.rate, word.paused != 0};
            const cb::SetTime::Clock one = clock_state(clock);
            broadcast(cb::SetTime{static_cast<i64>(time_), {&one, 1}});
            attributes_changed();
            update_sky_brightness();
            break;
        }
        case Setting::kWeather: {  // MinecraftServer.setWeatherParameters, typed elsewhere; or what the weather has turned to
            WeatherWord word;
            if (value.size() != sizeof word || !has_weather_) break;
            std::memcpy(&word, value.data(), sizeof word);
            weather_ = {word.clear_time, word.rain_time, word.thunder_time, word.raining != 0, word.thundering != 0};
            break;
        }
        case Setting::kWorldSpawn:
            if (value.size() != sizeof world_spawn_) break;
            std::memcpy(&world_spawn_, value.data(), sizeof world_spawn_);
            spawn_moved_ = {};  // (whose dimension it is in says so again, if it is to be another)
            broadcast(spawn_position());
            break;
        case Setting::kSpawnMoved: {
            SpawnMoved moved;
            if (value.size() != sizeof moved) break;
            std::memcpy(&moved, value.data(), sizeof moved);
            if (moved.dimension == world_spawn_.dimension && moved.dimension != dimension_) spawn_moved_ = moved;
            break;
        }
        case Setting::kOperator: {
            OpValue op;
            if (value.size() < sizeof op) break;
            std::memcpy(&op, value.data(), sizeof op);
            apply_op({h.key_hi, h.key_lo}, {reinterpret_cast<const char*>(value.data()) + sizeof op, value.size() - sizeof op},
                     op);
            break;
        }
        case Setting::kBanned:
        case Setting::kBannedIp:
        case Setting::kWhitelisted:
        case Setting::kUseWhitelist: access_.apply(h.setting, {h.key_hi, h.key_lo}, value); break;
        case Setting::kReloadWhitelist: whitelist_is_old_ = true; break;
        case Setting::kWhitelist: hear_whitelist(value); break;
        case Setting::kPace: {
            Pace pace;
            if (value.size() != sizeof pace) break;
            std::memcpy(&pace, value.data(), sizeof pace);
            rate_.frozen = pace.frozen != 0;
            rate_.frozen_ticks_to_run = pace.frozen_ticks_to_run;
            rate_.scheduled_sprint_ticks = pace.scheduled_sprint_ticks;
            rate_.remaining_sprint_ticks = pace.remaining_sprint_ticks;
            rate_.previous_frozen = pace.previous_frozen != 0;
            rate_.sprint_by = pace.sprint_by;
            if (pace.told == Pace::kStep)
                broadcast(cb::TickingStep{static_cast<u32>(rate_.frozen_ticks_to_run)});
            else
                broadcast(cb::TickingState{rate_.rate, rate_.frozen});
            break;
        }
        default: {
            i64 number;
            if (value.size() != sizeof number) break;
            std::memcpy(&number, value.data(), sizeof number);
            hear_number(h.setting, number);
            break;
        }
    }
}

void Game::hear_number(Setting setting, i64 value) {
    if (const u32 rule = game_rule_of(setting); rule != kGameRuleCount) {
        put_game_rule(rule, static_cast<i32>(value));
        return;
    }
    switch (setting) {
        case Setting::kDifficulty:  // MinecraftServer.setDifficulty: everyone is told
            difficulty_ = static_cast<Difficulty>(value);
            update_mob_spawning_flags();
            broadcast(cb::ChangeDifficulty{static_cast<u8>(difficulty_)});
            break;
        case Setting::kDefaultGameMode:  // ...and, where the mode is forced, what everyone is (enforceGameTypeForPlayers)
            default_mode_ = static_cast<GameType>(value);
            if (s_.force_gamemode)
                for (u32 pi = 0; pi < players_.size(); ++pi) set_game_mode(pi, default_mode_);
            break;
        case Setting::kIdleTimeout: idle_timeout_ = static_cast<i32>(value); break;
        case Setting::kAutosave: autosave_ = value != 0; break;
        case Setting::kTickRate:  // ServerTickRateManager.setTickRate: everyone is told
            rate_.set_rate(std::bit_cast<float>(static_cast<u32>(value)));
            broadcast(cb::TickingState{rate_.rate, rate_.frozen});
            break;
        default: break;
    }
}

// ---------------------------------------------------------------------------- packets

HOT void Game::on_packet(u32 pi, const u8* body, u32 n) {
    namespace sbid = ids::play::sb;
    Reader rd(body, n);
    const u32 id = rd.varint();
    Player& p = players_[pi];
    switch (id) {
        case sbid::kMovePlayerPos: {
            const auto m = sb::MovePlayer::decode_pos(rd);
            if (rd.done()) on_move(pi, m, true, false);
            break;
        }
        case sbid::kMovePlayerPosRot: {
            const auto m = sb::MovePlayer::decode_pos_rot(rd);
            if (rd.done()) on_move(pi, m, true, true);
            break;
        }
        case sbid::kMovePlayerRot: {
            const auto m = sb::MovePlayer::decode_rot(rd);
            if (rd.done()) on_move(pi, m, false, true);
            break;
        }
        case sbid::kMovePlayerStatusOnly: {
            const auto m = sb::MovePlayer::decode_status(rd);
            if (rd.done()) on_move(pi, m, false, false);
            break;
        }
        case sbid::kKeepAlive:
            // handleKeepAlive: an answer that nobody waits for, or to another question, ends the connection as one that
            // never comes does. (What is waited for goes along into another dimension: it is the Player's.)
            if (const u64 answer = rd.be64(); rd.done()) {
                if (!p.keepalive_pending || answer != p.keepalive_id) return kick(pi, Text::translatable("disconnect.timeout"));
                p.keepalive_pending = false;
                // "int time = (int) (Util.getMillis() - keepAliveTime); latency = (latency * 3 + time) / 4"
                const u32 was = p.latency_ms;
                const u32 time = static_cast<u32>((base::now_ns() - p.keepalive_sent_ns) / base::kNsPerMs);
                p.latency_ms = (was * 3 + time) / 4;
                if (p.latency_ms != was) report_roster(pi, RosterWord::kLatency);  // (what those elsewhere are told of it)
            }
            break;
        case sbid::kAcceptTeleportation: {
            const auto a = sb::AcceptTeleportation::decode(rd);
            if (rd.done()) on_accept_teleport(pi, a);
            break;
        }
        case sbid::kPingRequest: {
            const u64 t = rd.be64();
            if (rd.done()) send(pi, cb::PlayPong{t});
            break;
        }
        case sbid::kPlayerLoaded:
            if (rd.done()) p.loaded_at_tick = 0;
            break;
        case sbid::kClientCommand: {
            const auto c = sb::ClientCommand::decode(rd);
            if (rd.done()) on_client_command(pi, c);
            break;
        }
        case sbid::kChunkBatchReceived: {
            const auto b = sb::ChunkBatchReceived::decode(rd);
            if (rd.done()) on_chunk_batch_received(pi, b.desired_chunks_per_tick);
            break;
        }
        case sbid::kPlayerInput: {
            const auto in = sb::PlayerInput::decode(rd);
            if (rd.done()) on_player_input(pi, in.flags);  // server/riding.cpp
            break;
        }
        case sbid::kMoveVehicle: {
            const auto m = sb::MoveVehicle::decode(rd);
            if (rd.done()) on_move_vehicle(pi, m);
            break;
        }
        case sbid::kPaddleBoat: {
            const auto b = sb::PaddleBoat::decode(rd);
            if (const u32 boat = rd.done() ? controlled_vehicle(pi) : kNone; boat != kNone && entity::is_boat(ents_.type[boat]))
                boat_paddles(pi, boat, b.left, b.right);
            break;
        }
        case sbid::kPlayerCommand: {
            const auto c = sb::PlayerCommand::decode(rd);
            if (rd.done()) on_player_command(pi, c);
            break;
        }
        case sbid::kClientInformation: {
            const auto info = sb::ClientInformation::decode(rd);
            if (rd.done()) on_client_information(pi, info);
            break;
        }
        case sbid::kSpectatorAction: {
            const auto a = sb::SpectatorAction::decode(rd);
            if (rd.done()) on_spectator_action(pi, a);
            break;
        }
        case sbid::kTeleportToEntity: {
            const auto t = sb::TeleportToEntity::decode(rd);
            if (rd.done()) on_teleport_to_entity(pi, t.uuid);
            break;
        }
        case sbid::kChangeGameMode: {  // handleChangeGameMode: as the command, of who may use that
            const auto c = sb::ChangeGameMode::decode(rd);
            if (!rd.done()) break;
            if (p.level < cmd::kGamemasters) {
                LOG_WARN("Player %s tried to change game mode without required permissions", p.name.c_str());
                break;
            }
            const GameType mode = game_type_by_id(c.mode);
            if (set_game_mode(pi, mode))
                command_success(source_of(pi),
                                Text::translatable("commands.gamemode.success.self")
                                    .arg(Text::translatable(std::string("gameMode.") + std::string(name_of(mode)))),
                                true);
            break;
        }
        case sbid::kPlayerAbilities: {
            const auto a = sb::PlayerAbilities::decode(rd);
            // handlePlayerAbilities: only who may fly flies.
            if (rd.done()) p.flying = (a.flags & sb::PlayerAbilities::kFlying) != 0 && p.may_fly();
            break;
        }
        case sbid::kSetCarriedItem: {  // handleSetCarriedItem
            const auto c = sb::SetCarriedItem::decode(rd);
            if (rd.done() && c.slot >= 0 && c.slot < static_cast<i16>(inv::kHotbarSize)) {
                // "if (selected != slot && getUsedItemHand() == MAIN_HAND) stopUsingItem()"
                if (p.menu.inv.selected != c.slot && p.use.remaining > 0 && p.use.hand == 0) stop_using(pi);
                p.menu.inv.selected = static_cast<u8>(c.slot);
                dirty_[pi] |= kEquipDirty;  // another stack is in hand
                acted(pi);
            }
            break;
        }
        case sbid::kSignUpdate: {  // handleSignUpdate
            const auto u = sb::SignUpdate::decode(rd);
            if (rd.done()) on_sign_update(pi, u);
            break;
        }
        case sbid::kSetCreativeModeSlot: {
            // GameProtocols.HAS_INFINITE_MATERIALS: "Not in creative mode" - skipped before a byte of it is read.
            if (!p.instabuild()) return;
            // (Of a larger one the reactor hands on so much and a byte: no such stack is kept, and it is refused unread.)
            const bool cut = rd.remaining() > kMaxInflated;
            const auto c = sb::SetCreativeModeSlot::decode(rd);
            if (UNLIKELY(cut) && rd.ok) return on_creative_slot(pi, c.slot, {}, true);
            ItemStack stack;
            // A stack's components cost the tick thread their reading, small ones by the byte as much as heavy ones: more
            // of them than a client may send in a while are refused unread - as a stack that is not read is. (A stack
            // without any is six bytes, and never refused. The creative inventory's own are under a hundred; a drag over all
            // the slots of stacks just short of heavy is 184 KiB, a twentieth of what may come at once.)
            if (rd.ok && rd.remaining() > 16 && !admit_heavy(p, static_cast<u32>(rd.remaining()))) {
                LOG_DEBUG("%s sends item stacks with components too fast, one refused", p.name.c_str());
                return on_creative_slot(pi, c.slot, {}, true);
            }
            const item::Verdict v = rd.ok ? item::read_untrusted(rd, stack) : item::Verdict::kMalformed;
            // Vanilla's decoder throws on such a stack, and on bytes left over behind a good one.
            if (v == item::Verdict::kMalformed || (v == item::Verdict::kOk && !rd.done())) return kick_malformed(pi, id);
            return on_creative_slot(pi, c.slot, std::move(stack), v == item::Verdict::kUnsupported);
        }
        case sbid::kContainerClick: {
            sb::ContainerClick c;
            sb::ContainerClick::decode(rd, c);
            if (rd.done()) on_container_click(pi, c);  // (may kick)
            break;
        }
        case sbid::kBundleItemSelected: {
            const auto b = sb::BundleItemSelected::decode(rd);
            if (rd.done()) on_bundle_item_selected(pi, b);
            break;
        }
        case sbid::kEditBook: {
            // (Up to three hundred kilobytes, which become components: as heavy as a creative client's stack, and as often.)
            const u32 bytes = static_cast<u32>(rd.remaining());
            const auto e = sb::EditBook::decode(rd);
            if (!rd.done()) break;
            if (admit_heavy(p, bytes))
                on_edit_book(pi, e);
            else
                owe_menu(pi);
            break;
        }
        case sbid::kSetGameRule: {
            const auto s = sb::SetGameRule::decode(rd, gen::static_registry::kGameRuleCount);
            if (rd.done()) on_set_game_rules(pi, s);
            break;
        }
        // What the screens of a game master's blocks send (server/blocks/game_master.cpp): a name that is no identifier, an
        // enum out of range do not decode.
        case sbid::kSetJigsawBlock: {
            const auto j = sb::SetJigsawBlock::decode(rd);
            if (rd.done()) on_set_jigsaw_block(pi, j);
            break;
        }
        case sbid::kJigsawGenerate: {
            const auto j = sb::JigsawGenerate::decode(rd);
            if (rd.done()) on_jigsaw_generate(pi, j);
            break;
        }
        case sbid::kSetStructureBlock: {
            const auto s = sb::SetStructureBlock::decode(rd);
            if (rd.done()) on_set_structure_block(pi, s);
            break;
        }
        case sbid::kSetCommandBlock: {
            const auto c = sb::SetCommandBlock::decode(rd);
            if (rd.done()) on_set_command_block(pi, c);  // server/blocks/command_blocks.cpp
            break;
        }
        case sbid::kSetCommandMinecart: {
            const auto c = sb::SetCommandMinecart::decode(rd);
            if (rd.done()) on_set_command_minecart(pi, c);
            break;
        }
        case sbid::kSetTestBlock: {
            const auto t = sb::SetTestBlock::decode(rd);
            if (rd.done()) on_set_test_block(pi, t);
            break;
        }
        case sbid::kTestInstanceBlockAction: {
            const auto t = sb::TestInstanceBlockAction::decode(rd);
            if (rd.done()) on_test_instance_action(pi, t);  // (its error message is the rest, read there: may kick)
            break;
        }
        case sbid::kSetBeacon: {  // (an effect that is no registry's: the packet does not decode)
            const auto b = sb::SetBeacon::decode(rd);
            if (rd.done()) on_set_beacon(pi, b);
            break;
        }
        case sbid::kSelectTrade: {
            const auto t = sb::SelectTrade::decode(rd);
            if (rd.done()) on_select_trade(pi, t.item);
            break;
        }
        case sbid::kRenameItem: {
            const auto typed = sb::RenameItem::decode(rd);
            if (rd.done()) on_rename_item(pi, typed.name);
            break;
        }
        case sbid::kSeenAdvancements: {
            const auto s = sb::SeenAdvancements::decode(rd);
            if (rd.done()) on_seen_advancements(pi, s);
            break;
        }
        // The recipe book: server/records/recipe_book.cpp.
        case sbid::kPlaceRecipe: {
            const auto c = sb::PlaceRecipe::decode(rd);
            if (rd.done()) on_place_recipe(pi, c);
            break;
        }
        case sbid::kRecipeBookSeenRecipe: {
            const auto c = sb::RecipeBookSeenRecipe::decode(rd);
            if (rd.done()) on_recipe_seen(pi, c);
            break;
        }
        case sbid::kRecipeBookChangeSettings: {
            const auto c = sb::RecipeBookChangeSettings::decode(rd);
            if (rd.done()) on_recipe_book_settings(pi, c);
            break;
        }
        case sbid::kContainerButtonClick: {
            const auto c = sb::ContainerButtonClick::decode(rd);
            if (rd.done()) on_container_button(pi, c);
            break;
        }
        case sbid::kContainerClose: {
            sb::ContainerClose::decode(rd);
            if (rd.done()) on_container_close(pi);
            break;
        }
        case sbid::kContainerSlotStateChanged: {
            const auto s = sb::ContainerSlotStateChanged::decode(rd);
            if (rd.done()) on_container_slot_state(pi, s);
            break;
        }
        case sbid::kPlayerAction: {
            const auto a = sb::PlayerAction::decode(rd);
            if (rd.done()) on_player_action(pi, a);
            break;
        }
        case sbid::kUseItemOn: {
            const auto u = sb::UseItemOn::decode(rd);
            if (rd.done()) on_use_item_on(pi, u);
            break;
        }
        case sbid::kUseItem: {
            const auto u = sb::UseItem::decode(rd);
            if (rd.done()) on_use_item(pi, u);
            break;
        }
        case sbid::kPickItemFromBlock: {
            const auto pk = sb::PickItemFromBlock::decode(rd);
            if (rd.done()) on_pick_block(pi, pk);
            break;
        }
        case sbid::kPickItemFromEntity: {
            const auto pk = sb::PickItemFromEntity::decode(rd);
            if (rd.done()) on_pick_entity(pi, pk);
            break;
        }
        case sbid::kChatCommand:
        case sbid::kChatCommandSigned: {
            const auto c = id == sbid::kChatCommand ? sb::ChatCommand::decode(rd) : sb::ChatCommand::decode_signed(rd);
            if (rd.done()) on_chat_command(pi, c);  // (may kick: nothing of `p` after this)
            break;
        }
        case sbid::kChat: {
            const auto c = sb::Chat::decode(rd);
            if (rd.done()) on_chat(pi, c);  // (may kick)
            break;
        }
        case sbid::kChatAck: {
            const auto a = sb::ChatAck::decode(rd);
            if (rd.done()) on_chat_ack(pi, a.offset);  // (may kick)
            break;
        }
        case sbid::kCommandSuggestion: {
            const auto c = sb::CommandSuggestion::decode(rd);
            // ServerboundCommandSuggestionPacket.CHAT_ONLY_STREAM_CODEC, of who may not write into a command block: what does
            // not decode as a line of chat is skipped.
            if ((!rd.ok || utf16_length(c.command) > sb::Chat::kMaxChars) && !game_master(pi)) return;
            if (rd.done()) on_command_suggestion(pi, c);
            break;
        }
        case sbid::kChatSessionUpdate: {
            if (UNLIKELY(!may_show_key(pi))) return;  // (whatever it is)
            const auto u = sb::ChatSessionUpdate::decode(rd);
            // (May kick: nothing of `p` after this. A key that is none is a packet that does not decode.)
            if (rd.done() && !on_chat_session(pi, u)) return kick_malformed(pi, id);
            break;
        }
        case sbid::kClientTickEnd:
            // handleClientTickEnd: a tick of the client's in which it sent no movement - it moves by nothing
            // (ServerPlayer.lastKnownClientMovement: what a sweep, a spear and a berry bush ask). The next one may
            // say where it is again (on_move).
            if (rd.done()) {
                if (!p.moved_this_tick) p.known[0] = p.known[1] = p.known[2] = 0;
                p.moved_this_tick = p.placed_this_tick = false;
            }
            break;
        case sbid::kDebugSubscriptionRequest: {
            const auto r = sb::DebugSubscriptionRequest::decode(rd, gen::debug_subscription::kCount);
            if (rd.ok &= r.ok; rd.done()) on_debug_subscription_request(pi, r);
            break;
        }
        case sbid::kCustomClickAction: {
            const auto c = sb::CustomClickAction::decode(rd);
            if (rd.ok &= readable(c); rd.done())
                LOG_DEBUG("%s sent the custom click action %.*s:%.*s", p.name.c_str(), static_cast<int>(c.id.ns.size()),
                          c.id.ns.data(), static_cast<int>(c.id.path.size()), c.id.path.data());
            break;
        }
        case sbid::kCustomPayload: {
            const ClientSays::Took took = p.said.take(rd);
            if (took == ClientSays::Took::kUnreadable) return kick_malformed(pi, id);
            if (took == ClientSays::Took::kFails) return kick_failed(pi);
            return;  // (of a channel that nobody knows the rest was not read)
        }
        case sbid::kAttack: {
            const auto a = sb::Attack::decode(rd);
            if (rd.done()) on_attack(pi, a);  // (may kick: nothing of `p` after this)
            break;
        }
        case sbid::kInteract: {
            const auto i = sb::Interact::decode(rd);
            if (rd.done()) on_interact(pi, i);
            break;
        }
        case sbid::kPunch:  // handlePunch: not held back until the client has loaded, unlike the actions
            sb::Punch::decode(rd);
            if (rd.done()) on_punch(pi);
            break;
        // Neither was asked for. (The first throws, on the network's thread: Connection.exceptionCaught says it.)
        case sbid::kConfigurationAcknowledged:
            return kick(pi, Text::translatable("disconnect.genericReason")
                                .arg("Internal Exception: java.lang.IllegalStateException: Client acknowledged config, "
                                     "but none was requested"));
        case sbid::kCookieResponse: return kick(pi, Text::translatable("multiplayer.disconnect.unexpected_query_response"));
        // An id there is not. What this server does not read yet the reactor leaves out (proto/body_limits.hpp: a new case
        // here has its line there); it hands on only what is longer than it can be.
        default: rd.ok = false;
    }
    // Whatever was not read to its end, and no further, does not decode: vanilla closes the connection over it, and does
    // nothing of what it says. (Who was put out above had a packet that could be read. And a creative slot that cannot says
    // so in its own case, where a stack may be refused that was not read.)
    if (UNLIKELY(!rd.done()) && id != sbid::kSetCreativeModeSlot) kick_malformed(pi, id);
}

void Game::kick_malformed(u32 pi, u32 id) {
    kick(pi, Text::translatable("disconnect.genericReason").arg(undecodable(ids::play::sb::kNames, id)));
}

void Game::kick_failed(u32 pi) { kick(pi, Text::translatable("disconnect.packetError")); }

// ServerGamePacketListenerImpl.tick: who has done nothing for player-idle-timeout minutes is thrown out - unless it is
// shown the credits (wonGame), which take longer than most.
void Game::kick_idle() {
    const u64 allowed = static_cast<u64>(idle_timeout_) * 60'000u;  // TimeUnit.MINUTES.toMillis
    for (u32 pi = static_cast<u32>(players_.size()); pi-- > 0;)     // backwards: kick() swap-removes
        if (tick_ms_ - players_[pi].last_action_ms > allowed && !players_[pi].won_game)
            kick(pi, Text::translatable("multiplayer.disconnect.idling"));
}

// ServerCommonPacketListenerImpl.keepConnectionAlive: a question every fifteen seconds, and who has not answered the last one
// when it is time for the next is out.
void Game::keepalives(u64 now) {
    // While a game stands still it reads nothing, and what has come in the meantime it does not read in one go either
    // (net::kSharePackets): an answer may wait behind that. So the time it stood is not the client's.
    const u64 since = now - std::exchange(keepalives_ns_, now);
    const u64 stood = since > 2 * base::kNsPerSec ? since : 0;
    for (u32 pi = static_cast<u32>(players_.size()); pi-- > 0;) {  // backwards: kick() swap-removes
        Player& p = players_[pi];
        if (UNLIKELY(stood != 0) && p.keepalive_pending)
            p.keepalive_due_ns = std::min(p.keepalive_due_ns + stood, now + kKeepAliveEveryNs);
        if (now < p.keepalive_due_ns) continue;
        if (p.keepalive_pending) {
            kick(pi, Text::translatable("disconnect.timeout"));
            continue;
        }
        p.keepalive_pending = true;
        p.keepalive_sent_ns = now;
        p.keepalive_due_ns = now + kKeepAliveEveryNs;
        p.keepalive_id = now / base::kNsPerMs;
        send(pi, cb::KeepAlive{p.keepalive_id});
    }
}

}  // namespace server
