// SPDX-License-Identifier: GPL-3.0-or-later
// Structure templates by their names (StructureTemplateManager, TemplateSource, TemplatePathFactory of the 26.3 jar): where one
// is found - the world's own folder `generated/`, the data packs, the jar's -, what is kept of them in memory, and how one is
// written to the world's folder. docs/conventions/game-tests.md, "Templates".
//
// read_template and write_template are a template's file as a tag, there and back, and the only reader and writer there are,
// whoever's file it is. They know nothing of a game or of a thread.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "nbt/nbt.hpp"
#include "nbt/upgrade/upgrade.hpp"
#include "worldgen/template.hpp"

namespace server {

// What a template may come to at the most, all of it ours: vanilla has no end of any, and a file is a stranger's. A structure
// block saves 48 blocks a side; what tools make is larger, and none that is played with is near these.
namespace template_limits {
inline constexpr usize kBytes = usize{64} << 20;  // of the tag, inflated
inline constexpr u64 kWeight = u64{512} << 20;    // ...as NbtAccounter counts it: what it takes once it is read
inline constexpr i32 kSide = 512;                 // a block's place: from -kSide up to it
inline constexpr i64 kCells = i64{1} << 26;       // of the box about its blocks
inline constexpr usize kBlocks = usize{1} << 22;  // of all its palettes together
inline constexpr usize kEntities = 65536;
}  // namespace template_limits

// StructureTemplate.load, of the tag of a file of any version: what it says is taken as vanilla takes it - what is no number is
// nought, a state that is none is air. What an older version wrote is brought up to date ahead of this (Templates::read); what is
// here of it is the two names of a block state's entries, which go by the version the file calls itself, before and after. False,
// with `why`: it is more than template_limits has.
bool read_template(nbt::Tag root, worldgen::LooseTemplate& out, std::string& why);
// ...of a file as it lies in a pack: gzipped, of any version (TemplateSource.readStructure). `said`: what of an older one was
// not understood, and is placed as it stands. It asks nothing of anybody, and any thread may have it done.
bool read_template_file(std::span<const u8> gzipped, worldgen::LooseTemplate& out, nbt::upgrade::Said& said, std::string& why);
// ...and that in the log: once a pack (`from`) and kind of thing, of which `told` keeps what was said. Any thread.
void say_not_understood(const nbt::upgrade::Said& said, std::string_view id, const std::string& from, std::mutex& mutex,
                        std::set<std::string>& told);
// StructureTemplate.save, behind the empty name of a file (NbtIo.writeUnnamedTagWithFallback): byte for byte what vanilla writes
// of it, inflated. Returns what NbtAccounter counts it for: whoever writes a file asks whether it could be read again.
u64 write_template(const worldgen::LooseTemplate& t, base::ByteBuf& out);
// StructureTemplate.buildInfoList: the blocks of a palette in the order they are kept, processed and placed in - whole ones, the
// rest, those that carry a tag; of each the lowest first, then by x, then by z.
void order_blocks(std::vector<worldgen::LooseTemplate::Block>& blocks);

// The server's one (MinecraftServer.getStructureManager), which every game asks and any thread may. Behind a mutex of its own,
// under which nothing is asked of a game and no file is read or written: one that is written is moved into its place under it.
class Templates {
  public:
    using Ptr = std::shared_ptr<const worldgen::LooseTemplate>;

    // `dir`: the world's directory; empty for a world that is not kept. `writes`: elaine.json's saving.world.
    void open(const std::string& dir, bool writes);

    // StructureTemplateManager.get, by an identifier in full: what is in memory, or what the first of the sources has - which is
    // in memory from then on, and that there is none is remembered as well. Null: there is none. (A file is read where it is
    // asked for, which is in a tick, and once.)
    Ptr get(std::string_view id);
    // ...one that a signal has saved: in memory, and in no file. False: there is no room for more of those, and there is none of
    // that name in memory.
    bool put(std::string_view id, Ptr made);
    // remove: it is forgotten, and found again where it was saved. clear: all of them, as the resources are read again.
    void remove(std::string_view id);
    void clear();
    // listTemplates, each once: the world's, the packs', the jar's.
    std::vector<std::string> list();

