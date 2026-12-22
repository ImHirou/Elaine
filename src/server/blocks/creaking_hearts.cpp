// SPDX-License-Identifier: GPL-3.0-or-later
// The creaking heart (26.3): between two pale oak logs that lie as it does it is awake by night and sleeps by day; awake it
// makes a creaking for a player who comes near, minds how far that one goes - a comparator reads it - and takes the blows
// that are dealt it, which grow resin on the logs about. The creaking is gone when its heart is, whatever takes that.
// Each function names the method it follows:
//   CreakingHeartBlock (updateState, hasRequiredLogs, tick, getStateForPlacement, onExplosionHit, playerWillDestroy,
//   tryAwardExperience, getAnalogOutputSignal), CreakingHeartBlockEntity (serverTick, updateCreakingState, distanceToCreaking,
//   setCreakingInfo, clearCreakingInfo, getCreakingProtector, spawnProtector, creakingHurt, spreadResin, emitParticles,
//   preRemoveSideEffects, removeProtector, isProtector, computeAnalogOutputSignal, loadAdditional, saveAdditional, getUpdateTag),
//   SpawnUtil.trySpawnMob, SpawnUtil.Strategy.ON_TOP_OF_COLLIDER_NO_LEAVES, BlockPos.breadthFirstTraversal
//
// A heart is a Gadget with an entry of Game::hearts_ (CreakingHeart). The creaking - what it looks at, how it is hurt and
// falls to pieces - is server/mobs/mob_creaking.cpp's.
//
// What is NOT here: animateTick, a client's.
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "server/dimensions.hpp"
#include "server/game.hpp"
#include "server/mobs/spawning.hpp"
#include "server/save/tag_values.hpp"
#include "world/shapes.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace heart = proto::gen::props::creaking_heart;
namespace logs = proto::gen::creaking;

namespace {

constexpr u32 kNone = entity::kNone;

constexpr double kDetectionRange = 32.0;               // PLAYER_DETECTION_RANGE
constexpr double kRoamingRadius = 32.0;                // CREAKING_ROAMING_RADIUS
constexpr double kTooFar = 34.0;                       // DISTANCE_CREAKING_TOO_FAR
constexpr i32 kSpawnRangeXz = 16, kSpawnRangeY = 8;    // SPAWN_RANGE_XZ, SPAWN_RANGE_Y
constexpr i32 kAttempts = 5;                           // ATTEMPTS_PER_SPAWN
constexpr i32 kUpdateTicks = 20, kUpdateVariance = 5;  // UPDATE_TICKS, UPDATE_TICKS_VARIANCE
constexpr i32 kHurtTicks = 100, kHurtInterval = 10;    // HURT_CALL_TOTAL_TICKS, HURT_CALL_INTERVAL
constexpr i32 kHurtParticleTicks = 50;                 // HURT_CALL_PARTICLE_TICKS
constexpr i64 kGracePeriod = 30;                       // TICKS_GRACE_PERIOD
constexpr u32 kResinDepth = 2, kResinCount = 64;       // MAX_DEPTH, MAX_COUNT
constexpr i32 kOrange = 16545810, kGray = 6250335;     // Creaking.CREAKING_ORANGE, CREAKING_GRAY
constexpr double kBorder = 29999984.0;                 // WorldBorder, of which this server has the one it is made as
constexpr u8 kPoof = 60;                               // "level.broadcastEntityEvent(creaking, 60)"

// CreakingHeartState, as the state's index has it.
enum : u32 { kUprooted, kDormant, kAwake };

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }

u32 offset_of(BlockState s) { return s - world::block_info_of(s).first_state; }
u32 axis_of(BlockState s) { return offset_of(s) / heart::kAxisStride; }  // x, y, z
u32 awakeness(BlockState s) { return offset_of(s) / heart::kCreaking_heart_stateStride % 3; }
bool natural(BlockState s) { return offset_of(s) / heart::kNaturalStride % 2 == 0; }  // (natural: true, false)
BlockState with_state(BlockState s, u32 state) {
    return static_cast<BlockState>(s + (state - awakeness(s)) * heart::kCreaking_heart_stateStride);
}

