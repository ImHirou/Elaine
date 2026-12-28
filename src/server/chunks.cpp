// SPDX-License-Identifier: GPL-3.0-or-later
// Chunks and the players around them: whose view holds which chunk, when a chunk goes out to a
// client, which chunks have to be in the world for that - and what becomes of one that nobody
// needs any more.
//
// The rules a client can see are vanilla's, read from the 26.3 jar; each function names the
// method it follows:
//   ChunkTrackingView (Positioned, isWithinDistance, difference), ChunkMap.updateChunkTracking /
//   applyChunkTrackingView / isChunkTracked / isChunkOnTrackedBorder / onChunkReadyToSend
//   PlayerChunkSender (markChunkPendingToSend, dropChunk, sendNextChunks, collectChunksToSend,
//   onChunkBatchReceivedByClient), MinecraftServer.tickChildren ("send chunks")
//
// What a client cannot see is this server's own:
//   * Which chunks are loaded. A view's chunks tick, for which the chunks around them are lit,
//     for which the chunks around those are loaded: the view widened by two (kLoadMargin). Vanilla
//     has ticket levels that reach a dozen chunks further; nothing here generates terrain that
//     would need them.
//   * When a chunk leaves. The chunks are walked a few a tick (ChunkMap::scan), all of them in
//     half of chunk-unload-seconds (10 by default); one that the walk has found in nobody's
//     widened view for that long is saved - its blocks and light, the block entities in it, the
//     entities standing in it - and unloaded.
//   * When a chunk that stays is saved: when the same walk finds that it changed and was last
//     written autosave-seconds ago or more (300: vanilla's autosave period, without the wave of
//     writes every five minutes). At most that much is lost if the machine stops.
//   * A frame is deflated by a worker (world::Dimension::frame_if_ready), so a chunk goes out a
//     tick or two after it is due. The order and the pacing are PlayerChunkSender's.
#include <algorithm>
#include <utility>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "server/game.hpp"
#include "server/viewers.hpp"

