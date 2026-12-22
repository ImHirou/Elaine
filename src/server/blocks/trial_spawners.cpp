// SPDX-License-Identifier: GPL-3.0-or-later
// The trial spawner. It finds the players who see it, makes mobs - more of them the more players there are - until they are
// beaten, throws out a reward for each player, and rests for half an hour. Whoever comes with a bad omen or a trial omen makes
// it ominous: it begins again with its other config, and lets things fall on those who fight.
//
// From the 26.3 jar, each function names the method it follows: TrialSpawnerBlock (getTicker), TrialSpawnerBlockEntity (its tag,
// getUpdateTag, setState, markUpdated, setEntityId / setEntityData), TrialSpawner (tickServer, shouldMobBeUntracked, spawnMob,
// inLineOfSight, ejectReward, applyOminous, removeOminous, canSpawnInLevel, overrideEntityToSpawn), TrialSpawnerState
// (tickAndGetNext and what it calls), TrialSpawnerStateData (tryDetectPlayers and the rest of it), PlayerDetector.
// NO_CREATIVE_PLAYERS. Its configs, its tag and its times are server/blocks/trial_config.cpp's, what an ominous one lets fall
// is an entity of its own (server/entities/item_spawners.cpp).
//
// A trial spawner is a Gadget with an entry of trial_spawners_ (TrialSpawner). Its state and whether it is ominous are its
// block's, and read from there every tick. What it saves is written from the entry when it is asked for (a chunk that is
// written, /data); what its clients are shown (getUpdateTag: what it makes next - and, while it is active, when) lies with the
// chunk, and is written anew in a tick that changed it.
//
// What a tick costs where nothing happens: a look at its block, and with every twentieth tick - each spawner on its own - one at
// where every player is; the way to one of them is walked only where it decides something (trial_detect_players). One that is
// active and finds no place for its mob tries again with every tick, as vanilla's does.
//
// Where this differs from vanilla:
//   * a loot table it names is one of a container's (gen::loot::kChests: every one the jar's configs name is) - of a block's or
//     a mob's it throws out nothing;
//   * who is dressed by an equipment table whose drop chance is under nought is dressed, and drops as before: vanilla's server
//     stops ("Tried to set invalid equipment chance");
//   * the stack an ominous one would let fall is drawn when one is due, not in every tick for nothing;
//   * what its mob would carry on it (`Passengers`) does not come with it: nothing rides anything yet;
//   * a player that a tag names among its mobs is not taken out of the world when they are (trial_become_ominous);
//   * the game event ENTITY_PLACE is not sent (nothing listens to it).
#include <algorithm>
#include <cmath>

#include "base/log.hpp"
#include "nbt/ops.hpp"
#include "server/game.hpp"
#include "server/save/tag_values.hpp"
#include "world/collide.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace entity_type = proto::gen::entity_type;
namespace fx = proto::gen::effect;
namespace sp = proto::gen::spawning;
namespace trial_props = proto::gen::props::trial_spawner;

