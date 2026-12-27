// SPDX-License-Identifier: GPL-3.0-or-later
// Lightning: where a thunderstorm strikes, the bolt, and what it does to whom and what it strikes. Ports of (26.3):
//   ServerChunkCache.tickSpawningChunk, ChunkMap.collectSpawningChunks, of what is lightning's  ->  tick_thunder()
//   ServerLevel (tickThunder, findLightningTargetAround, findLightningRod)  ->  thunder_in(), lightning_target(), nearest_rod()
//   LightningBolt (tick, spawnFire, powerLightningRod, clearCopperOnLightningStrike, randomWalkCleaningCopper,
//     randomStepCleaningCopper), LightningRodBlock.onLightningStrike, WeatheringCopper (getFirst, getPrevious)
//   Entity.thunderHit and those that are a class's own: Creeper's, Pig's, MushroomCow's, Turtle's, ArmorStand's,
//     BlockAttachedEntity's, Cushion's (others are their classes' hooks, `struck`: a villager's, server/mobs/mob_villager.cpp)
//
// A bolt is a row of the entity table that shows nothing but where it is, and a Bolt (bolts_). It moves nowhere, and has its turn
// among the entities that tick for the second or so it is there: what is lit, cleaned and powered is so in its first tick, whom
// it reaches it hits in every tick in which it is seen. What is heard of it its clients make themselves, of the entity that
// appears.
//
// When a storm strikes is drawn by the strike and not by the chunk (draws_before_hit), and where the rods are is kept by chunk
// (rod_chunks_): vanilla asks its points of interest for every block of the kind within 128 blocks, here the columns of the
// chunks that may hold one are looked down - a rod counts only where it is the highest block of its column.
//
// Where this differs from vanilla: whoever looks for what is in a box - a plate, a piston, a blast - does not find a bolt, and
// what a bolt's tag says of its fire is not counted down. Whom a storm strikes of several is drawn, and the order they are
// numbered in is that of a grid's cells.
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include "entity/variants.hpp"
#include "server/game.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/records/criteria.hpp"
#include "server/redstone/redstone.hpp"

#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;
namespace mobs = proto::gen::mobs;
namespace rod = redstone::rod;

namespace {

constexpr double kDamageRadius = 3.0;       // LightningBolt.DAMAGE_RADIUS
constexpr i32 kRodRange = 128;              // LightningRodBlock.RANGE
constexpr i32 kRodActivationTicks = 8;      // LightningRodBlock.ACTIVATION_TICKS
constexpr u32 kElectricSparks = 3002;       // LevelEvent.PARTICLES_ELECTRIC_SPARK: of a rod its axis, of copper -1
constexpr double kNearForSpawning = 128.0;  // ChunkMap.playerIsCloseEnoughForSpawning: "distance < 16384.0"

bool is_rod(BlockState s) { return world::block_info_of(s).kind == block_kind::kLightningRod; }

// Direction.getAxis().ordinal(): X, Y, Z.
constexpr i32 axis_of(u32 dir) { return dir < world::kNorth ? 1 : dir < world::kWest ? 2 : 0; }

// WeatheringCopper.getPrevious(state), getFirst(state): the block a stage back, and the one that is as new, each with the
// properties of the state. Of what is as new: itself.
BlockState stage_back(BlockState s) {
    const u32 from = world::weathered_from(world::block_of(s));
    return from ? static_cast<BlockState>(from + (s - world::block_info_of(s).first_state)) : s;
}
BlockState as_new(BlockState s) {
    for (BlockState back = stage_back(s); back != s; back = stage_back(s)) s = back;
    return s;
}

}  // namespace

// ---------------------------------------------------------------------------- a bolt, made and gone

Game::Bolt* Game::bolt_of(u32 slot) {
    const auto at = std::find_if(bolts_.begin(), bolts_.end(), [&](const Bolt& b) { return b.slot == slot; });
    return at == bolts_.end() ? nullptr : &*at;
}

