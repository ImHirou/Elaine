// SPDX-License-Identifier: GPL-3.0-or-later
// A mob's Brain, the game's side of it (docs/conventions/mob-ai.md, "The Brain"): a brain made and ended with
// its mind, its turn in the mob's tick, what its sensors find, what a memory of an entity or of a place is now,
// what an operator is told of it, and what of it is kept in the mob's tag.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Brain.Provider.makeBrain, Brain.tick (ai/brain.hpp), Brain.pack / MemoryMap (the tag `Brain`),
//   Sensor.tick, NearestLivingEntitySensor, PlayerSensor, HurtBySensor, TemptingSensor, AdultSensor,
//   Sensor.isEntityTargetable / isEntityAttackable, NearestVisibleLivingEntities,
//   EntityTracker, BlockPosTracker, WalkTarget, Mob.getTargetFromBrain,
//   DebugBrainDump.takeBrainDump, DebugEntityNameGenerator (the debug value `brains`)
// The behaviours are server/mobs/behaviors_*.cpp, and a mob class's own - with its updateActivity - its mob's file.
//
// What is NOT here:
//   * a List of UUIDs as such: it is kept as the entities they are of (ai::HandleList);
//   * a description of a DamageSource nothing alive is behind: vanilla's is Object.toString - an address.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "server/mobs/behaviors.hpp"

#include "base/java_number.hpp"
#include "nbt/nbt.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/villager.hpp"
#include "server/save/tag_values.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace dmg = proto::gen::damage;

namespace {

constexpr u32 kNoRow = entity::kNone;

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }

// Where a brain of each class keeps what, behind its record: made once from the generated rows and the size of
// each kind's state (kBehaviorOps).
struct Layouts {
    static constexpr usize kBrains = std::size(mobs::kBrains);
    ai::BrainDef def[kBrains];
    u16 row_state[std::size(mobs::kBehaviorRows)];
    Layouts() {
        for (usize i = 0; i < kBrains; ++i) {
            const mobs::Brain& b = mobs::kBrains[i];
            ai::BrainDef& d = def[i];
            d.type = &b;
            d.rows = {mobs::kBehaviorRows + b.rows, b.row_count};
            d.sensors = {mobs::kSensorRows + b.sensors, b.sensor_count};
            d.activities = {mobs::kActivityRows + b.activities, b.activity_count};
            d.conditions = mobs::kConditions;
            d.memory_lists = mobs::kMemoryLists;
            usize at = (sizeof(ai::Brain) + 7u) & ~usize{7};
            d.sensors_at = static_cast<u16>(at);
            at = (at + b.sensor_count * sizeof(i16) + 7u) & ~usize{7};
            d.memories_at = static_cast<u16>(at);
            at += b.memory_count * sizeof(ai::Memory);
            d.row_state = row_state + b.rows;
            for (u32 r = 0; r < b.row_count; ++r) {
                const mobs::BehaviorRow& row = d.rows[r];
                row_state[b.rows + r] = static_cast<u16>(at);
                usize size = kBehaviorOps[row.kind].state_size;
                if (row.shape == mobs::kShapeBehavior) size += sizeof(ai::RunState);
                if (row.shape == mobs::kShapeNothing) size = sizeof(ai::RunState);
                if (ai::has_order(row.shape)) size = row.child_count;
                at += (size + 7u) & ~usize{7};
            }
            if (b.row_count > 256 || at > 0x7FFF) std::abort();  // (a bit a row; a mind's size is sixteen bits)
            d.size = static_cast<u16>(at);
        }
    }
};
const Layouts& layouts() {
    static const Layouts made;
    return made;
}

// The fields of the behaviour object a row is (BehaviorOps::state_size).
ALWAYS_INLINE void* state_of(ai::Brain& b, const ai::BrainDef& d, u32 row) {
    return ai::row_state(b, d, row) + (d.rows[row].shape == mobs::kShapeBehavior ? sizeof(ai::RunState) : 0);
}

// A brain that is gone, or is about to be made anew, gives back what it has on the heap: its memories' lists, and what a
// behaviour keeps there.
void give_back(ai::Brain& b, const ai::BrainDef& d) {
    for (u32 r = 0; r < d.rows.size(); ++r)
        if (const auto end = kBehaviorOps[d.rows[r].kind].end) end(state_of(b, d, r));
    ai::free_lists(b, d);
}

// Whose behaviours a brain's rows are: the functions of each row's kind, over its state. (A behaviour may have
// ended its mob - a blow that thorns answered - and then nothing more of this tick is asked.)
struct BrainHost {
    Game::MobTick& t;
    ai::Brain& b;
    const ai::BrainDef& d;
    ALWAYS_INLINE const mobs::BehaviorRow& row(u32 r) const { return d.rows[r]; }
    ALWAYS_INLINE void* state(u32 r) const { return state_of(b, d, r); }
    ALWAYS_INLINE bool gone() const { return UNLIKELY(t.row == kNoRow); }
    bool pre(u32 r) {
        if (gone()) return false;
        if (row(r).pre == mobs::kPreMayMove) return !Behaviors::refuses_to_move(t);  // "Predicate.not(Camel::refuseToMove)"
        switch (row(r).pre) {
            case mobs::kPreOnGround: return t.self.on_ground;
            case mobs::kPreInWater: return t.self.in_water;
            case mobs::kPreCanMove: return Behaviors::can_move(t);
            default: break;
        }
        if (UNLIKELY(row(r).pre >= mobs::kFirstNamedPre)) return named_pre(t, row(r).pre);
        const bool baby = Behaviors::is_baby(t.g, t.row);
        return row(r).pre == mobs::kPreBaby ? baby : !baby;
    }
    bool trigger(u32 r) {
        const auto fn = kBehaviorOps[row(r).kind].can_start;
        return !gone() && fn && fn(t, row(r), state(r));
    }
    bool can_start(u32 r) {
        if (gone()) return false;
        const auto fn = kBehaviorOps[row(r).kind].can_start;
        return !fn || fn(t, row(r), state(r));
    }
    void start(u32 r) {
        if (const auto fn = kBehaviorOps[row(r).kind].start; fn && !gone()) fn(t, row(r), state(r));
    }
    bool can_still_use(u32 r) {
        const auto fn = kBehaviorOps[row(r).kind].can_still_use;
        return !gone() && fn && fn(t, row(r), state(r));
    }
    void tick(u32 r) {
        if (const auto fn = kBehaviorOps[row(r).kind].tick; fn && !gone()) fn(t, row(r), state(r));
    }
    void stop(u32 r) {
        if (const auto fn = kBehaviorOps[row(r).kind].stop; fn && !gone()) fn(t, row(r), state(r));
    }
    void sense(u32 i) {
        if (!gone()) Behaviors::sense(t, d.sensors[i].kind);
    }
    u32 next_int(u32 bound) { return t.next_int(bound); }
    float next_float() { return t.next_float(); }
    i64 time() const { return t.env.game_time; }
};

}  // namespace

const ai::BrainDef& brain_def(u32 brain) { return layouts().def[brain]; }
// The room a mind of the type needs for its Brain: for whichever of those its class makes.
u32 brain_room(u32 brain) {
    u32 room = 0;
    for (u32 i = 0; i < mobs::kBrains[brain].of_class; ++i) room = std::max<u32>(room, brain_def(brain + i).size);
    return room;
}

