// SPDX-License-Identifier: GPL-3.0-or-later
// The fight with the dragon of the end: EnderDragonFight, and DragonRespawnStage, how the dragon is called back.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   EnderDragonFight (init, tick, scanState, hasActiveExitPortal, findExitPortal, isArenaLoaded, updatePlayers,
//   updateCrystalCount, findOrCreateDragon, createNewDragon, updateDragon, setDragonKilled, spawnNewGateway, spawnExitPortal,
//   onCrystalDestroyed, abortRespawnSequence, tryRespawn, respawnDragon, resetSpikeCrystals, setRespawnStage), DragonRespawnStage
//   (START to END), BlockPattern
//
// There is one in each dimension whose type has one, and it is that game's (docs/conventions/end.md). What it builds - the way
// home, a gateway, a spike anew - are world generation's own functions (worldgen/end_feature.cpp), run over the chunks of the
// living world (Game::live_run) and set as vanilla sets them. What it asks of the dragon and of the crystals goes through Game's
// block "the end".
//
// Vanilla reads a chunk that is not there on the spot, wherever it asks for one. Here the arena's chunks are asked for when
// somebody comes near (hold_arena), and until all of them have come nothing of the fight goes on but its bar - which vanilla has
// too, for a part of them (isArenaLoaded).
//
// What is NOT here: waitForLightBeforeSending, which holds the chunks about a new way home back until their light is known; a
// calling crystal that has gone to another dimension, which vanilla still finds and counts (Level.getEntityInAnyDimension) and
// which here is as good as none; skipArenaLoadedCheck and removeAllGateways, which are a game test's.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "base/log.hpp"
#include "server/game.hpp"
#include "server/records/criteria.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;

namespace {

constexpr i32 kTicksBeforeDragonRespawn = 1200;  // MAX_TICKS_BEFORE_DRAGON_RESPAWN
constexpr i32 kTicksBetweenCrystalScans = 100;   // TIME_BETWEEN_CRYSTAL_SCANS
constexpr i32 kTicksBetweenPlayerScans = 20;     // TIME_BETWEEN_PLAYER_SCANS
constexpr i32 kTicksBetweenKeeps = 100;          // (ours: Game::keep_fight)
constexpr i32 kArenaSizeChunks = 8;              // ARENA_SIZE_CHUNKS
constexpr u32 kGatewayCount = 20;                // GATEWAY_COUNT
constexpr double kGatewayDistance = 96.0;        // GATEWAY_DISTANCE
constexpr i32 kGatewayHeight = 75;               // "new BlockPos(x, 75, z)"
constexpr i32 kDragonSpawnY = 128;               // DRAGON_SPAWN_Y: over the middle, from where whoever is near is counted
constexpr double kFightRange = 192.0;            // "EntitySelector.withinDistance(x, 128 + y, z, 192.0)"
constexpr u32 kEventGatewaySpawn = 3000;         // LevelEvent.ANIMATION_END_GATEWAY_SPAWN
constexpr u32 kEventDragonSummoned = 3001;       // LevelEvent.ANIMATION_DRAGON_SUMMON_ROAR
constexpr BlockPos kSummonedAt{0, 128, 0};       // where the crystals' beams meet, in every stage but that of the pillars

// (As the game's other files have it: chunks.cpp, save/persist.cpp.)
u64 chunk_key(i32 cx, i32 cz) { return (static_cast<u64>(static_cast<u32>(cx)) << 32) | static_cast<u32>(cz); }

// (Each a block of one state.)
constexpr BlockState kBedrock = static_cast<BlockState>(gen::block::kBedrock);
constexpr BlockState kEndPortal = static_cast<BlockState>(gen::block::kEndPortal);

// exitPortalPattern: the five aisles, each seven rows of seven; '#' is bedrock, and any block will do elsewhere. (The podium
// from the top of its pillar down to what is under it: an aisle a layer.)
constexpr i32 kPatternSize = 7, kPatternDepth = 5;
constexpr const char* kPattern[kPatternDepth][kPatternSize] = {
    {"       ", "       ", "       ", "   #   ", "       ", "       ", "       "},
    {"       ", "       ", "       ", "   #   ", "       ", "       ", "       "},
    {"       ", "       ", "       ", "   #   ", "       ", "       ", "       "},
    {"  ###  ", " #   # ", "#     #", "#  #  #", "#     #", " #   # ", "  ###  "},
    {"       ", "  ###  ", " ##### ", " ##### ", " ##### ", "  ###  ", "       "},
};
struct Cell {
    i8 x, y, z;
};
constexpr u32 kBedrocks = [] {
    u32 n = 0;
    for (const auto& aisle : kPattern)
        for (const char* row : aisle)
            for (i32 x = 0; x < kPatternSize; ++x) n += row[x] == '#';
    return n;
}();
// The cells that ask for something, those of the pillar first: whichever order they are asked in, a place matches or not.
constexpr auto kAsked = [] {
    std::array<Cell, kBedrocks> cells{};
    u32 n = 0;
    for (i8 z = 0; z < kPatternDepth; ++z)
        for (i8 y = 0; y < kPatternSize; ++y)
            for (i8 x = 0; x < kPatternSize; ++x)
                if (kPattern[z][y][x] == '#') cells[n++] = {x, y, z};
    return cells;
}();

}  // namespace

BlockPos gateway_place(u32 gateway) {
    const double angle = 2.0 * (-3.141592653589793 + 0.15707963267948966 * static_cast<double>(gateway));
    return {floor_int(kGatewayDistance * std::cos(angle)), kGatewayHeight, floor_int(kGatewayDistance * std::sin(angle))};
}

// BlockPattern.BlockPatternMatch: where the pattern lies (its front top left), and which way.
struct Game::PodiumMatch {
    BlockPos origin{};
    i32 forwards[3] = {}, up[3] = {}, right[3] = {};
    // BlockPattern.translateAndRotate
    BlockPos at(i32 x, i32 y, i32 z) const {
        return {origin.x - up[0] * y + right[0] * x + forwards[0] * z, origin.y - up[1] * y + right[1] * x + forwards[1] * z,
                origin.z - up[2] * y + right[2] * x + forwards[2] * z};
    }
};

// ---------------------------------------------------------------------------- what is kept