// "new LightningBolt(type, level)" and Level.addFreshEntity: its slot.
u32 Game::add_bolt(Uuid uuid, double x, double y, double z, float yaw, float pitch) {
    entity::Store::Moves moved;
    const u32 row = tracker_.spawn(entity_type::kLightningBolt, false, uuid, x, y, z, yaw, pitch, moved);
    const u32 slot = ents_.slot[row];
    Bolt& bolt = bolts_.emplace_back();
    bolt.slot = slot;
    bolt.flashes = static_cast<i32>(random_int(3)) + 1;
    start_ticking(slot, gp::kMoverBolt);
    return slot;
}

// Game::remove_entity, of whatever goes while there is a bolt.
void Game::bolt_gone(u32 slot) {
    std::erase_if(bolts_, [&](const Bolt& b) { return b.slot == slot; });
    if (bolts_.empty()) changed_by_bolt_.clear();
}

u32 Game::strike_lightning(double x, double y, double z, u32 cause, bool visual) {
    if (UNLIKELY(ents_.full())) return kNone;
    const entity::Handle whose = cause == kNone ? 0 : ents_.handle(cause);
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const u32 slot = add_bolt(uuid, x, y, z, 0.0f, 0.0f);
    Bolt& bolt = *bolt_of(slot);
    bolt.visual = visual;
    bolt.cause = whose;
    return ents_.by_slot(slot);
}

// ---------------------------------------------------------------------------- its tick

// LightningBolt.tick. In its first tick it lights what is where it comes down - and, where the game is normal or hard, four more
// places about it, if they will burn -, a rod under it is powered, and copper is cleaned. It hits as long as its life is not
// over, twice; then it is seen again now and then, one to three times - one draw of ten in the first tick without it, two in the
// next, and so on -, and each time it lights its place and hits twice more.
void Game::tick_lightning(u32 slot, u32 row) {
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    // (By value: what it does may make entities, and one of them may be a bolt. The list of whom it has hit goes along.)
    Bolt bolt = std::move(*bolt_of(slot));
    const BlockPos pos{floor_int(x), floor_int(y), floor_int(z)};
    // Entity.checkBelowWorld, in its base tick: gone - and what its own tick does it does all the same.
    bool over = y < static_cast<double>(world_.min_y() - 64);
    if (bolt.life == 2) {
        if (!bolt.visual && (difficulty_ == Difficulty::kNormal || difficulty_ == Difficulty::kHard))
            bolt.fires += bolt_lights(pos, 4);
        // getStrikePosition: "BlockPos.containing(position.x, position.y - 1.0E-6, position.z)"
        const BlockPos struck{pos.x, floor_int(y - 1.0E-6), pos.z};
        bolt_powers_rod(struck);
        bolt_cleans_copper(struck);
        game_event_of(events::kLightningStrike, ents_.by_slot(slot));
    }
    --bolt.life;
    if (bolt.life < 0) {
        if (bolt.flashes == 0) {
            bolt_seen(bolt, x, y, z);
            over = true;
        } else if (bolt.life < -static_cast<i32>(random_int(10))) {
            --bolt.flashes;
            bolt.life = 1;
            if (!bolt.visual) bolt.fires += bolt_lights(pos, 0);  // (whatever the difficulty)
        }
    }
    if (bolt.life >= 0 && !bolt.visual) bolt_hits(bolt, x, y, z);
    if (Bolt* now = bolt_of(slot); now != nullptr) *now = std::move(bolt);
    if (over && ents_.by_slot(slot) != kNone && bolt_of(slot) != nullptr) remove_entity(slot);
}

// LightningBolt.spawnFire(additionalSources): where fires may be lit (canSpreadFireAround), one at `pos`, and one at each of
// `more` places drawn about it - where there is air, and the fire would stay.
i32 Game::bolt_lights(BlockPos pos, u32 more) {
    if (!can_spread_fire_around(pos)) return 0;
    i32 lit = 0;
    const auto light = [&](BlockPos at) {
        if (!world::is_air(state_for_client(at))) return;
        const BlockState fire = fire_state(at);
        if (fire_survives(fire, at)) set_block(at, fire), ++lit;
    };
    light(pos);
    for (u32 i = 0; i < more; ++i) {
        const i32 dx = static_cast<i32>(random_int(3)) - 1, dy = static_cast<i32>(random_int(3)) - 1;
        light({pos.x + dx, pos.y + dy, pos.z + static_cast<i32>(random_int(3)) - 1});
    }
    return lit;
}