// "state.is(BlockTags.PALE_OAK_LOGS)" (gen::creaking::kPaleOakLogs: gen.py holds them to being blocks of an axis alone).
bool pale_oak_log(BlockState s) {
    const u32 block = world::block_of(s);
    return std::find(std::begin(logs::kPaleOakLogs), std::end(logs::kPaleOakLogs), block) != std::end(logs::kPaleOakLogs);
}

// MultifaceBlock.hasFace, of a clump of resin: down, east, north, south, up, waterlogged, west - a face that is there is `true`.
bool has_clump(BlockState s, const BlockInfo& resin, u32 dir) {
    namespace mf = proto::gen::props::multiface;
    static constexpr u32 kStride[6] = {mf::kDownStride,  mf::kUpStride,   mf::kNorthStride,
                                       mf::kSouthStride, mf::kWestStride, mf::kEastStride};
    return world::shapes::flag(s, resin, kStride[dir]);
}

// Util.shuffledCopy(Direction.values(), random): "for (i = size; i > 1; i--) swap(i - 1, random.nextInt(i))".
template <class Draw>
std::array<u8, 6> shuffled_directions(Draw&& next_int) {
    std::array<u8, 6> dirs = {world::kDown, world::kUp, world::kNorth, world::kSouth, world::kWest, world::kEast};
    for (u32 i = 6; i > 1; --i) std::swap(dirs[i - 1], dirs[next_int(i)]);
    return dirs;
}

// AABB.getCenter
void center_of(const world::Aabb& box, double out[3]) {
    for (u32 a = 0; a < 3; ++a) out[a] = box.min[a] + 0.5 * (box.max[a] - box.min[a]);  // Mth.lerp(0.5, min, max)
}

}  // namespace

// ---------------------------------------------------------------------------- the block

// EnvironmentAttributes.CREAKING_ACTIVE: not by itself, and where there is a day while its timeline says so - in the nether
// and in the end never.
bool Game::creaking_active() const {
    if (!type_of(kDimensions[dimension_]).has_day) return false;
    const i64 day = clocks_[gen::reg::world_clock::kOverworld].total_ticks % 24000;
    return day >= logs::kActiveFrom && day < logs::kActiveUntil;
}

// CreakingHeartBlock.hasRequiredLogs: a pale oak log at either end of its axis, each lying as it does.
bool Game::heart_has_logs(BlockState state, BlockPos pos) const {
    static constexpr u8 kEnds[3][2] = {{world::kWest, world::kEast}, {world::kDown, world::kUp}, {world::kNorth, world::kSouth}};
    const u32 axis = axis_of(state);
    for (const u32 dir : kEnds[axis]) {
        const BlockState at = state_for_client(step(pos, dir));
        if (!pale_oak_log(at) || offset_of(at) != axis) return false;
    }
    return true;
}

// CreakingHeartBlock.updateState: one that was uprooted and has its logs now sleeps, or wakes. (That one has them no more is its
// block entity's to find: updateCreakingState.)
BlockState Game::heart_state(BlockState state, BlockPos pos) const {
    if (awakeness(state) != kUprooted || !heart_has_logs(state, pos)) return state;
    return with_state(state, creaking_active() ? kAwake : kDormant);
}

// CreakingHeartBlock.getStateForPlacement: "defaultBlockState().setValue(AXIS, context.getClickedFace().getAxis())"
BlockState Game::heart_for_placement(const sb::UseItemOn& u, const BlockInfo& block, BlockPos at) const {
    static constexpr u8 kAxisOf[6] = {1, 1, 2, 2, 0, 0};  // Direction.getAxis: down, up: y; north, south: z; west, east: x
    const u32 axis = kAxisOf[u.direction];
    return heart_state(static_cast<BlockState>(block.first_state + axis * heart::kAxisStride +
                                               offset_of(block.default_state) % heart::kAxisStride),
                       at);
}

