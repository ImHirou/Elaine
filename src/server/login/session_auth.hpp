// SPDX-License-Identifier: GPL-3.0-or-later
// Online-mode profile verification: blocking HTTPS calls to the session server on a small
// worker pool, so reactor threads never wait on the network. Cold path (once per login).
// And whose a name is that a command names (server/names.hpp), asked the same way of another server.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "base/types.hpp"

namespace server {

struct Property {
    std::string name, value, signature;
};

struct AuthResult {
    bool ok = false;
    Uuid uuid;
    std::string name;
    std::vector<Property> props;
    std::string error;
    bool unavailable = false;  // it was not refused: nobody could be asked
};

class SessionAuth {
  public:
    explicit SessionAuth(std::string base_url, unsigned threads = 4);
    ~SessionAuth();
    SessionAuth(const SessionAuth&) = delete;
    SessionAuth& operator=(const SessionAuth&) = delete;

    // Whether whoever has that name has said `server_id` to the session server: crypto::SessionKeys::authentication, which nobody
    // else can. `done` runs on a worker thread; hop back with Reactor::run_on_loop. Returned is the request's number, for
    // cancel().
    u64 verify(std::string username, std::string server_id, std::function<void(AuthResult&&)> done);
    // GameProfileRepository.findProfileByName: who has that name - of the server that knows it (Settings::profile_server), whose
    // address this one was made with then. It is told the name and nothing else. `ok` false: nobody - or, `unavailable`, no
    // answer.
    u64 find_profile(std::string username, std::function<void(AuthResult&&)> done);
    // MinecraftServices' SessionService.fetchProfile(id, requireSecure = true): the profile of that UUID, its properties signed -
    // of the session server. `ok` false as of find_profile. (server/profiles.hpp)
    u64 fetch_profile(const Uuid& id, std::function<void(AuthResult&&)> done);
    // Whoever it was for is gone: a request that waits is not made, and `done` is not called. (One that is under way ends as
    // it would.) So no more wait than there are connections that do.
    void cancel(u64 request);

  private:
    // The threads, their queue and its lock - in session_auth.cpp: <thread>, <mutex> and
    // <condition_variable> are a second of every file that includes this one.
    struct Pool;
    std::unique_ptr<Pool> pool_;
};

// Parses a hasJoined response body. Exposed for tests.
bool parse_profile_json(const std::string& body, AuthResult& out);

}  // namespace server
