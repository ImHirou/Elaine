// SPDX-License-Identifier: GPL-3.0-or-later
// What world generation has by a name: features, template pools, templates (structures: worldgen/structure.hpp) - for whoever
// reads a name or suggests one, and has no use for the tables behind it. A name is an identifier in full ("minecraft:oak"); who
// asks for one may leave the namespace away, and means vanilla's. ~0u: there is none of that name.
#pragma once

#include <string_view>

#include "base/types.hpp"

namespace worldgen {

// Whether `id`, a table's, is the identifier `asked` for (Identifier.parse: without a namespace it is minecraft's).
constexpr bool is_named(std::string_view id, std::string_view asked) {
    if (asked.find(':') != std::string_view::npos) return id == asked;
    constexpr std::string_view kOwn = "minecraft:";
    return id.size() == kOwn.size() + asked.size() && id.starts_with(kOwn) && id.ends_with(asked);
}

// The features (minecraft:worldgen/feature), in the order of their names; and what one of that name is among the features'
// table (Decorator::place_feature).
u32 named_feature_count();
std::string_view named_feature(u32 i);
u32 find_feature(std::string_view name);
// The template pools (minecraft:worldgen/template_pool).
u32 pool_count();
std::string_view pool_name(u32 pool);
u32 find_pool(std::string_view name);
// The structure templates ("minecraft:igloo/top"). has_template: not one that a pool names and there is no file of.
u32 template_count();
std::string_view template_name(u32 id);
bool has_template(u32 id);
u32 find_template(std::string_view name);

}  // namespace worldgen