namespace server {

using namespace proto;

namespace {

// What the log calls a dimension: "the_nether", or a data pack's "x/arena". (Both are ended by a nought: server/dimensions.cpp.)
const char* folder_of(const DimensionRow& d) { return d.path.data() + (d.path.starts_with("minecraft/") ? 10 : 0); }

// How long into a tick chunks that the workers finished are still taken into the world; the rest
// wait a tick. Chosen without a measurement: a fifth of a tick.
constexpr u64 kAdoptBudgetNs = 10 * base::kNsPerMs;
// PlayerChunkSender
constexpr float kMinChunksPerTick = 0.01f, kMaxChunksPerTick = 64.0f;
constexpr i32 kMaxUnacknowledgedBatches = 10;
// What a batch may come to in bytes: the rest of it waits a tick. No rule of vanilla's: its batches are counted in chunks, and
// a chunk may be two megabytes of what was written on its signs - 64 of them a tenth of a gigabyte for one player in one tick, as
// often as it steps over a border. This thread copies them, and the one that sends them enciphers them for as long as that takes:
// what one player alone is sent goes through the cipher at a quarter of its speed (docs/architecture.md, "AES-CFB8"), so much of
// it in 25 ms (others have their turn meanwhile: net::Reactor::encipher). Sixty-four chunks of 32 KiB each are within it, which
// is more than ground deflates to as a rule, and it is 40 MiB a second.
constexpr usize kMaxBatchBytes = 2u << 20;
// While more than this waits to be sent to a player, no further batch goes. Vanilla has no such rule: for a client that
// takes little or nothing ten batches wait in its connection, up to 640 chunks. No line is slower for it: one that takes
// more than this in a tick (170 megabits a second) has nothing waiting when the next batch comes, and any other has this
// to carry until then. But what waits is in front of the next keep-alive, and with this and a batch - some two megabytes
// and a half - a line of 0.7 megabits still answers it in time. What a tick says of the world meanwhile goes to the
// client at once, ahead of the batch that is held: in vanilla it would come behind.
constexpr u32 kMostUnsentBeforeBatch = 1u << 20;

u64 chunk_key(i32 cx, i32 cz) { return (static_cast<u64>(static_cast<u32>(cx)) << 32) | static_cast<u32>(cz); }

}  // namespace

// ---------------------------------------------------------------------------- views

// ChunkMap.isChunkTracked: the chunk is in the player's view and is not waiting to be sent.
bool Game::chunk_tracked(u32 pi, i32 cx, i32 cz) const {
    return in_view(pcx_[pi], pcz_[pi], pview_[pi], cx, cz) && !senders_[pi].test(cx, cz);
}

// ChunkMap.skipPlayer, turned about: chunks are loaded for the player, and run where it is. Without the game rule
// spectators_generate_chunks none are for a spectator: it is shown what is there for the sake of others (PlayerMap.ignored).
bool Game::asks_for_chunks(u32 pi) const { return LIKELY(spectators_generate_chunks_) || !players_[pi].spectator(); }

// The rule, or the player's mode, is another: what its view asks for follows. (Vanilla looks with the next ChunkMap.move, which
// a client that stands still brings about once a second.)
void Game::view_asks_again(u32 pi) {
    if (!senders_[pi].has_view || asks_for_chunks(pi) == (pload_[pi] != 0)) return;
    if (reading_) return view_behind(pi);
    apply_view(pi, pcx_[pi], pcz_[pi], pview_[pi]);
}

// ChunkMap.updateChunkTracking + applyChunkTrackingView: the player's view becomes the one
// around (cx, cz) with this view distance. The client is told the new centre; what left the view
// is forgotten (unless it was still waiting to be sent), what entered it and can be sent is
// marked - what cannot be yet is marked when it can (chunk_ready). And the chunks the new view
// needs are asked for.
void Game::apply_view(u32 pi, i32 cx, i32 cz, i32 distance) {
    ChunkSender& cs = senders_[pi];
    const bool had = cs.has_view;
    const i32 ocx = pcx_[pi], ocz = pcz_[pi], od = pview_[pi];
    const bool asks = asks_for_chunks(pi), asked = had && pload_[pi] != 0;
    if (had && ocx == cx && ocz == cz && od == distance && asks == asked) return;
    const bool moved = !had || ocx != cx || ocz != cz;
    if (moved) send(pi, cb::SetChunkCacheCenter{cx, cz});
    if (moved || asks != asked) move_simulation(asked, ocx, ocz, asks, cx, cz);

    u64 bits[ChunkSender::kWords] = {};
    const i32 x0 = cx - distance - 1, z0 = cz - distance - 1;
    const u32 side = static_cast<u32>(2 * (distance + 1) + 1);
    u32 pending = 0;
    const auto mark = [&](i32 x, i32 z) {
        const u32 i = static_cast<u32>(z - z0) * side + static_cast<u32>(x - x0);
        bits[i >> 6] |= 1ull << (i & 63);
        ++pending;
    };
    const auto enter = [&](i32 x, i32 z) {  // markChunkPendingToSend(player, pos): only what getChunkToSend has
        const world::Chunk* c = world_.find(x, z);
        if (c && c->ticking) mark(x, z);
    };
    const auto leave = [&](i32 x, i32 z) {  // PlayerChunkSender.dropChunk
        if (!cs.test(x, z)) send(pi, cb::ForgetLevelChunk{x, z});
    };
    // ChunkTrackingView.difference: over both squares at once where they touch, x outermost.
    if (had && std::abs(ocx - cx) <= od + distance + 2 && std::abs(ocz - cz) <= od + distance + 2) {
        const i32 min_x = std::min(ocx - od, cx - distance) - 1, max_x = std::max(ocx + od, cx + distance) + 1;
        const i32 min_z = std::min(ocz - od, cz - distance) - 1, max_z = std::max(ocz + od, cz + distance) + 1;
        for (i32 x = min_x; x <= max_x; ++x) {
            for (i32 z = min_z; z <= max_z; ++z) {
                const bool saw = in_view(ocx, ocz, od, x, z), sees = in_view(cx, cz, distance, x, z);
                if (saw && sees) {
                    if (cs.test(x, z)) mark(x, z);
                } else if (sees) {
                    enter(x, z);
                } else if (saw) {
                    leave(x, z);
                }
            }
        }
    } else {
        if (had) {
            for (i32 x = ocx - od - 1; x <= ocx + od + 1; ++x)
                for (i32 z = ocz - od - 1; z <= ocz + od + 1; ++z)
                    if (in_view(ocx, ocz, od, x, z)) leave(x, z);
        }
        for (i32 x = cx - distance - 1; x <= cx + distance + 1; ++x)
            for (i32 z = cz - distance - 1; z <= cz + distance + 1; ++z)
                if (in_view(cx, cz, distance, x, z)) enter(x, z);
    }
    cs.has_view = true;
    cs.x0 = x0, cs.z0 = z0, cs.side = side;
    cs.pending = pending;
    std::memcpy(cs.bits, bits, sizeof bits);
    pcx_[pi] = cx;
    pcz_[pi] = cz;
    pview_[pi] = distance;
    pload_[pi] = asks ? distance : 0;
    tracker_.set_view_distance(pi, static_cast<u32>(distance));

    // What has to be in the world for this view: a request for a chunk that is there, or on its
    // way, is two lookups. Ring by ring from the middle - the workers take them in this order, and
    // the chunk the player stands in is the first that can tick.
    if (had) forget_view(ocx, ocz, od);
    if (UNLIKELY(!asks)) return;
    const i32 reach = distance + 1 + (kLoadMargin - kViewMargin);
    // What this view still waits for is asked for again, in the order of where the player is now: a chunk's
    // turn was its distance from where the player was when it was asked for, and a player that moves faster
    // than chunks are made (four flying on one core) was only ever made the chunks behind it - which left
    // its view before they could be sent. (Vanilla: ChunkTaskPriorityQueue, a chunk's turn is its ticket's
    // level.) What has been made of them so far is kept by the pipeline.
    if (had && world_.store().generation() && world_.loading_count() != 0) {
        for (i32 z = cz - reach; z <= cz + reach; ++z)
            for (i32 x = cx - reach; x <= cx + reach; ++x)
                if (world_.loading(x, z) && in_view(cx, cz, distance, x, z, kLoadMargin)) world_.give_up_turn(x, z);
    }
    world_.request(cx, cz);
    for (i32 ring = 1; ring <= reach; ++ring) {
        for (i32 d = -ring; d <= ring; ++d) {
            const i32 at[4][2] = {{cx + d, cz - ring}, {cx + d, cz + ring}, {cx - ring, cz + d}, {cx + ring, cz + d}};
            for (const auto& [x, z] : at)
                if (in_view(cx, cz, distance, x, z, kLoadMargin)) world_.request(x, z);
        }
    }
}

// ChunkMap.move, of a player that was put somewhere - by a command, through a portal, out of its bed: its view follows
// it. At once, for what comes behind that in a tick goes by the view (which chunks a client still waits for: the tracker) -
// unless a packet did it: of those there may be any number, and update_views comes behind them. (So it does in vanilla,
// which leaves the view of who was teleported to ChunkMap.tick.)
void Game::view_follows(u32 pi) {
    const i32 cx = chunk_of(ents_.x[pi]), cz = chunk_of(ents_.z[pi]);
    if (!reading_) return apply_view(pi, cx, cz, pview_[pi]);
    forget_near();  // (players_near)
    if (cx != pcx_[pi] || cz != pcz_[pi]) view_behind(pi);
}

// ChunkMap.updateChunkTracking, as ChunkMap.tick calls it of every player: the view of whoever is in another chunk
// than it was, or whose client asks for another view distance, is brought to where the player is now. Once a loop, when
// its packets have been read - and before the level ticks, so that nothing of the tick meets a view that is behind,
// and the chunks are asked for in the loop that read the packet.
//
// Vanilla does the first of the two in ChunkMap.move as well, with the very packet that crosses into another chunk. A
// client that steps to and fro over a border, or brings a second of packets in one loop, is spared what it would be
// told between the first step and the last; what it holds in the end is the same. And what a view gives up and asks
// for is worked out once for all of them, not with every packet: the generator goes through all it has to do when a
// chunk is wanted no more (world::GenPipeline). (The views follow one behind the other: a chunk that has not come yet, and
// leaves one player's view as it enters that of another further down the list, is given up and asked for again.)
void Game::update_views() {
    views_behind_ = false;
    world::GenPipeline* const generation = world_.store().generation();
    if (generation) generation->hold(true);
    const u32 n = static_cast<u32>(players_.size());
    for (u32 pi = 0; pi < n; ++pi) {
        if (LIKELY(!(dirty_[pi] & kViewBehind))) continue;
        dirty_[pi] &= static_cast<u8>(~kViewBehind);
        const i32 asked = std::exchange(players_[pi].view_asked, u8{0});
        const i32 distance = asked != 0 ? asked : pview_[pi];
        if (LIKELY(senders_[pi].has_view))
            apply_view(pi, chunk_of(ents_.x[pi]), chunk_of(ents_.z[pi]), distance);
        else
            pview_[pi] = distance;  // (in no level yet: its view begins as wide as this)
    }
    if (generation) generation->hold(false);
}

// A player's client has made its level anew (`respawn`): it holds no chunk any more, whatever it
// was sent. Its view begins again around (cx, cz), every chunk of it to be sent.
void Game::restart_view(u32 pi, i32 cx, i32 cz) {
    ChunkSender& cs = senders_[pi];
    const bool had = cs.has_view;
    const i32 ocx = pcx_[pi], ocz = pcz_[pi], od = pview_[pi];
    if (had && pload_[pi] != 0) move_simulation(true, ocx, ocz, false, 0, 0);
    cs.has_view = false;
    cs.pending = 0;
    cs.side = 0;
    std::memset(cs.bits, 0, sizeof cs.bits);
    apply_view(pi, cx, cz, od);
    if (had) forget_view(ocx, ocz, od);
}

// A view around (cx, cz) is no more. The chunks it asked for that have not come and that nobody's
// view holds now are not waited for: one that is still to be made (world::GenPipeline) or read is not
// for the sake of a player who has gone on, ahead of what the player needs where it is now. (Who else
// waits for a chunk asks for it in every loop - but for a ticket, which asks once.)
void Game::forget_view(i32 cx, i32 cz, i32 distance) {
    if (world_.loading_count() == 0) return;
    const u32 n = static_cast<u32>(players_.size());
    const i32 reach = distance + 1 + (kLoadMargin - kViewMargin);
    for (i32 z = cz - reach; z <= cz + reach; ++z)
        for (i32 x = cx - reach; x <= cx + reach; ++x)
            if (world_.loading(x, z) && in_view(cx, cz, distance, x, z, kLoadMargin) &&
                !any_in_view(pcx_.data(), pcz_.data(), pload_.data(), n, x, z, kLoadMargin) && !ticketed(x, z) &&
                !arena_holds(x, z))
                world_.forget(x, z);
}

// How far from a player a chunk ticks its entities: `simulation-distance`, or `view-distance` where that is less - a player's
// chunks are loaded that far for good and all (PlayerTicketTracker, at ChunkLevel 31), and those around them only as what these
// need (32, 33). With a view that is the narrower of the two random ticks go a chunk further (Dimension::ticks_at_random).
i32 Game::simulated_radius() const { return static_cast<i32>(std::min(s_.simulation_distance, s_.view_distance)); }

// DistanceManager.addPlayer / removePlayer, as ChunkMap.move calls them: a player's simulation
// ticket is at the chunk it is in. The chunks within simulated_radius() of it (a square) are
// simulated - random ticks, as vanilla's entity-ticking level - and those one chunk further still
// run their scheduled ticks (block-ticking). Counted per chunk, a player at a time, when it
// crosses into another chunk: nothing is worked out per tick.
void Game::move_simulation(bool had, i32 old_cx, i32 old_cz, bool has, i32 cx, i32 cz) {
    forget_near();                                      // (players_near: who is in which chunk is what its lists are made of)
    move_spawn_area(had, old_cx, old_cz, has, cx, cz);  // (naturalSpawnChunkCounter: the same call's)
    const i32 r = simulated_radius();
    const auto visit = [&](i32 x0, i32 x1, i32 z0, i32 z1) {
        for (i32 z = z0; z <= z1; ++z) {
            for (i32 x = x0; x <= x1; ++x) {
                const i32 before = had ? std::max(std::abs(x - old_cx), std::abs(z - old_cz)) : INT32_MAX;
                const i32 after = has ? std::max(std::abs(x - cx), std::abs(z - cz)) : INT32_MAX;
                const i32 sim = (after <= r) - (before <= r), block = (after <= r + 1) - (before <= r + 1);
                if (!(sim | block)) continue;
                if (world::Chunk* c = world_.find(x, z)) world_.simulate(*c, sim, block);
            }
        }
    };
    const i32 reach = r + 1;
    if (had && has && std::abs(old_cx - cx) <= 2 * reach && std::abs(old_cz - cz) <= 2 * reach) {
        visit(std::min(old_cx, cx) - reach, std::max(old_cx, cx) + reach, std::min(old_cz, cz) - reach,
              std::max(old_cz, cz) + reach);
    } else {
        if (had) visit(old_cx - reach, old_cx + reach, old_cz - reach, old_cz + reach);
        if (has) visit(cx - reach, cx + reach, cz - reach, cz + reach);
    }
}

// TicketStorage.addTicketWithRadius, of a ticket that is there for a while (TicketType.PORTAL, ENDER_PEARL): the chunks about
// something that is there without a player are in the world, tick, and are simulated as those near a player are - "FLAG_LOADING |
// FLAG_SIMULATION". One that is there already begins anew ("resetTicksLeft"). Its chunks are those within `radius`, as in
// vanilla; one more about them is in the world with them, for here a chunk runs anything only with two about it there.
//
// What generation left to do in a chunk (Dimension::finish_if_ready) is done with nobody near where the four beside it tick too:
// in all that run but the outermost ring - the pearl's own chunk is one. In that ring it waits for somebody to come, where
// vanilla has done it. Left out: FLAG_PERSIST, of a portal's (it is kept over a restart, for what is left of its time).
void Game::place_ticket(i32 cx, i32 cz, i32 radius, i32 ticks) {
    for (Ticket& t : tickets_) {
        if (t.cx != cx || t.cz != cz || t.radius != radius) continue;
        t.left = ticks;
        return;
    }
    const Ticket placed{cx, cz, radius, ticks};
    tickets_.push_back(placed);
    run_ticketed(placed, 1);
    for (i32 ring = 0; ring <= placed.held(); ++ring)
        for (i32 z = cz - ring; z <= cz + ring; ++z)
            for (i32 x = cx - ring; x <= cx + ring; ++x)
                if (std::max(std::abs(x - cx), std::abs(z - cz)) == ring && !world_.find(x, z)) world_.request(x, z);
}

void Game::run_ticketed(const Ticket& t, i32 by) {
    const i32 r = t.blocks();
    for (i32 z = t.cz - r; z <= t.cz + r; ++z)
        for (i32 x = t.cx - r; x <= t.cx + r; ++x)
            if (world::Chunk* c = world_.find(x, z))
                world_.simulate(*c, std::max(std::abs(x - t.cx), std::abs(z - t.cz)) <= t.entities() ? by : 0, by, true);
}

// TicketStorage.purgeStaleTickets, once a tick of a game that runs: "decreaseTicksLeft(); return isTimedOut()" - below nought it
// is gone. Not while its chunks are still on their way (canTicketExpire: "updatingChunk.isReadyForSaving()"): what it is there
// for has not had its time in them yet.
void Game::tend_tickets() {
    const auto on_their_way = [&](const Ticket& t) {
        if (world_.loading_count() == 0) return false;
        for (i32 z = t.cz - t.held(); z <= t.cz + t.held(); ++z)
            for (i32 x = t.cx - t.held(); x <= t.cx + t.held(); ++x)
                if (world_.loading(x, z)) return true;
        return false;
    };
    for (usize i = 0; i < tickets_.size();) {
        if (on_their_way(tickets_[i]) || --tickets_[i].left >= 0) {
            ++i;
            continue;
        }
        const Ticket gone = tickets_[i];
        tickets_[i] = tickets_.back();
        tickets_.pop_back();
        run_ticketed(gone, -1);
    }
}

// ServerLevel.setChunkForced, of TicketType.FORCED - a ticket that no time ends: the chunk ticks from here on as one near a
// player does, or does so no more. True: it was otherwise. (`/forceload`: who asks for one waits for it itself - "getChunk(x,
// z)".)
bool Game::force_chunk(i32 cx, i32 cz, bool on) {
    if (!forced_.force(cx, cz, on)) return false;
    for (i32 z = cz - ForcedChunks::kBlocks; z <= cz + ForcedChunks::kBlocks; ++z)
        for (i32 x = cx - ForcedChunks::kBlocks; x <= cx + ForcedChunks::kBlocks; ++x)
            if (world::Chunk* c = world_.find(x, z)) {
                world_.simulate(*c, x == cx && z == cz ? (on ? 1 : -1) : 0, on ? 1 : -1, true);
                note_still(*c, c->still || (on && only_held(*c)));
            }
    if (!on) return true;
    for (i32 ring = 0; ring <= ForcedChunks::kHeld; ++ring)
        for (i32 z = cz - ring; z <= cz + ring; ++z)
            for (i32 x = cx - ring; x <= cx + ring; ++x)
                if (std::max(std::abs(x - cx), std::abs(z - cz)) == ring) world_.request(x, z);
    return true;
}

// Here a chunk ticks as long as those about it are there, and what stands in it with it: that is so within a view and for a while
// after the last player has gone (tick_entities). About a chunk that is forced it would be so for ever - in vanilla the eight
// beside it are at level 32: their blocks tick, and no entity ("inEntityTickingRange", level 31). So a chunk that is there for
// that alone is marked, and so is one that would have left if saving were not off; it is unmarked when somebody sees it again.
// Asked of each as it comes, and by the walk of tend_chunks every few seconds: who comes near makes it tick at once (sim_refs).
bool Game::only_held(const world::Chunk& c) const {
    return !forced_.empty() && forced_.at(c.x, c.z).held != 0 &&
           !any_in_view(pcx_.data(), pcz_.data(), pload_.data(), static_cast<u32>(players_.size()), c.x, c.z, kLoadMargin);
}

void Game::note_still(world::Chunk& c, bool still) {
    c.still = still;
    if (still && c.sim_refs == 0)
        wake_in(c);  // (each time: somebody may have come by since, and what ticked then may have come to rest)
}

// Whoever rests in that chunk is ticked in full again: where nothing ticks that is not at all - it is passed by, and what it
// counts waits -, and at rest it would go on ageing: an item, whose tick at rest does not ask where it is, and the living, whom a
// pass over the entities does not come by.
void Game::wake_in(const world::Chunk& c) {
    const double x0 = c.x * 16.0, z0 = c.z * 16.0, x1 = x0 + 15.5, z1 = z0 + 15.5;
    const auto up = [&](u32 slot) { wake(slot); };
    if (asleep_ != asleep_living_)
        item_grid_.for_each(item_cell_of(x0), item_cell_of(z0), item_cell_of(x1), item_cell_of(z1), up);
    if (asleep_living_ != 0) push_grid_.for_each(push_cell_of(x0), push_cell_of(z0), push_cell_of(x1), push_cell_of(z1), up);
}

// MinecraftServer.prepareLevels, "activateAllDeactivatedTickets": the chunks that were forced when the world was saved are there
// before its first tick.
void Game::load_forced(std::span<const i64> kept) {
    for (const i64 key : kept) force_chunk(ForcedChunks::x_of(key), ForcedChunks::z_of(key), true);
    for (const i64 key : kept) world_.load(ForcedChunks::x_of(key), ForcedChunks::z_of(key));
}

// Whether a ticket holds the chunk in the world (`its_own`: whether it is one of the ticket's in vanilla too).
bool Game::held_by_ticket(i32 cx, i32 cz, bool its_own) const {
    if (!forced_.empty()) {
        const ForcedChunks::Reach reach = forced_.at(cx, cz);
        if ((its_own ? reach.full : reach.held) != 0) return true;
    }
    for (const Ticket& t : tickets_)
        if (std::max(std::abs(t.cx - cx), std::abs(t.cz - cz)) <= (its_own ? t.radius : t.held())) return true;
    return false;
}

// ServerChunkCache.hasChunk - "getTicketLevel() <= ChunkLevel.byStatus(FULL)": whether anybody holds the chunk, which is over
// with the last of them -, by what this server has chunks for: a player's view and what is about it, a ticket, the end's arena.
// One that nobody has is in the world for some hundred ticks more (tend_chunks), and forever in a world that is not kept: whoever
// goes on for as long as somebody is there asks this. (chunk_held asks what a vanilla server would have, whatever the views are.)
bool Game::somebody_has(i32 cx, i32 cz) const {
    return world_.find(cx, cz) != nullptr &&
           (any_in_view(pcx_.data(), pcz_.data(), pload_.data(), static_cast<u32>(players_.size()), cx, cz, kLoadMargin) ||
            ticketed(cx, cz, true) || arena_holds(cx, cz));
}

// A chunk that has just entered the world: the players that have it within their simulation distance, and the tickets. (All of
// them, whatever has been counted so far: one that was waited for - Dimension::load - was there, and seen by a ticket that was
// placed or a player who moved, before this is asked.)
void Game::simulate_adopted(world::Chunk& c) {
    c.sim_refs = c.block_refs = c.random_refs = 0;
    const i32 r = simulated_radius();
    i32 sim = 0, block = 0;
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (!senders_[pi].has_view || pload_[pi] == 0) continue;
        const i32 d = std::max(std::abs(c.x - pcx_[pi]), std::abs(c.z - pcz_[pi]));
        sim += d <= r;
        block += d <= r + 1;
    }
    world_.simulate(c, sim, block);
    sim = block = 0;
    if (arena_runs(c.x, c.z)) {  // TicketType.DRAGON: "FLAG_LOADING | FLAG_SIMULATION" (Game::hold_arena)
        const i32 d = std::max(std::abs(c.x), std::abs(c.z));
        sim += d <= kArenaEntities;
        block += d <= kArenaBlocks;
    }
    for (const Ticket& t : tickets_) {
        const i32 d = std::max(std::abs(c.x - t.cx), std::abs(c.z - t.cz));
        sim += d <= t.entities();
        block += d <= t.blocks();
    }
    if (UNLIKELY(!forced_.empty())) {
        const ForcedChunks::Reach reach = forced_.at(c.x, c.z);
        sim += reach.entities;
        block += reach.blocks;
        c.still = only_held(c);  // (nobody rests in it yet)
    }
    if (UNLIKELY(sim | block)) world_.simulate(c, sim, block, true);
}

