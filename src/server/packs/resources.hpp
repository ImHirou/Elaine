// SPDX-License-Identifier: GPL-3.0-or-later
// Everything that lies under `data/` in the packs that are on, as one (MultiPackResourceManager, FallbackResourceManager,
// OverlayedPackResources): which files there are of a kind, and of each identifier which of them is the one that counts.
//
// **This is the one place where packs are laid over one another**, whatever a file is: whoever reads something out of packs - a
// recipe, a biome, a tag of blocks - asks here for all there is in a folder (each) and reads the bytes, and knows nothing of
// order, overlays or filters. docs/conventions/data-packs.md, "What lies over what", has the rules; server/packs/kinds.hpp the
// folders vanilla knows.
//
// What the jar holds is no file here: this server has it as tables. It is the pack `vanilla`, which has its place in the order
// like any other - so whoever has a table of the jar's own asks of a resource whether it lies over that (over_own), and of a row
// of the table whether some pack has taken it away (own_is_blocked).
//
// It is made with the packs' folders and archives open, and holds them open: made, read and let go of by one thread, never a
// tick's.
#pragma once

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

// Of all packs of one reading, unpacked.
inline constexpr u64 kMostRead = 512u << 20;

class Resources {
  public:
    struct Resource {
        u32 pack = 0;  // whose: its place among packs()
        PackFile file;
    };

    // The packs, the lowest first. `give_up`: whoever reads may be told to stop - given_up() -; null: nobody does. What is wrong
    // with a pack is said in the log, and the rest of it is there.
    explicit Resources(std::vector<Pack> packs, const std::atomic<bool>* give_up = nullptr);
    ~Resources();
    Resources(const Resources&) = delete;
    Resources& operator=(const Resources&) = delete;

    const std::vector<Pack>& packs() const { return packs_; }
    const Pack& pack_of(const Resource& r) const { return packs_[r.pack]; }
    bool given_up() const { return give_up_ && give_up_->load(std::memory_order_relaxed); }

    // FileToIdConverter(folder, ending).listMatchingResourceStacks: fn(id, stack) of every identifier that has a file there, at
    // any depth - "x:foo/bar" of data/x/<folder>/foo/bar<ending> -, in the order of Identifier.compareTo (the path, then the
    // namespace). `stack`: the files that say something of it, the lowest first, never empty. A tag is what all of them say; of
    // anything else the last is the one that counts (listMatchingResources). `folder` without a '/' at its end: "worldgen/biome",
    // "tags/block".
    template <class F>
    void each(std::string_view folder, std::string_view ending, F&& fn) const {
        const std::string under = std::string(folder) + "/";
        for (auto at = files_.lower_bound(Key{under, {}}); at != files_.end() && !given_up(); ++at) {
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
            fn(std::string_view(key.space), std::string_view(key.path), std::span<const Resource>(stack));
    }
    // ResourceManager.getResourceStack of one file. Empty: there is none.
    std::span<const Resource> stack(std::string_view space, std::string_view path) const;

    // The bytes of one. False, with `why`: they could not be had - or all the readings together have had kMostRead.
    bool read(const Resource& r, std::string& bytes, std::string& why) const {
        return open_[r.pack]->read(r.file, may_, bytes, why);
    }

    // ---- what the jar holds: the pack `vanilla`
    // Whether it lies over the jar's file of that name. (Of a tag: whether it is laid on what the jar's says, or under it.)
    bool over_own(const Resource& r) const { return static_cast<i32>(r.pack) > own_; }
    // Whether the jar's file of that name is taken away by the filter of a pack over it. Ask filters_own() first: as a rule no
    // pack has one.
    bool own_is_blocked(std::string_view space, std::string_view path) const;
    bool filters_own() const { return !over_own_.empty(); }

  private:
    struct Key {
        std::string path, space;
        auto operator<=>(const Key&) const = default;
    };
    void push(u32 number);

    std::vector<Pack> packs_;
    const std::atomic<bool>* give_up_;
    i32 own_ = -1;                                  // the place of `vanilla`; -1: it is not among them, and all lie over it
    std::vector<std::unique_ptr<PackFiles>> open_;  // by pack; null: nothing of it can be read, and nothing of it is in files_
    std::map<Key, std::vector<Resource>> files_;
    std::vector<Filter> over_own_;  // of the packs over `vanilla`
    mutable Allowance may_{kMostRead};
};

}  // namespace server::packs
