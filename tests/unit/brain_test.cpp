// SPDX-License-Identifier: GPL-3.0-or-later
// The Brain engine (ai/brain.hpp) over rows written here and a host that answers as it is told: what a tick of
// Brain does to memories, sensors, behaviours of each shape and activities (read from the 26.3 jar: Brain,
// MemorySlot, Sensor, Behavior, OneShot, DoNothing, GateBehavior, ShufflingList). The rows of the brains that
// are built are the generator's, and are held to the jar there (tools/mcgen/gen_brains.py).
#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "ai/brain.hpp"

namespace {

namespace mobs = proto::gen::mobs;

// Memories the brain under test has, by the slot each is given: a walk target (0), a look target (1), a flag (2),
// a number (3). HURT_BY is one it has not.
constexpr u32 kWalk = mobs::kMemoryWalkTarget, kLook = mobs::kMemoryLookTarget, kFlag = mobs::kMemoryIsPanicking,
              kCount = mobs::kMemoryGazeCooldownTicks, kAbsent = mobs::kMemoryHurtBy;

constexpr mobs::Condition kConditions[] = {
    {mobs::kMemoryIsPanicking, mobs::kStatusPresent},   // 0: the panic activity's, and row 2's
    {mobs::kMemoryWalkTarget, mobs::kStatusAbsent},     // 1: the gate's
    {mobs::kMemoryLookTarget, mobs::kStatusRegistered}  // 2
};
constexpr unsigned char kMemoryLists[] = {mobs::kMemoryLookTarget};  // what goes with the panic activity
constexpr mobs::ActivityRow kActivityRows[] = {
    {mobs::kActivityCore, 0, 0, 0, 0}, {mobs::kActivityIdle, 0, 0, 0, 0}, {mobs::kActivityPanic, 0, 1, 0, 1}};
constexpr mobs::SensorRow kSensorRows[] = {{0, 20}, {1, 5}};

mobs::BehaviorRow row(u8 shape, u8 activity, u8 priority, u8 bits, u16 conditions = 0, u16 condition_count = 0, u16 min = 0,
                      u16 max = 0, u16 children = 0, u16 child_count = 0, u8 weight = 0, u8 pre = mobs::kPreNone) {
    mobs::BehaviorRow r{};
    r.shape = shape, r.activity = activity, r.priority = priority, r.bits = bits, r.pre = pre;
    r.conditions = conditions, r.condition_count = condition_count, r.min_duration = min, r.max_duration = max;
    r.children = children, r.child_count = child_count, r.weight = weight;
    r.name = "";
    return r;
}

// The rows, as Brain.tick walks them - and the gate's children behind them:
//   0  core 0   a Behavior, 10 to 12 ticks
//   1  idle 0   a one-shot
//   2  panic 0  a Behavior that needs the flag, and never times out
//   3  idle 1   a gate: RunOne, shuffled, while there is no walk target - of 5 (weight 1), 6 (weight 2), 7 (DoNothing)
//   4  core 2   a one-shot of the young alone
const mobs::BehaviorRow kRows[] = {
    row(mobs::kShapeBehavior, mobs::kActivityCore, 0, mobs::kRowGroup, 0, 0, 10, 12),
    row(mobs::kShapeOneshot, mobs::kActivityIdle, 0, mobs::kRowGroup, 2, 1),
    row(mobs::kShapeBehavior, mobs::kActivityPanic, 0, mobs::kRowGroup | mobs::kRowNoTimeout, 0, 1, 5, 5),
    row(mobs::kShapeGate, mobs::kActivityIdle, 1, mobs::kRowGroup | mobs::kRowShuffled | mobs::kRowRunOne, 1, 1, 0, 0, 5, 3),
    row(mobs::kShapeOneshot, mobs::kActivityCore, 2, mobs::kRowGroup, 0, 0, 0, 0, 0, 0, 0, mobs::kPreBaby),
    row(mobs::kShapeOneshot, mobs::kActivityIdle, 1, mobs::kRowChild, 0, 0, 0, 0, 0, 0, 1),
    row(mobs::kShapeBehavior, mobs::kActivityIdle, 1, mobs::kRowChild, 0, 0, 3, 3, 0, 0, 2),
    row(mobs::kShapeNothing, mobs::kActivityIdle, 1, mobs::kRowChild, 0, 0, 30, 60, 0, 0, 1),
};
constexpr u32 kRowCount = 8, kTop = 5;

struct Fixture {
    mobs::Brain type{};
    ai::BrainDef def{};
    u16 row_state[kRowCount]{};
    alignas(8) u8 storage[1024]{};
    Fixture() {
        type.row_count = kRowCount, type.top = kTop, type.sensor_count = 2, type.activity_count = 3, type.memory_count = 4;
        type.update[0] = mobs::kActivityPanic, type.update[1] = mobs::kActivityIdle, type.update_count = 2;
        for (unsigned char& slot : type.slot_of) slot = mobs::kNoSlot;
        type.slot_of[kWalk] = 0, type.slot_of[kLook] = 1, type.slot_of[kFlag] = 2, type.slot_of[kCount] = 3;
        def.type = &type;
        def.rows = kRows, def.sensors = kSensorRows, def.activities = kActivityRows;
        def.conditions = kConditions, def.memory_lists = kMemoryLists;
        usize at = (sizeof(ai::Brain) + 7u) & ~usize{7};
        def.sensors_at = static_cast<u16>(at);
        at += 8;
        def.memories_at = static_cast<u16>(at);
        at += 4 * sizeof(ai::Memory);
        for (u32 r = 0; r < kRowCount; ++r) row_state[r] = static_cast<u16>(at), at += 16;
        def.row_state = row_state;
        def.size = static_cast<u16>(at);
        EXPECT_LE(at, sizeof storage);
    }
    ai::Brain& brain() { return *reinterpret_cast<ai::Brain*>(storage); }
};

// Whose brain it is: it answers what the test told it to, and writes down what it was asked to do.
struct Host {
    std::vector<std::string> log;
    std::vector<u32> ints;      // what nextInt answers, in turn (then 0)
    std::vector<float> floats;  // ...and nextFloat (then 0.5)
    usize int_at = 0, float_at = 0;
    i64 now = 100;
    bool baby = false;
    bool hears_sensors = false;  // (whether a sensor's turn is written down)
    bool starts[kRowCount] = {true, true, true, true, true, true, true, true};
    bool goes_on[kRowCount] = {true, true, true, true, true, true, true, true};
    bool pre(u32 r) { return kRows[r].pre == mobs::kPreBaby ? baby : !baby; }
    bool trigger(u32 r) {
        if (starts[r]) log.push_back("trigger " + std::to_string(r));
        return starts[r];
    }
    bool can_start(u32 r) { return starts[r]; }
    void start(u32 r) { log.push_back("start " + std::to_string(r)); }
    bool can_still_use(u32 r) { return goes_on[r]; }
    void tick(u32 r) { log.push_back("tick " + std::to_string(r)); }
    void stop(u32 r) { log.push_back("stop " + std::to_string(r)); }
    void sense(u32 i) {
        if (hears_sensors) log.push_back("sense " + std::to_string(i));
    }
    u32 next_int(u32 bound) { return int_at < ints.size() ? ints[int_at++] % bound : 0; }
    float next_float() { return float_at < floats.size() ? floats[float_at++] : 0.5f; }
    i64 time() const { return now; }
    usize count(const std::string& what) const { return static_cast<usize>(std::count(log.begin(), log.end(), what)); }
};

void tick(Fixture& f, Host& h) {
    ai::brain_tick(f.brain(), f.def, h);
    ++h.now;
}

}  // namespace