namespace {
constexpr u8 kFightVersion = 1;
constexpr u8 kNeedsScan = 1, kKilled = 2, kKilledBefore = 4, kHasDragon = 8, kHasPortal = 16;
// What stood on the four places as the dragon was called: more than that is no file of ours.
constexpr u32 kMostCrystals = 1024;
}  // namespace

// u8 version (1), u8 kNeedsScan.., u8 the stage (255: none), i32 its time, the dragon's UUID, three i32 of the exit portal (all
// nought where there is none), VarInt n + n bytes of the gateways, VarInt n + n UUIDs of the crystals.
void write_fight(const KeptFight& f, base::ByteBuf& out) {
    u8* p = out.reserve(3 + 4 + 16 + 12 + 2 * kVarIntMaxBytes + f.gateways.size() + 16 * f.crystals.size());
    p = put_u8(p, kFightVersion);
    p = put_u8(
        p, static_cast<u8>((f.needs_scan ? kNeedsScan : 0) | (f.killed ? kKilled : 0) | (f.killed_before ? kKilledBefore : 0) |
                           (f.has_dragon ? kHasDragon : 0) | (f.has_portal ? kHasPortal : 0)));
    p = put_be32(put_u8(p, static_cast<u8>(f.stage)), static_cast<u32>(f.respawn_time));
    p = proto::put_uuid(p, f.dragon);
    p = put_be32(put_be32(put_be32(p, static_cast<u32>(f.portal.x)), static_cast<u32>(f.portal.y)), static_cast<u32>(f.portal.z));
    p = put_varint(p, static_cast<u32>(f.gateways.size()));
    for (const u8 g : f.gateways) p = put_u8(p, g);
    p = put_varint(p, static_cast<u32>(f.crystals.size()));
    for (const Uuid& id : f.crystals) p = proto::put_uuid(p, id);
    out.commit(p);
}

bool read_fight(std::span<const u8> bytes, i32 min_y, i32 max_y, KeptFight& f) {
    Reader r(bytes.data(), bytes.size());
    const u8 version = r.u8v(), flags = r.u8v(), stage = r.u8v();
    if (!r.ok || version != kFightVersion) return false;
    f.needs_scan = (flags & kNeedsScan) != 0, f.killed = (flags & kKilled) != 0, f.killed_before = (flags & kKilledBefore) != 0;
    f.has_dragon = (flags & kHasDragon) != 0, f.has_portal = (flags & kHasPortal) != 0;
    f.stage = static_cast<RespawnStage>(stage);
    if (stage >= static_cast<u8>(RespawnStage::kEnd) && f.stage != RespawnStage::kNone) return false;
    f.respawn_time = std::clamp(static_cast<i32>(r.be32()), 0, 1 << 20);  // (no stage lasts longer than 401 ticks)
    f.dragon = r.uuid();
    f.portal.x = static_cast<i32>(r.be32()), f.portal.y = static_cast<i32>(r.be32()), f.portal.z = static_cast<i32>(r.be32());
    if (f.has_portal && (std::abs(static_cast<i64>(f.portal.x)) > kPortalReach || f.portal.y < min_y || f.portal.y > max_y ||
                         std::abs(static_cast<i64>(f.portal.z)) > kPortalReach))
        return false;
    const u32 gateways = r.varint();
    if (!r.ok || gateways > kGatewayCount) return false;
    f.gateways.clear(), f.crystals.clear();
    for (u32 i = 0; i < gateways; ++i) {
        f.gateways.push_back(r.u8v());
        if (f.gateways.back() >= kGatewayCount) return false;
    }
    const u32 crystals = r.varint();
    if (!r.ok || crystals > kMostCrystals) return false;
    for (u32 i = 0; i < crystals && r.ok; ++i) f.crystals.push_back(r.uuid());
    return r.ok;
}

