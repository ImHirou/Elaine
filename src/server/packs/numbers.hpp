// SPDX-License-Identifier: GPL-3.0-or-later
// Which number everything has that has a name (docs/conventions/data-packs.md, "Numbers"): the jar's entries of a registry have
// the numbers of proto/gen, and what the packs that are on add comes behind them, without a gap.
//
// The numbers are taken from the names of the files, before any file is read: so files may name one another in whatever order
// they are read. (What is written out inside another file has no name, and no number.)
//
// **In a file of ours an entry has a number of its own, for good**: the world keeps the names of all that packs ever added
// (KeptNumbers, in world.json), in the order it first saw them - those it saw together in vanilla's order -, and a name's place
// there is its number in a file. A pack that is gone leaves its names; what comes later is never given one of theirs.
// proto/registries.hpp has the way from one to the other (from_file, to_file).
//
// **What a pack has is gone when its file is gone, not when there is a mistake in it.** As the server starts such a file is left
// out (server/packs/start.cpp), and its entry has its number all the same: what carries it keeps it. It does nothing, is in no
// tag, nobody is offered it, and who names it is told that there is none (proto/registries.hpp: has, carried).
#pragma once

#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "base/live.hpp"
#include "base/types.hpp"

namespace server::packs {

class OwnPack;
class Resources;

// What world.json has of them ("registries"): by a registry's key, what packs have added to it. A world that never had a pack
// that adds to one has none, and nor has one that was made by a version that knew of no numbers.
struct KeptNumbers {
    struct Of {
        std::string registry;            // "minecraft:enchantment"
        u32 jar = 0;                     // how many entries of the jar's stood ahead of them when this was written
        std::vector<std::string> names;  // the first has the number `jar` in a file
        bool operator==(const Of&) const = default;
    };
    std::vector<Of> of;  // sorted by the registry
    bool operator==(const KeptNumbers&) const = default;
};

// Whether the entries that packs add to a registry are taken at all: where somebody reads its kind here (kinds.hpp). Of any other
// what the packs have is as if it were not there, for no table has a row for it.
bool takes_entries(std::string_view folder);

// The numbers of this run, for the registries of proto/registries.hpp: `all` says what there is (null: no pack is on), `kept`
// what has a number in the world's files; what is new is added to it, of the registries that a file may hold a number of.
// `takes`: which registries take a pack's entries; null: all (a test's). `out` leads to them. False, with `err`: a registry has
// more than there may be.
bool make_numbers(const Resources* all, KeptNumbers& kept, bool (*takes)(std::string_view folder), base::LiveRows& out,
                  std::string& err);

class OwnPack;

// Names looked up by whoever reads packs: of every registry, those too that no pack adds to (blocks, items, entity types...). It
// has what holds when a name of a registry is first asked for; one reading's, on its thread.
class Numbers {
  public:
    static constexpr u32 kNone = ~0u;

    class Of {
      public:
        // By an identifier in full ("minecraft:stone"). kNone: there is none of that name to be had.
        u32 find(std::string_view id) const {
            const auto at = by_name_.find(id);
            return at != by_name_.end() ? at->second : kNone;
        }
        // There is a file of that name, and what stands in it is wrong: who may do without it - a tag - does so for the one.
        bool wrong(std::string_view id) const { return wrong_.contains(id); }
        std::string_view name(u32 number) const { return number < names_.size() ? names_[number] : std::string_view(); }
        u32 count() const { return static_cast<u32>(names_.size()); }  // (of all numbers, those too that have nothing to be had)

      private:
        friend class Numbers;
        std::vector<std::string_view> names_;
        std::unordered_map<std::string_view, u32> by_name_;
        std::set<std::string_view, std::less<>> wrong_;
    };
    Numbers();
    ~Numbers();
    // Of a registry as its folder is called: "block", "worldgen/biome". One this server has no names of has nothing in it. **Of
    // one that packs add to the jar's entries are always there**, though nobody reads its kind here yet and no client is told of
    // it; what a pack has of such a kind is not (takes_entries).
    const Of& of(std::string_view registry) const;
    u32 find(std::string_view registry, std::string_view id) const { return of(registry).find(id); }

    static bool has(std::string_view registry);         // it has names of it, or packs add to it
    static std::vector<std::string_view> registries();  // all of those, as their folders are called

  private:
    mutable std::unordered_map<std::string, std::unique_ptr<const Of>> made_;
    mutable std::unique_ptr<const OwnPack> jar_;  // whose names some of these are; null: it was not needed
};

}  // namespace server::packs