// Brain's constructor: the sensors begin somewhere in their turn, nothing runs, and it is idle.
TEST(Brain, IsMadeIdleWithItsSensorsSpread) {
    Fixture f;
    Host h;
    h.hears_sensors = true;
    h.ints = {7, 3};
    ai::brain_init(f.brain(), f.def, 0, h);
    EXPECT_EQ(f.brain().running, 0u);
    EXPECT_TRUE(ai::is_active(f.brain(), mobs::kActivityCore));
    EXPECT_TRUE(ai::is_active(f.brain(), mobs::kActivityIdle));
    EXPECT_FALSE(ai::is_active(f.brain(), mobs::kActivityPanic));
    EXPECT_EQ(ai::active_non_core(f.brain()), mobs::kActivityIdle);
    // Sensor.tick: "if (--timeToTick <= 0)" - one made with 7 looks in its seventh tick, then every twentieth.
    for (i32 t = 1; t <= 30; ++t) {
        h.log.clear();
        tick(f, h);
        EXPECT_EQ(h.count("sense 0"), (t == 7 || t == 27) ? 1u : 0u) << t;
        EXPECT_EQ(h.count("sense 1"), (t == 3 || (t > 3 && (t - 3) % 5 == 0)) ? 1u : 0u) << t;
    }
    // (One made with 0 looks in its first tick: "--0 <= 0".)
    Fixture g;
    Host first;
    first.hears_sensors = true;
    ai::brain_init(g.brain(), g.def, 0, first);
    tick(g, first);
    EXPECT_EQ(first.count("sense 0"), 1u);
    EXPECT_EQ(first.count("sense 1"), 1u);
}