// ChunkMap.onChunkReadyToSend: a chunk began to tick - whoever has it in view is to be sent it.
void Game::chunk_ready(world::Chunk& c) {
    viewers_.clear();
    find_in_view(pcx_.data(), pcz_.data(), pview_.data(), static_cast<u32>(players_.size()), c.x, c.z, kViewMargin, viewers_);
    for (const u32 pi : viewers_) {
        ChunkSender& cs = senders_[pi];
        if (!cs.has_view || cs.test(c.x, c.z)) continue;
        const u32 i = static_cast<u32>(c.z - cs.z0) * cs.side + static_cast<u32>(c.x - cs.x0);
        cs.bits[i >> 6] |= 1ull << (i & 63);
        ++cs.pending;
    }
}

// PlayerChunkSender.onChunkBatchReceivedByClient
void Game::on_chunk_batch_received(u32 pi, float desired) {
    ChunkSender& cs = senders_[pi];
    if (--cs.unacked < 0) cs.unacked = 0;
    cs.desired = std::isnan(desired) ? kMinChunksPerTick : std::clamp(desired, kMinChunksPerTick, kMaxChunksPerTick);
    if (cs.unacked == 0) cs.quota = 1.0f;
    cs.max_unacked = kMaxUnacknowledgedBatches;
}

