// SPDX-License-Identifier: GPL-3.0-or-later
// Who may come in - docs/conventions/access.md: the whitelist, the bans by profile and by address, and the operators, as a
// login is held against them (PlayerList.canPlayerLogin), and the files they are kept in.
//
//   * The lists are the hub's (server/hub.hpp): it writes the files. Each game has a copy, which its commands answer from and
//     write first (server/setting.hpp: Setting::kBanned and those behind it).
//   * Whoever has a login before the hub does - a reactor's thread - reads them off the Door: the lists as the hub had them when
//     it last changed one, whole, never written again. One look a login, and no packet of play comes near it.
//
// The files are vanilla's, beside ops.json: whitelist.json, banned-players.json, banned-ips.json (StoredUserList). What vanilla
// writes is read, and the other way about.
#pragma once

#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "base/types.hpp"
#include "server/setting.hpp"
#include "server/settings.hpp"
#include "text/text.hpp"

namespace server {

// ---------------------------------------------------------------------------- an address

// Sixteen bytes; an IPv4 address is the IPv6 one that stands for it (::ffff:1.2.3.4), so that it is one address however a
// socket came by it (java.net.InetAddress.getByAddress makes an Inet4Address of either). All nought: it is not known.
using Address = Uuid;
constexpr Address v4_address(u32 v) { return {0, 0xFFFFull << 32 | v}; }

// com.google.common.net.InetAddresses.isInetAddress, and what it is: four numbers without a nought before them, or IPv6 in any of
// its ways to be written. What stands behind a '%' - the interface - is not looked at. False: no address.
bool parse_address(std::string_view text, Address& out);
// InetAddresses.toAddrString: "127.0.0.1", "2001:db8::1".
std::string address_text(const Address& a);
// Of a connection, as a reactor names it: "ip:port" (net::Conn::remote).
Address address_of_remote(std::string_view remote);

// ---------------------------------------------------------------------------- dates

i64 wall_ms();  // System.currentTimeMillis
// "yyyy-MM-dd HH:mm:ss Z", where the server is: BanListEntry.DATE_FORMAT, which the files have.
std::string format_date(i64 ms);
// ...and read (SimpleDateFormat.parse, which is lenient: the thirty-second of a month is the first of the next).
bool parse_date(std::string_view text, i64& ms);
// Calendar.add(MONTH, 1), where the server is: the same hour of the same day of the next month, or of its last.
i64 month_later(i64 ms);
// "yyyy-MM-dd 'at' HH:mm:ss z": PlayerList.BAN_DATE_FORMAT, which who is banned is told.
std::string format_told_date(i64 ms);

// ---------------------------------------------------------------------------- the lists

inline constexpr i64 kForever = INT64_MAX;

// BanListEntry, with the profile or the address it is of.
struct Ban {
    Uuid key{};       // the profile's UUID; the address (one that is none, which a file may name: a number made of its text)
    std::string who;  // the profile's name; the address as it was written
    std::string source, reason;
    bool has_reason = false;
    i64 created_ms = 0, expires_ms = kForever;
    // BanListEntry.hasExpired: "this.expires.before(new Date())"
    bool over(i64 now) const { return expires_ms < now; }
};
// UserWhiteListEntry
struct Allowed {
    Uuid key{};
    std::string who;
};

// StoredUserList: entries by their key, given out as the HashMap of vanilla's gives them out (by the hash of the key's text).
template <class E>
class UserList {
  public:
    // `by_text`: the key's text is what the entry is called (an address), not its UUID.
    UserList() = default;
    explicit UserList(bool by_text) : by_text_(by_text) {}

    const E* find(const Uuid& key) const {
        const auto at = entries_.find(key);
        return at == entries_.end() ? nullptr : &at->second.entry;
    }
    void put(E e) {
        const u32 hash = hash_of(by_text_ ? e.who : text::uuid_string(e.key));
        const auto [at, fresh] = entries_.try_emplace(e.key);
        if (fresh) at->second.order = ++made_;
        at->second.hash = hash;
        at->second.entry = std::move(e);
        most_ = std::max(most_, entries_.size());
    }
    bool take(const Uuid& key) { return entries_.erase(key) != 0; }
    void clear() { entries_.clear(); }
    usize size() const { return entries_.size(); }
    std::vector<const E*> all() const {
        std::vector<const Kept*> kept;
        kept.reserve(entries_.size());
        for (const auto& [key, k] : entries_) kept.push_back(&k);
        in_map_order(kept);
        std::vector<const E*> out;
        out.reserve(kept.size());
        for (const Kept* k : kept) out.push_back(&k->entry);
        return out;
    }

  private:
    struct Kept {
        E entry;
        u64 order = 0;
        u32 hash = 0;
    };
    static u32 hash_of(std::string_view text) {  // String.hashCode
        u32 h = 0;
        for (const char c : text) h = h * 31 + static_cast<u8>(c);
        return h;
    }
    void in_map_order(std::vector<const Kept*>& kept) const;

    std::unordered_map<Uuid, Kept, UuidHash> entries_;
    usize most_ = 0;  // the most there ever were: a HashMap's table does not shrink
    u64 made_ = 0;
    bool by_text_ = false;
};

struct Access {
    UserList<Ban> bans, ip_bans{true};
    UserList<Allowed> whitelist;
    bool use_whitelist = false;      // white-list, or what `/whitelist on` and `off` made of it
    bool enforce_whitelist = false;  // enforce-whitelist: who is not on it is put out when it changes (kickUnlistedPlayers)
    bool door_is_old = false;        // access.json is of another `white-list` than there is now: it is to be written (Hub)
    // Files that could not be read and stand as they are: put aside before they are written over (Hub::write_list).
    std::vector<std::string> unreadable;

