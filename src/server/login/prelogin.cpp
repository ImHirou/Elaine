// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/login/prelogin.hpp"
#include "server/custom_click.hpp"

#include "base/clock.hpp"
#include "base/log.hpp"
#include "crypto/hmac.hpp"
#include "proto/body_limits.hpp"
#include "proto/packets.hpp"
#include "server/login/intent.hpp"
#include "text/text.hpp"

namespace server {

using namespace proto;
using net::Conn;
using net::Phase;
using net::Reactor;

namespace {
constexpr std::string_view kUnexpectedQuery = "multiplayer.disconnect.unexpected_query_response";
constexpr u32 kWhoIsIt = 1;  // the number of the one question that is asked (Stage::Forward)

// StringUtil.isValidPlayerName. (Vanilla passes one that is empty too. No client has one, and here it is none.)
bool valid_name(std::string_view name) {
    bool valid = !name.empty() && name.size() <= 16;
    for (const char ch : name) valid = valid && ch > 32 && ch < 127;
    return valid;
}
}  // namespace

struct Prelogin::Pre {
    // ServerLoginPacketListenerImpl.State: Key, Auth, Apply and Ack are its KEY, AUTHENTICATING, APPLYING_ENCRYPTION and
    // PROTOCOL_SWITCHING. (VERIFYING is done on the spot, and an old connection of the same player's is the hub's to put out.)
    enum class Stage { Hello, Forward, Key, Auth, Apply, Wait, Ack, KnownPacks, Finish } stage = Stage::Hello;
    bool asked = false;   // it has asked for the server's status
    bool unsaid = false;  // its PROXY header does not say from where it comes: Conn::remote is whoever sent the header
    u64 request = 0;      // Stage::Auth: what the session server is asked for it (SessionAuth::cancel)
    std::string name;
    Uuid uuid;
    std::vector<Property> props;
    std::shared_ptr<const crypto::X25519KeyPair> key;  // Stage::Key: what it was shown...
    u64 salt = 0;                                      // ...with this
    crypto::StreamKey to_client, to_server;            // Stage::Auth, Apply: what it is enciphered with when it says so
    u8 view_distance = 10;
    u8 skin_parts = 0;  // ClientInformation.createDefault(): what a client that never sends its options gets
    u8 main_hand = 1;
    u8 chat_visibility = 0;
    u32 tags = 0;     // which it was told of (packs::ConfigBurst)
    ClientSays said;  // custom_payload
};

void encode_join(base::ByteBuf& out, const JoinInfo& j) {
    usize bound = 16 + str_bound(j.name) + 24 + str_bound(j.remote) + 1 + 2 * kVarIntMaxBytes + 8 * j.said.named.size();
    for (const auto& p : j.props) bound += str_bound(p.name) + str_bound(p.value) + str_bound(p.signature);
    u8* p = out.reserve(bound);
    p = put_uuid(p, j.uuid);
    p = put_str(p, j.name);
    p = put_varint(p, static_cast<u32>(j.props.size()));
    for (const auto& pr : j.props) {
        p = put_str(p, pr.name);
        p = put_str(p, pr.value);
        p = put_str(p, pr.signature);
    }
    p = put_u8(p, j.view_distance);
    p = put_u8(p, j.skin_parts);
    p = put_u8(p, j.main_hand);
    p = put_u8(p, j.chat_visibility);
    p = put_varint(p, j.tags);
    p = put_str(p, j.remote);
    p = put_varint(put_varint(put_bool(p, j.said.branded), j.said.properties), static_cast<u32>(j.said.named.size()));
    for (const u64 one : j.said.named) p = put_be64(p, one);
    out.commit(p);
}

bool decode_join(const u8* data, usize n, JoinInfo& out) {
    Reader r(data, n);
    out.uuid = r.uuid();
    out.name = std::string(r.str(64));
    const u32 np = r.varint();
    for (u32 i = 0; i < np && r.ok; ++i) {
        Property p;
        p.name = std::string(r.str(1 << 16));
        p.value = std::string(r.str(1 << 16));
        p.signature = std::string(r.str(1 << 16));
        out.props.push_back(std::move(p));
    }
    out.view_distance = r.u8v();
    out.skin_parts = r.u8v();
    out.main_hand = r.u8v();
    out.chat_visibility = r.u8v();
    out.tags = r.varint();
    out.remote = std::string(r.str(128));
    out.said.branded = r.boolean();
    out.said.properties = r.varint();
    const u32 named = r.varint();
    for (u32 i = 0; i < named && r.ok; ++i) out.said.named.push_back(r.be64());
    return r.ok;
}

Prelogin::Prelogin(const Settings& s, const std::atomic<u32>& online, const Door& door, const ServicesKeys& keys,
                   const packs::ConfigBurst& burst)
    : s_(s),
      online_(online),
      door_(door),
      keys_(keys),
      burst_(burst),
      session_id_(crypto::random_uuid()),
      key_(i64{s.key_rotation_period} * 1000) {
    if (s_.online_mode) auth_ = std::make_unique<SessionAuth>(s_.session_server);
}

Prelogin::~Prelogin() = default;

void Prelogin::stop() { auth_.reset(); }

void Prelogin::on_open(Reactor&, Conn& c) { c.pre = new Pre(); }

void Prelogin::on_close(Reactor&, Conn& c) {
    const Pre* pre = static_cast<Pre*>(c.pre);
    if (pre && pre->stage == Pre::Stage::Auth && auth_) auth_->cancel(pre->request);
    delete pre;
    c.pre = nullptr;
}

void Prelogin::on_frame(Reactor& r, Conn& c, std::span<const u8> body) {
    Reader rd(body);
    const u32 id = rd.varint();
    if (!rd.ok) {
        r.close(c);
        return;
    }
    switch (c.phase) {
        case Phase::Handshake: handshake(r, c, id, rd); break;
        case Phase::Status: status(r, c, id, rd); break;
        case Phase::Login: login(r, c, id, rd); break;
        case Phase::Config: config(r, c, id, rd); break;
        case Phase::Play: break;  // never routed here
    }
}

void Prelogin::config_kick(Reactor& r, Conn& c, std::string_view text) {
    r.send(c, cb::ConfigDisconnect{text});
    r.close_after_flush(c);
}

void Prelogin::refuse(Reactor& r, Conn& c, std::string_view key, const std::string& with) {
    LOG_INFO("%s: refused: %.*s %s", c.remote.c_str(), static_cast<int>(key.size()), key.data(), with.c_str());
    disconnect(r, c, key, with);
}

// A disconnect by a key of the client's language file, as vanilla's are, with the one argument that some have.
void Prelogin::disconnect(Reactor& r, Conn& c, std::string_view key, const std::string& with) {
    if (c.phase == Phase::Login) {
        std::string json = "{\"translate\":\"";
        json += key;
        if (!with.empty()) {
            json += "\",\"with\":[\"";
            json_escape(json, with);
            json += "\"]}";
        } else {
            json += "\"}";
        }
        r.send(c, cb::LoginDisconnect{json});
    } else {
        text::Text reason = text::Text::translatable(key);
        if (!with.empty()) reason.arg(with);
        base::ByteBuf component(256);
        reason.encode(component);
        r.send(c, cb::ConfigDisconnectComponent{{component.data, component.len}});
    }
    r.close_after_flush(c);
}

// ---------------------------------------------------------------------------- a proxy (server/login/forwarding.hpp)

// HAProxy's header. Only the proxy is asked for one, and whoever else connects is closed on the spot, whatever it wants.
i32 Prelogin::on_header(Reactor&, Conn& c, std::span<const u8> got) {
    ProxyHeader h{-1, false, {}, 0};
    const bool trusted = proxy_.trusts(address_of_remote(c.remote));
    if (trusted) h = read_proxy_header(got);
    if (h.length < 0)
        LOG_INFO(
            "%s: closed: %s", c.remote.c_str(),
            trusted ? "it does not begin with a PROXY header (proxy.haproxy)" : "it is not in proxy.trusted (proxy.haproxy)");
    if (h.length > 0 && h.says) c.remote = remote_text(h.from, std::to_string(h.port));
    if (h.length > 0 && !h.says) static_cast<Pre*>(c.pre)->unsaid = true;
    return h.length;
}

void Prelogin::refuse(Reactor& r, Conn& c, const Denial& denial) {
    LOG_INFO("%s: refused: %.*s", c.remote.c_str(), static_cast<int>(denial.why.size()), denial.why.data());
    std::string json = "{\"text\":\"";
    json_escape(json, denial.told);
    json += "\"}";
    r.send(c, cb::LoginDisconnect{json});
    r.close_after_flush(c);
}

// Whom the proxy brings, if it is believed: from here on the connection is called by the address of the player - in the log, by
// the bans, by the game -, with the port that the proxy has at our end, for it says none.
bool Prelogin::is_brought(Reactor& r, Conn& c, const Denial& denial, Forwarded&& who) {
    if (denial) return refuse(r, c, denial), false;
    Pre& pre = *static_cast<Pre*>(c.pre);
    pre.uuid = who.uuid;
    pre.props = std::move(who.props);
    c.remote = remote_text(who.address, std::string_view(c.remote).substr(c.remote.rfind(':') + 1));
    return true;
}

// ---------------------------------------------------------------------------- handshake

void Prelogin::handshake(Reactor& r, Conn& c, u32 id, Reader& rd) {
    const auto h = sb::Handshake::decode(rd, proxy_.in_the_handshake() ? kMostForwardedHost : sb::Handshake::kMostHost);
    if (id != ids::handshake::sb::kIntention || !rd.done()) {
        r.close(c);
        return;
    }
    if (h.intent < 1 || h.intent > 3) {
        r.close(c);
        return;
    }
    // "if (!this.server.acceptsConnection(this.connection, details))": whatever it wants, and it is told nothing. (What a proxy
    // has put behind the host, with a NUL in front, is no part of what the client said.)
    const std::string_view said = proxy_.in_the_handshake() ? h.host.substr(0, h.host.find('\0')) : h.host;
    if (!accepts_connection(s_.allowed_connection_ids, said)) {
        LOG_INFO("%s: closed: it names no id of allowed-connection-ids", c.remote.c_str());
        r.close(c);
        return;
    }
    if (h.intent == 1) {
        r.set_phase(c, Phase::Status);
        return;
    }
    r.set_phase(c, Phase::Login);
    // ServerHandshakePacketListenerImpl.handleIntention: a transfer is not taken, whatever its client's version
    // (accepts-transfers is no setting here); then beginLogin - 754 is where vanilla's words change.
    if (h.intent == 3)
        refuse(r, c, "multiplayer.disconnect.transfers_disabled");
    else if (h.protocol != static_cast<u32>(gen::kProtocolVersion))
        refuse(
            r, c,
            static_cast<i32>(h.protocol) < 754 ? "multiplayer.disconnect.outdated_client" : "multiplayer.disconnect.incompatible",
            std::string(gen::kVersionName));
    else if (proxy_.in_the_handshake()) {
        // (Behind a header that says nothing the address is the one of who sent the header, and he is trusted: for that, not for
        // whomever he brings.)
        const Address from = static_cast<Pre*>(c.pre)->unsaid ? Address{} : address_of_remote(c.remote);
        Forwarded who;
        const Denial denial = read_bungee(proxy_, from, h.host, who);
        is_brought(r, c, denial, std::move(who));
    }
}

// ---------------------------------------------------------------------------- status

// ServerStatusPacketListenerImpl: one status_request is answered, and one ping_request, with which the connection ends - as
// it does over a second status_request. (Its reason, "multiplayer.status.request_handled", no packet of this state can say.)
void Prelogin::status(Reactor& r, Conn& c, u32 id, Reader& rd) {
    Pre& pre = *static_cast<Pre*>(c.pre);
    if (id == ids::status::sb::kStatusRequest) {
        if (!rd.done()) {
            r.close(c);
            return;
        }
        if (pre.asked) {
            r.close_after_flush(c);  // (the first may have come in one piece with this, and its answer is on its way)
            return;
        }
        pre.asked = true;
        std::string json = "{\"version\":{\"name\":\"";
        json += gen::kVersionName;
        json += "\",\"protocol\":" + std::to_string(gen::kProtocolVersion);
        json += "},\"players\":{\"max\":" + std::to_string(s_.max_players);
        json += ",\"online\":" + std::to_string(online_.load(std::memory_order_relaxed));
        json += "},\"description\":{\"text\":\"";
        json_escape(json, s_.motd);
        // (ServerStatus.enforcesSecureChat: "this.enforceSecureProfile()". Before Mojang's keys are here it is not.)
        json += enforces_secure_profile(s_, keys_) ? "\"},\"enforcesSecureChat\":true" : "\"},\"enforcesSecureChat\":false";
        if (!s_.status_contact_details.empty()) {
            json += ",\"contact\":\"";
            json_escape(json, s_.status_contact_details);
            json += '"';
        }
        json += '}';
        r.send(c, cb::StatusResponse{json});
    } else if (id == ids::status::sb::kPingRequest) {
        const u64 t = rd.be64();
        if (!rd.done()) {
            r.close(c);
            return;
        }
        r.send(c, cb::StatusPong{t});
        r.close_after_flush(c);
    } else {
        r.close(c);
    }
}

// ---------------------------------------------------------------------------- login

// ServerLoginPacketListenerImpl. What throws there, in a decoder or a handler, is what the client is told
// (Connection.exceptionCaught).
void Prelogin::login(Reactor& r, Conn& c, u32 id, Reader& rd) {
    namespace sbid = ids::login::sb;
    Pre& pre = *static_cast<Pre*>(c.pre);
    using Stage = Pre::Stage;
    const auto malformed = [&] { refuse(r, c, "disconnect.genericReason", undecodable(sbid::kNames, id)); };
    const auto illegal = [&](const char* what) {
        refuse(r, c, "disconnect.genericReason", std::string("Internal Exception: java.lang.IllegalStateException: ") + what);
    };

    if (id == sbid::kHello) {
        const auto hello = sb::LoginStart::decode(rd);
        if (!rd.done()) return malformed();
        if (pre.stage != Stage::Hello) return illegal("Unexpected hello packet");
        if (!valid_name(hello.name)) return illegal("Invalid characters in username");
        pre.name = std::string(hello.name);
        if (s_.online_mode) {
            pre.key = key_.at(static_cast<i64>(base::now_ns() / 1'000'000));
            u8 salt[8];  // (vanilla's is a RandomSource's next long, and the channel's hash on top: any number)
            crypto::random_bytes(salt, sizeof salt);
            pre.salt = load_be64(salt);
            r.send(c, cb::LoginKey{pre.salt, crypto::kServerName, pre.key->public_key(), true});
            pre.stage = Stage::Key;
        } else if (proxy_.mode == ProxyMode::kVelocity) {
            r.send(c, cb::CustomQuery{kWhoIsIt, kVelocityChannel, {&kVelocityVersion, 1}});
            pre.stage = Stage::Forward;
        } else {
            if (!proxy_.in_the_handshake()) pre.uuid = crypto::offline_uuid(pre.name);  // (there it is known already)
            finish_login(r, c);
        }
    } else if (id == sbid::kCustomQueryAnswer && pre.stage == Stage::Forward) {
        const auto answer = sb::CustomQueryAnswer::decode(rd);
        if (!rd.done()) return malformed();
        if (answer.question != kWhoIsIt) return refuse(r, c, kUnexpectedQuery);
        Forwarded who;
        const Denial denial = read_velocity(proxy_, answer.understood ? answer.data : std::span<const u8>(), who);
        std::string name = std::move(who.name);
        if (!is_brought(r, c, denial, std::move(who))) return;
        if (!valid_name(name)) return illegal("Invalid characters in username");
        pre.name = std::move(name);
        finish_login(r, c);
    } else if (id == sbid::kKey) {
        const auto key = sb::LoginKey::decode(rd);
        crypto::X25519Public shown{};
        const crypto::PublicKeyIs is = crypto::read_public_key(key.public_key, shown);
        if (!rd.done() || is == crypto::PublicKeyIs::kNone) return malformed();
        if (pre.stage != Stage::Key) return illegal("Unexpected key packet");
        // Whatever is wrong with it from here on is a "Protocol error" (handleKey catches all there is), said in the clear.
        std::array<u8, 32> secret{};
        if (is != crypto::PublicKeyIs::kX25519 || !pre.key->agree(shown, secret)) return illegal("Protocol error");
        const crypto::SessionKeys keys = crypto::session_keys(secret, {gen::kProtocolVersion, pre.salt, true},
                                                              {crypto::kServerName, pre.key->public_key()}, {pre.name, shown});
        if (!crypto::same_secret(keys.integrity, key.signature)) {
            LOG_WARN("%s: Signature mismatch, potential tampering detected!", c.remote.c_str());
            return illegal("Protocol error");
        }
        pre.to_client = keys.to_client;
        pre.to_server = keys.to_server;
        pre.key.reset();
        pre.stage = Stage::Auth;
        r.is_ours(c, true);
        Reactor* rp = &r;
        const u32 slot = c.slot, gen = c.gen;
        pre.request = auth_->verify(pre.name, keys.authentication, [this, rp, slot, gen](AuthResult&& res) {
            rp->run_on_loop([this, rp, slot, gen, res = std::move(res)]() {
                Conn* conn = rp->lookup(slot, gen);
                if (!conn || !conn->pre) return;  // gone while we were asking, or sent away
                Pre& p = *static_cast<Pre*>(conn->pre);
                if (p.stage != Pre::Stage::Auth) return;
                rp->is_ours(*conn, false);
                if (!res.ok) {
                    LOG_INFO("%s: login of '%s' refused: %s", conn->remote.c_str(), p.name.c_str(), res.error.c_str());
                    disconnect(*rp, *conn,
                               res.unavailable ? "multiplayer.disconnect.authservers_down"
                                               : "multiplayer.disconnect.unverified_username");
                    return;
                }
                // (The name stays the one it said, whatever the answer calls it: authlib's hasJoinedServer, "new
                // GameProfile(response.id(), profileName, ...)".)
                p.uuid = res.uuid;
                p.props = res.props;
                rp->send(*conn, cb::ApplyOptions{cb::connection_option::kEncryption});
                p.stage = Pre::Stage::Apply;
            });
        });
    } else if (id == sbid::kOptionsApplied) {
        if (!rd.done()) return malformed();
        if (pre.stage != Stage::Apply) return illegal("Unexpected acknowledgement packet");
        // This packet is the last that is plain, either way: its client reads what it is sent enciphered since it was told to,
        // and was sent nothing since.
        r.enable_encryption(c, pre.to_server, pre.to_client);
        finish_login(r, c);
    } else if (id == sbid::kLoginAcknowledged) {
        if (!rd.done()) return malformed();
        // What `login_finished` has switched on, both ways: this packet is the last that is not deflated. (Before it is asked
        // whether it was its turn: "this.applyConnectionOptions(this.loginFinishedPacketEnableOptions())" comes first, so who
        // sends it too soon is told so in a frame of the other kind.)
        if (s_.compression_threshold >= 0) r.set_compression(c, s_.compression_threshold);
        if (pre.stage != Stage::Ack) return illegal("Unexpected login acknowledgement packet");
        r.set_phase(c, Phase::Config);
        r.send(c, cb::ConfigBrand{s_.brand});
        r.send(c, cb::EnabledFeatures{burst_.features()});
        r.send(c, cb::SelectKnownPacks{});
        pre.stage = Stage::KnownPacks;
    } else if (id == sbid::kCustomQueryAnswer || id == sbid::kCookieResponse) {
        // handleCustomQueryPacket, handleCookieResponse: nothing asks for either - but for the one question to a proxy, above.
        refuse(r, c, kUnexpectedQuery);
    } else {
        malformed();  // (an id that is none)
    }
}

// PlayerList.canPlayerLogin: told here, before its client goes on to the configuration and the server has done anything for it.
// (The hub asks the same once more when it is through with that: Hub::on_join.)
bool Prelogin::may_come_in(Reactor& r, Conn& c, const Uuid& who, const std::string& name) {
    const std::shared_ptr<const Door::Snapshot> door = door_.look();
    const Address from = address_of_remote(c.remote);
    if (from == Address{}) {  // (its socket is gone, or the system says nothing of it: no ban by address could be asked)
        r.close(c);
        return false;
    }
    if (const Refusal no = refusal(door->access, door->ops, who, from, wall_ms())) {
        LOG_INFO("%s: login of '%s' refused: %s", c.remote.c_str(), name.c_str(), no.text().plain().c_str());
        r.send(c, cb::LoginDisconnect{no.json()});
        r.close_after_flush(c);
        return false;
    }
    if (online_.load(std::memory_order_relaxed) >= s_.max_players && !bypasses_limit(door->ops, who)) {
        refuse(r, c, "multiplayer.disconnect.server_full");
        return false;
    }
    return true;
}

void Prelogin::finish_login(Reactor& r, Conn& c) {
    Pre& pre = *static_cast<Pre*>(c.pre);
    // Whether chat is enforced is said to a client once, in `login`, and what it shows of its key is looked at once, by Mojang's:
    // whoever comes in as the server has only just started waits for the first word about those, whoever has said who it is.
    if (UNLIKELY(!keys_.answered())) {
        pre.stage = Pre::Stage::Wait;
        r.is_ours(c, true);
        return keys_.when_answered([this, rp = &r, slot = c.slot, gen = c.gen] {
            rp->run_on_loop([this, rp, slot, gen] {
                Conn* conn = rp->lookup(slot, gen);
                if (!conn || !conn->pre || static_cast<Pre*>(conn->pre)->stage != Pre::Stage::Wait) return;
                rp->is_ours(*conn, false);
                finish_login(*rp, *conn);
            });
        });
    }
    if (!may_come_in(r, c, pre.uuid, pre.name)) return;
    // (Neither of the two is deflated, nor is the answer: it begins behind `login_acknowledged`.)
    const bool deflates = s_.compression_threshold >= 0;
    if (deflates) r.send(c, cb::SetupCompression{s_.compression_threshold});
    std::vector<ProfileProperty> props;
    props.reserve(pre.props.size());
    for (const auto& p : pre.props) props.push_back({p.name, p.value, p.signature});
    const u8 options = deflates ? cb::connection_option::kCompression : u8{0};
    r.send(c, cb::LoginFinished{pre.uuid, pre.name, props, session_id_, options});
    pre.stage = Pre::Stage::Ack;
}

// ---------------------------------------------------------------------------- configuration

// What cannot be read ends the connection, as in play (Game::on_packet) - and so do answers to what nobody asked: a handler that
// throws puts its client out (ServerCommonPacketListenerImpl.onPacketError; until 26.4 it was a line in the log). The rest
// a client may say at any time and as often as it likes: it has the time and the bytes of a login (ReactorConfig:
// prelogin_timeout_ns, most_before_play).
void Prelogin::config(Reactor& r, Conn& c, u32 id, Reader& rd) {
    namespace sbid = ids::configuration::sb;
    Pre& pre = *static_cast<Pre*>(c.pre);
    using Stage = Pre::Stage;
    const auto malformed = [&] { refuse(r, c, "disconnect.genericReason", undecodable(sbid::kNames, id)); };
    const auto failed = [&] { refuse(r, c, "disconnect.packetError"); };  // Connection.PACKET_HANDLER_ERROR_DISCONNECT_REASON

    if (id == sbid::kClientInformation) {
        const auto info = sb::ClientInformation::decode(rd);
        if (!rd.done()) return malformed();
        if (info.view_distance >= 2) pre.view_distance = static_cast<u8>(info.view_distance);
        pre.skin_parts = info.skin_parts;
        pre.main_hand = info.main_hand == 1 ? 1 : 0;  // HumanoidArm.BY_ID: anything unknown is LEFT
        pre.chat_visibility = sb::ClientInformation::visibility(info.chat_visibility);
    } else if (id == sbid::kSelectKnownPacks) {
        // We send registry entries by name only, which is valid only if the client has the
        // vanilla data of exactly our version.
        bool has_core = false;
        const u32 n = rd.varint();  // (ServerboundSelectKnownPacks: list(64))
        for (u32 i = 0; i < n && i < 64 && rd.ok; ++i) {
            const auto ns = rd.utf(32767), pid = rd.utf(32767), ver = rd.utf(32767);
            if (ns == "minecraft" && pid == "core" && ver == gen::kVersionName) has_core = true;
        }
        if (n > 64 || !rd.done()) return malformed();
        if (pre.stage != Stage::KnownPacks) return failed();  // finishCurrentTask: "Unexpected request for task finish, ..."
        if (!has_core) {
            config_kick(r, c, "This server needs the vanilla data pack of your client (minecraft:core).");
            return;
        }
        const std::shared_ptr<const packs::ConfigBurst::Told> told = burst_.look();
        r.send_raw_frames(c, {told->frames.data, told->frames.len});
        pre.tags = told->tags;
        r.send(c, cb::FinishConfiguration{});
        pre.stage = Stage::Finish;
    } else if (id == sbid::kFinishConfiguration) {
        if (!rd.done()) return malformed();
        if (pre.stage != Stage::Finish) return failed();
        JoinInfo j;
        j.uuid = pre.uuid;
        j.name = std::move(pre.name);
        j.props = std::move(pre.props);
        j.view_distance = pre.view_distance;
        j.skin_parts = pre.skin_parts;
        j.chat_visibility = pre.chat_visibility;
        j.main_hand = pre.main_hand;
        j.tags = pre.tags;
        j.remote = c.remote;
        j.said = std::move(pre.said);
        base::ByteBuf blob(512);
        encode_join(blob, j);
        delete &pre;
        c.pre = nullptr;
        if (!r.promote_to_play(c, {blob.data, blob.len})) {
            LOG_WARN("%s: could not hand '%s' to the hub: its profile is too large", c.remote.c_str(), j.name.c_str());
            r.close(c);
        }
    } else if (id == sbid::kKeepAlive) {
        // ServerCommonPacketListenerImpl.handleKeepAlive: an answer to none. (Vanilla sends them here too, for as long as a
        // resource pack may take: this server has the login's deadline.)
        refuse(r, c, "disconnect.timeout");
    } else if (id == sbid::kCookieResponse) {
        refuse(r, c, kUnexpectedQuery);
    } else if (id == sbid::kCustomClickAction) {
        const auto click = sb::CustomClickAction::decode(rd);
        if (!rd.done() || !readable(click)) return malformed();
    } else if (id == sbid::kCustomPayload) {
        switch (pre.said.take(rd)) {
            case ClientSays::Took::kFine: return;
            case ClientSays::Took::kUnreadable: return malformed();
            case ClientSays::Took::kFails: return failed();
        }
    } else if (id == sbid::kPong) {
        rd.be32();
        if (!rd.done()) return malformed();
    } else if (id == sbid::kResourcePack) {
        const auto said = sb::ResourcePack::decode(rd);
        if (!rd.done()) return malformed();
        // handleResourcePackResponse: "if (packet.action().isTerminal())
        // finishCurrentTask(ServerResourcePackConfigurationTask.TYPE)"
        // - and no client is asked to take a pack here.
        if (said.terminal()) return failed();
    } else if (id == sbid::kAcceptCodeOfConduct) {
        if (!rd.done()) return malformed();
        failed();  // finishCurrentTask, of who was not asked to accept one
    } else {
        malformed();  // an id there is not
    }
    // (pong: nobody asked; nor does custom_click_action come to anything, as in play.)
}

}  // namespace server
