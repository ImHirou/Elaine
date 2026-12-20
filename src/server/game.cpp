// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/game.hpp"

#include <cmath>
#include <ctime>
#include <filesystem>
#include <thread>

#include "ai/navigation.hpp"
#include "base/aligned.hpp"
#include "base/clock.hpp"
#include "base/log.hpp"
#include "proto/packets.hpp"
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
constexpr u64 kKeepAliveEveryNs = 15 * base::kNsPerSec;
constexpr u64 kKeepAliveTimeoutNs = 30 * base::kNsPerSec;
// ServerGamePacketListenerImpl: a client that never sends player_loaded counts as loaded after 60 ticks.
constexpr u64 kClientLoadTimeoutTicks = 60;
}  // namespace

// MinecraftServer.setInitialSpawn, for a world whose generator says where it begins (a world of
// terrain) and that has no spawn yet: the chunk the generator names, then the ones around it in a
// spiral five chunks out, until one has a block to stand on (PlayerSpawnFinder.getSpawnPosInChunk) -
// and where none has, the middle of the first at the generator's height. The chunks are the
// world's own, as they are made: with their trees. Asked once; the world has its spawn from then on.
void Game::find_spawn() {
    i32 origin_x = 0, origin_z = 0;
    if (!generator_.spawn_origin(origin_x, origin_z)) return;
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
                    cx + dx, cz + dz, [&](i32 x, i32 y, i32 z) { return world_.block(x0 + x, y, z0 + z); }, world_spawn_.pos))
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
    world_spawn_.has = true;
    world_spawn_.dimension = static_cast<u8>(dimension_);
    LOG_INFO("the world begins at %d, %d, %d", world_spawn_.pos[0], world_spawn_.pos[1], world_spawn_.pos[2]);
    // The spawn is the world's from now on: the hub is told, and world.json has it at once.
    tell_hub(Setting::kWorldSpawn, {reinterpret_cast<const u8*>(&world_spawn_), sizeof world_spawn_});
    save_time();
}

// Where players appear (PlayerSpawnFinder.findSpawn, with no radius around the spot: vanilla
// draws one of the columns ten blocks around it): on top of what stands at the world's spawn -
// its chunk is read for it, here and now, as /fill reads its own - or where the world says when
// nothing stands there.
void Game::place_spawn() {
    const i32 sx = world_spawn_.has ? world_spawn_.pos[0] : 8, sz = world_spawn_.has ? world_spawn_.pos[2] : 8;
    // The world's spawn is a place in one dimension. A game of another has no use for it but one
    // that ends with step 5 of docs/conventions/dimensions.md - who dies here comes back here, for
    // nobody crosses yet - and reads no chunk for that: the same column, at the spawn's own height.
    if (world_spawn_.dimension != dimension_) {
        spawn_[0] = sx + 0.5, spawn_[1] = world_spawn_.has ? world_spawn_.pos[1] : generator_.spawn_height(),
        spawn_[2] = sz + 0.5;
        return;
    }
    const world::Chunk& at_spawn = world_.load(sx >> 4, sz >> 4);
    const u32 top = at_spawn.motion_blocking.get(static_cast<u32>(sx & 15) + static_cast<u32>(sz & 15) * 16);
    spawn_[0] = sx + 0.5;
    spawn_[1] = top ? world_.min_y() + static_cast<i32>(top) : world_spawn_.has ? world_spawn_.pos[1] : generator_.spawn_height();
    spawn_[2] = sz + 0.5;
}

// MinecraftServer.setRespawnData (/setworldspawn): a spawn that differs from what it was, in its
// place or its angle (RespawnData.equals: Float.compare - so -0 is not 0), is the world's from
// now on, everyone is told (it is what a compass points at), and newcomers appear there. The hub
// is told: the spawn is the server's, and world.json has it with the next save, as level.dat does.
void Game::set_world_spawn(BlockPos pos, float yaw, float pitch) {
    const cb::SetDefaultSpawnPosition was = spawn_position();
    if (world_spawn_.dimension == dimension_ && was.x == pos.x && was.y == pos.y && was.z == pos.z &&
        std::bit_cast<u32>(was.yaw) == std::bit_cast<u32>(yaw) && std::bit_cast<u32>(was.pitch) == std::bit_cast<u32>(pitch))
        return;
    world_spawn_.has = true;
    world_spawn_.dimension = static_cast<u8>(dimension_);  // (RespawnData.of(level.dimension(), ...): where it was typed)
    world_spawn_.pos[0] = pos.x, world_spawn_.pos[1] = pos.y, world_spawn_.pos[2] = pos.z;
    world_spawn_.yaw = yaw, world_spawn_.pitch = pitch;
    broadcast(spawn_position());  // PlayerList.broadcastAll
    place_spawn();
    tell_hub(Setting::kWorldSpawn, {reinterpret_cast<const u8*>(&world_spawn_), sizeof world_spawn_});
}

// LevelData.RespawnData as a client is told it: the world's spawn and how one faces there - or,
// for a world that has none, where players appear.
cb::SetDefaultSpawnPosition Game::spawn_position() const {
    const WorldSpawn& at = world_spawn_;
    const std::string_view in = kDimensions[at.dimension].name;
    if (at.has) return {in, at.pos[0], at.pos[1], at.pos[2], at.yaw, at.pitch};
    return {in, floor_int(spawn_[0]), static_cast<i32>(spawn_[1]), floor_int(spawn_[2]), 0.0f, 0.0f};
}

Game::Game(const Settings& s, std::vector<std::unique_ptr<net::Reactor>>& reactors, Mail& mail, u32 dimension,
           const WorldInfo& world, base::Workers& workers, Shared& shared, std::vector<Op> ops)
    : s_(s),
      reactors_(reactors),
      workers_(workers),
      info_(world),
      shared_(shared),
      dim_(kDimensions[dimension]),
      dimension_(dimension),
      has_weather_(can_have_weather(dimension)),
      box_(mail.box(owner_of(dimension))),
      owner_(owner_of(dimension)),
      others_(s.max_players),
      world_spawn_(world.spawn),
      // What makes this dimension's chunks: the world's own generator - flat layers, the overworld's
      // terrain, or nothing - or, of a dimension whose terrain is not made here, nothing: what an
      // import brought lies over the void.
      made_by_world_(dim_.generator == DimensionRow::kWorld),
      flat_generator_(type_of(dim_).min_y, static_cast<u32>(type_of(dim_).height) / 16, world.layers, world.biome),
      empty_generator_(made_by_world_ ? world.sea_level : dim_.sea_level, made_by_world_ ? world.biome : dim_.biome),
      noise_generator_(
          made_by_world_ && world.noise ? std::make_unique<worldgen::OverworldGenerator>(world.seed, world.structures) : nullptr),
      generator_(made_by_world_ && world.flat    ? static_cast<world::ChunkGenerator&>(flat_generator_)
                 : made_by_world_ && world.noise ? static_cast<world::ChunkGenerator&>(*noise_generator_)
                                                 : empty_generator_),
      world_(dim_.type, std::string(dim_.name), generator_, s.compression_threshold, &workers, world.chunk_dir(dimension),
             s.sync_chunk_writes),
      ents_(s.max_players, dimension),
      tracker_(ents_, s.compression_threshold, s.entity_broadcast_range),
      files_(workers, s.sync_chunk_writes),
      rng_(base::now_ns() | 1) {
    DCHECK(owner_ < mail.owners());
    DCHECK(std::all_of(reactors_.begin(), reactors_.end(), [&](const auto& r) { return owner_ < r->owners(); }));
    ops_ = std::move(ops);
    rate_.set_rate(s.tick_rate);
    world_.set_moving_shapes(&Game::moving_shape_of, this);  // (what a piston is moving, a shulker box's lid)
    default_mode_ = s.gamemode;
    idle_timeout_ = s.player_idle_timeout;
    difficulty_ = s.difficulty;
    natural_regeneration_ = s.natural_health_regeneration;
    pvp_ = s.pvp;
    sleeping_percentage_ = s.players_sleeping_percentage;
    random_tick_speed_ = static_cast<i32>(s.random_tick_speed);
    advance_weather_ = s.advance_weather;
    spawn_mobs_ = s.spawn_mobs, spawn_monsters_ = s.spawn_monsters;
    if (world::GenPipeline* generation = world_.store().generation()) {
        generation->set_budget(usize{s.generation_cache_mb} << 20);
        generation->set_keep(ticks_of(600));  // what nobody came near in ten minutes
    }
    random_value_ = static_cast<u32>(random());  // Level.randValue: RandomSource.create().nextInt()
    // Each game counts its own ticks; all begin where the world was saved (a dimension that has
    // none of its own yet: at the overworld's).
    time_ = static_cast<u64>(world.kept.game_time(dimension));
    for (u32 i = 0; i < kClocks; ++i) clocks_[i] = world.kept.time.clocks[i];
    // ServerLevel.prepareWeather: a world that was left in the rain begins in all of it - where
    // there is weather.
    weather_ = world.kept.time.weather;
    if (has_weather_ && weather_.raining) {
        rain_level_ = 1.0f;
        if (weather_.thundering) thunder_level_ = 1.0f;
    }
    update_sky_brightness();
    world_.set_time(time_);
    world_.keep_adopted(true);
    load_maps();
    // (setInitialSpawn is of the overworld: a world begins there.)
    if (!world_spawn_.has && dimension == kOverworldDimension) find_spawn();
    place_spawn();
    pump_chunks(0);  // (what the spawn chunk holds of the game's)
    pcx_.reserve(s.max_players);
    pcz_.reserve(s.max_players);
    pview_.reserve(s.max_players);
    ack_.reserve(s.max_players);
    chat_index_.reserve(s.max_players);
    chat_visibility_.reserve(s.max_players);
    dirty_.reserve(s.max_players);
    out_.reserve(s.max_players);
    players_.reserve(s.max_players);
    viewers_.reserve(s.max_players);
    border_.reserve(s.max_players);
    for (auto& r : reactors_) slot_to_player_.emplace_back(r->max_conns(), kNone);
    touched_.assign(reactors_.size(), 0);
    // The same for every client: the recipe property sets (mcgen), framed once.
    frame_raw(recipes_frame_, s.compression_threshold, {gen::kUpdateRecipesBlob, sizeof gen::kUpdateRecipesBlob});
    init_titles();
    init_commands();
    // DedicatedServer.enforceSecureProfile is true only for a server that can check the keys
    // players sign their chat with. This one cannot yet, and says so rather than pretend.
    if (s.online_mode && s.enforce_secure_profile && dimension == kOverworldDimension)
        LOG_INFO("enforce-secure-profile is set, but chat is not signed here yet: clients are told that it is not enforced");
}

