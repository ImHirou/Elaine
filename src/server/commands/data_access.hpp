// SPDX-License-Identifier: GPL-3.0-or-later
// DataAccessor (net.minecraft.server.commands.data): what `/data`, `/execute if data`, `/execute store` and a function's
// arguments read and write - a block entity, an entity, a storage - as one tag.
#pragma once

#include <string>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "nbt/nbt.hpp"
#include "proto/wire.hpp"
#include "server/game.hpp"
#include "text/text.hpp"

namespace server {

// What is meant, once the line is read and its source known. A block's is the game of its dimension's to answer for, an
// entity's the game that has it, a storage any game's (they are the server's one).
struct DataTarget {
    enum Kind : u8 { kBlock, kEntity, kStorage } kind = kStorage;
    proto::BlockPos pos{};  // kBlock: in a chunk that is loaded
    u32 slot = 0;           // kEntity: in this game's table
    std::string storage;    // kStorage: its identifier in full
};

struct Game::DataAccess {
    // DataAccessor.getData, appended in the network form (type, payload). False, with `why`: what vanilla's throws.
    static bool get(Game& g, const DataTarget& target, base::ByteBuf& out, text::Text& why);
    // DataAccessor.setData. False: an entity that is a player, a block that has no entity.
    static bool set(Game& g, const DataTarget& target, nbt::Tag data, text::Text& why);
};

}  // namespace server
