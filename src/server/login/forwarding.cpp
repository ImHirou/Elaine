// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/login/forwarding.hpp"

#include <yyjson.h>

#include <algorithm>
#include <charconv>

#include "base/log.hpp"
#include "crypto/auth.hpp"
#include "crypto/hmac.hpp"
#include "proto/wire.hpp"

namespace server {

namespace {

constexpr std::string_view kVelocityOnly = "This server requires you to connect with Velocity.";
constexpr std::string_view kUnverified = "Unable to verify player details";
constexpr std::string_view kNoForwarding =
    "If you wish to use IP forwarding, please enable it in your BungeeCord config as well!";
constexpr std::string_view kProxyOnly = "This server can only be joined through its proxy.";

constexpr std::string_view kToken = "bungeeguard-token";

// ByteBufCodecs.GAME_PROFILE_PROPERTIES: "readCount(input, 16)", "Utf8String.read(input, 64)", 32767, 1024. Each client that is
// shown the player reads them so, and one property too many would close the connection of them all.
constexpr u32 kMostProperties = 16, kMostName = 64, kMostValue = 32767, kMostSignature = 1024;

std::span<const u8> bytes_of(std::string_view s) { return {reinterpret_cast<const u8*>(s.data()), s.size()}; }

// A number as these texts have it: digits, none of them a nought too many.
bool parse_number(std::string_view text, u32 most, u32& out) {
    if (text.empty() || (text.size() > 1 && text[0] == '0')) return false;
    const auto [p, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc() && p == text.data() + text.size() && out <= most;
}

// An address somebody is said to have. (All nought is what this server calls one that it does not know.)
bool forwarded_address(std::string_view text, Address& out) { return parse_address(text, out) && out != Address{}; }

// [{"name": ..., "value": ..., "signature": ...}]: a signature that is null or empty is none.
bool read_properties(std::string_view json, std::vector<Property>& out) {
    yyjson_doc* const doc = yyjson_read(json.data(), json.size(), 0);
    yyjson_val* const all = yyjson_doc_get_root(doc);
    bool ok = yyjson_is_arr(all);
    const auto text = [&](yyjson_val* v, u32 most) -> std::string_view {
        const std::string_view s(yyjson_get_str(v), yyjson_get_len(v));
        ok = ok && proto::utf16_length(s) <= most;
        return s;
    };
    usize i, n;
    yyjson_val* one;
    yyjson_arr_foreach(all, i, n, one) {
        yyjson_val* const name = yyjson_obj_get(one, "name");
        yyjson_val* const value = yyjson_obj_get(one, "value");
        yyjson_val* const sig = yyjson_obj_get(one, "signature");
        ok = ok && yyjson_is_str(name) && yyjson_is_str(value) && (!sig || yyjson_is_null(sig) || yyjson_is_str(sig));
        if (!ok) break;
        Property& p = out.emplace_back();
        p.name = text(name, kMostName);
        p.value = text(value, kMostValue);
        if (yyjson_is_str(sig)) p.signature = text(sig, kMostSignature);
    }
    yyjson_doc_free(doc);
    return ok;
}

// BungeeGuard's token, out of the profile before anybody sees it: how many there were, and whether one is ours. In every mode,
// asked for or not - a profile is told to every client, and other servers behind the proxy may still ask for it.
struct Tokens {
    u32 count = 0;
    bool known = false;
};
Tokens take_tokens(const Proxy& proxy, std::vector<Property>& props) {
    Tokens out;
    std::erase_if(props, [&](const Property& p) {
        if (p.name != kToken) return false;
        ++out.count;
        for (const std::string& token : proxy.tokens) out.known |= crypto::same_secret(bytes_of(p.value), bytes_of(token));
        return true;
    });
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------- the options

bool AddressNet::has(const Address& a) const {
    const u64 hi = bits == 0 ? 0 : bits >= 64 ? ~0ull : ~0ull << (64 - bits);
    const u64 lo = bits <= 64 ? 0 : ~0ull << (128 - bits);
    return ((a.hi ^ base.hi) & hi) == 0 && ((a.lo ^ base.lo) & lo) == 0;
}

// (2000::/3 is what of IPv6 is given to anybody.)
bool AddressNet::holds_everybody() const {
    return (bits <= 96 && has(v4_address(0))) || (bits <= 3 && has({0x2000ull << 48, 0}));
}

bool parse_net(std::string_view text, AddressNet& out) {
    const usize slash = text.find('/');
    const std::string_view address = text.substr(0, slash);
    if (!parse_address(address, out.base)) return false;
    out.bits = 128;
    if (slash == std::string_view::npos) return true;
    // (An IPv4 address is the last thirty-two bits of an Address.)
    const u32 whole = address.find(':') == std::string_view::npos ? 32 : 128;
    u32 bits;
    if (!parse_number(text.substr(slash + 1), whole, bits)) return false;
    out.bits = 128 - whole + bits;
    return true;
}

bool Proxy::trusts(const Address& a) const {
    return a != Address{} && std::any_of(trusted.begin(), trusted.end(), [&](const AddressNet& net) { return net.has(a); });
}

namespace {

// The secret, where there is one: as the option has it, or as Velocity takes it out of its forwarding.secret - its lines one
// behind the other, and nothing else of them away.
bool read_secret(const Options& options, std::string& out, std::string& err) {
    const auto& o = options.proxy;
    out = o.secret;
    if (o.secret_file.empty()) return true;
    if (!o.secret.empty()) {
        err = "proxy.secret and proxy.secret_file are both set: which is it?";
        return false;
    }
    std::string why;
    switch (read_file(o.secret_file, out, why)) {
        case ReadFile::kMissing: why = "there is no such file"; break;
        case ReadFile::kBad: break;
        case ReadFile::kThere:
            std::erase_if(out, [](char c) { return c == '\n' || c == '\r'; });
            if (!out.empty()) return true;
            why = "it is empty";
    }
    err = "proxy.secret_file: " + o.secret_file + ": " + why;
    return false;
}

}  // namespace

bool open_proxy(const Settings& s, Proxy& out, std::string& err) {
    const auto& o = s.options.proxy;
    out = {};
    out.mode = static_cast<ProxyMode>(o.mode);
    out.haproxy = o.haproxy;
    for (const std::string& text : o.trusted) {
        if (parse_net(text, out.trusted.emplace_back())) continue;
        err = "proxy.trusted: '" + text + "' is no address and no net (10.0.0.0/8, ::1)";
        return false;
    }
    const bool velocity = out.mode == ProxyMode::kVelocity, guarded = out.mode == ProxyMode::kBungeeguard;
    const bool unproven = out.mode == ProxyMode::kBungeecord;
    const std::string mode = "proxy.mode is " + std::string(kProxyModes[o.mode]);
    // A proof that somebody has set up, and that nobody would ask for: the mode is forgotten, or another than was meant.
    if (!velocity && !guarded && (!o.secret.empty() || !o.secret_file.empty())) {
        err = mode + ", but a secret is set, which nobody would be asked for: the mode that asks is velocity";
        return false;
    }
    if (!guarded && !o.tokens.empty()) {
        err = mode + ", but proxy.tokens are set, which nobody would be asked for: the mode that asks is bungeeguard";
        return false;
    }
    if (out.mode != ProxyMode::kNone && s.online_mode) {
        err = mode + ": online-mode is to be false in server.properties. It is the proxy that asks Mojang who somebody is";
        return false;
    }
    if (out.trusted.empty() && (out.haproxy || unproven)) {
        err = "proxy.trusted is empty: nobody could connect";
        return false;
    }
    const bool everybody =
        std::any_of(out.trusted.begin(), out.trusted.end(), [](const AddressNet& net) { return net.holds_everybody(); });
    if (everybody && unproven) {
        err = mode + ", and proxy.trusted has a net with everybody in it: whoever is in it can be any player, and any operator";
        return false;
    }
    if (everybody && out.haproxy)
        LOG_WARN(
            "proxy.trusted has a net with everybody in it: anybody may say from where he comes, and no ban by address holds");
    if (!read_secret(s.options, out.secret, err)) return false;
    if (velocity && out.secret.empty()) {
        err = mode + ": proxy.secret_file is to name the file with Velocity's secret, or proxy.secret to have it";
        return false;
    }
    if (guarded) {
        // (Velocity in a mode of that name sends its secret for a token.)
        out.tokens = o.tokens;
        if (!out.secret.empty()) out.tokens.push_back(std::move(out.secret));
        out.secret.clear();
        if (out.tokens.empty() || std::any_of(out.tokens.begin(), out.tokens.end(), [](const auto& t) { return t.empty(); })) {
            err = mode + ": proxy.tokens is to have the proxy's token, and no empty one - or proxy.secret_file to name its file";
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------- who somebody is

Denial read_velocity(const Proxy& proxy, std::span<const u8> answer, Forwarded& out) {
    constexpr usize kMac = 32;
    if (answer.empty()) return {kVelocityOnly, "nothing was forwarded"};
    if (answer.size() < kMac) return {kUnverified, "what was forwarded is not signed"};
    const std::span<const u8> said = answer.subspan(kMac);
    if (!crypto::same_secret(crypto::hmac_sha256(proxy.secret, said), answer.first(kMac)))
        return {kUnverified, "what was forwarded is not signed with this server's secret"};
    proto::Reader r(said);
    const u32 version = r.varint();
    if (r.ok && (version == 0 || version > kVelocityVersion))
        return {kUnverified, "what was forwarded is of a version that was not asked for"};
    const std::string address(r.utf(255));
    out.uuid = r.uuid();
    out.name = r.utf(16);
    const u32 n = r.varint();
    r.ok = r.ok && n <= kMostProperties;
    for (u32 i = 0; i < n && r.ok; ++i) {
        Property& p = out.props.emplace_back();
        p.name = r.utf(kMostName);
        p.value = r.utf(kMostValue);
        if (r.boolean()) p.signature = r.utf(kMostSignature);
    }
    if (!r.done()) return {kUnverified, "what was forwarded cannot be read"};
    take_tokens(proxy, out.props);
    if (!forwarded_address(address, out.address)) return {kUnverified, "the address that was forwarded is none"};
    if (out.uuid == Uuid{}) return {kUnverified, "the UUID that was forwarded is nobody's"};
    return {};
}

Denial read_bungee(const Proxy& proxy, const Address& from, std::string_view host, Forwarded& out) {
    const bool guarded = proxy.mode == ProxyMode::kBungeeguard;
    if (!guarded && from == Address{}) return {kProxyOnly, "it is not known from where it comes (a PROXY header may not say)"};
    if (!guarded && !proxy.trusts(from))
        return {kProxyOnly, "it is not in proxy.trusted, and nobody else may say who somebody is"};
    std::string_view parts[4];
    usize n = 0;
    for (bool more = true; more; ++n) {
        if (n == std::size(parts)) return {kNoForwarding, "the handshake has more in it than BungeeCord forwards"};
        const usize end = host.find('\0');
        parts[n] = host.substr(0, end);
        more = end != std::string_view::npos;
        if (more) host.remove_prefix(end + 1);
    }
    if (n < 3) return {kNoForwarding, "nothing was forwarded in the handshake"};
    if (n == 4 && !read_properties(parts[3], out.props))
        return {kUnverified, "the properties that were forwarded cannot be read"};
    const Tokens tokens = take_tokens(proxy, out.props);
    if (guarded && tokens.count == 0) return {kUnverified, "no token of BungeeGuard's was forwarded"};
    if (guarded && (tokens.count > 1 || !tokens.known))
        return {kUnverified, "the token that was forwarded is none of this server's"};
    if (out.props.size() > kMostProperties) return {kUnverified, "more properties were forwarded than a profile can have"};
    if (!forwarded_address(parts[1], out.address)) return {kUnverified, "the address that was forwarded is none"};
    if (!crypto::uuid_from_string(parts[2], out.uuid) || out.uuid == Uuid{})
        return {kUnverified, "the UUID that was forwarded is nobody's"};
    return {};
}

// ---------------------------------------------------------------------------- where somebody comes from

namespace {

constexpr std::string_view kLine = "PROXY ";
constexpr std::string_view kBinary("\r\n\r\n\0\r\nQUIT\n", 12);
constexpr ProxyHeader kNoHeader{-1, false, {}, 0};

// "PROXY TCP4 192.0.2.1 198.51.100.1 56324 25565\r\n": who, to whom, and the two ports; or "PROXY UNKNOWN", whatever stands
// behind that. 107 bytes at the most.
ProxyHeader read_line(std::string_view got) {
    constexpr usize kMost = 107;
    const usize end = got.substr(0, kMost).find("\r\n");
    if (end == std::string_view::npos) return got.size() < kMost ? ProxyHeader{} : kNoHeader;
    ProxyHeader h;
    h.length = static_cast<i32>(end) + 2;
    std::string_view rest = got.substr(kLine.size(), end - kLine.size());
    std::string_view words[5];
    usize n = 0;
    for (bool more = true; more; ++n) {
        if (n == 1 && words[0] == "UNKNOWN") return h;
        if (n == std::size(words)) return kNoHeader;
        const usize space = rest.find(' ');
        words[n] = rest.substr(0, space);
        more = space != std::string_view::npos;
        if (more) rest.remove_prefix(space + 1);
    }
    if (n == 1 && words[0] == "UNKNOWN") return h;
    const bool v4 = words[0] == "TCP4";
    if (n != std::size(words) || (!v4 && words[0] != "TCP6")) return kNoHeader;
    const auto address = [v4](std::string_view text, Address& out) {
        const bool colon = text.find(':') != std::string_view::npos;
        return colon != v4 && text.find('%') == std::string_view::npos && parse_address(text, out);
    };
    Address to;
    u32 port, to_port;
    if (!address(words[1], h.from) || !address(words[2], to) || !parse_number(words[3], 65535, port) ||
        !parse_number(words[4], 65535, to_port))
        return kNoHeader;
    h.port = static_cast<u16>(port);
    h.says = true;
    return h;
}

// Twelve bytes that no other protocol begins with, a byte with the version and the command, one with the family and the kind of
// its sockets, how many bytes follow (16 bits) - and those: the two addresses, the two ports, and what else the proxy has to
// say, each with its length (TLVs), which nobody here asks for. A family that there is and that is no TCP says nothing here:
// "falls back to the UNSPEC mode for the valid combinations above that it does not support".
ProxyHeader read_binary(std::span<const u8> got) {
    constexpr usize kHead = 16;
    constexpr u8 kUnspecified = 0x00, kTcp4 = 0x11, kUdp4 = 0x12, kTcp6 = 0x21, kUdp6 = 0x22, kUnixStream = 0x31,
                 kUnixDatagram = 0x32;
    if (got.size() < kHead) return {};
    const u8 version = got[12] >> 4, command = got[12] & 15, family = got[13];
    const usize n = load_be16(got.data() + 14);
    if (version != 2 || command > 1) return kNoHeader;
    ProxyHeader h;
    const bool local = command == 0;  // LOCAL: the proxy's own doing, whatever the family says
    if (!local) {
        const usize takes = family == kTcp4 ? 12 : family == kTcp6 ? 36 : 0;
        const bool silent =
            family == kUnspecified || family == kUdp4 || family == kUdp6 || family == kUnixStream || family == kUnixDatagram;
        if ((takes == 0 && !silent) || n < takes) return kNoHeader;
        h.says = takes != 0;
    }
    if (got.size() < kHead + n) return {};
    h.length = static_cast<i32>(kHead + n);
    if (!h.says) return h;
    const u8* const at = got.data() + kHead;
    h.from = family == kTcp4 ? v4_address(load_be32(at)) : Address{load_be64(at), load_be64(at + 8)};
    h.port = load_be16(at + (family == kTcp4 ? 8 : 32));
    return h;
}

}  // namespace

ProxyHeader read_proxy_header(std::span<const u8> got) {
    const std::string_view text(reinterpret_cast<const char*>(got.data()), got.size());
    for (const std::string_view begins : {kLine, kBinary}) {
        const usize n = std::min(text.size(), begins.size());
        if (text.substr(0, n) != begins.substr(0, n)) continue;
        if (n < begins.size()) return {};
        return begins == kLine ? read_line(text) : read_binary(got);
    }
    return kNoHeader;
}

std::string remote_text(const Address& a, std::string_view port) { return address_text(a) + ":" + std::string(port); }

}  // namespace server