// The end of a bolt, before it is gone: "List<Entity> viewers = level().getEntities(this, <the box fifteen blocks about it, and
// to twenty-one over it>, entity -> entity.isAlive() && !hitEntities.contains(entity)); for (ServerPlayer player :
// level().getPlayers(player -> player.distanceTo(this) < 256.0f)) CriteriaTriggers.LIGHTNING_STRIKE.trigger(player, this,
// viewers)". (A spectator is in no such list here: no criterion of the jar's asks for a player there.)
void Game::bolt_seen(const Bolt& bolt, double x, double y, double z) {
    constexpr double kViewerRadius = 15.0;
    bool looked = false;
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (LIKELY(!Criteria::heard(*this, pi, trigger::kLightningStrike)) || (ents_.flags[pi] & entity::flag::kGone)) continue;
        const double dx = ents_.x[pi] - x, dy = ents_.y[pi] - y, dz = ents_.z[pi] - z;
        if (!(static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz)) < 256.0f)) continue;
        if (!std::exchange(looked, true)) {
            const world::Aabb about{{x - kViewerRadius, y - kViewerRadius, z - kViewerRadius},
                                    {x + kViewerRadius, y + 6.0 + kViewerRadius, z + kViewerRadius}};
            entities_in(about, bolt_near_);
            std::erase_if(bolt_near_, [&](u32 row) {
                return !alive(row) || (ents_.flags[row] & entity::flag::kGone) || ents_.slot[row] == bolt.slot ||
                       std::find(bolt.hit.begin(), bolt.hit.end(), ents_.handle(row)) != bolt.hit.end();
            });
        }
        Criteria::lightning_strike(*this, pi, ents_.by_slot(bolt.slot), bolt_near_);
    }
}

// LightningBolt.powerLightningRod, LightningRodBlock.onLightningStrike: powered, what it stands on told, its tick asked for -
// which ends that - and sparks along it.
void Game::bolt_powers_rod(BlockPos pos) {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (!is_rod(state)) return;
    const u32 off = state - world::block_info_of(state).first_state;
    const u32 facing = redstone::kFacingOfSix[off / rod::kFacingStride];
    if (off / rod::kPoweredStride % 2 != 0) set_block(pos, static_cast<BlockState>(state - rod::kPoweredStride));
    update_neighbors_at(redstone::step(pos, world::opposite(facing)), world::block_of(state));  // updateNeighbours
    schedule_tick(pos, state, kRodActivationTicks);
    level_event(kElectricSparks, pos, axis_of(facing));
}

// LightningBolt.clearCopperOnLightningStrike: copper that is struck is as new - and three to five walks go out from it, each of
// up to eight steps from one block of copper to another beside it, which loses a stage. (Waxed copper is not changed, and is
// walked from; no walk goes over it.)
void Game::bolt_cleans_copper(BlockPos struck) {
    const auto weathers = [&](BlockPos at) { return world::block_info_of(world_.block(at.x, at.y, at.z)).weather != 0; };
    const bool weathering = weathers(struck);
    if (!weathering && !world::has_wax_on(world::block_of(world_.block(struck.x, struck.y, struck.z)))) return;
    if (weathering) set_block(struck, as_new(world_.block(struck.x, struck.y, struck.z)));
    const u32 strikes = random_int(3) + 3;
    for (u32 strike = 0; strike < strikes; ++strike) {
        BlockPos at = struck;
        const u32 steps = random_int(8) + 1;
        for (u32 step = 0; step < steps; ++step) {
            // randomStepCleaningCopper: "BlockPos.randomInCube(level.getRandom(), 10, pos, 1)", the first that weathers
            bool found = false;
            for (u32 i = 0; i < 10 && !found; ++i) {
                const i32 dx = static_cast<i32>(random_int(3)) - 1, dy = static_cast<i32>(random_int(3)) - 1;
                const BlockPos next{at.x + dx, at.y + dy, at.z + static_cast<i32>(random_int(3)) - 1};
                if (!weathers(next)) continue;
                const BlockState state = world_.block(next.x, next.y, next.z);
                if (const BlockState back = stage_back(state); back != state) set_block(next, back);
                level_event(kElectricSparks, next, -1);
                at = next;
                found = true;
            }
            if (!found) break;
        }
    }
}

