// SPDX-License-Identifier: GPL-3.0-or-later
// Names: whose a name is - CachedUserNameToIdResolver, which a command asks that names somebody who may not be here (`/ban`,
// `/whitelist add`, `/op`: GameProfileArgument). docs/conventions/access.md, "Names".
//
// One for the server, behind a mutex, in server::Shared: a command asks in the tick it is typed, a join says who came. Cold both.
// What is not known, and is Mojang's to say (online mode), is asked for on a thread of its own; the line waits meanwhile and the
// tick does not (Game::run_line).
//
// usercache.json is what is kept of it, as vanilla writes it: the thousand that were asked for last, each for a month.
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include "base/types.hpp"
#include "server/login/session_auth.hpp"

namespace server {

// String.equalsIgnoreCase, of names (which are ASCII).
bool same_name(std::string_view a, std::string_view b);

struct Profile {  // NameAndId
    Uuid uuid{};
    std::string name;
};

class Names {
  public:
    // Names longer than this are nobody's. (A player's has sixteen letters at the most; vanilla takes any here in offline mode.)
    static constexpr usize kMostName = 200;

    Names() = default;
    Names(const Names&) = delete;
    Names& operator=(const Names&) = delete;

    // Before the threads begin. `path`: usercache.json. `profile_server`: who is asked in online mode (Settings::profile_server).
    void open(const std::string& path, bool online, const std::string& profile_server);

    // The profile of that name, whatever its case, that is known and no older than a month.
    bool cached(std::string_view name, Profile& out);
    // ...and where none is: in offline mode a name is its own profile, and known from now on. False: in online mode.
    bool offline(std::string_view name, Profile& out);
    // Only Mojang knows: online mode, and a name that somebody could have (StringUtil.isValidPlayerName).
    bool worth_asking(std::string_view name) const;
    // Mojang is asked (GameProfileRepository.findProfileByName). What comes of it is cached() once answered() says so - or
    // nothing.
    u64 ask(std::string_view name);
    bool answered(u64 question) const;

    // Somebody else has asked Mojang (server/profiles.hpp), and this is what it says: known from now on, in online mode. (An
    // offline server's players have other UUIDs than Mojang gave them.)
    void learnt(const Profile& p);

    // PlayerList.placeNewPlayer: "profileCache.get(id)", then "profileCache.add(gameProfile)". The name it was known by until
    // now, its own where it was not.
    std::string joined(const Uuid& who, const std::string& name);

    // usercache.json as it is to be, if that is another than it was when this was last asked.
    bool take_unsaved(std::string& json);

  private:
    struct Known {
        Profile profile;
        i64 expires_ms = 0;
        u64 last = 0;  // GameProfileInfo.lastAccess: a count of what was asked
    };
    static std::string lower(std::string_view name);  // (toLowerCase(Locale.ROOT); nobody's name has a letter that is not ASCII)
    // With the mutex held: safeAdd, addInternal, save.
    void put(Known known);
    void add(const Profile& p);
    void forget_the_oldest();
    std::string json() const;

    mutable std::mutex mutex_;
    // profilesByUUID, profilesByName. (Who has another name since is still found by the old one, as whom it was then.)
    std::unordered_map<Uuid, std::shared_ptr<Known>, UuidHash> by_uuid_;
    std::unordered_map<std::string, std::shared_ptr<Known>> by_name_;
    std::unordered_set<u64> asked_;  // questions that have no answer yet
    u64 questions_ = 0, count_ = 0;
    bool online_ = false;
    std::atomic<bool> unsaved_{false};
    std::unique_ptr<SessionAuth> mojang_;  // online mode only; last: its threads answer into what stands above
};

}  // namespace server
