// SPDX-License-Identifier: GPL-3.0-or-later
#include <curl/curl.h>

#include "server/login/session_http.hpp"

namespace server::http {

namespace {

size_t on_body(char* data, size_t size, size_t nmemb, void* user) {
    auto* out = static_cast<std::string*>(user);
    if (out->size() + size * nmemb > (1u << 20)) return 0;  // a profile is a few KB; refuse anything silly
    out->append(data, size * nmemb);
    return size * nmemb;
}

}  // namespace

// The connection to the server is the multi handle's to keep warm, between one request and the next.
struct Client {
    CURL* easy = nullptr;
    CURLM* multi = nullptr;
    curl_slist* headers = nullptr;  // (`easy` only has its address)
};

void start() { curl_global_init(CURL_GLOBAL_DEFAULT); }
void finish() { curl_global_cleanup(); }

// A name is looked up by a thread of curl's own, which may be at it for as long as the name server says nothing: whoever closes
// does not wait for it. (Two options: of curl 7.87, and of 8.20, which has its threads in a pool.)
Client* open() {
    Client* const c = new Client{curl_easy_init(), curl_multi_init(), curl_slist_append(nullptr, version_header().c_str())};
    curl_easy_setopt(c->easy, CURLOPT_HTTPHEADER, c->headers);
#if LIBCURL_VERSION_NUM >= 0x075700
    curl_easy_setopt(c->easy, CURLOPT_QUICK_EXIT, 1L);
#endif
#if LIBCURL_VERSION_NUM >= 0x081400
    curl_multi_setopt(c->multi, CURLMOPT_QUICK_EXIT, 1L);
#endif
    return c;
}
void close(Client* c) {
    curl_multi_cleanup(c->multi);
    curl_easy_cleanup(c->easy);
    curl_slist_free_all(c->headers);
    delete c;
}

std::string escape(Client* c, const std::string& text) {
    char* esc = curl_easy_escape(c->easy, text.c_str(), static_cast<int>(text.size()));
    std::string out = esc ? esc : "";
    curl_free(esc);
    return out;
}

// curl_easy_perform would do, but for `stop`: what that calls while it goes on (CURLOPT_XFERINFOFUNCTION) it does not call while
// it looks a name up or waits for a connection to be taken - nine of its ten seconds, behind a wall that swallows what comes.
bool get(Client* c, const std::string& url, std::string& body, int& status, std::string& error, const std::atomic<bool>& stop) {
    CURL* curl = c->easy;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 10000L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    CURLMcode ok = curl_multi_add_handle(c->multi, curl);
    int running = 1;
    while (ok == CURLM_OK && running && !stop.load(std::memory_order_relaxed)) {
        ok = curl_multi_perform(c->multi, &running);
        if (ok == CURLM_OK && running) ok = curl_multi_poll(c->multi, nullptr, 0, 200, nullptr);
    }
    CURLcode rc = ok == CURLM_OK ? CURLE_ABORTED_BY_CALLBACK : CURLE_FAILED_INIT;  // (given up; or curl itself has failed)
    int left = 0;
    while (const CURLMsg* const message = curl_multi_info_read(c->multi, &left))
        if (message->msg == CURLMSG_DONE) rc = message->data.result;
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    status = static_cast<int>(code);
    curl_multi_remove_handle(c->multi, curl);
    if (rc == CURLE_OK) return true;
    error = ok == CURLM_OK ? curl_easy_strerror(rc) : curl_multi_strerror(ok);
    return false;
}

}  // namespace server::http