// "for (Entity entity : level.getEntities(this, box, Entity::isAlive)) entity.thunderHit(level, this)": the box is three blocks
// about it, and to nine over it. (Who watches is left out: nothing hurts them.) Then "hitEntities.addAll(entities); if (cause !=
// null) CriteriaTriggers.CHANNELED_LIGHTNING.trigger(cause, entities)", of all of them as they were: a villager that is a witch
// by now is a villager.
void Game::bolt_hits(Bolt& bolt, double x, double y, double z) {
    const u32 slot = bolt.slot;
    const world::Aabb box{{x - kDamageRadius, y - kDamageRadius, z - kDamageRadius},
                          {x + kDamageRadius, y + 6.0 + kDamageRadius, z + kDamageRadius}};
    entities_in(box, bolt_near_);
    // (By handle: a hit may be the end of one, and make others - which it does not reach in this tick.)
    bolt_hits_.clear();
    for (const u32 row : bolt_near_)
        if (alive(row) && !(ents_.flags[row] & entity::flag::kGone)) bolt_hits_.push_back(ents_.handle(row));
    // Level.getEntities asks the parts of a dragon too, each for itself: they live whatever it does.
    struct Part {
        entity::Handle dragon;
        u32 part;
    };
    std::vector<Part> parts;  // (none but where a dragon is: no allocation)
    parts_in(box, [&](u32 row, u32 part) { parts.push_back({ents_.handle(row), part}); });
    const u32 whose = bolt.cause == 0 ? kNone : ents_.resolve(bolt.cause);
    const bool told = whose < players_.size() && Criteria::heard(*this, whose, trigger::kChanneledLightning);
    std::vector<Criteria::Victim> victims;
    if (UNLIKELY(told)) {
        for (const entity::Handle who : bolt_hits_) victims.push_back({ents_.type[ents_.resolve(who)]});
        victims.insert(victims.end(), parts.size(), {entity_type::kEnderDragon});
    }
    for (const entity::Handle who : bolt_hits_)
        if (const u32 row = ents_.resolve(who); row != kNone) struck_by_lightning(row, slot);
    for (const Part& p : parts)  // (EnderDragonPart has no thunderHit of its own; its fire is nobody's)
        if (const u32 row = ents_.resolve(p.dragon); row != kNone)
            hurt_part(row, p.part, entity::damage_of(dmg::kLightningBolt), 5.0f);
    for (const entity::Handle who : bolt_hits_)
        if (std::find(bolt.hit.begin(), bolt.hit.end(), who) == bolt.hit.end()) bolt.hit.push_back(who);
    if (UNLIKELY(told)) {
        for (usize i = 0; i < bolt_hits_.size(); ++i)  // (whoever is there still, as what it was)
            if (const u32 row = ents_.resolve(bolt_hits_[i]); row != kNone && ents_.type[row] == victims[i].type)
                victims[i].row = row;
        Criteria::channeled_lightning(*this, whose, victims);
    }
}

// ---------------------------------------------------------------------------- whom it hits