// PlayerChunkSender.sendNextChunks for every player: the last thing a tick does before it
// flushes. A batch is the nearest of what waits, as many as the client's pace allows; a chunk
// whose frame a worker has not finished stays for the next tick.
void Game::send_chunks() {
    const u32 n = static_cast<u32>(players_.size());
    for (u32 pi = 0; pi < n; ++pi) {
        ChunkSender& cs = senders_[pi];
        if (cs.unacked >= cs.max_unacked) continue;
        const float max_batch = std::max(1.0f, cs.desired);
        cs.quota = std::min(cs.quota + cs.desired, max_batch);
        if (cs.quota < 1.0f || cs.pending == 0) continue;
        if (reactors_[players_[pi].reactor]->unsent(players_[pi].slot) > kMostUnsentBeforeBatch) continue;
        // Nothing goes out before the chunk the player is in: a client waits for that one, and
        // vanilla's loading order (nearest first, strictly) amounts to the same. (Whom no chunk is loaded for has what there is.)
        const world::Chunk* own = world_.find(pcx_[pi], pcz_[pi]);
        if ((!own || !own->ticking) && LIKELY(pload_[pi] != 0)) continue;
        const bool own_pending = cs.test(pcx_[pi], pcz_[pi]);

        // collectChunksToSend: all of them if they fit the batch, else the nearest that do
        // (ChunkPos.distanceSquared from the chunk the player is in).
        const u32 batch = static_cast<u32>(cs.quota);
        nearest_.clear();
        for (u32 w = 0; w < ChunkSender::kWords; ++w) {
            for (u64 m = cs.bits[w]; m; m &= m - 1) {
                const u32 i = w * 64 + static_cast<u32>(std::countr_zero(m));
                const i32 x = cs.x0 + static_cast<i32>(i % cs.side), z = cs.z0 + static_cast<i32>(i / cs.side);
                const i32 dx = x - pcx_[pi], dz = z - pcz_[pi];
                nearest_.push_back({dx * dx + dz * dz, x, z});
            }
        }
        // The batch, and as many again behind it: those have their frames made for the next tick.
        const usize look = std::min<usize>(nearest_.size(), 2ull * batch);
        const auto nearer = [](const Nearest& a, const Nearest& b) { return a.d2 < b.d2; };
        std::partial_sort(nearest_.begin(), nearest_.begin() + static_cast<std::ptrdiff_t>(look), nearest_.end(), nearer);
        base::ByteBuf& o = out(pi);
        const i32 threshold = players_[pi].threshold;
        u32 sent = 0;
        usize bytes = 0;
        bool hold = false;
        for (usize k = 0; k < look; ++k) {
            const Nearest& at = nearest_[k];
            world::Chunk* c = world_.find(at.x, at.z);
            if (!c || !c->ticking) continue;  // getChunkToSend: null - it stays pending
            const std::span<const u8> frame = world_.frame_if_ready(*c, k < batch && !hold);
            if (k == 0 && own_pending && !c->frame_valid) hold = true;  // the nearest is the player's own: wait for it
            if (hold || k >= batch || frame.empty()) continue;
            if (sent != 0 && bytes + frame.size() > kMaxBatchBytes) break;
            if (sent == 0) write_packet(o, threshold, cb::ChunkBatchStart{});
            o.append(frame.data(), frame.size());  // one cached frame per chunk, whoever asks
            if (UNLIKELY(c->frame_cut.any())) owe_cut_tags(pi, *c);
            ++sent;
            bytes += frame.size();
            const u32 i = static_cast<u32>(at.z - cs.z0) * cs.side + static_cast<u32>(at.x - cs.x0);
            cs.bits[i >> 6] &= ~(1ull << (i & 63));
        }
        if (sent == 0) continue;
        ++cs.unacked;
        write_packet(o, threshold, cb::ChunkBatchFinished{sent});
        cs.quota -= static_cast<float>(sent);
        cs.pending -= sent;
        // What stands in those chunks may be shown to it now (ChunkMap.isChunkTracked): its row is looked at
        // again - also of a player who stands still, and in a game that does.
        ents_.flags[pi] |= entity::flag::kMoved;
    }
}

