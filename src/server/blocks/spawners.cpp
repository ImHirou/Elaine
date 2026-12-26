// SPDX-License-Identifier: GPL-3.0-or-later
// The spawner: SpawnerBlock, SpawnerBlockEntity and its BaseSpawner (26.3), and a spawn egg used on one
// (SpawnEggItem.useOn). A cart that carries one (MinecartSpawner, server/entities/minecarts.cpp) has a BaseSpawner of its own,
// and everything below that takes a SpawnerState is that one's too (SpawnerState::cart).
//
// A spawner is a Gadget with an entry of Game::spawners_ (SpawnerState): its numbers, what it makes next and what
// it may make after (spawnPotentials) - and its tag is written from that entry as vanilla's would be, when it is
// saved, asked for, or shown. Every tick, while a player is near and the game rule spawner_blocks_work holds, it
// counts down; at nought it tries `SpawnCount` times to make what it makes next - where the tag puts it, or at a
// place drawn about it - asking of the place what vanilla asks (room, the spawn rules of server/mobs/spawn_rules.cpp or
// the spawner's own light, how many of the same class are near, what the mob's classes say) and then waits again,
// drawing what it makes the next time. The draws are the game's random's, in vanilla's order (docs/conventions/
// spawning.md: the same draws, not the same numbers).
//
// Not here: the
// delay a client that comes later is shown, which is the one of the spawner's last update (vanilla writes the chunk's
// packet as it is sent).
#include <algorithm>
#include <cmath>

#include "base/log.hpp"
#include "nbt/nbt.hpp"
#include "nbt/ops.hpp"
#include "proto/identifier.hpp"
#include "server/game.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/save/tag_values.hpp"
#include "world/collide.hpp"

#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace sp = proto::gen::spawning;
namespace entity_type = proto::gen::entity_type;

namespace {

// Level.levelEvent(LevelEvent.PARTICLES_MOBBLOCK_SPAWN): the smoke and the flames a spawner shows as it makes one.
constexpr u32 kSpawnerSpawns = 2004;
// Mob.spawnAnim: "level().broadcastEntityEvent(this, EntityEvent.POOF)" - the poof its clients show.
constexpr u8 kPoof = 20;

}  // namespace

// ---------------------------------------------------------------------------- its entry

SpawnerState* Game::spawner_of(u32 gadget) {
    const i32 entry = gadgets_[gadget].value - 1;
    return entry >= 0 && static_cast<usize>(entry) < spawners_.size() && spawners_[entry].gadget == gadget ? &spawners_[entry]
                                                                                                           : nullptr;
}

void Game::new_spawner(u32 gadget) {
    u32 entry;
    if (!spawner_free_.empty()) {
        entry = spawner_free_.back();
        spawner_free_.pop_back();
    } else {
        entry = static_cast<u32>(spawners_.size());
        spawners_.emplace_back();
    }
    spawners_[entry] = {};
    spawners_[entry].gadget = gadget;
    gadgets_[gadget].value = static_cast<i32>(entry) + 1;
}

void Game::spawner_freed(u32 gadget) {
    if (SpawnerState* s = spawner_of(gadget)) {
        *s = {};
        spawner_free_.push_back(static_cast<u32>(s - spawners_.data()));
    }
}

// ---------------------------------------------------------------------------- what it keeps

// Whether a tag reads as a spawner's - all of it does: what does not read is left as it was (BaseSpawner.load).
bool Game::spawner_tag_reads(nbt::Tag tag) { return tag.type == nbt::kCompound; }

// `in_world`: the spawner is in the world (a command, a stack), and what it makes next, read, is sent to who sees it
// (SpawnerBlockEntity's setNextSpawnData: sendBlockUpdated); a chunk that is read is not yet.
void Game::read_spawner_tag(nbt::Tag tag, SpawnerState& s, BlockPos pos, bool in_world) {
    load_spawner(tag, s);
    if (in_world) {
        show_spawner(pos);
        world_.block_changed(pos.x, pos.y, pos.z);
    }
}

