// SPDX-License-Identifier: GPL-3.0-or-later
// The session server's request on Windows: WinHTTP. It is part of the system and trusts what the
// system trusts, so the executable carries neither a TLS library's configuration nor a file of
// certificates.
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <winhttp.h>

#include "server/login/session_http.hpp"

namespace server::http {

namespace {

std::wstring wide(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string error_text(const char* what) { return std::string(what) + " failed (error " + std::to_string(GetLastError()) + ")"; }

struct Handle {
    HINTERNET h = nullptr;
    ~Handle() {
        if (h) WinHttpCloseHandle(h);
    }
};

}  // namespace

void start() {}
void finish() {}

// A session: WinHTTP keeps the connections of one, so the TLS connection stays warm.
Client* open() {
    // The proxy the machine's WinHTTP is set to (netsh winhttp), if any - not the one the system
    // would look for by itself, which is seconds of the first login.
    const HINTERNET session =
        WinHttpOpen(L"minecraft-server", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (session) {
        // Each step has its limit here where libcurl has one for the whole request (ten seconds):
        // short ones for finding and reaching the server, so that all of it stays within a login's time.
        WinHttpSetTimeouts(session, 3000, 5000, 5000, 10000);
        DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;  // as libcurl: an answer that points elsewhere is the answer
        WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof never);
    }
    return reinterpret_cast<Client*>(session);
}

void close(Client* c) {
    if (c) WinHttpCloseHandle(reinterpret_cast<HINTERNET>(c));
}

// Everything but RFC 3986's unreserved characters as %XX: what curl_easy_escape gives.
std::string escape(Client*, const std::string& text) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (const char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ||
            c == '~') {
            out += ch;
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

bool get(Client* c, const std::string& url, std::string& body, int& status, std::string& error, const std::atomic<bool>&) {
    const HINTERNET session = reinterpret_cast<HINTERNET>(c);
    if (!session) {
        error = "no HTTP session";
        return false;
    }
    const std::wstring wurl = wide(url);
    wchar_t host[256];
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof parts;
    parts.lpszHostName = host;
    parts.dwHostNameLength = sizeof host / sizeof host[0];
    parts.dwUrlPathLength = static_cast<DWORD>(-1);    // (a pointer into wurl: the path...
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);  //  ...and the query, which follows it there)
    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &parts)) {
        error = "not a URL: " + url;
        return false;
    }
    Handle connection{WinHttpConnect(session, host, parts.nPort, 0)};
    if (!connection.h) {
        error = error_text("WinHttpConnect");
        return false;
    }
    Handle request{WinHttpOpenRequest(connection.h, L"GET", parts.lpszUrlPath, nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)};
    if (!request.h) {
        error = error_text("WinHttpOpenRequest");
        return false;
    }
    const std::wstring headers = wide(version_header());
    if (!WinHttpSendRequest(request.h, headers.c_str(), static_cast<DWORD>(headers.size()), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        error = error_text("the request");
        return false;
    }
    DWORD code = 0, size = sizeof code;
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                             &code, &size, WINHTTP_NO_HEADER_INDEX)) {
        error = error_text("reading the status");
        return false;
    }
    status = static_cast<int>(code);
    for (;;) {
        char chunk[8192];
        DWORD got = 0;
        if (!WinHttpReadData(request.h, chunk, sizeof chunk, &got)) {
            error = error_text("reading the answer");
            return false;
        }
        if (got == 0) break;
        if (body.size() + got > (1u << 20)) {  // a profile is a few KB; refuse anything silly
            error = "the answer is too large";
            return false;
        }
        body.append(chunk, got);
    }
    return true;
}

}  // namespace server::http