// MemorySlot, and Brain's questions of it.
TEST(Brain, MemoriesAreKeptAndRunOut) {
    Fixture f;
    Host h;
    ai::brain_init(f.brain(), f.def, 0, h);
    ai::Brain& b = f.brain();
    EXPECT_FALSE(ai::has_memory(b, f.def, kFlag));
    EXPECT_TRUE(ai::check_memory(b, f.def, kFlag, mobs::kStatusAbsent));
    EXPECT_TRUE(ai::check_memory(b, f.def, kFlag, mobs::kStatusRegistered));
    EXPECT_FALSE(ai::check_memory(b, f.def, kFlag, mobs::kStatusPresent));
    EXPECT_EQ(ai::time_until_expiry(b, f.def, kFlag), ai::kNeverExpires);
    // A memory type the brain has not: nothing is kept, and whatever is asked of it the answer is no.
    ai::set_flag(b, f.def, kAbsent, true);
    EXPECT_FALSE(ai::has_memory(b, f.def, kAbsent));
    for (const u32 status : {u32{mobs::kStatusPresent}, u32{mobs::kStatusAbsent}, u32{mobs::kStatusRegistered}})
        EXPECT_FALSE(ai::check_memory(b, f.def, kAbsent, status));
    EXPECT_EQ(ai::memory_of(b, f.def, kAbsent), nullptr);
    // One that runs out: MemorySlot.tick takes a tick off it while it has any, and forgets it in the tick after
    // it had none - set for 2, it is there for three ticks of the brain.
    h.starts[2] = false;
    ai::set_flag(b, f.def, kFlag, true, 2);
    ai::set_number(b, f.def, kCount, 7);
    EXPECT_EQ(ai::time_until_expiry(b, f.def, kFlag), 2);
    tick(f, h);
    EXPECT_EQ(ai::time_until_expiry(b, f.def, kFlag), 1);
    tick(f, h);
    EXPECT_EQ(ai::time_until_expiry(b, f.def, kFlag), 0);
    EXPECT_TRUE(ai::has_memory(b, f.def, kFlag));
    tick(f, h);
    EXPECT_FALSE(ai::has_memory(b, f.def, kFlag));
    EXPECT_EQ(ai::time_until_expiry(b, f.def, kFlag), ai::kNeverExpires);
    // ...and one that does not is there until it is erased.
    ASSERT_NE(ai::memory_of(b, f.def, kCount), nullptr);
    EXPECT_EQ(ai::memory_of(b, f.def, kCount)->v.number, 7);
    ai::erase_memory(b, f.def, kCount);
    EXPECT_FALSE(ai::has_memory(b, f.def, kCount));
    // Set again without a time, one that ran out stays.
    ai::set_flag(b, f.def, kFlag, true, 1);
    ai::set_flag(b, f.def, kFlag, true);
    for (i32 i = 0; i < 5; ++i) tick(f, h);
    EXPECT_TRUE(ai::has_memory(b, f.def, kFlag));
}

