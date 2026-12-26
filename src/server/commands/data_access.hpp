// SPDX-License-Identifier: GPL-3.0-or-later
// DataAccessor (net.minecraft.server.commands.data): what `/data`, `/execute if data`, `/execute store` and a function's
// arguments read and write - a block entity, an entity, a storage - as one tag. docs/conventions/commands.md, "/data".
#pragma once

#include <deque>
#include <span>
#include <string>
#include <vector>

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

// All that an entity or a block entity saves as, a compound - or what came of one that is elsewhere -: read once, and looked at
// along as many paths as somebody has. (Of a storage nobody takes all to look at a part.)
struct DataWhole {
    nbt::Tag root;
    usize size() const { return bytes_.len; }

  private:
    friend class Game;
    base::ByteBuf bytes_;
    nbt::Doc doc_;
};

// What a path names (NbtPath.get), of one of the three; without a path all of it, a compound.
struct DataRead {
    u32 count = 0;        // how many tags there are: NbtPath.countMatching
    std::string missing;  // of none: the path up to the node that found nothing (arguments.nbtpath.nothing_found)
    // Of one: what it comes to without being copied - which is all that `/data get` returns.
    nbt::Type type = nbt::kEnd;
    double number = 0;  // a number's
    u32 size = 0;       // entries, elements, or a string's letters (UTF-16)
    // They, as long as this lives and the DataWhole they are of: where they were asked for (Game::DataAccess::Want).
    std::vector<nbt::Tag> found;

  private:
    friend class Game;
    DataWhole whole_;      // of an entity and a block
    base::ByteBuf bytes_;  // of a storage: a copy of what was found
    nbt::Doc doc_;
};

// What one text may cost (Game::Scores::resolve) - all the pages of a book are one -: whoever holds a book in creative mode has
// written it, and it is resolved in a tick. Vanilla counts how many of its data are shown and has no end of what is read for
// them.
struct DataBudget {
    static constexpr usize kMostShown = usize{64} << 10;
    static constexpr u64 kMostWork = 1u << 20;
    static constexpr u64 kOfOne = 64;  // ...of it for each that is asked for, whatever it comes to
    u32 count = 0;                     // ResolutionContext.resolvedComponentCount
    usize bytes = kMostShown;          // of tags that are shown: ours
    // Of tags that are looked at on the way, and of bytes that an entity or a block saved itself as, two for one: ours. Each is
    // read once, however often it is asked for. Nothing more is found when there is none left.
    u64 work = kMostWork;
    struct Kept {
        DataTarget target;
        bool there = false;
        DataWhole all;
    };
    std::deque<Kept> read;
};

struct Game::DataAccess {
    // DataAccessor.getData, all of it, appended in the network form (type, payload). False, with `why`: what vanilla's throws.
    // (Who wants a part of it reads that part: a storage may be megabytes.)
    static bool get(Game& g, const DataTarget& target, base::ByteBuf& out, text::Text& why);

    enum class Want : u8 {
        kSize,   // how many, and of one how much it is: `/execute if data`, what `/data get` returns
        kShown,  // ...and the one, to be shown (printed): not if that is too large
        kTags,   // ...and all of them
    };
    // getData, and what `path` names in it - without one all of it. Of a storage that alone is copied. `left`: as of nbt::find,
    // for who has only so much to spend; `most`: how long the copies of a storage's may be together - those that are beyond are
    // not among `found`. False: `why`, there is no such target; a path that finds nothing is no error here (`missing`).
    static bool read(Game& g, const DataTarget& target, const nbt::Path* path, Want want, DataRead& out, text::Text& why,
                     u64* left = nullptr, usize most = ~usize{0});
    // ...and of the one compound that it names only these of its entries, as a compound (type, payload) behind `out`: what a
    // function is given out of a storage of megabytes is a word or two. `read` is as of kSize; where it names something else
    // `out` is as it was.
    static bool members(Game& g, const DataTarget& target, const nbt::Path* path, std::span<const std::string> names,
                        DataRead& read, base::ByteBuf& out, text::Text& why);
    // ...of what was read already, or has come with the line (Named::stacks).
    static bool whole(Game& g, const DataTarget& target, DataWhole& out, text::Text& why);
    static bool hold(std::span<const u8> tag, DataWhole& out);
    static void along(nbt::Tag root, const nbt::Path* path, Want want, DataRead& out, u64* left = nullptr);

