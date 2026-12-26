// SPDX-License-Identifier: GPL-3.0-or-later
// The server behind a proxy - docs/conventions/proxies.md: what a proxy says of whom it brings, why that is believed, and the
// header that says from where somebody comes. None of it is vanilla's: these are the proxies' own protocols.
//
// Pure, but for open_proxy, which reads a file: no socket and no thread. What is read of a stranger ends in a profile, or in
// words.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "server/access.hpp"
#include "server/login/session_auth.hpp"
#include "server/settings.hpp"

namespace server {

// How the proxy says whom it brings: the words of the option proxy.mode, in their order.
enum class ProxyMode : u8 { kNone, kVelocity, kBungeecord, kBungeeguard };
inline constexpr std::string_view kProxyModes[] = {"none", "velocity", "bungeecord", "bungeeguard"};

// The addresses that begin with the same `bits` bits as `base`: "10.0.0.0/8", "::1".
struct AddressNet {
    Address base{};
    u32 bits = 128;
    bool has(const Address& a) const;
    bool holds_everybody() const;  // all of IPv4, or of IPv6
};
bool parse_net(std::string_view text, AddressNet& out);

// The options' group `proxy`, looked over and made ready: once, before the server listens.
struct Proxy {
    ProxyMode mode = ProxyMode::kNone;
    bool haproxy = false;             // every connection begins with a header (read_proxy_header)
    std::string secret;               // Velocity's
    std::vector<std::string> tokens;  // BungeeGuard's: any of them (the secret among them, where there is one)
    std::vector<AddressNet> trusted;  // who is asked for no proof: BungeeCord, and whoever sends the header

    bool in_the_handshake() const { return mode == ProxyMode::kBungeecord || mode == ProxyMode::kBungeeguard; }
    bool trusts(const Address& a) const;
};
// False, with `err`: the server is not to start. (`err` names an option or a file, never what is in it.)
bool open_proxy(const Settings& s, Proxy& out, std::string& err);

// ---------------------------------------------------------------------------- who somebody is

struct Forwarded {
    Address address{};
    Uuid uuid{};
    std::string name;  // Velocity's; BungeeCord sends it where every client does
    std::vector<Property> props;
};

// Why somebody is not let in: what the player is told - words of the proxies' world, no key of a client's language file -, and
// what the log says. Neither: what was forwarded is believed.
struct Denial {
    std::string_view told{}, why{};
    explicit operator bool() const { return !told.empty(); }
};

// Velocity's "modern" forwarding: asked for in the login state on this channel, with one byte: the highest version that is
// understood. (Those above the first are for what old clients signed their chat with, and for one that says it is not sent.)
inline constexpr std::string_view kVelocityChannel = "velocity:player_info";
inline constexpr u8 kVelocityVersion = 1;
// `answer`: 32 bytes, the HMAC-SHA256 of all that follows by the secret; the version, the address, the UUID, the name, the
// properties.
Denial read_velocity(const Proxy& proxy, std::span<const u8> answer, Forwarded& out);

// BungeeCord's: the address in the handshake is "host \0 address \0 uuid" and, where there are any, "\0 properties as JSON".
// `from`: who is connected; nought where that is not known, and then it is nobody who is trusted. A String of a packet's is 32767
// characters at the most, and here it may be.
inline constexpr u32 kMostForwardedHost = 32767;
Denial read_bungee(const Proxy& proxy, const Address& from, std::string_view host, Forwarded& out);

// ---------------------------------------------------------------------------- where somebody comes from

// HAProxy's PROXY protocol, version 1 (a line) or 2 (binary): what stands in front of the first byte of a connection.
struct ProxyHeader {
    i32 length = 0;  // how many bytes it is; 0: more of it is to come; -1: this is none
    bool says =
        false;  // from where: `from` and `port` - or nothing, and then it is the socket's own (a health check of the proxy's)
    Address from{};
    u16 port = 0;
};
ProxyHeader read_proxy_header(std::span<const u8> got);

// An address as a connection is called (net::Conn::remote).
std::string remote_text(const Address& a, std::string_view port);

}  // namespace server
