// SPDX-License-Identifier: GPL-3.0-or-later
// Profiles: what Mojang keeps of a player - ProfileResolver.Cached, which `/fetchprofile` asks: by a name, by a UUID, for the
// profile with its skin, signed. Whose a name is alone, which the lists of who may come in ask, is server/names.hpp.
//
// One for the server, behind a mutex of its own, in server::Shared. A command asks and gets a number; the answer is fetched on
// a thread of this one's own - as vanilla's is on its nonCriticalIoPool -, and the game that asked looks for it once a loop for
// as long as it waits (Game::Assorted::tend). The threads are made with the first question: a server that is never asked has
// none. The session server says whose a UUID is, the profile server whose a name is (Settings), in offline mode too.
#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "base/types.hpp"
#include "server/login/session_auth.hpp"
#include "server/names.hpp"

namespace server {

struct FullProfile {  // GameProfile
    Uuid uuid{};
    std::string name;
    std::vector<Property> props;
};

class Profiles {
  public:
    explicit Profiles(Names& names) : whose_(names) {}
    Profiles(const Profiles&) = delete;
    Profiles& operator=(const Profiles&) = delete;

    // Before the threads begin.
    void open(std::string session_server, std::string profile_server);

    // fetchByName, fetchById: the number of the question; 0: so many wait already that this one is not asked. Who is asked for is
    // asked of Mojang once, however many want to know (LoadingCache.getUnchecked loads a key once).
    u64 ask(std::string_view name);
    u64 ask(const Uuid& id);
    // It is answered: null in `out`, there is nobody (or nobody could be asked). False: not yet. An answer is given once.
    bool take(u64 question, std::shared_ptr<const FullProfile>& out);

  private:
    static constexpr usize kMostWaiting = 1000;     // (a script of a thousand names is one)
    static constexpr usize kMostForOne = 100;       // ...for one and the same (a command block that says it every tick)
    static constexpr usize kKept = 256;             // CacheBuilder.maximumSize, of each of the two
    static constexpr u64 kKeptMs = 10 * 60 * 1000;  // ...expireAfterAccess
    // Nobody could be asked: that is not kept as an answer (vanilla keeps it as "nobody", for those ten minutes), but nor is
    // it asked again for each who wants to know.
    static constexpr u64 kOutageMs = 5'000;

    using Found = std::shared_ptr<const FullProfile>;  // (null: it is known that there is none)
    struct Known {
        Found found;
        u64 last_ms = 0;
        bool asked = false;              // Mojang is asked just now: whoever wants to know waits
        bool outage = false;             // `last_ms` is when nobody could be asked
        std::vector<u64> waits;          // the questions
        std::vector<std::string> names;  // of a UUID: the names that were asked for, whose it is
    };
    enum Look : u8 { kThere, kWait, kAsk };

    // All of these with the mutex held.
    u64 begin();
    void answer(u64 question, Found found);
    // What is known of a key: it is there; it is on its way, and the caller puts itself on its list; it is to be asked for -
    // which is entered.
    template <class Map, class Key>
    static Look look(Map& map, const Key& key, Known*& out);
    void settle_name(const std::string& name, const Found& found, bool outage);
    void settle(Known& known, const Found& found, bool outage);
    SessionAuth& sessions();
    SessionAuth& profiles();

    void fetch(const Uuid& id);  // ...and this without it
    void find(const std::string& name);
    void whose_is(const std::string& name, const Uuid& id);

    Names& whose_;
    std::string session_server_, profile_server_;
    std::mutex mutex_;
    std::unordered_map<Uuid, Known, UuidHash> by_id_;
    std::unordered_map<std::string, Known> by_name_;
    std::unordered_map<u64, Found> answers_;
    u64 questions_ = 0;
    usize waiting_ = 0;
    // Last, for their threads answer into what stands above - and the second's ask the first.
    std::unique_ptr<SessionAuth> sessions_, profiles_;
};

}  // namespace server