    // DataAccessor.setData. False: an entity that is a player, a block that has no entity.
    static bool set(Game& g, const DataTarget& target, nbt::Tag data, text::Text& why);

    // getData, something done to it along a path, setData - as one: a storage is changed where it lies, and nobody else reads or
    // writes one in between, so `edit` asks nothing of a game. It returns how much it changed, and nought is an error: the
    // edit's own (said_of) or, without one, "commands.data.merge.failed". False: `why`; `count` is what `edit` returned.
    template <class F>
    static bool change(Game& g, const DataTarget& target, F&& edit, i32& count, text::Text& why) {
        using Fn = std::remove_reference_t<F>;
        return change(g, target, false, [](void* fn, nbt::Edit& e) { return (*static_cast<Fn*>(fn))(e); }, &edit, count, why);
    }
    // ExecuteCommand.storeData: `path.set(data, value)`, then setData - of what the path has made of it, if it changed nothing.
    // An error is nobody's to hear of ("catch (CommandSyntaxException) {}"), and nothing is set then.
    static void store(Game& g, const DataTarget& target, const nbt::Path& path, nbt::Tag value);
    // What a path that was changed along says it failed of.
    static text::Text said_of(const nbt::Edit& edit);

    // getModifiedSuccess; getPrintSuccess(tag), of what was read to be shown - one that is too large for a message is said to be,
    // in words of ours; getPrintSuccess(path, scale, value).
    static text::Text modified(Game& g, const DataTarget& target);
    static text::Text printed(Game& g, const DataTarget& target, const DataRead& read);
    static text::Text scaled(Game& g, const DataTarget& target, const nbt::Path& path, double scale, i32 value);

    // ---- /data (server/commands/data.cpp). `at` is ArgProvider.access of the argument `target` or `source`: what it names now -
    // where that is an entity of another dimension its tag is in `brought`, and there is no target. False: Invocation::fail has
    // said why.
    using At = bool (*)(cmd::Invocation& in, std::string_view argument, DataTarget& out, DataWhole& brought);
    static i32 command(cmd::Invocation& in, At at);
    // What stands behind `from`, `string` or `value`, for a line that is run by the game of its target and not by the one it is
    // read in: a list of tags (type, payload), which goes with it (Errand::stacks).
    static bool sources(cmd::Invocation& in, At at, std::vector<u8>& out);

    // ---- in a text (server/commands/data_text.cpp): SelectorContents.resolve and NbtContents.resolve, of a text that is
    // resolved by `source` - and by the line `in`, which brings whom its texts name in other dimensions. `fill` resolves what is
    // in what the data says is a text. `wrong`: what vanilla throws, by its key; nothing more is filled in then.
    static void fill(Game& g, const text::Hole& hole, const cmd::Source& source, const cmd::Invocation* in,
                     const text::Fill& fill, DataBudget& budget, const char*& wrong, base::ByteBuf& out);

  private:
    struct Sources;
    static bool sources(cmd::Invocation& in, At at, Sources& out);
    static bool change(Game& g, const DataTarget& target, bool anyway, i32 (*edit)(void*, nbt::Edit&), void* fn, i32& count,
                       text::Text& why);
    // BlockDataAccessor.setData, EntityDataAccessor.setData. `why` empty: "command.failed", for what vanilla's own code throws.
    static bool set_block(Game& g, proto::BlockPos pos, nbt::Tag data, text::Text& why);
    static bool set_entity(Game& g, u32 slot, nbt::Tag data, text::Text& why);
    static bool block_entity_known(Game& g, proto::BlockPos pos);
    static bool set_moving_piston(Game& g, u32 data, nbt::Tag tag);
    static void put(Game& g, u32 slot, const double at[3]);
};

}  // namespace server