// "if (!lightningBoltUUID.equals(lastLightningBoltUUID)) {... lastLightningBoltUUID = lightningBoltUUID}": has this very bolt
// changed it already, and no other since?
bool Game::changed_before(u32 row, u32 bolt) {
    const u32 its = ents_.by_slot(bolt);
    if (its == kNone) return true;
    const entity::Handle who = ents_.handle(row);
    const Uuid by = ents_.uuid[its];
    for (Changed& c : changed_by_bolt_) {
        if (c.who != who) continue;
        if (c.by == by) return true;
        c.by = by;
        return false;
    }
    changed_by_bolt_.push_back({who, by});
    return false;
}

void Game::struck_by_lightning(u32 row, u32 bolt) {
    const u32 type = ents_.type[row], slot = ents_.slot[row];
    const entity::Handle who = ents_.handle(row);
    if (const auto fn = hooks_of(type).struck; UNLIKELY(fn != nullptr)) {
        if (fn(*this, row, bolt)) return;
        if ((row = ents_.resolve(who)) == kNone) return;
    }
    switch (type) {
        case entity_type::kArmorStand:  // ArmorStand.thunderHit, BlockAttachedEntity.thunderHit: nothing
        case entity_type::kPainting:
        case entity_type::kItemFrame:
        case entity_type::kGlowItemFrame:
        case entity_type::kLeashKnot: return;
        case entity_type::kCushion:  // Cushion.thunderHit: "kill(level, lightningBolt); dropItem(level, lightningBolt)"
            take_down(slot, ents_.by_slot(bolt));
            return;
        case entity_type::kTurtle:  // Turtle.thunderHit: "hurtServer(level, damageSources().lightningBolt(), Float.MAX_VALUE)"
            hurt(row, entity::damage_of(dmg::kLightningBolt), std::numeric_limits<float>::max());
            return;
        case entity_type::kMooshroom: {  // MushroomCow.thunderHit: of the other colour, once a bolt - and that is all
            if (changed_before(row, bolt)) return;
            const entity::Cold* c = ents_.cold(row);
            const u32 now = c && c->variant ? c->variant - 1u : u32{entity::kMooshroomRed};
            set_variant(row, now == entity::kMooshroomRed ? entity::kMooshroomBrown : entity::kMooshroomRed);
            if (!silent(row))  // "playSound(SoundEvents.MOOSHROOM_CONVERT, 2.0f, 1.0f)"
                play_sound(gen::sound::kEntityMooshroomConvert, gp::kEntity[type].sound_source, ents_.x[row], ents_.y[row],
                           ents_.z[row], 2.0f, 1.0f);
            return;
        }
        case entity_type::kPig:
            if (difficulty_ != Difficulty::kPeaceful && pig_struck(row)) return;
            break;
        default: break;
    }
    thunder_hit(row);
    // Creeper.thunderHit, behind that: it is charged, dead or alive.
    if (type == entity_type::kCreeper && (row = ents_.resolve(who)) != kNone)
        ents_.set_monster(row, entity::cold::kPowered, true, ed::creeper::kIsPowered);
}

// Entity.thunderHit: "setRemainingFireTicks(remainingFireTicks + 1); if (remainingFireTicks == 0) igniteForSeconds(8.0f)" - a
// tick of fire for whoever has none, for that is nought already; and a player's rest at -20 -, and the blow.
void Game::thunder_hit(u32 row) {
    const u32 slot = ents_.slot[row];
    const entity::Handle who = ents_.handle(row);
    const bool burns_on = slot < movers_.size() && (movers_[slot].kind != gp::kMoverNone || row < players_.size());
    // (What has no tick here has nobody to count its fire down: it is as its tag said again behind the blow, which is where
    // vanilla's next tick has it. What it dies of finds it alight: what it leaves is cooked.)
    const bool alight = !burns_on && living(row);
    i16 kept_fire = 0;
    if (alight) {
        entity::Cold& c = ents_.make_cold(row);
        kept_fire = c.fire;
        const i32 now = kept_fire + 1;
        c.fire = static_cast<i16>(now == 0 ? 160 : std::min<i32>(now, INT16_MAX));
    }
    if (burns_on) {
        i32& fire = movers_[slot].body.fire_ticks;
        fire = java_add(fire, 1);
        if (fire == 0) ignite(row, 8.0f);
        wake(slot);
    }
    hurt(row, entity::damage_of(dmg::kLightningBolt), 5.0f);  // (nobody's: the bolt is not named, nor whose it is)
    if (alight)
        if (const u32 now = ents_.resolve(who); now != kNone) ents_.make_cold(now).fire = kept_fire;
}