// ---------------------------------------------------------------------------- a brain is made, and ended

// LivingEntity's constructor, of a class that makes a Brain ("this.brain = makeBrain(Brain.Packed.EMPTY)":
// Brain.Provider.makeBrain): behind its mind, before anything its other classes' constructors do.
void Game::make_brain(ai::Mind& m) {
    const mobs::Mob& type = mobs::kMobs[mobs::kMobOf[m.type]];
    if (type.brain == mobs::kNoBrain) return;
    m.bits |= ai::kHasBrain;
    struct {
        Game& g;
        u32 next_int(u32 bound) { return g.random_int(bound); }
    } draws{*this};
    ai::Brain& b = *brain_of(m);
    const ai::BrainDef& d = brain_def(type.brain);
    ai::brain_init(b, d, type.brain, draws);
    ai::begin_schedule(b, d, static_cast<i64>(time_), [&] {
        return scheduled_activity(d.type->schedule, {0, 0, 0});
    });  // (where it stands before it stands anywhere)
}

// A brain as its class makes it (Brain.Provider.makeBrain), with what was kept of the one before it, or in a tag
// ("brain.setMemoryInternal(type, value, ttl)"; of a type the brain has not, nothing) - and at what its schedule has for it.
void Game::remake_brain(ai::Mind& mind, u32 brain, std::span<const SavedMemory> kept, BlockPos at) {
    ai::Brain& b = *brain_of(mind);
    const ai::BrainDef& d = brain_def(brain);
    struct {
        Game& g;
        u32 next_int(u32 bound) { return g.random_int(bound); }
    } draws{*this};
    ai::brain_init(b, d, static_cast<u16>(brain), draws);
    for (const SavedMemory& s : kept) {
        if (mobs::kMemoryValue[s.memory] == mobs::kValuePlaces) {
            ai::set_places(b, d, s.memory, s.places, s.ttl);
            continue;
        }
        ai::Memory* m = ai::set_memory(b, d, s.memory, s.ttl);
        if (!m) continue;
        switch (mobs::kMemoryValue[s.memory]) {
            case mobs::kValueFlag: m->v.flag = s.value != 0; break;
            case mobs::kValueNumber: m->v.number = static_cast<i32>(s.value); break;
            case mobs::kValueUnit: break;  // (it is there: that is all of it)
            case mobs::kValueGlobal: m->v.global = s.places[0]; break;
            case mobs::kValuePos: m->v.pos = {s.places[0].pos[0], s.places[0].pos[1], s.places[0].pos[2]}; break;
            case mobs::kValueUuid: m->v.named = {0, s.id.hi, s.id.lo}; break;
            default: m->v.time = s.value;
        }
    }
    ai::begin_schedule(b, d, static_cast<i64>(time_), [&] { return scheduled_activity(d.type->schedule, at); });
    if (ai::has_memory(b, d, mobs::kMemoryJobSite)) ++jobs_given_;  // (PoiCompetitorScan: villager_places.cpp)
}

// "getBrain().stopAll(level, this); brain.clearMemories()", of a class that thinks with one for a part of its life.
void Game::still_brain(MobTick& t) {
    BrainHost host{t, *t.brain, *t.def};
    ai::brain_stop_all(*t.brain, *t.def, host);
    if (LIKELY(t.row != kNone)) ai::clear_memories(*t.brain, *t.def);
}

void Game::end_brain(ai::Mind& m) {
    if (ai::Brain* b = brain_of(m)) give_back(*b, brain_def(b->def));
}

// ---------------------------------------------------------------------------- its turn

// <Class>.customServerAiStep: "getBrain().tick(level, this)", then what its class does about its activities
// (updateActivity) and the rest of its step - which is its mob's file.
void Game::brain_tick(MobTick& t) {
    BrainHost host{t, *t.brain, *t.def};
    t.brain->ticking = true;
    ai::brain_tick(*t.brain, *t.def, host);
    if (UNLIKELY(t.row == kNone)) return;
    t.brain->ticking = false;
    if (UNLIKELY(t.brain->next != mobs::kNoBrain)) renew_brain(t, t.brain->next);
    if (t.type.classes & mobs::kClassArmadillo)
        armadillo_step(t);
    else if (t.type.classes & mobs::kClassZoglin)
        zoglin_step(t);
    else if (t.type.classes & mobs::kClassCamel)
        camel_step(t);
    else if (t.type.classes & mobs::kClassHoglin)
        hoglin_step(t);
    else if (t.type.classes & mobs::kClassSniffer)
        sniffer_step(t);
    else if (t.type.classes & mobs::kClassGoat)
        goat_step(t);
    else if (t.type.classes & mobs::kClassFrog)
        frog_step(t);
    else if (t.type.classes & mobs::kClassCreaking)
        creaking_step(t);
}

// Villager.refreshBrain, of any class that makes more than one Brain (gen_brains `variant_of`: mobs::kBrain*): "oldBrain
// .stopAll(level, this); this.brain = makeBrain(oldBrain.pack())" - every behaviour stops, and the brain is one made anew that
// remembers what a tag would keep. The same brain again is one made anew too. In the middle of its own tick - a behaviour that
// gives it a trade - it waits until that is over. (Vanilla's goes on with the old brain's list for the rest of that tick, whose
// behaviours then ask the new brain's memories.)
// Whoever has the mob's MobTick in hand - a `step` hook - changes it by that: the rows and the slots of its memories are the new
// brain's from there on, and `t.def` says so.
void Game::change_brain(MobTick& t, u32 brain) {
    if (t.brain->ticking)
        t.brain->next = static_cast<u8>(brain);
    else
        renew_brain(t, brain);
}
void Game::change_brain(u32 row, u32 brain) {
    const u32 slot = ents_.slot[row];
    ai::Mind* mind = mind_of(slot);
    if (!mind || !brain_of(*mind)) return;
    if (growing_up_) return void(brain_of(*mind)->next = static_cast<u8>(brain));  // (as the tick that is due ends: brain_tick)
    MobTick t = tick_of(slot, row, *mind, kind_of(slot, row));
    change_brain(t, brain);
}
void Game::renew_brain(MobTick& t, u32 brain) {
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    BrainHost host{t, b, d};
    ai::brain_stop_all(b, d, host);
    if (UNLIKELY(t.row == kNone)) return;
    std::vector<SavedMemory> kept;  // Brain.pack
    for (const unsigned char memory : mobs::kSavedMemories) {
        const ai::Memory* m = ai::memory_of(b, d, memory);
        if (!m) continue;
        SavedMemory s{memory, 0, m->ttl, {}, {}};
        switch (mobs::kMemoryValue[memory]) {
            case mobs::kValueFlag: s.value = m->v.flag; break;
            case mobs::kValueNumber: s.value = m->v.number; break;
            case mobs::kValueUnit: break;
            case mobs::kValueGlobal: s.places.push_back(m->v.global); break;
            case mobs::kValuePos: s.places.push_back({{m->v.pos.x, m->v.pos.y, m->v.pos.z}, 0}); break;
            case mobs::kValueUuid: s.id = m->v.named.id(); break;
            case mobs::kValuePlaces: s.places.assign(m->v.places.items, m->v.places.items + m->v.places.count); break;
            default: s.value = m->v.time;
        }
        kept.push_back(std::move(s));
    }
    give_back(b, d);
    remake_brain(t.mind, brain, kept, block_position(t.self));
    t.def = &brain_def(brain);
}

