// SPDX-License-Identifier: GPL-3.0-or-later
// Scheduled ticks: "tick the block at this position, so many game ticks from now".
//
// A port of vanilla's LevelTicks / LevelChunkTicks / ScheduledTick / SavedTick (26.3). What it
// has to get right is the ORDER ticks run in - redstone, and everything built out of it, is made
// of that order:
//
//   * a chunk holds its own ticks, by (game time due, priority, order of scheduling)
//                                                                  [ScheduledTick.DRAIN_ORDER]
//   * one tick per position and type at a time; a second is dropped
//                                                                  [LevelChunkTicks.ticksPerPosition]
//   * each game tick, the due ticks of the chunks that tick are merged, chunk against chunk, by
//     (priority, order of scheduling) of what each has next        [INTRA_TICK_DRAIN_ORDER]
//     Ticks that are overdue - their chunk did not tick for a while - come out in an order no
//     single sort gives: collect() is LevelTicks.drainContainers, step for step.
//   * at most 65536 a game tick; the rest stay due                 [ServerLevel.tick]
//   * a chunk is saved with its ticks as delays, and one that comes back counts them again from
//     the moment it first ticks                                    [SavedTick, LevelChunk.unpackTicks]
//
// What is ours is the storage. Vanilla has a PriorityQueue of objects and a hash set of objects
// per chunk, and walks a hash map of every chunk that holds a tick once a game tick. Here a tick
// is 24 bytes in a flat binary heap, the "one per position" set is a flat table of 32-bit keys,
// and the chunks that hold ticks are two parallel arrays - when each is next due, and which it
// is - so that the pass over them reads eight bytes a chunk and touches a chunk only when it is due.
//
// A level has two of these lists - the blocks' and the fluids' (ServerLevel.blockTicks, fluidTicks)
// - and a chunk a container for each (Chunk::block_ticks, fluid_ticks): a LevelTicks is told which
// of the two is its own. Vanilla numbers the ticks of both lists from one counter
// (Level.nextSubTickCount); here each list counts for itself, which orders the ticks of a list
// the same way - the number is only ever compared with another of the same list.
//
// Tick thread only.
#pragma once

#include <span>
#include <vector>

#include "base/buf.hpp"
#include "world/chunk.hpp"
#include "world/older.hpp"

namespace world {

// The types of the fluids' list: a fluid's id in BuiltInRegistries.FLUID - empty, water, lava. A
// source and its flow are one type: a cell of either has one tick, and a tick that a source asked for
// is that of the flow it has become (ServerLevel.tickFluid: FluidState.is(type)).
inline constexpr u32 kFluidTickTypes = fluid::kCount;

// TickPriority: EXTREMELY_HIGH (-3) .. EXTREMELY_LOW (3).
inline constexpr i32 kTickPriorityMin = -3, kTickPriorityMax = 3, kTickPriorityNormal = 0;

struct ScheduledTick {
    i64 trigger;  // ScheduledTick.triggerTick: the game time it is due at (in ChunkTicks::saved: its delay). Signed, as
                  // vanilla's: a tick that was overdue when it was saved may be due before the time a server starts at.
    u64 order;    // priority above subTickOrder, both biased to be unsigned: INTRA_TICK_DRAIN_ORDER is `<` on this
    u32 what;     // type << 20 | (y - min y) << 8 | z << 4 | x, x and z inside the chunk (LevelTicks::pack)
    u32 unused;
};
static_assert(sizeof(ScheduledTick) == 24);

// LevelChunkTicks: the ticks of one chunk. Made when the chunk gets its first tick.
struct ChunkTicks {
    static constexpr u32 kNone = ~0u;
    ScheduledTick* heap = nullptr;  // a binary min-heap by (trigger, order)
    u32 n = 0, cap = 0;
    ScheduledTick* saved = nullptr;  // pendingTicks: as they were loaded, in the file's order
    u32 saved_n = 0;
    u32* set = nullptr;  // ticksPerPosition: `what` of every tick in heap and saved; open addressing
    u32 set_cap = 0, set_n = 0;
    u32 slot = kNone;  // LevelTicks: its place among the chunks whose heap holds a tick
};

// How a chunk's bytes have them: u8 version, u32 count, then count x (u32 what, i32 delay, i8 priority). Version 1 has nine bits
// for the height and the type behind them (type << 17), which is what every world up to 512 blocks is written with; version 2,
// of what is taller, has `what` as it is above: twelve bits for the height. Either is read whatever the height is.
constexpr bool ticks_need_height(u32 sections) { return sections > 32; }

// Whether `bytes` are the scheduled ticks of a chunk (LevelTicks::write) in a dimension of this
// many types and this height - or nothing at all. What a worker asks before it hands a chunk on.
bool ticks_valid(std::span<const u8> bytes, u32 types, u32 height);

// A tick as a chunk is saved with it, from somewhere else than a world: an imported chunk's
// (SavedTick: what, where in the chunk, the game ticks until it is due, its priority).
struct SavedTick {
    u32 type;
    u8 x, z;  // in the chunk
    u32 y;    // from the bottom of the world
    i32 delay;
    i8 priority;
};
// ...and a chunk's worth of them in the form LevelTicks::write gives, appended to `out`: in the
// order they are handed in, which is the order they will run in where nothing else decides. `high`: ticks_need_height.
void write_saved_ticks(std::span<const SavedTick> ticks, base::ByteBuf& out, bool high = false);
// The ticks of a chunk that an older version wrote, before anybody has asked whether they are any: the block or the fluid of each
// as it is numbered now, in place. Two that were of a fluid and of its flow are of one afterwards, and where both stand in one
// place the first counts (LevelTicks::read). A number that never was one is none of now either.
void retype_saved_ticks(std::span<u8> bytes, const older::Numbers& old, older::Kind kind);
// The ticks of a chunk of `height` blocks that ticks_valid() passed, each `up` blocks higher (or lower), and those that are in
// none of `new_height` blocks then left out: of a world whose dimension begins elsewhere now, or ends.
void move_saved_ticks(std::span<const u8> bytes, i32 up, u32 new_height, base::ByteBuf& out);

class LevelTicks {
  public:
    struct Due {
        i32 x, y, z;
        u32 type;
        u64 order = 0;  // ScheduledTick::order: for who copies it before it has run (area)
    };
    static constexpr u32 kMaxPerTick = 65536;