namespace {

// LevelEvent: PARTICLES_TRIAL_SPAWNER_SPAWN, _SPAWN_MOB_AT, _DETECT_PLAYER, ANIMATION_TRIAL_SPAWNER_EJECT_ITEM,
// PARTICLES_TRIAL_SPAWNER_DETECT_PLAYER_OMINOUS, _BECOME_OMINOUS. (Its other two are the item spawner's and a vault's.)
constexpr u32 kEventSpawn = 3011, kEventSpawnAt = 3012, kEventDetect = 3013, kEventEject = 3014, kEventDetectOminous = 3019,
              kEventBecomeOminous = 3020;
constexpr double kFarthestMob = 47.0 * 47.0;        // MAX_MOB_TRACKING_DISTANCE_SQR
constexpr i64 kDetectBuffer = 40;                   // DETECT_PLAYER_SPAWN_BUFFER
constexpr i32 kTrialOmenPerBadOmen = 18000;         // TRIAL_OMEN_PER_BAD_OMEN_LEVEL
constexpr u32 kNormalFlame = 0, kOminousFlame = 1;  // FlameParticle.encode

TrialState state_of(BlockState s) {
    return static_cast<TrialState>((s - world::block_info_of(s).first_state) / trial_props::kTrial_spawner_stateStride % 6);
}
bool is_ominous(BlockState s) { return (s - world::block_info_of(s).first_state) / trial_props::kOminousStride % 2 == 0; }
BlockState with_state(BlockState s, TrialState to) {
    return static_cast<BlockState>(s + (static_cast<i32>(to) - static_cast<i32>(state_of(s))) *
                                           static_cast<i32>(trial_props::kTrial_spawner_stateStride));
}
BlockState with_ominous(BlockState s, bool on) {
    if (on == is_ominous(s)) return s;
    const i32 stride = static_cast<i32>(trial_props::kOminousStride);
    return static_cast<BlockState>(s + (on ? -stride : stride));
}
// "Vec3.atCenterOf(pos)"
struct Center {
    double at[3];
    explicit Center(BlockPos p) : at{p.x + 0.5, p.y + 0.5, p.z + 0.5} {}
};
bool drop(std::vector<Uuid>& from, const Uuid& id) {
    const auto at = std::find(from.begin(), from.end(), id);
    if (at == from.end()) return false;
    from.erase(at);
    return true;
}

}  // namespace

// One tick of one: what it began as, and what has become of it.
struct Game::TrialTick {
    TrialSpawner& s;
    const BlockPos pos;
    const i64 now;           // Level.getGameTime
    const TrialState state;  // ...of its block, as the tick began
    bool ominous;            // TrialSpawner.isOminous
    bool changed = false;    // what it saves is another
    bool told = false;       // ...and so is what its clients are shown
    const TrialConfig& active() const { return (ominous ? s.ominous : s.normal).value(); }  // activeConfig
};

// ---------------------------------------------------------------------------- its entry

TrialSpawner* Game::trial_spawner_of(u32 gadget) {
    const i32 entry = gadgets_[gadget].value - 1;
    return entry >= 0 && static_cast<usize>(entry) < trial_spawners_.size() &&
                   trial_spawners_[static_cast<u32>(entry)].gadget == gadget
               ? &trial_spawners_[static_cast<u32>(entry)]
               : nullptr;
}

void Game::new_trial_spawner(u32 gadget) {
    u32 entry;
    if (!trial_spawner_free_.empty()) {
        entry = trial_spawner_free_.back();
        trial_spawner_free_.pop_back();
    } else {
        entry = static_cast<u32>(trial_spawners_.size());
        trial_spawners_.emplace_back();
    }
    trial_spawners_[entry] = {};
    trial_spawners_[entry].gadget = gadget;
    gadgets_[gadget].value = static_cast<i32>(entry) + 1;
}

void Game::trial_spawner_freed(u32 gadget) {
    if (TrialSpawner* s = trial_spawner_of(gadget)) {
        *s = {};
        trial_spawner_free_.push_back(static_cast<u32>(s - trial_spawners_.data()));
    }
}

// The tag of its record in a chunk's file: what it is now, and its components.
void Game::trial_spawner_record(u32 gadget, base::ByteBuf& out) const {
    out.clear();
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    if (const TrialSpawner* s = const_cast<Game*>(this)->trial_spawner_of(gadget)) write_trial_spawner(*s, w);
    nbt::Doc doc;
    if (const nbt::Tag components = kept_entry(gadgets_[gadget].keep, "components", doc); components.type == nbt::kCompound)
        w.put_raw("components", nbt::kCompound, components.bytes());
    w.end_compound();
}

// What its clients are told of it (getUpdateTag): it turns what it makes next in its cage, the faster the sooner it is made.
void Game::show_trial_spawner(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    const TrialSpawner* s = trial_spawner_of(ref->data);
    if (!s) return;
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    write_trial_update(*s, state_of(world_.block(pos.x, pos.y, pos.z)) == TrialState::kActive, w);
    w.end_compound();
    world_.set_block_entity_tag(pos.x, pos.y, pos.z, {tag.data, tag.len});
}

