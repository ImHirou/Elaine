// SPDX-License-Identifier: GPL-3.0-or-later
// What world generation has by a name: features, template pools, templates (structures: worldgen/structure.hpp) - for whoever
// reads a name or suggests one, and has no use for the tables behind it. Names without the namespace, which is vanilla's
// everywhere; ~0u for none of that name.
#pragma once

#include <string_view>

#include "base/types.hpp"

namespace worldgen {

// The features (minecraft:worldgen/feature), in the order of their names; and what one of that name is among the features'
// table (Decorator::place_feature).
u32 named_feature_count();
std::string_view named_feature(u32 i);
u32 find_feature(std::string_view name);
// The template pools (minecraft:worldgen/template_pool).
u32 pool_count();
std::string_view pool_name(u32 pool);
u32 find_pool(std::string_view name);
// The structure templates ("igloo/top"). has_template: not one that a pool names and there is no file of.
u32 template_count();
std::string_view template_name(u32 id);
bool has_template(u32 id);
u32 find_template(std::string_view name);

}  // namespace worldgen
