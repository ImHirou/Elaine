// SPDX-License-Identifier: GPL-3.0-or-later
// What a tick's end costs: five hundred buffers, one for each player, on their way from the game that wrote them to the system -
// the part of the thread that ticks, as it was when that one enciphered them and as it is, and the part of the reactors, by how
// many there are. The system's own part, the sends, is not in it (tests/unit/outbound_rig.hpp): that is in
// `run.py -k crowd_500_online --slow`.
#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "bench.hpp"
#include "cfb8_batch.hpp"

#if !defined(_WIN32)

#include "../tests/unit/outbound_rig.hpp"
#include "crypto/cfb8.hpp"

namespace benchmark {

namespace {

constexpr u32 kPlayers = 500, kGame = 1;

struct Flush {
    std::vector<std::unique_ptr<net::OutboundRig>> rigs;
    struct Player {
        u32 rig = 0, slot = 0, gen = 0;
        crypto::Cfb8 enc;  // (as it was: the game's)
    };
    std::vector<Player> players;
    std::vector<base::ByteBuf*> outs;
    std::vector<CipherJob> jobs;
    base::BufPool pool;
    u32 bytes;

    Flush(u32 reactors, u32 each) : bytes(each) {
        for (u32 i = 0; i < reactors; ++i) rigs.push_back(std::make_unique<net::OutboundRig>(net::OutboundRig::config(kPlayers)));
        for (u32 i = 0; i < kPlayers; ++i) {
            crypto::StreamKey key;
            store_le<u32>(key.key.data(), i);
            const net::Conn& c = rigs[i % reactors]->play(kGame, key);
            Player& p = players.emplace_back();
            p.rig = i % reactors, p.slot = c.slot, p.gen = c.gen;
            p.enc.init(key);
            outs.push_back(pool.get(4096));
        }
    }
    ~Flush() {
        take_back();
        for (base::ByteBuf* b : outs) delete b;
    }
    void take_back() {
        for (auto& rig : rigs)
            for (base::ByteBuf* b; rig->r.recycled(kGame).pop(b);) pool.put(b);
    }
    void write() {  // the tick
        for (base::ByteBuf* b : outs) {
            std::memset(b->reserve(bytes), 5, bytes);
            b->len = bytes;
        }
    }
    void encipher() {  // Game::flush until 2026-12-26
        jobs.clear();
        for (u32 i = 0; i < kPlayers; ++i) jobs.push_back({&players[i].enc, outs[i]->data, outs[i]->len});
        encipher_all(jobs);
    }
    void post() {  // ...and since
        for (u32 i = 0; i < kPlayers; ++i) {
            const Player& p = players[i];
            outs[i]->tag = net::buf_tag(kGame);
            rigs[p.rig]->r.post(kGame, {p.slot, p.gen, net::OutKind::Send, 0, outs[i]});
            outs[i] = pool.get(4096);
        }
        for (auto& rig : rigs) rig->r.wake();
        for (auto& rig : rigs) rig->unring();
    }
    // One reactor's: pass after pass until all of its players' has gone. What is taken is said at once.
    static double seconds(Clock::time_point since) { return std::chrono::duration<double>(Clock::now() - since).count(); }
    static void run(net::OutboundRig& rig, Clock::time_point since, double& first, double& last) {
        first = 0;
        do {
            rig.pass();
            if (first == 0 && !rig.out.empty()) first = seconds(since);
            while (!rig.out.empty()) rig.taken(0, static_cast<i32>(rig.out[0].bytes));
        } while (!rig.idle());
        last = seconds(since);
    }
    // All of them side by side: when the first bytes of any have gone, and the last of all.
    void drain(double& first, double& last) {
        const usize n = rigs.size();
        std::vector<double> firsts(n), lasts(n);
        std::atomic<u32> here{0};
        std::atomic<bool> go{false};
        Clock::time_point since;
        std::vector<std::thread> threads;
        for (usize i = 0; i < n; ++i)
            threads.emplace_back([&, i] {
                here.fetch_add(1);
                while (!go.load(std::memory_order_acquire)) {}
                run(*rigs[i], since, firsts[i], lasts[i]);
            });
        while (here.load() != n) std::this_thread::yield();
        since = Clock::now();
        go.store(true, std::memory_order_release);
        for (std::thread& t : threads) t.join();
        first = *std::min_element(firsts.begin(), firsts.end());
        last = *std::max_element(lasts.begin(), lasts.end());
    }
};

}  // namespace

void net_benchmarks() {
    constexpr int kReps = 9;
    for (const u32 kib : {1u, 10u, 100u}) {
        const std::string base = "flush, 500 x " + std::to_string(kib) + " KiB: ";
        if (!selected(base.c_str())) continue;
        for (const u32 reactors : {1u, 2u, 4u}) {
            Flush flush(reactors, kib << 10);
            double was = 1e30, is = 1e30, first = 1e30, last = 1e30;
            for (int rep = 0; rep < kReps; ++rep) {
                flush.write();
                auto t0 = Clock::now();
                flush.encipher();
                was = std::min(was, Flush::seconds(t0));
                t0 = Clock::now();
                flush.post();
                is = std::min(is, Flush::seconds(t0));
                double a, b;
                flush.drain(a, b);
                first = std::min(first, a), last = std::min(last, b);
                flush.take_back();
            }
            if (reactors == 1) {
                report((base + "the tick thread, enciphering").c_str(), (was + is) * 1e3, "ms");
                report((base + "the tick thread, posting").c_str(), is * 1e3, "ms");
            }
            const std::string by = base + std::to_string(reactors) + (reactors == 1 ? " reactor, " : " reactors, ");
            report((by + "the first").c_str(), first * 1e3, "ms");
            report((by + "the last").c_str(), last * 1e3, "ms");
        }
    }
}

}  // namespace benchmark

#else

namespace benchmark {
void net_benchmarks() {}
}  // namespace benchmark

#endif
