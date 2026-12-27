// SPDX-License-Identifier: GPL-3.0-or-later
// The pack `vanilla`: the jar's own data pack as files, which lie in the program (tools/mcgen/gen_vanilla_pack.py) -
// docs/conventions/data-packs.md, "The jar's own".
//
// What this server knows of these files is in its tables, and while no pack is on nobody looks here: not a page of it is read.
// Where one is, they lie among the packs' files like those of any other (PackFiles::open_own), and a kind that a pack touches is
// read whole, by the reader that reads the packs' (Resources::touched).
//
// They are deflated, each kind by itself, and a kind is unpacked when somebody reads the first file of it. One thread's own.
#pragma once

#include <memory>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "server/packs/files.hpp"

namespace server::packs {

// What lies in one folder of data/minecraft/.
struct OwnKind {
    std::string_view folder, ending;      // "worldgen/biome", ".json"
    std::vector<std::string_view> names;  // of its files, "minecraft:blocks/stone", sorted
    // The tags that these files name, and those that such a one is made of. Where one of them holds something else than the
    // jar's, so does what these files say.
    struct Tag {
        std::string_view path;  // as its own file is called: "tags/item/planks"
        u32 kind;               // of that file: its place in OwnPack::kinds()
    };
    std::vector<Tag> tags;
    // They are here by their names alone, for what they hold is rows of the program: the structures (worldgen/template.cpp).
    bool rows = false;
};

// A kind for whoever keeps it (OwnPack::take).
struct OwnFiles {
    struct One {
        std::string_view name, text;
    };
    std::vector<One> all;                  // sorted by name
    std::unique_ptr<char[]> names, texts;  // what these are views of
};

// A pack that lies in the jar's own and holds a feature (data/minecraft/datapacks/<id>/): its files, by their paths from its root
// on. Of those whose feature this server has (kFeaturesThereAre, metadata.hpp); of another nothing.
PackFiles::Texts feature_files(std::string_view id);

class OwnPack {
  public:
    static constexpr u32 kNone = ~0u;

    OwnPack();
    ~OwnPack();
    OwnPack(const OwnPack&) = delete;
    OwnPack& operator=(const OwnPack&) = delete;

    const std::vector<OwnKind>& kinds() const { return kinds_; }  // sorted by folder
    u32 kind_of(std::string_view folder) const;                   // its place there; kNone: the jar has nothing of it
    // What stands in a file: JSON, as short as it can be written. By the place of its name; of a kind that is `rows` nothing.
    std::string_view text(u32 kind, u32 file) const;
    // All of a kind, in memory of its own: it stays when this is gone, and here there is no text of it any more.
    OwnFiles take(u32 kind);

  private:
    struct Texts;  // of a kind

    std::unique_ptr<char[]> names_;  // what the names above are views of
    std::vector<OwnKind> kinds_;
    std::vector<Texts> texts_;
};

}  // namespace server::packs
