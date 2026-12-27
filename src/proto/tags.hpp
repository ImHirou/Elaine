// SPDX-License-Identifier: GPL-3.0-or-later
// The tags of every registry by their names - "minecraft:logs" of "minecraft:block" -, for whoever has a name in his hand: a
// command, a predicate, a component, a packet (Registry.get(TagKey)). What the game asks with every tick - is this block a fence
// - is no question of a name: those are bits of the generated tables, made of the same tags (docs/conventions/data-packs.md,
// "Tags").
//
// One version of them is made whole and never changed. The jar's is the program's (Tags::of_the_jar); a world with packs has
// another, a part of its packs::Library, and whichever thread works for the world has it as its own (t_tags, set by a game as it
// takes a library over).
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"

namespace proto {

class Tags {
  public:
    struct Tag {
        std::string name;  // in full
        std::vector<u32>
            members;  // numbers of the registry's entries, each once, in the tag's own order - which a client is told
        bool operator==(const Tag&) const = default;
    };
    struct Registry {
        std::string key;        // "minecraft:worldgen/biome"
        std::vector<Tag> tags;  // sorted by name
        bool operator==(const Registry&) const = default;
    };

    // Of these, in any order: whoever has read a world's packs. `gone`: those that there are none of any more, with what each
    // held when it was last there (Use::kWalked).
    explicit Tags(std::vector<Registry> all, std::vector<Registry> gone = {});
    Tags(const Tags&) = delete;
    Tags& operator=(const Tags&) = delete;

    // Null: the registry has no tag of that name. (One that holds nothing is one.)
    const Tag* find(std::string_view registry, std::string_view name) const;
    std::span<const Tag> of(std::string_view registry) const;
    // ...for what was read once, as the server started, and names a tag: a HolderSet.Named, which has the tag's name and a list.
    // A
    // `/reload` that leaves no tag of that name leaves the list as it is (MappedRegistry.prepareTagReload), and takes the name
    // from everybody who had it. So there are two ways to go by such a set, and every user of one says which is its own:
    enum class Use : u8 {
        kAsked,   // is it in there - `contains`, which is `holder.is(this.key)`: where the tag is gone, nobody is
        kWalked,  // who is in there - `stream`, `iterator`, `size`, `getRandomElement`: where it is gone, who last was
    };
    const Tag* find(std::string_view registry, std::string_view name, Use use) const;
    std::span<const Tag> gone_of(std::string_view registry) const { return in(gone_, registry); }
    const std::vector<Registry>& all() const { return all_; }  // sorted by key

    // ClientboundUpdateTagsPacket without the packet's number: of the registries a client knows
    // (RegistrySynchronization.networkSafeRegistries), those that have tags.
    std::span<const u8> body() const { return body_; }

    // Which set of tags this is: another number for each that was ever made, 0 for the jar's. What somebody works out of tags and
    // keeps goes by it - not by where they lie: the next set may lie where the last one did.
    u64 number() const { return number_; }

    static const Tags& of_the_jar();

  private:
    Tags() = default;

    static std::span<const Tag> in(const std::vector<Registry>& all, std::string_view registry);
    static const Tag* find(std::span<const Tag> all, std::string_view name);

    std::vector<Registry> all_, gone_;
    std::vector<u8> made_;  // the body, but for the jar's, which is in the program
    std::span<const u8> body_;
    u64 number_ = 0;
};

// This thread's: null is the jar's. Whoever sets it keeps the tags for as long as the thread may ask.
extern constinit thread_local const Tags* t_tags;
inline const Tags& tags() { return LIKELY(!t_tags) ? Tags::of_the_jar() : *t_tags; }
// `tags` - null: the jar's - for as long as this is there: whoever reads packs goes by the tags of those.
struct ThreadTags {
    explicit ThreadTags(const Tags* tags) : was(t_tags) { t_tags = tags; }
    ~ThreadTags() { t_tags = was; }
    ThreadTags(const ThreadTags&) = delete;
    ThreadTags& operator=(const ThreadTags&) = delete;
    const Tags* was;
};

}  // namespace proto
