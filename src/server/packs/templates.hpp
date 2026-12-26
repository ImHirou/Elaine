// SPDX-License-Identifier: GPL-3.0-or-later
// Where the structure templates of the packs lie (`data/<namespace>/structure/<path>.nbt`): a part of the Library.
//
// A reading lists them and opens none: a template is read when somebody first asks for it, out of its file as that is then
// (ResourceManagerTemplateSource.load), by whoever keeps them (server/templates.hpp). An archive one of them lies in stays open
// for as long as there is a library with it.
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "server/packs/files.hpp"
#include "server/packs/resources.hpp"
#include "server/templates.hpp"

namespace server::packs {

struct Templates {
    struct One {
        std::string id;  // "x:foo/bar"
        u32 pack = 0;    // its place in `packs`
        PackFile file;
    };
    struct Of {
        std::string id;  // "file/foo.zip"
        std::shared_ptr<const PackFiles> files;
    };
    std::vector<One> all;  // sorted by id: of each name the one that counts, but where that is the jar's
    std::vector<Of> packs;
    std::vector<std::string> gone;  // the jar's that a filter has taken away and no pack has another of, sorted

    const One* find(std::string_view id) const;
    bool took_away(std::string_view id) const;
};

// Null: no pack touches them, and what there is is the jar's.
std::shared_ptr<const Templates> read_templates(const Resources& all);

// ...for who keeps the templates; null for null. Any thread.
std::shared_ptr<const server::Templates::Packs> source_of(std::shared_ptr<const Templates> from);

}  // namespace server::packs