// Behavior: it runs for a time that is drawn, ticks from the tick it started in, and stops when its time is
// over or it cannot go on.
TEST(Brain, ABehaviorRunsForItsTimeThenStops) {
    Fixture f;
    Host h;
    ai::brain_init(f.brain(), f.def, 0, h);
    for (u32 r = 1; r < kRowCount; ++r) h.starts[r] = false;
    h.ints = {2};  // "minDuration + nextInt(maxDuration + 1 - minDuration)": 10 + 2
    tick(f, h);    // (at 100: its end is 112)
    EXPECT_EQ(h.log, (std::vector<std::string>{"start 0", "tick 0"}));
    for (i32 i = 0; i < 12; ++i) tick(f, h);  // 101 .. 112: "timestamp > endTimestamp" is no
    EXPECT_EQ(h.count("tick 0"), 13u);
    EXPECT_EQ(h.count("stop 0"), 0u);
    h.starts[0] = false;
    tick(f, h);  // 113: over
    EXPECT_EQ(h.count("stop 0"), 1u);
    EXPECT_EQ(f.brain().running & 1, 0u);
    // One that cannot go on stops at once - and may start again in the tick after.
    h.log.clear();
    h.starts[0] = true;
    tick(f, h);
    h.goes_on[0] = false;
    tick(f, h);
    EXPECT_EQ(h.log, (std::vector<std::string>{"start 0", "tick 0", "stop 0"}));
    tick(f, h);
    EXPECT_EQ(h.log, (std::vector<std::string>{"start 0", "tick 0", "stop 0", "start 0", "stop 0"}));
}

// A one-shot runs for the rest of the tick it triggered in: it is asked again every tick. Its memories are asked
// first - of one it only needs registered, whether it is there does not matter - and its predicate before those.
TEST(Brain, AOneShotIsAskedEveryTick) {
    Fixture f;
    Host h;
    ai::brain_init(f.brain(), f.def, 0, h);
    h.starts[0] = h.starts[6] = false;  // (of the gate's children, the one-shot is the one that starts)
    tick(f, h);
    tick(f, h);
    EXPECT_EQ(h.count("trigger 1"), 2u);
    EXPECT_EQ(h.count("trigger 5"), 2u);
    EXPECT_EQ(f.brain().running, 0u);
    // Row 4 is the young's alone (BehaviorBuilder.triggerIf).
    EXPECT_EQ(h.count("trigger 4"), 0u);
    h.baby = true;
    tick(f, h);
    EXPECT_EQ(h.count("trigger 4"), 1u);
}

// GateBehavior as it is made in full, with OrderPolicy.ORDERED and RunningPolicy.TRY_ALL (a frog's in water): each of its
// children is tried, in the order they were given in and with no draw for it - the first that starts keeps none of the
// others from it -, and none again before all of them have stopped.
TEST(Brain, AGateMayTryAllOfItsChildren) {
    Fixture f;
    Host h;
    ai::brain_init(f.brain(), f.def, 0, h);
    mobs::BehaviorRow rows[kRowCount];
    std::copy(std::begin(kRows), std::end(kRows), rows);
    rows[3].bits = mobs::kRowGroup;
    f.def.rows = rows;
    ai::Brain& b = f.brain();
    h.starts[0] = h.starts[1] = false;
    h.floats = {0.9f, 0.1f, 0.5f};
    tick(f, h);
    EXPECT_EQ(h.log, (std::vector<std::string>{"trigger 5", "start 6", "tick 6"}));
    EXPECT_EQ(h.float_at, 0u);
    EXPECT_NE(b.running >> 3 & 1, 0u);
    EXPECT_NE(b.running >> 7 & 1, 0u);  // (DoNothing, for thirty ticks)
    for (i32 i = 0; i < 30; ++i) tick(f, h);
    EXPECT_EQ(h.count("trigger 5"), 1u);
    EXPECT_EQ(h.count("start 6"), 1u);
    EXPECT_EQ(h.count("stop 6"), 1u);
    tick(f, h);  // (that is over, and with it the gate)
    EXPECT_EQ(b.running, 0u);
    tick(f, h);
    EXPECT_EQ(h.count("trigger 5"), 2u);
    EXPECT_EQ(h.count("start 6"), 2u);
}

