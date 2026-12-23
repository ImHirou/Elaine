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

// CURLOPT_XFERINFOFUNCTION: anything but 0 ends the request.
int on_progress(void* stop, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return static_cast<const std::atomic<bool>*>(stop)->load(std::memory_order_relaxed);
}

CURL* curl_of(Client* c) { return reinterpret_cast<CURL*>(c); }

}  // namespace

void start() { curl_global_init(CURL_GLOBAL_DEFAULT); }
void finish() { curl_global_cleanup(); }

// reused: keeps the TLS connection to the session server warm
Client* open() { return reinterpret_cast<Client*>(curl_easy_init()); }
void close(Client* c) { curl_easy_cleanup(curl_of(c)); }

std::string escape(Client* c, const std::string& text) {
    char* esc = curl_easy_escape(curl_of(c), text.c_str(), static_cast<int>(text.size()));
    std::string out = esc ? esc : "";
    curl_free(esc);
    return out;
}

bool get(Client* c, const std::string& url, std::string& body, int& status, std::string& error, const std::atomic<bool>& stop) {
    CURL* curl = curl_of(c);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 10000L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, on_progress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, const_cast<std::atomic<bool>*>(&stop));
    const CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    status = static_cast<int>(code);
    if (rc != CURLE_OK) {
        error = curl_easy_strerror(rc);
        return false;
    }
    return true;
}

}  // namespace server::http