// EnvironmentAttributeSystem.getValue of what a brain's schedule is (gen::mobs::kSchedule*), whose timeline runs in every
// dimension (#universal) and by the overworld's clock (ai::activity_at).
u32 Game::scheduled_activity(u32 schedule, BlockPos at) const {
    if (UNLIKELY(places_ != nullptr) && schedule != mobs::kScheduleNone)
        return static_cast<u32>(says(schedule == mobs::kScheduleBabyVillager ? of_place::kGameplayBabyVillagerActivity
                                                                             : of_place::kGameplayVillagerActivity,
                                     at));
    std::span<const mobs::ScheduleFrame> frames;
    if (schedule == mobs::kScheduleVillager) frames = mobs::kScheduleVillagerActivityFrames;
    if (schedule == mobs::kScheduleBabyVillager) frames = mobs::kScheduleBabyVillagerActivityFrames;
    return ai::activity_at(frames, clocks_[reg::world_clock::kOverworld].total_ticks);
}

// Mob.getTargetFromBrain: "getBrain().getMemory(MemoryModuleType.ATTACK_TARGET).orElse(null)" - a handle, 0 for none.
u64 Game::brain_target(const ai::Mind& mind) const {
    const ai::Brain* b = brain_of(mind);
    const ai::Memory* m = b ? ai::memory_of(*b, brain_def(b->def), mobs::kMemoryAttackTarget) : nullptr;
    return m ? m->v.entity : 0;
}

// PathfinderMob.isPanicking, of a brain: "brain.hasMemoryValue(MemoryModuleType.IS_PANICKING)".
bool Game::brain_panicking(const ai::Mind& mind) const {
    const ai::Brain* b = brain_of(mind);
    return b && ai::has_memory(*b, brain_def(b->def), mobs::kMemoryIsPanicking);
}

// getAmbientSound, of the classes that say by their brain: a zoglin that is after somebody is angry; an armadillo
// that hides is not heard; a hoglin's is that of what it is at (HoglinAi.getSoundForCurrentActivity); a sniffer that digs or
// searches is not heard either ("Set.of(State.DIGGING, State.SEARCHING).contains(getState()) ? null : SNIFFER_IDLE"); and a
// goat that screams, which it does or does not from birth. A creaking that is after somebody is not heard ("isActive() ? null").
u32 Game::brain_ambient_sound(u32 row, const ai::Mind& mind, u32 sound) const {
    const mobs::ClassMask classes = mobs::kMobs[mobs::kMobOf[mind.type]].classes;
    if (classes & mobs::kClassZoglin) return brain_target(mind) != 0 ? u32{gen::sound::kEntityZoglinAngry} : sound;
    if (classes & mobs::kClassArmadillo) return ents_.state(row) != 0 ? u32{mobs::kNoSound} : sound;
    if (classes & mobs::kClassHoglin) return hoglin_sound(row, mind);
    if (classes & mobs::kClassSniffer) {
        const u8 state = ents_.state(row);
        return state == entity::sniffer::kDigging || state == entity::sniffer::kSearching ? u32{mobs::kNoSound} : sound;
    }
    if (classes & mobs::kClassGoat) return screams(row) ? u32{gen::sound::kEntityGoatScreamingAmbient} : sound;
    if (classes & mobs::kClassCreaking) return ents_.creaking(row, entity::creaking::kActive) ? u32{mobs::kNoSound} : sound;
    return sound;
}

// Mob.tickHeadTurn at the tail of LivingEntity.tick, of a class that has a say in it - and what its own tick does
// behind that. True: its body's rotation is done (ai::body_rotation is not asked).
bool Game::turn_body(u32 row, ai::Mind& mind, ai::Self& self) {
    if (mobs::kMobs[mobs::kMobOf[mind.type]].classes & mobs::kClassArmadillo) return armadillo_tail(row, mind, self);
    if (mobs::kMobs[mobs::kMobOf[mind.type]].classes & mobs::kClassCamel) return camel_tail(row, mind, self);
    if (creaking_frozen(row)) return true;  // Creaking.CreakingBodyRotationControl.clientTick: nothing while it may not move
    return false;
}

// ---------------------------------------------------------------------------- a place, an entity

// LivingEntity.isBaby, of whatever has a way to be one: an AgeableMob below its age of nought, a zombie or a
// zoglin whose DATA_BABY_ID says so.
bool Behaviors::is_baby(const Game& g, u32 row) {
    const entity::Cold* c = g.ents_.cold(row);
    return c && g.is_small(row, *c);
}

// The Brain of another mob - a partner's - if it has one.
bool Behaviors::brain_at(Game& g, u32 row, ai::Brain*& brain, const ai::BrainDef*& def) {
    ai::Mind* mind = g.mind_of(g.ents_.slot[row]);
    brain = mind ? brain_of(*mind) : nullptr;
    if (!brain) return false;
    def = &brain_def(brain->def);
    return true;
}

// "new BlockPosTracker(blockPos)": the block, and the middle of it.
ai::Tracker Behaviors::block_tracker(BlockPos pos) {
    ai::Tracker tr{};
    tr.block[0] = pos.x, tr.block[1] = pos.y, tr.block[2] = pos.z;
    tr.pos[0] = static_cast<double>(pos.x) + 0.5, tr.pos[1] = static_cast<double>(pos.y) + 0.5;
    tr.pos[2] = static_cast<double>(pos.z) + 0.5;
    return tr;
}
// "new BlockPosTracker(vec)": the place, and the block it is in.
ai::Tracker Behaviors::place_tracker(const double pos[3]) {
    ai::Tracker tr{};
    tr.block[0] = floor_i(pos[0]), tr.block[1] = floor_i(pos[1]), tr.block[2] = floor_i(pos[2]);
    tr.pos[0] = pos[0], tr.pos[1] = pos[1], tr.pos[2] = pos[2];
    return tr;
}
// "new EntityTracker(entity, trackEyeHeight, targetEyeHeight)"
ai::Tracker Behaviors::entity_tracker(Game& g, u32 row, bool track_eye, bool target_eye) {
    ai::Tracker tr{};
    tr.entity = g.ents_.handle(row);
    tr.track_eye = track_eye, tr.target_eye = target_eye;
    refresh(g, tr);
    return tr;
}
// Where a tracker's entity is now. Its row; kNone: it is gone, and the tracker is where it last was.
u32 Behaviors::refresh(Game& g, ai::Tracker& tr) {
    const u32 row = g.ents_.resolve(tr.entity);
    if (row == kNoRow) return kNoRow;
    tr.pos[0] = g.ents_.x[row], tr.pos[1] = g.ents_.y[row], tr.pos[2] = g.ents_.z[row];
    tr.eye = g.size_of(row).eyes;
    return row;
}
// PositionTracker.currentPosition
void Behaviors::current_position(Game& g, ai::Tracker& tr, double out[3]) {
    if (tr.entity != 0) refresh(g, tr);
    out[0] = tr.pos[0], out[1] = tr.pos[1], out[2] = tr.pos[2];
    // "trackEyeHeight ? entity.position().add(0.0, (double) entity.getEyeHeight(), 0.0) : entity.position()"
    if (tr.entity != 0 && tr.track_eye) out[1] = out[1] + static_cast<double>(tr.eye);
}
// PositionTracker.currentBlockPosition
BlockPos Behaviors::current_block(Game& g, ai::Tracker& tr) {
    if (tr.entity == 0) return {tr.block[0], tr.block[1], tr.block[2]};
    refresh(g, tr);
    // "targetEyeHeight ? BlockPos.containing(entity.getEyePosition()) : entity.blockPosition()"
    const double y = tr.target_eye ? tr.pos[1] + static_cast<double>(tr.eye) : tr.pos[1];
    return {floor_i(tr.pos[0]), floor_i(y), floor_i(tr.pos[2])};
}
// PositionTracker.isVisibleBy(body): a place always; an entity that lives, while it is alive and one of those
// the mob sees.
bool Behaviors::visible_by(T& t, ai::Tracker& tr) {
    if (tr.entity == 0) return true;
    const u32 row = t.g.ents_.resolve(tr.entity);
    if (row == kNoRow) return false;
    if (!t.g.living(row)) return true;
    if (!(t.g.health(row) > 0.0f)) return false;
    return visible_contains(t, row);
}

