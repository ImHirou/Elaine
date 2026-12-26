// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/login/services_keys.hpp"

#include <yyjson.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "base/log.hpp"
#include "base/platform.hpp"
#include "server/login/session_http.hpp"

namespace server {

struct ServicesKeys::Asking {
    std::string url;
    u32 minute_ms = 0;
    std::mutex mutex;
    std::condition_variable changed;
    std::shared_ptr<const Keys> keys;
    std::vector<std::function<void()>> waiting;                  // when_answered: whom the first answer is for
    std::atomic<bool> any{false}, answered{false}, stop{false};  // (written under the lock; read without it)
    bool ended = false;                                          // the thread has nothing left to do
    std::thread thread;

    void run();
    bool ask();
};

ServicesKeys::ServicesKeys() = default;
ServicesKeys::~ServicesKeys() { stop(); }

void ServicesKeys::open(std::string server, u32 minute_ms) {
    while (!server.empty() && server.back() == '/') server.pop_back();
    http::start();
    asking_ = std::make_shared<Asking>();
    asking_->url = std::move(server) + "/publickeys";
    asking_->minute_ms = minute_ms;
    asking_->thread = std::thread([a = asking_] {
        base::set_thread_name("keys");
        a->run();
        std::lock_guard<std::mutex> lock(a->mutex);
        a->ended = true;
        a->changed.notify_all();
    });
}

void ServicesKeys::stop() {
    if (!asking_ || !asking_->thread.joinable()) return;
    std::unique_lock<std::mutex> lock(asking_->mutex);
    asking_->stop = true;
    asking_->waiting.clear();
    asking_->changed.notify_all();
    const bool ended = asking_->changed.wait_for(lock, std::chrono::seconds(1), [this] { return asking_->ended; });
    lock.unlock();
    if (ended) {
        asking_->thread.join();
        return http::finish();
    }
    LOG_WARN("the request for Mojang's keys does not end: the server does not wait for it");
    asking_->thread.detach();
}

std::shared_ptr<const ServicesKeys::Keys> ServicesKeys::look() const {
    if (!asking_) return nullptr;
    std::lock_guard<std::mutex> lock(asking_->mutex);
    return asking_->keys;
}

bool ServicesKeys::any() const { return asking_ && asking_->any.load(std::memory_order_acquire); }
bool ServicesKeys::answered() const { return !asking_ || asking_->answered.load(std::memory_order_acquire); }

void ServicesKeys::when_answered(std::function<void()> then) const {
    if (!answered()) {
        std::lock_guard<std::mutex> lock(asking_->mutex);
        if (asking_->stop) return;
        if (!asking_->answered) return asking_->waiting.push_back(std::move(then));
    }
    then();
}

// RetryableFetch: BASE_FAILURE_INTERVAL_MINUTES = 5, MAX_BACKOFF_EXPONENT = 6, REFRESH_INTERVAL_HOURS = 24. "if (value.get() ==
// null) { exponent = Math.min(failureCount.getAndIncrement(), 6); executor.schedule(this, retryIntervalInMinutes * (1 <<
// exponent), MINUTES) } else executor.schedule(this, refreshIntervalInHours, HOURS)": those there are stay when they cannot be
// had again.
u32 ServicesKeys::minutes_to_the_next(bool have, u32& failures) {
    if (have) return 24 * 60;
    return 5u << std::min(failures++, 6u);
}

void ServicesKeys::Asking::run() {
    u32 failures = 0;
    for (;;) {
        if (ask()) failures = 0;
        std::unique_lock<std::mutex> lock(mutex);
        answered = true;
        std::vector<std::function<void()>> told;
        told.swap(waiting);
        lock.unlock();
        for (const std::function<void()>& then : told) then();
        lock.lock();
        const u32 minutes = minutes_to_the_next(keys != nullptr, failures);
        if (!keys && !stop)
            LOG_WARN("no chat can be signed until Mojang's keys are here: asked for again in %u minutes", minutes);
        changed.wait_for(lock, std::chrono::milliseconds(u64{minutes} * minute_ms), [this] { return stop.load(); });
        if (stop) return;
    }
}

bool ServicesKeys::Asking::ask() {
    http::Client* const client = http::open();
    std::string body, why;
    int status = 0;
    const bool came = http::get(client, url, body, status, why, stop);
    http::close(client);
    if (stop) return false;
    if (!came || status != 200) {
        LOG_WARN("Failed to request Minecraft Services public key: %s",
                 came ? ("the server answers HTTP " + std::to_string(status)).c_str() : why.c_str());
        return false;
    }
    auto got = std::make_shared<Keys>();
    if (!parse(body, *got)) {
        LOG_WARN("Received malformed Minecraft Services public key data");
        return false;
    }
    // (An answer that names none is one to vanilla, which then asks again after a day. Here it is as if none had come.)
    if (got->empty()) return false;
    std::lock_guard<std::mutex> lock(mutex);
    keys = std::move(got);
    any.store(true, std::memory_order_release);
    return true;
}

// MinecraftServicesKeyInfo.fetch: {"profilePropertyKeys": [{"publicKey": <base64, X.509>}...], "playerCertificateKeys": [...]}, a
// list that is not there is an empty one, and a key that is none makes the whole answer malformed. (The first are what a
// profile's textures are signed with: nobody here checks those.)
bool ServicesKeys::parse(const std::string& json, Keys& out) {
    yyjson_doc* const doc = yyjson_read(json.data(), json.size(), 0);
    if (!doc) return false;
    yyjson_val* const root = yyjson_doc_get_root(doc);
    bool ok = yyjson_is_obj(root);
    for (const char* name : {"profilePropertyKeys", "playerCertificateKeys"}) {
        yyjson_val* const list = ok ? yyjson_obj_get(root, name) : nullptr;
        if (!list || yyjson_is_null(list)) continue;
        ok = yyjson_is_arr(list);
        size_t i, n;
        yyjson_val* entry;
        yyjson_arr_foreach(list, i, n, entry) {
            yyjson_val* const text = yyjson_obj_get(entry, "publicKey");
            std::vector<u8> der;
            std::shared_ptr<const crypto::RsaPublicKey> key;
            if (yyjson_is_str(text) && crypto::base64_decode({yyjson_get_str(text), yyjson_get_len(text)}, der))
                key = crypto::RsaPublicKey::parse(der);
            ok = ok && key;
            if (key && name[1] == 'l') out.push_back(std::move(key));
        }
    }
    yyjson_doc_free(doc);
    if (!ok) out.clear();
    return ok;
}

}  // namespace server