// CreakingHeartBlock.tick
void Game::tick_heart_block(BlockState state, BlockPos pos) {
    if (const BlockState now = heart_state(state, pos); now != state) set_block(pos, now);
}

// ---------------------------------------------------------------------------- its entry

CreakingHeart* Game::heart_of(u32 gadget) {
    const i32 entry = gadgets_[gadget].value - 1;
    return entry >= 0 && static_cast<usize>(entry) < hearts_.size() && hearts_[entry].gadget == gadget ? &hearts_[entry]
                                                                                                       : nullptr;
}

// "level.getBlockEntity(pos) instanceof CreakingHeartBlockEntity": of any place - a tag may name one -, null where there is none.
CreakingHeart* Game::heart_at(BlockPos pos) {
    if (pos.y < world_.min_y() || pos.y > world_.max_y() || !world_.find(pos.x >> 4, pos.z >> 4)) return nullptr;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) ||
        world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind != block_kind::kCreakingHeart)
        return nullptr;
    return heart_of(ref->data);
}

void Game::new_heart(u32 gadget) {
    u32 entry;
    if (!heart_free_.empty()) {
        entry = heart_free_.back();
        heart_free_.pop_back();
    } else {
        entry = static_cast<u32>(hearts_.size());
        hearts_.emplace_back();
    }
    hearts_[entry] = {};
    hearts_[entry].gadget = gadget;
    gadgets_[gadget].value = static_cast<i32>(entry) + 1;
}

void Game::heart_freed(u32 gadget) {
    if (CreakingHeart* h = heart_of(gadget)) {
        *h = {};
        heart_free_.push_back(static_cast<u32>(h - hearts_.data()));
    }
}

// CreakingHeartBlockEntity.loadAdditional: "input.read("creaking", UUIDUtil.CODEC).ifPresentOrElse(this::setCreakingInfo,
// this::clearCreakingInfo)" - setCreakingInfo(UUID): "ticksExisted = 0".
void Game::read_heart_tag(nbt::Tag tag, CreakingHeart& h) {
    Uuid id{};
    if (uuid_of(tag.get("creaking"), id)) {
        h.info = CreakingHeart::kItsUuid, h.uuid = id, h.who = 0;
        h.ticks_existed = 0;
    } else {
        h.info = CreakingHeart::kNobody;
    }
}

// CreakingHeartBlockEntity.saveAdditional - and what its clients are told of it (getUpdateTag: saveCustomOnly).
void Game::write_heart(const CreakingHeart& h, nbt::Writer& w) {
    if (h.info != CreakingHeart::kNobody) put_uuid(w, "creaking", h.uuid);
}

// The tag its record keeps: what it saves, and its components.
void Game::heart_record(u32 gadget, base::ByteBuf& out) const {
    out.clear();
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    if (const CreakingHeart* h = const_cast<Game*>(this)->heart_of(gadget)) write_heart(*h, w);
    nbt::Doc doc;
    if (const nbt::Tag components = kept_entry(gadgets_[gadget].keep, "components", doc); components.type == nbt::kCompound)
        w.put_raw("components", nbt::kCompound, components.bytes());
    w.end_compound();
}

// For the chunk's packet and with every change of its block (getUpdatePacket): an empty tag too.
void Game::show_heart(BlockPos pos) {
    const CreakingHeart* h = heart_at(pos);
    if (!h) return;
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    write_heart(*h, w);
    w.end_compound();
    world_.set_block_entity_tag(pos.x, pos.y, pos.z, {tag.data, tag.len});
}

// BlockEntity.setChanged: its chunk is to be saved again, and the comparators that read it hear - and what a client that comes
// to see it is told is another.
void Game::heart_changed(BlockPos pos) {
    world_.mark_dirty(pos.x, pos.z);
    show_heart(pos);
    update_neighbour_for_output_signal(pos, world::block_of(static_cast<BlockState>(gen::block::kCreakingHeart)));
}