    // StructureTemplateManager.save. Asked for by the thread that has made it (`begin_save`, which says how many-th it is): from
    // then on it is the template of that name. Done by any (`save`): of two of one name the later stays. False, with `why`: it is
    // not on the disk - its name is none that every system can give a file ("Resource path '...' is not portable"), or it is more
    // than could be read again (template_limits) -, and in memory it is kept as far as there is room.
    u64 begin_save(std::string_view id, Ptr what);
    bool save(std::string_view id, u64 number, std::string& why);

    // The data packs' templates, `data/<namespace>/structure/<path>.nbt` (server/packs/templates.hpp): asked by any thread, by
    // several at once. **Where the topmost pack that has a name is the jar's own (`vanilla`) the answer is kNone**: its templates
    // are the tables'.
    struct Packs {
        virtual ~Packs() = default;
        // kBlocked: there is none, whatever the jar has - a pack's filter has taken that away, or a pack's own cannot be read
        // (which is in the log).
        enum class Has : u8 { kNone, kOne, kBlocked };
        virtual Has read(std::string_view id, std::vector<u8>& gzipped, std::string& pack) const = 0;  // `pack`: whose it is
        virtual u64 length(std::string_view id) const = 0;  // of its file as it lies there; nought: no pack has it
        virtual bool took_away(std::string_view id) const = 0;
        virtual void each(const std::function<void(std::string_view id)>& fn) const = 0;
    };
    // onResourceManagerReload: from now on these are the packs - null: there are none -, and what was in memory is forgotten.
    // That is handed back, for whoever asks to let it go where nobody waits: it may be hundreds of megabytes.
    std::shared_ptr<const void> set_packs(std::shared_ptr<const Packs> packs);

    // Whether there is one of that name, whatever is in it: nothing is read.
    bool exists(std::string_view id);
    // Whether `get` would read a file, and one that takes a tick more than it has for that: of more than kLong bytes as it lies
    // there. Who can wait has a worker `get` it first (Game::Packs::reads_first).
    bool takes_long(std::string_view id);
    static constexpr u64 kLong = 4096;

    // `<dir>/generated/<namespace>/structure/<path>.nbt` (TemplatePathFactory.createAndValidatePathToStructure). False: a name
    // that leads out of the folder, or is no file's.
    static bool file_of(const std::string& dir, std::string_view id, std::string& path, std::string& why);

  private:
    struct Kept {
        Ptr what;  // null: there is none
        usize weighs = 0;
        u64 used = 0;      // when it was asked for last
        bool own = false;  // it is in no file and in no table: nothing would bring it back
    };
    struct Out {  // a name some of whose templates are on their way to the disk
        Ptr latest;
        u64 number = 0;  // `latest`'s
        u64 there = 0;   // the last that has come there
        u32 flying = 0;
        bool forgotten = false;  // it was told to be, meanwhile
    };
    Ptr load(std::string_view id, const Packs* packs);
    Ptr read(std::string_view id, std::span<const u8> gzipped, const std::string& from);
    void keep(const std::string& name, Ptr what, bool own);  // with the mutex held, as what is below
    void drop(const std::string& name);
    void trim();

    static constexpr usize kMostKept = usize{64} << 20;  // of what would be found again
    static constexpr usize kMostOwn = usize{256} << 20;  // of what would not
    static constexpr usize kMostNames = 4096;

    std::mutex mutex_;
    std::string dir_;
    bool writes_ = true;
    std::unordered_map<std::string, Kept> kept_;
    std::unordered_map<std::string, Out> out_;
    usize kept_bytes_ = 0, own_bytes_ = 0;
    u64 clock_ = 0, saves_ = 0;
    u64 forgets_ = 0;  // how often something was forgotten: what was looked for before that is not kept
    std::shared_ptr<const Packs> packs_;
    std::set<std::string>
        said_;  // of which pack it is in the log what of its older templates was not understood, and of what kind
};

}  // namespace server