void Behaviors::set_look_target(T& t, const ai::Tracker& tracker) {
    if (ai::Memory* m = ai::set_memory(*t.brain, *t.def, mobs::kMemoryLookTarget)) m->v.tracker = tracker;
}
// "new WalkTarget(tracker, speedModifier, closeEnoughDist)"
void Behaviors::set_walk_target(T& t, const ai::Tracker& tracker, float speed, i32 close_enough) {
    if (ai::Memory* m = ai::set_memory(*t.brain, *t.def, mobs::kMemoryWalkTarget)) m->v.walk = {tracker, speed, close_enough};
}

// Sensor.isEntityTargetable(level, body, entity): TARGET_CONDITIONS - of what is no fight, within the range the
// sensor that last looked left there (any mob's: Game::sense), in sight - and of the one it is after, seen
// through whatever hides it (TARGET_CONDITIONS_IGNORE_INVISIBILITY_TESTING).
bool Behaviors::targetable(T& t, u32 target) {
    Game::Targeting how;
    how.range = t.g.sensor_range_;
    const ai::Memory* after = ai::memory_of(*t.brain, *t.def, mobs::kMemoryAttackTarget);
    how.test_invisible = !(after && after->v.entity == t.g.ents_.handle(target));
    return t.g.can_target(t, target, how);
}
// Sensor.isEntityAttackable: the same, of a fight (ATTACK_TARGET_CONDITIONS).
// `line_of_sight` false: Sensor.isEntityAttackableIgnoringLineOfSight.
bool Behaviors::attackable(T& t, u32 target, bool line_of_sight) {
    Game::Targeting how;
    how.line_of_sight = line_of_sight;
    how.range = t.g.sensor_range_;
    how.combat = true;
    const ai::Memory* after = ai::memory_of(*t.brain, *t.def, mobs::kMemoryAttackTarget);
    how.test_invisible = !(after && after->v.entity == t.g.ents_.handle(target));
    return t.g.can_target(t, target, how);
}
// NearestVisibleLivingEntities.lineOfSightTest: asked once of each of its entities for as long as the list is
// the memory's ("cache.computeIfAbsent(otherEntity, targetTest)") - one that hid since is seen until the sensor
// looks again.
bool Behaviors::visible_at(T& t, ai::EntityList& list, u32 i, u32 row) {
    if (list.seen[i] == 0) list.seen[i] = targetable(t, row) ? 1 : 2;
    return list.seen[i] == 1;
}
// NearestVisibleLivingEntities.contains(entity)
bool Behaviors::visible_contains(T& t, u32 target) {
    ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestVisibleLivingEntities);
    if (!m) return false;
    ai::EntityList& list = m->v.list;
    const u64 handle = t.g.ents_.handle(target);
    for (u32 i = 0; i < list.count; ++i)
        if (list.items[i] == handle) return visible_at(t, list, i, target);
    return false;
}

// ---------------------------------------------------------------------------- the sensors

// Sensor.tick, of a sensor whose turn it is: "updateTargetingConditionRanges(body); doTick(level, body)". The
// six TargetingConditions every sensor's questions are asked with are Sensor's own - one set for every mob in
// the game - and each sensor that looks sets their range to its own mob's FOLLOW_RANGE: what a mob is asked with
// later (Sensor.isEntityTargetable, from a behaviour) is the range of whichever mob's sensor looked last
// (Game::sensor_range_).
void Behaviors::sense(T& t, u32 kind) {
    t.g.sensor_range_ = t.g.ents_.attrs.value(t.slot, attr::kFollowRange);
    switch (kind) {
        case mobs::kSensorNearestLivingEntities: return sense_living(t);
        case mobs::kSensorNearestPlayers: return sense_players(t);
        case mobs::kSensorHurtBy: return sense_hurt_by(t);
        case mobs::kSensorFoodTemptations: return sense_tempting(t);
        case mobs::kSensorNearestAdult: return sense_adult(t);
        case mobs::kSensorArmadilloScareDetected: return sense_armadillo_scare(t);
        case mobs::kSensorHoglinSpecificSensor: return sense_hoglins(t);
        case mobs::kSensorNearestItems: return sense_items(t);  // (behaviors_shared.cpp)
        case mobs::kSensorFrogAttackables: return sense_frog_attackables(t);
        case mobs::kSensorFrogTemptations: return sense_tempting(t);  // (#frog_food: what its Animal says is its food)
        case mobs::kSensorIsInWater: return sense_in_water(t);
        default: break;
    }
    static constexpr void (*kNamed[])(T&) = {
#define MOBS_SENSOR(id) kSensorFn##id,
        MOBS_SENSORS(MOBS_SENSOR)
#undef MOBS_SENSOR
            nullptr};
    DCHECK(kind >= mobs::kFirstNamedSensor);
    kNamed[kind - mobs::kFirstNamedSensor](t);
}

// What families enter by name (behaviors.hpp), by its number.
bool named_pre(Game::MobTick& t, u32 pre) {
    static constexpr bool (*kNamed[])(Game::MobTick&) = {
#define MOBS_PRE(word) kPreFn##word,
        MOBS_PREDICATES(MOBS_PRE)
#undef MOBS_PRE
            nullptr};
    return kNamed[pre - mobs::kFirstNamedPre](t);
}
u32 named_finder(Game::MobTick& t, i32 finder) {
    static constexpr u32 (*kNamed[])(Game::MobTick&) = {
#define MOBS_FINDER(word) kFinderFn##word,
        MOBS_FINDERS(MOBS_FINDER)
#undef MOBS_FINDER
            nullptr};
    return kNamed[finder - mobs::kFirstNamedFinder](t);
}
bool named_stop(Game::MobTick& t, i32 stop, u32 target) {
    static constexpr bool (*kNamed[])(Game::MobTick&, u32) = {
#define MOBS_STOP(word) kStopFn##word,
        MOBS_STOPS(MOBS_STOP)
#undef MOBS_STOP
            nullptr};
    return kNamed[stop - mobs::kFirstNamedStop](t, target);
}
bool named_forget(Game::MobTick& t, i32 forget) {
    static constexpr bool (*kNamed[])(Game::MobTick&) = {
#define MOBS_FORGET(word) kForgetFn##word,
        MOBS_FORGETS(MOBS_FORGET)
#undef MOBS_FORGET
            nullptr};
    return kNamed[forget - mobs::kFirstNamedForget](t);
}
bool named_look(const Game& g, i32 look, u32 who) {
    static constexpr bool (*kNamed[])(const Game&, u32) = {
#define MOBS_LOOK(word) kLookFn##word,
        MOBS_LOOKS(MOBS_LOOK)
#undef MOBS_LOOK
            nullptr};
    return kNamed[look - mobs::kFirstNamedLook](g, who);
}