    // `types`: one more than the largest type id (a block id, or a fluid id); `min_y`, `height`:
    // of the dimension; `slot`: which of a chunk's containers holds this list's ticks.
    LevelTicks(u32 types, i32 min_y, u32 height, ChunkTicks* Chunk::* slot = &Chunk::block_ticks)
        : types_(types), min_y_(min_y), height_(height), slot_(slot) {}
    LevelTicks(const LevelTicks&) = delete;
    LevelTicks& operator=(const LevelTicks&) = delete;

    // LevelAccessor.scheduleTick: a tick of `type` at (x, y, z), due at game time `trigger`. Nothing
    // happens if the chunk already holds one for that position and type.
    void schedule(Chunk& c, i32 x, i32 y, i32 z, u32 type, i64 trigger, i32 priority = kTickPriorityNormal);
    // LevelTickAccess.hasScheduledTick
    bool has(const Chunk& c, i32 x, i32 y, i32 z, u32 type) const;
    // LevelTickAccess.willTickThisTick: collected for this game tick and not run yet.
    bool will_tick(i32 x, i32 y, i32 z, u32 type);

    // LevelTicks.tick, its first half (collectTicks): what is due at game time `now` in the chunks
    // that tick blocks (Chunk::block_ticking), in the order it is to run in...
    void collect(i64 now, u32 max = kMaxPerTick);
    // ...its second (runCollectedTicks): the next of them, false when there is none left. A tick
    // that is scheduled while these run waits for the next collect(), however soon it is due.
    bool next(Due& out) {
        if (run_head_ == run_.size()) return false;
        out = run_[run_head_++];
        return true;
    }
    // ...and its end (cleanupAfterTick).
    void finish() {
        run_.clear();
        run_head_ = 0;
        index_built_ = false;
    }