// A memory that says no more than that it is there (Unit), and a list of whom a frog could not get to (ai::HandleList,
// ShootTongue.addUnreachableTargetToMemory): five, the oldest of which goes for a sixth, and nobody twice.
TEST(Brain, AUnitIsThereAndAListForgetsItsOldest) {
    Fixture f;
    Host h;
    ai::brain_init(f.brain(), f.def, 0, h);
    ai::Brain& b = f.brain();
    EXPECT_FALSE(ai::has_memory(b, f.def, kCount));
    ai::set_unit(b, f.def, kCount);
    ai::set_unit(b, f.def, kAbsent);
    EXPECT_TRUE(ai::check_memory(b, f.def, kCount, mobs::kStatusPresent));
    EXPECT_FALSE(ai::has_memory(b, f.def, kAbsent));
    EXPECT_EQ(ai::time_until_expiry(b, f.def, kCount), ai::kNeverExpires);
    for (i32 i = 0; i < 40; ++i) tick(f, h);
    EXPECT_TRUE(ai::has_memory(b, f.def, kCount));
    ai::erase_memory(b, f.def, kCount);
    EXPECT_FALSE(ai::has_memory(b, f.def, kCount));

    ai::HandleList list{};
    const auto holds = [&] { return std::vector<u64>(list.items, list.items + list.count); };
    EXPECT_FALSE(list.contains(0));
    for (u64 handle = 11; handle <= 15; ++handle) list.add(handle);
    list.add(13);
    EXPECT_EQ(holds(), (std::vector<u64>{11, 12, 13, 14, 15}));
    list.add(16);
    EXPECT_EQ(holds(), (std::vector<u64>{12, 13, 14, 15, 16}));
    EXPECT_FALSE(list.contains(11));
    EXPECT_TRUE(list.contains(16));
    list.add(11);
    EXPECT_EQ(holds(), (std::vector<u64>{13, 14, 15, 16, 11}));
}

// Activities: the first of a list whose memories are as it needs them is the active one beside the core's; what
// goes with the one that was is forgotten; a behaviour of an activity that is not active does not start - but
// one that runs goes on.
TEST(Brain, ActivitiesChooseWhatStarts) {
    Fixture f;
    Host h;
    ai::brain_init(f.brain(), f.def, 0, h);
    ai::Brain& b = f.brain();
    h.starts[0] = h.starts[1] = h.starts[3] = false;
    const std::span<const unsigned char> order{f.type.update, f.type.update_count};
    ai::set_active_to_first_valid(b, f.def, order);
    EXPECT_EQ(ai::active_non_core(b), mobs::kActivityIdle);
    tick(f, h);
    EXPECT_EQ(h.count("start 2"), 0u);  // (panic is not active - and its flag is not there)
    ai::set_flag(b, f.def, kFlag, true);
    tick(f, h);
    EXPECT_EQ(h.count("start 2"), 0u);  // (...and the flag alone does not start what is of another activity)
    ai::set_active_to_first_valid(b, f.def, order);
    EXPECT_EQ(ai::active_non_core(b), mobs::kActivityPanic);
    EXPECT_FALSE(ai::is_active(b, mobs::kActivityIdle));
    tick(f, h);
    EXPECT_EQ(h.count("start 2"), 1u);
    // Back to idle: what goes with panic - the look target - is forgotten, and row 2 runs on (it never times out).
    ai::set_memory(b, f.def, kLook);
    ai::erase_memory(b, f.def, kFlag);
    ai::set_active_to_first_valid(b, f.def, order);
    EXPECT_EQ(ai::active_non_core(b), mobs::kActivityIdle);
    EXPECT_FALSE(ai::has_memory(b, f.def, kLook));
    const usize ticked = h.count("tick 2");
    for (i32 i = 0; i < 20; ++i) tick(f, h);
    EXPECT_EQ(h.count("tick 2"), ticked + 20);
    EXPECT_EQ(h.count("stop 2"), 0u);
    // The activities as a HashSet of them is walked: by the bucket of each name's hash (core 1, idle 5, panic 15).
    unsigned char in_order[mobs::kActivities];
    ASSERT_EQ(ai::active_in_order(b, in_order), 2u);
    EXPECT_EQ(in_order[0], mobs::kActivityCore);
    EXPECT_EQ(in_order[1], mobs::kActivityIdle);
}