// NearestLivingEntitySensor.doTick: whatever lives - but itself - and touches its box made wider all round by
// its FOLLOW_RANGE, the nearest first ("livingEntities.sort(Comparator.comparingDouble(body::distanceToSqr))": a
// sort that keeps two as near in the order they were found in) - as the list of them, and as the list of those
// of them it sees (NearestVisibleLivingEntities: asked when a behaviour asks, Behaviors::visible_at).
void Behaviors::sense_living(T& t) {
    Game& g = t.g;
    const double range = g.ents_.attrs.value(t.slot, attr::kFollowRange);
    world::Aabb box = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
    for (u32 k = 0; k < 3; ++k) box.min[k] -= range, box.max[k] += range;
    std::vector<Game::Sensed>& found = g.sensed_;
    found.clear();
    const u32 np = static_cast<u32>(g.players_.size());
    const auto look = [&](u32 slot) {
        const u32 row = g.ents_.by_slot(slot);
        // "mob != body && mob.isAlive()"
        if (row == kNoRow || row == t.row || !g.living(row) || !(g.health(row) > 0.0f)) return;
        if (row < np && (g.ents_.flags[row] & entity::flag::kGone)) return;
        if (!world::intersects(box, g.box_of(row)) || !g.in_search(row, box)) return;
        const double dx = t.self.x - g.ents_.x[row], dy = t.self.y - g.ents_.y[row], dz = t.self.z - g.ents_.z[row];
        found.push_back({dx * dx + dy * dy + dz * dz, row});
    };
    const double reach = static_cast<double>(std::max(g.push_half_width_, g.still_half_width_));
    const i32 x0 = g.push_cell_of(box.min[0] - reach), z0 = g.push_cell_of(box.min[2] - reach);
    const i32 x1 = g.push_cell_of(box.max[0] + reach), z1 = g.push_cell_of(box.max[2] + reach);
    g.push_grid_.for_each(x0, z0, x1, z1, look);
    g.still_grid_.for_each(x0, z0, x1, z1, look);
    std::stable_sort(found.begin(), found.end(),
                     [](const Game::Sensed& a, const Game::Sensed& b) { return a.distance < b.distance; });
    const u32 n = static_cast<u32>(found.size());
    for (const u32 memory : {u32{mobs::kMemoryNearestLivingEntities}, u32{mobs::kMemoryNearestVisibleLivingEntities}}) {
        ai::EntityList* list = ai::list_memory(*t.brain, *t.def, memory, n);
        if (!list) continue;
        for (u32 i = 0; i < n; ++i) list->items[i] = g.ents_.handle(found[i].row);
        list->count = n;
        // (NearestVisibleLivingEntities is no Collection: with nobody in it, it is a value all the same.)
        ai::commit_list(*t.brain, *t.def, memory, memory == mobs::kMemoryNearestVisibleLivingEntities);
    }
}

// PlayerSensor.doTick: the players that are no spectators and nearer than its FOLLOW_RANGE (getFollowDistance),
// the nearest first; of those the one it sees first, and the ones of those it may attack.
void Behaviors::sense_players(T& t) {
    Game& g = t.g;
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    const double follow = g.ents_.attrs.value(t.slot, attr::kFollowRange);
    std::vector<Game::Sensed>& found = g.sensed_;
    found.clear();
    const auto look = [&](u32 pi) {
        if (g.players_[pi].spectator() || (g.ents_.flags[pi] & entity::flag::kGone)) return;
        const double dx = t.self.x - g.ents_.x[pi], dy = t.self.y - g.ents_.y[pi], dz = t.self.z - g.ents_.z[pi];
        const double distance = dx * dx + dy * dy + dz * dz;
        if (distance < follow * follow) found.push_back({distance, pi});  // "body.closerThan(player, getFollowDistance(body))"
    };
    // (Within 32 blocks, whoever is near enough is among the players near the mob's chunk.)
    if (follow <= 32.0) {
        for (const u32 pi : g.players_near(chunk_of(t.self.x), chunk_of(t.self.z)).players) look(pi);
    } else {
        const u32 np = static_cast<u32>(g.players_.size());
        for (u32 pi = 0; pi < np; ++pi) look(pi);
    }
    std::stable_sort(found.begin(), found.end(),
                     [](const Game::Sensed& one, const Game::Sensed& other) { return one.distance < other.distance; });
    const u32 n = static_cast<u32>(found.size());
    if (ai::EntityList* list = ai::list_memory(b, d, mobs::kMemoryNearestPlayers, n)) {
        for (u32 i = 0; i < n; ++i) list->items[i] = g.ents_.handle(found[i].row);
        list->count = n;
        ai::commit_list(b, d, mobs::kMemoryNearestPlayers);
    }
    // "visiblePlayers = players.stream().filter(p -> isEntityTargetable(level, body, p))" - and of them,
    // "visibleAttackablePlayers = ...filter(p -> isEntityAttackable(level, body, p))".
    u32 seen = kNoRow, to_attack = kNoRow, attackable_count = 0;
    ai::EntityList* attack = ai::list_memory(b, d, mobs::kMemoryNearestVisibleAttackablePlayers, n);
    for (u32 i = 0; i < n; ++i) {
        const u32 pi = found[i].row;
        if (!targetable(t, pi)) continue;
        if (seen == kNoRow) seen = pi;
        if (!attackable(t, pi)) continue;
        if (to_attack == kNoRow) to_attack = pi;
        if (attack) attack->items[attackable_count] = g.ents_.handle(pi);
        ++attackable_count;
    }
    if (seen != kNoRow)
        ai::set_entity(b, d, mobs::kMemoryNearestVisiblePlayer, g.ents_.handle(seen));
    else
        ai::erase_memory(b, d, mobs::kMemoryNearestVisiblePlayer);
    if (attack) {
        attack->count = attackable_count;
        ai::commit_list(b, d, mobs::kMemoryNearestVisibleAttackablePlayers);
    }
    if (to_attack != kNoRow)
        ai::set_entity(b, d, mobs::kMemoryNearestVisibleAttackablePlayer, g.ents_.handle(to_attack));
    else
        ai::erase_memory(b, d, mobs::kMemoryNearestVisibleAttackablePlayer);
}