// EnderDragonFight's constructor and init: as its file has it or, in an end that has none, as createDefault has it - and the
// twenty places of the gateways, where none is left, in an order drawn from the world's seed. (Which is so of an end of which
// all twenty have been opened, too: loaded again, it has twenty anew.)
void Game::begin_fight() {
    fight_ = std::make_unique<DragonFight>();
    DragonFight& f = *fight_;
    load_fight();
    worldgen::end_spikes_of(info_.seed, f.spikes);
    // "new ServerBossEvent(Mth.createInsecureUUID(level.getRandom()), EVENT_DISPLAY_NAME, PINK, PROGRESS)", then
    // "setPlayBossMusic(true).setCreateWorldFog(true)"
    f.bar.id = {(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    base::ByteBuf name;
    text::Text::translatable("entity.minecraft.ender_dragon").encode(name);
    f.bar.name.assign(name.data, name.data + name.len);
    f.bar.color = bar_color::kPink, f.bar.overlay = bar_overlay::kProgress;
    f.bar.plays_music = f.bar.makes_fog = true;
    if (!f.gateways.empty()) return;
    for (u32 i = 0; i < kGatewayCount; ++i) f.gateways.push_back(static_cast<u8>(i));
    worldgen::LegacyRandom random(info_.seed);  // "Util.shuffle(newGateways, RandomSource.createThreadLocalInstance(seed))"
    for (u32 i = kGatewayCount; i > 1; --i)
        std::swap(f.gateways[i - 1], f.gateways[static_cast<u32>(random.next_int(static_cast<i32>(i)))]);
    f.unsaved = true;
}

// dragon_fight.bin, read as the world opens, on this thread (as the maps are). What is no such file is as good as none: the end
// is looked at anew.
bool Game::load_fight() {
    const std::string dir = info_.chunk_dir(dimension_);
    if (dir.empty()) return false;
    std::FILE* file = std::fopen((dir + "/dragon_fight.bin").c_str(), "rb");
    if (!file) return false;
    std::vector<u8> bytes(64u << 10);
    bytes.resize(std::fread(bytes.data(), 1, bytes.size(), file));
    std::fclose(file);
    KeptFight f;
    if (!read_fight(bytes, world_.min_y(), world_.max_y(), f)) {
        LOG_ERROR("%s/dragon_fight.bin is not a file this server reads: the end itself is asked what became of the dragon",
                  dir.c_str());
        return false;
    }
    static_cast<KeptFight&>(*fight_) = std::move(f);
    return true;
}

void Game::save_fight() {
    if (!fight_ || !fight_->unsaved || !writes_level()) return;
    const std::string dir = info_.chunk_dir(dimension_);
    if (dir.empty()) return;
    base::ByteBuf out;
    write_fight(*fight_, out);
    files_.write(dir + "/dragon_fight.bin", {out.data, out.len});
    fight_->unsaved = false;
}

// SavedData.setDirty, of what changes the fight for good. It goes to a worker now - and so, before this loop is over, does every
// chunk that save_with_fight named: what the fight built, took away or killed is on disk a few loops from when the fight says
// that it did. (What counts up by the tick is written with the world's other files: save_time.)
void Game::fight_changed() {
    fight_->unsaved = true;
    save_fight();
}

// The chunks of the blocks from (x0, z0) to (x1, z1) are written at the end of this loop (tend_chunks), not when their turn
// comes.
void Game::save_with_fight(i32 x0, i32 z0, i32 x1, i32 z1) {
    for (i32 cz = z0 >> 4; cz <= z1 >> 4; ++cz)
        for (i32 cx = x0 >> 4; cx <= x1 >> 4; ++cx)
            if (world::Chunk* c = world_.find(cx, cz)) c->saved_tick = world::Chunk::kSaveNow, save_now_ = true;
}

// ---- where the dragon is on disk
//
// Each chunk is written when its own turn comes, every few minutes, and a dragon flies from one to the next: the one it was in
// was written without it, the one it is in had been long before. It was on disk nowhere, and whoever came back to a server that
// had been killed looked at an empty sky for a minute, and then at another dragon in its full health. (Vanilla writes all its
// entities in one pass, PersistentEntitySectionManager.autoSave: its dragon is there, as it was up to five minutes before.)
//
// So it is written where it is every five seconds of a fight, and of every chunk whose bytes have it there is one rule, asked by
// whatever writes a chunk or has it leave (Game::tend_chunks: the clock, save_with_fight, nobody near), in every loop - in a game
// that stands, and with nobody in the end, too: may_be_written. By it the dragon is on disk once, or twice, and what else is in
// such a chunk waits a few loops and no longer.

// A chunk was read or written (server/save/persist.cpp): whether the bytes that it has have the fight's dragon in them. `newest`:
// as it is now; not so of a second copy that was come upon. True: they have, or had until now.
bool Game::dragon_kept(u64 chunk, bool there, bool newest) {
    DragonFight& f = *fight_;
    const auto at = std::find(f.kept_in.begin(), f.kept_in.end(), chunk);
    const bool had = at != f.kept_in.end();
    if (there && !had) f.kept_in.push_back(chunk);
    if (!there && had) f.kept_in.erase(at), f.going.push_back(chunk);
    if (there && newest) f.kept_at = chunk;
    return there || had;
}

// It is to be written where it is, and so are the chunks of the crystals that are gone.
void Game::keep_fight() {
    DragonFight& f = *fight_;
    f.since_kept = 0;
    f.keep_asked = true;
    for (const BlockPos at : f.crystals_gone) save_with_fight(at.x, at.z, at.x, at.z);
    f.crystals_gone.clear();
}

bool Game::chunk_written(u64 chunk) {
    return world_.store().written(static_cast<i32>(static_cast<u32>(chunk >> 32)), static_cast<i32>(static_cast<u32>(chunk)));
}

// Whether the bytes with the dragon as it is now - if any have it - are in their file: until then nothing is done about others.
bool Game::dragon_is_kept() {
    DragonFight& f = *fight_;
    return std::find(f.kept_in.begin(), f.kept_in.end(), f.kept_at) == f.kept_in.end() || chunk_written(f.kept_at);
}

// Bytes with the dragon are replaced by bytes without it once newer ones have it and are in their file - the middle of the end is
// where four region files meet, each written by a job of its own, and nobody says which is first. And no third copy is made while
// there are two. False: not in this loop.
bool Game::may_be_written(u64 chunk) {
    DragonFight& f = *fight_;
    if (LIKELY(f.killed || (f.kept_in.empty() && !f.dragon_here))) return true;
    const auto kept = [&](u64 c) { return std::find(f.kept_in.begin(), f.kept_in.end(), c) != f.kept_in.end(); };
    const bool in = kept(chunk), newest = kept(f.kept_at);
    if (f.dragon_here && f.dragon_in == chunk) return in || f.kept_in.size() + f.going.size() < 2 || !newest;
    if (!in) return true;
    if (newest && f.kept_at != chunk) return dragon_is_kept();  // (which is a matter of a few loops)
    if (!f.dragon_here) return true;                            // (it was here last, and is in this game no more)
    f.keep_waited = true;                                       // it has flown on since: first it is written where it is now
    return false;
}

// In every loop, ahead of what is written in it (tend_chunks; no entity moves in between): where the dragon is; the older of two
// copies goes, as soon as it may; and the dragon is written where it is, if that was asked for or something waits for it - behind
// the bytes it was in last, never in place of them, or a slow disk would not see the end of it. One that has flown into a chunk
// that is not here is in no chunk's bytes: if something waits for it, that chunk is asked for.
void Game::tend_kept_dragon() {
    DragonFight& f = *fight_;
    f.dragon_here = false;
    if (f.killed || !f.has_dragon || (f.kept_in.empty() && !f.keep_asked)) return;
    const auto save = [&](u64 chunk) {
        const i32 cx = static_cast<i32>(static_cast<u32>(chunk >> 32)), cz = static_cast<i32>(static_cast<u32>(chunk));
        save_with_fight(cx * 16, cz * 16, cx * 16, cz * 16);
    };
    i32 cx = 0, cz = 0;
    if (const u32 row = ents_.find(f.dragon); row != kNone) {
        cx = chunk_of(ents_.x[row]), cz = chunk_of(ents_.z[row]);
        f.dragon_here = true;
        f.dragon_in = chunk_key(cx, cz);
    } else {
        f.keep_asked = f.keep_waited = false;
    }
    std::erase_if(f.going, [&](u64 chunk) { return chunk_written(chunk); });
    if (LIKELY(f.kept_in.size() < 2 && !f.keep_asked && !f.keep_waited)) return;
    if (!dragon_is_kept()) return;
    for (const u64 chunk : f.kept_in)
        if (chunk != f.kept_at && f.kept_in.size() > 1) save(chunk);
    if (!f.keep_asked && !f.keep_waited) return;
    if (!world_.find(cx, cz)) {
        if (f.keep_waited) world_.request(cx, cz);
    } else if (may_be_written(f.dragon_in)) {
        save(f.dragon_in);
        f.keep_asked = f.keep_waited = false;
    }
}

// ---------------------------------------------------------------------------- what is asked of it

bool Game::has_dragon_fight() const { return fight_ != nullptr; }
bool Game::fights_with(u32 row) const { return fight_ && fight_->has_dragon && fight_->dragon == ents_.uuid[row]; }
i32 Game::alive_crystals() const { return fight_ ? fight_->alive_crystals : 0; }
bool Game::dragon_was_killed_before() const { return fight_ && fight_->killed_before; }

// ---------------------------------------------------------------------------- the tick

// EnderDragonFight.tick. With nobody near - and nobody in the end, as a rule - it is a count to twenty and a look at a list that
// is empty.
void Game::tick_fight() {
    DragonFight& f = *fight_;
    bar_visible(f.bar, !f.killed);
    if (++f.since_players >= kTicksBetweenPlayerScans) {
        scan_fighters();
        f.since_players = 0;
    }
    if (UNLIKELY(f.asked)) try_respawn_dragon();
    if (f.bar.players.empty()) {
        if (UNLIKELY(f.held)) {
            hold_arena(false);
            keep_fight();  // (it flies on for as long as its chunks are here)
        }
        return;
    }
    if (UNLIKELY(!f.held)) hold_arena(true);
    if (UNLIKELY(!f.arena_ready) && !arena_loaded()) return;
    if (UNLIKELY(f.needs_scan)) {
        scan_for_dragon();
        f.needs_scan = false;
        fight_changed();
    }
    if (UNLIKELY(f.stage != RespawnStage::kNone)) {
        std::vector<entity::Handle> crystals;
        for (const Uuid& id : f.crystals)
            if (const u32 row = ents_.find(id); row != kNone && ents_.type[row] == entity_type::kEndCrystal)
                crystals.push_back(ents_.handle(row));
        if (crystals.empty()) return abort_respawn();
        f.unsaved = true;
        respawn_tick(crystals, f.respawn_time++);
    }
    if (f.killed) return;
    // (Vanilla, which always makes one, asks every tick while there is none. Where none could be made - the table is full - the
    // whole of it would be walked every tick to hear the same.)
    if ((!f.has_dragon && !f.no_dragon) || ++f.since_seen >= kTicksBeforeDragonRespawn) {
        find_or_create_dragon();
        f.since_seen = 0;
    }
    if (++f.since_crystals >= kTicksBetweenCrystalScans) count_crystals();
    if (++f.since_kept >= kTicksBetweenKeeps) keep_fight();
}

// updatePlayers: the bar is for whoever lives and is within 192 blocks of the place the dragon is made at (validPlayer:
// "ENTITY_STILL_ALIVE.and(withinDistance(...))", which is no further than that) - a spectator, too. (Who leaves the end, or the
// server, is off it at once: Game::leave_bars.)
void Game::scan_fighters() {
    DragonFight& f = *fight_;
    const auto valid = [&](u32 pi) {
        if ((ents_.flags[pi] & entity::flag::kGone) || players_[pi].dead || !alive(pi)) return false;
        const double dx = ents_.x[pi], dy = ents_.y[pi] - kDragonSpawnY, dz = ents_.z[pi];
        return dx * dx + dy * dy + dz * dz <= kFightRange * kFightRange;
    };
    const u32 np = static_cast<u32>(players_.size());
    if (LIKELY(np == 0 && f.bar.players.empty())) return;
    for (u32 pi = 0; pi < np; ++pi)
        if (valid(pi)) bar_add(f.bar, pi);
    for (usize i = f.bar.players.size(); i-- > 0;) {
        const u32 pi = ents_.resolve(f.bar.players[i]);
        if (pi < np && !valid(pi)) bar_remove(f.bar, pi);
    }
}

// TicketType.DRAGON, put down (`on`) and taken up.
void Game::hold_arena(bool on) {
    DragonFight& f = *fight_;
    f.held = on;
    f.arena_ready = false;
    const i32 by = on ? 1 : -1;
    for (i32 cz = -kArenaBlocks; cz <= kArenaBlocks; ++cz)
        for (i32 cx = -kArenaBlocks; cx <= kArenaBlocks; ++cx)
            if (world::Chunk* c = world_.find(cx, cz))
                world_.simulate(*c, std::max(std::abs(cx), std::abs(cz)) <= kArenaEntities ? by : 0, by, true);
}

// isArenaLoaded - which in vanilla asks for one row of the arena's chunks, that at its southern edge, and for the entities of the
// nine about the middle: the others it reads as it comes to them. Here all must tick before anything goes on; they are asked for
// from the middle out, and once here they stay for as long as they are held.
bool Game::arena_loaded() {
    bool all = true;
    for (i32 ring = 0; ring <= kArenaHeld; ++ring)
        for (i32 cz = -ring; cz <= ring; ++cz)
            for (i32 cx = -ring; cx <= ring; cx += std::abs(cz) == ring || ring == 0 ? 1 : 2 * ring) {
                if (const world::Chunk* c = world_.find(cx, cz)) {
                    all &= c->ticking || ring > kArenaSizeChunks;
                } else {
                    all = false;
                    world_.request(cx, cz);
                }
            }
    return fight_->arena_ready = all;
}

// ---------------------------------------------------------------------------- an end nothing is known of

// scanState: a world from before its fight was kept - of which a new one is the simplest. Where a way home stands open the dragon
// was killed; where not even a shut one stands, one is made. (An end gateway is a TheEndPortalBlockEntity as well, and tells the
// same.)
void Game::scan_for_dragon() {
    DragonFight& f = *fight_;
    LOG_INFO("Scanning for legacy world dragon fight...");
    const bool active = active_exit_portal();
    if (active) {
        LOG_INFO("Found that the dragon has been killed in this world already.");
        f.killed_before = true;
        // (Where it stands is remembered as it is seen: vanilla looks for it when a crystal is put down.)
        if (PodiumMatch match; find_exit_portal(match))
            LOG_DEBUG("The way home is at %d, %d, %d", f.portal.x, f.portal.y, f.portal.z);
    } else {
        LOG_INFO("Found that the dragon has not yet been killed in this world.");
        f.killed_before = false;
        if (PodiumMatch match; !find_exit_portal(match)) spawn_exit_portal(false);
    }
    if (const u32 dragon = dragon_here(); dragon == kNone) {
        f.killed = true;
    } else {
        f.has_dragon = true, f.dragon = ents_.uuid[dragon];
        f.keep_asked = true;
        LOG_INFO("Found that there's a dragon still alive (%s)", text::uuid_string(f.dragon).c_str());
        f.killed = false;
        if (!active) {
            LOG_INFO("But we didn't have a portal, let's remove it.");
            remove_entity(ents_.slot[dragon]);
            f.has_dragon = false, f.dragon = {};
        }
    }
    if (!f.killed_before && f.killed) f.killed = false;
}

// hasActiveExitPortal: "blockEntity instanceof TheEndPortalBlockEntity", in the chunks within eight of the middle.
bool Game::active_exit_portal() const {
    for (i32 cx = -kArenaSizeChunks; cx <= kArenaSizeChunks; ++cx)
        for (i32 cz = -kArenaSizeChunks; cz <= kArenaSizeChunks; ++cz)
            if (const world::Chunk* c = world_.find(cx, cz))
                for (u32 i = 0; i < c->block_entity_count; ++i)
                    if (c->block_entities[i].type == gen::block_entity_type::kEndPortal ||
                        c->block_entities[i].type == gen::block_entity_type::kEndGateway)
                        return true;
    return false;
}

// BlockPattern.find(level, from): the pattern's front top left anywhere from `from` to six blocks on, x first, then y, then z, in
// each of the twenty-four ways it can lie - the first that matches.
bool Game::podium_at(BlockPos from, PodiumMatch& match) const {
    constexpr i32 kReach = std::max(kPatternSize, kPatternDepth);
    for (i32 z = 0; z < kReach; ++z)
        for (i32 y = 0; y < kReach; ++y)
            for (i32 x = 0; x < kReach; ++x)
                for (u32 fwd = 0; fwd < 6; ++fwd)
                    for (u32 up = 0; up < 6; ++up) {
                        if (up == fwd || up == world::opposite(fwd)) continue;
                        PodiumMatch m;
                        m.origin = {from.x + x, from.y + y, from.z + z};
                        const i32 f[3] = {world::kStepX[fwd], world::kStepY[fwd], world::kStepZ[fwd]};
                        const i32 v[3] = {world::kStepX[up], world::kStepY[up], world::kStepZ[up]};
                        for (u32 a = 0; a < 3; ++a) {
                            m.forwards[a] = f[a], m.up[a] = v[a];
                            m.right[a] = f[(a + 1) % 3] * v[(a + 2) % 3] - f[(a + 2) % 3] * v[(a + 1) % 3];  // Vec3i.cross
                        }
                        const bool all = std::all_of(kAsked.begin(), kAsked.end(), [&](const Cell& cell) {
                            const BlockPos at = m.at(cell.x, cell.y, cell.z);
                            return world_.block(at.x, at.y, at.z) == kBedrock;
                        });
                        if (!all) continue;
                        match = m;
                        return true;
                    }
    return false;
}

// findExitPortal: from a portal's block entity, wherever in the arena one is, or down the column in the middle. Where it is found
// for the first time it is remembered.
bool Game::find_exit_portal(PodiumMatch& match) {
    DragonFight& f = *fight_;
    const auto found = [&] {
        if (f.has_portal) return true;
        f.has_portal = true;
        f.portal = match.at(3, 3, 3);
        f.unsaved = true;
        return true;
    };
    for (i32 cx = -kArenaSizeChunks; cx <= kArenaSizeChunks; ++cx)
        for (i32 cz = -kArenaSizeChunks; cz <= kArenaSizeChunks; ++cz) {
            const world::Chunk* c = world_.find(cx, cz);
            if (!c) continue;
            for (u32 i = 0; i < c->block_entity_count; ++i) {
                const world::BlockEntityRef& be = c->block_entities[i];
                if (be.type != gen::block_entity_type::kEndPortal && be.type != gen::block_entity_type::kEndGateway) continue;
                if (podium_at({cx * 16 + (be.xz >> 4), be.y, cz * 16 + (be.xz & 15)}, match)) return found();
            }
        }
    const world::Chunk* c = world_.find(0, 0);
    if (!c) return false;
    // Down the column in the middle - in vanilla through every way the pattern can lie about every block of it, half a million
    // of them where there is none: as an end is first come to, and as its dragon is called. What has no bedrock in its reach is
    // no place for it: six blocks back from where it begins, and twelve on.
    constexpr i32 kBack = kPatternSize - 1, kOn = 2 * (kPatternSize - 1);
    const i32 top = world_.min_y() + static_cast<i32>(c->motion_blocking_at(0));
    const auto bedrock_in = [&](i32 y) {
        for (i32 z = -kBack; z <= kOn; ++z)
            for (i32 x = -kBack; x <= kOn; ++x)
                if (world_.block(x, y, z) == kBedrock) return true;
        return false;
    };
    i32 looked = top + kOn + 1, lowest = looked + kOn + 1;  // the layers from `looked` up are known, and `lowest` has bedrock
    for (i32 y = top; y >= world_.min_y(); --y) {
        for (; looked > y - kBack; --looked)
            if (bedrock_in(looked - 1)) lowest = looked - 1;
        if (lowest <= y + kOn && podium_at({0, y, 0}, match)) return found();
    }
    return false;
}

// ---------------------------------------------------------------------------- the dragon

// ServerLevel.getDragons: "getEntities(EntityTypes.ENDER_DRAGON, LivingEntity::isAlive)", the first. (Asked when none has been
// seen for a minute, and of an end nothing is known of: the table is walked.)
u32 Game::dragon_here() const {
    for (u32 row = static_cast<u32>(players_.size()), n = ents_.size(); row < n; ++row)
        if (UNLIKELY(ents_.type[row] == entity_type::kEnderDragon) && alive(row)) return row;
    return kNone;
}

void Game::find_or_create_dragon() {
    const u32 dragon = dragon_here();
    if (dragon == kNone) {
        LOG_DEBUG("Haven't seen the dragon, respawning it");
        create_dragon();
        return;
    }
    LOG_DEBUG("Haven't seen our dragon, but found another one to use.");
    if (!fight_->has_dragon || fight_->dragon != ents_.uuid[dragon]) fight_->kept_in.clear(), fight_->going.clear();
    fight_->has_dragon = true, fight_->dragon = ents_.uuid[dragon];
    fight_->keep_asked = true;
    fight_changed();
}

// createNewDragon. False: there is none ("dragon == null").
bool Game::create_dragon() {
    const u32 row = spawn_dragon(0.0, kDragonSpawnY, 0.0, random_float() * 360.0f, dragon_phase::kHoldingPattern);
    fight_->no_dragon = row == kNone;
    if (row == kNone) return false;
    fight_->has_dragon = true, fight_->dragon = ents_.uuid[row];
    fight_->kept_in.clear(), fight_->going.clear();
    fight_->keep_asked = true;
    fight_changed();
    return true;
}

// updateDragon, of every tick of a dragon.
void Game::fight_sees_dragon(u32 row) {
    if (!fights_with(row)) return;
    DragonFight& f = *fight_;
    bar_progress(f.bar, health(row) / max_health(row));
    f.since_seen = 0;
    // "if (dragon.hasCustomName()) dragonEvent.setName(dragon.getDisplayName())" - made anew where the name is another.
    const entity::Cold* cold = ents_.cold(row);
    if (LIKELY(!cold || cold->name.empty()) || (cold->name == f.bar_for && f.bar_teams == teams_seen_)) return;
    f.bar_for = cold->name, f.bar_teams = teams_seen_;
    base::ByteBuf name;
    display_name(row).encode(name);
    bar_name(f.bar, {name.data, name.len});
}

// setDragonKilled: the bar goes, the way home opens, a gateway to the outer islands with it - and, the first time in this world,
// the egg is on the pillar.
void Game::fight_dragon_killed(u32 row) {
    if (!fights_with(row)) return;
    DragonFight& f = *fight_;
    // It is gone from where it dies, and from wherever it stood when a chunk was written.
    keep_fight();
    const i32 x = floor_int(ents_.x[row]), z = floor_int(ents_.z[row]);
    save_with_fight(x, z, x, z);
    for (const u64 chunk : f.kept_in) {
        const i32 cx = static_cast<i32>(static_cast<u32>(chunk >> 32)), cz = static_cast<i32>(static_cast<u32>(chunk));
        save_with_fight(cx * 16, cz * 16, cx * 16, cz * 16);
    }
    bar_progress(f.bar, 0.0f);
    bar_visible(f.bar, false);
    spawn_exit_portal(true);
    spawn_gateway();
    if (!f.killed_before) {
        // "setBlockAndUpdate(getHeightmapPos(MOTION_BLOCKING, getPodiumLocation(origin)), Blocks.DRAGON_EGG.defaultBlockState())"
        have_chunks_about(0, 0);
        const world::Chunk* c = world_.find(0, 0);
        set_block({0, world_.min_y() + static_cast<i32>(c->motion_blocking_at(0)), 0},
                  static_cast<BlockState>(gen::block::kDragonEgg));
        save_with_fight(0, 0, 0, 0);
    }
    f.killed_before = true;
    f.killed = true;
    fight_changed();
}

// ---------------------------------------------------------------------------- what it builds

// The nine chunks about a block are in the world and tick, which is what a feature is placed in. While the arena is held they
// are, and then this is nine lookups; else - a crystal is put down as the first chunks come in, a dragon dies far out - they are
// read here and now, as vanilla reads any chunk it asks for.
void Game::have_chunks_about(i32 x, i32 z) {
    for (i32 cz = (z >> 4) - 1; cz <= (z >> 4) + 1; ++cz)
        for (i32 cx = (x >> 4) - 1; cx <= (x >> 4) + 1; ++cx)
            if (const world::Chunk* c = world_.find(cx, cz); UNLIKELY(!c || !c->ticking)) {
                chunks_here(x - 16, z - 16, x + 16, z + 16, true, true);
                return;
            }
}

// spawnExitPortal: where there is none yet, on the ground in the middle - under what bedrock is there, but no lower than 63 for
// it.
void Game::spawn_exit_portal(bool active) {
    DragonFight& f = *fight_;
    if (!f.has_portal) {
        have_chunks_about(0, 0);
        const world::Chunk* c = world_.find(0, 0);
        BlockPos at{0, world_.min_y() + static_cast<i32>(c->motion_blocking_no_leaves_at(0)) - 1, 0};
        while (state_for_client(at) == kBedrock && at.y > 63) --at.y;
        at.y = std::max(world_.min_y() + 1, at.y);
        f.has_portal = true, f.portal = at;
        f.unsaved = true;
    }
    const worldgen::Pos at{f.portal.x, f.portal.y, f.portal.z};
    have_chunks_about(at.x, at.z);
    live_run(f.portal, [&](worldgen::Decorator& decorator) { decorator.place_end_podium(active, at); });
    save_with_fight(at.x - 4, at.z - 4, at.x + 4, at.z + 4);
}

// spawnNewGateway: at the last of the places that are left, on the circle of 96 blocks - EndFeatures.END_GATEWAY_DELAYED, one
// that finds where it leads when somebody goes through it (server/portals.cpp).
void Game::spawn_gateway() {
    DragonFight& f = *fight_;
    if (f.gateways.empty()) return;
    const u32 gateway = f.gateways.back();
    f.gateways.pop_back();
    f.unsaved = true;
    const BlockPos at = gateway_place(gateway);
    level_event(kEventGatewaySpawn, at, 0);
    have_chunks_about(at.x, at.z);
    live_run(at, [&](worldgen::Decorator& decorator) { decorator.place_end_gateway(nullptr, false, {at.x, at.y, at.z}); });
    save_with_fight(at.x - 1, at.z - 1, at.x + 1, at.z + 1);
}

// ---------------------------------------------------------------------------- the crystals

namespace {
// EndSpike.getTopBoundingBox: the whole height of the world over the spike, as wide as it is ("DimensionType.MIN_Y", "MAX_Y").
world::Aabb over_spike(const worldgen::EndSpike& s) {
    return {{static_cast<double>(s.x - s.radius), -2032.0, static_cast<double>(s.z - s.radius)},
            {static_cast<double>(s.x + s.radius), 2031.0, static_cast<double>(s.z + s.radius)}};
}
}  // namespace

// updateCrystalCount
void Game::count_crystals() {
    DragonFight& f = *fight_;
    f.since_crystals = 0;
    f.alive_crystals = 0;
    std::vector<u32> rows;
    for (const worldgen::EndSpike& spike : f.spikes) {
        crystals_in(over_spike(spike), rows);
        f.alive_crystals += static_cast<i32>(rows.size());
    }
    LOG_DEBUG("Found %d end crystals still alive", f.alive_crystals);
}

// resetSpikeCrystals: they can be hurt, and aim at nothing.
void Game::reset_spike_crystals() {
    std::vector<u32> rows;
    for (const worldgen::EndSpike& spike : fight_->spikes) {
        crystals_in(over_spike(spike), rows);
        for (const u32 row : rows) {
            set_crystal_invulnerable(row, false);
            set_beam_target(row, nullptr);
            save_with_fight(floor_int(ents_.x[row]), floor_int(ents_.z[row]), floor_int(ents_.x[row]), floor_int(ents_.z[row]));
        }
    }
}

// onCrystalDestroyed: one of those that call the dragon back ends that; of any other what is left is counted, and the dragon
// told.
void Game::crystal_destroyed(entity::Handle crystal, const Uuid& id, BlockPos at, const entity::DamageSource& source) {
    if (!fight_) return;
    DragonFight& f = *fight_;
    if (f.stage != RespawnStage::kNone && std::find(f.crystals.begin(), f.crystals.end(), id) != f.crystals.end())
        return abort_respawn();
    count_crystals();
    if (!f.killed && f.crystals_gone.size() < kMostCrystals) f.crystals_gone.push_back(at);
    if (!f.has_dragon) return;
    const u32 row = ents_.find(f.dragon);
    if (row != kNone && ents_.type[row] == entity_type::kEnderDragon) dragon_lost_crystal(row, crystal, at, source);
}

// ---------------------------------------------------------------------------- the dragon called back

// tryRespawn: with the dragon dead and nobody calling it yet, a crystal on each of the four sides of the way home - three blocks
// from its pillar, on the rim - calls it.
//
// Vanilla's findExitPortal has the chunks within eight loaded as it comes to them. Here they are asked for, held, and this is
// asked again with the next loop until they are there (tick_fight): of an end half of which is missing it would be said that
// there is no way home, and another built over it.
void Game::try_respawn_dragon() {
    if (!fight_) return;
    DragonFight& f = *fight_;
    f.asked = false;
    if (!f.killed || f.stage != RespawnStage::kNone) return;
    if (!f.has_portal) {
        if (!portal_chunks_here()) {
            f.asked = true;
            return;
        }
        LOG_DEBUG("Tried to respawn, but need to find the portal first.");
        if (PodiumMatch match; find_exit_portal(match)) {
            LOG_DEBUG("Found the exit portal & saved its location for next time.");
        } else {
            LOG_DEBUG("Couldn't find a portal, so we made one.");
            spawn_exit_portal(true);
        }
    }
    // Direction.Plane.HORIZONTAL
    static constexpr u32 kHorizontal[4] = {world::kNorth, world::kEast, world::kSouth, world::kWest};
    std::vector<Uuid> crystals;
    std::vector<u32> rows;
    for (const u32 side : kHorizontal) {  // "new AABB(center.relative(direction, 3))", of "location.above(1)"
        const double x = f.portal.x + 3 * world::kStepX[side], y = f.portal.y + 1, z = f.portal.z + 3 * world::kStepZ[side];
        crystals_in({{x, y, z}, {x + 1.0, y + 1.0, z + 1.0}}, rows);
        if (rows.empty()) return;
        for (const u32 row : rows) crystals.push_back(ents_.uuid[row]);
    }
    if (!portal_chunks_here()) {  // (respawnDragon looks for every way home there is)
        f.asked = true;
        return;
    }
    LOG_DEBUG("Found all crystals, respawning dragon.");
    respawn_dragon(std::move(crystals));
}

// What find_exit_portal reads: the chunks a portal's block entity may be in, and those its pattern reaches into.
bool Game::portal_chunks_here() {
    constexpr i32 kReach = kArenaSizeChunks + 1;
    bool all = true;
    for (i32 cz = -kReach; cz <= kReach; ++cz)
        for (i32 cx = -kReach; cx <= kReach; ++cx)
            if (!world_.find(cx, cz)) all = false, world_.request(cx, cz);
    return all;
}

// respawnDragon: every way home there is becomes end stone - what is bedrock or portal in the box of the pattern -, and in its
// place stands one that is shut.
void Game::respawn_dragon(std::vector<Uuid> crystals) {
    DragonFight& f = *fight_;
    // (Each that is found is taken apart, so the next search finds another or none. Where a block would not go - it stands in a
    // chunk that does not tick - vanilla would search for ever.)
    bool took = true;
    for (PodiumMatch match; took && find_exit_portal(match);) {
        took = false;
        for (i32 x = 0; x < kPatternSize; ++x)
            for (i32 y = 0; y < kPatternSize; ++y)
                for (i32 z = 0; z < kPatternDepth; ++z) {
                    const BlockPos at = match.at(x, y, z);
                    const BlockState block = world_.block(at.x, at.y, at.z);
                    if (block != kBedrock && block != kEndPortal) continue;
                    took |= set_block(at, static_cast<BlockState>(gen::block::kEndStone));
                }
        save_with_fight(match.origin.x - kPatternSize, match.origin.z - kPatternSize, match.origin.x + kPatternSize,
                        match.origin.z + kPatternSize);
    }
    f.stage = RespawnStage::kStart;
    f.respawn_time = 0;
    spawn_exit_portal(false);
    if (crystals.size() > kMostCrystals) crystals.resize(kMostCrystals);
    f.crystals = std::move(crystals);
    fight_changed();
}

// abortRespawnSequence: one of the crystals is gone - and with it the calling, whatever has been made of the spikes by then.
void Game::abort_respawn() {
    DragonFight& f = *fight_;
    LOG_DEBUG("Aborting respawn sequence");
    f.stage = RespawnStage::kNone;
    f.respawn_time = 0;
    reset_spike_crystals();
    spawn_exit_portal(true);
    fight_changed();
}

// setRespawnStage: the next stage begins at nought; the last is that the dragon is here.
void Game::set_respawn_stage(RespawnStage stage) {
    DragonFight& f = *fight_;
    f.respawn_time = 0;
    if (stage == RespawnStage::kEnd) {
        f.stage = RespawnStage::kNone;
        f.killed = false;
        // "for (ServerPlayer player : dragonEvent.getPlayers()) CriteriaTriggers.SUMMONED_ENTITY.trigger(player, dragon)"
        if (create_dragon())
            for (usize i = 0; i < f.bar.players.size(); ++i)
                if (const u32 pi = ents_.resolve(f.bar.players[i]), dragon = ents_.find(f.dragon); pi < players_.size())
                    Criteria::summoned_entity(*this, pi, dragon);
    } else {
        f.stage = stage;
    }
    fight_changed();
}

// DragonRespawnStage.tick, of the stage it is in. `time` is what respawnTime was before this tick counted it up; a stage that is
// set has it at nought again.
void Game::respawn_tick(std::vector<entity::Handle>& crystals, i32 time) {
    const auto aim = [&](const BlockPos& at) {
        for (const entity::Handle h : crystals)
            if (const u32 row = ents_.resolve(h); row != kNone) set_beam_target(row, &at);
    };
    const auto roar = [&] { level_event(kEventDragonSummoned, kSummonedAt, 0); };
    switch (fight_->stage) {
        case RespawnStage::kStart:
            aim(kSummonedAt);
            set_respawn_stage(RespawnStage::kPreparingToSummonPillars);
            break;
        case RespawnStage::kPreparingToSummonPillars:
            if (time >= 100)
                set_respawn_stage(RespawnStage::kSummoningPillars);
            else if (time == 0 || time == 50 || time == 51 || time == 52 || time >= 95)
                roar();
            break;
        case RespawnStage::kSummoningPillars: {
            // Forty ticks a spike: in the first the beams turn to its top, in the last it is made anew.
            constexpr i32 kInterval = 40;
            const bool start = time % kInterval == 0, end = time % kInterval == kInterval - 1;
            if (!start && !end) break;
            const i32 index = time / kInterval;
            if (index >= static_cast<i32>(worldgen::kEndSpikes)) {
                if (start) set_respawn_stage(RespawnStage::kSummoningDragon);
                break;
            }
            const worldgen::EndSpike spike = fight_->spikes[index];
            if (start)
                aim({spike.x, spike.height + 1, spike.z});
            else
                remake_spike(spike);
            break;
        }
        case RespawnStage::kSummoningDragon:
            if (time >= 100) {
                set_respawn_stage(RespawnStage::kEnd);
                reset_spike_crystals();
                // Each of them: "crystal.setBeamTarget(null); level.explode(crystal, getX(), getY(), getZ(), 6.0f, NONE);
                // crystal.discard()". The first blast is the end of the others as well (hurtServer), and they blow up in their
                // turn all the same, each where it stood.
                struct Standing {
                    entity::Handle who;
                    double at[3];
                };
                std::vector<Standing> standing;
                for (const entity::Handle h : crystals)
                    if (const u32 row = ents_.resolve(h); row != kNone)
                        standing.push_back({h, {ents_.x[row], ents_.y[row], ents_.z[row]}});
                Blast blast = tnt_blast();
                blast.keeps_blocks = true;
                save_with_fight(fight_->portal.x - 4, fight_->portal.z - 4, fight_->portal.x + 4, fight_->portal.z + 4);
                for (const Standing& s : standing) {
                    const u32 row = ents_.resolve(s.who), slot = row == kNone ? kNone : ents_.slot[row];
                    if (row != kNone) set_beam_target(row, nullptr);
                    explode(s.at[0], s.at[1], s.at[2], 6.0f, slot, &blast);
                    if (ents_.resolve(s.who) != kNone) remove_entity(slot);
                }
            } else if (time >= 80) {
                roar();
            } else if (time == 0) {
                aim(kSummonedAt);
            } else if (time < 5) {
                roar();
            }
            break;
        default: break;
    }
}

// DragonRespawnStage.SUMMONING_PILLARS, as it ends with a spike. What is within ten blocks of its top is taken away; there is a
// blast, the end of a crystal that was there still; and it is placed as it was when the world was new, with a crystal nothing
// hurts, whose beam goes where the dragon will be.
void Game::remake_spike(const worldgen::EndSpike& spike) {
    constexpr i32 kRadius = 10;
    have_chunks_about(spike.x, spike.z);
    for (i32 z = spike.z - kRadius; z <= spike.z + kRadius; ++z)
        for (i32 y = spike.height - kRadius; y <= spike.height + kRadius; ++y)
            for (i32 x = spike.x - kRadius; x <= spike.x + kRadius; ++x)
                if (world_.block(x, y, z) != world::kAir) remove_block({x, y, z});
    Blast blast = tnt_blast();
    blast.interaction = Blast::kBlock;
    explode(static_cast<double>(static_cast<float>(spike.x) + 0.5f), spike.height,
            static_cast<double>(static_cast<float>(spike.z) + 0.5f), 5.0f, kNone, &blast);
    live_run({spike.x, spike.height, spike.z}, [&](worldgen::Decorator& decorator) {
        decorator.place_spike_pillar(spike);
        decorator.place_spike_top(spike);
    });
    spawn_crystal(spike.x + 0.5, spike.height + 1, spike.z + 0.5, random_float() * 360.0f, true, &kSummonedAt, true);
    save_with_fight(spike.x - kRadius, spike.z - kRadius, spike.x + kRadius, spike.z + kRadius);
}

}  // namespace server
