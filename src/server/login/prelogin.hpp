// SPDX-License-Identifier: GPL-3.0-or-later
// Handshake / status / login / configuration, i.e. everything a connection does before it
// becomes a player. Runs on reactor threads; one shared instance, immutable after construction but for the key pair that
// logins are shown, which has a lock of its own (per-connection state hangs off net::Conn::pre).
#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "crypto/auth.hpp"
#include "crypto/session_keys.hpp"
#include "net/reactor.hpp"
#include "proto/wire.hpp"
#include "server/access.hpp"
#include "server/client_says.hpp"
#include "server/login/forwarding.hpp"
#include "server/login/services_keys.hpp"
#include "server/login/session_auth.hpp"
#include "server/packs/config_burst.hpp"
#include "server/settings.hpp"

namespace server {

// What the tick thread learns about a new player (payload of the Join record).
struct JoinInfo {
    Uuid uuid;
    std::string name;
    std::vector<Property> props;
    u8 view_distance = 10;
    u8 skin_parts = 0;       // displayed model parts (cape, jacket, ...), a bit set
    u8 main_hand = 1;        // HumanoidArm id: 0 left, 1 right
    u8 chat_visibility = 0;  // ChatVisiblity id: 0 full, 1 system messages only, 2 hidden
    u32 tags = 1;            // which tags its client was told of: packs::ConfigBurst::Told::tags
    std::string remote;
    ClientSays said;  // of itself, so far
};
void encode_join(base::ByteBuf& out, const JoinInfo& j);
bool decode_join(const u8* p, usize n, JoinInfo& out);

class Prelogin final : public net::PreSink {
  public:
    // `door`: who may come in (server/access.hpp), read once a login. `keys`: Mojang's, which say whether the server enforces
    // that chat is signed. `burst`: what a client is told as it is configured, looked at once a login too.
    Prelogin(const Settings& s, const std::atomic<u32>& online, const Door& door, const ServicesKeys& keys,
             const packs::ConfigBurst& burst);
    ~Prelogin();
    // Who is in front of the server and is believed (docs/conventions/proxies.md); nobody, until this is said: before the
    // reactors run.
    void stands_behind(Proxy proxy) { proxy_ = std::move(proxy); }
    // The server stops, and its reactors have: nobody asks for a profile to be checked any more.
    // Whoever checks one still is waited for here - its answer goes to a reactor
    // (Reactor::run_on_loop), which must outlive it.
    void stop();

    void on_open(net::Reactor& r, net::Conn& c) override;
    void on_frame(net::Reactor& r, net::Conn& c, std::span<const u8> body) override;
    void on_close(net::Reactor& r, net::Conn& c) override;
    i32 on_header(net::Reactor& r, net::Conn& c, std::span<const u8> got) override;

  private:
    struct Pre;
    void handshake(net::Reactor& r, net::Conn& c, u32 id, proto::Reader& rd);
    void status(net::Reactor& r, net::Conn& c, u32 id, proto::Reader& rd);
    void login(net::Reactor& r, net::Conn& c, u32 id, proto::Reader& rd);
    void config(net::Reactor& r, net::Conn& c, u32 id, proto::Reader& rd);
    void finish_login(net::Reactor& r, net::Conn& c);
    void config_kick(net::Reactor& r, net::Conn& c, std::string_view text);
    void disconnect(net::Reactor& r, net::Conn& c, std::string_view key, const std::string& with = {});
    bool may_come_in(net::Reactor& r, net::Conn& c, const Uuid& who, const std::string& name);
    void refuse(net::Reactor& r, net::Conn& c, std::string_view key, const std::string& with = {});  // ...and it is logged
    void refuse(net::Reactor& r, net::Conn& c, const Denial& denial);
    bool is_brought(net::Reactor& r, net::Conn& c, const Denial& denial, Forwarded&& who);

    const Settings& s_;
    const std::atomic<u32>& online_;
    const Door& door_;
    const ServicesKeys& keys_;
    const packs::ConfigBurst& burst_;
    Proxy proxy_;
    Uuid session_id_;
    crypto::ServerKeyPair key_;
    std::unique_ptr<SessionAuth> auth_;  // online mode only
};

}  // namespace server