// HurtBySensor.doTick: what hurt it within the last forty ticks (LivingEntity.getLastDamageSource), and - of a
// hurt by something alive - who; whom it remembers for as long as that one lives.
void Behaviors::sense_hurt_by(T& t) {
    Game& g = t.g;
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    const entity::Vitals& v = g.movers_[t.slot].vitals;
    if (v.has_last_damage && g.time_ - v.last_damage_stamp <= 40) {
        if (ai::Memory* m = ai::set_memory(b, d, mobs::kMemoryHurtBy))
            m->v.hurt = {v.last_damage_by, static_cast<u16>(v.last_damage_type)};
        if (const u32 by = g.ents_.resolve(v.last_damage_by); by != kNoRow && g.living(by))
            ai::set_remembered(b, d, mobs::kMemoryHurtByEntity, remember(g, by));  // (a villager walks away from where it was)
    } else {
        ai::erase_memory(b, d, mobs::kMemoryHurtBy);
    }
    if (const ai::Memory* m = ai::memory_of(b, d, mobs::kMemoryHurtByEntity)) {
        const u32 by = g.ents_.resolve(m->v.entity);
        if (by == kNoRow || !(g.health(by) > 0.0f)) ai::erase_memory(b, d, mobs::kMemoryHurtByEntity);
    }
}

// TemptingSensor.doTick, of an Animal (forAnimal: what tempts it is its food): the nearest player within its
// TEMPT_RANGE - seen or not (TEMPT_TARGETING: forNonCombat().ignoreLineOfSight()) - who holds some in a hand, and does not
// sit on it ("!body.hasPassenger(player)").
void Behaviors::sense_tempting(T& t) {
    Game& g = t.g;
    Game::Targeting how;
    how.range = static_cast<double>(static_cast<float>(g.ents_.attrs.value(t.slot, attr::kTemptRange)));
    how.line_of_sight = false;
    const u32 found = g.nearest_player(t, how, t.self.x, t.self.y, t.self.z, [&](u32 pi) {
        if (UNLIKELY(g.is_passenger(pi)) && g.vehicle_of(pi) == t.row) return false;
        for (const u32 hand : {item::equip::kMainhand, item::equip::kOffhand}) {
            const ItemStack& held = g.equipment(pi, hand);
            if (!held.empty() && mobs::wants(t.type.food, held.item())) return true;
        }
        return false;
    });
    if (found != kNoRow)
        ai::set_entity(*t.brain, *t.def, mobs::kMemoryTemptingPlayer, g.ents_.handle(found));
    else
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryTemptingPlayer);
}

// AdultSensor.doTick: of those it sees, the nearest of its type that is no baby.
void Behaviors::sense_adult(T& t) {
    if (!ai::has_memory(*t.brain, *t.def, mobs::kMemoryNearestVisibleLivingEntities)) return;
    const u32 adult = visible_closest(t, [&](u32 row) { return t.g.ents_.type[row] == t.mind.type && !is_baby(t.g, row); });
    if (adult != kNoRow)
        ai::set_entity(*t.brain, *t.def, mobs::kMemoryNearestVisibleAdult, t.g.ents_.handle(adult));
    else
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryNearestVisibleAdult);
}

// ---------------------------------------------------------------------------- what an operator is told

namespace {

// DebugEntityNameGenerator.getEntityName(uuid): two words drawn by a generator of the UUID's hash
// ("RandomSource.createThreadLocalInstance(uuid.hashCode() >> 2)").
constexpr std::string_view kNamesFirst[] = {"Slim", "Far",  "River", "Silly", "Fat",   "Thin",  "Fish",  "Bat",   "Dark",
                                            "Oak",  "Sly",  "Bush",  "Zen",   "Bark",  "Cry",   "Slack", "Soup",  "Grim",
                                            "Hook", "Dirt", "Mud",   "Sad",   "Hard",  "Crook", "Sneak", "Stink", "Weird",
                                            "Fire", "Soot", "Soft",  "Rough", "Cling", "Scar"};
constexpr std::string_view kNamesSecond[] = {"Fox",   "Tail",  "Jaw",  "Whisper", "Twig",  "Root",  "Finder", "Nose",
                                             "Brow",  "Blade", "Fry",  "Seek",    "Wart",  "Tooth", "Foot",   "Leaf",
                                             "Stone", "Fall",  "Face", "Tongue",  "Voice", "Lip",   "Mouth",  "Snail",
                                             "Toe",   "Ear",   "Hair", "Beard",   "Shirt", "Fist"};
static_assert(std::size(kNamesFirst) == 33 && std::size(kNamesSecond) == 30);

std::string generated_name(Uuid id) {
    worldgen::LegacyRandom random(static_cast<i64>(java_hash(id) >> 2));
    std::string name{kNamesFirst[static_cast<u32>(random.next_int(33))]};  // Util.getRandom(names, random)
    name += kNamesSecond[static_cast<u32>(random.next_int(30))];
    return name;
}

}  // namespace

// DebugEntityNameGenerator.getEntityName(entity): a player's name, a name it was given, or one made of its UUID.
std::string Game::debug_name(u32 row) const {
    const entity::Cold* c = ents_.cold(row);
    if (row < players_.size() || (c && !c->name.empty())) return entity_name(row).plain();
    return generated_name(ents_.uuid[row]);
}

