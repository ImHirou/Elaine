// SPDX-License-Identifier: GPL-3.0-or-later
// Brain (net.minecraft.world.entity.ai, 26.3), method for method, over rows: a mob's memories, its sensors'
// turns, which of its behaviours run, and which of its activities are the active ones.
// docs/conventions/mob-ai.md, "The Brain", is the rule of this file.
//
// A brain's behaviours are generated rows (gen::mobs::kBehaviorRows), flattened into the order Brain.tick walks
// them in - a TreeMap by priority, in it a HashMap by Activity, in it the order they were added in - with the
// children of its gates behind them; whether one runs is a bit a row (Behavior.Status). A behaviour is one of
// four shapes, and what each does in a tick is here:
//   a class of Behavior   its entry condition and checkExtraStartConditions, a time it runs for drawn between
//                         its two bounds, then tick or stop
//   a one-shot            BehaviorBuilder.create: memory conditions, then its trigger - it runs for the rest of
//                         the tick it was started in, which is to say: it is asked again every tick
//   DoNothing             it runs for a time that is drawn
//   a gate                GateBehavior, RunOne: its children in an order that is shuffled, one of them or all
//   triggers, a sequence  TriggerGate, BehaviorBuilder.sequence: one-shots made of one-shots - its children are asked to
//                         trigger, and none of them ever runs
//
// Memories are slots by a dense index a brain (gen::mobs::Brain::slot_of: a memory type the brain does not
// register has none, and is neither set nor found - as in vanilla, where Brain.checkMemory says no of it whatever
// is asked), a word says which have a value, and a value is plain data of the kind its type keeps.
//
// `Host` is whose brain it is: bool pre(row), bool trigger(row) (a one-shot's), bool can_start(row),
// void start(row), bool can_still_use(row), void tick(row), void stop(row) (a Behavior's), void sense(sensor),
// u32 next_int(bound), float next_float(), i64 time() (Level.getGameTime).
//
// What is NOT here: a brain that changes its core activities (setCoreActivities: every brain's are {CORE}).
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <span>

#include "ai/mind.hpp"

#include PROTO_GEN_MOBS_HPP