// ---------------------------------------------------------------------------- whom it sees, what it makes

// PlayerDetector.inLineOfSight, and TrialSpawner's: from `from` to the middle of its block nothing is met that is seen - or its
// own block is.
bool Game::trial_in_sight(BlockPos pos, const double from[3]) const {
    const world::ClipHit hit = world::clip(world_, from, Center(pos).at, world::ClipBlock::kVisual, world::ClipFluid::kNone);
    return !hit.hit || (hit.x == pos.x && hit.y == pos.y && hit.z == pos.z);
}

// TrialSpawnerStateData.getOrCreateNextSpawnData: what it makes next - drawn from what its config may make, or nothing.
const SpawnData& Game::trial_next(TrialTick& t) {
    TrialSpawner& s = t.s;
    if (s.has_next) return s.next;
    const std::vector<WeightedSpawn>& potentials = t.active().potentials;
    const u32 total = total_weight(potentials);
    s.next = total ? potentials[at_weight(potentials, random_int(total))].data : SpawnData{};
    s.has_next = t.changed = t.told = true;
    world_.block_changed(t.pos.x, t.pos.y, t.pos.z);  // markUpdated
    return s.next;
}

// TrialSpawnerStateData.hasMobToSpawn
bool Game::trial_has_mob(TrialTick& t) { return trial_next(t).has_id || !t.active().potentials.empty(); }

// TrialSpawner.canSpawnInLevel
bool Game::trial_can_spawn() const { return spawner_blocks_work_ && difficulty_ != Difficulty::kPeaceful && spawn_mobs_; }

// TrialSpawnerStateData.resetStatistics
void Game::trial_reset_statistics(TrialTick& t) {
    TrialSpawner& s = t.s;
    if (s.detected.empty() && s.total_spawned == 0 && s.next_mob_spawns_at == 0 && s.cooldown_ends_at == 0) return;
    s.reset_statistics();
    t.changed = t.told = true;
}

// TrialSpawner.shouldMobBeUntracked: it is not here, it is dead, or it is more than forty-seven blocks away.
bool Game::trial_mob_is_lost(const Uuid& id, BlockPos pos) {
    const u32 row = ents_.find(id);
    if (row == kNone || (ents_.flags[row] & entity::flag::kGone) || !alive(row)) return true;
    const double dx = static_cast<double>(floor_int(ents_.x[row])) - pos.x,
                 dy = static_cast<double>(floor_int(ents_.y[row])) - pos.y,
                 dz = static_cast<double>(floor_int(ents_.z[row])) - pos.z;
    return dx * dx + dy * dy + dz * dz > kFarthestMob;
}

