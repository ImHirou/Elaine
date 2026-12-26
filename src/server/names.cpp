// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/names.hpp"

#include <yyjson.h>

#include <algorithm>
#include <functional>
#include <vector>

#include "base/log.hpp"
#include "crypto/auth.hpp"
#include "proto/wire.hpp"
#include "server/access.hpp"

namespace server {

namespace {

constexpr usize kKept = 1000;  // GAMEPROFILES_MRU_LIMIT: so many are written
constexpr usize kHeld = 4 * kKept;

}  // namespace

bool same_name(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return (x >= 'A' && x <= 'Z' ? x + 32 : x) == (y >= 'A' && y <= 'Z' ? y + 32 : y);
           });
}

std::string Names::lower(std::string_view name) {
    std::string out(name);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return out;
}

void Names::open(const std::string& path, bool online, const std::string& profile_server) {
    std::lock_guard<std::mutex> lock(mutex_);
    online_ = online;
    if (online) mojang_ = std::make_unique<SessionAuth>(profile_server, 2);
    std::string text, err;
    const ReadFile read = read_file(path, text, err);
    if (read == ReadFile::kMissing) return;
    text = file_text(text);
    yyjson_doc* doc = read == ReadFile::kThere ? yyjson_read(text.data(), text.size(), 0) : nullptr;
    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!yyjson_is_arr(root)) {  // "Failed to load profile cache {}": it is only a cache, and is made anew
        LOG_WARN("%s cannot be read: the names in it will be asked for again", path.c_str());
        yyjson_doc_free(doc);
        return;
    }
    // "Lists.reverse(this.load()).forEach(this::safeAdd)": who was asked for last stands first, and is the last to be added.
    std::vector<Known> read_in;
    usize i, n;
    yyjson_val* entry;
    yyjson_arr_foreach(root, i, n, entry) {
        const char* uuid = yyjson_get_str(yyjson_obj_get(entry, "uuid"));
        const char* name = yyjson_get_str(yyjson_obj_get(entry, "name"));
        const char* until = yyjson_get_str(yyjson_obj_get(entry, "expiresOn"));
        Known k;
        if (!uuid || !name || !until || !crypto::uuid_from_string(uuid, k.profile.uuid) || !parse_date(until, k.expires_ms))
            continue;
        k.profile.name = name;
        if (k.profile.name.size() <= kMostName) read_in.push_back(std::move(k));
    }
    yyjson_doc_free(doc);
    while (!read_in.empty()) {
        put(std::move(read_in.back()));
        read_in.pop_back();
    }
}

void Names::put(Known known) {
    known.last = ++count_;
    const auto shared = std::make_shared<Known>(std::move(known));
    by_name_[lower(shared->profile.name)] = shared;
    by_uuid_[shared->profile.uuid] = shared;
    if (by_name_.size() > kHeld || by_uuid_.size() > kHeld) forget_the_oldest();
}

void Names::add(const Profile& p) {
    put({p, month_later(wall_ms()), 0});  // (how long a name is somebody's before it is asked for again)
    unsaved_.store(true, std::memory_order_relaxed);
}

// (Vanilla forgets nobody until it is started again. An offline server takes a name after the other from anybody who sends them.)
void Names::forget_the_oldest() {
    std::vector<u64> last;
    last.reserve(by_name_.size() + by_uuid_.size());
    for (const auto& [name, k] : by_name_) last.push_back(k->last);
    for (const auto& [uuid, k] : by_uuid_) last.push_back(k->last);
    std::sort(last.begin(), last.end(), std::greater<>());
    last.erase(std::unique(last.begin(), last.end()), last.end());
    if (last.size() <= kKept) return;
    const u64 oldest = last[kKept - 1];
    std::erase_if(by_name_, [&](const auto& e) { return e.second->last < oldest; });
    std::erase_if(by_uuid_, [&](const auto& e) { return e.second->last < oldest; });
}

bool Names::cached(std::string_view name, Profile& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto at = by_name_.find(lower(name));
    if (at == by_name_.end()) return false;
    const std::shared_ptr<Known> known = at->second;
    if (wall_ms() >= known->expires_ms) {
        by_uuid_.erase(known->profile.uuid);
        by_name_.erase(at);
        unsaved_.store(true, std::memory_order_relaxed);
        return false;
    }
    known->last = ++count_;
    out = known->profile;
    return true;
}

// createUnknownProfile, "NameAndId.createOffline(name)". (Vanilla asks Mojang first in offline mode too, whose profiles nobody
// who joins such a server has; and where Mojang knows nobody, takes the name in small letters, whose UUID is not that of the name
// as it is written. Here a name that is typed is the player who comes with that name.)
bool Names::offline(std::string_view name, Profile& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (online_) return false;
    out = {crypto::offline_uuid(name), std::string(name)};
    add(out);
    return true;
}

bool Names::worth_asking(std::string_view name) const {
    if (!mojang_ || name.empty() || name.size() > 16) return false;
    // (As the last part of an address these two are no name but a way up: another question, of nobody.)
    if (name == "." || name == "..") return false;
    return std::all_of(name.begin(), name.end(), [](char c) { return c > 32 && c < 127; });
}

u64 Names::ask(std::string_view name) {
    u64 question;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        question = ++questions_;
        asked_.insert(question);
    }
    // (Not under the lock: the answer takes it, and may be there before this returns.)
    mojang_->find_profile(lower(name), [this, question, asked = std::string(name)](AuthResult&& got) {
        if (got.unavailable) LOG_WARN("Mojang could not be asked who somebody is: %s", got.error.c_str());
        // (An answer about somebody else is none: whoever it is of would be somebody else from here on.)
        const bool it = got.ok && same_name(got.name, asked);
        if (got.ok && !it) LOG_WARN("asked who '%s' is, the profile server answers with another name", asked.c_str());
        std::lock_guard<std::mutex> lock(mutex_);
        if (it) add({got.uuid, got.name});
        asked_.erase(question);
    });
    return question;
}

bool Names::answered(u64 question) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return !asked_.contains(question);
}

void Names::learnt(const Profile& p) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (online_) add(p);
}

std::string Names::joined(const Uuid& who, const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto known = by_uuid_.find(who);
    std::string was = known == by_uuid_.end() ? name : known->second->profile.name;
    add({who, name});
    return was;
}

bool Names::take_unsaved(std::string& out) {
    if (!unsaved_.load(std::memory_order_relaxed)) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    unsaved_.store(false, std::memory_order_relaxed);
    out = json();
    return !out.empty();
}

// save: getTopMRUProfiles(1000), in one line.
std::string Names::json() const {
    std::vector<const Known*> all;
    all.reserve(by_uuid_.size());
    for (const auto& [uuid, k] : by_uuid_) all.push_back(k.get());
    std::sort(all.begin(), all.end(), [](const Known* a, const Known* b) { return a->last > b->last; });
    if (all.size() > kKept) all.resize(kKept);
    std::string out = "[";
    for (const Known* k : all) {
        if (out.size() > 1) out += ',';
        out += "{\"uuid\":\"" + text::uuid_string(k->profile.uuid) + "\",\"name\":\"";
        proto::json_escape(out, k->profile.name);
        out += "\",\"expiresOn\":\"" + format_date(k->expires_ms) + "\"}";
    }
    out += ']';
    return out;
}

}  // namespace server
