// SPDX-License-Identifier: GPL-3.0-or-later
// Workers: threads for what must not run on a tick thread - reading and writing files,
// inflating and deflating, generating a chunk.
//
// A WorkerPool is the threads. A Workers is one owner's way to them - its port: the thread that
// calls submit and poll (a game's tick thread, the hub) and no other. Like every other pair of
// threads here they share nothing mutable: between an owner and each worker there is an SPSC ring
// of tasks going in and one coming back (base/spsc.hpp). A task is a small record with two
// functions: `work` runs on a worker, `done` runs back on the owner's thread from poll(), with
// whatever `work` left in the record. What a task points at belongs to the task while it is out:
// the owner does not touch it between submit() and done().
//
// One pool for every owner (docs/conventions/dimensions.md, "Rings"): the number of threads that
// can crowd a tick is the machine's, however many dimensions generate at once. A worker goes round
// its owners' rings, a task from each in turn, so that no owner's tasks stand behind all of
// another's.
//
// A task goes to the worker with the least outstanding work, by the weights the owners give - one
// queue per worker means a short task can stand behind a long one, and this keeps that rare. What
// an owner has out with a worker is a count of its own that the other owners may read, as
// Reactor::sockets() is read by whoever asks. A task that takes tens of milliseconds - chunks to
// generate, a region to write - is said to be long (submit_long), and the last worker of a pool is
// never given one: what is short finds it free, or at something as short. (The longest of those are
// the steps of a search, `/locate`: five milliseconds, and the end of a ring. An import, which gives
// every worker whole regions to read, is over before anybody can join.) The others are there for the
// long ones, and give way to every other thread of the machine (set_thread_background): there may be
// as many of them as it has processors, and a tick that is due runs when it is due.
//
// What gives way takes longer on a machine that is busy with other things, and so does whoever waits
// for it - a tick that cannot go on without a chunk (world::Dimension::load) among them.
//
// Workers(0) has no threads: submit() runs the work at once, poll() the `done`s. Tests use it, and
// so does anything that wants the pipeline without the timing.
//
// A worker that finishes rings its task's owner's bell (base/bell.hpp): the port's own, or the one
// the owner sleeps on for everything else it waits for - its mail, the loop it is told to begin.
#pragma once

#include <pthread.h>

#include <atomic>
#include <memory>
#include <vector>

#include "base/bell.hpp"
#include "base/spsc.hpp"
#include "base/types.hpp"

namespace base {

struct Task {
    void (*work)(Task&) = nullptr;  // on a worker thread
    void (*done)(Task&) = nullptr;  // on the owner's thread, from poll()
    void* ctx = nullptr;            // the owner's object
    void* data = nullptr;           // the task's own state
    u64 a = 0, b = 0;
    u32 weight = 1;  // set by submit()
    u32 worker = 0;
};

class Workers;

class WorkerPool {
  public:
    // `owners`: how many ports it has - who may hand it tasks. The threads are "<name>-<n>". `there`: which of the owners there
    // are, a bit each: one that is not has no rings, and is nobody to ask what it has out.
    explicit WorkerPool(u32 threads, u32 owners = 1, const char* name = "work", u32 there = ~0u);
    ~WorkerPool();  // runs what is queued, then joins; `done` of what never came back is not called
    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;

    u32 threads() const { return static_cast<u32>(workers_.size()); }
    // Of those, the ones that take long tasks: the first so many.
    u32 long_threads() const { return long_threads_of(threads()); }
    static u32 long_threads_of(u32 threads) { return threads > 1 ? threads - 1 : threads; }
    u32 owners() const { return owners_; }
    // No owner has a task out, nor one that is done and that it has not taken back - as far as this thread has heard of them.
    bool at_rest() const {
        for (const auto& w : workers_)
            for (const auto& lane : w->lanes)
                if (lane && lane->load.load(std::memory_order_acquire) != 0) return false;
        return true;
    }

    // ---- for whoever changes what every task reads and nobody locks (docs/conventions/data-packs.md, "Who may read what")
    // When this has said true, no worker is in the middle of a task, and none begins another before go_on(). It takes as long as
    // the longest task that is being done. False: one of them has not come to the end of its within `patience_ns`, and all go on.
    // One thread at a time asks. `meanwhile`: called while it waits - a worker cannot put down what it has finished where its
    // owner takes nothing back, so whoever asks goes on with that (Workers::stand), and so does every other owner.
    bool stand(u64 patience_ns, void (*meanwhile)(void*), void* with);
    void go_on();