    // LevelTicks.copyAreaFrom, in two halves - for the ticks may go into another dimension's list. area: those of the box, both
    // ends in it, that wait - in the chunks `chunks` names, one call each - and those that run in this tick, whether they have by
    // now or not (alreadyRunThisTick, toRunThisTick), as so many ticks from `now`. add_copied: one of them, `dx, dy, dz` from
    // where it was: "((subTickOrder - minSubTick) + maxSubTick) + 1" - so they come in the order they had, all behind the last of
    // them, and ahead of what has been scheduled since. `least`, `most`: of the `sub` of all that were copied.
    struct Copied {
        i32 x, y, z;
        u32 type;
        i64 delay;
        i32 priority;
        i64 sub;
    };
    void running_in(const i32 lo[3], const i32 hi[3], std::vector<Copied>& out) const;
    void waiting_in(const Chunk& c, const i32 lo[3], const i32 hi[3], i64 now, std::vector<Copied>& out) const;
    void add_copied(Chunk& c, i32 x, i32 y, i32 z, const Copied& tick, i64 now, i64 least, i64 most);

    // LevelTicks.clearArea, likewise in two halves: the ticks of the box, both ends in it, that wait in a chunk, and those of
    // this tick, are gone.
    void clear_waiting(Chunk& c, const i32 lo[3], const i32 hi[3]);
    void clear_running(const i32 lo[3], const i32 hi[3]);

    // LevelChunk.unpackTicks: the ticks a chunk was loaded with become due `delay` game ticks from
    // `now`, in the order they were saved in - before everything scheduled since the server started.
    void unpack(Chunk& c, i64 now);
    // The chunk leaves the world (LevelTicks.removeContainer): its ticks go with it.
    void release(Chunk& c);
    // How many ticks wait, anywhere (LevelTicks.count).
    u64 count() const { return count_; }

    // ---- as bytes (world/chunk_io.hpp)
    // LevelChunkTicks.pack: what was loaded and never unpacked as it is, then the rest in the order
    // it was scheduled in, each with the game ticks left until it is due. `high`: ticks_need_height.
    static void write(const ChunkTicks* t, i64 now, base::ByteBuf& out, bool high = false);
    // The ticks of a chunk that has just been adopted, from bytes that ticks_valid() passed.
    void read(Chunk& c, std::span<const u8> bytes);

    static constexpr u32 kTypeShift = 20, kHeightMask = 4095;  // (as many blocks as a world is high at the most)
    static_assert(state::kBlockCount < (1u << (32 - kTypeShift)) - 1 && kMostSections * 16 <= kHeightMask + 1);
    ALWAYS_INLINE u32 pack(i32 x, i32 y, i32 z, u32 type) const {
        return type << kTypeShift | static_cast<u32>(y - min_y_) << 8 | static_cast<u32>(z & 15) << 4 | static_cast<u32>(x & 15);
    }

  private:
    static constexpr u64 kSubTickBias = 1ull << 60;
    static u64 order_of(i32 priority, i64 sub_tick) {
        return static_cast<u64>(priority - kTickPriorityMin) << 61 | (static_cast<u64>(sub_tick) + kSubTickBias);
    }
    static i32 priority_of(u64 order) { return static_cast<i32>(order >> 61) + kTickPriorityMin; }
    static i64 sub_tick_of(u64 order) { return static_cast<i64>((order & ((1ull << 61) - 1)) - kSubTickBias); }
    ChunkTicks& container(Chunk& c);
    void push(Chunk& c, ChunkTicks& t, const ScheduledTick& tick);
    ScheduledTick pop(Chunk& c, ChunkTicks& t);
    void list(Chunk& c, ChunkTicks& t);
    void unlist(ChunkTicks& t);
    Due due_of(const Chunk& c, const ScheduledTick& tick) const {
        return {c.x * 16 + static_cast<i32>(tick.what & 15), min_y_ + static_cast<i32>((tick.what >> 8) & kHeightMask),
                c.z * 16 + static_cast<i32>((tick.what >> 4) & 15), tick.what >> kTypeShift, tick.order};
    }

    u32 types_;
    i32 min_y_;
    u32 height_;
    ChunkTicks* Chunk::* slot_;
    i64 sub_tick_ = 0;  // Level.subTickCount, of this list alone (see the top of the file)
    u64 count_ = 0;
    // LevelTicks.nextTickForContainer, as two columns: the chunks whose heap holds a tick, and for
    // each a game time not after its first one.
    std::vector<i64> next_;
    std::vector<Chunk*> chunks_;
    std::vector<Chunk*> queue_;  // containersToTick: a heap by what each chunk has next
    std::vector<Due> run_;       // toRunThisTick
    usize run_head_ = 0;
    // toRunThisTickSet, made when first asked for: run_ indices by a hash of the tick.
    std::vector<u32> index_;
    bool index_built_ = false;
};

}  // namespace world