// ---------------------------------------------------------------------------- coming and going

// What the workers have finished enters the world; what those chunks held of the game's - block
// entities, entities - is made again; who waits for a chunk that now ticks is marked for it.
void Game::pump_chunks(u64 tick_start_ns) {
    world_.pump(tick_, tick_start_ns ? tick_start_ns + kAdoptBudgetNs : 0);
    read_adopted();
    for (world::Chunk* c : world_.ready()) chunk_ready(*c);
    world_.ready().clear();
}

// (Once, whoever asks first: what is read is taken off the list ahead of that, for a block entity that is read may have one
// beside it asked for, in this chunk too, and of that nobody knows yet whether it is there.)
bool Game::read_brought(world::Chunk& c) {
    for (const world::Dimension::Adopted& a : world_.adopted()) {
        if (a.chunk != &c) continue;
        const auto kept = std::exchange(a.from->parts.block_entities, {}),
                   made = std::exchange(a.from->parts.made_block_entities, {});
        if (kept.empty() && made.empty()) return false;
        const bool dirty = c.dirty;
        read_block_entities(c, kept);
        read_made_block_entities(c, made);
        c.dirty = dirty;  // what it came with is what is on disk
        break;
    }
    c.unread = false;
    return true;
}

void Game::read_brought() {
    for (usize i = 0; i < world_.adopted().size(); ++i)
        if (world::Chunk& c = *world_.adopted()[i].chunk; c.unread) read_brought(c);
}

