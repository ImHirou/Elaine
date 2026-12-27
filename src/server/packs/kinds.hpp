// SPDX-License-Identifier: GPL-3.0-or-later
// What a data pack may hold: the folders under `data/<namespace>/` that vanilla reads, which of its two moments reads each -
// docs/conventions/data-packs.md, "Two moments" -, and who does it here.
//
// **To read a kind is to have a reader in its row**: from then on it is called, the numbers of its registry go on behind the
// jar's (server/packs/numbers.hpp), the jar's files of it lie among the packs' (server/packs/resources.hpp) - and it drops out of
// the warning that a pack holds what is not read.
#pragma once

#include <span>
#include <string>
#include <string_view>

#include "base/types.hpp"

namespace server::packs {

class Resources;
struct Reading;  // server/packs/reading.hpp
struct Library;
struct Once;

enum class When : u8 {
    // Before the world is opened, and never again while the server runs: RegistryDataLoader.WORLD_REGISTRIES and
    // DIMENSION_REGISTRIES (WorldLoader.load). A `/reload` does not touch them.
    kOnce,
    // With the start and with every `/reload`: ReloadableServerRegistries (RELOADABLE_REGISTRIES), ReloadableServerResources (the
    // functions), the tags of every registry (TagLoader), the templates (StructureTemplateManager.onResourceManagerReload).
    kReload,
};
struct Kind {
    std::string_view folder;  // "worldgen/biome"
    std::string_view ending;  // ".json"
    When when;
    // Its reader (server/packs/read/): what it makes it puts into what it is given. One may read several kinds and stands in the
    // row of each; it is called once. Null, both: nobody reads it here yet.
    void (*reload)(const Reading& r, Library& out) = nullptr;  // of kReload
    void (*once)(const Reading& r, Once& out) = nullptr;       // of kOnce
    // What a world is made of: with a mistake in it the server does not start, for what is generated is there for good.
    bool refuses = false;

    bool read() const { return reload || once; }
};
// All but the tags, which every registry has: "tags/<the registry's folder>", ending in ".json", kReload. In the order in which
// their readers are called.
std::span<const Kind> kinds();
const Kind* kind_named(std::string_view folder);  // null: there is none, or it is one of tags

// Whether a path from the namespace's folder on - "worldgen/biome/a/b.json" - is of a kind there is; `folder`: which. A tag's is
// "tags/worldgen/biome".
bool kind_of(std::string_view path, std::string* folder = nullptr, When* when = nullptr, bool* read = nullptr);

// Of the jar's own files those of the kinds that are read here lie among the packs': at the start, and with a `/reload`, which
// reads fewer (server/packs/resources.hpp: Jars).
bool lies_there_at_the_start(std::string_view folder);
bool lies_there_at_a_reload(std::string_view folder);

// One line a pack: how many files of each kind it has that are not read here. Of `when`'s kinds.
void warn_of_unread(const Resources& all, When when);

// Every reader of a moment, each once.
void read_kinds(const Reading& r, Library& out);
void read_kinds(const Reading& r, Once& out);

}  // namespace server::packs