// TrialSpawnerStateData.tryDetectPlayers, with every twentieth tick: who is near enough - by the block they stand in - and is
// neither in creative nor a spectator. The first has to see it; once it knows somebody, whoever is near is one more. One of
// those who see it that has a trial omen - or the last of them with a bad one, which becomes a trial omen of a quarter of an
// hour for each of its levels - makes it ominous. While it rests nobody but them is looked for, and nobody at all if it is
// ominous already.
void Game::trial_detect_players(TrialTick& t) {
    TrialSpawner& s = t.s;
    const BlockPos pos = t.pos;
    if (LIKELY(!scans_now(static_cast<i64>(pack_block_pos(pos.x, pos.y, pos.z)), t.now))) return;
    const bool resting = t.state == TrialState::kCooldown;
    if (resting && t.ominous) return;
    trial_near_.clear();
    const double range = static_cast<double>(s.player_range);
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        const double dx = static_cast<double>(floor_int(ents_.x[pi])) - pos.x,
                     dy = static_cast<double>(floor_int(ents_.y[pi])) - pos.y,
                     dz = static_cast<double>(floor_int(ents_.z[pi])) - pos.z;
        if (LIKELY(!(dx * dx + dy * dy + dz * dz < range * range))) continue;  // Vec3i.closerThan
        if (players_[pi].spectator() || players_[pi].instabuild() || (ents_.flags[pi] & entity::flag::kGone)) continue;
        trial_near_.push_back(pi);
    }
    // (Vanilla has the line of sight to everybody near before it asks anything else. It is a walk through the blocks between, and
    // of a crowd most of what a scan costs: here it is asked where it decides something - of who has an omen, and of who would be
    // the first it knows.)
    const auto sees = [&](u32 pi) {
        const double eye[3] = {ents_.x[pi], eye_y(pi), ents_.z[pi]};
        return trial_in_sight(pos, eye);
    };
    // findPlayerWithOminousEffect
    bool became_ominous = false;
    if (!t.ominous) {
        u32 omen = kNone;
        bool bad = false;
        for (const u32 pi : trial_near_) {
            const bool trial = ents_.effects.has(ents_.slot[pi], fx::kTrialOmen);
            if (LIKELY(!trial && !ents_.effects.has(ents_.slot[pi], fx::kBadOmen))) continue;
            if (!sees(pi)) continue;
            omen = pi, bad = !trial;
            if (trial) break;
        }
        if (omen != kNone) {
            if (bad) {  // transformBadOmenIntoTrialOmen
                const i32 levels = ents_.effects.get(ents_.slot[omen], fx::kBadOmen)->now.amplifier + 1;
                remove_effect(omen, fx::kBadOmen);
                add_effect(omen, entity::Effect{kTrialOmenPerBadOmen * levels, static_cast<u8>(fx::kTrialOmen), 0});
            }
            level_event(kEventBecomeOminous, {floor_int(ents_.x[omen]), floor_int(eye_y(omen)), floor_int(ents_.z[omen])}, 0);
            trial_become_ominous(t);
            became_ominous = true;
        }
    }
    if (resting && !became_ominous) return;
    const bool first = s.detected.empty();
    bool more = false;
    for (const u32 pi : trial_near_) {
        if (first && !sees(pi)) continue;
        const Uuid& id = ents_.uuid[pi];
        if (std::find(s.detected.begin(), s.detected.end(), id) != s.detected.end()) continue;
        s.detected.push_back(id);
        more = true;
    }
    if (!more) return;
    s.next_mob_spawns_at = std::max(java_add(t.now, kDetectBuffer), s.next_mob_spawns_at);
    t.changed = t.told = true;
    if (!became_ominous) level_event(t.ominous ? kEventDetectOminous : kEventDetect, pos, static_cast<i32>(s.detected.size()));
}

// TrialSpawner.applyOminous and TrialSpawnerStateData.resetAfterBecomingOminous: its mobs are gone - what they are sure to leave
// lies where they were - and it begins anew, by its other config.
void Game::trial_become_ominous(TrialTick& t) {
    TrialSpawner& s = t.s;
    set_block(t.pos, with_ominous(world_.block(t.pos.x, t.pos.y, t.pos.z), true), kUpdateAll);
    level_event(kEventBecomeOminous, t.pos, 1);
    t.ominous = true;
    for (const Uuid& id : s.mobs) {
        const u32 row = ents_.find(id);
        if (row == kNone || row < players_.size())
            continue;  // (a player's UUID in a tag's list: it is not taken out of the level)
        level_event(kEventSpawnAt, {floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])}, kNormalFlame);
        const u32 slot = ents_.slot[row];
        drop_preserved_equipment(row);
        remove_entity(slot);  // "entity.remove(DISCARDED)"
    }
    const TrialConfig& config = s.ominous.value();
    if (!config.potentials.empty()) s.has_next = false, s.next = {};
    s.total_spawned = 0;
    s.mobs.clear();
    s.next_mob_spawns_at = java_add(t.now, static_cast<i64>(config.ticks_between_spawn));
    s.cooldown_ends_at = java_add(t.now, kTicksBetweenItemSpawners);
    t.changed = t.told = true;
    world_.block_changed(t.pos.x, t.pos.y, t.pos.z);  // markUpdated
}