// Pig.thunderHit: "convertTo(EntityTypes.ZOMBIFIED_PIGLIN, ConversionParams.single(this, false, true), zp -> {
// zp.populateDefaultEquipmentSlots(getRandom(), level.getCurrentDifficultyAt(blockPosition())); zp.setPersistenceRequired(); })".
// False: none could be made, and the pig is hit as anything is.
bool Game::pig_struck(u32 row) {
    const entity::Cold* had = ents_.cold(row);
    const bool picks_up = had && (had->bits & entity::cold::kPickUpLoot);  // (preserveCanPickUpLoot - and what it wore is gone)
    const float special = special_multiplier({floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])});
    const u32 slot = convert_mob(row, entity_type::kZombifiedPiglin);
    if (slot == kNone) return false;
    populate_equipment(slot, mobs::kClassZombifiedPiglin, special);
    if (const u32 made = ents_.by_slot(slot); made != kNone)
        ents_.make_cold(made).bits |= static_cast<u16>(entity::cold::kPersistent | (picks_up ? entity::cold::kPickUpLoot : 0));
    return true;
}

// ---------------------------------------------------------------------------- where it strikes

// ServerChunkCache.tickChunks, of every chunk mobs may spawn in: one time in a hundred thousand a thunderstorm strikes there - be
// the rule spawn_mobs on or off. (The places of the table that no chunk is at are drawn for as well: a hit there is none, and the
// others are hit no more and no less for it.)
void Game::tick_thunder() {
    if (LIKELY(!thundering())) return;  // "raining && isThundering()": it thunders only as much as it rains
    const u64 places = spawn_area_.cells().size();
    for (; thunder_in_ < places; thunder_in_ += 1 + draws_before_hit(random_double(), kStrikesOneIn)) {
        const SpawnArea::Cell& cell = spawn_area_.cells()[thunder_in_];
        if (cell.players) thunder_in(cell.x, cell.z);
    }
    thunder_in_ -= places;
}

// ChunkMap.collectSpawningChunks: a chunk that ticks and has a player within 128 blocks of its middle who is no spectator;
// tickSpawningChunk: one that ticks its entities; and ServerLevel.tickThunder, which has been drawn: a column of it, whom or what
// that leads to - and only if rain falls there.
void Game::thunder_in(i32 cx, i32 cz) {
    const world::Chunk* c = world_.find(cx, cz);
    if (!c || !c->ticking || !c->sim_refs) return;
    bool near = false;
    for (u32 pi = 0; pi < players_.size() && !near; ++pi) {
        if (players_[pi].spectator() || (ents_.flags[pi] & entity::flag::kGone)) continue;
        const double dx = static_cast<double>(cx * 16 + 8) - ents_.x[pi], dz = static_cast<double>(cz * 16 + 8) - ents_.z[pi];
        near = dx * dx + dz * dz < kNearForSpawning * kNearForSpawning;
    }
    if (!near) return;
    const u32 column = random_column();
    const BlockPos pos = lightning_target(cx * 16 + static_cast<i32>(column & 15), cz * 16 + static_cast<i32>(column >> 4));
    if (!raining_at(pos)) return;
    // "isTrap": a skeleton horse waits there now and then (server/mobs/mob_horse.cpp), and that bolt is only seen
    // (setVisualOnly).
    const bool trap = skeleton_trap_at(pos, world::is(world_.block(pos.x, pos.y - 1, pos.z), world::tag::block::kLightningRods));
    strike_lightning(static_cast<double>(pos.x) + 0.5, static_cast<double>(pos.y), static_cast<double>(pos.z) + 0.5, kNone, trap);
}

