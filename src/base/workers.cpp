// SPDX-License-Identifier: GPL-3.0-or-later
#include "base/workers.hpp"

#include <pthread.h>

#include <cstdio>
#include <cstdlib>
#include <thread>

#include "base/clock.hpp"
#include "base/platform.hpp"

namespace base {

namespace {
constexpr u32 kRing = 4096;  // tasks queued per owner and worker; a full ring makes the owner wait for room
}  // namespace

WorkerPool::WorkerPool(u32 threads, u32 owners, const char* name, u32 there) : owners_(owners) {
    DCHECK(owners <= 32);  // (a bit each: `there`)
    for (u32 i = 0; i < threads; ++i) {
        workers_.push_back(std::make_unique<Worker>());
        Worker* w = workers_.back().get();
        w->pool = this;
        w->index = i;
        w->name = name;
        w->background = threads > 1 && i < long_threads_of(threads);
        for (u32 owner = 0; owner < owners; ++owner)
            w->lanes.push_back(there >> owner & 1 ? std::make_unique<Lane>(kRing) : nullptr);
    }
    // Started when every one of them is whole: nothing a thread reads is written after it runs
    // but through the rings.
    for (auto& worker : workers_) {
        auto start = [](void* arg) -> void* {
            Worker& me = *static_cast<Worker*>(arg);
            char name[16];
            std::snprintf(name, sizeof name, "%s-%u", me.name, me.index);
            set_thread_name(name);
            if (me.background) set_thread_background();
            run(me);
            return nullptr;
        };
        // A thread that cannot start ends the server, as a std::thread does without exceptions.
        if (const int err = pthread_create(&worker->thread, nullptr, start, worker.get()); err != 0) {
            std::fprintf(stderr, "cannot start worker thread %u: error %d\n", worker->index, err);
            std::abort();
        }
    }
}

WorkerPool::~WorkerPool() {
    for (auto& w : workers_) {
        w->stop.store(true, std::memory_order_release);
        w->signal.fetch_add(1, std::memory_order_release);
        w->signal.notify_one();
    }
    for (auto& w : workers_) pthread_join(w->thread, nullptr);
}

void WorkerPool::run(Worker& w) {
    for (;;) {
        // The signal is read before the rings are looked at: a task pushed after this load bumps
        // it, and the wait below returns at once.
        const u32 seen = w.signal.load(std::memory_order_acquire);
        bool any = false;
        // A task of each owner in turn: a dimension that has a thousand chunks to make does not
        // hold up the one chunk of another, nor a player's file.
        for (auto& lane : w.lanes) {
            while (UNLIKELY(w.pool->halt_.load(std::memory_order_acquire))) w.pool->stands();
            Task t;
            if (!lane || !lane->in.pop(t)) continue;
            any = true;
            t.work(t);
            while (UNLIKELY(!lane->out.push(t))) std::this_thread::yield();  // the owner is behind with poll()
            lane->bell->ring();  // an owner that sleeps until something is done is woken
        }
        if (any) continue;
        if (w.stop.load(std::memory_order_acquire)) return;
        w.signal.wait(seen, std::memory_order_acquire);
    }
}

void WorkerPool::stands() {
    // (All that a task of this one's has read it has read before this, and what it reads next it reads behind whoever let it go.)
    standing_.fetch_add(1, std::memory_order_acq_rel);
    halt_.wait(true, std::memory_order_acquire);
    standing_.fetch_sub(1, std::memory_order_acq_rel);
}

bool WorkerPool::stand(u64 patience_ns, void (*meanwhile)(void*), void* with) {
    const u64 until = now_ns() + patience_ns;
    const auto come_to = [&](u32 many) {
        for (u32 looks = 0; standing_.load(std::memory_order_acquire) != many; ++looks) {
            if (meanwhile) meanwhile(with);
            if (now_ns() >= until) return false;
            if (looks < 64)
                std::this_thread::yield();
            else
                std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
        return true;
    };
    // (Whoever stood the last time and has not been woken since would be counted, and go on in the middle of this.)
    if (!come_to(0)) return false;
    halt_.store(true, std::memory_order_seq_cst);
    for (auto& w : workers_) {  // (one that sleeps for want of a task is to say that it stands as well)
        w->signal.fetch_add(1, std::memory_order_release);
        w->signal.notify_one();
    }
    if (come_to(threads())) return true;
    go_on();
    return false;
}

void WorkerPool::go_on() {
    halt_.store(false, std::memory_order_release);
    halt_.notify_all();
}

Workers::Workers(u32 threads, Bell* bell, const char* name) : bell_(bell ? bell : &own_bell_) {
    if (threads == 0) return;
    // (The lanes' bell is set before the threads start: WorkerPool makes them, this fills them in -
    // and no worker looks at a lane's bell before it has popped a task of it.)
    own_pool_ = std::make_unique<WorkerPool>(threads, 1, name);
    pool_ = own_pool_.get();
    load_.assign(threads, 0);
    touched_.assign(threads, 0);
    for (u32 i = 0; i < threads; ++i) lane(i).bell = bell_;
}

Workers::Workers(WorkerPool& pool, u32 owner, Bell* bell) : owner_(owner), bell_(bell ? bell : &own_bell_) {
    DCHECK(owner < pool.owners());
    if (pool.threads() == 0) return;
    DCHECK(pool.workers_[0]->lanes[owner]);
    pool_ = &pool;
    load_.assign(pool.threads(), 0);
    touched_.assign(pool.threads(), 0);
    for (u32 i = 0; i < pool.threads(); ++i) lane(i).bell = bell_;
}

// A pool of its own runs what is queued, then joins - while the bell its workers ring is still there.
Workers::~Workers() { own_pool_.reset(); }

void Workers::submit_to(Task& t, u32 weight, u32 workers) {
    t.weight = weight;
    ++in_flight_;
    if (!pool_) {
        t.work(t);
        inline_done_.push_back(t);
        return;
    }
    // The worker with the least in hand: what this owner has out with it, and what the others say
    // they have (a moment old, which is as good as a guess needs to be).
    const u32 owners = pool_->owners();
    u32 best = 0, least = ~0u;
    for (u32 i = workers; i-- > 0;) {  // (of two that are as busy the later: the one that is kept for what is short)
        u32 in_hand = load_[i];
        if (owners > 1) {
            const auto& lanes = pool_->workers_[i]->lanes;
            for (u32 o = 0; o < owners; ++o)
                if (o != owner_ && lanes[o]) in_hand += lanes[o]->load.load(std::memory_order_relaxed);
        }
        if (in_hand < least) least = in_hand, best = i;
    }
    WorkerPool::Worker& w = *pool_->workers_[best];
    Lane& l = *w.lanes[owner_];
    t.worker = best;
    load_[best] += weight;
    l.load.store(load_[best], std::memory_order_relaxed);
    while (UNLIKELY(!l.in.push(t))) {
        // 4096 tasks behind. Let it work - and take what it has finished off its hands, or it
        // stands at a full ring of answers while this thread stands at a full ring of tasks. (Off every
        // worker's: this one may stand until all of them do - WorkerPool::stand.) The
        // answers are kept for poll(): a `done` does not run in the middle of whoever is submitting.
        w.signal.fetch_add(1, std::memory_order_release);
        w.signal.notify_one();
        take_off_hands();
        std::this_thread::yield();
    }
    touched_[best] = 1;
}

void Workers::take_off_hands() {
    Task finished;
    for (u32 i = 0; i < load_.size(); ++i)
        while (lane(i).out.pop(finished)) held_.push_back(finished);
}

bool Workers::stand(u64 patience_ns) {
    if (!pool_) return true;
    return pool_->stand(patience_ns, [](void* self) { static_cast<Workers*>(self)->take_off_hands(); }, this);
}

void Workers::kick() {
    for (u32 i = 0; i < touched_.size(); ++i) {
        if (!touched_[i]) continue;
        touched_[i] = 0;
        WorkerPool::Worker& w = *pool_->workers_[i];
        w.signal.fetch_add(1, std::memory_order_release);
        w.signal.notify_one();
    }
}

u32 Workers::poll(u64 deadline_ns) {
    u32 n = 0;
    if (!pool_) {
        // `done` may submit more: those land behind what is being walked.
        for (usize i = 0; i < inline_done_.size(); ++i) {
            Task t = inline_done_[i];
            --in_flight_;
            ++n;
            if (t.done) t.done(t);
        }
        inline_done_.clear();
        return n;
    }
    const auto finish = [&](Task& t) {
        load_[t.worker] -= t.weight;
        lane(t.worker).load.store(load_[t.worker], std::memory_order_relaxed);
        --in_flight_;
        ++n;
        if (t.done) t.done(t);
        return deadline_ns && now_ns() >= deadline_ns;
    };
    // What submit() took off a worker's hands first (a `done` may submit, and add to it).
    while (held_at_ < held_.size()) {
        Task t = held_[held_at_++];
        if (finish(t)) {
            kick();
            return n;
        }
    }
    held_.clear();
    held_at_ = 0;
    for (u32 i = 0; i < load_.size(); ++i) {
        Lane& l = lane(i);
        Task t;
        while (l.out.pop(t)) {
            if (finish(t)) {
                kick();
                return n;
            }
        }
    }
    kick();  // a `done` may have submitted the next step
    return n;
}

bool Workers::ready() {
    if (!pool_) return !inline_done_.empty();
    if (held_at_ < held_.size()) return true;
    for (u32 i = 0; i < load_.size(); ++i)
        if (!lane(i).out.empty()) return true;
    return false;
}

bool Workers::wait(u64 deadline_ns) {
    if (!pool_) return !inline_done_.empty();
    for (;;) {
        const u32 seen = bell_->seen();
        if (ready()) return true;
        const u64 now = now_ns();
        if (now >= deadline_ns) return false;
        // (A bell that is the owner's is rung for more than tasks: then this wakes, finds none
        // finished, and sleeps again.)
        bell_->sleep(seen, deadline_ns - now);
    }
}

void Workers::drain() {
    kick();
    while (in_flight_ != 0) {
        if (poll() == 0) std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
}

}  // namespace base