// DebugBrainDump.takeBrainDump, as DebugBrainDump.STREAM_CODEC writes it: the name; a villager's profession and
// experience; health and the most of it; what it carries; whether a villager wants a golem; a warden's anger, as it was last
// told (of anybody else -1); the active activities as a HashSet walks them; the behaviours that run, as
// Brain.getRunningBehaviors walks them, each by its debugString; a line a memory type it has, sorted; what a villager has heard
// of whom; and the places it knows, and may come to.
void Game::brain_dump(u32 row, const ai::Mind& mind, base::ByteBuf& out) {
    ai::Brain& b = *brain_of(const_cast<ai::Mind&>(mind));
    const ai::BrainDef& d = brain_def(b.def);
    std::vector<std::string> activities, behaviors, lines;
    // "brain.getActiveActivities().stream().map(Activity::getName)"
    unsigned char order[mobs::kActivities];
    const u32 active = ai::active_in_order(b, order);
    for (u32 i = 0; i < active; ++i) activities.emplace_back(mobs::kActivityNames[order[i]]);
    // "brain.getRunningBehaviors().stream().map(BehaviorControl::debugString)": a class of Behavior by its simple
    // name, a gate as "RunOne: [<those of its children that run>]".
    for (u32 r = 0; r < d.type->top; ++r) {
        if (!b.running.has(r)) continue;
        const mobs::BehaviorRow& row_of = d.rows[r];
        std::string told{row_of.name};
        if (row_of.shape == mobs::kShapeGate) {
            told += ": [";
            bool first = true;
            for (u32 i = 0; i < row_of.child_count; ++i) {
                if (!b.running.has(row_of.children + i)) continue;
                if (!first) told += ", ";
                told += d.rows[row_of.children + i].name, first = false;
            }
            told += "]";
        }
        behaviors.push_back(std::move(told));
    }
    // getMemoryDescriptions: "<path of its key>: <what it holds>" - "-" of one with no value; behind one that
    // runs out, " (ttl: <n>)" - where n is the game's time: DebugBrainDump's visitor hands on its timestamp, not
    // what the memory has left - cut at 255, and sorted.
    const auto short_of_entity = [&](u64 handle) -> std::string {
        const u32 who = ents_.resolve(handle);
        return who == kNone ? std::string{"-"} : debug_name(who);
    };
    const auto referred_name = [&](ai::Named& who) {
        const u32 row_of = Behaviors::named(*this, who);
        return row_of == kNone ? std::string{"-"} : debug_name(row_of);
    };
    const auto short_of_block = [](const i32(&pos)[3]) -> std::string {  // Vec3i.toString
        return "BlockPos{x=" + std::to_string(pos[0]) + ", y=" + std::to_string(pos[1]) + ", z=" + std::to_string(pos[2]) + "}";
    };
    const auto short_of_tracker = [&](ai::Tracker& tr) -> std::string {
        if (tr.entity != 0) return short_of_entity(tr.entity);
        return short_of_block(tr.block);  // "getShortDescription(level, tracker.currentBlockPosition())"
    };
    for (u32 memory = 0; memory < mobs::kMemoryKinds; ++memory) {
        if (d.type->slot_of[memory] == mobs::kNoSlot) continue;
        std::string line{mobs::kMemoryNames[memory]};
        line += ": ";
        ai::Memory* m = ai::memory_of(b, d, memory);
        if (!m) {
            line += "-";
        } else {
            switch (mobs::kMemoryValue[memory]) {
                case mobs::kValueFlag: line += m->v.flag ? "true" : "false"; break;
                case mobs::kValueNumber: line += std::to_string(m->v.number); break;
                case mobs::kValueTime:  // (HEARD_BELL_TIME: "timestamp - value", "<n> ticks ago")
                    line += memory == mobs::kMemoryHeardBellTime
                                ? std::to_string(java_sub(static_cast<i64>(time_), m->v.time)) + " ticks ago"
                                : std::to_string(m->v.time);
                    break;
                case mobs::kValueEntity: line += short_of_entity(m->v.entity); break;
                case mobs::kValueTracker: line += short_of_tracker(m->v.tracker); break;
                case mobs::kValueWalk: line += short_of_tracker(m->v.walk.target); break;
                // (Of a hurt nothing alive is behind, vanilla's is "obj.toString()": the address of an object.)
                case mobs::kValueDamage:
                    line += m->v.hurt.by ? short_of_entity(m->v.hurt.by) : std::string{"DamageSource"};
                    break;
                case mobs::kValuePath: line += "Path(length=" + std::to_string(m->v.number) + ")"; break;
                case mobs::kValuePos:  // "obj.toString()": Vec3i.toString
                    line += "BlockPos{x=" + std::to_string(m->v.pos.x) + ", y=" + std::to_string(m->v.pos.y) +
                            ", z=" + std::to_string(m->v.pos.z) + "}";
                    break;
                case mobs::kValueUnit: line += "INSTANCE"; break;  // (Unit is an enum: its toString)
                case mobs::kValuePlaces: {                         // each GlobalPos by its block
                    line += "[";
                    for (u32 i = 0; i < m->v.places.count; ++i) {
                        if (i) line += ", ";
                        line += short_of_block(m->v.places.items[i].pos);
                    }
                    line += "]";
                    break;
                }
                case mobs::kValueGlobal: line += short_of_block(m->v.global.pos); break;
                case mobs::kValueUuid:  // (a UUID: who has it in this level)
                    line += referred_name(m->v.named);
                    break;
                case mobs::kValuePlace:  // Vec3.toString
                    line += "(" + base::java_double(m->v.place[0]) + ", " + base::java_double(m->v.place[1]) + ", " +
                            base::java_double(m->v.place[2]) + ")";
                    break;
                case mobs::kValueUuids: {  // (a UUID: the name of the entity it is of, "-" of one that is gone)
                    line += "[";
                    for (u32 i = 0; i < m->v.handles.count; ++i) {
                        if (i) line += ", ";
                        line += short_of_entity(m->v.handles.items[i]);
                    }
                    line += "]";
                    break;
                }
                default: {  // a list: "[" + its entities, joined by "," + "]"
                    line += "[";
                    const ai::EntityList& list = m->v.list;
                    for (u32 i = 0; i < list.count; ++i) {
                        if (i) line += ", ";
                        line += short_of_entity(list.items[i]);
                    }
                    line += "]";
                }
            }
            if (m->ttl != ai::kNeverExpires) line += " (ttl: " + std::to_string(time_) + ")";
        }
        // StringUtil.truncateStringIfNecessary(description, 255, true): the dots are of the 255
        if (line.size() > 255) line.resize(252), line += "...";
        lines.push_back(std::move(line));
    }
    std::sort(lines.begin(), lines.end());
    const std::string name = debug_name(row);
    // "inventory.isEmpty() ? "" : inventory.toString()", of an InventoryCarrier: "[<count> <item>, ...]"
    std::string carried;
    if (const auto fn = hooks_of(mind.type).inventory; UNLIKELY(fn != nullptr))
        for (const ItemStack& s : fn(*this, row))
            if (!s.empty())
                carried +=
                    (carried.empty() ? "[" : ", ") + std::to_string(s.count()) + " " + std::string{world::item_name(s.item())};
    if (!carried.empty()) carried += "]";
    cb::DebugBrain dump{name, health(row), max_health(row), activities, behaviors, lines, {}, carried};
    if (UNLIKELY(ents_.type[row] == entity_type::kWarden))
        dump.anger = static_cast<i32>(ents_.shown(row, gen::entity_data::warden::kClientAngerLevel));  // getClientAngerLevel
    // getKnownBlockPositions
    std::vector<BlockPos> places, potential_places;
    for (const u32 memory :
         {u32{mobs::kMemoryJobSite}, u32{mobs::kMemoryHome}, u32{mobs::kMemoryMeetingPoint}, u32{mobs::kMemoryPotentialJobSite}})
        if (const ai::Memory* m = ai::memory_of(b, d, memory))
            (memory == mobs::kMemoryPotentialJobSite ? potential_places : places)
                .push_back({m->v.global.pos[0], m->v.global.pos[1], m->v.global.pos[2]});
    dump.places = places, dump.potential_places = potential_places;
    std::vector<std::string> gossips;
    if (ents_.type[row] == gen::entity_type::kVillager) {
        dump.profession = gen::villager_profession::kNames[Villagers::data(*this, row).profession];
        dump.xp = Villagers::xp(*this, row);
        dump.wants_golem = Villagers::wants_to_spawn_golem(*this, row);
        // "<whom>: <GossipType>: <value>". (Of a thousand of them: a tag may have it hear of more than any packet holds, and this
        // is made again in every tick.)
        for (const Gossips::Entry& e : Villagers::gossips(*this, row).entries())
            for (u32 k = 0; k < Gossips::kKinds; ++k) {
                if (e.value[k] == 0 || gossips.size() == 1000) continue;
                std::string kind{Gossips::kind(k).name};  // (its enum's name: the same in capitals)
                for (char& c : kind) c = c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
                gossips.push_back(generated_name(e.of) + ": " + kind + ": " + std::to_string(e.value[k]));
            }
        dump.gossips = gossips;
    }
    out.commit(dump.encode(out.reserve(dump.bound())));
}

// ---------------------------------------------------------------------------- what is kept of it

namespace {

// The longest key a memory has in a tag, "minecraft:" with it.
consteval usize longest_memory_key() {
    usize most = 0;
    for (const char* name : mobs::kMemoryNames) most = std::max(most, std::string_view{name}.size());
    return std::string_view{"minecraft:"}.size() + most;
}

}  // namespace