// TrialSpawner.spawnMob: what it makes next, where its tag puts it or at a place drawn about it - if there is room, the spawner
// sees the place, and the mob's rules (of light none is asked) and the spawn data's own let it. `made`: its UUID.
bool Game::trial_spawn_mob(TrialTick& t, Uuid& made) {
    const BlockPos pos = t.pos;
    const SpawnData& next = trial_next(t);
    const u32 type = next.type;
    if (type == ~0u || !parse_spawned_entity(next, spawner_bytes_, spawner_doc_)) return false;  // EntityType.by
    const nbt::Tag tag = spawner_doc_.root();
    double at[3];
    if (!doubles_of(tag.get("Pos"), at)) {
        const double range = static_cast<double>(t.active().spawn_range);
        at[0] = (pos.x + (random_double() - random_double()) * range) + 0.5;
        at[1] = static_cast<double>(pos.y + static_cast<i32>(random_int(3)) - 1);
        at[2] = (pos.z + (random_double() - random_double()) * range) + 0.5;
    }
    // (A place a tag names is anywhere a double can be: outside the world nothing is made - spawner_tick says why.)
    if (!(std::abs(at[0]) < 30000000.0 && std::abs(at[2]) < 30000000.0 && std::abs(at[1]) < 20000000.0)) return false;
    if (!spawn_box_free(type, SpawnReason::kTrialSpawner, at[0], at[1], at[2])) return false;
    if (!trial_in_sight(pos, at)) return false;
    const BlockPos block{floor_int(at[0]), floor_int(at[1]), floor_int(at[2])};
    if (!check_spawn_rules(type, SpawnReason::kTrialSpawner, block)) return false;
    if (next.custom && !light_allows(next, block)) return false;
    u32 slot = kNone;  // (Mob.checkSpawnRules is not asked: "mob.checkSpawnObstruction(level)" alone)
    if (make_spawned(next, tag, at, SpawnReason::kTrialSpawner, false, slot) != Spawned::kMade) return false;
    const u32 row = ents_.by_slot(slot);
    if (sp::kTypes[type].flags & sp::kMob) ents_.make_cold(row).bits |= entity::cold::kPersistent;  // setPersistenceRequired
    made = ents_.uuid[row];
    const i32 flame = static_cast<i32>(t.ominous ? kOminousFlame : kNormalFlame);
    level_event(kEventSpawn, pos, flame);
    level_event(kEventSpawnAt, block, flame);
    return true;
}

// ---------------------------------------------------------------------------- what an ominous one lets fall

// TrialSpawnerStateData.getDispensingItems: what its table gives - by the seed of the world and of the thirty blocks it stands
// in, so that those of a chamber let fall the same -, each stack as often as there are of it. Rolled once.
bool Game::trial_dispenses(TrialTick& t) {
    TrialSpawner& s = t.s;
    if (LIKELY(!s.dispensing.empty())) return true;
    if (s.no_dispensing) return false;
    std::vector<ItemStack> made;
    roll_table(t.active().ominous_items, LootDraws::kSeed, nullptr, made, dispensing_seed(info_.seed, t.pos.x, t.pos.y, t.pos.z));
    for (const ItemStack& stack : made) s.dispensing.push_back({stack.with_count(1), static_cast<i32>(stack.count())});
    s.no_dispensing = s.dispensing.empty();
    return !s.no_dispensing;
}

