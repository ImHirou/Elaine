// SPDX-License-Identifier: GPL-3.0-or-later
// What a client says in its handshake of where it means to go, beside the host itself: "play.example.org?_id=lobby&key=value"
// (net.minecraft.network.ServerConnectionDetails, QueryProperties). A server that is given ids lets in only who names one of
// them. Pure: no socket.
#pragma once

#include <string>
#include <string_view>

namespace server {

// "details.properties().get(key)": what stands behind the last `key=` there is, "" where it has no "=". False: it is not
// among them - or one of them all cannot be read, at which vanilla throws (URLDecoder) and the connection ends as well.
bool intent_property(std::string_view host, std::string_view key, std::string& value);

// DedicatedServer.acceptsConnection. `ids`: allowed-connection-ids, as it stands in server.properties: with commas between them,
// and blanks about them that do not count. Where it is empty everybody is let in; of nothing but commas, nobody.
bool accepts_connection(std::string_view ids, std::string_view host);

}  // namespace server