// ServerLevel.findLightningTargetAround: over the nearest rod; else where one of those stands who live, are within three blocks
// of the column and see the sky (who watches is one of them); else on top of the column. (What vanilla does for a column with
// nothing in it - "center.getY() == getMinY() - 1" - never comes to pass: getHeight says getMinY() of such a one.)
BlockPos Game::lightning_target(i32 x, i32 z) {
    const world::Chunk* c = world_.find(x >> 4, z >> 4);
    const u32 top = c ? c->motion_blocking.get(static_cast<u32>(x & 15) | static_cast<u32>(z & 15) << 4) : 0;
    const BlockPos center{x, world_.min_y() + static_cast<i32>(top), z};  // getHeightmapPos(MOTION_BLOCKING, pos)
    if (BlockPos at; nearest_rod(center, at)) return {at.x, at.y + 1, at.z};
    // "AABB.encapsulatingFullBlocks(center, center.atY(getMaxY() + 1)).inflate(3.0)"
    const world::Aabb search{{x - 3.0, center.y - 3.0, z - 3.0}, {x + 4.0, world_.max_y() + 5.0, z + 4.0}};
    living_in(search, bolt_targets_);
    for (u32 pi = 0; pi < players_.size(); ++pi)
        if (players_[pi].spectator() && world::intersects(search, box_of(pi))) bolt_targets_.push_back(ents_.handle(pi));
    const auto stands = [&](u32 row) {
        return BlockPos{floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])};
    };
    std::erase_if(bolt_targets_, [&](entity::Handle who) {
        const u32 row = ents_.resolve(who);
        return row == kNone || !alive(row) || !sees_sky(stands(row));
    });
    if (bolt_targets_.empty()) return center;
    return stands(ents_.resolve(bolt_targets_[random_int(static_cast<u32>(bolt_targets_.size()))]));
}

// ServerLevel.findLightningRod: the rod nearest to `center` within 128 blocks of it that is the highest block of its column
// ("lightningRodPos.getY() == getHeight(WORLD_SURFACE, x, z) - 1", which none in a chunk that is not here is). A chunk that is
// gone leaves the list here.
bool Game::nearest_rod(BlockPos center, BlockPos& rod) {
    i64 best = i64{kRodRange} * kRodRange + 1;
    for (usize i = 0; i < rod_chunks_.size();) {
        const ChunkXz at = rod_chunks_[i];
        const world::Chunk* c = world_.find(at.x, at.z);
        if (!c) {
            rod_chunks_[i] = rod_chunks_.back();
            rod_chunks_.pop_back();
            continue;
        }
        ++i;
        const i64 x0 = i64{at.x} * 16, z0 = i64{at.z} * 16;
        const i64 dx = std::max({x0 - center.x, center.x - (x0 + 15), i64{0}}),
                  dz = std::max({z0 - center.z, center.z - (z0 + 15), i64{0}});
        if (dx * dx + dz * dz >= best) continue;
        for (u32 column = 0; column < 256; ++column) {
            const u32 top = c->world_surface.get(column);
            if (top == 0) continue;
            const BlockPos pos{at.x * 16 + static_cast<i32>(column & 15), world_.min_y() + static_cast<i32>(top) - 1,
                               at.z * 16 + static_cast<i32>(column >> 4)};
            const i64 ex = pos.x - center.x, ey = pos.y - center.y, ez = pos.z - center.z;
            const i64 away = ex * ex + ey * ey + ez * ez;
            if (away >= best || !is_rod(world_.block(pos.x, pos.y, pos.z))) continue;
            best = away;
            rod = pos;
        }
    }
    return best <= i64{kRodRange} * kRodRange;
}

// A rod was put into a chunk, or a chunk came with one.
void Game::note_rod(i32 cx, i32 cz) {
    if (std::none_of(rod_chunks_.begin(), rod_chunks_.end(), [&](const ChunkXz& c) { return c.x == cx && c.z == cz; }))
        rod_chunks_.push_back({cx, cz});
}

}  // namespace server