// ---------------------------------------------------------------------------- whose heart it is

// CreakingHeartBlockEntity.getCreakingProtector: the creaking it made, while that is in the level; where that is gone - its chunk
// went, or its heart's did and came back - whoever has its UUID, for which it waits thirty of its ticks. Its row; kNone.
u32 Game::heart_protector(u32 gadget) {
    CreakingHeart* h = heart_of(gadget);
    if (!h || h->info == CreakingHeart::kNobody) return kNone;
    const BlockPos pos{gadgets_[gadget].x, gadgets_[gadget].y, gadgets_[gadget].z};
    if (h->info == CreakingHeart::kItself) {
        if (const u32 row = in_level(ents_.resolve(h->who)); row != kNone) return row;
        h->info = CreakingHeart::kItsUuid;  // "setCreakingInfo(creaking.getUUID())"
        h->ticks_existed = 0;
        heart_changed(pos);
        if (!(h = heart_of(gadget))) return kNone;
    }
    if (const u32 row = entity_with(h->uuid); row != kNone && ents_.type[row] == gen::entity_type::kCreaking) {
        h->info = CreakingHeart::kItself, h->who = ents_.handle(row);  // "setCreakingInfo(resolvedCreaking)"
        heart_changed(pos);
        return row;
    }
    if (h->ticks_existed >= kGracePeriod) {  // clearCreakingInfo
        h->info = CreakingHeart::kNobody;
        heart_changed(pos);
    }
    return kNone;
}

// Creaking.tick: "level().getBlockEntity(homePos) instanceof CreakingHeartBlockEntity heart && heart.isProtector(this)" - whether
// the heart it is bound to stands, and is its. (Vanilla has the chunk of the heart loaded for the question. Here one that is
// not there keeps its creaking for as long as that is no further from it than any heart lets one be: with its chunk comes
// the heart, which will know it by its UUID.)
bool Game::has_heart(u32 row) {
    const entity::Cold& c = *ents_.cold(row);
    const BlockPos home{c.home_pos[0], c.home_pos[1], c.home_pos[2]};
    if (UNLIKELY(!world_.find(home.x >> 4, home.z >> 4))) return heart_distance(row, home) <= kTooFar;
    const CreakingHeart* h = heart_at(home);
    return h && heart_protector(h->gadget) == row;
}