// GateBehavior as RunOne: its children are shuffled each time it starts - each draws "-pow(nextFloat(), 1 /
// weight)" and they are sorted by it, in an order that stays between starts - and the first that starts is the
// one that runs; with none of them running it stops.
TEST(Brain, AGateRunsOneOfItsChildren) {
    Fixture f;
    Host h;
    ai::brain_init(f.brain(), f.def, 0, h);
    ai::Brain& b = f.brain();
    h.starts[0] = h.starts[1] = false;
    // Children 5, 6, 7 draw 0.9, 0.25, 0.1: -0.9, -sqrt(0.25) = -0.5, -0.1 - the order is 5, 6, 7.
    h.floats = {0.9f, 0.25f, 0.1f};
    tick(f, h);
    EXPECT_EQ(h.count("trigger 5"), 1u);
    EXPECT_EQ(h.count("start 6"), 0u);
    // (The one-shot ran out with the tick: the gate has nothing running, and stops.)
    EXPECT_EQ(b.running, 0u);
    // 0.1, 0.81, 0.5: -0.1, -0.9, -0.5 - the order is 6, 7, 5; 6 is a Behavior of three ticks.
    h.floats = {0.9f, 0.25f, 0.1f, 0.1f, 0.81f, 0.5f};
    h.log.clear();
    tick(f, h);
    EXPECT_EQ(h.log, (std::vector<std::string>{"start 6", "tick 6"}));
    EXPECT_NE(b.running >> 3 & 1, 0u);
    EXPECT_NE(b.running >> 6 & 1, 0u);
    // While it runs the gate is not asked again; with a walk target it would not start - but it goes on.
    ai::set_memory(b, f.def, kWalk);
    tick(f, h);
    tick(f, h);
    tick(f, h);
    EXPECT_EQ(h.count("tick 6"), 4u);
    tick(f, h);  // (its three ticks are over)
    EXPECT_EQ(h.count("stop 6"), 1u);
    EXPECT_EQ(b.running, 0u);
    h.log.clear();
    tick(f, h);
    EXPECT_TRUE(h.log.empty());  // (a walk target: its entry condition says no)
    // DoNothing runs for a time that is drawn, and nothing is asked of anybody: with 5 and 6 unwilling, the gate
    // starts 7 - for "30 + nextInt(31)" ticks.
    ai::erase_memory(b, f.def, kWalk);
    h.starts[5] = h.starts[6] = false;
    h.ints = {4};
    h.int_at = 0;
    tick(f, h);
    EXPECT_NE(b.running >> 7 & 1, 0u);
    for (i32 i = 0; i < 34; ++i) tick(f, h);
    EXPECT_NE(b.running >> 7 & 1, 0u);
    tick(f, h);
    EXPECT_EQ(b.running >> 7 & 1, 0u);
    EXPECT_TRUE(h.log.empty());
}