// BaseSpawner.load.
void Game::load_spawner(nbt::Tag tag, SpawnerState& s) {
    s.delay = short_or(tag, "Delay", 20);
    if (SpawnData d; read_spawn_data(tag.get("SpawnData"), d)) {
        s.next = SpawnerState::kOwn;
        s.own = std::move(d);
    }
    // "SpawnPotentials", or else what it makes next - or nothing - as the one it may make (one object with it)
    std::vector<WeightedSpawn> potentials;
    const bool listed = read_spawns(tag.get("SpawnPotentials"), potentials);
    if (listed) {
        if (s.next >= 0) {  // (what it makes next was one with an entry of the potentials that are replaced: its own now)
            s.own = s.potentials[static_cast<u32>(s.next)].data;
            s.next = SpawnerState::kOwn;
        }
        s.potentials = std::move(potentials);
    } else {
        WeightedSpawn p;
        if (const SpawnData* next = s.next_data()) p.data = *next;
        s.potentials.clear();
        s.potentials.push_back(std::move(p));
        if (s.next != SpawnerState::kNoNext) s.next = 0;
    }
    s.min_delay = int_or(tag, "MinSpawnDelay", 200);
    s.max_delay = int_or(tag, "MaxSpawnDelay", 800);
    s.count = int_or(tag, "SpawnCount", 4);
    s.max_nearby = int_or(tag, "MaxNearbyEntities", 6);
    s.player_range = int_or(tag, "RequiredPlayerRange", 16);
    s.range = int_or(tag, "SpawnRange", 4);
}

// BaseSpawner.save (and SpawnerBlockEntity.getUpdateTag: the same, less "SpawnPotentials").
void Game::write_spawner(const SpawnerState& s, nbt::Writer& w, bool update) const {
    w.put_short("Delay", static_cast<i16>(s.delay));
    w.put_short("MinSpawnDelay", static_cast<i16>(s.min_delay));
    w.put_short("MaxSpawnDelay", static_cast<i16>(s.max_delay));
    w.put_short("SpawnCount", static_cast<i16>(s.count));
    w.put_short("MaxNearbyEntities", static_cast<i16>(s.max_nearby));
    w.put_short("RequiredPlayerRange", static_cast<i16>(s.player_range));
    w.put_short("SpawnRange", static_cast<i16>(s.range));
    if (const SpawnData* next = s.next_data()) {
        w.begin_compound("SpawnData");
        write_spawn_data(*next, w);
        w.end_compound();
    }
    if (update) return;
    write_spawns(w, "SpawnPotentials", s.potentials);
}

// The tag of its record in a chunk's file: what it is now, and its components.
void Game::spawner_record(u32 gadget, base::ByteBuf& out) const {
    out.clear();
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    if (const SpawnerState* s = const_cast<Game*>(this)->spawner_of(gadget)) write_spawner(*s, w, false);
    nbt::Doc doc;
    if (const nbt::Tag components = kept_entry(gadgets_[gadget].keep, "components", doc); components.type == nbt::kCompound)
        w.put_raw("components", nbt::kCompound, components.bytes());
    w.end_compound();
}

// What its clients are told of it (getUpdateTag): it turns what it makes next in its cage.
void Game::show_spawner(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    const SpawnerState* s = spawner_of(ref->data);
    if (!s) return;
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    write_spawner(*s, w, true);
    w.end_compound();
    world_.set_block_entity_tag(pos.x, pos.y, pos.z, {tag.data, tag.len});
}

// ---------------------------------------------------------------------------- what it does

// SpawnerBlockEntity's setNextSpawnData: `next` (an entry of the potentials, or kOwn: `own`) - and its clients see it. (A cart's
// is BaseSpawner's own: nobody is told.)
void Game::spawner_set_next(SpawnerState& s, BlockPos pos, i32 next, SpawnData&& own) {
    s.next = next;
    if (next == SpawnerState::kOwn) s.own = std::move(own);
    if (s.cart != kNone) return;
    show_spawner(pos);
    world_.block_changed(pos.x, pos.y, pos.z);  // ("level.sendBlockUpdated(pos, state, state, 260)")
}

// BaseSpawner.getOrCreateNextSpawnData: what it makes next - drawn from what it may make, or nothing, the first time.
SpawnData& Game::spawner_next(SpawnerState& s, BlockPos pos) {
    if (SpawnData* next = s.next_data()) return *next;
    const u32 total = total_weight(s.potentials);
    const i32 drawn = total ? static_cast<i32>(at_weight(s.potentials, random_int(total))) : SpawnerState::kOwn;
    spawner_set_next(s, pos, drawn, SpawnData{});
    return *s.next_data();
}

