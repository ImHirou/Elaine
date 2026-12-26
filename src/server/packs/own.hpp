// SPDX-License-Identifier: GPL-3.0-or-later
// What the jar's own data pack, `vanilla`, has of the registries that are read with every reload: by name, and nothing more -
// what they are this server has in itself. A pack that lies under it is asked for none of these, and a filter that lies over it
// takes them away (docs/conventions/data-packs.md, "What lies over what").
#pragma once

#include <functional>
#include <string>
#include <string_view>

namespace server::packs {

// `registry`: "loot_table", "predicate", "context_int_provider", "context_float_provider" - of another the jar has none, or
// this server does not read it. `id`: in full.
bool jar_has(std::string_view registry, std::string_view id);
void each_of_jar(std::string_view registry, const std::function<void(std::string)>& fn);

}  // namespace server::packs
