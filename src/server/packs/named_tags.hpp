// SPDX-License-Identifier: GPL-3.0-or-later
// Tags of what a `/reload` reads anew: loot tables, what they are made of, recipes (RegistryDataLoader.RELOADABLE_REGISTRIES).
//
// Such a registry is another after every reload, and its tags are read with it, behind its entries, before anybody can ask for
// one (ResourceManagerRegistryLoadTask.load). So there is no tag of them that is gone (proto::Tags::Use): who names one is read
// anew in the same moment, and names it in the registry of now. Their entries have no numbers here, but names, and by those a
// loot table names another - so a tag is the names it holds, and whoever reads a set of them reads that list as if it had been
// written out (each_of_set, server/items/loot_context.hpp).
//
// The jar has none of any, and no client is told of them (RegistrySynchronization.networkSafeRegistries).
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"

namespace server::packs {

struct Reading;

struct NamedTags {
    struct One {
        std::string name;         // "x:foo"
        std::vector<u8> entries;  // their names, in its order, each once: a list of strings, a tag in the nameless form
        u32 count = 0;
        bool operator==(const One&) const = default;
    };
    std::vector<One> all;  // sorted by name

    const One* find(std::string_view name) const;  // in full, without the '#'; null: there is none
};

// What `tags/<folder>/` says, of a registry whose files lie in `folder`. An entry that a tag has to have and that is not there is
// a mistake of the packs' (Problems), unlike in the tags of a registry that was there before: it is asked for while the registry
// is still open, and then never comes ("Unbound values in registry": TagLoader$ElementLookup.fromGetters, MappedRegistry.freeze).
// The tag goes without it, for at the start the server runs all the same. One that names a tag that is not there is none, as
// everywhere.
NamedTags read_named_tags(const Reading& r, std::string_view folder);

}  // namespace server::packs