// CreakingHeartBlockEntity.distanceToCreaking: "Math.sqrt(creaking.distanceToSqr(Vec3.atBottomCenterOf(getBlockPos())))"
double Game::heart_distance(u32 row, BlockPos pos) const {
    const double dx = ents_.x[row] - (static_cast<double>(pos.x) + 0.5), dy = ents_.y[row] - static_cast<double>(pos.y),
                 dz = ents_.z[row] - (static_cast<double>(pos.z) + 0.5);
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// CreakingHeartBlockEntity.computeAnalogOutputSignal: fifteen for one that stands at its heart, nought for one at the end of
// its way - or for none.
i32 Game::heart_output(u32 gadget) {
    const u32 row = heart_protector(gadget);
    if (row == kNone) return 0;
    const Gadget& g = gadgets_[gadget];
    const double distance = heart_distance(row, {g.x, g.y, g.z});
    const double scaled = std::clamp(distance, 0.0, kRoamingRadius) / kRoamingRadius;
    return 15 - static_cast<i32>(std::floor(scaled * 15.0));
}

// CreakingHeartBlock.getAnalogOutputSignal: what its last tick found; of one that is uprooted, nothing.
i32 Game::heart_analog_signal(BlockState state, BlockPos pos) {
    if (awakeness(state) == kUprooted) return 0;
    const CreakingHeart* h = heart_at(pos);
    return h ? h->output : 0;
}

// CreakingHeartBlockEntity.removeProtector: the creaking falls to pieces - at once where nobody did it (`source` null), else it
// dies of that first, and twitches - and the heart has none any more.
void Game::remove_protector(u32 gadget, const DamageSource* source) {
    const u32 row = heart_protector(gadget);
    if (row == kNone) return;
    if (source)
        creaking_dies(row, *source);
    else
        creaking_tear_down(row);
    CreakingHeart* h = heart_of(gadget);
    if (!h) return;
    h->info = CreakingHeart::kNobody;
    heart_changed({gadgets_[gadget].x, gadgets_[gadget].y, gadgets_[gadget].z});
}

// ---------------------------------------------------------------------------- its tick

// Every heart in a chunk that ticks - of a block that is not uprooted, which has no ticker (CreakingHeartBlock.getTicker).
void Game::tick_hearts() {
    for (usize i = 0; i < hearts_.size(); ++i) {
        const u32 gadget = hearts_[i].gadget;
        if (gadget == kNone) continue;
        const BlockPos pos{gadgets_[gadget].x, gadgets_[gadget].y, gadgets_[gadget].z};
        const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
        if (UNLIKELY(!chunk || !chunk->ticking)) continue;
        const BlockState state = world_.block(pos.x, pos.y, pos.z);
        if (awakeness(state) != kUprooted) heart_tick(gadget, pos, state);
    }
}

// CreakingHeartBlockEntity.serverTick. (Whoever hears of a change may change blocks: the entry is looked for again behind each.)
void Game::heart_tick(u32 gadget, BlockPos pos, BlockState state) {
    CreakingHeart* h = heart_of(gadget);
    ++h->ticks_existed;
    const i32 output = heart_output(gadget);
    if (!(h = heart_of(gadget))) return;
    if (h->output != output) {
        h->output = output;
        update_neighbour_for_output_signal(pos, world::block_of(state));
        if (!(h = heart_of(gadget))) return;
    }
    if (UNLIKELY(h->emitter > 0)) {
        if (h->emitter > kHurtParticleTicks) {
            heart_trails(gadget, pos, 1, true);
            heart_trails(gadget, pos, 1, false);
            if (!(h = heart_of(gadget))) return;
        }
        if (h->emitter % kHurtInterval == 0) {
            // The blow is heard on its way from the creaking to the heart, ten times, and fainter each time.
            // (emitterTarget is there for as long as `emitter` is: creakingHurt sets both.)
            const u32 row = heart_protector(gadget);
            if (!(h = heart_of(gadget))) return;
            if (row != kNone) center_of(box_of(row), h->target);
            const double at[3] = {pos.x + 0.5, pos.y + 0.5, pos.z + 0.5};  // Vec3.atCenterOf
            const float progress = 0.2f + 0.8f * static_cast<float>(kHurtTicks - h->emitter) / 100.0f;
            i32 block[3];  // BlockPos.containing
            for (u32 a = 0; a < 3; ++a)
                block[a] = static_cast<i32>(std::floor((at[a] - h->target[a]) * static_cast<double>(progress) + h->target[a]));
            const float volume = static_cast<float>(h->emitter) / 2.0f / 100.0f + 0.5f;
            play_sound(gen::sound::kBlockCreakingHeartHurt, cb::Sound::kSourceBlocks, block[0] + 0.5, block[1] + 0.5,
                       block[2] + 0.5, volume, 1.0f);
        }
        --h->emitter;
    }
    if (h->ticker-- >= 0) return;
    h->ticker = static_cast<i32>(random_int(kUpdateVariance)) + kUpdateTicks;
    // updateCreakingState: without its logs - and with no creaking, which holds it - it is uprooted; else it is what the hour
    // says.
    const BlockState now = !heart_has_logs(state, pos) && h->info == CreakingHeart::kNobody
                               ? with_state(state, kUprooted)
                               : with_state(state, creaking_active() ? kAwake : kDormant);
    if (now != state) {
        set_block(pos, now);
        if (awakeness(now) == kUprooted) return;
        if (!(h = heart_of(gadget))) return;
    }
    if (h->info != CreakingHeart::kNobody) {
        const u32 row = heart_protector(gadget);
        if (row == kNone) return;
        const entity::Cold* c = ents_.cold(row);
        const bool persistent = c && (c->bits & entity::cold::kPersistent);  // Mob.isPersistenceRequired
        if ((!creaking_active() && !persistent) || heart_distance(row, pos) > kTooFar || player_stuck_in(row))
            remove_protector(gadget, nullptr);
        return;
    }
    if (awakeness(now) != kAwake || !spawning_monsters() || difficulty_ == Difficulty::kPeaceful) return;
    // "level.getNearestPlayer(x, y, z, 32.0, false)": anybody who is no spectator, from the corner of its block.
    bool near = false;
    for (u32 pi = 0; pi < players_.size() && !near; ++pi) {
        if (players_[pi].spectator() || (ents_.flags[pi] & entity::flag::kGone)) continue;
        const double dx = ents_.x[pi] - pos.x, dy = ents_.y[pi] - pos.y, dz = ents_.z[pi] - pos.z;
        near = dx * dx + dy * dy + dz * dz < kDetectionRange * kDetectionRange;
    }
    if (!near) return;
    const u32 row = spawn_protector(pos);
    if (row == kNone || !(h = heart_of(gadget))) return;
    h->info = CreakingHeart::kItself, h->who = ents_.handle(row), h->uuid = ents_.uuid[row];  // setCreakingInfo(creaking)
    heart_changed(pos);
    make_sound(row, gen::sound::kEntityCreakingSpawn);
    play_sound(gen::sound::kBlockCreakingHeartSpawn, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
}

// CreakingHeartBlockEntity.spawnProtector: SpawnUtil.trySpawnMob(CREAKING, SPAWNER, level, pos, 5, 16, 8,
// ON_TOP_OF_COLLIDER_NO_LEAVES, true) - five places are drawn about the heart, and in each the first ground down from eight over
// it to eight under it that is no leaves, with room over it -, and what is made is bound to the heart. Its row; kNone.
u32 Game::spawn_protector(BlockPos pos) {
    constexpr u32 kType = gen::entity_type::kCreaking;
    // SpawnUtil.moveToPossibleSpawnPosition: `at` comes to stand over what holds it.
    const auto finds_ground = [&](BlockPos& at) {
        BlockState above = state_for_client(at);
        for (i32 y = kSpawnRangeY; y >= -kSpawnRangeY; --y) {
            --at.y;
            const BlockState on = state_for_client(at);
            bool dynamic = false;
            // (Of a block whose shape is its block entity's - what a piston moves, a shulker box's lid -: what the tables have.)
            if (world::collision_boxes(above, dynamic).empty() && world::block_info_of(on).kind != block_kind::kLeaves &&
                world::collision_face_full(on, world::kUp)) {
                ++at.y;
                return true;
            }
            above = on;
        }
        return false;
    };
    for (i32 attempt = 0; attempt < kAttempts; ++attempt) {
        const i32 dx = static_cast<i32>(random_int(2 * kSpawnRangeXz + 1)) - kSpawnRangeXz;  // Mth.randomBetweenInclusive
        const i32 dz = static_cast<i32>(random_int(2 * kSpawnRangeXz + 1)) - kSpawnRangeXz;
        BlockPos at{pos.x + dx, pos.y + kSpawnRangeY, pos.z + dz};
        if (!(at.x >= -kBorder && at.x < kBorder && at.z >= -kBorder && at.z < kBorder)) continue;  // WorldBorder.isWithinBounds
        // (Vanilla has a chunk loaded that is not: a heart ticks only in the middle of others, and sixteen blocks are one.)
        if (!world_.find(at.x >> 4, at.z >> 4) || !finds_ground(at)) continue;
        const double x = static_cast<double>(at.x) + 0.5, y = static_cast<double>(at.y), z = static_cast<double>(at.z) + 0.5;
        if (!spawn_box_free(kType, SpawnReason::kSpawner, x, y, z))
            continue;  // "level.noCollision(entityType.getSpawnAABB(...))"
        // "mob.checkSpawnRules(level, spawnReason) && mob.checkSpawnObstruction(level)" - asked before there is one.
        if (ents_.full() || !mob_may_spawn(kType, SpawnReason::kSpawner, x, y, z)) continue;
        const u32 slot = summon(kType, x, y, z, ai::wrap_degrees(random_float() * 360.0f));
        if (slot == kNone) continue;
        finalize_spawn(slot, nullptr, SpawnReason::kSpawner);
        const u32 row = ents_.by_slot(slot);
        if (row == kNone) return kNone;
        if (const ai::Mind* m = mind_of(slot)) play_ambient_sound(row, *m);
        game_event_of(events::kEntityPlace, row);  // "level.gameEvent(creaking, GameEvent.ENTITY_PLACE, creaking.position())"
        entity_event_of_new(row, kPoof);
        set_transient(row, pos);
        return row;
    }
    return kNone;
}

// ---------------------------------------------------------------------------- a blow

// CreakingHeartBlockEntity.emitParticles: trails between a place in the creaking and one in the heart, in ten to fifty ticks -
// orange from the heart (`towards` the creaking), grey to it. To whoever is within 512 blocks of where one begins
// ("sendParticles(option, true, true, ...)").
void Game::heart_trails(u32 gadget, BlockPos pos, i32 count, bool towards) {
    const u32 row = heart_protector(gadget);
    if (row == kNone) return;
    const world::Aabb box = box_of(row);
    for (i32 i = 0; i < count; ++i) {
        double from[3], to[3];
        for (u32 a = 0; a < 3; ++a) from[a] = box.min[a] + random_double() * (box.max[a] - box.min[a]);
        const i32 corner[3] = {pos.x, pos.y, pos.z};
        for (u32 a = 0; a < 3; ++a) to[a] = static_cast<double>(corner[a]) + random_double();
        if (towards) std::swap(from, to);
        const cb::LevelParticles::Trail trail{to[0], to[1], to[2], towards ? kOrange : kGray, random_int(40) + 10};
        send_trail(from[0], from[1], from[2], trail);
    }
}

// CreakingHeartBlockEntity.creakingHurt: a player hit its creaking. Not while the last blow is still on its way.
void Game::heart_hurt(u32 gadget) {
    const u32 row = heart_protector(gadget);
    CreakingHeart* h = heart_of(gadget);
    if (row == kNone || !h || h->emitter > 0) return;
    const BlockPos pos{gadgets_[gadget].x, gadgets_[gadget].y, gadgets_[gadget].z};
    const entity::Handle creaking = ents_.handle(row);
    heart_trails(gadget, pos, 20, false);
    if (awakeness(world_.block(pos.x, pos.y, pos.z)) == kAwake) {
        const i32 clumps = static_cast<i32>(random_int(2)) + 2;  // "nextIntBetweenInclusive(2, 3)"
        for (i32 i = 0; i < clumps; ++i)
            if (BlockPos at{}; spread_resin(pos, at)) {
                play_sound(gen::sound::kBlockResinPlace, cb::Sound::kSourceBlocks, at.x + 0.5, at.y + 0.5, at.z + 0.5, 1.0f,
                           1.0f);
                // "level.gameEvent(BLOCK_PLACE, blockPos, GameEvent.Context.of(getBlockState()))": the heart's state, by nobody
                game_event(events::kBlockPlace, at, kNone, world_.block(pos.x, pos.y, pos.z));
            }
        if (!(h = heart_of(gadget))) return;
    }
    h->emitter = kHurtTicks;
    if (const u32 now = ents_.resolve(creaking); now != kNone) center_of(box_of(now), h->target);
}

// CreakingHeartBlockEntity.spreadResin: from the heart along the pale oak logs that touch, two deep and sixty-four blocks at the
// most (BlockPos.breadthFirstTraversal), to the first log with a side that is free - of six that are shuffled -, or has a clump
// of resin that does not cling to it yet: there is one more face of it. `placed`: where.
bool Game::spread_resin(BlockPos start, BlockPos& placed) {
    const BlockInfo& resin = world::block_info_of(static_cast<BlockState>(gen::block::kResinClump));
    struct Node {
        BlockPos pos;
        u32 depth;
    };
    const auto draw = [&](u32 bound) { return random_int(bound); };
    // (Six at the most of each block that is looked at, and sixty-four are.)
    std::array<Node, kResinCount * 6 + 1> nodes;
    std::array<BlockPos, kResinCount * 6 + 1> visited;
    usize head = 0, tail = 0, seen = 0;
    nodes[tail++] = {start, 0};
    for (u32 count = 0; head < tail;) {
        const Node node = nodes[head++];
        if (std::find(visited.begin(), visited.begin() + static_cast<std::ptrdiff_t>(seen), node.pos) !=
            visited.begin() + static_cast<std::ptrdiff_t>(seen))
            continue;
        visited[seen++] = node.pos;
        if (pale_oak_log(state_for_client(node.pos))) {
            for (const u32 dir : shuffled_directions(draw)) {
                const BlockPos at = step(node.pos, dir);
                const BlockState there = state_for_client(at);
                const bool clump = world::block_of(there) == world::block_of(resin.default_state);
                if (!clump && !world::is_air(there) &&
                    !(world::block_info_of(there).kind == block_kind::kLiquid && world::holds_water_source(there)))
                    continue;
                const u32 face = world::opposite(dir);
                if (clump && has_clump(there, resin, face)) continue;
                set_block(at, multiface_with(resin, there, face));
                placed = at;
                return true;
            }
        }
        if (++count >= kResinCount) return false;
        if (node.depth >= kResinDepth) continue;
        for (const u32 dir : shuffled_directions(draw))
            if (const BlockPos at = step(node.pos, dir); pale_oak_log(state_for_client(at))) nodes[tail++] = {at, node.depth + 1};
    }
    return false;
}

// ---------------------------------------------------------------------------- it goes

// CreakingHeartBlock.tryAwardExperience: a natural one is worth twenty to twenty-four to a player whose breaking drops anything.
void Game::heart_experience(u32 pi, BlockState state, BlockPos pos) {
    if (players_[pi].instabuild() || players_[pi].spectator() || !natural(state))
        return;  // (Player.preventsBlockDrops: creative)
    pop_experience(pos, static_cast<i32>(random_int(5)) + 20);
}

// CreakingHeartBlock.playerWillDestroy, before Block's.
void Game::heart_will_be_destroyed(u32 pi, BlockPos pos, BlockState state) {
    const CreakingHeart* h = heart_at(pos);
    if (!h) return;
    DamageSource source = entity::damage_of(gen::damage::kPlayerAttack);  // "player.damageSources().playerAttack(player)"
    source.cause = source.direct = ents_.slot[pi];
    remove_protector(h->gadget, &source);
    heart_experience(pi, state, pos);
}

// CreakingHeartBlock.onExplosionHit, before Block's, of an explosion that breaks blocks ("shouldAffectBlocklikeEntities").
void Game::heart_blown_up(BlockPos pos, BlockState state, const DamageSource& blast) {
    const CreakingHeart* h = heart_at(pos);
    if (!h) return;
    remove_protector(h->gadget, &blast);
    // "explosion.getIndirectSourceEntity() instanceof Player player"
    if (const u32 by = blast.cause == entity::kNoEntity ? kNone : ents_.by_slot(blast.cause); by != kNone && by < players_.size())
        heart_experience(by, state, pos);
}

}  // namespace server