// TrialSpawnerState.spawnOminousOminousItemSpawner: every eight seconds something hangs over one of the players - or one of its
// mobs, as a coin falls - and drops.
void Game::trial_drop_item(TrialTick& t) {
    TrialSpawner& s = t.s;
    if (t.now < s.cooldown_ends_at || !trial_dispenses(t)) return;  // timeToSpawnItemSpawner
    // calculatePositionToSpawnSpawner, selectEntityToSpawnItemAbove
    const Center center(t.pos);
    const double range = static_cast<double>(s.player_range) * static_cast<double>(s.player_range);
    const auto near = [&](u32 row) {
        const double dx = ents_.x[row] - center.at[0], dy = ents_.y[row] - center.at[1], dz = ents_.z[row] - center.at[2];
        return !(ents_.flags[row] & entity::flag::kGone) && alive(row) && dx * dx + dy * dy + dz * dz <= range;
    };
    std::vector<u32>& players = trial_players_;
    players.clear();
    for (const Uuid& id : s.detected) {
        const u32 row = ents_.find(id);
        if (row >= players_.size() || players_[row].instabuild() || players_[row].spectator() || !near(row)) continue;
        players.push_back(row);
    }
    if (players.empty()) return;
    if (random() >> 63) {  // "random.nextBoolean() ? nearbyMobs.toList() : nearbyPlayers"
        players.clear();
        for (const Uuid& id : s.mobs)
            if (const u32 row = ents_.find(id); row != kNone && near(row)) players.push_back(row);
        if (players.empty()) return;
    }
    const u32 over = players[players.size() == 1 ? 0 : random_int(static_cast<u32>(players.size()))];
    // calculatePositionAbove: two to five blocks over its head, or under what is in the way of that
    const double from[3] = {ents_.x[over], ents_.y[over], ents_.z[over]};
    const double up = static_cast<double>((size_of(over).height + 2.0f) + static_cast<float>(random_int(4)));
    const double to[3] = {from[0], from[1] + up, from[2]};
    const world::ClipHit hit = world::clip(world_, from, to, world::ClipBlock::kVisual, world::ClipFluid::kNone);
    const BlockPos met = hit.hit ? BlockPos{hit.x, hit.y, hit.z} : BlockPos{floor_int(to[0]), floor_int(to[1]), floor_int(to[2])};
    bool dynamic = false;
    if (!world::collision_boxes(world_.block(met.x, met.y - 1, met.z), dynamic).empty() || ents_.full()) return;
    // OminousItemSpawner.create, snapTo, addFreshEntity
    const u32 total = total_weight(s.dispensing);
    const ItemStack stack = s.dispensing[at_weight(s.dispensing, random_int(total))].stack;
    spawn_item_spawner(met.x + 0.5, met.y - 1 + 0.5, met.z + 0.5, stack, random_between(60, 120));
    const float pitch = (random_float() - random_float()) * 0.2f + 1.0f;
    play_sound(gen::sound::kBlockTrialSpawnerSpawnItemBegin, cb::Sound::kSourceBlocks, met.x + 0.5, met.y - 1 + 0.5, met.z + 0.5,
               1.0f, pitch);
    s.cooldown_ends_at = java_add(t.now, kTicksBetweenItemSpawners);
    t.changed = true;
}

// ---------------------------------------------------------------------------- its tick

// TrialSpawner.ejectReward: one roll of the table, thrown out of its top.
void Game::trial_eject(BlockPos pos, std::string_view table) {
    std::vector<ItemStack> made;
    roll_table(table, LootDraws::kSequence, nullptr, made);
    if (made.empty()) return;
    for (ItemStack& stack : made) eject_upwards(pos, std::move(stack));
    level_event(kEventEject, pos, 0);
}

