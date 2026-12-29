// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "base/log.hpp"
#include "base/platform.hpp"
#include "base/workers.hpp"
#include "item/codec.hpp"
#include "item/components.hpp"
#include "net/reactor.hpp"
#include "proto/body_limits.hpp"
#include "proto/frame.hpp"
#include "proto/gen/current.hpp"
#include "server/access.hpp"
#include "server/console.hpp"
#include "server/dimensions.hpp"
#include "server/game.hpp"
#include "server/hub.hpp"
#include "server/login/prelogin.hpp"
#include "server/mail.hpp"
#include "server/packs/library.hpp"
#include "server/packs/start.hpp"
#include "server/remote_console.hpp"
#include "server/save/world_info.hpp"
#include "server/settings.hpp"
#include "server/shared.hpp"

namespace {
std::atomic<bool> g_stop{false};

// "<name> 0.1.0+26.4.1": the server's own version, and the game's it speaks (docs/versioning.md).
std::string full_version() { return MC_SERVER_NAME " " MC_SERVER_VERSION "+" + std::string(proto::gen::kVersionName); }
}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--version") {
        std::printf("%s\n", full_version().c_str());
        return 0;
    }
    server::Settings s;
    std::string config_path = "server.properties", err;
    if (!server::apply_args(argc, argv, s, config_path, err)) {
        std::fprintf(stderr, "error: %s\nusage: %s [--config=server.properties] [--key=value ...]\n", err.c_str(), argv[0]);
        return 2;
    }
    if (s.debug) base::set_log_level(base::LogLevel::Debug);
    LOG_INFO("%s", full_version().c_str());
    proto::set_deflate_level(s.options.network.compression_level);

    // Whoever asks the server to stop wakes the hub, which does the stopping - once there is one: a stop that is asked for while
    // the packs are read is found when it begins.
    std::atomic<base::Bell*> hub_bell{nullptr};
    base::on_stop_request(
        g_stop,
        [](void* at) {
            if (base::Bell* const bell = static_cast<std::atomic<base::Bell*>*>(at)->load(std::memory_order_acquire))
                bell->ring();
        },
        &hub_bell);

    // The store of this thread's stacks: this thread opens the world, which may be importing it.
    // Made before anything that may hold a stack, so that it is let go after the last of them.
    item::Patches stacks;
    item::ThreadPatches this_threads(stacks);
    item::load_defaults();

    // Who is in front of the server, and who may come in, before anything that takes long: a list of bans that cannot be read is
    // no server, and no more is one that would take anybody's word for who he is.
    server::Proxy proxy;
    if (!server::open_proxy(s, proxy, err)) {
        LOG_ERROR("%s", err.c_str());
        return 1;
    }
    server::Access access;
    if (!server::load_access(s, access, err)) {
        LOG_ERROR("%s", err.c_str());
        return 1;
    }
    std::vector<server::Op> ops;
    if (!server::load_ops(s.ops_file, ops)) access.unreadable.push_back(s.ops_file);
    s.spare_seats = static_cast<u32>(std::ranges::count_if(ops, [](const server::Op& op) { return op.bypasses_player_limit; }));

    // WorldLoader.load (server/packs/start.hpp): which data packs are on is the world's to say, and what a world is made of may
    // be a pack's - so all they hold comes ahead of the world, which is this server's own from the first look at it. And which
    // dimensions there are may be a pack's too: nothing there is one of for each of them is made before this.
    server::WorldInfo world;
    if (!server::hold_world(s, world, err) || !server::packs::find_packs(s, world, err) ||
        !server::packs::read_packs(world, &server::Game::fill_commands, err)) {
        LOG_ERROR("%s", err.c_str());
        return 1;
    }

    // Who owns what of the server (docs/conventions/dimensions.md): the hub - this thread - and a
    // game for each dimension that the options leave, on a thread of its own. Everything there is one of for each owner is
    // made for those and no other (server/dimensions.hpp).
    const u32 owners = server::owner_count();
    const server::DimensionSet there = server::dimensions_of(s.options, world.without);
    // What goes round in a ring is what its players do, and in time it is written from end to end: a server for two dozen has
    // less of it than one for hundreds. (Four kilobytes a player; what a loop sends beyond that waits - server/mail.hpp.)
    const u32 mail_bytes = std::clamp(std::bit_ceil(s.max_players) * 4096u, 256u << 10, 1u << 20);
    server::Mail mail(owners, mail_bytes, there.owners());
    if (s.tick_on_ping) LOG_INFO("tick-on-ping is set: a test's server, whose players make its time go");
    hub_bell.store(&mail.bell(server::kHub), std::memory_order_release);

    // The world before the sockets: opening it may mean importing it, and nobody should be
    // waiting in a login for that. As many workers as there are processors for the server, sixteen at
    // most: all but one of them make the world, and give way to a tick where there is no processor
    // left for it (base/workers.hpp). One pool for every owner, each with a port of its own: what the
    // workers finish for an owner rings its bell, which it sleeps on for its mail too.
    const u32 processors = base::usable_processors();
    base::WorkerPool pool(s.worker_threads ? s.worker_threads : std::clamp<u32>(processors, 2, 16), owners, "work",
                          there.owners());
    std::vector<std::unique_ptr<base::Workers>> workers(owners);
    for (u32 owner = 0; owner < owners; ++owner)
        if (there.owners() >> owner & 1) workers[owner] = std::make_unique<base::Workers>(pool, owner, &mail.bell(owner));
    if (!server::open_world(s, *workers[server::kHub], world, err)) {
        LOG_ERROR("%s", err.c_str());
        return 1;
    }
    server::Shared shared(world.seed, world.kept);
    server::load_scoreboard(world.dir, shared.scoreboard(), world.writes);
    server::load_storages(world.dir, shared.storages(), world.writes);
    shared.templates().open(world.dir, world.writes);
    shared.names().open(server::AccessFiles(s).names, s.authenticates(), s.profile_server);
    shared.profiles().open(s.session_server, s.profile_server);
    if (s.authenticates()) shared.services_keys().open(s.services_server);
    shared.door().set(std::make_shared<const server::Door::Snapshot>(server::Door::Snapshot{std::move(access), ops}));

    std::atomic<u32> online{0};
    shared.burst().open(world.once.told, s.compression_threshold, world.kept.packs.features);
    if (auto told = shared.burst().made(*world.packs.library, err)) {
        shared.burst().set(std::move(told));
    } else {
        LOG_ERROR("%s", err.c_str());
        return 1;
    }
    server::Prelogin prelogin(s, online, shared.door(), shared.services_keys(), shared.burst());
    prelogin.stands_behind(proxy);

    if (s.net_threads == 0) {
        s.net_threads = std::min(server::net_threads_for(s, processors), net::Reactor::kMaxThreads);
    } else if (s.net_threads > net::Reactor::kMaxThreads) {
        LOG_WARN("net-threads=%u: this system's network backend runs %u", s.net_threads, net::Reactor::kMaxThreads);
        s.net_threads = net::Reactor::kMaxThreads;
    }
    std::vector<std::unique_ptr<net::Reactor>> reactors;
    for (u32 i = 0; i < s.net_threads; ++i) {
        net::ReactorConfig rc;
        rc.bind_ip = s.bind_ip;
        rc.port = s.port;
        rc.max_conns = s.seats() + 256;  // head-room for status pings and logins in progress
        rc.prelogin_timeout_ns = static_cast<u64>(s.login_timeout) * 1'000'000'000ull;
        rc.owners = owners;
        rc.there = there.owners();
        // (Two kilobytes each, filled in turn: as many as four for each player, of whom each has one in use for a moment.)
        rc.recv_bufs = std::clamp(std::bit_ceil(s.max_players * 4), 256u, 2048u);
        rc.play_limits = proto::kPlayBodyLimits;
        // (Three bytes at the most for each letter of the address, and what stands about it in the packet.)
        if (proxy.in_the_handshake()) rc.most_handshake = 3 * server::kMostForwardedHost + 32;
        rc.header_first = proxy.haproxy;
        rc.most_unsent_in_all /= s.net_threads;  // (what the server keeps for all of its connections, a share to each)
        if (s.tick_on_ping) {
            rc.asking_id = proto::ids::play::sb::kPong;  // (which means nothing to anybody else)
            rc.ask = [&mail](u32 number) { mail.ask_tick(number); };
        }
        reactors.push_back(std::make_unique<net::Reactor>(rc, prelogin, i));
        // The hub sleeps until there is something for it: a connection that has logged in is.
        // (A game does not: it reads its ports at the top of every loop.)
        reactors.back()->set_bell(server::kHub, &mail.bell(server::kHub));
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
    std::string mode = s.online_mode ? "online mode" : "OFFLINE mode";
    if (proxy.mode != server::ProxyMode::kNone)
        mode = "behind a proxy (" + std::string(server::kProxyModes[s.options.proxy.mode]) +
               (s.authenticates() ? ")" : ") that is in OFFLINE mode itself");
    if (proxy.haproxy) mode += ", connections begin with a PROXY header";
    LOG_INFO("Minecraft %.*s (protocol %d) listening on %s:%u - %s, compression %d, %u net thread(s)",
             static_cast<int>(proto::gen::kVersionName.size()), proto::gen::kVersionName.data(), proto::gen::kProtocolVersion,
             s.bind_ip.c_str(), s.port, mode.c_str(), s.compression_threshold, s.net_threads);

    base::set_thread_name("hub");
    {
        server::Console console;
        console.start(&mail.bell(server::kHub));
        // RCON and the query: gone when the games and the hub are - whoever typed `/stop` there reads what it said.
        server::RemoteConsole remote;
        remote.start(s, &mail.bell(server::kHub));
        server::Hub hub(s, reactors, mail, online, &console, world, *workers[server::kHub], shared, ops, &remote);
        // A game is made on its own thread - its pools, the first touch of its pages - and never
        // touched by this one.
        std::vector<std::thread> games;
        for (const u32 dimension : there) {
            games.emplace_back([&, dimension] {
                base::set_thread_name(server::kDimensions[dimension].thread);
                // The store of this thread's stacks, as above: before the game, and let go after it.
                item::Patches game_stacks;
                item::ThreadPatches game_threads(game_stacks);
                server::Game game(s, reactors, mail, dimension, world, *workers[server::owner_of_dimension(dimension)], shared,
                                  ops);
                game.run();
            });
        }
        hub.run(g_stop);  // until every game has stopped, and what they handed over is written
        for (std::thread& game : games) game.join();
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
    shared.services_keys().stop();  // (somebody may wait in its login for the first answer: that goes to a reactor, too)
    prelogin.stop();                // (before the reactors go: a profile that is still being checked answers to one)
    return 0;
}
