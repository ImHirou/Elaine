// SPDX-License-Identifier: GPL-3.0-or-later
// Everything that lies under `data/` in the packs that are on, as one (MultiPackResourceManager, FallbackResourceManager,
// OverlayedPackResources): which files there are of a kind, and of each identifier which of them is the one that counts.
//
// **This is the one place where packs are laid over one another**, whatever a file is: whoever reads something out of packs - a
// recipe, a biome, a tag of blocks - asks here for all there is in a folder (each) and reads the bytes, and knows nothing of
// order, overlays or filters. docs/conventions/data-packs.md, "What lies over what", has the rules; server/packs/kinds.hpp the
// folders vanilla knows.
//
// The jar's own files lie among the others: they are the pack `vanilla` (server/packs/own.hpp), which has its place in the order
// like any other, and a filter over it takes away of them what it says. What they hold this server has as tables - so whoever
// reads a kind asks first whether the packs have touched it (touched): where none has, the tables hold and there is nothing to
// read; where one has, the kind is read whole, the jar's files as well. (Of the jar's only those lie here that somebody is going
// to read: a filter is held against every name there is, and there are nine thousand.)
//
// It is made with the packs' folders and archives open, and holds them open: made, read and let go of by one thread, never a
// tick's.
#pragma once

#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "server/packs/files.hpp"
#include "server/packs/metadata.hpp"
#include "server/packs/repository.hpp"

namespace server::packs {

class Resources {
  public:
    struct Resource {
        u32 pack = 0;  // whose: its place among packs()
        PackFile file;
    };

    // Which of the jar's kinds lie here (server/packs/kinds.hpp: lies_there_...); null: all of them (a test's).
    using Jars = bool (*)(std::string_view folder);

    // The packs, the lowest first. `give_up`: Allowance's. What is wrong with a pack is said in the log, and the rest of it is
    // there - but where the packs are more than is read of any (may().over()): then this is not all of them.
    explicit Resources(std::vector<Pack> packs, Jars jars = nullptr, const std::atomic<bool>* give_up = nullptr,
                       std::array<u64, 3> most = Allowance::kMost);
    ~Resources();
    Resources(const Resources&) = delete;
    Resources& operator=(const Resources&) = delete;

    const std::vector<Pack>& packs() const { return packs_; }
    const Pack& pack_of(const Resource& r) const { return packs_[r.pack]; }
    // What this reading may still cost: whoever makes something of what is here says so to it. Where it is over() nothing more is
    // read, and what was made is not all there is.
    Allowance& may() const { return may_; }

    // Where that is over, and not because the server stops: whose it is, the pack that is refused (may().why() says what for).
    const Pack& refused() const { return packs_[may_.whose()]; }
    // The packs of which something could not be looked at - an archive that is none, a folder that nobody may read -, as the log
    // says: what of them is here is not all they hold.
    std::vector<Pack> in_part() const;

    // FileToIdConverter(folder, ending).listMatchingResourceStacks: fn(id, stack) of every identifier that has a file there, at
    // any depth - "x:foo/bar" of data/x/<folder>/foo/bar<ending> -, in the order of the files' own identifiers
    // (Identifier.compareTo: the path, which has the ending, then the namespace), which is the order a registry is filled in
    // (ResourceManagerRegistryLoadTask.load). `stack`: the files that say something of it, the lowest first, never empty. A tag
    // is what all of them say; of anything else the last is the one that counts (listMatchingResources). `folder` without a '/'
    // at its end: "worldgen/biome", "tags/block".
    template <class F>
    void each(std::string_view folder, std::string_view ending, F&& fn) const {
        each_name(folder, ending, [&](std::string id, std::span<const Resource> stack) {
            if (LIKELY(!stack.empty())) fn(std::move(id), stack);
        });
    }
    // ...and, in the same order, those names too that have no file any more, for what stood in it was wrong (leave_out): of them
    // the stack is empty.
    template <class F>
    void each_name(std::string_view folder, std::string_view ending, F&& fn) const {
        const std::string under = std::string(folder) + "/";
        for (auto at = files_.lower_bound(Key{under, {}}); at != files_.end() && !may_.over(); ++at) {
            const std::string_view path = at->first.path;
            if (!path.starts_with(under)) break;
            if (!path.ends_with(ending) || path.size() < under.size() + ending.size()) continue;
            std::string id = at->first.space + ":";
            id += path.substr(under.size(), path.size() - under.size() - ending.size());
            fn(std::move(id), std::span<const Resource>(at->second));
        }
    }
    // Every file there is, of whatever kind: fn(space, path, stack) - `path` from the namespace's folder on, "recipe/stick.json".
    template <class F>
    void each_file(F&& fn) const {
        for (const auto& [key, stack] : files_)
            if (!stack.empty()) fn(std::string_view(key.space), std::string_view(key.path), std::span<const Resource>(stack));
    }
    // ResourceManager.getResourceStack of one file. Empty: there is none.
    std::span<const Resource> stack(std::string_view space, std::string_view path) const;

    // Whose files it is one of, for who reads it later than this is there (server/packs/templates.hpp).
    std::shared_ptr<const PackFiles> files_of(const Resource& r) const { return open_[r.pack]; }
    // The bytes of one. False, with `why`: they could not be had. (What is taken of may() from here on is that pack's - or
    // nobody's, where it is the jar's own.)
    bool read(const Resource& r, std::string& bytes, std::string& why) const {
        account(r.pack);
        return open_[r.pack]->read(r.file, may_, bytes, why);
    }

    // What a pack has of one name on top of the others is none, for there is a mistake in it: what lies beneath it counts, or
    // nothing is there but the name. (As the server starts: server/packs/start.cpp.) False: it is the jar's.
    bool leave_out(std::string_view space, std::string_view path);
    // ...and all that the packs have in a folder: it is as the jar has it. False: they have nothing there.
    bool leave_out(std::string_view folder);

    // The jar's own pack, if it is among them (a test may leave it out: null).
    const OwnPack* jar() const {
        return own_ >= 0 && open_[static_cast<usize>(own_)] ? open_[static_cast<usize>(own_)]->own() : nullptr;
    }
    // It is the jar's own file: what stands in it is what this server's tables were made of.
    bool own(const Resource& r) const { return static_cast<i32>(r.pack) == own_; }
    bool has_own() const { return own_ >= 0; }  // the jar's are among them, as they are but in a test
    // **Whether a kind is to be read**: a pack has a file of it, or has taken one of the jar's away, or has touched one of the
    // tags that the jar's files of it name, if those are read - else the generated tables are what there is. It is asked by the
    // names of files, and says yes too often rather than once too seldom (a pack that says of a tag what the jar's says).
    bool touched(std::string_view folder) const;

  private:
    struct Key {
        std::string path, space;
        auto operator<=>(const Key&) const = default;
    };
    void push(u32 number);
    void push_own(u32 number, Jars jars);
    bool as_the_jar_has_it(std::string_view path) const;
    void account(u32 pack) const { static_cast<i32>(pack) == own_ ? may_.of_own() : may_.of(pack); }

    std::vector<Pack> packs_;
    i32 own_ = -1;                                  // the place of `vanilla`; -1: it is not among them (a test)
    std::vector<std::shared_ptr<PackFiles>> open_;  // by pack; null: nothing of it can be read, and nothing of it is in files_
    std::map<Key, std::vector<Resource>> files_;    // (none of a name: what there was is left out)
    std::vector<bool> in_part_;                     // by pack
    mutable Allowance may_;
};

}  // namespace server::packs
