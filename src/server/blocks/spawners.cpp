// SPDX-License-Identifier: GPL-3.0-or-later
// The spawner: SpawnerBlock, SpawnerBlockEntity and its BaseSpawner (26.3), and a spawn egg used on one
// (SpawnEggItem.useOn).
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
// Not here: what a spawned mob wears (SpawnData.equipment is kept and written, not put on: an EquipmentTable is a
// loot table's); what rides it (loadEntityRecursive's Passengers); the game event ENTITY_PLACE (nothing listens);
// entities that collide like blocks (a boat, a shulker) in `noCollision`; the delay a client that comes later is
// shown, which is the one of the spawner's last update (vanilla writes the chunk's packet as it is sent).
#include <algorithm>
#include <cmath>

#include "base/log.hpp"
#include "nbt/nbt.hpp"
#include "nbt/ops.hpp"
#include "proto/identifier.hpp"
#include "server/game.hpp"
#include "server/save/tag_values.hpp"
#include "world/collide.hpp"

#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace sp = proto::gen::spawning;
namespace entity_type = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;
using Data = SpawnerState::Data;

namespace {

// Level.levelEvent(LevelEvent.PARTICLES_MOBBLOCK_SPAWN): the smoke and the flames a spawner shows as it makes one.
constexpr u32 kSpawnerSpawns = 2004;
// Mob.spawnAnim: "level().broadcastEntityEvent(this, EntityEvent.POOF)" - the poof its clients show.
constexpr u8 kPoof = 20;

// Entity.getDimensions of what is about to be made of a tag and is no entity yet: as large as its type is - or, where the tag
// says it is young (an AgeableMob's `Age`, a zombie's `IsBaby`), as its class says its young are. (Taken for grown: a young
// one of what has no mind - what hatches, a villager -, for there is no row to say how large it is; and a camel that is to lie.)
PoseSize size_to_be(u32 type, const entity::Cold& cold) {
    const entity_type::Info& info = entity_type::kInfo[type];
    const bool young = (cold.age < 0 && info.ageable) || (cold.monster & entity::cold::kBabyZombie);
    if (const u8 mob = mobs::kMobOf[type]; young && mob != mobs::kNoMob && mobs::kMobs[mob].baby[0] != 0.0f)
        return {mobs::kMobs[mob].baby[0], mobs::kMobs[mob].baby[1], mobs::kMobs[mob].baby[2]};
    return {info.width, info.height, info.eye_height};
}

// InclusiveRange.INT (ExtraCodecs.intervalCodec): a number, a list of two, or {min_inclusive, max_inclusive} - and
// then the least may be no more than the most. False: none of these.
bool read_range(nbt::Tag t, i32& lo, i32& hi) {
    if (t.numeric()) {
        lo = hi = t.as_int();
        return true;
    }
    if (t.collection()) {
        if (t.size() != 2) return false;
        i32 v[2];
        u32 n = 0;
        for (const nbt::Tag e : t.elements()) {
            if (!e.numeric()) return false;
            v[n++] = e.as_int();
        }
        lo = v[0], hi = v[1];
    } else if (t.type == nbt::kCompound) {
        const nbt::Tag a = t.get("min_inclusive"), b = t.get("max_inclusive");
        if (!a.numeric() || !b.numeric()) return false;
        lo = a.as_int(), hi = b.as_int();
    } else {
        return false;
    }
    return lo <= hi;
}

// ...and written: one number where both ends are the same, else the two as a list (NbtOps makes an int array of it).
void write_range(nbt::Writer& w, std::string_view name, i32 lo, i32 hi) {
    if (lo == hi) {
        w.put_int(name, lo);
    } else {
        const i32 both[2] = {lo, hi};
        w.put_int_array(name, both);
    }
}

// SpawnData's constructor: the entity's "id" read as an identifier and put back as one - or taken out, where it
// is no identifier - and EntityType.by: the type it names.
void set_entity(Data& d, nbt::Tag entity) {
    d.entity.clear();
    d.type = ~0u;
    std::string id;
    bool has_id = false;
    if (const nbt::Tag t = entity.get("id"); t.type == nbt::kString) {
        Identifier parsed;
        const std::string text = nbt::to_utf8(t.str());  // (what `parsed` looks into)
        if (parse_identifier(text, parsed)) {
            id.assign(parsed.ns);
            id += ':';
            id += parsed.path;
            has_id = true;
        }
    }
    base::ByteBuf out;
    nbt::Writer w(out);
    bool put = false;
    for (const nbt::Tag e : entity.entries()) {
        if (e.name() == "id") {
            if (has_id && !put) w.put_string("id", id), put = true;  // (where it was: CompoundTag keeps its place)
            continue;
        }
        w.put_raw(e.name(), e.type, e.bytes());
    }
    w.end_compound();
    d.entity.assign(out.data, out.data + out.len);
    if (has_id) {
        const u32 type = world::find_entity_type(id);
        if (type != world::kNoId) d.type = type;
    }
}

// SpawnData.CODEC: "entity" (a compound, which it must have), "custom_spawn_rules" and "equipment" if they are
// there. False: it does not read - a rule's light outside nought to fifteen does not.
bool read_data(nbt::Tag t, Data& out) {
    if (t.type != nbt::kCompound) return false;
    const nbt::Tag entity = t.get("entity");
    if (entity.type != nbt::kCompound) return false;
    Data d;
    if (const nbt::Tag rules = t.get("custom_spawn_rules")) {
        if (rules.type != nbt::kCompound) return false;
        d.custom = true;
        // lightLimit: lenientOptionalFieldOf (what does not read is nought to fifteen), validated against 0..15
        const auto limit = [&](std::string_view name, i32& lo, i32& hi) {
            i32 a = 0, b = 15;
            if (const nbt::Tag v = rules.get(name); v && read_range(v, a, b)) lo = a, hi = b;
            return lo >= 0 && hi <= 15;
        };
        if (!limit("block_light_limit", d.block_min, d.block_max) || !limit("sky_light_limit", d.sky_min, d.sky_max))
            return false;
    }
    if (const nbt::Tag equipment = t.get("equipment")) {
        d.equipment.push_back(static_cast<u8>(equipment.type));
        const std::span<const u8> b = equipment.bytes();
        d.equipment.insert(d.equipment.end(), b.begin(), b.end());
    }
    set_entity(d, entity);
    out = std::move(d);
    return true;
}

void write_data(const Data& d, nbt::Writer& w) {
    w.put_raw("entity", nbt::kCompound, d.entity);
    if (d.custom) {
        w.begin_compound("custom_spawn_rules");
        if (d.block_min != 0 || d.block_max != 15) write_range(w, "block_light_limit", d.block_min, d.block_max);
        if (d.sky_min != 0 || d.sky_max != 15) write_range(w, "sky_light_limit", d.sky_min, d.sky_max);
        w.end_compound();
    }
    if (!d.equipment.empty())
        w.put_raw("equipment", static_cast<nbt::Type>(d.equipment[0]), std::span<const u8>(d.equipment).subspan(1));
}

// The entity a spawn data makes, as a document over `bytes` (which it reads in place: kept as long as it is).
bool parse_entity(const Data& d, base::ByteBuf& bytes, nbt::Doc& doc) {
    bytes.clear();
    *bytes.reserve(1) = nbt::kCompound;  // (the type, then the payload: a nameless tag)
    ++bytes.len;
    bytes.append(d.entity.data(), d.entity.size());
    return doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone;
}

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

// BaseSpawner.load. `in_world`: the spawner is in the world (a command, a stack), and what it makes next, read,
// is sent to who sees it (SpawnerBlockEntity's setNextSpawnData: sendBlockUpdated); a chunk that is read is not yet.
void Game::read_spawner_tag(nbt::Tag tag, SpawnerState& s, BlockPos pos, bool in_world) {
    s.delay = short_or(tag, "Delay", 20);
    if (Data d; read_data(tag.get("SpawnData"), d)) {
        s.next = SpawnerState::kOwn;
        s.own = std::move(d);
    }
    // "SpawnPotentials", or else what it makes next - or nothing - as the one it may make (one object with it)
    std::vector<SpawnerState::Potential> potentials;
    bool listed = false;
    if (const nbt::Tag list = tag.get("SpawnPotentials"); list.collection()) {
        listed = true;
        for (const nbt::Tag e : list.elements()) {  // (an entry that does not read is left out: a partial result)
            SpawnerState::Potential p;
            const nbt::Tag weight = e.type == nbt::kCompound ? e.get("weight") : nbt::Tag{};
            if (!weight.numeric() || weight.as_int() < 0 || !read_data(e.get("data"), p.data)) continue;
            p.weight = weight.as_int();
            potentials.push_back(std::move(p));
        }
    }
    if (listed) {
        if (s.next >= 0) {  // (what it makes next was one with an entry of the potentials that are replaced: its own now)
            s.own = s.potentials[static_cast<u32>(s.next)].data;
            s.next = SpawnerState::kOwn;
        }
        s.potentials = std::move(potentials);
    } else {
        SpawnerState::Potential p;
        if (const Data* next = s.next_data()) p.data = *next;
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
    if (in_world) {
        show_spawner(pos);
        world_.block_changed(pos.x, pos.y, pos.z);
    }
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
    if (const Data* next = s.next_data()) {
        w.begin_compound("SpawnData");
        write_data(*next, w);
        w.end_compound();
    }
    if (update) return;
    w.begin_list("SpawnPotentials", nbt::kCompound, static_cast<u32>(s.potentials.size()));
    for (const SpawnerState::Potential& p : s.potentials) {
        w.begin_compound();
        w.begin_compound("data");
        write_data(p.data, w);
        w.end_compound();
        w.put_int("weight", p.weight);
        w.end_compound();
    }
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

// SpawnerBlockEntity's setNextSpawnData: `next` (an entry of the potentials, or kOwn: `own`) - and its clients see it.
void Game::spawner_set_next(SpawnerState& s, BlockPos pos, i32 next, Data&& own) {
    s.next = next;
    if (next == SpawnerState::kOwn) s.own = std::move(own);
    show_spawner(pos);
    world_.block_changed(pos.x, pos.y, pos.z);  // ("level.sendBlockUpdated(pos, state, state, 260)")
}

// WeightedList.getRandom: a draw of the whole weight, and the entry it lands in - none (and no draw) where there is
// no weight.
static i32 draw_potential(const SpawnerState& s, u32 drawn) {
    for (u32 i = 0; i < s.potentials.size(); ++i) {
        if (drawn < static_cast<u32>(s.potentials[i].weight)) return static_cast<i32>(i);
        drawn -= static_cast<u32>(s.potentials[i].weight);
    }
    return SpawnerState::kNoNext;
}
static u32 total_weight(const SpawnerState& s) {
    u32 total = 0;
    for (const SpawnerState::Potential& p : s.potentials) total += static_cast<u32>(p.weight);
    return total;
}

// BaseSpawner.getOrCreateNextSpawnData: what it makes next - drawn from what it may make, or nothing, the first time.
Data& Game::spawner_next(SpawnerState& s, BlockPos pos) {
    if (Data* next = s.next_data()) return *next;
    const u32 total = total_weight(s);
    const i32 drawn = total ? draw_potential(s, random_int(total)) : SpawnerState::kNoNext;
    spawner_set_next(s, pos, drawn == SpawnerState::kNoNext ? SpawnerState::kOwn : drawn, Data{});
    return *s.next_data();
}

// BaseSpawner.delay: a wait between the least and the most, what it makes the next time drawn, and block event 1
// (its clients wait the least, as they turn it).
void Game::spawner_delay(SpawnerState& s, BlockPos pos) {
    // "minSpawnDelay + random.nextInt(maxSpawnDelay - minSpawnDelay)", of any two ints a tag may say. (Two so far apart that
    // the difference is none above nought stop a vanilla server - nextInt throws -: here it is the least.)
    const i32 span = s.max_delay <= s.min_delay ? 0 : java_sub(s.max_delay, s.min_delay);
    s.delay = span > 0 ? s.min_delay + static_cast<i32>(random_int(static_cast<u32>(span))) : s.min_delay;
    if (const u32 total = total_weight(s)) {
        const i32 drawn = draw_potential(s, random_int(total));
        if (drawn != SpawnerState::kNoNext) spawner_set_next(s, pos, drawn);
    }
    block_event(pos.x, pos.y, pos.z, 1, 0);  // (broadcastEvent: "level.blockEvent(pos, Blocks.SPAWNER, id, 0)")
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
    const Data* next = &spawner_next(s, pos);
    // ...so its tag is read once for them all, into what is kept between ticks (spawner_bytes_).
    base::ByteBuf& bytes = spawner_bytes_;
    nbt::Doc& doc = spawner_doc_;
    const bool parsed = next->type != ~0u && parse_entity(*next, bytes, doc);
    // (SpawnCount is any int a tag says, and vanilla tries as often in one tick; a save keeps a short of it, and no more
    // tries than that are made here.)
    const i32 tries = std::min(s.count, 32767);
    for (i32 c = 0; c < tries; ++c) {
        if (next->type == ~0u) {  // EntityType.by: no type
            spawner_delay(s, pos);
            return;
        }
        const u32 type = next->type;
        // where: its tag's "Pos" (Vec3.CODEC: three numbers - of more the first three, and what is none counts for nothing:
        // TagValueInput.read takes what of a list its codec could), or a place drawn about the spawner
        double x = 0.0, y = 0.0, z = 0.0;
        u32 said = 0;
        if (parsed) {
            double v[3];
            if (const nbt::Tag p = doc.root().get("Pos"); p.collection())
                for (const nbt::Tag e : p.elements())
                    if (said < 3 && e.numeric()) v[said++] = e.as_double();
            if (said == 3) x = v[0], y = v[1], z = v[2];
        }
        if (said != 3) {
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
        if (!spawn_box_free(type, x, y, z)) continue;  // "level.noCollision(entityType.getSpawnAABB(...))"
        const BlockPos at{static_cast<i32>(std::floor(x)), static_cast<i32>(std::floor(y)), static_cast<i32>(std::floor(z))};
        if (next->custom) {
            // CustomSpawnRules.isValidPosition - and nothing unfriendly in peace
            if (!sp::kCategory[sp::kTypes[type].category].friendly && difficulty_ == Difficulty::kPeaceful) continue;
            const i32 block = static_cast<i32>(world_.light().light(world::LightEngine::kBlock, at.x, at.y, at.z));
            const i32 sky =
                world_.has_skylight() ? static_cast<i32>(world_.light().light(world::LightEngine::kSky, at.x, at.y, at.z)) : 0;
            const i32 effective = std::max(sky - sky_darken_, 0);  // LevelReader.getEffectiveSkyBrightness
            if (block < next->block_min || block > next->block_max || effective < next->sky_min || effective > next->sky_max)
                continue;
        } else if (!check_spawn_rules(type, SpawnReason::kSpawner, at)) {
            continue;
        }
        // EntityType.loadEntityRecursive: what cannot be made of the tag is no entity - and it waits again. (Its
        // EntityType.create would make none of a monster in peace, but none comes here: the rules above refused it -
        // the custom ones' "!isFriendly() && difficulty == PEACEFUL", SpawnPlacements.checkSpawnRules' own.)
        EntityTag read;
        std::string why;
        if (!parsed || !world::summonable(type) || !read_entity_tag(type, doc.root(), read, why) || ents_.full()) {
            LOG_DEBUG("a spawner at %d %d %d makes what this server cannot: %s", pos.x, pos.y, pos.z, why.c_str());
            spawner_delay(s, pos);
            return;
        }
        if (spawner_nearby(type, pos, s.range) >= static_cast<u32>(std::max(s.max_nearby, 0))) {
            spawner_delay(s, pos);
            return;
        }
        const float yaw = random_float() * 360.0f;
        const bool mob = sp::kTypes[type].flags & sp::kMob;
        // Mob.checkSpawnRules (not where the spawner has rules of its own) and Mob.checkSpawnObstruction - which asks
        // getBoundingBox of the mob its tag has been read into.
        const PoseSize size = size_to_be(type, read.cold);
        if (mob && !mob_may_spawn(type, SpawnReason::kSpawner, x, y, z, !next->custom, &size)) continue;
        // "hasNoConfiguration": a tag that is its id and nothing more - such a mob is finished as a new one
        const bool bare = doc.root().size() == 1 && doc.root().get("id").type == nbt::kString;
        // "if (!level.tryAddFreshEntityWithPassengers(entity)) { delay(level, pos); return; }": what its tag gives a UUID it
        // makes once, and not again while that one is here.
        const u32 slot = summon(type, x, y, z, doc.root(), why, 0.0f, true);
        if (slot == kNone) {
            spawner_delay(s, pos);
            return;
        }
        // "entity.snapTo(entity.getX(), entity.getY(), entity.getZ(), random.nextFloat() * 360.0f, 0)", of what was loaded: over
        // its tag's Rotation - of which its head and its body stay turned.
        ents_.yaw[ents_.by_slot(slot)] = yaw, ents_.pitch[ents_.by_slot(slot)] = 0.0f;
        tracker_.created_turned(ents_.by_slot(slot));
        if (mob && bare) finalize_spawn(slot, nullptr, SpawnReason::kSpawner);
        level_event(kSpawnerSpawns, pos, 0);
        if (mob) entity_event_of_new(ents_.by_slot(slot), kPoof);  // "mob.spawnAnim()": of one nobody is shown yet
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
        if (UNLIKELY(!chunk || !chunk->ticking)) continue;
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
    Data& next = spawner_next(*s, pos);  // getOrCreateNextSpawnData (a draw where it has none yet)
    base::ByteBuf bytes;
    nbt::Doc doc;
    if (!parse_entity(next, bytes, doc)) return Used::kPass;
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
    set_entity(next, result.root());
    world_.mark_dirty(pos.x, pos.z);  // setChanged
    show_spawner(pos);
    world_.block_changed(pos.x, pos.y, pos.z);  // "level.sendBlockUpdated(pos, blockState, blockState, 3)"
    return Used::kSuccess;
}

}  // namespace server