namespace ai {

namespace mobs = proto::gen::mobs;

inline constexpr i64 kNeverExpires = INT64_MAX;  // MemorySlot.NEVER_EXPIRE
inline constexpr u8 kNoActivity = 0xFF;

// PositionTracker: a BlockPosTracker - a block, and a place in it - or an EntityTracker, which is where its
// entity is. Its entity is a handle, and may be gone: then it is where it was when it was last asked for.
struct Tracker {
    double pos[3];    // BlockPosTracker.centerPosition; of an EntityTracker: where its entity last was (its feet)
    u64 entity;       // EntityTracker.entity (an entity::Handle); 0: a BlockPosTracker
    i32 block[3];     // BlockPosTracker.blockPos
    float eye;        // ...and how high its eyes were then
    bool track_eye;   // EntityTracker.trackEyeHeight: currentPosition is its eyes
    bool target_eye;  // ...targetEyeHeight: currentBlockPosition is the block its eyes are in
};
struct WalkTarget {
    Tracker target;
    float speed;       // speedModifier
    i32 close_enough;  // closeEnoughDist
};
// DamageSource, of what a brain asks of one: its type, and the entity behind it (an entity::Handle; 0: none).
struct Hurt {
    u64 by;
    u16 type;
};
// A list of entities (handles), the nearest first - and, of NearestVisibleLivingEntities, what its lineOfSightTest
// answered of each: it is asked once of an entity for as long as the list is the memory's (0: not yet; 1; 2: no).
// The buffer is the slot's own, and stays its own while the memory has no value.
struct EntityList {
    u64* items;
    u8* seen;
    u32 count, cap;
    u32 stamp;  // another each time the list is another (commit_list): who has been through it all need not go again
};
// An entity a memory may outlive, of one whose place is asked for (AVOID_TARGET): with where it was when it was last
// asked for - vanilla's memory holds the object, which has its place also once it is gone. Its handle stands where that
// of any other memory of an entity does (MemoryValue::entity), so whoever asks only who it is need not know.
struct Remembered {
    u64 entity;
    double at[3];
};
static_assert(offsetof(Remembered, entity) == 0);
// A list of blocks, each of its dimension (ai::Place): the slot's own buffer, as an EntityList's is.
struct PlaceList {
    Place* items;
    u32 count, cap;
};
// A List of UUIDs (UNREACHABLE_TONGUE_TARGETS), as the entities they are of (handles), the oldest first: five of them at
// the most (ShootTongue.MAX_UNREACHBLE_TONGUE_TARGETS_IN_MEMORY). (One that went with its chunk and came back is another
// here and the same in vanilla: a frog looks again whether it can get to it before the hundred ticks the list has left.)
inline constexpr u32 kHandleList = 5;
struct HandleList {
    u64 items[kHandleList];
    u32 count;
    bool contains(u64 handle) const {
        for (u32 i = 0; i < count; ++i)
            if (items[i] == handle) return true;
        return false;
    }
    // "if (size() == 5 && !contains(uuid)) remove(0); if (!contains(uuid)) add(uuid)"
    void add(u64 handle) {
        if (contains(handle)) return;
        if (count == kHandleList) {
            for (u32 i = 1; i < count; ++i) items[i - 1] = items[i];
            --count;
        }
        items[count++] = handle;
    }
};
// A UUID (ANGRY_AT, LIKED_PLAYER): somebody who may be elsewhere, and come back - and the entity it was last found to be (a
// handle; 0: not found yet), which stands where that of any other memory of an entity does. Behaviors::named finds them.
struct Named {
    u64 entity;
    u64 hi, lo;
    Uuid id() const { return {hi, lo}; }
};
static_assert(offsetof(Named, entity) == 0);
union MemoryValue {
    bool flag;
    i32 number;
    i64 time;
    u64 entity;
    Tracker tracker;
    WalkTarget walk;
    Hurt hurt;
    EntityList list;
    proto::BlockPos pos;
    Remembered who;
    PlaceList places;
    double place[3];  // a Vec3
    HandleList handles;
    Place global;  // a GlobalPos
    Named named;
};
// MemorySlot
struct Memory {
    i64 ttl;  // timeToLive: kNeverExpires, or the ticks it is still there for
    MemoryValue v;
};

// A bit a row of a brain: 256 at the most, which is what a villager needs.
struct RowSet {
    u64 words[4]{};
    ALWAYS_INLINE bool has(u32 row) const { return (words[row >> 6] >> (row & 63) & 1) != 0; }
    ALWAYS_INLINE void add(u32 row) { words[row >> 6] |= 1ull << (row & 63); }
    ALWAYS_INLINE void remove(u32 row) { words[row >> 6] &= ~(1ull << (row & 63)); }
    bool none() const { return (words[0] | words[1] | words[2] | words[3]) == 0; }
};

// What a mob's Brain keeps, behind its mind: the record, then its sensors' counts (an i16 each), its memories
// (a Memory a slot), and the state of each of its rows (BrainDef says where).
struct Brain {
    u64 present = 0;           // the slots that have a value
    u64 expiring = 0;          // ...and of those, the ones with a time to live
    RowSet running;            // Behavior.Status.RUNNING
    i64 schedule_at = 0;       // lastScheduleUpdate
    u32 active = 0;            // Brain.activeActivities: a bit an activity
    u8 def = 0;                // which of gen::mobs::kBrains
    u8 default_activity = 0;   // defaultActivity
    u8 next = mobs::kNoBrain;  // the brain it is to be when this tick of it is over (Game::change_brain); kNoBrain: itself
    bool ticking = false;      // it is in the middle of its tick
};
static_assert(sizeof(mobs::kBrains) / sizeof(mobs::kBrains[0]) < mobs::kNoBrain);

// The brain of a mob class, to the engine: the generated rows, and where a brain of it keeps what.
struct BrainDef {
    const mobs::Brain* type = nullptr;
    std::span<const mobs::BehaviorRow> rows;   // the first type->top as Brain.tick walks them, gates' children behind
    std::span<const mobs::SensorRow> sensors;  // in the provider's order
    std::span<const mobs::ActivityRow> activities;
    const mobs::Condition* conditions = nullptr;  // gen::mobs::kConditions
    const unsigned char* memory_lists = nullptr;  // gen::mobs::kMemoryLists
    u16 sensors_at = 0, memories_at = 0;          // from the Brain record
    const u16* row_state = nullptr;               // [row]: where its state is, from the Brain record
    u16 size = 0;                                 // of the record with all of it
};

// What every row that runs for a time keeps first (Behavior.endTimestamp, DoNothing's): its kind's own state is behind it.
struct RunState {
    i64 end;
};
inline constexpr u32 kGateChildren = 16;  // the most a gate - or triggers - has (its order is a byte a child)
ALWAYS_INLINE bool has_order(u8 shape) { return shape == mobs::kShapeGate || shape == mobs::kShapeTriggers; }

ALWAYS_INLINE i16* sensor_due(Brain& b, const BrainDef& d) {
    return reinterpret_cast<i16*>(reinterpret_cast<u8*>(&b) + d.sensors_at);
}
ALWAYS_INLINE Memory* memories(Brain& b, const BrainDef& d) {
    return reinterpret_cast<Memory*>(reinterpret_cast<u8*>(&b) + d.memories_at);
}
ALWAYS_INLINE const Memory* memories(const Brain& b, const BrainDef& d) { return memories(const_cast<Brain&>(b), d); }
ALWAYS_INLINE u8* row_state(Brain& b, const BrainDef& d, u32 row) { return reinterpret_cast<u8*>(&b) + d.row_state[row]; }

// ---------------------------------------------------------------------------- memories

// Brain.hasMemoryValue
ALWAYS_INLINE bool has_memory(const Brain& b, const BrainDef& d, u32 memory) {
    const u8 slot = d.type->slot_of[memory];
    return slot != mobs::kNoSlot && (b.present >> slot & 1);
}
// Brain.checkMemory(type, status): of a memory type the brain does not have, no - whatever is asked.
ALWAYS_INLINE bool check_memory(const Brain& b, const BrainDef& d, u32 memory, u32 status) {
    const u8 slot = d.type->slot_of[memory];
    if (slot == mobs::kNoSlot) return false;
    if (status == mobs::kStatusRegistered) return true;
    return ((b.present >> slot & 1) != 0) == (status == mobs::kStatusPresent);
}
// Brain.getMemory: its value, or null where it has none.
ALWAYS_INLINE Memory* memory_of(Brain& b, const BrainDef& d, u32 memory) {
    const u8 slot = d.type->slot_of[memory];
    return slot != mobs::kNoSlot && (b.present >> slot & 1) ? memories(b, d) + slot : nullptr;
}
ALWAYS_INLINE const Memory* memory_of(const Brain& b, const BrainDef& d, u32 memory) {
    return memory_of(const_cast<Brain&>(b), d, memory);
}
// Brain.eraseMemory (MemorySlot.clear). (A list's buffer stays the slot's.)
ALWAYS_INLINE void erase_memory(Brain& b, const BrainDef& d, u32 memory) {
    const u8 slot = d.type->slot_of[memory];
    if (slot == mobs::kNoSlot) return;
    b.present &= ~(1ull << slot), b.expiring &= ~(1ull << slot);
    memories(b, d)[slot].ttl = kNeverExpires;
}
// Brain.setMemory, setMemoryWithExpiry: the slot to write the value into - null where the brain has no such
// memory, and nothing is kept. (Of a list, which keeps its buffer in its slot: list_memory.)
ALWAYS_INLINE Memory* set_memory(Brain& b, const BrainDef& d, u32 memory, i64 ttl = kNeverExpires) {
    const u8 slot = d.type->slot_of[memory];
    if (slot == mobs::kNoSlot) return nullptr;
    b.present |= 1ull << slot;
    if (ttl == kNeverExpires)
        b.expiring &= ~(1ull << slot);
    else
        b.expiring |= 1ull << slot;
    Memory& m = memories(b, d)[slot];
    m.ttl = ttl;
    return &m;
}
ALWAYS_INLINE void set_flag(Brain& b, const BrainDef& d, u32 memory, bool value, i64 ttl = kNeverExpires) {
    if (Memory* m = set_memory(b, d, memory, ttl)) m->v.flag = value;
}
ALWAYS_INLINE void set_number(Brain& b, const BrainDef& d, u32 memory, i32 value) {
    if (Memory* m = set_memory(b, d, memory)) m->v.number = value;
}
ALWAYS_INLINE void set_time(Brain& b, const BrainDef& d, u32 memory, i64 value) {
    if (Memory* m = set_memory(b, d, memory)) m->v.time = value;
}
ALWAYS_INLINE void set_entity(Brain& b, const BrainDef& d, u32 memory, u64 handle, i64 ttl = kNeverExpires) {
    if (Memory* m = set_memory(b, d, memory, ttl)) m->v.entity = handle;
}
ALWAYS_INLINE void set_remembered(Brain& b, const BrainDef& d, u32 memory, const Remembered& who, i64 ttl = kNeverExpires) {
    if (Memory* m = set_memory(b, d, memory, ttl)) m->v.who = who;
}
ALWAYS_INLINE void set_pos(Brain& b, const BrainDef& d, u32 memory, proto::BlockPos pos) {
    if (Memory* m = set_memory(b, d, memory)) m->v.pos = pos;
}
// "setMemory(type, Unit.INSTANCE)": that it is there is all it says.
ALWAYS_INLINE void set_unit(Brain& b, const BrainDef& d, u32 memory, i64 ttl = kNeverExpires) { set_memory(b, d, memory, ttl); }
ALWAYS_INLINE void set_global(Brain& b, const BrainDef& d, u32 memory, const Place& place) {
    if (Memory* m = set_memory(b, d, memory)) m->v.global = place;
}
// "setMemoryWithExpiry(ANGRY_AT, target.getUUID(), 600)": `handle`, that one's, if it is known.
ALWAYS_INLINE void set_named(Brain& b, const BrainDef& d, u32 memory, const Uuid& id, u64 handle, i64 ttl = kNeverExpires) {
    if (Memory* m = set_memory(b, d, memory, ttl)) m->v.named = {handle, id.hi, id.lo};
}
// Brain.getTimeUntilExpiry
ALWAYS_INLINE i64 time_until_expiry(const Brain& b, const BrainDef& d, u32 memory) {
    const Memory* m = memory_of(b, d, memory);
    return m ? m->ttl : kNeverExpires;
}
// The list of a memory that keeps one, to fill: room for `count` entities, none listed, and no value yet - the
// caller writes them and says how many (commit_list: "setMemory" of an empty list is "eraseMemory").
inline EntityList* list_memory(Brain& b, const BrainDef& d, u32 memory, u32 count) {
    const u8 slot = d.type->slot_of[memory];
    if (slot == mobs::kNoSlot) return nullptr;
    EntityList& list = memories(b, d)[slot].v.list;
    if (UNLIKELY(count > list.cap)) {
        const u32 cap = std::max<u32>(8, std::bit_ceil(count));
        // (One block: the handles, then a byte each for what was seen.)
        u64* grown = static_cast<u64*>(std::realloc(list.items, cap * (sizeof(u64) + 1)));
        if (!grown) std::abort();
        list.items = grown, list.seen = reinterpret_cast<u8*>(grown + cap), list.cap = cap;
    }
    list.count = 0;
    return &list;
}
// `keep_empty`: NearestVisibleLivingEntities is no Collection - a memory of it with nobody in it is a value.
ALWAYS_INLINE void commit_list(Brain& b, const BrainDef& d, u32 memory, bool keep_empty = false) {
    const u8 slot = d.type->slot_of[memory];
    if (slot == mobs::kNoSlot) return;
    Memory& m = memories(b, d)[slot];
    ++m.v.list.stamp;
    if (m.v.list.count == 0 && !keep_empty) return erase_memory(b, d, memory);
    b.present |= 1ull << slot, b.expiring &= ~(1ull << slot);
    m.ttl = kNeverExpires;
    if (m.v.list.count) std::memset(m.v.list.seen, 0, m.v.list.count);
}
// The most places Sniffer.storeExploredPosition leaves in its list: the one it puts first and "limit(20)" of those there were.
inline constexpr u32 kPlacesMost = 21;
// ...and how many of a tag's list are taken, of any other memory of places (Brain.Packed's codec has no bound).
inline constexpr u32 kPlacesOfTag = 64;
inline void reserve_places(PlaceList& list, u32 count) {
    if (LIKELY(count <= list.cap)) return;
    const u32 cap = std::max<u32>(8, std::bit_ceil(count));
    list.items = static_cast<Place*>(std::realloc(list.items, cap * sizeof(Place)));
    if (!list.items) std::abort();
    list.cap = cap;
}
// Brain.setMemory of such a list, or set: `places`; of an empty one, eraseMemory. (They may not be the list's own.)
inline void set_places(Brain& b, const BrainDef& d, u32 memory, std::span<const Place> places, i64 ttl = kNeverExpires) {
    const u8 slot = d.type->slot_of[memory];
    if (slot == mobs::kNoSlot) return;
    if (places.empty()) return erase_memory(b, d, memory);
    PlaceList& list = memories(b, d)[slot].v.places;
    reserve_places(list, static_cast<u32>(places.size()));
    list.count = static_cast<u32>(places.size());
    std::memcpy(list.items, places.data(), list.count * sizeof(Place));
    set_memory(b, d, memory, ttl);
}
// Of a Set<GlobalPos> that is a memory: "set.add(place)" - and where there was no memory, a new one with it. A set that is
// there stays there when nothing is left in it, as vanilla's does: it is changed where it is, and nobody sets it again.
inline void add_place(Brain& b, const BrainDef& d, u32 memory, const Place& place) {
    const u8 slot = d.type->slot_of[memory];
    if (slot == mobs::kNoSlot) return;
    PlaceList& list = memories(b, d)[slot].v.places;
    if (!has_memory(b, d, memory)) {
        list.count = 0;
        set_memory(b, d, memory);
    }
    if (std::find(list.items, list.items + list.count, place) != list.items + list.count) return;
    reserve_places(list, list.count + 1);
    list.items[list.count++] = place;
}
ALWAYS_INLINE void remove_place(PlaceList& list, u32 i) {
    std::memmove(list.items + i, list.items + i + 1, (list.count - i - 1) * sizeof(Place));
    --list.count;
}
// Whether a place that a tag lists is in what was taken of the list already: a set holds nothing twice
// ("Codec.list(GlobalPos.CODEC) .xmap(&Sets.newHashSet, ...)"). Of the memories of places a sniffer's alone is a List, which
// holds what it is given.
inline bool in_set_already(std::span<const Place> taken, const Place& place, u32 memory) {
    return memory != mobs::kMemorySnifferExploredPositions && std::find(taken.begin(), taken.end(), place) != taken.end();
}
// The places a memory lists; none where it has no value.
ALWAYS_INLINE std::span<const Place> places_of(const Brain& b, const BrainDef& d, u32 memory) {
    const Memory* m = memory_of(b, d, memory);
    return m ? std::span<const Place>{m->v.places.items, m->v.places.count} : std::span<const Place>{};
}
// Sniffer.storeExploredPosition: "getExploredPositions().limit(20).collect(toList()); positions.add(0, pos);
// setMemory(.., positions)".
inline void remember_place(Brain& b, const BrainDef& d, u32 memory, const Place& place) {
    Place places[kPlacesMost];
    const std::span<const Place> known = places_of(b, d, memory);
    const u32 kept = std::min<u32>(static_cast<u32>(known.size()), kPlacesMost - 1);
    places[0] = place;
    std::copy_n(known.begin(), kept, places + 1);
    set_places(b, d, memory, {places, kept + 1});
}
// A brain that is gone gives back what its lists hold.
inline void free_lists(Brain& b, const BrainDef& d) {
    for (u32 memory = 0; memory < mobs::kMemoryKinds; ++memory) {
        const u8 slot = d.type->slot_of[memory];
        const u8 kind = mobs::kMemoryValue[memory];
        if (slot != mobs::kNoSlot && kind == mobs::kValuePlaces) {
            std::free(memories(b, d)[slot].v.places.items);
            memories(b, d)[slot].v.places = {};
            continue;
        }
        if (slot == mobs::kNoSlot || (kind != mobs::kValueEntities && kind != mobs::kValueVisible)) continue;
        std::free(memories(b, d)[slot].v.list.items);
        memories(b, d)[slot].v.list = {};
    }
}

// ---------------------------------------------------------------------------- activities

ALWAYS_INLINE bool is_active(const Brain& b, u32 activity) { return (b.active >> activity & 1) != 0; }  // Brain.isActive
inline constexpr u32 kCoreActivities = 1u << mobs::kActivityCore;  // Brain.coreActivities: "ImmutableSet.of(Activity.CORE)"

inline bool conditions_met(const Brain& b, const BrainDef& d, u32 first, u32 count) {
    for (u32 i = first; i < first + count; ++i)
        if (!check_memory(b, d, d.conditions[i].memory, d.conditions[i].status)) return false;
    return true;
}
// Brain.activityRequirementsAreMet: an activity the brain was never given is not to be had.
inline bool requirements_met(const Brain& b, const BrainDef& d, u32 activity) {
    for (const mobs::ActivityRow& a : d.activities)
        if (a.activity == activity) return conditions_met(b, d, a.conditions, a.condition_count);
    return false;
}
// Brain.setActiveActivity: the other activities' memories that go with them are forgotten
// (eraseMemoriesForOtherActivitesThan), and the active ones are the core ones and this one.
inline void set_active(Brain& b, const BrainDef& d, u32 activity) {
    if (is_active(b, activity)) return;
    for (const mobs::ActivityRow& a : d.activities) {
        if (a.activity == activity || !is_active(b, a.activity)) continue;
        for (u32 i = a.erased; i < a.erased + a.erased_count; ++i) erase_memory(b, d, d.memory_lists[i]);
    }
    b.active = kCoreActivities | 1u << activity;
}
// Brain.useDefaultActivity. (Brain.setDefaultActivity: `b.default_activity = kActivity..`.)
ALWAYS_INLINE void use_default_activity(Brain& b, const BrainDef& d) { set_active(b, d, b.default_activity); }
// Brain.setActiveActivityIfPossible
inline void set_active_if_possible(Brain& b, const BrainDef& d, u32 activity) {
    if (requirements_met(b, d, activity))
        set_active(b, d, activity);
    else
        use_default_activity(b, d);
}
// Brain.updateActivityFromSchedule: no sooner than twenty ticks after the last time ("gameTime - lastScheduleUpdate > 20"),
// what `scheduled()` says it is time for (an activity: Game::scheduled_activity).
template <class Scheduled>
void update_activity_from_schedule(Brain& b, const BrainDef& d, i64 game_time, Scheduled&& scheduled) {
    if (java_sub(game_time, b.schedule_at) <= 20) return;
    b.schedule_at = game_time;
    const u32 activity = scheduled();
    if (!is_active(b, activity)) set_active_if_possible(b, d, activity);
}
// ...and of one that is just made, by a class that gives it a schedule ("registerBrainGoals(brain)", the end of
// Villager.makeBrain and refreshBrain): behind what it remembers - WORK asks for a job site -, and before its first tick, which
// it would idle through.
template <class Scheduled>
void begin_schedule(Brain& b, const BrainDef& d, i64 game_time, Scheduled&& scheduled) {
    if (d.type->schedule != mobs::kScheduleNone) update_activity_from_schedule(b, d, game_time, scheduled);
}
// The activity a schedule's keyframes have for this tick of a clock that has run for `ticks`: the last one the day has come to -
// and before the first of them the one the day before ended with (LerpFunction.ofStep). IDLE of none.
inline u32 activity_at(std::span<const mobs::ScheduleFrame> frames, i64 ticks) {
    const i64 day = (ticks % 24000 + 24000) % 24000;  // Math.floorMod
    u32 activity = frames.empty() ? u32{mobs::kActivityIdle} : u32{frames.back().activity};
    for (const mobs::ScheduleFrame& f : frames)
        if (day >= f.from) activity = f.activity;
    return activity;
}
// Brain.clearMemories
inline void clear_memories(Brain& b, const BrainDef& d) {
    for (u64 left = b.present; left; left &= left - 1) memories(b, d)[std::countr_zero(left)].ttl = kNeverExpires;
    b.present = 0, b.expiring = 0;
}
// Brain.setActiveActivityToFirstValid
inline void set_active_to_first_valid(Brain& b, const BrainDef& d, std::span<const unsigned char> list) {
    for (const unsigned char activity : list) {
        if (!requirements_met(b, d, activity)) continue;
        set_active(b, d, activity);
        return;
    }
}
// Brain.activeActivities as a HashSet of sixteen buckets is walked: by the bucket of each (its name's hash), and
// within one the core ones first - they are put in first. `out`: room for kActivities; how many there are.
inline u32 active_in_order(const Brain& b, unsigned char out[mobs::kActivities]) {
    u32 n = 0;
    for (u32 bucket = 0; bucket < 16; ++bucket)
        for (const bool core : {true, false})
            for (u32 left = b.active; left; left &= left - 1) {
                const u32 activity = static_cast<u32>(std::countr_zero(left));
                if (mobs::kActivityBucket[activity] == bucket && ((kCoreActivities >> activity & 1) != 0) == core)
                    out[n++] = static_cast<unsigned char>(activity);
            }
    return n;
}
// Brain.getActiveNonCoreActivity: the first of them that is no core one; kNoActivity.
inline u8 active_non_core(const Brain& b) {
    unsigned char order[mobs::kActivities];
    const u32 n = active_in_order(b, order);
    for (u32 i = 0; i < n; ++i)
        if (!(kCoreActivities >> order[i] & 1)) return order[i];
    return kNoActivity;
}

// ---------------------------------------------------------------------------- a brain is made

// Brain's constructor, behind its record: every sensor begins somewhere in its turn ("randomlyDelayStart":
// "timeToTick = random.nextInt(scanRate)" - the mob's generator, in the provider's order), no memory has a value,
// no behaviour runs, a gate's children are in the order they were given in, and the active activities are the
// core ones and the default ("setCoreActivities(ImmutableSet.of(Activity.CORE)); useDefaultActivity()" - and once more of a
// class that says another: "brain.setDefaultActivity(Activity.FIGHT); brain.useDefaultActivity()", which comes to the same).
template <class Host>
void brain_init(Brain& b, const BrainDef& d, u16 def, Host& host) {
    std::memset(static_cast<void*>(&b), 0, d.size);
    b.def = static_cast<u8>(def), b.default_activity = d.type->default_activity, b.next = mobs::kNoBrain;
    b.schedule_at = -9999;
    i16* due = sensor_due(b, d);
    for (u32 i = 0; i < d.sensors.size(); ++i) due[i] = static_cast<i16>(host.next_int(d.sensors[i].rate));
    Memory* slots = memories(b, d);
    for (u32 i = 0; i < d.type->memory_count; ++i) slots[i].ttl = kNeverExpires;
    for (u32 row = 0; row < d.rows.size(); ++row) {
        if (!has_order(d.rows[row].shape)) continue;
        u8* order = row_state(b, d, row);
        for (u32 i = 0; i < d.rows[row].child_count; ++i) order[i] = static_cast<u8>(i);
    }
    use_default_activity(b, d);
}

// ---------------------------------------------------------------------------- behaviours

template <class Host>
void behavior_do_stop(Brain& b, const BrainDef& d, u32 row, Host& host);

// ShufflingList.shuffle: every entry draws - "randWeight = -Math.pow(random.nextFloat(), 1.0f / weight)" - in the order they
// are in, and they are sorted by what they drew (List.sort: a stable sort). (Its generator is the list's own,
// RandomSource.create(): here the host's.)
template <class Host>
void shuffle_children(const BrainDef& d, const mobs::BehaviorRow& r, u8* order, Host& host) {
    double drew[kGateChildren];
    const u32 n = r.child_count;
    for (u32 i = 0; i < n; ++i) {
        const float weight = static_cast<float>(d.rows[r.children + order[i]].weight);
        drew[i] = -std::pow(static_cast<double>(host.next_float()), static_cast<double>(1.0f / weight));
    }
    for (u32 i = 1; i < n; ++i) {
        const double key = drew[i];
        const u8 child = order[i];
        u32 at = i;
        for (; at > 0 && drew[at - 1] > key; --at) drew[at] = drew[at - 1], order[at] = order[at - 1];
        drew[at] = key, order[at] = child;
    }
}

// Trigger.trigger, of a one-shot: BehaviorBuilder.triggerIf's predicate where it has one, the memories its builder names - each
// as it was asked for: present, absent, or just there - and then its trigger. Of a TriggerGate: its children trigger in the
// order its policy leaves them in, up to the first that does or every one, and it has triggered whatever they say; of a
// sequence: the first, and if that does the second.
template <class Host>
bool behavior_trigger(Brain& b, const BrainDef& d, u32 row, Host& host) {
    const mobs::BehaviorRow& r = d.rows[row];
    if (r.pre != mobs::kPreNone && !host.pre(row)) return false;
    if (!conditions_met(b, d, r.conditions, r.condition_count)) return false;
    if (LIKELY(r.shape == mobs::kShapeOneshot)) return host.trigger(row);
    if (r.shape == mobs::kShapeSequence)
        return behavior_trigger(b, d, r.children, host) && behavior_trigger(b, d, r.children + 1u, host);
    u8* order = row_state(b, d, row);
    if (r.bits & mobs::kRowShuffled) shuffle_children(d, r, order, host);
    for (u32 i = 0; i < r.child_count; ++i)
        if (behavior_trigger(b, d, r.children + order[i], host) && (r.bits & mobs::kRowRunOne)) break;
    return true;
}

// BehaviorControl.tryStart
template <class Host>
bool behavior_try_start(Brain& b, const BrainDef& d, u32 row, Host& host) {
    const mobs::BehaviorRow& r = d.rows[row];
    switch (r.shape) {
        case mobs::kShapeBehavior: {
            // Behavior.tryStart: hasRequiredMemories, checkExtraStartConditions - then it runs, for a time drawn
            // between its two bounds ("minDuration + level.getRandom().nextInt(maxDuration + 1 - minDuration)").
            if (!conditions_met(b, d, r.conditions, r.condition_count) || !host.can_start(row)) return false;
            b.running.add(row);
            const i32 duration =
                r.min_duration + static_cast<i32>(host.next_int(static_cast<u32>(r.max_duration + 1 - r.min_duration)));
            reinterpret_cast<RunState*>(row_state(b, d, row))->end = host.time() + duration;
            host.start(row);
            return true;
        }
        case mobs::kShapeOneshot:
        case mobs::kShapeTriggers:
        case mobs::kShapeSequence:  // OneShot.tryStart
            if (!behavior_trigger(b, d, row, host)) return false;
            b.running.add(row);
            return true;
        case mobs::kShapeNothing: {
            b.running.add(row);
            const i32 duration =
                r.min_duration + static_cast<i32>(host.next_int(static_cast<u32>(r.max_duration + 1 - r.min_duration)));
            reinterpret_cast<RunState*>(row_state(b, d, row))->end = host.time() + duration;
            return true;
        }
        default: {
            // GateBehavior.tryStart: its entry condition; then its children in the order its policy leaves them
            // in, and of those that do not run the first that starts (RUN_ONE) or every one (TRY_ALL).
            if (!conditions_met(b, d, r.conditions, r.condition_count)) return false;
            b.running.add(row);
            u8* order = row_state(b, d, row);
            const u32 n = r.child_count;
            if (r.bits & mobs::kRowShuffled) shuffle_children(d, r, order, host);
            for (u32 i = 0; i < n; ++i) {
                const u32 child = r.children + order[i];
                if (b.running.has(child)) continue;
                if (behavior_try_start(b, d, child, host) && (r.bits & mobs::kRowRunOne)) break;
            }
            return true;
        }
    }
}

// BehaviorControl.tickOrStop
template <class Host>
void behavior_tick_or_stop(Brain& b, const BrainDef& d, u32 row, Host& host) {
    const mobs::BehaviorRow& r = d.rows[row];
    switch (r.shape) {
        case mobs::kShapeBehavior: {
            // "if (!timedOut(timestamp) && canStillUse(...)) tick(...) else doStop(...)"
            const bool timed_out =
                !(r.bits & mobs::kRowNoTimeout) && host.time() > reinterpret_cast<RunState*>(row_state(b, d, row))->end;
            if (!timed_out && host.can_still_use(row))
                host.tick(row);
            else
                behavior_do_stop(b, d, row, host);
            return;
        }
        case mobs::kShapeOneshot:
        case mobs::kShapeTriggers:
        case mobs::kShapeSequence:
            b.running.remove(row);  // OneShot.tickOrStop: "doStop"
            return;
        case mobs::kShapeNothing:
            if (host.time() > reinterpret_cast<RunState*>(row_state(b, d, row))->end) b.running.remove(row);
            return;
        default: {
            // GateBehavior.tickOrStop: its children that run, in its order; with none left running, it stops.
            const u8* order = row_state(b, d, row);
            for (u32 i = 0; i < r.child_count; ++i) {
                const u32 child = r.children + order[i];
                if (b.running.has(child)) behavior_tick_or_stop(b, d, child, host);
            }
            bool any = false;
            for (u32 i = 0; i < r.child_count && !any; ++i) any = b.running.has(r.children + i);
            if (!any) behavior_do_stop(b, d, row, host);
            return;
        }
    }
}

// BehaviorControl.doStop - and what a gate forgets as it stops (exitErasedMemories)
template <class Host>
void behavior_do_stop(Brain& b, const BrainDef& d, u32 row, Host& host) {
    const mobs::BehaviorRow& r = d.rows[row];
    b.running.remove(row);
    if (r.shape == mobs::kShapeBehavior) {
        host.stop(row);
    } else if (r.shape == mobs::kShapeGate) {
        const u8* order = row_state(b, d, row);
        for (u32 i = 0; i < r.child_count; ++i) {
            const u32 child = r.children + order[i];
            if (b.running.has(child)) behavior_do_stop(b, d, child, host);
        }
        for (u32 i = 0; i < r.erased_count; ++i) erase_memory(b, d, d.memory_lists[r.erased + i]);
    }
}

// ---------------------------------------------------------------------------- a tick

// Brain.tick: memories that have run out are forgotten, the sensors whose turn it is look, every behaviour of an
// active activity that does not run tries to start, and every one that runs ticks or stops.
template <class Host>
void brain_tick(Brain& b, const BrainDef& d, Host& host) {
    // forgetOutdatedMemories (MemorySlot.tick: "if (hasValue() && canExpire()) { if (hasExpired()) clear(); else --timeToLive;
    // }")
    if (b.expiring) {
        Memory* slots = memories(b, d);
        for (u64 left = b.expiring; left; left &= left - 1) {
            const u32 slot = static_cast<u32>(std::countr_zero(left));
            if (slots[slot].ttl <= 0) {
                b.present &= ~(1ull << slot), b.expiring &= ~(1ull << slot);
                slots[slot].ttl = kNeverExpires;
            } else {
                --slots[slot].ttl;
            }
        }
    }
    // tickSensors (Sensor.tick: "if (--timeToTick <= 0) { timeToTick = scanRate; ... doTick(level, body); }")
    i16* due = sensor_due(b, d);
    for (u32 i = 0; i < d.sensors.size(); ++i) {
        if (--due[i] > 0) continue;
        due[i] = d.sensors[i].rate;
        host.sense(i);
    }
    // startEachNonRunningBehavior: whether an activity is active is asked where its rows of a priority begin.
    const u32 top = d.type->top;
    bool active = false;
    for (u32 row = 0; row < top; ++row) {
        const mobs::BehaviorRow& r = d.rows[row];
        if (r.bits & mobs::kRowGroup) active = is_active(b, r.activity);
        if (!active || b.running.has(row)) continue;
        behavior_try_start(b, d, row, host);
    }
    // tickEachRunningBehavior: getRunningBehaviors is a list, made before the first of them ticks - of every
    // activity's, the active or not.
    const RowSet running = b.running;
    for (u32 word = 0; word * 64 < top; ++word) {
        u64 left = running.words[word];
        if (top - word * 64 < 64) left &= (1ull << (top - word * 64)) - 1;
        for (; left; left &= left - 1) behavior_tick_or_stop(b, d, word * 64 + static_cast<u32>(std::countr_zero(left)), host);
    }
}

// Brain.stopAll: every behaviour that runs stops, as one whose time is over does.
template <class Host>
void brain_stop_all(Brain& b, const BrainDef& d, Host& host) {
    for (u32 row = 0; row < d.type->top; ++row)
        if (b.running.has(row)) behavior_do_stop(b, d, row, host);
}

}  // namespace ai
