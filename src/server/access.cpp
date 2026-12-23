// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/access.hpp"

#include <yyjson.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "base/log.hpp"
#include "base/platform.hpp"
#include "crypto/auth.hpp"
#include "proto/wire.hpp"
#include "server/custom_bars.hpp"
#include "server/save/files.hpp"

namespace server {

// ---------------------------------------------------------------------------- an address

namespace {

i32 hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// InetAddresses.textToNumericFormatV4 with parseOctet
bool parse_v4(std::string_view s, u8 (&out)[4]) {
    if (std::count(s.begin(), s.end(), '.') != 3) return false;
    for (u8& octet : out) {
        const std::string_view part = s.substr(0, s.find('.'));
        s.remove_prefix(std::min(s.size(), part.size() + 1));
        if (part.empty() || part.size() > 3 || (part.size() > 1 && part[0] == '0')) return false;
        u32 v = 0;
        for (const char c : part) {
            if (c < '0' || c > '9') return false;
            v = v * 10 + static_cast<u32>(c - '0');
        }
        if (v > 255) return false;
        octet = static_cast<u8>(v);
    }
    return true;
}

// InetAddresses.textToNumericFormatV6 with parseHextet: `s` has nothing in it but hexadecimal digits and two colons at the least.
bool parse_v6(std::string_view s, u8 (&out)[16]) {
    const i32 colons = static_cast<i32>(std::count(s.begin(), s.end(), ':'));
    const usize n = s.size();
    if (colons < 2 || colons > 8) return false;
    i32 skipped = 8 - (colons + 1);
    bool shortened = false;
    for (usize i = 0; i + 1 < n; ++i) {
        if (s[i] != ':' || s[i + 1] != ':') continue;
        if (shortened) return false;
        shortened = true;
        ++skipped;
        if (i == 0) ++skipped;
        if (i == n - 2) ++skipped;
    }
    if ((s[0] == ':' && s[1] != ':') || (s[n - 1] == ':' && s[n - 2] != ':')) return false;
    if (shortened ? skipped <= 0 : colons != 7) return false;
    std::fill(std::begin(out), std::end(out), u8{0});
    usize at = 0;
    for (usize start = s[0] == ':' ? 1 : 0; start < n;) {
        const usize end = std::min(s.find(':', start), n);
        if (s[start] == ':') {
            at += 2 * static_cast<usize>(skipped);
        } else {
            if (end - start > 4 || at + 2 > sizeof out) return false;
            u32 v = 0;
            for (usize i = start; i < end; ++i) v = v << 4 | static_cast<u32>(hex_digit(s[i]));
            store_be16(out + at, static_cast<u16>(v));
            at += 2;
        }
        start = end + 1;
    }
    return at == sizeof out;
}

constexpr u64 kMapped = 0xFFFFull << 32;  // ::ffff:0:0/96, the lower half

}  // namespace

// ipStringToBytes
bool parse_address(std::string_view text, Address& out) {
    bool colon = false, dot = false;
    usize percent = std::string_view::npos;
    for (usize i = 0; i < text.size() && percent == std::string_view::npos; ++i) {
        const char c = text[i];
        if (c == '.') {
            dot = true;
        } else if (c == ':') {
            if (dot) return false;
            colon = true;
        } else if (c == '%') {
            percent = i;
        } else if (hex_digit(c) < 0) {
            return false;
        }
    }
    u8 v4[4];
    if (!colon) {
        if (!dot || percent != std::string_view::npos || !parse_v4(text, v4)) return false;
        out = {0, kMapped | load_be32(v4)};
        return true;
    }
    std::string s(text.substr(0, percent));
    if (dot) {  // convertDottedQuadToHex: of the whole text, where an interface behind the numbers is no number
        if (percent != std::string_view::npos) return false;
        const usize last = s.rfind(':');
        if (!parse_v4(std::string_view(s).substr(last + 1), v4)) return false;
        char two[16];
        std::snprintf(two, sizeof two, "%x:%x", load_be16(v4), load_be16(v4 + 2));
        s.resize(last + 1);
        s += two;
    }
    u8 bytes[16];
    if (!parse_v6(s, bytes)) return false;
    out = {load_be64(bytes), load_be64(bytes + 8)};
    return true;
}

// toAddrString: compressLongestRunOfZeroes, hextetsToIPv6String.
std::string address_text(const Address& a) {
    char part[8];
    std::string out;
    if (a.hi == 0 && (a.lo >> 32) == 0xFFFF) {
        for (i32 shift = 24; shift >= 0; shift -= 8) {
            std::snprintf(part, sizeof part, "%u", static_cast<u32>(a.lo >> shift) & 0xFF);
            out += part;
            if (shift) out += '.';
        }
        return out;
    }
    std::array<u32, 8> h;
    for (u32 i = 0; i < 8; ++i) h[i] = static_cast<u32>((i < 4 ? a.hi : a.lo) >> (48 - 16 * (i % 4))) & 0xFFFF;
    u32 best = 0, length = 1;  // (one nought alone is written)
    for (u32 i = 0; i < 8;) {
        u32 end = i;
        while (end < 8 && h[end] == 0) ++end;
        if (end - i > length) best = i, length = end - i;
        i = std::max(end, i + 1);
    }
    for (u32 i = 0; i < 8;) {
        if (length > 1 && i == best) {
            out += "::";
            i += length;
            continue;
        }
        if (!out.empty() && out.back() != ':') out += ':';
        std::snprintf(part, sizeof part, "%x", h[i++]);
        out += part;
    }
    return out;
}

Address address_of_remote(std::string_view remote) {
    Address a;
    return parse_address(remote.substr(0, remote.rfind(':')), a) ? a : Address{};
}

// ---------------------------------------------------------------------------- dates

namespace {

constexpr i64 kDay = 24 * 60 * 60;
constexpr i64 floor_div(i64 a, i64 b) { return a / b - (a % b < 0); }

// Days from 1970-01-01 to that day of the Gregorian calendar.
constexpr i64 days_from_civil(i64 y, i64 m, i64 d) {
    y -= m <= 2;
    const i64 era = floor_div(y, 400), of_era = y - era * 400;
    const i64 of_year = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + of_era * 365 + of_era / 4 - of_era / 100 + of_year - 719468;
}
static_assert(days_from_civil(1970, 1, 1) == 0 && days_from_civil(2000, 3, 1) == 11017 && days_from_civil(1969, 12, 31) == -1);

// The time of day where the server is, and how many minutes that is ahead of UTC.
i64 local(i64 ms, std::tm& t) {
    const i64 seconds = floor_div(ms, 1000);
    base::local_time(static_cast<std::time_t>(seconds), t);
    const i64 there =
        days_from_civil(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday) * 86400 + t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec;
    const i64 ahead = there - seconds;
    if (LIKELY(ahead > -kDay && ahead < kDay)) return floor_div(ahead, 60);
    // (A year this system's calendar does not reach - Windows' ends with 3000, and "9999-12-31" is what somebody writes who means
    // for ever: such a date is told in UTC, for a ban that is written wrong is one that has run out.)
    t = {};
    const i64 days = floor_div(seconds, kDay), of_day = seconds - days * kDay;
    const i64 z = days + 719468, era = floor_div(z, 146097), of_era = z - era * 146097;
    const i64 year = (of_era - of_era / 1460 + of_era / 36524 - of_era / 146096) / 365;
    const i64 of_year = of_era - (365 * year + year / 4 - year / 100), month = (5 * of_year + 2) / 153;
    t.tm_mday = static_cast<int>(of_year - (153 * month + 2) / 5 + 1);
    t.tm_mon = static_cast<int>(month < 10 ? month + 2 : month - 10);
    t.tm_year = static_cast<int>(year + era * 400 + (month >= 10) - 1900);
    t.tm_hour = static_cast<int>(of_day / 3600), t.tm_min = static_cast<int>(of_day / 60 % 60);
    t.tm_sec = static_cast<int>(of_day % 60);
    return 0;
}

}  // namespace

i64 wall_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string format_date(i64 ms) {
    std::tm t{};
    const i64 ahead = local(ms, t);
    const u32 minutes = static_cast<u32>(ahead < 0 ? -ahead : ahead) % (24 * 60);
    char out[96];
    std::snprintf(out, sizeof out, "%04d-%02d-%02d %02d:%02d:%02d %c%02u%02u", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
                  t.tm_hour, t.tm_min, t.tm_sec, ahead < 0 ? '-' : '+', minutes / 60, minutes % 60);
    return out;
}

i64 month_later(i64 ms) {
    std::tm t{};
    const i64 ahead = local(ms, t);
    i64 y = t.tm_year + 1900, m = t.tm_mon + 2;
    if (m > 12) ++y, m = 1;
    const i64 first = days_from_civil(y, m, 1),
              days = (m == 12 ? days_from_civil(y + 1, 1, 1) : days_from_civil(y, m + 1, 1)) - first;
    const i64 day = first + std::min<i64>(t.tm_mday, days) - 1;
    const i64 there = day * 86400 + t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec;
    // (The clocks may have been put forward or back since: what they are ahead by then.)
    const i64 then = local((there - ahead * 60) * 1000, t);
    return (there - then * 60) * 1000 + (ms - floor_div(ms, 1000) * 1000);
}

std::string format_told_date(i64 ms) {
    std::tm t{};
    local(ms, t);
    char zone[64];  // (its short name as the system has it; a JVM's differs for zones that have none but a number)
    if (std::strftime(zone, sizeof zone, "%Z", &t) == 0) zone[0] = '\0';
    char out[160];
    std::snprintf(out, sizeof out, "%04d-%02d-%02d at %02d:%02d:%02d %s", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour,
                  t.tm_min, t.tm_sec, zone);
    return out;
}

bool parse_date(std::string_view text, i64& ms) {
    usize at = 0;
    const auto spaces = [&] {
        while (at < text.size() && (text[at] == ' ' || text[at] == '\t')) ++at;
    };
    // A number of any length - but no longer than six digits, which is what a sum of all of them has room for.
    const auto number = [&](i64& v) {
        spaces();
        const usize from = at;
        for (v = 0; at < text.size() && text[at] >= '0' && text[at] <= '9'; ++at) {
            if (at - from == 6) return false;
            v = v * 10 + (text[at] - '0');
        }
        return at > from;
    };
    const auto sign = [&](char c) {
        if (at >= text.size() || text[at] != c) return false;
        ++at;
        return true;
    };
    i64 y, m, d, h, min, s;
    if (!number(y) || !sign('-') || !number(m) || !sign('-') || !number(d) || !sign(' ') || !number(h) || !sign(':') ||
        !number(min) || !sign(':') || !number(s) || !sign(' '))
        return false;
    spaces();
    bool named = false;  // "GMT", "GMT+3:00". (No other name of a zone is known here: such a date is none, and a ban holds.)
    if (const std::string_view zone = text.substr(at, 3); zone == "GMT" || zone == "UTC") named = true, at += 3;
    i64 ahead = 0;
    if (at < text.size() && (text[at] == '+' || text[at] == '-')) {
        const bool west = text[at++] == '-';
        u32 digits[4] = {}, n = 0;
        for (; at < text.size() && n < 4; ++at) {
            if (text[at] == ':' && n > 0) continue;
            if (text[at] < '0' || text[at] > '9') break;
            digits[n++] = static_cast<u32>(text[at] - '0');
        }
        if (n < 3) return false;
        const u32 all = n == 3 ? digits[0] * 100 + digits[1] * 10 + digits[2]
                               : digits[0] * 1000 + digits[1] * 100 + digits[2] * 10 + digits[3];
        if (all / 100 > 23 || all % 100 > 59) return false;
        ahead = static_cast<i64>(all / 100 * 60 + all % 100) * (west ? -1 : 1);
    } else if (!named) {
        return false;
    }
    y += floor_div(m - 1, 12);
    m = m - 1 - floor_div(m - 1, 12) * 12 + 1;
    ms = ((days_from_civil(y, m, 1) + d - 1) * 86400 + h * 3600 + min * 60 + s - ahead * 60) * 1000;
    return true;
}

// ---------------------------------------------------------------------------- the lists

template <class E>
void UserList<E>::in_map_order(std::vector<const Kept*>& kept) const {
    std::sort(kept.begin(), kept.end(), [](const Kept* a, const Kept* b) { return a->order < b->order; });
    std::vector<u32> hashes;
    hashes.reserve(kept.size());
    for (const Kept* k : kept) hashes.push_back(k->hash);
    std::vector<const Kept*> out;
    out.reserve(kept.size());
    for (const u32 i : hash_map_order(hashes, most_)) out.push_back(kept[i]);
    kept.swap(out);
}
template class UserList<Ban>;
template class UserList<Allowed>;

std::string kept_text(std::string_view typed) {
    std::string out(proto::utf16_units(typed) < 0 ? proto::mend_utf8(typed) : typed);
    if (out.size() > kMostTyped) {
        usize end = kMostTyped;
        while (end > 0 && (static_cast<u8>(out[end]) & 0xC0) == 0x80) --end;
        out.resize(end);
    }
    return out;
}

// ---------------------------------------------------------------------------- words of a change

namespace {

struct BanWord {
    u8 banned = 0, has_reason = 0;
    u8 pad[2] = {};
    u32 who = 0, source = 0;  // how long each is; the reason is the rest
    u32 pad2 = 0;
    i64 created_ms = 0, expires_ms = 0;
};

void append(std::vector<u8>& out, std::string_view s) { out.insert(out.end(), s.begin(), s.end()); }
template <class T>
void append_struct(std::vector<u8>& out, const T& v) {
    const u8* p = reinterpret_cast<const u8*>(&v);
    out.insert(out.end(), p, p + sizeof v);
}
std::string_view text_of(std::span<const u8> bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }

}  // namespace

std::vector<u8> ban_word(const Ban& ban) {
    BanWord w;
    w.banned = 1, w.has_reason = ban.has_reason;
    w.who = static_cast<u32>(ban.who.size()), w.source = static_cast<u32>(ban.source.size());
    w.created_ms = ban.created_ms, w.expires_ms = ban.expires_ms;
    std::vector<u8> out;
    append_struct(out, w);
    append(out, ban.who);
    append(out, ban.source);
    append(out, ban.reason);
    return out;
}
std::vector<u8> ban_word() {
    std::vector<u8> out;
    append_struct(out, BanWord{});
    return out;
}

std::vector<u8> allowed_word(bool listed, std::string_view name) {
    std::vector<u8> out{static_cast<u8>(listed)};
    append(out, name);
    return out;
}

std::vector<u8> whitelist_word(const UserList<Allowed>& list) {
    std::vector<u8> out;
    for (const Allowed* a : list.all()) {
        append_struct(out, a->key);
        append_struct(out, static_cast<u32>(a->who.size()));
        append(out, a->who);
    }
    return out;
}
bool read_whitelist_word(std::span<const u8> value, std::vector<Allowed>& out) {
    out.clear();
    while (!value.empty()) {
        Allowed a;
        u32 n;
        if (value.size() < sizeof a.key + sizeof n) return false;
        std::memcpy(&a.key, value.data(), sizeof a.key);
        std::memcpy(&n, value.data() + sizeof a.key, sizeof n);
        value = value.subspan(sizeof a.key + sizeof n);
        if (n > value.size()) return false;
        a.who = text_of(value.first(n));
        value = value.subspan(n);
        out.push_back(std::move(a));
    }
    return true;
}

bool Access::apply(Setting setting, const Uuid& key, std::span<const u8> value) {
    switch (setting) {
        case Setting::kBanned:
        case Setting::kBannedIp: {
            UserList<Ban>& list = setting == Setting::kBanned ? bans : ip_bans;
            BanWord w;
            if (value.size() < sizeof w) return true;
            std::memcpy(&w, value.data(), sizeof w);
            value = value.subspan(sizeof w);
            if (!w.banned) {
                list.take(key);
                return true;
            }
            if (w.who > value.size() || w.source > value.size() - w.who) return true;
            Ban ban;
            ban.key = key;
            ban.who = text_of(value.first(w.who));
            ban.source = text_of(value.subspan(w.who, w.source));
            ban.reason = text_of(value.subspan(usize{w.who} + w.source));
            ban.has_reason = w.has_reason != 0;
            ban.created_ms = w.created_ms, ban.expires_ms = w.expires_ms;
            list.put(std::move(ban));
            return true;
        }
        case Setting::kWhitelisted:
            if (value.empty()) return true;
            if (value[0])
                whitelist.put({key, std::string(text_of(value.subspan(1)))});
            else
                whitelist.take(key);
            return true;
        case Setting::kUseWhitelist: {
            i64 number;
            if (value.size() != sizeof number) return true;
            std::memcpy(&number, value.data(), sizeof number);
            use_whitelist = number != 0;
            return true;
        }
        default: return false;
    }
}

// ---------------------------------------------------------------------------- at the door

text::Text Refusal::text() const {
    using text::Text;
    Text out = Text::translatable(key);
    if (!ban) return out;
    out.arg(has_reason ? Text::literal(reason) : Text::translatable("multiplayer.disconnect.banned.reason.default"));
    if (!until.empty()) out.append(Text::translatable(until_key).arg(until));
    return out;
}

std::string Refusal::json() const {
    std::string out = "{\"translate\":\"";
    out += key;
    out += '"';
    if (ban) {
        out += ",\"with\":[";
        if (has_reason) {
            out += '"';
            proto::json_escape(out, reason);
            out += '"';
        } else {
            out += "{\"translate\":\"multiplayer.disconnect.banned.reason.default\"}";
        }
        out += ']';
        if (!until.empty()) {
            out += ",\"extra\":[{\"translate\":\"";
            out += until_key;
            out += "\",\"with\":[\"";
            proto::json_escape(out, until);
            out += "\"]}]";
        }
    }
    out += '}';
    return out;
}

const Op* find_op(std::span<const Op> ops, const Uuid& who) {
    for (const Op& op : ops)
        if (op.uuid == who) return &op;
    return nullptr;
}

bool bypasses_limit(std::span<const Op> ops, const Uuid& who) {
    const Op* op = find_op(ops, who);
    return op && op->bypasses_player_limit;
}

Refusal refusal(const Access& access, std::span<const Op> ops, const Uuid& who, const Address& from, i64 now) {
    const auto of_ban = [](const Ban& ban, std::string_view key, std::string_view until_key) {
        Refusal r;
        r.key = key, r.until_key = until_key;
        r.ban = true;
        r.has_reason = ban.has_reason;
        r.reason = kept_text(ban.reason);  // (a file's may be of any length)
        if (ban.expires_ms != kForever) r.until = format_told_date(ban.expires_ms);
        return r;
    };
    if (const Ban* ban = access.banned(who, now))
        return of_ban(*ban, "multiplayer.disconnect.banned.reason", "multiplayer.disconnect.banned.expiration");
    // isWhiteListed: "!isUsingWhitelist() || ops.contains(nameAndId) || whitelist.contains(nameAndId)"
    if (access.use_whitelist && !find_op(ops, who) && !access.whitelist.find(who)) {
        Refusal r;
        r.key = "multiplayer.disconnect.not_whitelisted";
        return r;
    }
    if (const Ban* ban = access.banned_address(from, now))
        return of_ban(*ban, "multiplayer.disconnect.banned_ip.reason", "multiplayer.disconnect.banned_ip.expiration");
    return {};
}

// ---------------------------------------------------------------------------- the files

AccessFiles::AccessFiles(const Settings& s) {
    const usize slash = s.ops_file.find_last_of("/\\");
    const std::string dir = slash == std::string::npos ? std::string() : s.ops_file.substr(0, slash + 1);
    bans = dir + "banned-players.json";
    ip_bans = dir + "banned-ips.json";
    whitelist = dir + "whitelist.json";
    names = dir + "usercache.json";
    door = dir + "access.json";
}

ReadFile read_file(const std::string& path, std::string& out, std::string& err) {
    out.clear();
    const base::File f = base::open_file(path.c_str(), base::kOpenRead);
    if (f < 0) {
        if (base::file_missing()) return ReadFile::kMissing;
        err = base::file_error();
        return ReadFile::kBad;
    }
    const i64 size = base::file_size(f);
    bool whole = size >= 0 && static_cast<usize>(size) <= Files::kMaxSize;
    if (!whole) {
        err = size < 0 ? base::file_error() : "it is too large";
    } else {
        out.resize(static_cast<usize>(size));
        whole = out.empty() || base::pread_all(f, reinterpret_cast<u8*>(out.data()), out.size(), 0);
        if (!whole) err = "short read";
    }
    base::close_file(f);
    return whole ? ReadFile::kThere : ReadFile::kBad;
}

std::string file_text(std::string_view bytes) {
    if (bytes.starts_with("\xEF\xBB\xBF")) bytes.remove_prefix(3);
    return std::string(proto::utf16_units(bytes) < 0 ? proto::mend_utf8(bytes) : bytes);
}

namespace {

// A document of yyjson's, freed with this.
struct Doc {
    yyjson_doc* doc = nullptr;
    ~Doc() { yyjson_doc_free(doc); }
};

// GSON.fromJson(reader, JsonArray.class) and GsonHelper.convertToJsonObject of each element, in their order. `each`: false ends
// it. (Gson takes more than JSON; comments and a comma behind the last are what somebody leaves in a file by hand.)
template <class F>
bool each_entry(std::string_view bytes, std::string& err, F&& each) {
    std::string json = file_text(bytes);
    // "if (contents == null) return": a file with nothing in it is a list with nothing in it.
    if (json.find_first_not_of(" \t\r\n") == std::string::npos) return true;
    yyjson_read_err why{};
    Doc d;
    d.doc =
        yyjson_read_opts(json.data(), json.size(), YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS, nullptr, &why);
    if (!d.doc) {
        err = std::string(why.msg ? why.msg : "it cannot be read") + " (at byte " + std::to_string(why.pos) + ")";
        return false;
    }
    yyjson_val* root = yyjson_doc_get_root(d.doc);
    if (yyjson_is_null(root)) return true;
    if (!yyjson_is_arr(root)) {
        err = "it is no list";
        return false;
    }
    usize i, n;
    yyjson_val* entry;
    yyjson_arr_foreach(root, i, n, entry) {
        if (!yyjson_is_obj(entry)) {
            err = "entry " + std::to_string(i + 1) + " is no object";
            return false;
        }
        if (!each(entry)) {
            err = "entry " + std::to_string(i + 1) + ": " + err;
            return false;
        }
    }
    return true;
}

// JsonObject.has(key) and get(key).getAsString(). kNot: there, and nothing that is a text (vanilla throws).
enum class Field : u8 { kNone, kText, kNot };
Field field(yyjson_val* entry, const char* key, std::string& out) {
    yyjson_val* v = yyjson_obj_get(entry, key);
    if (!v || yyjson_is_null(v)) return Field::kNone;  // (null throws there: here it is as good as not there)
    if (yyjson_is_str(v))
        out.assign(yyjson_get_str(v), yyjson_get_len(v));
    else if (yyjson_is_bool(v))
        out = yyjson_get_bool(v) ? "true" : "false";
    else if (yyjson_is_sint(v))
        out = std::to_string(yyjson_get_sint(v));
    else if (yyjson_is_uint(v))
        out = std::to_string(yyjson_get_uint(v));
    else
        return Field::kNot;
    return Field::kText;
}

// UUID.fromString: five numbers, hexadecimal, with a dash between any two; each is as long as it likes, and its lowest bits
// count.
bool parse_uuid(std::string_view s, Uuid& out) {
    if (s.size() > 36) return false;
    u64 part[5] = {};
    u32 n = 0;
    bool any = false;
    for (const char c : s) {
        if (c == '-') {
            if (!any || ++n == 5) return false;
            any = false;
            continue;
        }
        const i32 v = hex_digit(c);
        if (v < 0 || part[n] >> 60) return false;
        part[n] = part[n] << 4 | static_cast<u32>(v);
        any = true;
    }
    if (n != 4 || !any) return false;
    out = {(part[0] & 0xFFFFFFFF) << 32 | (part[1] & 0xFFFF) << 16 | (part[2] & 0xFFFF),
           (part[3] & 0xFFFF) << 48 | (part[4] & 0xFFFFFFFFFFFF)};
    return true;
}

// NameAndId.fromJson. False: it names nobody ("return null": the entry is left out).
bool profile_of(yyjson_val* entry, Uuid& uuid, std::string& name) {
    std::string id;
    return field(entry, "uuid", id) == Field::kText && field(entry, "name", name) == Field::kText && parse_uuid(id, uuid);
}

std::string write(yyjson_mut_doc* doc) {  // (GSON.setPrettyPrinting: two spaces)
    usize n = 0;
    yyjson_write_err err{};
    char* text = yyjson_mut_write_opts(doc, YYJSON_WRITE_PRETTY_TWO_SPACES, nullptr, &n, &err);
    std::string out;
    if (text)
        out.assign(text, n);
    else
        LOG_ERROR("a list could not be written: %s", err.msg);
    std::free(text);
    yyjson_mut_doc_free(doc);
    return out;
}
yyjson_mut_val* new_list(yyjson_mut_doc* doc) {
    yyjson_mut_val* root = yyjson_mut_arr(doc);
    yyjson_mut_doc_set_root(doc, root);
    return root;
}
void put_text(yyjson_mut_doc* doc, yyjson_mut_val* entry, const char* key, std::string_view text) {
    yyjson_mut_obj_add_strncpy(doc, entry, key, text.data(), text.size());
}

}  // namespace

bool parse_bans(std::string_view json, bool addresses, UserList<Ban>& out, std::string& err) {
    const i64 now = wall_ms();
    return each_entry(json, err, [&](yyjson_val* entry) {
        Ban ban;
        std::string text;
        if (addresses) {
            const Field ip = field(entry, "ip", ban.who);
            if (ip == Field::kNot) return err = "its ip is no text", false;
            if (ip == Field::kNone) return true;  // "if (entry.getUser() != null)"
            // What is no address bans nobody, and is kept: vanilla's list is one of texts.
            if (!parse_address(ban.who, ban.key)) {
                LOG_WARN("banned-ips.json: '%s' is no address: nobody is banned by it", kept_text(ban.who).c_str());
                ban.key = crypto::offline_uuid(ban.who);
            }
        } else if (!profile_of(entry, ban.key, ban.who)) {
            LOG_WARN("banned-players.json: an entry without a uuid and a name that can be read bans nobody, and is left out");
            return true;
        }
        ban.created_ms = now;
        if (field(entry, "created", text) == Field::kText && !parse_date(text, ban.created_ms)) ban.created_ms = now;
        ban.source = "(Unknown)";
        if (field(entry, "source", text) == Field::kText) ban.source = text;
        // ("forever" is no date either: "catch (ParseException ignored) { expires = null; }")
        if (field(entry, "expires", text) == Field::kText && !parse_date(text, ban.expires_ms)) ban.expires_ms = kForever;
        ban.has_reason = field(entry, "reason", ban.reason) == Field::kText;
        out.put(std::move(ban));
        return true;
    });
}

bool parse_whitelist(std::string_view json, UserList<Allowed>& out, std::string& err) {
    return each_entry(json, err, [&](yyjson_val* entry) {
        Allowed a;
        if (profile_of(entry, a.key, a.who)) out.put(std::move(a));
        return true;
    });
}

std::string bans_json(const UserList<Ban>& list, bool addresses, i64 now) {
    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* root = new_list(doc);
    for (const Ban* ban : list.all()) {
        if (ban->over(now)) continue;
        yyjson_mut_val* entry = yyjson_mut_arr_add_obj(doc, root);
        if (addresses) {
            put_text(doc, entry, "ip", ban->who);
        } else {
            put_text(doc, entry, "uuid", text::uuid_string(ban->key));
            put_text(doc, entry, "name", ban->who);
        }
        put_text(doc, entry, "created", format_date(ban->created_ms));
        put_text(doc, entry, "source", ban->source);
        put_text(doc, entry, "expires", ban->expires_ms == kForever ? "forever" : format_date(ban->expires_ms));
        if (ban->has_reason) put_text(doc, entry, "reason", ban->reason);  // (one that is null Gson leaves out)
    }
    return write(doc);
}

std::string whitelist_json(const UserList<Allowed>& list) {
    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* root = new_list(doc);
    for (const Allowed* a : list.all()) {
        yyjson_mut_val* entry = yyjson_mut_arr_add_obj(doc, root);
        put_text(doc, entry, "uuid", text::uuid_string(a->key));
        put_text(doc, entry, "name", a->who);
    }
    return write(doc);
}

std::string ops_json(std::span<const Op> ops) {
    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* root = new_list(doc);
    for (const Op& op : ops) {
        yyjson_mut_val* entry = yyjson_mut_arr_add_obj(doc, root);
        put_text(doc, entry, "uuid", text::uuid_string(op.uuid));
        put_text(doc, entry, "name", op.name);
        yyjson_mut_obj_add_int(doc, entry, "level", op.level);
        yyjson_mut_obj_add_bool(doc, entry, "bypassesPlayerLimit", op.bypasses_player_limit);
    }
    return write(doc);
}

bool load_ops(const std::string& path, std::vector<Op>& out) {
    out.clear();
    std::string json, err;
    const ReadFile read = read_file(path, json, err);
    if (read == ReadFile::kMissing) return true;
    const bool ok = read == ReadFile::kThere && each_entry(json, err, [&](yyjson_val* entry) {
                        Op op{};
                        if (!profile_of(entry, op.uuid, op.name)) return true;
                        yyjson_val* level = yyjson_obj_get(entry, "level");
                        op.level = static_cast<u8>(std::clamp<i64>(yyjson_is_int(level) ? yyjson_get_sint(level) : 0, 0, 4));
                        op.bypasses_player_limit = yyjson_get_bool(yyjson_obj_get(entry, "bypassesPlayerLimit"));
                        std::erase_if(out, [&](const Op& o) { return o.uuid == op.uuid; });
                        out.push_back(std::move(op));
                        return true;
                    });
    if (!ok) LOG_ERROR("%s cannot be read: %s", path.c_str(), err.c_str());
    LOG_INFO("%zu operator(s) in %s", out.size(), path.c_str());
    return ok;
}

std::string door_json(bool use_whitelist, bool setting) {
    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_bool(doc, root, "white-list", use_whitelist);
    yyjson_mut_obj_add_bool(doc, root, "over", setting);
    return write(doc);
}

bool parse_door(std::string_view bytes, bool setting, bool& use_whitelist, bool& changed) {
    const std::string json = file_text(bytes);
    Doc d;
    d.doc = yyjson_read(json.data(), json.size(), 0);
    yyjson_val* root = yyjson_doc_get_root(d.doc);
    yyjson_val *said = yyjson_obj_get(root, "white-list"), *over = yyjson_obj_get(root, "over");
    if (!yyjson_is_bool(said) || !yyjson_is_bool(over)) return false;
    changed = yyjson_get_bool(over) != setting;
    use_whitelist = changed ? setting : yyjson_get_bool(said);
    return true;
}

bool load_access(const Settings& s, Access& out, std::string& err) {
    const AccessFiles files(s);
    out.enforce_whitelist = s.enforce_whitelist;
    out.use_whitelist = s.white_list;
    std::string json;
    for (const bool addresses : {false, true}) {
        const std::string& path = addresses ? files.ip_bans : files.bans;
        const ReadFile read = read_file(path, json, err);
        if (read == ReadFile::kMissing) continue;
        if (read == ReadFile::kBad || !parse_bans(json, addresses, addresses ? out.ip_bans : out.bans, err)) {
            err = path + " cannot be read, and who is banned is not let in unseen: " + err;
            return false;
        }
        // (Neither server writes fewer than "[]": a machine that died while it was written may leave this.)
        if (json.empty()) LOG_WARN("%s has nothing in it, not even a list: nobody is banned by it", path.c_str());
    }
    if (const ReadFile read = read_file(files.whitelist, json, err);
        read == ReadFile::kBad || (read == ReadFile::kThere && !parse_whitelist(json, out.whitelist, err))) {
        LOG_ERROR("%s cannot be read: %s", files.whitelist.c_str(), err.c_str());
        out.unreadable.push_back(files.whitelist);
    }
    if (const ReadFile read = read_file(files.door, json, err);
        read == ReadFile::kBad ||
        (read == ReadFile::kThere && !parse_door(json, s.white_list, out.use_whitelist, out.door_is_old))) {
        LOG_ERROR("%s cannot be read: the whitelist is on until somebody says `/whitelist off`", files.door.c_str());
        out.use_whitelist = true;
    }
    LOG_INFO("the whitelist is %s (%zu on it), %zu player(s) and %zu address(es) are banned", out.use_whitelist ? "on" : "off",
             out.whitelist.size(), out.bans.size(), out.ip_bans.size());
    return true;
}

}  // namespace server