// BaseSpawner.delay: a wait between the least and the most, what it makes the next time drawn, and block event 1
// (its clients wait the least, as they turn it).
void Game::spawner_delay(SpawnerState& s, BlockPos pos) {
    // "minSpawnDelay + random.nextInt(maxSpawnDelay - minSpawnDelay)", of any two ints a tag may say. (Two so far apart that
    // the difference is none above nought stop a vanilla server - nextInt throws -: here it is the least.)
    const i32 span = s.max_delay <= s.min_delay ? 0 : java_sub(s.max_delay, s.min_delay);
    s.delay = span > 0 ? s.min_delay + static_cast<i32>(random_int(static_cast<u32>(span))) : s.min_delay;
    if (const u32 total = total_weight(s.potentials))
        spawner_set_next(s, pos, static_cast<i32>(at_weight(s.potentials, random_int(total))));
    // broadcastEvent: "level.blockEvent(pos, Blocks.SPAWNER, id, 0)" - and MinecartSpawner's, "level.broadcastEntityEvent(this$0,
    // (byte) id)".
    if (s.cart == kNone)
        block_event(pos.x, pos.y, pos.z, 1, 0);
    else if (const u32 row = ents_.by_slot(s.cart); row != kNone)
        entity_event(row, 1);
}

// EntityTypeTest.forExactClass of the type, in the box of the spawner's block grown by its range: how many there are,
// spectators aside. Asked once a try, and a try is a spawner at nought: a pass over the table costs nothing that counts.
u32 Game::spawner_nearby(u32 type, BlockPos pos, i32 range) const {
    const double r = static_cast<double>(range);
    const world::Aabb area{{pos.x - r, pos.y - r, pos.z - r}, {pos.x + 1 + r, pos.y + 1 + r, pos.z + 1 + r}};
    const u32 klass = sp::kTypes[type].klass;
    u32 n = 0;
    for (u32 row = 0; row < ents_.size(); ++row) {
        if (sp::kTypes[ents_.type[row]].klass != klass || (ents_.flags[row] & entity::flag::kGone)) continue;
        if (row < players_.size() && players_[row].spectator()) continue;
        n += world::intersects(box_of(row), area);
    }
    return n;
}

// CustomSpawnRules.isValidPosition
bool Game::light_allows(const SpawnData& d, BlockPos at) const {
    const i32 block = static_cast<i32>(world_.light().light(world::LightEngine::kBlock, at.x, at.y, at.z));
    const i32 sky =
        world_.has_skylight() ? static_cast<i32>(world_.light().light(world::LightEngine::kSky, at.x, at.y, at.z)) : 0;
    const i32 effective = std::max(sky - sky_darken_, 0);  // LevelReader.getEffectiveSkyBrightness
    return block >= d.block_min && block <= d.block_max && effective >= d.sky_min && effective <= d.sky_max;
}

// The end of a spawner's try, of either kind (BaseSpawner.serverTick, TrialSpawner.spawnMob): what `d` says - whose entity's tag
// is `tag` - made at `at`, in the world by then, turned some way, finished as a new one where its tag is its id and nothing
// more, and dressed. `rules`: Mob.checkSpawnRules is asked too. kCannot: there is no such entity here, or one with its UUID is
// there already; kBlocked: the place will not have it.
Game::Spawned Game::make_spawned(const SpawnData& d, nbt::Tag tag, const double at[3], SpawnReason why, bool rules, u32& slot) {
    const u32 type = d.type;
    // EntityType.loadEntityRecursive: what cannot be made of the tag is no entity. (Its EntityType.create would make none of a
    // monster in peace, but none comes here: the rules of the place refused it - a spawner's own "!isFriendly() && difficulty ==
    // PEACEFUL", SpawnPlacements.checkSpawnRules' - and a trial spawner does nothing in peace.)
    EntityTag read;
    std::string error;
    if (!world::summonable(type) || !read_entity_tag(type, tag, read, error) || ents_.full()) {
        LOG_DEBUG("a spawner near %.0f %.0f %.0f makes what this server cannot: %s", at[0], at[1], at[2], error.c_str());
        return Spawned::kCannot;
    }
    const float yaw = random_float() * 360.0f;
    const bool mob = sp::kTypes[type].flags & sp::kMob;
    // Mob.checkSpawnObstruction asks getBoundingBox of the mob its tag has been read into: as large as that says, and where it
    // was put, which of a shulker is the middle of the block (loadEntityRecursive: "e.snapTo(spawnPos.x, spawnPos.y, spawnPos.z,
    // ...)").
    const auto its_size = hooks_of(type).size_to_be;
    const PoseSize size = UNLIKELY(its_size != nullptr) ? its_size(type, tag) : size_to_be(type, read.cold);
    double x = at[0], y = at[1], z = at[2];
    if (UNLIKELY(type == entity_type::kShulker)) shulker_middle(x, y, z);
    if (mob && !mob_may_spawn(type, why, x, y, z, rules, &size)) return Spawned::kBlocked;
    // "hasNoConfiguration"
    const bool bare = tag.size() == 1 && tag.get("id").type == nbt::kString;
    // (What its tag gives a UUID it makes once, and not again while that one is here.)
    slot = summon_with_riders(type, at[0], at[1], at[2], tag, error);
    if (slot == kNone) return Spawned::kCannot;
    // "entity.snapTo(entity.getX(), entity.getY(), entity.getZ(), random.nextFloat() * 360.0f, 0)", of what was loaded: over its
    // tag's Rotation - of which its head and its body stay turned.
    ents_.yaw[ents_.by_slot(slot)] = yaw, ents_.pitch[ents_.by_slot(slot)] = 0.0f;
    tracker_.created_turned(ents_.by_slot(slot));
    if (mob && bare) finalize_spawn(slot, nullptr, why);
    if (mob && d.dressed) equip_from_table(slot, d.equipment);  // "nextSpawnData.getEquipment().ifPresent(mob::equip)"
    return Spawned::kMade;
}

