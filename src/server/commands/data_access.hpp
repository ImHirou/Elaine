// SPDX-License-Identifier: GPL-3.0-or-later
// DataAccessor (net.minecraft.server.commands.data): what `/data`, `/execute if data`, `/execute store` and a function's
// arguments read and write - a block entity, an entity, a storage - as one tag. docs/conventions/commands.md, "/data".
#pragma once

#include <memory>
#include <string>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "nbt/edit.hpp"
#include "nbt/nbt.hpp"
#include "nbt/ops.hpp"
#include "proto/wire.hpp"
#include "server/commands/storages.hpp"
#include "server/game.hpp"
#include "text/component.hpp"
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

// What there is at one, read: a compound, which lives as long as this does.
struct DataRead {
    nbt::Tag root;

  private:
    friend class Game;
    base::ByteBuf bytes_;  // of an entity and a block, which save themselves for it
    nbt::Doc doc_;
    Storages::Kept stored_;  // a storage's own; null: there is none
};

struct Game::DataAccess {
    // DataAccessor.getData, appended in the network form (type, payload). False, with `why`: what vanilla's throws.
    static bool get(Game& g, const DataTarget& target, base::ByteBuf& out, text::Text& why);
    // ...to be looked at: a storage is not copied for it.
    static bool read(Game& g, const DataTarget& target, DataRead& out, text::Text& why);
    // ...of one that is elsewhere, whose tag has come with the line.
    static bool hold(std::span<const u8> tag, DataRead& out);
    // DataAccessor.setData. False: an entity that is a player, a block that has no entity.
    static bool set(Game& g, const DataTarget& target, nbt::Tag data, text::Text& why);

    // getData, something done to it along a path, setData - as one: of a storage nobody else has written it in between. `edit`
    // is run on what is there, and again if it was another by then; it returns how much it changed, and nought is an error: the
    // edit's own (said_of) or, without one, "commands.data.merge.failed". False: `why`; `count` is what `edit` returned.
    template <class F>
    static bool change(Game& g, const DataTarget& target, F&& edit, i32& count, text::Text& why) {
        using Fn = std::remove_reference_t<F>;
        return change(g, target, [](void* fn, nbt::Edit& e) { return (*static_cast<Fn*>(fn))(e); }, &edit, count, why);
    }
    // ExecuteCommand.storeData: `path.set(data, value)`, then setData. An error is nobody's to hear of: "catch
    // (CommandSyntaxException) {}" - and what is there already is set all the same (nought changed is no error of `set`).
    static void store(Game& g, const DataTarget& target, const nbt::Path& path, nbt::Tag value);
    // What a path that was changed along says it failed of.
    static text::Text said_of(const nbt::Edit& edit);

    // getModifiedSuccess; getPrintSuccess(tag); getPrintSuccess(path, scale, value). None of a tag too large to show in one
    // message, which is ours to refuse.
    static text::Text modified(Game& g, const DataTarget& target);
    static bool printed(Game& g, const DataTarget& target, nbt::Tag tag, text::Text& out);
    static text::Text scaled(Game& g, const DataTarget& target, const nbt::Path& path, double scale, i32 value);

    // ---- /data (server/commands/data.cpp). `at` is ArgProvider.access of the argument `target` or `source`: what it names now -
    // where that is an entity of another dimension its tag is in `brought`, and there is no target. False: Invocation::fail has
    // said why.
    using At = bool (*)(cmd::Invocation& in, std::string_view argument, DataTarget& out, DataRead& brought);
    static i32 command(cmd::Invocation& in, At at);
    // What stands behind `from`, `string` or `value`, for a line that is run by the game of its target and not by the one it is
    // read in: a list of tags (type, payload), which goes with it (Errand::stacks).
    static bool sources(cmd::Invocation& in, At at, std::vector<u8>& out);

    // ---- in a text (server/commands/data_text.cpp): SelectorContents.resolve and NbtContents.resolve, of a text that is
    // resolved by `source` - and by the line `in`, which brings whom its texts name in other dimensions. `fill` resolves what is
    // in what the data says is a text. `wrong`: what vanilla throws, by its key; nothing more is filled in then.
    struct Budget {                     // of one text
        u32 count = 0;                  // ResolutionContext.resolvedComponentCount
        usize bytes = usize{64} << 10;  // of tags that are shown: ours
    };
    static void fill(Game& g, const text::Hole& hole, const cmd::Source& source, const cmd::Invocation* in,
                     const text::Fill& fill, Budget& budget, const char*& wrong, base::ByteBuf& out);

  private:
    struct Sources;
    static bool sources(cmd::Invocation& in, At at, Sources& out);
    static bool change(Game& g, const DataTarget& target, i32 (*edit)(void*, nbt::Edit&), void* fn, i32& count, text::Text& why);
    // BlockDataAccessor.setData, EntityDataAccessor.setData. `why` empty: "command.failed", for what vanilla's own code throws.
    static bool set_block(Game& g, proto::BlockPos pos, nbt::Tag data, text::Text& why);
    static bool set_entity(Game& g, u32 slot, nbt::Tag data, text::Text& why);
    static bool block_entity_known(Game& g, proto::BlockPos pos);
    static bool set_moving_piston(Game& g, u32 data, nbt::Tag tag);
    static void put(Game& g, u32 slot, const double at[3]);
};

}  // namespace server
