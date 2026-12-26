// SPDX-License-Identifier: GPL-3.0-or-later
// The keys that Mojang signs its players' keys with (authlib's MinecraftServicesKeyInfo and RetryableFetch): asked for once as
// the server starts, by a thread of its own, and again a day later - or, for as long as there are none, after five minutes, ten,
// twenty... Without them no player's key can be told from anybody's: then there are no chat sessions, and nothing is enforced
// (docs/conventions/chat.md, "Mojang's keys").
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "base/types.hpp"
#include "crypto/rsa.hpp"
#include "server/settings.hpp"

namespace server {

class ServicesKeys {
  public:
    // ServicesKeySet.keys(PROFILE_KEY): more than one, while one takes over from another.
    using Keys = std::vector<std::shared_ptr<const crypto::RsaPublicKey>>;

    ServicesKeys();
    ~ServicesKeys();
    ServicesKeys(const ServicesKeys&) = delete;
    ServicesKeys& operator=(const ServicesKeys&) = delete;

    // Begins to ask `<server>/publickeys` (Settings::services_server). Never called: there are none, and no thread.
    // `minute_ms`: how long a minute is, for a test.
    void open(std::string server, u32 minute_ms = 60'000);
    // Nobody waits for an answer any more, and no more are asked for. It takes a second at the most: a request that the system
    // does not let go of by then is left to end by itself, with what it needs.
    void stop();

    // Null: there are none (Services.profileKeySignatureValidator, "if (keys.isEmpty()) return null").
    std::shared_ptr<const Keys> look() const;
    // Services.canValidateProfileKeys. Any thread, at any time.
    bool any() const;
    // Whether the first question has its answer, whatever that is - or nobody asks.
    bool answered() const;
    // ...and `then`, once it has, on the thread that asks: at once, on this one, if it has. Never, if the server stops first.
    // (In vanilla whoever wants to know waits: "ready.join()". That is the server's own thread, before its first tick - it asks
    // whether it enforces secure profiles for its status, MinecraftServer.buildServerStatus - and if not that, at the first
    // login.)
    void when_answered(std::function<void()> then) const;

    // The answer, read: the player certificates' keys. False: it is not what it should be, and nothing of it counts.
    static bool parse(const std::string& json, Keys& out);
    // RetryableFetch.reschedule: how long until it is asked again. `failures`: how often nothing came, counted here.
    static u32 minutes_to_the_next(bool have, u32& failures);

  private:
    // The thread, what it has found and its lock - in services_keys.cpp, as SessionAuth's: <thread> and
    // <condition_variable> are a second of every file that includes this one. Null: open() was not called. (Written before there
    // is another thread; the thread has it too, and may outlive this.)
    struct Asking;
    std::shared_ptr<Asking> asking_;
};

// DedicatedServer.enforceSecureProfile: "properties.enforceSecureProfile && properties.onlineMode &&
// this.services.canValidateProfileKeys()". Any thread, at any time.
inline bool enforces_secure_profile(const Settings& s, const ServicesKeys& keys) {
    return s.enforce_secure_profile && s.authenticates() && keys.any();
}

}  // namespace server