// A memory that keeps a place, and one of an entity whose place is asked for also once it is gone (ai::Remembered):
// whoever asks only who that is finds the handle where every memory of an entity has it.
TEST(Brain, APlaceAndWhoWasWhereAreKept) {
    Fixture f;
    Host h;
    ai::brain_init(f.brain(), f.def, 0, h);
    ai::Brain& b = f.brain();
    ai::set_pos(b, f.def, kWalk, {-3, -60, 12});
    ASSERT_NE(ai::memory_of(b, f.def, kWalk), nullptr);
    EXPECT_EQ(ai::memory_of(b, f.def, kWalk)->v.pos.x, -3);
    EXPECT_EQ(ai::memory_of(b, f.def, kWalk)->v.pos.y, -60);
    EXPECT_EQ(ai::memory_of(b, f.def, kWalk)->v.pos.z, 12);
    EXPECT_EQ(ai::time_until_expiry(b, f.def, kWalk), ai::kNeverExpires);
    ai::set_remembered(b, f.def, kLook, {77, {1.5, -60.0, 2.5}}, 100);
    ASSERT_NE(ai::memory_of(b, f.def, kLook), nullptr);
    EXPECT_EQ(ai::memory_of(b, f.def, kLook)->v.entity, 77u);
    EXPECT_EQ(ai::memory_of(b, f.def, kLook)->v.who.at[2], 2.5);
    EXPECT_EQ(ai::time_until_expiry(b, f.def, kLook), 100);
    // (A brain that has no such memory keeps nothing.)
    ai::set_remembered(b, f.def, kAbsent, {77, {}});
    EXPECT_EQ(ai::memory_of(b, f.def, kAbsent), nullptr);
}

// A memory that lists places (SNIFFER_EXPLORED_POSITIONS: a List<GlobalPos>). Sniffer.storeExploredPosition puts the
// new one first and keeps twenty of those there were: twenty-one, and no more.
TEST(Brain, PlacesAreListedTheLastOneFirst) {
    constexpr u32 kPlaces = mobs::kMemorySnifferExploredPositions;
    ASSERT_EQ(mobs::kMemoryValue[kPlaces], mobs::kValuePlaces);
    ASSERT_NE(mobs::kMemorySaved >> kPlaces & 1, 0u);
    Fixture f;
    f.type.slot_of[kCount] = mobs::kNoSlot, f.type.slot_of[kPlaces] = 3;
    Host h;
    ai::brain_init(f.brain(), f.def, 0, h);
    ai::Brain& b = f.brain();
    EXPECT_TRUE(ai::places_of(b, f.def, kPlaces).empty());
    for (i32 i = 0; i < 25; ++i) ai::remember_place(b, f.def, kPlaces, {{i, -61, -i}, 1});
    std::span<const ai::Place> known = ai::places_of(b, f.def, kPlaces);
    ASSERT_EQ(known.size(), 21u);
    for (i32 i = 0; i < 21; ++i) EXPECT_EQ(known[static_cast<usize>(i)], (ai::Place{{24 - i, -61, i - 24}, 1})) << i;
    EXPECT_NE(known[0], (ai::Place{{24, -61, -24}, 0})) << "the same block of another dimension is another place";
    // Forgotten, it lists none - and what is remembered after that is the first of a new list.
    ai::erase_memory(b, f.def, kPlaces);
    EXPECT_TRUE(ai::places_of(b, f.def, kPlaces).empty());
    ai::remember_place(b, f.def, kPlaces, {{7, 8, 9}, 0});
    ASSERT_EQ(ai::places_of(b, f.def, kPlaces).size(), 1u);
    // What a tag lists is as many as that, the first of them; "setMemory" of an empty list is "eraseMemory".
    const std::vector<ai::Place> many(300, ai::Place{{1, 2, 3}, 2});
    ai::set_places(b, f.def, kPlaces, many, 40);
    EXPECT_EQ(ai::places_of(b, f.def, kPlaces).size(), 21u);
    EXPECT_EQ(ai::time_until_expiry(b, f.def, kPlaces), 40);
    ai::set_places(b, f.def, kPlaces, {});
    EXPECT_FALSE(ai::has_memory(b, f.def, kPlaces));
    // A brain that has no such memory keeps nothing.
    ai::free_lists(b, f.def);
    EXPECT_EQ(ai::memories(b, f.def)[3].v.places.items, nullptr);
    f.type.slot_of[kPlaces] = mobs::kNoSlot;
    ai::remember_place(b, f.def, kPlaces, {{7, 8, 9}, 0});
    EXPECT_TRUE(ai::places_of(b, f.def, kPlaces).empty());
}