void Game::read_adopted() {
    for (const world::Dimension::Adopted& a : world_.adopted()) {
        const bool dirty = a.chunk->dirty;
        if (a.chunk->unread) read_brought(*a.chunk);
        read_entities(*a.chunk, a.from->parts.entities);
        a.chunk->dirty = dirty;       // what it came with is what is on disk
        look_at_new_chunk(*a.chunk);  // (server/precipitation.cpp)
        index_portals(*a.chunk);
        poi_.adopt(*a.chunk);  // (PoiManager.checkConsistencyWithBlocks)
        spawn_categories_ |= natural_categories(*a.chunk);
        simulate_adopted(*a.chunk);
    }
    world_.release_adopted();
}

// LevelChunk.postProcessGeneration, for the chunks that have begun to run their ticks
// (ChunkMap.prepareTickingChunk): each block generation marked is ticked once, here and now -
// the water an aquifer left standing beside a cave begins to run - and a block that is no liquid
// takes the shape its neighbours give it. Once a chunk: the marks are gone with it. A game that
// is frozen does this too; what the first tick asks for then waits.
void Game::post_process_chunks() {
    std::vector<world::Chunk*>& chunks = world_.to_post_process();
    for (usize i = 0; i < chunks.size(); ++i) {
        world::Chunk& c = *chunks[i];
        const u32 count = c.post_process.len / 4;
        for (u32 k = 0; k < count; ++k) {
            const u32 mark = load_le<u32>(c.post_process.bytes + 4 * k);
            const BlockPos pos{c.x * 16 + static_cast<i32>(mark & 15),
                               world_.min_y() + static_cast<i32>(mark >> 12) * 16 + static_cast<i32>(mark >> 4 & 15),
                               c.z * 16 + static_cast<i32>(mark >> 8 & 15)};
            const world::BlockState state = world_.block(pos.x, pos.y, pos.z);
            const world::FluidState held = world::fluid_of(state);
            if (held) tick_fluid(pos, world::fluid_type(held));
            // ("blockState.tick": LiquidBlock's - a source of water over what makes bubbles is a column of them.)
            if (world::block_info_of(state).kind == proto::gen::block_kind::kLiquid) {
                tick_block(state, pos);
                continue;
            }
            const world::BlockState shaped = update_from_neighbour_shapes(state, pos);
            if (shaped != state) set_block(pos, shaped, kUpdateKnownShape | kUpdateSkipContainer);  // (flags 276)
        }
        world_.post_processed(c);
    }
    chunks.clear();
}

