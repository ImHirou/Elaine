// SPDX-License-Identifier: GPL-3.0-or-later
// The keys that Mojang signs its players' keys with (authlib's MinecraftServicesKeyInfo and RetryableFetch): asked for once as
// the server starts, by a thread of its own, and again a day later - or, for as long as there are none, after five minutes, ten,
// twenty... Without them no player's key can be told from anybody's: then there are no chat sessions, and nothing is enforced
// (docs/conventions/chat.md, "Mojang's keys").
#pragma once

#include <atomic>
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
    void open(std::string server);
    void stop();  // nobody waits for an answer any more, and no more are asked for

    // Null: there are none (Services.profileKeySignatureValidator, "if (keys.isEmpty()) return null").
    std::shared_ptr<const Keys> look() const;
    // Services.canValidateProfileKeys. Any thread, at any time.
    bool any() const { return any_.load(std::memory_order_acquire); }
    // Until the first question has its answer, whatever that is ("ready.join()", which in vanilla is the server's own thread at
    // the first login): for a thread that may stand still. Never longer than one question takes.
    void wait_for_the_first() const;

    // The answer, read: the player certificates' keys. False: it is not what it should be, and nothing of it counts.
    static bool parse(const std::string& json, Keys& out);
    // RetryableFetch.reschedule: how long until it is asked again. `failures`: how often nothing came, counted here.
    static u32 minutes_to_the_next(bool have, u32& failures);

  private:
    // The thread, what it has found and its lock - in services_keys.cpp, as SessionAuth's: <thread> and
    // <condition_variable> are a second of every file that includes this one. Null: open() was not called. (Written before there
    // is another thread.)
    struct Asking;
    std::unique_ptr<Asking> asking_;
    std::atomic<bool> any_{false};
};

// DedicatedServer.enforceSecureProfile: "properties.enforceSecureProfile && properties.onlineMode &&
// this.services.canValidateProfileKeys()". Any thread, at any time.
inline bool enforces_secure_profile(const Settings& s, const ServicesKeys& keys) {
    return s.enforce_secure_profile && s.authenticates() && keys.any();
}

}  // namespace server