  private:
    friend class Workers;
    // One owner's way to one worker.
    struct Lane {
        explicit Lane(u32 ring) : in(ring), out(ring) {}
        SpscRing<Task> in, out;
        Bell* bell = nullptr;  // the owner's: rung for every task of its that is finished
        // The weight this owner has out with this worker: written by the owner, read by the others
        // when they pick a worker.
        CACHE_ALIGNED std::atomic<u32> load{0};
    };
    struct Worker {
        std::vector<std::unique_ptr<Lane>> lanes;  // by owner; none of one that is not there
        const char* name = "";
        CACHE_ALIGNED std::atomic<u32> signal{0};
        std::atomic<bool> stop{false};
        pthread_t thread{};  // (not a std::thread: <thread> is 0.9 s of every file that includes this one)
        WorkerPool* pool = nullptr;
        u32 index = 0;
        bool background = false;
    };
    static void run(Worker& w);
    void stands();  // a worker's, between two tasks

    u32 owners_;
    std::vector<std::unique_ptr<Worker>> workers_;
    // Whether all are to stand: looked at ahead of every task, and as a rule never written.
    CACHE_ALIGNED std::atomic<bool> halt_{false};
    std::atomic<u32> standing_{0};  // ...and how many of them do
};

class Workers {
  public:
    // A pool of its own, and its one owner. `bell`: what a worker rings when it has finished a task
    // - the owner's, where it sleeps on one for more than its workers; null: this port's own.
    explicit Workers(u32 threads, Bell* bell = nullptr, const char* name = "work");
    // The port of `owner` in a pool that several share. The pool outlives it.
    Workers(WorkerPool& pool, u32 owner, Bell* bell = nullptr);
    ~Workers();
    Workers(const Workers&) = delete;
    Workers& operator=(const Workers&) = delete;

    u32 threads() const { return pool_ ? pool_->threads() : 0; }
    u32 long_threads() const { return pool_ ? pool_->long_threads() : 0; }
    // Hand a task to a worker. `weight`: how long it will take, in units of the caller's choosing.
    void submit(Task t, u32 weight = 1) { submit_to(t, weight, threads()); }
    // ...a long one: to one of the workers that are there for those.
    void submit_long(Task t, u32 weight) { submit_to(t, weight, long_threads()); }
    // Wake the workers that were given tasks since the last call (one futex wake each).
    void kick();
    // Run `done` for tasks that have finished: all of them, or until now_ns() passes `deadline_ns`
    // (0 = no deadline; at least one is always taken). Returns how many.
    u32 poll(u64 deadline_ns = 0);
    u32 in_flight() const { return in_flight_; }
    bool all_at_rest() const { return !pool_ || pool_->at_rest(); }  // (WorkerPool::at_rest: every owner's)
    // WorkerPool::stand, of the pool this is a port of: every worker, whoever's tasks it does. What has been finished for this
    // owner is taken back meanwhile, and its `done` runs when poll() is called, as ever.
    bool stand(u64 patience_ns);
    void go_on() {
        if (pool_) pool_->go_on();
    }
    // Sleep until a task has finished or now_ns() reaches `deadline_ns`. True: poll() has something
    // to take. For the owner's idle time: what one task's `done` starts need not wait for a tick.
    bool wait(u64 deadline_ns);
    // poll() has something to take: for an owner that sleeps on its bell by itself (Bell::seen()
    // first, then this, then Bell::sleep()).
    bool ready();
    // Block until everything submitted has come back (shutdown, tests).
    void drain();

  private:
    using Lane = WorkerPool::Lane;
    Lane& lane(u32 worker) { return *pool_->workers_[worker]->lanes[owner_]; }
    void submit_to(Task& t, u32 weight, u32 workers);  // the least busy of the first so many
    void take_off_hands();                             // what all of them have finished, kept for poll()

    std::unique_ptr<WorkerPool> own_pool_;  // of a port that is nobody else's
    WorkerPool* pool_ = nullptr;            // null: no threads
    u32 owner_ = 0;
    Bell own_bell_;
    Bell* bell_;
    std::vector<u32> load_;          // by worker: the weight out with it (what Lane::load says to the others)
    std::vector<u8> touched_;        // by worker: given a task since the last kick()
    std::vector<Task> inline_done_;  // no threads: finished, `done` not yet run
    std::vector<Task> held_;         // finished, taken out of a full ring by submit(), `done` not yet run
    usize held_at_ = 0;
    u32 in_flight_ = 0;
};

}  // namespace base