// One chunk to disk - if anything about it changed, or anything stands in it - and, when it
// leaves, what the game holds for it out of the game.
void Game::save_chunk(world::Chunk& c, bool leaving) {
    const u64 key = chunk_key(c.x, c.z);
    const auto first =
        std::lower_bound(entities_at_.begin(), entities_at_.end(), key, [](const EntityAt& e, u64 k) { return e.chunk < k; });
    const bool has_entities = first != entities_at_.end() && first->chunk == key;
    bool at_once = c.saved_tick == world::Chunk::kSaveNow;  // (save_with_fight: others of its region are not waited for)
    if (c.dirty || has_entities || c.saved_entities) {
        part_blocks_.clear();
        part_entities_.clear();
        write_block_entities(c, part_blocks_);
        write_entities(key, part_entities_);
        if (UNLIKELY(fight_ != nullptr)) {
            bool dragon = false;
            for (auto it = first; it != entities_at_.end() && it->chunk == key; ++it) {
                dragon |= fights_with(ents_.by_slot(it->slot));
                std::vector<u32> riders;
                ents_.riding.indirect(it->slot, riders);
                for (const u32 who : riders) dragon |= fights_with(ents_.by_slot(who));
            }
            at_once |= dragon_kept(key, dragon);  // (others wait for these bytes: may_be_written)
        }
        c.saved_entities = has_entities;
        world_.save(c, {{part_blocks_.data, part_blocks_.len}, {part_entities_.data, part_entities_.len}});
        if (UNLIKELY(at_once)) world_.store().hurry(c.x, c.z);
    } else {
        c.saved_tick = tick_;
    }
    if (!leaving) return;
    for (auto it = first; it != entities_at_.end() && it->chunk == key; ++it) take_group(it->slot);
    drop_block_entities(c);
}