// TrialSpawnerState.tickAndGetNext
TrialState Game::trial_next_state(TrialTick& t) {
    TrialSpawner& s = t.s;
    const BlockPos pos = t.pos;
    const TrialConfig& config = t.active();  // (the one the tick began with, whatever a player makes of it)
    const auto heard = [&](u32 sound) {
        play_sound(sound, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
    };
    switch (t.state) {
        case TrialState::kInactive:
            // getOrCreateDisplayEntity: something of its tag could be made to turn in its cage - of every type but a player's
            // (EntityType.create) - and is kept, whatever it makes next.
            if (!s.displays) {
                const u32 type = trial_next(t).type;
                s.displays = type != ~0u && type != entity_type::kPlayer;
            }
            return s.displays ? TrialState::kWaitingForPlayers : t.state;
        case TrialState::kWaitingForPlayers:
            if (!trial_can_spawn()) return trial_reset_statistics(t), t.state;
            if (!trial_has_mob(t)) return TrialState::kInactive;
            trial_detect_players(t);
            return s.detected.empty() ? t.state : TrialState::kActive;
        case TrialState::kActive: {
            if (!trial_can_spawn()) return trial_reset_statistics(t), TrialState::kWaitingForPlayers;
            if (!trial_has_mob(t)) return TrialState::kInactive;
            const u32 additional = s.detected.empty() ? 0 : static_cast<u32>(s.detected.size()) - 1;  // countAdditionalPlayers
            trial_detect_players(t);
            if (t.ominous) trial_drop_item(t);
            if (s.total_spawned >= config.target_total(additional)) {  // hasFinishedSpawningAllMobs
                if (!s.mobs.empty()) return t.state;
                s.cooldown_ends_at = java_add(t.now, static_cast<i64>(s.cooldown_length));
                s.total_spawned = 0;
                s.next_mob_spawns_at = 0;
                t.changed = t.told = true;
                return TrialState::kWaitingForReward;
            }
            // isReadyToSpawnNextMob
            if (t.now < s.next_mob_spawns_at || static_cast<i64>(s.mobs.size()) >= config.target_simultaneous(additional))
                return t.state;
            Uuid made;
            if (!trial_spawn_mob(t, made)) return t.state;
            if (std::find(s.mobs.begin(), s.mobs.end(), made) == s.mobs.end()) s.mobs.push_back(made);
            ++s.total_spawned;  // (it was less than an int that is its target)
            s.next_mob_spawns_at = java_add(t.now, static_cast<i64>(config.ticks_between_spawn));
            t.changed = t.told = true;
            if (const u32 total = total_weight(config.potentials)) {
                s.next = config.potentials[at_weight(config.potentials, random_int(total))].data;
                s.has_next = true;
                world_.block_changed(pos.x, pos.y, pos.z);  // markUpdated
            }
            return t.state;
        }
        case TrialState::kWaitingForReward:
            if (!ready_to_open_shutter(t.now, s.cooldown_ends_at, s.cooldown_length)) return t.state;
            heard(gen::sound::kBlockTrialSpawnerOpenShutter);
            return TrialState::kEjectingReward;
        case TrialState::kEjectingReward:
            if (!ready_to_eject(t.now, s.cooldown_ends_at, s.cooldown_length)) return t.state;
            t.changed = true;
            if (s.detected.empty()) {
                heard(gen::sound::kBlockTrialSpawnerCloseShutter);
                s.ejecting.clear();
                return TrialState::kCooldown;
            }
            if (s.ejecting.empty())  // one table for them all
                if (const u32 total = total_weight(config.eject))
                    s.ejecting = config.eject[at_weight(config.eject, random_int(total))].table;
            if (!s.ejecting.empty()) trial_eject(pos, s.ejecting);
            s.detected.erase(s.detected.begin());  // "detectedPlayers.remove(detectedPlayers.iterator().next())": any of them
            return t.state;
        case TrialState::kCooldown:
        default:
            trial_detect_players(t);
            if (!s.detected.empty()) {
                s.total_spawned = 0;
                s.next_mob_spawns_at = 0;
                t.changed = t.told = true;
                return TrialState::kActive;
            }
            if (t.now < s.cooldown_ends_at) return t.state;  // isCooldownFinished
            // removeOminous, reset
            if (t.ominous) set_block(pos, with_ominous(world_.block(pos.x, pos.y, pos.z), false), kUpdateAll);
            t.ominous = false;
            s.reset();
            t.changed = t.told = true;
            return TrialState::kWaitingForPlayers;
    }
}

// TrialSpawner.tickServer
void Game::trial_spawner_tick(TrialSpawner& s, BlockPos pos, BlockState block) {
    TrialTick t{s, pos, static_cast<i64>(time_), state_of(block), is_ominous(block)};
    if (std::erase_if(s.mobs, [&](const Uuid& id) { return trial_mob_is_lost(id, pos); }) != 0) {
        s.next_mob_spawns_at = java_add(t.now, static_cast<i64>(t.active().ticks_between_spawn));
        t.changed = t.told = true;
    }
    if (const TrialState next = trial_next_state(t); next != t.state) {  // setState
        set_block(pos, with_state(world_.block(pos.x, pos.y, pos.z), next), kUpdateAll);
        t.changed = t.told = true;
    }
    if (UNLIKELY(t.changed)) world_.mark_dirty(pos.x, pos.z);
    if (UNLIKELY(t.told)) show_trial_spawner(pos);
}

// TrialSpawnerBlockEntity's ticker, of every one in the world, where block entities tick (Level.shouldTickBlocksAt).
void Game::tick_trial_spawners() {
    for (usize i = 0; i < trial_spawners_.size(); ++i) {
        const u32 gadget = trial_spawners_[i].gadget;
        if (gadget == kNone) continue;
        const BlockPos pos{gadgets_[gadget].x, gadgets_[gadget].y, gadgets_[gadget].z};
        const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
        if (UNLIKELY(!chunk || !chunk->ticking)) continue;
        const BlockState block = world_.block(pos.x, pos.y, pos.z);
        if (UNLIKELY(world::block_info_of(block).kind != block_kind::kTrialSpawner)) continue;
        trial_spawner_tick(trial_spawners_[i], pos, block);  // (nothing it does places another: trial_spawners_ does not grow)
    }
}

// ---------------------------------------------------------------------------- an egg

// SpawnEggItem.useOn, of a trial spawner: both its configs make the egg's mob from now on and nothing else - each one of its own,
// whatever entry of the registry it was (FullConfig.overrideEntity) -, and it begins from the beginning. For an operator whose
// egg says more of what it makes, that too (setEntityData). Where spawner_blocks_work does not hold, a word and nothing else.
Game::Used Game::use_egg_on_trial_spawner(u32 pi, BlockPos pos, const EggType& egg) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    TrialSpawner* s = ref && !(ref->data & kOpaqueBlockEntity) ? trial_spawner_of(ref->data) : nullptr;
    if (!s) return Used::kPass;
    if (!spawner_blocks_work_) {
        system_message(pi, text::Text::translatable("advMode.notEnabled.spawner"));
        return Used::kPass;  // (FAIL)
    }
    // TypedEntityData.loadInto: the egg's tag, and the id
    base::ByteBuf bytes;
    nbt::Writer w(bytes);
    w.root(nbt::kCompound);
    nbt::Doc said;
    if (players_[pi].level > 0 && !egg.rest.empty() &&
        said.parse(egg.rest, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone && said.root().type == nbt::kCompound)
        for (const nbt::Tag e : said.root().entries())
            if (e.name() != "id") w.put_raw(e.name(), e.type, e.bytes());
    w.put_string("id", entity_type::kNames[egg.type]);
    w.end_compound();
    nbt::Doc doc;
    if (doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return Used::kPass;
    WeightedSpawn only;
    set_spawned_entity(only.data, doc.root());
    s->reset();
    for (TrialConfigRef* config : {&s->normal, &s->ominous}) {
        TrialConfig own = config->value();
        own.potentials.assign(1, only);
        config->own = std::move(own);
        config->entry = -1;
    }
    set_block(pos, with_state(world_.block(pos.x, pos.y, pos.z), TrialState::kInactive), kUpdateAll);  // setState
    world_.mark_dirty(pos.x, pos.z);
    show_trial_spawner(pos);
    world_.block_changed(pos.x, pos.y, pos.z);  // "level.sendBlockUpdated(pos, blockState, blockState, 3)"
    return Used::kSuccess;
}

}  // namespace server