Game::~Game() {
    for (base::ByteBuf* b : out_) delete b;
    for (ai::Mind* m : minds_) {
        ai::nav_stop(m->nav, path_pool_);
        end_brain(*m);  // (what its lists hold is the heap's)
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
    u64 next = base::now_ns();
    u64 busy_ns = 0, worst_ns = 0, track_ns = 0, move_ns = 0, flush_ns = 0, block_ns = 0, sent_bytes = 0;
    while (!stop_requested_) {
        box_.looped();  // (a count anybody may read: a game that stands does not count on)
        // MinecraftServer.runServer: a tick of a sprint is not waited for - and the first loop
        // after the last of them is where the sprint ends, before anything of that tick.
        const bool sprinting = rate_.sprinting() && check_should_sprint_this_tick();
        if (sprinting) next = base::now_ns();
        next += sprinting ? 0 : rate_.ns_per_tick;
        const u64 t0 = base::now_ns();
        // Same order as MinecraftServer.processPacketsAndTick, tickServer and tickChildren: what the
        // hub mailed (who arrives, what the console and the other games say), packets, then - if the
        // game is not frozen - the clocks; the level - its time, the
        // scheduled ticks of blocks and of fluids, the chunks' random ticks, block and light changes go out to
        // whoever sees them (ServerChunkCache.broadcastChangedChunks), the entities are shown (ChunkMap.tick),
        // block events are sent, the entities tick (items, primed TNT; ServerPlayer.tick, which
        // is the menu), then the block entities (furnaces) - then the per-connection tick (block
        // change acks, the player's own tick), the console, and one flush per player at the end.
        entities_ticked_ = false;
        tick_ms_ = t0 / base::kNsPerMs;
        pump_chunks(t0);  // the chunks the workers have ready enter the world
        read_mail();
        if (UNLIKELY(hub_stop_)) break;  // the server stops: a signal, or `/stop` in another game
        for (u32 ri = 0; ri < reactors_.size(); ++ri) drain(ri);
        // Who the hub handed over become players where those whose files had come did: behind this
        // loop's packets. Then whoever the hub wants out goes (a second login of one that is here).
        if (UNLIKELY(!arrivals_.empty())) admit_arrivals();
        if (UNLIKELY(!hub_kicks_.empty())) run_hub_kicks();
        if (UNLIKELY(!suggestion_requests_.empty())) answer_suggestions();
        if (UNLIKELY(!world_.to_spawn().empty())) spawn_pending_chunks();  // (ChunkStatus.SPAWN, of a chunk that is lit)
        if (UNLIKELY(!world_.to_post_process().empty())) post_process_chunks();
        // TickRateManager.tick, the first thing of tickServer: a `/tick freeze` among this tick's
        // packets holds this tick already, one from the console (below) the next. What a frozen
        // game leaves out is what ServerLevel.tick and Level.tickBlockEntities ask runsNormally()
        // for; a player is no frozen entity (isEntityFrozen), and nothing rides one here.
        rate_.tick();
        const bool runs = rate_.runs_normally();
        tick_clocks(runs);  // MinecraftServer.tickChildren: the clocks, then (every 20th tick) the time to everyone
        if (LIKELY(runs)) tick_weather();                        // ServerLevel.tick begins with it: advanceWeatherCycle
        if (UNLIKELY(sleep_.sleeping > 0)) tick_sleep_status();  // ...then a night that is slept through - frozen or not
        update_sky_brightness();                                 // ...then Level.updateSkyBrightness
        const u64 t_blocks = base::now_ns();
        if (LIKELY(runs)) {
            // ServerLevel.tick: tickTime - what packets scheduled was scheduled by the tick before -
            // then the block ticks that are due, the fluids' after them, then
            // (ServerChunkCache.tickChunks) the random ticks.
            world_.set_time(++time_);
            handling_tick_ = true;
            run_block_ticks();
            run_fluid_ticks();
            tick_spawning();       // (ServerChunkCache.tickChunks: the chunks that spawn, before the chunks' own ticks)
            tick_precipitation();  // (ServerLevel.tickChunk: "iceandsnow", then the random ticks)
            run_random_ticks();
        }
        block_ns += base::now_ns() - t_blocks;
        broadcast_changes();
        tend_chunks();  // ChunkMap.tick: what nobody needs is saved and leaves (the change lists are empty here)
        const u64 t1 = base::now_ns();
        pending_views_.resize(players_.size());
        u32 cameras_away = 0;
        for (u32 pi = 0; pi < players_.size(); ++pi) {
            const ChunkSender& cs = senders_[pi];
            pending_views_[pi] = {cs.bits, cs.x0, cs.z0, cs.side, cs.pending};
            cameras_away |= ents_.flags[pi] & entity::flag::kCameraAway;
        }
        tracker_.set_pending_chunks(pending_views_.data());
        // Who looks through whom, for the tracker - which tells such a one of an entity's
        // attributes what the entity's own client is told. Looked up only while somebody does.
        if (UNLIKELY(cameras_away)) {
            camera_rows_.resize(players_.size());
            for (u32 pi = 0; pi < players_.size(); ++pi)
                camera_rows_[pi] = players_[pi].camera == Player::kNoCamera ? kNone : ents_.resolve(players_[pi].camera);
        }
        tracker_.set_cameras(cameras_away ? camera_rows_.data() : nullptr);
        update_dirty_effects();  // LivingEntity.updateDataBeforeSync: what effects show, as the tracker is about to send
        tracker_.tick(out_.data());
        if (UNLIKELY(!entity_sounds_.empty())) send_entity_sounds();  // (of what the tracker has just shown)
        track_ns += base::now_ns() - t1;
        if (LIKELY(runs)) run_block_events();  // ...block events after the chunks and the tracker, before the entities
        handling_tick_ = false;                // (ServerLevel.handlingTick: over, from here to the next tick's scheduled ticks)
        const u64 t_entities = base::now_ns();
        if (LIKELY(runs)) {
            tick_entities();
            // The pass is done: counted at once, so that whoever asks afterwards - a player that
            // picks an item up, in this loop or in one of a game that stands - counts the ticks
            // an entity has had.
            ++entity_tick_;
            entities_ticked_ = false;
        }
        move_ns += base::now_ns() - t_entities;
        tick_mining();  // ServerPlayer.tick begins with its game mode's tick - in a game that stands too
        sync_menus();
        if (LIKELY(runs)) {
            tick_furnaces();  // block entities tick after the entities
            if (UNLIKELY(!conduits_.empty())) tick_conduits();
            if (UNLIKELY(!spreads_.empty())) tick_catalysts();
            if (UNLIKELY(!geysers_.empty())) tick_geysers();
            if (UNLIKELY(!beacons_.empty())) tick_beacons();
            if (UNLIKELY(!vaults_.empty())) tick_vaults();
            if (UNLIKELY(!hives_.empty())) tick_hives();
            if (UNLIKELY(!spawners_.empty())) tick_spawners();
            if (UNLIKELY(!gadgets_.empty())) tick_daylight_detectors();
            if (UNLIKELY(!hopper_order_.empty() || !tickers_.empty())) tick_hoppers();  // (and what ticks between them)
            if (UNLIKELY(!crafter_order_.empty())) tick_crafters();
            if (UNLIKELY(!lids_.empty())) tick_shulker_boxes();
            if (UNLIKELY(!moving_order_.empty())) tick_moving_pistons();
            if (UNLIKELY(!editing_signs_.empty())) tick_signs();
        }
        // LevelDebugSynchronizers.tick: behind the level's entities, in a game that stands too.
        if (UNLIKELY(debug_enabled_ != 0 || debug_awake_ || debug_asked_)) tell_minds();
        tick_players();
        if (UNLIKELY(idle_timeout_ > 0)) kick_idle();  // (ServerGamePacketListenerImpl.tick: after the player's own)
        // DedicatedServer.tickConnection: the console's lines after the connections' tick - so
        // what a line changes is shown by the next tick, and a `/tick` typed there is that tick's.
        run_console();
        autosave_players();
        if (UNLIKELY((tick_ + 1) % ticks_of(s_.autosave_seconds) == 0)) save_time();  // (with the autosave: what time it is)
        // Not t0: a player who joined during drain() has keepalive_sent_ns > t0, and the unsigned
        // difference would wrap and send a keep-alive at once. Looked at once a second.
        if (++tick_ % ticks_of(1) == 0) keepalives(base::now_ns());
        if (UNLIKELY(commands_.version() != commands_sent_)) {  // a command was added or removed: everyone's tree is stale
            for (u32 pi = 0; pi < players_.size(); ++pi) send_commands(pi);
            commands_sent_ = commands_.version();
        }
        send_chunks();  // MinecraftServer.tickChildren ends with "send chunks"
        workers_.kick();
        const u64 t2 = base::now_ns();
        sent_bytes += flush();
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
                "%zu with random ticks to run), %llu scheduled ticks, %.1f MiB of world, %.1f MiB of chunks half made",
                dim_.thread, static_cast<double>(busy_ns) / kStatsEvery / 1e6, static_cast<double>(worst_ns) / 1e6,
                static_cast<double>(track_ns) / kStatsEvery / 1e6, static_cast<double>(move_ns) / kStatsEvery / 1e6,
                static_cast<double>(flush_ns) / kStatsEvery / 1e6, static_cast<double>(block_ns) / kStatsEvery / 1e6,
                static_cast<double>(sent_bytes) / kStatsEvery / 1024.0, players_.size(), ents_.size(), asleep_,
                world_.chunk_count(), world_.loading_count(), world_.store().waiting(), world_.random_chunks().size(),
                static_cast<unsigned long long>(world_.block_ticks().count() + world_.fluid_ticks().count()),
                static_cast<double>(world_.memory_bytes()) / (1024.0 * 1024.0),
                static_cast<double>(world_.store().generation() ? world_.store().generation()->kept_bytes() : 0) /
                    (1024.0 * 1024.0));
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
        led_ = (rate_.frozen || rate_.sprinting()) && !stop_requested_;
        if (UNLIKELY(led_)) {
            await_begin(due);
        } else if (due) {
            // Until the next tick. What the workers finish meanwhile is taken as it comes: a chunk
            // that is made in stages goes on to its next stage now, not a tick later - which would
            // be a tick a stage, with the workers idle in between.
            while (workers_.in_flight() != 0 && workers_.wait(next)) workers_.poll(next);
            if (base::now_ns() < next) base::sleep_until_ns(next);
        }
    }
    stop_with_the_hub();
    while (!players_.empty()) kick(static_cast<u32>(players_.size()) - 1, "Server closed");
    for (auto& r : reactors_) r->wake();
    world_.store().stop_generation();  // what is not made yet is not waited for
    stop_locating();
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

// The hub's mail: read at the top of a loop, acted on where the loop has always done what it
// asks for - a player joins behind the loop's packets, the console's lines run after the
// connections' tick. A loop the hub began reads what was mailed before it began and no more
// (server/mail.hpp); one this game began by itself reads everything there is.
void Game::read_mail() {
    box_.read(kHub, led_ ? begun_ : Mail::kEverything,
              [&](MailKind kind, std::span<const u8> bytes, std::unique_ptr<Parcel>& parcel) {
                  switch (kind) {
                      case MailKind::kArrival:
                          if (parcel) arrivals_.emplace_back(static_cast<Traveller*>(parcel.release()));
                          break;
                      case MailKind::kConsole:
                          console_lines_.emplace_back(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                          break;
                      case MailKind::kKick: {
                          Kick kick;
                          if (bytes.size() < sizeof kick) break;
                          std::memcpy(&kick, bytes.data(), sizeof kick);
                          hub_kicks_.push_back({kick.conn, std::string(reinterpret_cast<const char*>(bytes.data()) + sizeof kick,
                                                                       bytes.size() - sizeof kick)});
                          break;
                      }
                      case MailKind::kSet: hear_setting(bytes); break;
                      case MailKind::kTell: hear_tell(bytes); break;
                      case MailKind::kChat: hear_chat(bytes); break;
                      case MailKind::kRoster: hear_roster(bytes); break;
                      case MailKind::kClockSync: hear_clocks(bytes); break;
                      case MailKind::kStop: hub_stop_ = true; break;
                      default: break;
                  }
              });
}

// This game is ready to tick: the hub is told, and begins every game's first loop together.
void Game::await_start() {
    box_.send(kHub, MailKind::kReady);
    box_.flush();
    base::Bell& bell = box_.bell();
    for (;;) {
        const u32 seen = bell.seen();  // (the count first, then the look: base/bell.hpp)
        if (box_.begun() != begun_) break;
        bell.sleep(seen, 250 * base::kNsPerMs);
    }
    begun_ = box_.begun();
    box_.set_loop(begun_);
}

// This loop is over, and the next begins when the hub says so. What the workers finish before
// it is due is taken as it comes, as in a loop that waits by itself.
void Game::await_begin(u64 due_ns) {
    box_.send_as(kHub, MailKind::kLoopEnded, LoopEnded{due_ns});
    box_.flush();
    base::Bell& bell = box_.bell();
    for (;;) {
        const u32 seen = bell.seen();  // (the count first, then the look: base/bell.hpp)
        if (box_.begun() != begun_) break;
        const u64 now = base::now_ns();
        if (now < due_ns && workers_.in_flight() != 0 && workers_.ready()) {
            workers_.poll(due_ns);
            continue;
        }
        bell.sleep(seen, now < due_ns ? due_ns - now : 250 * base::kNsPerMs);
    }
    begun_ = box_.begun();
    box_.set_loop(begun_);  // (what this game mails from here on is this loop's)
}

// The server stops - `/stop` was run here, which the hub is told now, or the hub has said so.
// Whoever the hub was handing over when it heard is this game's all the same: the hub says when
// nobody more comes (MailKind::kStop, its last word), and who came is turned away.
void Game::stop_with_the_hub() {
    if (!hub_stop_) box_.send(kHub, MailKind::kStopAsked);
    box_.flush();
    led_ = false;  // (everything is read)
    base::Bell& bell = box_.bell();
    for (;;) {
        const u32 seen = bell.seen();
        read_mail();
        if (hub_stop_) break;
        bell.sleep(seen, 50 * base::kNsPerMs);
    }
    for (const auto& t : arrivals_) turn_away(*t, "Server closed");
    arrivals_.clear();
}

void Game::drain(u32 ri) {
    net::Reactor& r = *reactors_[ri];
    base::ByteBuf* b;
    while (r.recycled(owner_).pop(b)) pool_.put(b);

    base::SpscBytes& in = r.inbound(owner_);
    const u8* rec;
    u32 n;
    while (in.front(rec, n)) {
        InHeader h;
        std::memcpy(&h, rec, sizeof h);
        const u8* payload = rec + sizeof h;
        const u32 plen = n - static_cast<u32>(sizeof h);
        if (LIKELY(h.kind == InKind::Packet)) {
            const u32 pi = slot_to_player_[ri][h.slot];
            if (LIKELY(pi != kNone && players_[pi].gen == h.gen)) {
                on_packet(pi, payload, plen);
            } else if (UNLIKELY(!routed_.none()) && routed_.packet({ri, h.slot, h.gen}, payload, plen) == Routed::Kept::kFull) {
                // Nobody's - a player that was put out - or of one on its way here, for whom it is
                // kept: and one that sends more than is kept is closed, as one that fills a ring is.
                LOG_WARN("a connection sent too much before its player was here: it is closed");
                post(ri, {h.slot, h.gen, OutKind::SendClose, 0, nullptr});
            }
        } else if (h.kind == InKind::Routed) {
            routed_.begin({ri, h.slot, h.gen});  // the connection is this game's: its player follows by mail, or is here
        } else if (h.kind == InKind::Leave) {
            on_leave(ri, h);
        }
        in.pop(n);
    }
    in.release();
}

u64 Game::flush() {
    // Encrypt all streams that have output, interleaved 8 at a time, then hand the buffers over.
    jobs_.clear();
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        Player& p = players_[pi];
        if (out_[pi]->len && p.encrypted) jobs_.push_back({&p.enc, out_[pi]->data, out_[pi]->len});
    }
    if (!jobs_.empty()) crypto::cfb8_encrypt_batch(jobs_);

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
void Game::turn_away(const Traveller& t, std::string_view reason) {
    base::ByteBuf* b = nullptr;
    if (!reason.empty()) {
        b = pool_.get(256);
        write_packet(*b, t.transport.threshold, cb::Disconnect{reason});
        if (t.transport.encrypted) {
            crypto::Cfb8 enc = t.transport.enc;
            enc.encrypt(b->data, b->len);
        }
        b->tag = net::buf_tag(owner_);
    }
    post(t.conn.reactor, {t.conn.slot, t.conn.gen, OutKind::SendClose, 0, b});
    box_.send_as(kHub, MailKind::kLeft, Left{t.seat, t.conn});
}

// Those the hub handed over become players, in the order they came to the server in.
void Game::admit_arrivals() {
    for (const auto& t : arrivals_) admit(*t);
    arrivals_.clear();
}

void Game::admit(Traveller& t) {
    Strays kept;  // what its connection sent this game while its player was on the way
    routed_.take(t.conn, kept);
    if (t.closed || kept.left) {
        // Gone before anybody held it: it never was a player. The slot is this game's to give back.
        post(t.conn.reactor, {t.conn.slot, t.conn.gen, OutKind::Release, 0, nullptr});
        box_.send_as(kHub, MailKind::kLeft, Left{t.seat, t.conn});
        return;
    }
    if (t.strays.full || kept.full) return turn_away(t, {});  // it sent more than is kept for one who is no player yet
    JoinInfo info;
    if (!decode_join(t.join.data(), static_cast<u32>(t.join.size()), info)) return turn_away(t, "Internal error");
    // PlayerList.loadPlayerData. A file that cannot be read is not half taken: the player starts
    // anew, and the file is replaced when it is next saved.
    PlayerData data;
    const bool has_data = t.has_file && read_player(t.file, data);
    if (t.has_file && !has_data) LOG_WARN("what is kept of %s cannot be read: it joins as a new player", info.name.c_str());
    finish_join(t, info, has_data ? &data : nullptr);
    // What it sent before it was a player here, in the order it sent it: what the hub read of it,
    // then what this game did.
    run_strays(t.conn, t.strays);
    run_strays(t.conn, kept);
}

void Game::run_strays(ConnId conn, const Strays& strays) {
    strays.each([&](const u8* body, u32 n) {
        // (A packet may put its player out: what it sent behind that is nobody's.)
        const u32 pi = slot_to_player_[conn.reactor][conn.slot];
        if (pi == kNone || players_[pi].gen != conn.gen) return false;
        on_packet(pi, body, n);
        return true;
    });
}

// The hub wants these out: somebody logs in under the profile of one that is here. One that left
// by itself meanwhile has been reported, which is all the hub waits for.
void Game::run_hub_kicks() {
    for (const HubKick& k : hub_kicks_) {
        const u32 pi = slot_to_player_[k.conn.reactor][k.conn.slot];
        if (pi != kNone && players_[pi].gen == k.conn.gen) kick(pi, k.reason);
    }
    hub_kicks_.clear();
}

// `saved`: what is kept of this player from its last visit, null for a first one. Its seat - its
// slot in every entity table, the id its client is told - is the one the hub gave it.
void Game::finish_join(const Traveller& t, JoinInfo& j, PlayerData* saved) {
    const u32 ri = t.conn.reactor, seat = t.seat;
    const u32 pi = static_cast<u32>(players_.size());
    players_.emplace_back();
    Player& p = players_[pi];
    p.reactor = ri;
    p.slot = t.conn.slot;
    p.gen = t.conn.gen;
    p.uuid = j.uuid;
    p.name = std::move(j.name);
    {
        std::vector<ProfileProperty> props;
        for (const auto& pr : j.props) props.push_back({pr.name, pr.value, pr.signature});
        p.profile_wire.resize(profile_wire_bound(p.name, props) + base::ByteBuf::kSlack);
        const u8* end = put_profile_wire(p.profile_wire.data(), p.uuid, p.name, props);
        p.profile_wire.resize(static_cast<usize>(end - p.profile_wire.data()));
    }
    p.enc = t.transport.enc;
    p.encrypted = t.transport.encrypted != 0;
    p.threshold = t.transport.threshold;
    p.keepalive_sent_ns = base::now_ns();  // first keep-alive one interval from now
    p.last_action_ms = tick_ms_;           // (new ServerPlayer: "lastActionTime = Util.getMillis()")
    p.loaded_at_tick = tick_ + kClientLoadTimeoutTicks;
    if (const u32 op = find_op(p.uuid); op != kNone) p.level = ops_[op].level;  // MinecraftServer.getProfilePermissions
    p.saved_tick = tick_;
    // ServerPlayer.calculateGameModeForNewPlayer: the forced mode, or the one it had, or the
    // default. (What it flew as is set below, when the rest of its file is taken.)
    p.mode = default_mode_;
    if (saved && saved->mode >= 0 && !s_.force_gamemode) {
        p.mode = static_cast<GameType>(saved->mode);
        p.prev_mode = saved->prev_mode;
    }
    // ServerPlayer.load: where it was and how it looked about, or the world's spawn and the way
    // one faces there (PrepareSpawnTask: "new Vec2(respawnData.yaw(), respawnData.pitch())").
    const double x = saved ? saved->x : spawn_[0], y = saved ? saved->y : spawn_[1], z = saved ? saved->z : spawn_[2];
    const float yaw = saved ? saved->yaw : world_spawn_.yaw, pitch = saved ? saved->pitch : world_spawn_.pitch;
    // The entity: a player's row in the entity table is its index here (the store keeps players
    // in front). Whoever is near is shown it by the tracker at the end of this tick, after the
    // tab-list entry below - a client drops an add_entity for a player it has no entry for.
    entity::Store::Moves moved;
    const u32 ei = tracker_.spawn(entity_type::kPlayer, true, p.uuid, x, y, z, yaw, pitch, moved, seat);
    DCHECK(ei == pi && ents_.slot[pi] == seat);
    (void)ei;
    if (const u32 slot = ents_.slot[pi]; slot < movers_.size()) movers_[slot] = {};  // (whose slot it was is gone)
    enter_push_grid(ents_.slot[pi], x, z, entity_type::kInfo[entity_type::kPlayer].width);
    movers_[ents_.slot[pi]].born = entity_tick_;
    ents_.set_skin_parts(pi, j.skin_parts);  // ServerPlayer.updateOptions
    ents_.set_main_hand(pi, j.main_hand);
    pcx_.push_back(chunk_of(x));
    pcz_.push_back(chunk_of(z));
    // ChunkMap.getPlayerViewDistance: what the client asked for, within 2 and the server's own.
    pview_.push_back(std::min<i32>(std::max<i32>(j.view_distance, 2), static_cast<i32>(s_.view_distance)));
    tracker_.set_view_distance(pi, static_cast<u32>(pview_[pi]));
    senders_.emplace_back();
    ack_.push_back(-1);
    chat_index_.push_back(0);
    chat_visibility_.push_back(j.chat_visibility);
    // Its attributes are looked at with its first tick (ServerPlayer.tick: how far it reaches;
    // LivingEntity.aiStep: its speed).
    dirty_.push_back(kAttrDirty | kAttrFresh);
    out_.push_back(pool_.get(kOutInitial));
    slot_to_player_[ri][t.conn.slot] = pi;
    if (saved) {
        if (saved->on_ground) ents_.flags[pi] |= entity::flag::kOnGround;
        p.flying = saved->flying;
        for (u32 i = 0; i < inv::kSize; ++i) p.menu.inv.items[i] = std::move(saved->items[i]);
        for (u32 i = 0; i < Chest::kSlots; ++i) p.ender[i] = std::move(saved->ender[i]);
        p.menu.inv.selected = saved->selected;
        // LivingEntity.readAdditionalSaveData: the attributes it had (read_player has seen that
        // they can be read) - and Player's, after it: "getAttribute(MOVEMENT_SPEED).setBaseValue(
        // abilities.getWalkingSpeed())", so the base of a player's speed is its abilities'
        // 0.1f again with every visit. A modifier on it stays.
        Reader kept(saved->attributes.data(), saved->attributes.size());
        if (!saved->attributes.empty()) ents_.attrs.load(ents_.slot[pi], kept);
        ents_.attrs.set_base(ents_.slot[pi], entity::attr::kMovementSpeed, static_cast<double>(0.1f));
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
    if (saved) p.food = saved->food;  // FoodData.readAdditionalSaveData
    if (saved) {                      // Player.readAdditionalSaveData: XpP, XpLevel, XpTotal, XpSeed, Score
        p.xp.level = saved->xp_level, p.xp.progress = saved->xp_progress, p.xp.total = saved->xp_total;
        // "if (enchantmentSeed == 0) enchantmentSeed = random.nextInt()" - of a file; a player that is new has 0
        p.enchant_seed = saved->enchant_seed != 0 ? saved->enchant_seed : static_cast<i32>(static_cast<u32>(random()));
        ents_.set_score(pi, saved->score);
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
            const bool there = std::any_of(shot_slots_.begin(), shot_slots_.end(),
                                           [&](u32 slot) { return ents_.uuid[ents_.by_slot(slot)] == pearl.uuid; });
            if (there || ents_.full()) continue;
            const u32 slot = add_shot(entity_type::kEnderPearl, pearl.uuid, pearl.pos[0], pearl.pos[1], pearl.pos[2],
                                      pearl.velocity, pearl.yaw, pearl.pitch, std::move(pearl.item), pi);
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
    std::string_view dims[kDimensionCount];
    for (u32 d = 0; d < kDimensionCount; ++d) dims[d] = kDimensions[d].name;
    cb::Login login{};
    login.entity_id = ents_.net_id(pi);
    login.dimensions = dims;
    login.max_players = s_.max_players;
    login.view_distance = s_.view_distance;
    login.simulation_distance = s_.simulation_distance;
    login.show_death_screen = true;
    login.dimension_type = dim_.type;
    login.dimension = dim_.name;
    login.game_mode = static_cast<u8>(p.mode);
    login.previous_game_mode = p.prev_mode;
    login.hashed_seed = static_cast<u64>(worldgen::obfuscate_seed(info_.seed));  // BiomeManager.obfuscateSeed
    login.is_flat = info_.flat;  // (ServerLevel.isFlat: "server.getWorldData().isFlatWorld()" - of the world, in every level)
    login.sea_level = static_cast<u32>(generator_.sea_level());  // a VarInt; -63 for the flat generator
    login.online_mode = s_.online_mode;
    login.enforces_secure_chat = false;
    send(pi, login);
    send(pi, cb::ChangeDifficulty{static_cast<u8>(difficulty_)});

    ents_.set_shared_flag(pi, entity::shared_flag::kInvisible, p.spectator());  // updateInvisibilityStatus
    if (p.spectator()) ents_.flags[pi] |= entity::flag::kSpectator;
    send(pi, cb::PlayerAbilities{p.abilities().flags});
    send(pi, cb::SetHeldSlot{p.menu.inv.selected});
    // What a client's screens ask about recipes: which items a furnace takes (the shift-click
    // it predicts), and so on. The recipe book stays empty: nothing is unlocked.
    out(pi).append(recipes_frame_.data, recipes_frame_.len);
    send_permission_level(pi);  // its permission level, and the commands it may use
    // "Steve joined the game", to those who are here: vanilla says it before the newcomer is
    // one of the players it speaks to.
    broadcast_system(Text::translatable("multiplayer.player.joined").arg(display_name(pi)).color(text::Color::kYellow), pi);

    p.teleport_id = 1;
    p.awaiting_teleport = true;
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
    }
    const cb::PlayerInfoEntry self{p.profile_wire, static_cast<u8>(p.mode), true, 0};
    broadcast(cb::PlayerInfoAdd{{&self, 1}});
    report_roster(pi, RosterWord::kArrived);

    send_clocks(pi);  // PlayerList.sendLevelInfo: every clock, then the spawn, then the rain if there is any
    send(pi, spawn_position());
    send_weather(pi);
    send(pi, cb::GameEvent{cb::GameEvent::kLevelChunksLoadStart, 0});
    // ServerTickRateManager.updateJoiningPlayer, at the end of sendLevelInfo: how fast the world
    // ticks, whether it stands still, and how many ticks it is still to step.
    send(pi, cb::TickingState{rate_.rate, rate_.frozen});
    send(pi, cb::TickingStep{static_cast<u32>(rate_.frozen_ticks_to_run)});
    // ServerLevel.addNewPlayer -> ChunkMap.updatePlayerStatus: the view is the player's from here
    // on. Its chunks go out batch by batch, from the end of this tick on (send_chunks).
    apply_view(pi, pcx_[pi], pcz_[pi], pview_[pi]);
    send_active_effects(pi);  // PlayerList.sendActivePlayerEffects
    // ServerPlayer.initInventoryMenu: the whole menu.
    p.menu.send_all(out(pi), p.threshold);
    update_sleeping_player_list();  // ServerLevel.EntityCallbacks.onTrackingStart
}

// PlayerList.respawn(player, keepAllPlayerData: false, KILLED), with what handleClientCommand
// does around it: who died is a new player in the old one's place - the same entity id, the game
// mode it had, the bases of its attributes; nothing else of what it was. Its client makes a new
// level of the `respawn` packet, so everything it was shown is forgotten here too: the entities
// (Tracker::vanish, when it was taken out of the level), the chunks of its view (restart_view).
// It stands beside its bed, or where a command said - or where a newcomer does: the world's spawn
// is one block (vanilla draws a spot around it).
void Game::respawn(u32 pi) {
    // findRespawnPositionAndUseSpawnBlock, before anything: where it comes back to - the bed it last
    // lay down in or the place a command said, if that is still one, else where a newcomer stands.
    // The blocks there are asked: a place whose chunks are not in the world waits for them
    // (vanilla loads them where it stands; here a worker does, and the player's tick asks again).
    // (TeleportTransition.createDefault, missingRespawnBlock: turned as the world's spawn says.)
    double place[3] = {spawn_[0], spawn_[1], spawn_[2]};
    float place_yaw = world_spawn_.yaw, place_pitch = world_spawn_.pitch;
    bool missing_respawn_block = false;
    // A place in another dimension is not come back to yet (step 5 of docs/conventions/dimensions.md:
    // nobody crosses): it is kept, and the player comes back where a newcomer of this dimension would.
    if (players_[pi].respawn.set && players_[pi].respawn.dimension == dimension_) {
        if (!respawn_chunks_ready(players_[pi].respawn.pos)) {
            players_[pi].respawn_waiting = true;
            return;
        }
        // (PlayerList.respawn: "if (!missingRespawnBlock) copyRespawnPosition" - a place that is none is forgotten.)
        if (!find_respawn_place(players_[pi].respawn, place, place_yaw, place_pitch)) {
            missing_respawn_block = true;
            players_[pi].respawn = {};
        }
    }
    players_[pi].respawn_waiting = false;
    if (!(ents_.flags[pi] & entity::flag::kGone)) player_gone(pi);  // ServerLevel.removePlayerImmediately, if it died just now
    effects_of_the_dead(pi, false);                                 // (remove(DISCARDED), then: no effect makes anything of that)
    const u32 slot = ents_.slot[pi];
    Player& p = players_[pi];
    Mover& mv = movers_[slot];
    // ---- a new ServerPlayer, restoreFrom(old, false)
    if (UNLIKELY(!maps_.empty())) leave_maps(pi);  // (a map it kept is one it begins to carry)
    p.flying = (abilities_of(p.mode, false).flags & Abilities::kFlying) != 0;
    send(pi, cb::PlayerAbilities{p.abilities().flags});  // onUpdateAbilities
    // AttributeMap.assignBaseValues: the instances it had, each with its base and nothing on it.
    for (u64 touched = ents_.attrs.touched(slot); touched; touched &= touched - 1) {
        const u32 a = static_cast<u32>(std::countr_zero(touched));
        change_attribute(pi, a, [&](entity::Attributes& at, u32 s) {
            std::vector<std::string> ids;
            at.each_modifier(s, a, false, [&](std::string_view id, double, u32) { ids.emplace_back(id); });
            for (const std::string& id : ids) at.remove_modifier(s, a, id);
            at.resync(s, a);
        });
    }
    mv.vitals = {};
    mv.body = {};
    mv.body.fire_ticks = -20;  // Entity.remainingFireTicks: -getFireImmuneTicks()
    mv.born = entity_tick_;
    mv.attr_update = false;
    p.mining = {};  // (a new ServerPlayerGameMode: what it was breaking it breaks no more)
    p.leg_count = 0, p.climbed = 0;
    p.known[0] = p.known[1] = p.known[2] = 0;
    p.combat.clear();
    p.taking_damage = p.in_combat = false;
    p.shift = false;
    p.in_water = p.eyes_in_water = false;
    p.sent_health = -1.0f;  // lastSentHealth
    p.food = {};            // a new FoodData: death keeps nothing of what it ate
    // ServerPlayer.restoreFrom: its experience and its score are the old player's only where the
    // rule keep_inventory holds (as it is made: it does not) or it was a spectator.
    if (!p.spectator()) {
        p.xp = {};
        ents_.set_score(pi, 0);
    }
    p.take_xp_delay = 0;
    p.sent_food = -1;  // lastSentFood
    p.sent_saturation_zero = true;
    p.ticks = 0;
    p.sleep_counter = 0;
    p.use = {};  // (a new LivingEntity uses nothing, and has no cooldowns: its client is not told they ended)
    p.cooldowns.clear();
    ents_.set_living_flags(pi, 0);
    ents_.set_air(pi, ents_.max_air(pi));
    ents_.set_frozen(pi, 0);
    ents_.make_cold(pi).fire = 0;
    ents_.make_cold(pi).absorption = 0.0f;  // (a new entity's, like its flags below: nobody is told it changed)
    ents_.make_cold(pi).bits &= static_cast<u16>(~entity::cold::kEffectAmbience);
    set_health(pi, max_health(pi));
    // Its inventory fell where it died (Player.dropEquipment); a spectator's, which drops nothing, stays.
    if (!p.spectator()) p.menu.inv.selected = 0;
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
    ents_.vx[pi] = ents_.vy[pi] = ents_.vz[pi] = 0.0;
    ents_.yaw[pi] = ents_.head_yaw[pi] = place_yaw;
    ents_.pitch[pi] = place_pitch;
    tracker_.created_with_velocity(pi);  // (a new ServerEntity: no velocity anybody was told)
    // "Your home bed was missing or obstructed", which its client says of this event.
    if (missing_respawn_block) send(pi, cb::GameEvent{cb::GameEvent::kNoRespawnBlockAvailable, 0});
    cb::Respawn packet{};
    packet.dimension_type = dim_.type;
    packet.dimension = dim_.name;
    packet.hashed_seed = static_cast<u64>(worldgen::obfuscate_seed(info_.seed));
    packet.game_mode = static_cast<u8>(p.mode);
    packet.previous_game_mode = p.prev_mode;
    packet.is_flat = info_.flat;
    packet.has_death = p.has_death_pos;
    packet.death_dimension = kDimensions[p.death_dimension].name;
    packet.death_pos = p.death_pos;
    packet.sea_level = static_cast<u32>(generator_.sea_level());
    packet.data_to_keep = 0;
    send(pi, packet);
    ++p.teleport_id;  // connection.teleport
    p.awaiting_teleport = true;
    send(pi, cb::PlayerPosition{p.teleport_id, x, y, z, 0, 0, 0, place_yaw, place_pitch, 0});
    send(pi, spawn_position());
    send(pi, cb::ChangeDifficulty{static_cast<u8>(difficulty_)});
    send_experience(pi);            // (the new player's: none)
    p.sent_xp = Player::kXpUnsent;  // restoreFrom: "lastSentExp = -1" - its first tick tells it once more
    // (sendActivePlayerEffects: one that died has none. No post effects.)
    send_clocks(pi);  // sendLevelInfo: the clocks, the spawn once more, the rain, the level begins to load, how it ticks
    send(pi, spawn_position());
    send_weather(pi);
    send(pi, cb::GameEvent{cb::GameEvent::kLevelChunksLoadStart, 0});
    send(pi, cb::TickingState{rate_.rate, rate_.frozen});
    send(pi, cb::TickingStep{static_cast<u32>(rate_.frozen_ticks_to_run)});
    send_permission_level(pi);
    // ServerLevel.addRespawnedPlayer: seen again, and shown the world around it anew.
    ents_.flags[pi] = static_cast<u16>((ents_.flags[pi] & ~entity::flag::kGone) | entity::flag::kMoved);
    enter_push_grid(slot, x, z, entity_type::kInfo[entity_type::kPlayer].width);
    restart_view(pi, chunk_of(x), chunk_of(z));
    p.menu.send_all(out(pi), p.threshold);  // initInventoryMenu
    dirty_[pi] |= kAttrDirty | kAttrFresh | kEquipDirty;
    // restartClientLoadTimerAfterRespawn: it waits no more, and nothing hurts it until its client has its level.
    p.dead = false;
    p.loaded_at_tick = tick_ + kClientLoadTimeoutTicks;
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

void Game::kick(u32 pi, std::string_view reason) {
    Player& p = players_[pi];
    LOG_INFO("%s kicked: %.*s", p.name.c_str(), static_cast<int>(reason.size()), reason.data());
    send(pi, cb::Disconnect{reason});
    base::ByteBuf* b = out_[pi];
    if (p.encrypted) p.enc.encrypt(b->data, b->len);
    b->tag = net::buf_tag(owner_);
    post(p.reactor, {p.slot, p.gen, OutKind::SendClose, 0, b});
    out_[pi] = pool_.get(kOutInitial);
    remove_player(pi);  // the reactor still owns the socket until its Leave record arrives
}

void Game::remove_player(u32 pi) {
    Player& p = players_[pi];
    const Uuid uuid = p.uuid;
    slot_to_player_[p.reactor][p.slot] = kNone;
    // removePlayerFromWorld: "Steve left the game" first.
    broadcast_system(Text::translatable("multiplayer.player.left").arg(display_name(pi)).color(text::Color::kYellow), pi);
    // PlayerList.remove: the player is saved, then taken out of the level - and Player.remove
    // takes its menus away: what was on a cursor or in a crafting grid falls where it stood,
    // and a chest loses an opener.
    // (ServerPlayer.disconnect, before it: who slept is beside its bed again, and the bed is free.)
    if (UNLIKELY(sleeping(pi))) stop_sleep_in_bed(pi, true, false);
    // The hub is told: it writes what is kept of the player - one owner of the file, so that whoever
    // comes back under this profile reads what was written - and the seat is free when it has heard.
    box_.send_as(kHub, MailKind::kLeft, Left{ents_.slot[pi], {p.reactor, p.slot, p.gen}}, {}, save_player(pi));
    // "for (ThrownEnderpearl pearl : player.getEnderPearls()) pearl.setRemoved(UNLOADED_WITH_PLAYER)": its pearls
    // leave with it - they are in its file - and are in the air again when it comes back.
    if (UNLIKELY(!shot_slots_.empty())) {
        for (usize i = shot_slots_.size(); i-- > 0;) {
            const Shot& s = shots_[shot_slots_[i]];
            if (s.kind == kShotPearl && s.has_owner && s.owner_uuid == uuid) remove_shot(shot_slots_[i]);
        }
    }
    if (UNLIKELY(!maps_.empty())) leave_maps(pi);  // (it is the holder of no map: one that comes back is told everything anew)
    const bool chest_open = p.menu.kind() == Menu::Kind::kChest;
    p.menu.leave(effects_);
    apply_effects(pi);
    if (chest_open && p.open_counted) {
        for (const u32 chest : p.open_data)
            if (chest != kNone && chests_[chest].alive) chest_closed(chest);
    }

    const bool had_view = senders_[pi].has_view;
    const i32 view_x = pcx_[pi], view_z = pcz_[pi], view = pview_[pi];
    if (had_view) move_simulation(true, pcx_[pi], pcz_[pi], false, 0, 0);  // DistanceManager.removePlayer

    // PlayerList.remove: the entity goes first - whoever saw it gets remove_entities - then the
    // tab-list entry. The store fills the row with its last player, as we do with ours below.
    const u32 last = static_cast<u32>(players_.size()) - 1;
    leave_push_grid(ents_.slot[pi]);
    entity::Store::Moves moved;
    tracker_.despawn(pi, out_.data(), moved);
    DCHECK(pi == last ? (moved.n == 0 || moved.m[0].from > last) : (moved.m[0].from == last && moved.m[0].to == pi));
    pool_.put(out_[pi]);
    if (pi != last) {
        players_[pi] = std::move(players_[last]);
        pcx_[pi] = pcx_[last];
        pcz_[pi] = pcz_[last];
        pview_[pi] = pview_[last];
        senders_[pi] = senders_[last];
        ack_[pi] = ack_[last];
        chat_index_[pi] = chat_index_[last];
        chat_visibility_[pi] = chat_visibility_[last];
        dirty_[pi] = dirty_[last];
        out_[pi] = out_[last];
        slot_to_player_[players_[pi].reactor][players_[pi].slot] = pi;
    }
    players_.pop_back();
    pcx_.pop_back();
    pcz_.pop_back();
    pview_.pop_back();
    senders_.pop_back();
    ack_.pop_back();
    chat_index_.pop_back();
    chat_visibility_.pop_back();
    dirty_.pop_back();
    out_.pop_back();
    if (had_view) forget_view(view_x, view_z, view);
    broadcast(cb::PlayerInfoRemove{uuid});  // (the other games' players: by the hub's word that it is gone - hear_roster)
    update_sleeping_player_list();          // ServerLevel.EntityCallbacks.onTrackingEnd
}

// What is kept of a player, as its file holds it (write_player) - or nothing, where the file holds
// these very bytes already.
std::unique_ptr<Bytes> Game::save_player(u32 pi) {
    if (!keeps_players()) return nullptr;
    Player& p = players_[pi];
    p.saved_tick = tick_;
    PlayerData d;
    d.dimension = static_cast<u8>(dimension_);
    d.x = ents_.x[pi];
    d.y = ents_.y[pi];
    d.z = ents_.z[pi];
    d.yaw = ents_.yaw[pi];
    d.pitch = ents_.pitch[pi];
    d.on_ground = ents_.flags[pi] & entity::flag::kOnGround;
    d.flying = p.flying;
    d.mode = static_cast<i8>(p.mode);
    d.prev_mode = p.prev_mode;
    d.selected = p.menu.inv.selected;
    for (u32 i = 0; i < inv::kSize; ++i) d.items[i] = p.menu.inv.items[i];
    for (u32 i = 0; i < Chest::kSlots; ++i) d.ender[i] = p.ender[i];
    player_scratch_.clear();
    ents_.attrs.save(ents_.slot[pi], player_scratch_);  // (borrowed for a moment: AttributeMap.pack)
    d.attributes.assign(player_scratch_.data, player_scratch_.data + player_scratch_.len);
    d.health = health(pi);
    d.food = p.food;
    d.absorption = ents_.absorption(pi);
    d.sleep_counter = p.sleep_counter;
    d.xp_level = p.xp.level, d.xp_progress = p.xp.progress, d.xp_total = p.xp.total, d.score = ents_.score(pi);
    d.enchant_seed = p.enchant_seed;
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
        if (s.kind != kShotPearl || !s.has_owner || !(s.owner_uuid == p.uuid)) continue;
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

// PlayerList.saveAll, spread out: one player a tick is looked at, and saved when its last save
// is autosave-seconds old. (The cold Player is touched for one of them, not for all.)
void Game::autosave_players() {
    if (players_.empty() || !keeps_players()) return;
    if (++autosave_at_ >= players_.size()) autosave_at_ = 0;
    if (tick_ - players_[autosave_at_].saved_tick < ticks_of(s_.autosave_seconds)) return;
    const Uuid uuid = players_[autosave_at_].uuid;
    if (std::unique_ptr<Bytes> bytes = save_player(autosave_at_))
        box_.send_as(kHub, MailKind::kSave, Save{uuid.hi, uuid.lo}, {}, std::move(bytes));
}

// ---------------------------------------------------------------------------- what everyone hears

// The packet that was just framed into scratch_ and given to this game's players is for the players
// of the other games too: the hub passes the same bytes on (server/everyone.hpp).
void Game::tell_everyone(Tell::Audience audience) {
    if (UNLIKELY(sizeof(Tell) + scratch_.len > Mail::kMaxBytes)) {
        LOG_WARN("a packet of %u bytes for everyone is not passed on to the other dimensions: more than a record holds",
                 scratch_.len);
        return;
    }
    box_.send_as(kHub, MailKind::kTell, Tell{audience}, {scratch_.data, scratch_.len});
}

// What another game told its players and everyone else is to be told: the same bytes, to whoever
// of this game's players it is for.
void Game::hear_tell(std::span<const u8> record) {
    Tell tell;
    if (record.size() <= sizeof tell) return;
    std::memcpy(&tell, record.data(), sizeof tell);
    const std::span<const u8> frame = record.subspan(sizeof tell);
    constexpr u8 kFull = sb::ClientInformation::kChatFull, kHidden = sb::ClientInformation::kChatHidden;
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        const u8 chat = chat_visibility_[pi];
        if (tell.audience == Tell::kChatShown && chat == kHidden) continue;
        if (tell.audience == Tell::kChatFull && chat != kFull) continue;
        if (tell.audience == Tell::kOperators && (chat == kHidden || find_op(players_[pi].uuid) == kNone)) continue;
        out(pi).append(frame.data(), frame.size());
    }
}

// A chat message of a player of another game: everything of player_chat behind the count the
// server keeps for each recipient, which this game keeps for its own (deliver_chat).
void Game::hear_chat(std::span<const u8> tail) {
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (chat_visibility_[pi] != sb::ClientInformation::kChatFull) continue;
        frame_stored(out(pi), s_.compression_threshold, cb::PlayerChatTail::kId, chat_index_[pi]++, tail);
    }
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
    if (what != RosterWord::kArrived) return box_.send_as(kHub, MailKind::kRoster, w);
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
        case RosterWord::kGone: broadcast(cb::PlayerInfoRemove{row->uuid}); break;
        case RosterWord::kMode: broadcast(cb::PlayerInfoGameMode{row->uuid, row->mode}); break;
        default: break;  // (a latency: what the next newcomer is told)
    }
}

// ---------------------------------------------------------------------------- what the server is set to

// This game has changed its copy of a setting: the hub is told, and tells every game (server/setting.hpp).
void Game::tell_hub(Setting setting, i64 value) { tell_hub(setting, {reinterpret_cast<const u8*>(&value), sizeof value}); }

void Game::tell_hub(Setting setting, std::span<const u8> value, Uuid key) {
    SetHeader h{};
    h.setting = setting;
    h.from = static_cast<u8>(owner_);
    h.key_hi = key.hi, h.key_lo = key.lo;
    box_.send_as(kHub, MailKind::kSet, h, value);
    unheard_.changed(setting, key.hi, key.lo);
}

// The hub's word of a setting: what another game changed is changed here, and this game's players
// are told what that game's were. This game's own changes come back too, and are only counted.
void Game::hear_setting(std::span<const u8> record) {
    SetHeader h;
    if (record.size() < sizeof h) return;
    std::memcpy(&h, record.data(), sizeof h);
    // (Every change of a clock is counted, this game's own too: what its owner says of it later is
    // weighed by how many it had heard - ClockSync.)
    if (h.setting == Setting::kClock && h.key_lo < kClocks) ++clock_changes_[h.key_lo];
    if (!unheard_.heard(h.setting, h.key_hi, h.key_lo, h.from == owner_)) return;
    const std::span<const u8> value = record.subspan(sizeof h);
    switch (h.setting) {
        case Setting::kClock: {  // ServerClockManager.modifyClock, in another game: everyone is told of the clock
            ClockWord word;
            if (value.size() != sizeof word || h.key_lo >= kClocks) break;
            std::memcpy(&word, value.data(), sizeof word);
            const u32 clock = static_cast<u32>(h.key_lo);
            clocks_[clock] = {word.total_ticks, word.partial_tick, word.rate, word.paused != 0};
            const cb::SetTime::Clock one = clock_state(clock);
            broadcast(cb::SetTime{static_cast<i64>(time_), {&one, 1}});
            update_sky_brightness();
            break;
        }
        case Setting::kWeather: {  // MinecraftServer.setWeatherParameters, typed where there is no weather
            WeatherWord word;
            if (value.size() != sizeof word || !has_weather_) break;
            std::memcpy(&word, value.data(), sizeof word);
            weather_ = {word.clear_time, word.rain_time, word.thunder_time, word.raining != 0, word.thundering != 0};
            break;
        }
        case Setting::kWorldSpawn:
            if (value.size() != sizeof world_spawn_) break;
            std::memcpy(&world_spawn_, value.data(), sizeof world_spawn_);
            broadcast(spawn_position());
            place_spawn();
            break;
        case Setting::kOperator: {
            OpValue op;
            if (value.size() < sizeof op) break;
            std::memcpy(&op, value.data(), sizeof op);
            apply_op({h.key_hi, h.key_lo}, {reinterpret_cast<const char*>(value.data()) + sizeof op, value.size() - sizeof op},
                     op);
            break;
        }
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
    const bool on = value != 0;
    switch (setting) {
        case Setting::kDifficulty:  // MinecraftServer.setDifficulty: everyone is told
            difficulty_ = static_cast<Difficulty>(value);
            broadcast(cb::ChangeDifficulty{static_cast<u8>(difficulty_)});
            break;
        case Setting::kDefaultGameMode:  // ...and, where the mode is forced, what everyone is (enforceGameTypeForPlayers)
            default_mode_ = static_cast<GameType>(value);
            if (s_.force_gamemode)
                for (u32 pi = 0; pi < players_.size(); ++pi) set_game_mode(pi, default_mode_);
            break;
        case Setting::kIdleTimeout: idle_timeout_ = static_cast<i32>(value); break;
        case Setting::kNaturalHealthRegeneration: natural_regeneration_ = on; break;
        case Setting::kAdvanceWeather: advance_weather_ = on; break;
        case Setting::kPlayersSleepingPercentage: sleeping_percentage_ = static_cast<i32>(value); break;
        case Setting::kRandomTickSpeed: random_tick_speed_ = static_cast<i32>(value); break;
        case Setting::kFireSpreadRadiusAroundPlayer: fire_spread_radius_ = static_cast<i32>(value); break;
        case Setting::kCommandBlocksWork: command_blocks_work_ = on; break;
        case Setting::kCommandBlockOutput: command_block_output_ = on; break;
        case Setting::kSendCommandFeedback: send_command_feedback_ = on; break;
        case Setting::kLogAdminCommands: log_admin_commands_ = on; break;
        case Setting::kSpawnerBlocksWork: spawner_blocks_work_ = on; break;
        case Setting::kSpawnMobs: spawn_mobs_ = on; break;
        case Setting::kSpawnMonsters: spawn_monsters_ = on; break;
        case Setting::kMaxCommandSequenceLength: max_command_sequence_length_ = static_cast<i32>(value); break;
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
            if (rd.ok) on_move(pi, m, true, false);
            break;
        }
        case sbid::kMovePlayerPosRot: {
            const auto m = sb::MovePlayer::decode_pos_rot(rd);
            if (rd.ok) on_move(pi, m, true, true);
            break;
        }
        case sbid::kMovePlayerRot: {
            const auto m = sb::MovePlayer::decode_rot(rd);
            if (rd.ok) on_move(pi, m, false, true);
            break;
        }
        case sbid::kMovePlayerStatusOnly: {
            const auto m = sb::MovePlayer::decode_status(rd);
            if (rd.ok) on_move(pi, m, false, false);
            break;
        }
        case sbid::kKeepAlive:
            if (rd.be64() == p.keepalive_id && p.keepalive_pending) {
                p.keepalive_pending = false;
                const u32 was = p.latency_ms;
                p.latency_ms = static_cast<u32>((base::now_ns() - p.keepalive_sent_ns) / base::kNsPerMs);
                if (p.latency_ms != was) report_roster(pi, RosterWord::kLatency);  // (what a newcomer elsewhere is told of it)
            }
            break;
        case sbid::kAcceptTeleportation: {
            const auto a = sb::AcceptTeleportation::decode(rd);
            if (rd.ok) on_accept_teleport(pi, a);
            break;
        }
        case sbid::kPingRequest: {
            const u64 t = rd.be64();
            if (rd.ok) send(pi, cb::PlayPong{t});
            break;
        }
        case sbid::kPlayerLoaded: p.loaded_at_tick = 0; break;
        case sbid::kClientCommand: {
            const auto c = sb::ClientCommand::decode(rd);
            if (rd.ok) on_client_command(pi, c);
            break;
        }
        case sbid::kChunkBatchReceived: {
            const auto b = sb::ChunkBatchReceived::decode(rd);
            if (rd.ok) on_chunk_batch_received(pi, b.desired_chunks_per_tick);
            break;
        }
        case sbid::kPlayerInput: {
            const auto in = sb::PlayerInput::decode(rd);
            if (rd.ok && client_loaded(p)) {
                acted(pi);
                p.shift = (in.flags & sb::PlayerInput::kShift) != 0;
                ents_.set_shared_flag(pi, entity::shared_flag::kShiftKeyDown, p.shift);  // Entity.setShiftKeyDown
            }
            break;
        }
        case sbid::kPlayerCommand: {
            const auto c = sb::PlayerCommand::decode(rd);
            if (rd.ok) on_player_command(pi, c);
            break;
        }
        case sbid::kClientInformation: {
            const auto info = sb::ClientInformation::decode(rd);
            if (rd.ok) on_client_information(pi, info);
            break;
        }
        case sbid::kSpectatorAction: {
            const auto a = sb::SpectatorAction::decode(rd);
            if (rd.ok) on_spectator_action(pi, a);
            break;
        }
        case sbid::kTeleportToEntity: {
            const auto t = sb::TeleportToEntity::decode(rd);
            if (rd.ok) on_teleport_to_entity(pi, t.uuid);
            break;
        }
        case sbid::kChangeGameMode: {  // handleChangeGameMode: as the command, of who may use that
            const auto c = sb::ChangeGameMode::decode(rd);
            if (!rd.ok) break;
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
            if (rd.ok) p.flying = (a.flags & sb::PlayerAbilities::kFlying) != 0 && p.may_fly();
            break;
        }
        case sbid::kSetCarriedItem: {  // handleSetCarriedItem
            const auto c = sb::SetCarriedItem::decode(rd);
            if (rd.ok && c.slot >= 0 && c.slot < static_cast<i16>(inv::kHotbarSize)) {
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
            const auto c = sb::SetCreativeModeSlot::decode(rd);
            ItemStack stack;
            // A heavy stack costs the tick thread its reading: more of them than a client may
            // send in a while is refused unread - as a stack that is not read is.
            if (rd.ok && rd.remaining() > item::kHeavyPatchBytes && !admit_heavy(p, static_cast<u32>(rd.remaining()))) {
                LOG_DEBUG("%s sends heavy item stacks too fast, one refused", p.name.c_str());
                on_creative_slot(pi, c.slot, {}, true);
                break;
            }
            const item::Verdict v = rd.ok ? item::read_untrusted(rd, stack) : item::Verdict::kMalformed;
            // Vanilla's decoder throws on such a stack, and on bytes left over behind a good one.
            if (v == item::Verdict::kMalformed || (v == item::Verdict::kOk && !rd.done()))
                kick(pi, "Invalid item stack");
            else
                on_creative_slot(pi, c.slot, std::move(stack), v == item::Verdict::kUnsupported);
            break;
        }
        case sbid::kContainerClick: {
            sb::ContainerClick c;
            sb::ContainerClick::decode(rd, c);
            if (rd.done())
                on_container_click(pi, c);
            else
                kick(pi, "Invalid container click");
            break;
        }
        // What the screens of a game master's blocks send (server/game_master.cpp): one that does not decode - a name that
        // is no identifier, an enum out of range, bytes left over - closes the connection, as vanilla's decoder does.
        case sbid::kSetJigsawBlock: {
            const auto j = sb::SetJigsawBlock::decode(rd);
            if (!rd.done()) return kick(pi, "Invalid jigsaw block");
            on_set_jigsaw_block(pi, j);
            break;
        }
        case sbid::kSetStructureBlock: {
            const auto s = sb::SetStructureBlock::decode(rd);
            if (!rd.done()) return kick(pi, "Invalid structure block");
            on_set_structure_block(pi, s);
            break;
        }
        case sbid::kSetCommandBlock: {
            const auto c = sb::SetCommandBlock::decode(rd);
            if (!rd.done()) return kick(pi, "Invalid command block");
            on_set_command_block(pi, c);  // server/command_blocks.cpp
            break;
        }
        case sbid::kSetCommandMinecart: {
            const auto c = sb::SetCommandMinecart::decode(rd);
            if (!rd.done()) return kick(pi, "Invalid command minecart");
            (void)c;
            on_set_command_minecart(pi);
            break;
        }
        case sbid::kSetTestBlock: {
            const auto t = sb::SetTestBlock::decode(rd);
            if (!rd.done()) return kick(pi, "Invalid test block");
            on_set_test_block(pi, t);
            break;
        }
        case sbid::kTestInstanceBlockAction: {
            const auto t = sb::TestInstanceBlockAction::decode(rd);
            if (!rd.done()) return kick(pi, "Invalid test instance");  // (its error message is the rest: on_test_instance_action)
            on_test_instance_action(pi, t);
            break;
        }
        case sbid::kSetBeacon: {  // (an effect that is no registry's: the packet does not decode)
            const auto b = sb::SetBeacon::decode(rd);
            if (!rd.done()) return kick(pi, "Invalid beacon");
            on_set_beacon(pi, b);
            break;
        }
        case sbid::kRenameItem: {
            const auto n = sb::RenameItem::decode(rd);
            if (rd.done()) on_rename_item(pi, n.name);
            break;
        }
        case sbid::kPlaceRecipe: {  // handlePlaceRecipe: the recipe book is not here, but it is a thing the player did
            sb::PlaceRecipe::decode(rd);
            if (rd.done()) acted(pi);
            break;
        }
        case sbid::kContainerButtonClick: {
            const auto c = sb::ContainerButtonClick::decode(rd);
            if (rd.done()) on_container_button(pi, c);
            break;
        }
        case sbid::kContainerClose: {
            sb::ContainerClose::decode(rd);
            if (rd.ok) on_container_close(pi);
            break;
        }
        case sbid::kContainerSlotStateChanged: {
            const auto s = sb::ContainerSlotStateChanged::decode(rd);
            if (rd.ok) on_container_slot_state(pi, s);
            break;
        }
        case sbid::kPlayerAction: {
            const auto a = sb::PlayerAction::decode(rd);
            if (rd.ok) on_player_action(pi, a);
            break;
        }
        case sbid::kUseItemOn: {
            const auto u = sb::UseItemOn::decode(rd);
            if (rd.ok) on_use_item_on(pi, u);
            break;
        }
        case sbid::kUseItem: {
            const auto u = sb::UseItem::decode(rd);
            if (rd.ok) on_use_item(pi, u);
            break;
        }
        case sbid::kPickItemFromBlock: {
            const auto pk = sb::PickItemFromBlock::decode(rd);
            if (rd.ok) on_pick_block(pi, pk);
            break;
        }
        case sbid::kPickItemFromEntity: {
            const auto pk = sb::PickItemFromEntity::decode(rd);
            if (rd.ok) on_pick_entity(pi, pk);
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
            if (rd.done()) on_command_suggestion(pi, c);
            break;
        }
        case sbid::kChatSessionUpdate:
            // handleChatSessionUpdate, on a server that has no Services key to check a player's
            // key with: "Ignoring chat session ... due to missing Services public key". Its
            // messages then count as unsigned, here as there.
            sb::ChatSessionUpdate::decode(rd);
            break;
        case sbid::kClientTickEnd:
            // handleClientTickEnd: a tick of the client's in which it sent no movement - it moves by nothing
            // (ServerPlayer.lastKnownClientMovement: what a sweep, a spear and a berry bush ask).
            if (rd.done()) {
                if (!p.moved_this_tick) p.known[0] = p.known[1] = p.known[2] = 0;
                p.moved_this_tick = false;
            }
            break;
        case sbid::kDebugSubscriptionRequest: {
            const auto r = sb::DebugSubscriptionRequest::decode(rd, gen::debug_subscription::kCount);
            if (rd.done() && r.ok) on_debug_subscription_request(pi, r);
            break;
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
        default: break;  // not handled yet: the packet is skipped, not an error
    }
}

// ServerGamePacketListenerImpl.tick: who has done nothing for player-idle-timeout minutes is thrown out.
void Game::kick_idle() {
    const u64 allowed = static_cast<u64>(idle_timeout_) * 60'000u;  // TimeUnit.MINUTES.toMillis
    for (u32 pi = static_cast<u32>(players_.size()); pi-- > 0;)     // backwards: kick() swap-removes
        if (tick_ms_ - players_[pi].last_action_ms > allowed) kick(pi, Text::translatable("multiplayer.disconnect.idling"));
}

void Game::keepalives(u64 now) {
    for (u32 pi = static_cast<u32>(players_.size()); pi-- > 0;) {  // backwards: kick() swap-removes
        Player& p = players_[pi];
        if (p.keepalive_pending) {
            if (now - p.keepalive_sent_ns > kKeepAliveTimeoutNs) kick(pi, "Timed out");
        } else if (now - p.keepalive_sent_ns >= kKeepAliveEveryNs) {
            p.keepalive_pending = true;
            p.keepalive_sent_ns = now;
            p.keepalive_id = now / base::kNsPerMs;
            send(pi, cb::KeepAlive{p.keepalive_id});
        }
    }
}

}  // namespace server