// BaseSpawner.serverTick.
void Game::spawner_tick(SpawnerState& s, BlockPos pos) {
    // isNearPlayer: EntityGetter.hasNearbyAlivePlayer - one that is no spectator and alive, nearer than the range
    // (a range under nought: anywhere) to the middle of its block.
    const double cx = pos.x + 0.5, cy = pos.y + 0.5, cz = pos.z + 0.5;
    const double range = static_cast<double>(s.player_range);
    bool near = false;
    for (u32 pi = 0; pi < players_.size() && !near; ++pi) {
        if (players_[pi].spectator() || dead_or_dying(pi)) continue;
        const double dx = ents_.x[pi] - cx, dy = ents_.y[pi] - cy, dz = ents_.z[pi] - cz;
        near = range < 0 || dx * dx + dy * dy + dz * dz < range * range;
    }
    if (!near || !spawner_blocks_work_) return;
    if (s.delay == -1) spawner_delay(s, pos);
    if (s.delay > 0) {
        --s.delay;
        return;
    }
    bool made = false;
    // (What it makes next is the same object through all its tries: nothing in them changes it.)
    const SpawnData* next = &spawner_next(s, pos);
    // ...so its tag is read once for them all, into what is kept between ticks (spawner_bytes_).
    base::ByteBuf& bytes = spawner_bytes_;
    nbt::Doc& doc = spawner_doc_;
    const bool parsed = next->type != ~0u && parse_spawned_entity(*next, bytes, doc);
    // (SpawnCount is any int a tag says, and vanilla tries as often in one tick; a save keeps a short of it, and no more
    // tries than that are made here.)
    const i32 tries = std::min(s.count, 32767);
    for (i32 c = 0; c < tries; ++c) {
        if (next->type == ~0u) {  // EntityType.by: no type
            spawner_delay(s, pos);
            return;
        }
        const u32 type = next->type;
        // where: its tag's "Pos" (Vec3.CODEC), or a place drawn about the spawner
        double x, y, z;
        if (double v[3]; parsed && doubles_of(doc.root().get("Pos"), v)) {
            x = v[0], y = v[1], z = v[2];
        } else {
            const double r = static_cast<double>(s.range);
            x = pos.x + (random_double() - random_double()) * r + 0.5;
            y = static_cast<double>(pos.y + static_cast<i32>(random_int(3)) - 1);
            z = pos.z + (random_double() - random_double()) * r + 0.5;
        }
        // A place a tag names is anywhere a double can be, one drawn within its SpawnRange as far away as an int, and what
        // follows counts cells from it. Vanilla has no such test (its Mth.floor saturates, its loops stop); a mob outside
        // the world (Level.isInSpawnableBounds, as /summon asks) is one that cannot be made here, and the spawner waits
        // again.
        if (!(std::abs(x) < 30000000.0 && std::abs(z) < 30000000.0 && std::abs(y) < 20000000.0)) {
            spawner_delay(s, pos);
            return;
        }
        if (!spawn_box_free(type, SpawnReason::kSpawner, x, y, z)) continue;  // "level.noCollision(entityType.getSpawnAABB(...))"
        const BlockPos at{static_cast<i32>(std::floor(x)), static_cast<i32>(std::floor(y)), static_cast<i32>(std::floor(z))};
        if (next->custom) {
            // CustomSpawnRules.isValidPosition - and nothing unfriendly in peace
            if (!sp::kCategory[sp::kTypes[type].category].friendly && difficulty_ == Difficulty::kPeaceful) continue;
            if (!light_allows(*next, at)) continue;
        } else if (!check_spawn_rules(type, SpawnReason::kSpawner, at)) {
            continue;
        }
        // (Vanilla loads what it makes first and counts then; whichever of the two is why there is none, it waits again.)
        if (!parsed || spawner_nearby(type, pos, s.range) >= static_cast<u32>(std::max(s.max_nearby, 0))) {
            spawner_delay(s, pos);
            return;
        }
        // Mob.checkSpawnRules is asked where the spawner has no rules of its own. "if (entity == null)" and "if
        // (!level.tryAddFreshEntityWithPassengers(entity)) { delay(level, pos); return; }".
        const double to[3] = {x, y, z};
        u32 slot = kNone;
        const Spawned done = make_spawned(*next, doc.root(), to, SpawnReason::kSpawner, !next->custom, slot);
        if (done == Spawned::kBlocked) continue;
        if (done == Spawned::kCannot) {
            spawner_delay(s, pos);
            return;
        }
        level_event(kSpawnerSpawns, pos, 0);
        game_event(events::kEntityPlace, at, ents_.by_slot(slot));
        if (sp::kTypes[type].flags & sp::kMob)
            entity_event_of_new(ents_.by_slot(slot), kPoof);  // "mob.spawnAnim()": of one nobody is shown yet
        made = true;
    }
    if (made) spawner_delay(s, pos);
}

