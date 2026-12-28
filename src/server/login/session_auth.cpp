// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/login/session_auth.hpp"

#include <yyjson.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include "crypto/auth.hpp"
#include "server/login/session_http.hpp"

namespace server {

bool parse_profile_json(const std::string& body, bool named, AuthResult& out) {
    yyjson_doc* doc = yyjson_read(body.data(), body.size(), 0);
    if (!doc) return false;
    bool ok = false;
    yyjson_val* root = yyjson_doc_get_root(doc);
    const char* id = yyjson_get_str(yyjson_obj_get(root, "id"));
    const char* name = named ? yyjson_get_str(yyjson_obj_get(root, "name")) : "";
    if (id && name && crypto::uuid_from_string(id, out.uuid)) {
        out.name = name;
        yyjson_val* props = yyjson_obj_get(root, "properties");
        size_t idx, max;
        yyjson_val* p;
        yyjson_arr_foreach(props, idx, max, p) {
            const char* pn = yyjson_get_str(yyjson_obj_get(p, "name"));
            const char* pv = yyjson_get_str(yyjson_obj_get(p, "value"));
            const char* ps = yyjson_get_str(yyjson_obj_get(p, "signature"));
            if (pn && pv) out.props.push_back({pn, pv, ps ? ps : ""});
        }
        ok = !named || (!out.name.empty() && out.name.size() <= 16);
    }
    yyjson_doc_free(doc);
    return ok;
}

struct SessionAuth::Pool {
    struct Job {
        u64 number;
        std::string username, server_id;  // (none: who has that name)
        std::function<void(AuthResult&&)> done;
        bool by_id = false;  // `username` is a UUID's thirty-two digits: whose that is
    };
    void worker();
    u64 push(Job job);

    std::string base_url;
    std::mutex mu;
    std::condition_variable cv;
    std::deque<Job> jobs;
    u64 last = 0;                   // the number of the newest
    std::atomic<bool> stop{false};  // (written under the lock; read without it by a request that is under way)
    std::vector<std::thread> threads;
};

SessionAuth::SessionAuth(std::string base_url, unsigned threads) : pool_(std::make_unique<Pool>()) {
    http::start();
    pool_->base_url = std::move(base_url);
    while (!pool_->base_url.empty() && pool_->base_url.back() == '/') pool_->base_url.pop_back();
    for (unsigned i = 0; i < threads; ++i) pool_->threads.emplace_back([p = pool_.get()] { p->worker(); });
}

SessionAuth::~SessionAuth() {
    {
        std::lock_guard<std::mutex> lk(pool_->mu);
        pool_->stop = true;
    }
    pool_->cv.notify_all();
    for (auto& t : pool_->threads) t.join();
    http::finish();
}

u64 SessionAuth::Pool::push(Job job) {
    u64 number;
    {
        std::lock_guard<std::mutex> lk(mu);
        number = job.number = ++last;
        jobs.push_back(std::move(job));
    }
    cv.notify_one();
    return number;
}

u64 SessionAuth::verify(std::string username, std::string server_id, std::function<void(AuthResult&&)> done) {
    return pool_->push({0, std::move(username), std::move(server_id), std::move(done)});
}

u64 SessionAuth::find_profile(std::string username, std::function<void(AuthResult&&)> done) {
    return pool_->push({0, std::move(username), {}, std::move(done)});
}

u64 SessionAuth::fetch_profile(const Uuid& id, std::function<void(AuthResult&&)> done) {
    std::string digits = crypto::uuid_to_string(id);
    std::erase(digits, '-');  // UndashedUuid.toString
    return pool_->push({0, std::move(digits), {}, std::move(done), true});
}

void SessionAuth::cancel(u64 request) {
    std::lock_guard<std::mutex> lk(pool_->mu);
    std::erase_if(pool_->jobs, [request](const Pool::Job& job) { return job.number == request; });
}

void SessionAuth::Pool::worker() {
    http::Client* client = http::open();
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lk(mu);
            cv.wait(lk, [this] { return stop || !jobs.empty(); });
            if (stop) break;
            job = std::move(jobs.front());
            jobs.pop_front();
        }
        AuthResult res;
        std::string body;
        const bool lookup = job.server_id.empty();
        const std::string name = http::escape(client, job.username);
        // (Where Mojang's directory of services has it: discovery.minecraftservices.com, session/getProfileById.)
        const std::string url = job.by_id ? base_url + "/session/minecraft/profile/" + name + "?unsigned=false"
                                : lookup
                                    ? base_url + "/users/profiles/minecraft/" + name
                                    : base_url + "/session/minecraft/hasJoined?username=" + name + "&serverId=" + job.server_id;
        int status = 0;
        std::string why;
        if (!http::get(client, url, body, status, why, stop)) {
            if (stop) break;  // (nobody is told: whoever asked ends with this)
            res.error = (lookup ? "profile server unreachable: " : "session server unreachable: ") + why;
            res.unavailable = true;
        } else if (status != 200) {
            res.error = (lookup ? "the profile server answers (HTTP " : "session server rejected the login (HTTP ") +
                        std::to_string(status) + ")";
            // (authlib, MinecraftClientHttpException.toAuthenticationException. Of a name: nobody has it is an answer.)
            res.unavailable = lookup ? status != 404 && status != 204 : status >= 500;
        } else if (!parse_profile_json(body, lookup, res)) {
            res.error = lookup ? "malformed profile server response" : "malformed session server response";
        } else {
            res.ok = true;
        }
        job.done(std::move(res));
    }
    http::close(client);
}

}  // namespace server
