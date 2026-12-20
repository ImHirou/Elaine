// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <thread>
#include <vector>

#include "base/log.hpp"
#include "base/platform.hpp"
#include "base/workers.hpp"
#include "item/codec.hpp"
#include "item/components.hpp"
#include "net/reactor.hpp"
#include "proto/gen/current.hpp"
#include "server/console.hpp"
#include "server/game.hpp"
#include "server/prelogin.hpp"
#include "server/settings.hpp"
#include "server/world_info.hpp"

namespace {
std::atomic<bool> g_stop{false};
}  // namespace

int main(int argc, char** argv) {
    server::Settings s;
    std::string config_path = "server.properties", err;
    if (!server::apply_args(argc, argv, s, config_path, err)) {
        std::fprintf(stderr, "error: %s\nusage: %s [--config=server.properties] [--key=value ...]\n", err.c_str(), argv[0]);
        return 2;
    }
    if (s.debug) base::set_log_level(base::LogLevel::Debug);

    base::on_stop_request(g_stop);

    // The store of this thread's stacks: this thread runs the game. Made before anything that may
    // hold a stack, so that it is let go after the last of them (the game, the world, the workers).
    item::Patches stacks;
    item::ThreadPatches this_threads(stacks);
    item::load_defaults();

    // The world before the sockets: opening it may mean importing it, and nobody should be
    // waiting in a login for that. Workers by the machine: half its threads less the tick
    // thread's, four at most - they are idle but for bursts, and must not crowd the tick.
    const u32 hw = std::thread::hardware_concurrency();
    base::Workers workers(s.worker_threads ? s.worker_threads : std::clamp<u32>(hw / 2, 2, 5) - 1);
    server::WorldInfo world;
    if (!server::open_world(s, workers, world, err)) {
        LOG_ERROR("%s", err.c_str());
        return 1;
    }

    std::atomic<u32> online{0};
    server::Prelogin prelogin(s, online);

    if (s.net_threads > net::Reactor::kMaxThreads) {
        LOG_WARN("net-threads=%u: this system's network backend runs %u", s.net_threads, net::Reactor::kMaxThreads);
        s.net_threads = net::Reactor::kMaxThreads;
    }
    std::vector<std::unique_ptr<net::Reactor>> reactors;
    for (u32 i = 0; i < s.net_threads; ++i) {
        net::ReactorConfig rc;
        rc.bind_ip = s.bind_ip;
        rc.port = s.port;
        rc.max_conns = s.max_players + 256;  // head-room for status pings and logins in progress
        rc.prelogin_timeout_ns = static_cast<u64>(s.login_timeout) * 1'000'000'000ull;
        reactors.push_back(std::make_unique<net::Reactor>(rc, prelogin, i));
        if (!reactors.back()->listen(err)) {
            LOG_ERROR("%s", err.c_str());
            return 1;
        }
    }
    std::vector<std::thread> threads;
    for (auto& r : reactors) {
        threads.emplace_back([&r] {
            char name[16];
            std::snprintf(name, sizeof name, "net-%u", r->index());
            base::set_thread_name(name);
            r->run();
        });
    }
    LOG_INFO("Minecraft %.*s (protocol %d) listening on %s:%u - %s mode, compression %d, %u net thread(s)",
             static_cast<int>(proto::gen::kVersionName.size()), proto::gen::kVersionName.data(), proto::gen::kProtocolVersion,
             s.bind_ip.c_str(), s.port, s.online_mode ? "online" : "OFFLINE", s.compression_threshold, s.net_threads);

    base::set_thread_name("tick");
    {
        server::Console console;
        console.start();
        server::Game game(s, reactors, online, &console, world, workers);
        game.run(g_stop);
    }
    LOG_INFO("stopping");
    // Let "Server closed" reach the clients: a connection is closed once that has been sent and
    // its client has hung up in turn. Not for longer than a fifth of a second - for one that
    // does not.
    for (u32 waited = 0; waited < 200; ++waited) {
        u32 open = 0;
        for (auto& r : reactors) open += r->sockets();
        if (open == 0) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    for (auto& r : reactors) r->stop();
    for (auto& t : threads) t.join();
    prelogin.stop();  // (before the reactors go: a profile that is still being checked answers to one)
    return 0;
}