// Brain.pack, as LivingEntity.addAdditionalSaveData stores it ("Brain": Brain.Packed.CODEC): of the memory
// types that have a codec (MemoryModuleType.canSerialize) the ones with a value - "minecraft:<key>": {value,
// and of one that runs out, ttl}. (A HashMap's order: here by id.)
void Game::write_brain_tag(u32 row, nbt::Writer& w) const {
    const ai::Mind* mind = mind_of(ents_.slot[row]);
    const ai::Brain* b = mind ? brain_of(*mind) : nullptr;
    w.begin_compound("Brain");
    w.begin_compound("memories");
    if (b) {
        const ai::BrainDef& d = brain_def(b->def);
        for (const unsigned char memory : mobs::kSavedMemories) {
            const ai::Memory* m = ai::memory_of(*b, d, memory);
            if (!m) continue;
            char key[longest_memory_key() + 1];  // (on the stack: every mob of a chunk that is written is asked for these)
            const int size = std::snprintf(key, sizeof key, "minecraft:%s", mobs::kMemoryNames[memory]);
            w.begin_compound({key, static_cast<usize>(size)});
            switch (mobs::kMemoryValue[memory]) {
                case mobs::kValueFlag: w.put_byte("value", m->v.flag ? 1 : 0); break;
                case mobs::kValueNumber: w.put_int("value", m->v.number); break;
                case mobs::kValueUnit:  // Unit.CODEC: a map of nothing
                    w.begin_compound("value");
                    w.end_compound();
                    break;
                case mobs::kValuePlaces:  // GlobalPos.CODEC, each: {dimension, pos}
                    w.begin_list("value", nbt::kCompound, m->v.places.count);
                    for (const ai::Place& place : ai::places_of(*b, d, memory)) {
                        w.put_string("dimension", kDimensions[place.dimension].name);
                        w.put_int_array("pos", place.pos);
                        w.end_compound();
                    }
                    break;
                case mobs::kValueGlobal:  // GlobalPos.CODEC
                    w.begin_compound("value");
                    w.put_string("dimension", kDimensions[m->v.global.dimension].name);
                    w.put_int_array("pos", m->v.global.pos);
                    w.end_compound();
                    break;
                case mobs::kValuePos: {  // BlockPos.CODEC
                    const i32 pos[3] = {m->v.pos.x, m->v.pos.y, m->v.pos.z};
                    w.put_int_array("value", pos);
                    break;
                }
                case mobs::kValueUuid: {  // UUIDUtil.CODEC
                    const ai::Named& who = m->v.named;
                    const i32 parts[4] = {static_cast<i32>(who.hi >> 32), static_cast<i32>(who.hi),
                                          static_cast<i32>(who.lo >> 32), static_cast<i32>(who.lo)};
                    w.put_int_array("value", parts);
                    break;
                }
                default: w.put_long("value", m->v.time);
            }
            if (m->ttl != ai::kNeverExpires) w.put_long("ttl", m->ttl);
            w.end_compound();
        }
    }
    w.end_compound();
    w.end_compound();
}

// Whether a brain has anything a tag keeps.
bool Game::has_brain_tag(u32 row) const {
    const ai::Mind* mind = mind_of(ents_.slot[row]);
    const ai::Brain* b = mind ? brain_of(*mind) : nullptr;
    if (!b) return false;
    const ai::BrainDef& d = brain_def(b->def);
    for (const unsigned char memory : mobs::kSavedMemories)
        if (ai::has_memory(*b, d, memory)) return true;
    return false;
}

namespace {

// GlobalPos.CODEC, of a dimension this world has, or has had: anything else is no place a mob will be asked about. (An
// Identifier with no namespace is of minecraft.)
bool place_of(nbt::Tag tag, ai::Place& out) {
    if (tag.type != nbt::kCompound || !three_ints(tag.get("pos"), out.pos)) return false;
    const nbt::Tag in = tag.get("dimension");
    if (in.type != nbt::kString) return false;
    std::string name{in.str()};
    if (name.find(':') == std::string::npos) name.insert(0, "minecraft:");
    out.dimension = dimension_named(name);
    return out.dimension != kNoDimension;
}

}  // namespace

// What read_entity_tag reads of `Brain` (Brain.Packed.CODEC): the memories that are kept, of the types that are ported.
bool Game::read_brain_tag(nbt::Tag tag, std::vector<SavedMemory>& out) {
    const nbt::Tag brain = tag.get("Brain");
    if (brain.type != nbt::kCompound) return false;
    const nbt::Tag memories = brain.get("memories");
    if (memories.type != nbt::kCompound) return true;
    for (const unsigned char memory : mobs::kSavedMemories) {
        std::string key{"minecraft:"};
        key += mobs::kMemoryNames[memory];
        const nbt::Tag kept = memories.get(key);
        const nbt::Tag value = kept.type == nbt::kCompound ? kept.get("value") : nbt::Tag{};
        const nbt::Tag ttl = kept.type == nbt::kCompound ? kept.get("ttl") : nbt::Tag{};
        SavedMemory saved{memory, 0, ttl.numeric() ? ttl.as_long() : ai::kNeverExpires, {}, {}};
        switch (mobs::kMemoryValue[memory]) {
            case mobs::kValueUnit:  // (any map is one: MapCodec.unitCodec)
                if (value.type != nbt::kCompound) continue;
                break;
            case mobs::kValuePlaces:
                if (!value.collection()) continue;
                // (As many as a sniffer keeps, or a copper golem and a few more, however many the tag lists.)
                for (const nbt::Tag e : value.elements()) {
                    if (saved.places.size() ==
                        (memory == mobs::kMemorySnifferExploredPositions ? ai::kPlacesMost : ai::kPlacesOfTag))
                        break;
                    if (ai::Place place; place_of(e, place) && !ai::in_set_already(saved.places, place, memory))
                        saved.places.push_back(place);
                }
                break;
            case mobs::kValueGlobal:
                if (ai::Place place; place_of(value, place))
                    saved.places.push_back(place);
                else
                    continue;
                break;
            case mobs::kValuePos:
                if (ai::Place place{}; three_ints(value, place.pos))
                    saved.places.push_back(place);
                else
                    continue;
                break;
            case mobs::kValueUuid:
                if (!uuid_of(value, saved.id)) continue;
                break;
            case mobs::kValueFlag:  // Codec.BOOL
                if (!value.numeric()) continue;
                saved.value = value.as_bool();
                break;
            case mobs::kValueNumber:  // Codec.INT
                if (!value.numeric()) continue;
                saved.value = value.as_int();
                break;
            default:
                if (!value.numeric()) continue;
                saved.value = value.as_long();
        }
        out.push_back(std::move(saved));
    }
    return true;
}

// LivingEntity.readAdditionalSaveData: "brain = makeBrain(packedBrain)" - a brain made anew, with what the tag
// kept of its memories.
void Game::load_brain(u32 row, std::span<const SavedMemory> kept) {
    ai::Mind* mind = mind_of(ents_.slot[row]);
    ai::Brain* b = mind ? brain_of(*mind) : nullptr;
    if (!b) return;
    give_back(*b, brain_def(b->def));
    remake_brain(*mind, b->def, kept, block_position(ents_, row));
}

}  // namespace server