    // Of those that have not run out. (StoredUserList.contains does not look at that, and what get() then finds is none: vanilla
    // throws at the first login of somebody whose ban is over. Here it is over.)
    const Ban* banned(const Uuid& who, i64 now) const { return in_force(bans, who, now); }
    const Ban* banned_address(const Address& a, i64 now) const { return a == Address{} ? nullptr : in_force(ip_bans, a, now); }

    // A word of a change (server/setting.hpp), as the hub and every game have it. False: it is about none of this.
    bool apply(Setting setting, const Uuid& key, std::span<const u8> value);

  private:
    static const Ban* in_force(const UserList<Ban>& list, const Uuid& key, i64 now) {
        const Ban* ban = list.find(key);
        return ban && !ban->over(now) ? ban : nullptr;
    }
};

// What follows the SetHeader of each: kBanned, kBannedIp (the key is the profile's, the address); kWhitelisted (the profile's);
// kWhitelist, the hub's alone: the list whole, as `/whitelist reload` read it.
std::vector<u8> ban_word(const Ban& ban);
std::vector<u8> ban_word();  // there is none any more
std::vector<u8> allowed_word(bool listed, std::string_view name);
std::vector<u8> whitelist_word(const UserList<Allowed>& list);
bool read_whitelist_word(std::span<const u8> value, std::vector<Allowed>& out);

// What somebody types - a reason, a name on the console - as a list keeps it: UTF-8, and no longer than this. (Vanilla bounds
// neither. A tag's string ends at 65535 bytes, and what is longer would be told as nothing.)
inline constexpr usize kMostTyped = 8u << 10;
std::string kept_text(std::string_view typed);

// ---------------------------------------------------------------------------- at the door

// Why somebody may not come in: a key of the client's language file, and of a ban its reason and how long it holds.
struct Refusal {
    std::string_view key{};  // empty: nothing is against it
    std::string_view until_key{};
    std::string reason;
    bool has_reason = false, ban = false;
    std::string until;  // empty: for ever

    explicit operator bool() const { return !key.empty(); }
    text::Text text() const;
    std::string json() const;  // ...as the login state has it
};

const Op* find_op(std::span<const Op> ops, const Uuid& who);
// PlayerList.canPlayerLogin, but for its last question, which is whoever's who knows how many there are: banned, not on the
// whitelist, banned by address - in that order.
Refusal refusal(const Access& access, std::span<const Op> ops, const Uuid& who, const Address& from, i64 now);
// "players.size() >= getMaxPlayers() && !canBypassPlayerLimit(nameAndId)": the question left. ServerOpList.canBypassPlayerLimit.
bool bypasses_limit(std::span<const Op> ops, const Uuid& who);

class Door {
  public:
    struct Snapshot {
        Access access;
        std::vector<Op> ops;
    };
    std::shared_ptr<const Snapshot> look() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return now_;
    }
    void set(std::shared_ptr<const Snapshot> now) {
        std::lock_guard<std::mutex> lock(mutex_);
        now_.swap(now);  // (the old one goes behind the lock, if nobody looks at it)
    }

  private:
    mutable std::mutex mutex_;  // a login, and a change of a list: cold both
    std::shared_ptr<const Snapshot> now_ = std::make_shared<const Snapshot>();
};

// ---------------------------------------------------------------------------- the files

// All of them lie where ops.json does (ops-file).
struct AccessFiles {
    std::string bans, ip_bans, whitelist, names;
    std::string door;  // access.json, this server's own: what `/whitelist on` and `off` said last
    explicit AccessFiles(const Settings& s);
};

// `json`: the file. False, with `err`: it is not one of these - `out` has what stood before the mistake, as vanilla's has.
bool parse_bans(std::string_view json, bool addresses, UserList<Ban>& out, std::string& err);
bool parse_whitelist(std::string_view json, UserList<Allowed>& out, std::string& err);
std::string bans_json(const UserList<Ban>& list, bool addresses, i64 now);  // (what has run out is not written)
std::string whitelist_json(const UserList<Allowed>& list);
std::string ops_json(std::span<const Op> ops);
// access.json: the word of a command stands over server.properties for as long as that says what it said then. Whoever changes
// `white-list` there after it has the last word, as in vanilla, where both write the same line. `changed`: somebody has - what
// the setting is now is to be kept, or the command would have the word again as soon as the setting is what it was.
std::string door_json(bool use_whitelist, bool setting);
bool parse_door(std::string_view json, bool setting, bool& use_whitelist, bool& changed);

// Before the server listens. False, with `err`: a list of bans is there and cannot be read - no server starts that would let in
// whoever is on it (nor does vanilla's: DedicatedPlayerList.loadUserBanList catches no JsonParseException).
bool load_access(const Settings& s, Access& out, std::string& err);
// ops.json, as vanilla keeps it: [{"uuid": ..., "name": ..., "level": 4, "bypassesPlayerLimit": false}]. No file: no operators.
// False: there is one and it cannot be read - no operators either, which the log says.
bool load_ops(const std::string& path, std::vector<Op>& out);

// The whole of a small file. kBad: it is there and cannot be read (`err`).
enum class ReadFile : u8 { kThere, kMissing, kBad };
// Files.newReader, and Gson's: a byte order mark in front (Notepad's) is no text, and what is no UTF-8 is U+FFFD, not a mistake.
std::string file_text(std::string_view bytes);
ReadFile read_file(const std::string& path, std::string& out, std::string& err);

}  // namespace server
