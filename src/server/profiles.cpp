// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/profiles.hpp"

#include <algorithm>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "crypto/auth.hpp"

namespace server {

namespace {

u64 now_ms() { return base::now_ns() / 1'000'000; }

// StringUtil.isValidPlayerName: at most sixteen characters, none of them a space, a control or beyond '~'. (One that is empty is
// valid to vanilla, which asks for it; and as the last part of an address "." and ".." are no name but a way up. Nobody's.)
bool valid_name(std::string_view name) {
    return !name.empty() && name.size() <= 16 && name != "." && name != ".." &&
           std::all_of(name.begin(), name.end(), [](char c) { return c > 32 && c < 127; });
}

}  // namespace

void Profiles::open(std::string session_server, std::string profile_server) {
    session_server_ = std::move(session_server);
    profile_server_ = std::move(profile_server);
}

template <class Map, class Key>
bool Profiles::known(Map& map, const Key& key, Found& out) {
    const auto at = map.find(key);
    if (at == map.end()) return false;
    const u64 now = now_ms();
    if (now - at->second.last_ms >= kKeptMs) {
        map.erase(at);
        return false;
    }
    at->second.last_ms = now;
    out = at->second.found;
    return true;
}

template <class Map, class Key>
void Profiles::keep(Map& map, const Key& key, Found found) {
    if (map.size() >= kKept && !map.contains(key))
        map.erase(std::min_element(map.begin(), map.end(),
                                   [](const auto& a, const auto& b) { return a.second.last_ms < b.second.last_ms; }));
    map.insert_or_assign(key, Known{std::move(found), now_ms()});
}

SessionAuth& Profiles::sessions() {
    if (!sessions_) sessions_ = std::make_unique<SessionAuth>(session_server_, 1);
    return *sessions_;
}
SessionAuth& Profiles::profiles() {
    sessions();  // (which its thread goes on to ask: made before it, gone after it)
    if (!profiles_) profiles_ = std::make_unique<SessionAuth>(profile_server_, 1);
    return *profiles_;
}

u64 Profiles::begin() {
    if (asked_.size() + answers_.size() >= kMostWaiting) return 0;
    asked_.insert(++questions_);
    return questions_;
}
void Profiles::answer(u64 question, Found found) {
    asked_.erase(question);
    answers_.insert_or_assign(question, std::move(found));
}

bool Profiles::take(u64 question, std::shared_ptr<const FullProfile>& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto at = answers_.find(question);
    if (at == answers_.end()) return false;
    out = std::move(at->second);
    answers_.erase(at);
    return true;
}

// profileCacheById's loader: "sessionService.fetchProfile(profileId, true)". `name`: what was asked for, where it was a name -
// whose answer this is then too. (What nobody could be asked is not kept as nobody's, as vanilla keeps it for ten minutes: the
// next who asks may be answered.)
void Profiles::fetch(u64 question, const Uuid& id, std::string name) {
    SessionAuth* ask;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ask = &sessions();
    }
    // (Not under the lock: the answer takes it, and may be there before this returns.)
    ask->fetch_profile(id, [this, question, id, name = std::move(name)](AuthResult&& got) {
        if (got.unavailable)
            LOG_WARN("Couldn't look up profile properties for %s: %s", crypto::uuid_to_string(id).c_str(), got.error.c_str());
        Found found;
        if (got.ok) found = std::make_shared<const FullProfile>(FullProfile{got.uuid, std::move(got.name), std::move(got.props)});
        std::lock_guard<std::mutex> lock(mutex_);
        if (!got.unavailable) {
            keep(by_id_, id, found);
            if (!name.empty()) keep(by_name_, name, found);
        }
        answer(question, std::move(found));
    });
}

u64 Profiles::ask(const Uuid& id) {
    u64 question;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        question = begin();
        if (question == 0) return 0;
        if (Found found; known(by_id_, id, found)) {
            answer(question, std::move(found));
            return question;
        }
    }
    fetch(question, id, {});
    return question;
}

// fetchByName: "nameToIdCache.get(name).flatMap(nameAndId -> profileCacheById.getUnchecked(nameAndId.id()))" - whom this server
// knows by that name first, then Mojang. (Vanilla's offline server makes up a UUID for a name that Mojang does not know, and
// then asks whose that is: nobody's. Here it is nobody's at once.)
u64 Profiles::ask(std::string_view name) {
    u64 question;
    Profile whose;
    const bool here = valid_name(name) && whose_.cached(name, whose);
    SessionAuth* ask = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        question = begin();
        if (question == 0) return 0;
        Found found;
        if (!valid_name(name) || known(by_name_, std::string(name), found) || (here && known(by_id_, whose.uuid, found))) {
            answer(question, std::move(found));
            return question;
        }
        if (!here) ask = &profiles();
    }
    if (here) {
        fetch(question, whose.uuid, std::string(name));
        return question;
    }
    std::string lower(name);  // (CachedUserNameToIdResolver.get: "name.toLowerCase(Locale.ROOT)")
    for (char& c : lower)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    ask->find_profile(std::move(lower), [this, question, name = std::string(name)](AuthResult&& got) {
        if (got.unavailable) LOG_WARN("Mojang could not be asked who %s is: %s", name.c_str(), got.error.c_str());
        // (An answer about somebody else is none.)
        if (got.ok && same_name(got.name, name)) {
            whose_.learnt({got.uuid, got.name});
            return fetch(question, got.uuid, name);
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (!got.unavailable) keep(by_name_, name, nullptr);
        answer(question, nullptr);
    });
    return question;
}

}  // namespace server
