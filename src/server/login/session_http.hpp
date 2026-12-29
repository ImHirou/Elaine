// SPDX-License-Identifier: GPL-3.0-or-later
// The one HTTPS request the server makes: a GET of the session server (session_auth.cpp). libcurl
// on Linux (session_auth_curl.cpp); WinHTTP, which is part of the system and reads its
// certificates, on Windows (session_auth_winhttp.cpp).
#pragma once

#include <atomic>
#include <string>

#include "proto/gen/current.hpp"

namespace server::http {

void start();   // once, before any client is opened
void finish();  // once, after every client is closed

// A thread's own: it keeps the connection to the server between requests.
struct Client;
Client* open();
void close(Client* c);

// What goes with every request, as with vanilla's: which version of the game asks (authlib's MinecraftClient.prepareRequest;
// server.Main hands it "SharedConstants.getCurrentVersion().id()"). Of who asks, and on what machine, nothing is said.
inline std::string version_header() { return "X-Client-Version: " + std::string(proto::gen::kVersionName); }

// `text` as it stands in a URL's query.
std::string escape(Client* c, const std::string& text);
// False, with `error`, when the server could not be asked. `body` is refused past a megabyte. `stop`: nobody waits for the answer
// any more - it is given up within a fifth of a second, wherever it stands: at a name, at a door that nobody opens. (WinHTTP's is
// not: there it takes the time it has.)
bool get(Client* c, const std::string& url, std::string& body, int& status, std::string& error, const std::atomic<bool>& stop);

}  // namespace server::http
