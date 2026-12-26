// SPDX-License-Identifier: GPL-3.0-or-later
// Command storages (net.minecraft.world.level.storage.CommandStorage): tags that belong to nobody, each under an identifier of
// its own, which `/data`, `/execute store storage`, a function's arguments and a text read and write. The server has one set of
// them, whichever dimension asks.
//
// Behind a mutex of its own, and nothing of it is ever changed: what lies under a name is a whole tag that was read once
// (StoredTag) and is replaced by another. So who reads holds the mutex for as long as it takes to count one reference more, and
// goes on with what it has however long it likes; and who changes one works out the new tag beside it and puts it in the place
// of the one it went by - `put` says whether that is what is there still, and if a game was quicker it is worked out again.
//
// Vanilla keeps them in a file a namespace (data/<namespace>/command_storage.dat) and has no end of how large one may grow. Here
// they are one file, `storages.bin`, which the hub writes with the scoreboard's and only where one of them is another by then
// (docs/conventions/what-is-kept-on-disk.md); one is at most kMostOfOne long and all of them kMostTogether: a file is written
// whole, and a command that doubles its storage has a gigabyte after thirty runs.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "nbt/nbt.hpp"

namespace server {

// A compound in the network form, and read.
struct StoredTag {
    base::ByteBuf bytes;
    nbt::Doc doc{};
    explicit StoredTag(base::ByteBuf&& b) : bytes(std::move(b)) {}
    nbt::Tag root() const { return doc.root(); }
    // Of bytes that are a compound; null: they are none, or nest deeper than a tag may.
    static std::shared_ptr<const StoredTag> of(base::ByteBuf&& bytes);
};

class Storages {
  public:
    static constexpr usize kMostOfOne = 16u << 20;
    static constexpr usize kMostTogether = 48u << 20;
    using Kept = std::shared_ptr<const StoredTag>;

    // CommandStorage.get, by an identifier in full; null: nobody has written it, or what it holds was taken out of it - an empty
    // compound, to vanilla.
    Kept get(std::string_view id);
    enum class Put : u8 {
        kDone,
        kChanged,  // it is not `seen` any more: nothing was put
        kTooLarge,
    };
    // CommandStorage.set, in the place of `seen`. An empty compound is none: "if (contents.isEmpty()) this.storage.remove(id)".
    Put put(std::string_view id, const Kept& seen, Kept now);
    // CommandStorage.keys: those of the namespaces that were asked for since the server began - vanilla opens a namespace's file
    // when somebody first names it, and tells of no other.
    std::vector<std::string> keys();

    // ---- the file
    // What there is, as storages.bin has it. False: nothing of it is another than when it was last written.
    bool save(base::ByteBuf& out);
    void unsaved();  // ...that writing did not come to the disk
    // False, and nothing is changed: these are no bytes of that file's.
    bool read(std::span<const u8> bytes);
    // A namespace of a vanilla world: the `data` of its command_storage.dat. How many of its entries are none: left out.
    u32 import(std::string_view space, nbt::Tag data);

  private:
    struct Space {
        bool asked = false;
        std::map<std::string, Kept, std::less<>> of;  // by path
    };
    Space* space(std::string_view name, bool make);

    std::mutex mutex_;
    std::map<std::string, Space, std::less<>> spaces_;
    usize bytes_ = 0;  // of all of them
    bool dirty_ = false;
};

// Where a world keeps them, and the storages as they were kept: read by the thread that opens the world, before there is a game.
std::string storages_file(const std::string& world_dir);
void load_storages(const std::string& world_dir, Storages& storages);

}  // namespace server