// ChunkMap.tick's unloading and saving, a few chunks a tick. Called where no list of this tick
// names a chunk: right after the block and light changes have gone out.
void Game::tend_chunks() {
    // (What a line of this loop has brought, and may have changed: it would be written without what stands in it.)
    if (UNLIKELY(!world_.adopted().empty())) read_adopted();
    // (MinecraftServer.autoSave of a server that is paused: everything, in this loop - but what `/save-off` holds back.)
    const bool all = std::exchange(save_all_, false);
    if (UNLIKELY(all)) save_time();
    if (!world_.persistent()) return;             // a world that is not kept: nothing leaves, there is nowhere to
    const bool writes = world_.store().writes();  // (else what leaves is kept in memory, and what stays need not be)
    const u32 n = static_cast<u32>(players_.size());
    leaving_.clear();
    saving_.clear();
    const u64 idle_ticks = ticks_of(s_.chunk_unload_seconds), save_every = ticks_of(s_.autosave_seconds);
    const u64 walk_ticks = std::max<u64>(1, idle_ticks / 2);
    // (Of an end with a dragon: a chunk whose bytes have it waits its turn until they are not the last that do.)
    if (UNLIKELY(fight_ != nullptr)) tend_kept_dragon();
    const auto may = [&](const world::Chunk& c) { return LIKELY(fight_ == nullptr) || may_be_written(chunk_key(c.x, c.z)); };
    // (`/save-off`: "if (!this.level.noSave()) this.processUnloads(haveTime)" - none leaves, and none is written as its turn
    // comes.)
    world_.scan(static_cast<u32>(world_.chunk_count() / walk_ticks) + 1, [&](world::Chunk& c) {
        const bool seen = any_in_view(pcx_.data(), pcz_.data(), pload_.data(), n, c.x, c.z, kLoadMargin);
        if (seen || ticketed(c.x, c.z) || arena_holds(c.x, c.z)) {
            c.idle_tick = 0;
        } else if (c.idle_tick == 0) {
            c.idle_tick = tick_ + 1;  // (+ 1: 0 says "wanted")
        } else if (tick_ + 1 - c.idle_tick >= idle_ticks) {
            if (UNLIKELY(!autosave_))
                note_still(c, true);
            else if (may(c))
                c.unloading = true, leaving_.push_back(&c);
            return;
        }
        if (UNLIKELY(c.still || !forced_.empty())) note_still(c, !seen && (c.still || only_held(c)));
        if (LIKELY(autosave_) && tick_ - c.saved_tick >= save_every && writes && !all && may(c))
            c.unloading = true, saving_.push_back(&c);
    });
    if (UNLIKELY(all) && writes && autosave_)
        world_.for_each([&](world::Chunk& c) {
            if (!c.unloading && may(c)) c.unloading = true, saving_.push_back(&c);
        });
    // What goes to disk beside a file that says it is there (Game::save_with_fight), or because somebody said so (begin_saves):
    // in this loop, wherever the walk is.
    if (UNLIKELY(save_now_) && writes_level()) {
        save_now_ = false;
        world_.for_each([&](world::Chunk& c) {
            if (c.saved_tick != world::Chunk::kSaveNow || c.unloading) return;
            if (may(c))
                c.unloading = true, saving_.push_back(&c);
            else
                save_now_ = true;  // (with one of the next loops)
        });
    }
    if (leaving_.empty() && saving_.empty()) return;
    collect_entities(false);
    for (world::Chunk* c : saving_) {
        save_chunk(*c, false);
        c->unloading = false;
    }
    for (world::Chunk* c : leaving_) {
        save_chunk(*c, true);
        sky_chunks_.leave(c->x, c->z);
        world_.unload(*c);
    }
    if (UNLIKELY(all) && writes) world_.store().flush();  // (as soon as each region can be written)
    if (!leaving_.empty())
        LOG_DEBUG("%zu chunk(s) left the world, %zu are loaded (%s)", leaving_.size(), world_.chunk_count(), folder_of(dim_));
    // The chunks around one that left no longer tick, and nothing rests in such a one.
    for (const world::Chunk* c : world_.stopped()) wake_in(*c);
    world_.stopped().clear();
}

// Everything that is loaded goes to disk, and the caller waits until it is there: the server stops.
void Game::save_world() {
    autosave_ = true;  // (MinecraftServer.stopServer: "level.noSave = false" of every level, ahead of saveAllChunks)
    if (!keeps_world()) return files_.finish();
    read_adopted();  // (as tend_chunks)
    save_time();     // (the hub writes world.json, and the players' files, which leaving has just handed it)
    finish_poi();
    files_.finish();  // the maps' files, and that one
    const u64 t0 = base::now_ns();
    saving_.clear();
    world_.for_each([&](world::Chunk& c) { saving_.push_back(&c); });
    collect_entities(true);
    const u64 before = world_.store().chunks_written() + world_.store().waiting();
    for (world::Chunk* c : saving_) save_chunk(*c, false);
    const u64 queued = world_.store().chunks_written() + world_.store().waiting() - before;
    world_.store().finish();
    // (A dimension nobody has been in has nothing to say.)
    if (dimension_ != kOverworldDimension && saving_.empty() && queued == 0) return;
    LOG_INFO("%s saved: %zu chunk(s) loaded, %llu written now, %.0f ms",
             dimension_ == kOverworldDimension ? "world" : folder_of(dim_), saving_.size(),
             static_cast<unsigned long long>(queued), static_cast<double>(base::now_ns() - t0) / 1e6);
}

}  // namespace server
