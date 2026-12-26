// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/profiles.hpp"

#include <algorithm>
#include <utility>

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
Profiles::Look Profiles::look(Map& map, const Key& key, Known*& out) {
    const u64 now = now_ms();
    if (const auto at = map.find(key); at != map.end()) {
        Known& k = at->second;
        out = &k;
        if (k.asked) return kWait;
        if (now - k.last_ms < (k.outage ? kOutageMs : kKeptMs)) {
            if (!k.outage) k.last_ms = now;
            return kThere;
        }
    } else {
        if (map.size() >=
            kKept) {  // whom nobody has asked for the longest (but who is being asked for: the questions have an end)
            auto oldest = map.end();
            for (auto it = map.begin(); it != map.end(); ++it)
                if (!it->second.asked && (oldest == map.end() || it->second.last_ms < oldest->second.last_ms)) oldest = it;
            if (oldest != map.end()) map.erase(oldest);
        }
        out = &map[key];
    }
    out->asked = true;
    out->outage = false;
    out->found = nullptr;
    return kAsk;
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
    if (waiting_ >= kMostWaiting) return 0;
    ++waiting_;
    return ++questions_;
}
void Profiles::answer(u64 question, Found found) { answers_.insert_or_assign(question, std::move(found)); }

bool Profiles::take(u64 question, std::shared_ptr<const FullProfile>& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto at = answers_.find(question);
    if (at == answers_.end()) return false;
    out = std::move(at->second);
    answers_.erase(at);
    --waiting_;
    return true;
}

void Profiles::settle(Known& known, const Found& found, bool outage) {
    known.asked = false;
    known.outage = outage;
    known.found = found;
    known.last_ms = now_ms();
    for (const u64 question : std::exchange(known.waits, {})) answer(question, found);
}
void Profiles::settle_name(const std::string& name, const Found& found, bool outage) {
    if (const auto at = by_name_.find(name); at != by_name_.end()) settle(at->second, found, outage);
}

// profileCacheById's loader: "sessionService.fetchProfile(profileId, true)".
void Profiles::fetch(const Uuid& id) {
    SessionAuth* ask;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ask = &sessions();
    }
    // (Not under the lock: the answer takes it, and may be there before this returns.)
    ask->fetch_profile(id, [this, id](AuthResult&& got) {
        if (got.unavailable)
            LOG_WARN("Couldn't look up profile properties for %s: %s", crypto::uuid_to_string(id).c_str(), got.error.c_str());
        Found found;
        if (got.ok) found = std::make_shared<const FullProfile>(FullProfile{got.uuid, std::move(got.name), std::move(got.props)});
        std::lock_guard<std::mutex> lock(mutex_);
        const auto at = by_id_.find(id);  // (it is there: who is being asked for is not forgotten)
        if (at == by_id_.end()) return;
        const std::vector<std::string> names = std::exchange(at->second.names, {});
        settle(at->second, found, got.unavailable);
        for (const std::string& name : names) settle_name(name, found, got.unavailable);
    });
}

u64 Profiles::ask(const Uuid& id) {
    u64 question;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        Known* its;
        const Look what = look(by_id_, id, its);
        question = its->waits.size() < kMostForOne ? begin() : 0;
        if (question != 0 && what != kThere) its->waits.push_back(question);
        if (question != 0 && what == kThere) answer(question, its->found);
        if (what == kAsk && question == 0) by_id_.erase(id);  // (nobody waits for it: it is not asked for)
        if (what != kAsk || question == 0) return question;
    }
    fetch(id);
    return question;
}

// fetchByName: "nameToIdCache.get(name).flatMap(nameAndId -> profileCacheById.getUnchecked(nameAndId.id()))" - whom this server
// knows by that name first, then Mojang. (Vanilla's offline server makes up a UUID for a name that Mojang does not know, and
// then asks whose that is: nobody's. Here it is nobody's at once.)
u64 Profiles::ask(std::string_view typed) {
    const std::string name(typed);
    u64 question;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!valid_name(name)) {
            question = begin();
            if (question != 0) answer(question, nullptr);
            return question;
        }
        Known* its;
        const Look what = look(by_name_, name, its);
        question = its->waits.size() < kMostForOne ? begin() : 0;
        if (question != 0 && what != kThere) its->waits.push_back(question);
        if (question != 0 && what == kThere) answer(question, its->found);
        if (what == kAsk && question == 0) by_name_.erase(name);
        if (what != kAsk || question == 0) return question;
    }
    Profile whose;
    if (whose_.cached(name, whose))
        whose_is(name, whose.uuid);
    else
        find(name);
    return question;
}

// The name is this one's: what is known of the UUID is the name's answer, or will be.
void Profiles::whose_is(const std::string& name, const Uuid& id) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        Known* its;
        const Look what = look(by_id_, id, its);
        if (what == kThere) return settle_name(name, its->found, its->outage);
        its->names.push_back(name);
        if (what == kWait) return;
    }
    fetch(id);
}

void Profiles::find(const std::string& name) {
    SessionAuth* ask;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ask = &profiles();
    }
    std::string lower(name);  // (CachedUserNameToIdResolver.get: "name.toLowerCase(Locale.ROOT)")
    for (char& c : lower)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    ask->find_profile(std::move(lower), [this, name](AuthResult&& got) {
        if (got.unavailable) LOG_WARN("Mojang could not be asked who %s is: %s", name.c_str(), got.error.c_str());
        if (got.ok && same_name(got.name, name)) {  // (An answer about somebody else is none.)
            whose_.learnt({got.uuid, got.name});
            return whose_is(name, got.uuid);
        }
        std::lock_guard<std::mutex> lock(mutex_);
        settle_name(name, nullptr, got.unavailable);
    });
}

}  // namespace server
