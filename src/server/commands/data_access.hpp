// SPDX-License-Identifier: GPL-3.0-or-later
// DataAccessor (net.minecraft.server.commands.data): what `/data`, `/execute if data`, `/execute store` and a function's
// arguments read and write - a block entity, an entity, a storage - as one tag.
#pragma once

#include <string>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "nbt/nbt.hpp"
#include "nbt/ops.hpp"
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

// What a path names (NbtPath.get), of one of the three; without a path all of it, a compound.
struct DataRead {
    u32 count = 0;                // how many tags there are: NbtPath.countMatching
    std::string missing;          // of none: the path up to the node that found nothing (arguments.nbtpath.nothing_found)
    std::vector<nbt::Tag> found;  // they, as long as this lives: where they were asked for (Game::DataAccess::Want)

  private:
    friend class Game;
    base::ByteBuf bytes_;
    nbt::Doc doc_;
};

struct Game::DataAccess {
    // DataAccessor.getData, appended in the network form (type, payload). False, with `why`: what vanilla's throws.
    static bool get(Game& g, const DataTarget& target, base::ByteBuf& out, text::Text& why);
    // DataAccessor.setData. False: an entity that is a player, a block that has no entity.
    static bool set(Game& g, const DataTarget& target, nbt::Tag data, text::Text& why);

    enum class Want : u8 {
        kSize,   // how many
        kShown,  // ...and the one, to be shown
        kTags,   // ...and all of them
    };
    // getData, and what `path` names in it - without one all of it. False: `why`, there is no such target; a path that finds
    // nothing is no error here (`missing`).
    static bool read(Game& g, const DataTarget& target, const nbt::Path* path, Want want, DataRead& out, text::Text& why);
    // ExecuteCommand.storeData: `path.set(data, value)`, then setData. An error is nobody's to hear of, and nothing is set then.
    static void store(Game& g, const DataTarget& target, const nbt::Path& path, nbt::Tag value);
};

}  // namespace server
