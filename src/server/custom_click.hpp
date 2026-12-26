// SPDX-License-Identifier: GPL-3.0-or-later
// custom_click_action: a client clicked what the server gave an identifier - a text, a sign, a button of a dialog - and says so,
// with whatever was filled in. "ServerCommonPacketListenerImpl.handleCustomClickAction" hands it to "MinecraftServer.
// handleCustomClickAction(id, payload)", which writes a line of the debug log: it is there for who builds on the server.
#pragma once

#include "nbt/nbt.hpp"
#include "proto/packets.hpp"

namespace server {

// "new NbtAccounter(32768L, 16)": what such a tag may weigh, and how deep it may be nested. False: vanilla's decoder throws,
// and the connection is closed.
inline bool readable(const proto::sb::CustomClickAction& c) {
    static constexpr nbt::Limits kClick{32768, 16};
    if (!c.payload.empty() && c.payload[0] == nbt::kEnd) return true;  // Optional.empty()
    static thread_local nbt::Doc doc;                                  // (kept: it is asked by the packet)
    return doc.parse(c.payload, nbt::Form::kNameless, kClick) == nbt::Error::kNone;
}

}  // namespace server