// SpawnerBlockEntity.serverTick of every spawner, where block entities tick (Level.shouldTickBlocksAt).
void Game::tick_spawners() {
    for (usize i = 0; i < spawners_.size(); ++i) {
        if (spawners_[i].gadget == kNone) continue;
        const u32 gadget = spawners_[i].gadget;
        const BlockPos pos{gadgets_[gadget].x, gadgets_[gadget].y, gadgets_[gadget].z};
        const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
        if (UNLIKELY(!chunk || !chunk->ticking || !in_border(pos))) continue;
        spawner_tick(spawners_[i], pos);  // (what it makes is added after: spawners_ is not grown by a tick)
    }
}

// SpawnEggItem.useOn, of a spawner: what it makes becomes the egg's type - or, for an operator whose egg says more
// of what it makes, that too (TypedEntityData.loadInto) - and its clients see it. Where spawner_blocks_work does
// not hold, a word and nothing else.
Game::Used Game::use_egg_on_spawner(u32 pi, BlockPos pos, const EggType& egg) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    SpawnerState* s = ref && !(ref->data & kOpaqueBlockEntity) ? spawner_of(ref->data) : nullptr;
    if (!s) return Used::kPass;
    if (!spawner_blocks_work_) {
        system_message(pi, text::Text::translatable("advMode.notEnabled.spawner"));
        return Used::kPass;  // (FAIL)
    }
    SpawnData& next = spawner_next(*s, pos);  // getOrCreateNextSpawnData (a draw where it has none yet)
    base::ByteBuf bytes;
    nbt::Doc doc;
    if (!parse_spawned_entity(next, bytes, doc)) return Used::kPass;
    const std::string id(entity_type::kNames[egg.type]);
    base::ByteBuf with_id;
    {
        nbt::Writer w(with_id);
        w.root(nbt::kCompound);
        w.put_string("id", id);
        w.end_compound();
    }
    nbt::Doc id_doc;
    if (id_doc.parse({with_id.data, with_id.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return Used::kPass;
    // putString("id", ...) - then, for an operator with the egg's tag, that tag merged over it (CompoundTag.merge)
    base::ByteBuf merged, again;
    nbt::Writer(merged).root(nbt::kCompound);
    nbt::merge(doc.root(), id_doc.root(), merged);
    nbt::Doc egg_doc, step_doc;
    const base::ByteBuf* last = &merged;
    if (players_[pi].level > 0 && !egg.rest.empty() &&
        egg_doc.parse(egg.rest, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
        egg_doc.root().type == nbt::kCompound) {
        if (step_doc.parse({merged.data, merged.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
            return Used::kPass;
        nbt::Writer(again).root(nbt::kCompound);
        nbt::merge(step_doc.root(), egg_doc.root(), again);
        last = &again;
    }
    nbt::Doc result;
    if (result.parse({last->data, last->len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return Used::kPass;
    set_spawned_entity(next, result.root());
    world_.mark_dirty(pos.x, pos.z);  // setChanged
    show_spawner(pos);
    world_.block_changed(pos.x, pos.y, pos.z);  // "level.sendBlockUpdated(pos, blockState, blockState, 3)"
    game_event(events::kBlockChange, pos, pi);
    return Used::kSuccess;
}

}  // namespace server
