// SPDX-License-Identifier: GPL-3.0-or-later
// Command storages (net.minecraft.world.level.storage.CommandStorage): tags that belong to nobody, each under an identifier of
// its own, which `/data`, `/execute store storage`, a function's arguments and a text read and write. The server has one set of
// them, whichever dimension asks.
//
// Each is a tag that is changed where it lies (nbt::Tree), behind a mutex of their own: a pack changes one number of a large
// storage thousands of times a tick, and pays for the way to it. Who changes one works with the mutex held (`change`), who reads
// one takes a copy of what its path names (`look`) and goes on without. Under it nothing is asked of a game, of a file or of
// another mutex.
//
// Vanilla keeps them in a file a namespace (data/<namespace>/command_storage.dat) and has no end of how large one may grow. Here
// they are one file, `storages.bin`, which the hub writes with the scoreboard's and only where one of them is another by then
// (docs/conventions/what-is-kept-on-disk.md); one weighs at most kMostOfOne and all of them kMostTogether (nbt::Tree::weight: no
// less than its bytes in the file): a file is written whole, and a command that doubles its storage has a gigabyte after thirty
// runs.
#pragma once

#include <functional>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "nbt/edit.hpp"
#include "nbt/nbt.hpp"
#include "nbt/tree.hpp"

namespace server {

class Storages {
    struct Storage {
        nbt::Tree tag;
        usize weighs = 0;
    };
    struct Space {
        bool asked = false;
        std::map<std::string, Storage, std::less<>> of;  // by path
    };

  public:
    static constexpr usize kMostOfOne = nbt::Edit::kMost;
    static constexpr usize kMostTogether = 48u << 20;

    // CommandStorage.get, by an identifier in full, for as long as a copy of something takes: nobody changes a storage while this
    // is there. Null: nobody has written it, or what it holds was taken out of it - an empty compound, to vanilla.
    class Look {
      public:
        const nbt::Tree* tag = nullptr;

      private:
        friend class Storages;
        explicit Look(std::mutex& m) : lock_(m) {}
        std::unique_lock<std::mutex> lock_;
    };
    Look look(std::string_view id);

    // CommandStorage.get, something done to it, CommandStorage.set - as one. `run(edit)` returns how much it changed. Nought is a
    // failure, after which nothing is set; but of a storage that is there vanilla has its own tag in its hands, and what was done
    // to that on the way stays done. `anyway`: nought that is no fault is set all the same (ExecuteCommand.storeData).
    // `edit` lets go of what was taken out: it outlives this.
    template <class F>
    i32 change(std::string_view id, nbt::Edit& edit, bool anyway, F&& run) {
        Changing c(*this, id, edit);
        const i32 n = run(edit);
        c.done(n != 0 || (anyway && edit.fault() == nbt::Edit::Fault::kNone));
        return n;
    }
    // CommandStorage.set, of a compound. An empty one is none: "if (contents.isEmpty()) this.storage.remove(id)". False: it, or
    // all of them, would be too large, and it is what it was.
    bool put(std::string_view id, nbt::Tag now);
    // CommandStorage.keys: those of the namespaces that were asked for since the server began - vanilla opens a namespace's file
    // when somebody first names it, and tells of no other.
    std::vector<std::string> keys();

    // ---- the file
    // What there is, as storages.bin has it: each as it is while it is written, one after another. False: nothing of it is
    // another than when it was last written.
    bool save(base::ByteBuf& out);
    void unsaved();  // ...that writing did not come to the disk
    // False, and nothing is changed: these are no bytes of that file's.
    bool read(std::span<const u8> bytes);
    // A namespace of a vanilla world: the `data` of its command_storage.dat. How many of its entries are none: left out.
    u32 import(std::string_view space, nbt::Tag data);

  private:
    class Changing {
      public:
        Changing(Storages& all, std::string_view id, nbt::Edit& edit);
        void done(bool set);

      private:
        Storages& all_;
        std::unique_lock<std::mutex> lock_;
        nbt::Edit& edit_;
        std::string_view space_, path_;
        Storage* there_ = nullptr;
        usize was_ = 0;  // what it weighed
        Storage fresh_;  // of one that nobody has written
    };
    // With the mutex held. `ask`: it is named by somebody, and its namespace told of from then on (keys).
    Storage* find(std::string_view id, bool ask);

    std::mutex mutex_;
    std::map<std::string, Space, std::less<>> spaces_;
    usize weighs_ = 0;  // all of them
    bool dirty_ = false;
};

// Where a world keeps them, and the storages as they were kept: read by the thread that opens the world, before there is a game.
// A file that cannot be read is moved aside, and there are none.
std::string storages_file(const std::string& world_dir);
void load_storages(const std::string& world_dir, Storages& storages, bool writes = true);

}  // namespace server
