// SPDX-License-Identifier: GPL-3.0-or-later
// The locator bar (server/waypoints.hpp) of five hundred players in one dimension: what a tick of it costs, how much it sends,
// and what that is through AES-CFB8, which is what the reactors do with it in online mode.
//
// The scenarios:
//   crowd     all of them inside one another's view, walking: every pair knows the block, and hears of one step in four - a
//             packet of some fifty bytes, the same to 499.
//   spread    the same over a square of 5000 blocks: nearly every pair knows the way there, each its own, and hears of it when it
//             has turned by half a degree. The pass has 249 500 angles to look at.
//   ranges    ...with a range of two hundred blocks each (`/attribute @a waypoint_transmit_range base set 200`): nearly nobody
//             knows anybody, and all of them have to be asked how far they are.
//   standing  ...where nobody moves: what is left is to say where everybody is.
//   view 32   over a square of 1000 blocks: whoever is in view and farther than 332 blocks is told whole with each step of
//             either (EntityAzimuthConnection.isBroken). Beside it the same with a view distance of 10, where that is nobody.
//   joins     somebody comes and goes in the spread: known to 499, and forgotten.
#include <cmath>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "bench.hpp"
#include "cfb8_batch.hpp"

#include "crypto/cfb8.hpp"
#include "server/waypoints.hpp"

namespace benchmark {

namespace {

constexpr u32 kPlayers = 500;
constexpr i32 kThreshold = 256;
constexpr double kWalk = 4.317 / 20;  // a player's walk, in blocks a tick

struct Bars {
    server::Waypoints table;
    std::vector<std::unique_ptr<base::ByteBuf>> bufs;
    std::vector<base::ByteBuf*> outs;
    std::vector<crypto::Cfb8> ciphers;
    std::vector<CipherJob> jobs;
    struct Walker {
        double x, z, heading;
    };
    std::vector<Walker> walkers;
    std::mt19937 draw{42};
    double speed = kWalk, spread;
    i32 view;
    u64 bytes = 0;

    Bars(double about, double range, i32 view_distance) : spread(about), view(view_distance) {
        std::uniform_real_distribution<double> unit(-1.0, 1.0);
        for (u32 i = 0; i < kPlayers; ++i) {
            walkers.push_back({unit(draw) * about / 2, unit(draw) * about / 2, unit(draw) * 3.14159});
            table.seat();
            table.set_receive_range(i, range);
            table.receive(i);
            appear(i, range);
            bufs.push_back(std::make_unique<base::ByteBuf>(64u << 10));
            outs.push_back(bufs.back().get());
            crypto::StreamKey key;
            for (u8& b : key.key) b = static_cast<u8>(draw());
            ciphers.emplace_back().init(key);
        }
        tick(false);
        bytes = 0;
    }
    u32 appear(u32 i, double range) {
        const u32 s = table.add(i, Uuid{1, i}, walkers[i].x, 64, walkers[i].z, i);
        table.set_transmit_range(s, range);
        table.set_ticked(s);
        table.remake(s);
        return s;
    }
    void walk() {
        std::uniform_real_distribution<double> unit(-1.0, 1.0);
        for (Walker& w : walkers) {
            w.heading += unit(draw) * 0.05;
            w.x += std::sin(w.heading) * speed, w.z += std::cos(w.heading) * speed;
            if (std::fabs(w.x) > spread / 2 || std::fabs(w.z) > spread / 2) w.heading += 3.14159 / 8;
        }
    }
    void place() {
        for (u32 i = 0; i < kPlayers; ++i) {
            const Walker& w = walkers[i];
            table.hear(i, w.x, 64, w.z, static_cast<i32>(std::floor(w.x / 16)), static_cast<i32>(std::floor(w.z / 16)), view,
                       false);
            table.place(i, w.x, 64, w.z);
        }
    }
    void send(bool aes) {
        jobs.clear();
        for (u32 i = 0; i < kPlayers; ++i) {
            bytes += outs[i]->len;
            if (aes && outs[i]->len) jobs.push_back({&ciphers[i], outs[i]->data, outs[i]->len});
        }
        if (aes && !jobs.empty()) encipher_all(jobs);
        for (base::ByteBuf* b : outs) b->clear();
    }
    void tick(bool aes) {
        place();
        table.pass(outs.data(), kThreshold);
        send(aes);
    }
};

void scenario(const char* name, double about, double range, double speed, i32 view = 10) {
    const std::string base = std::string("waypoints: ") + name;
    if (!selected(base.c_str())) return;
    Bars bars(about, range, view);
    bars.speed = speed;
    constexpr int kTicks = 200;
    // (The walk itself is not what is measured.)
    double best = 1e30, with_aes = 1e30;
    for (int rep = 0; rep < 5; ++rep) {
        double took = 0;
        for (int i = 0; i < kTicks; ++i) {
            bars.walk();
            took += best_seconds(1, [&] {
                bars.place();
                bars.table.pass(bars.outs.data(), kThreshold);
            });
            bars.send(false);
        }
        best = std::min(best, took / kTicks);
    }
    const double per_tick = static_cast<double>(bars.bytes) / (5.0 * kTicks);
    for (int rep = 0; rep < 3; ++rep) {
        double took = 0;
        for (int i = 0; i < kTicks / 4; ++i) {
            bars.walk();
            took += best_seconds(1, [&] { bars.tick(true); });
        }
        with_aes = std::min(with_aes, took / (kTicks / 4));
    }
    report(base.c_str(), best * 1e6, "us/tick");
    report((base + ": sent").c_str(), per_tick / 1024.0, "KiB/tick");
    report((base + ": to one player").c_str(), per_tick * 20 / kPlayers / 1024.0, "KiB/s");
    report((base + ": + AES-CFB8").c_str(), with_aes * 1e6, "us/tick");
    report((base + ": memory").c_str(), static_cast<double>(bars.table.memory_bytes()) / 1024.0, "KiB");
}

}  // namespace

void waypoint_benchmarks() {
    constexpr double kAll = server::Waypoints::kMostRange;
    scenario("500 in a crowd", 150, kAll, kWalk);
    scenario("500 spread over 5000 blocks", 5000, kAll, kWalk);
    scenario("500 spread, ranges of 200", 5000, 200, kWalk);
    scenario("500 spread, standing", 5000, kAll, 0);
    scenario("500 over 1000 blocks, view 10", 1000, kAll, kWalk);
    scenario("500 over 1000 blocks, view 32", 1000, kAll, kWalk, 32);
    if (selected("waypoints: a join and a leave")) {
        Bars bars(5000, kAll, 10);
        const double took = best_seconds(50, [&] {
            bars.table.remove(7, bars.outs.data(), kThreshold);
            bars.appear(7, kAll);
            bars.table.pass(bars.outs.data(), kThreshold);
            bars.send(false);
        });
        report("waypoints: a join and a leave", took * 1e6, "us");
    }
}

}  // namespace benchmark
