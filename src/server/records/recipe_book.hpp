// SPDX-License-Identifier: GPL-3.0-or-later
// Which recipes a player knows, and how its client shows them: ServerRecipeBook (docs/conventions/records.md, "The recipe book").
//
// A recipe is named by its number: its place among the ids of all recipes of the data pack, sorted - of every type, special or
// not (tools/mcgen/advancement_data.py: recipe_ids).
#pragma once

#include <span>

#include "base/buf.hpp"
#include "base/types.hpp"

namespace server {

using RecipeNumber = u16;
inline constexpr RecipeNumber kNoRecipe = 0xFFFF;

class RecipeBook {
  public:
    bool knows(RecipeNumber recipe) const;  // RecipeBook.contains

    // ---- as the player's file keeps it (PlayerData::recipes): bytes that begin with a version of their own; none: a new
    // player's.
    void save(base::ByteBuf& out) const;
    bool load(std::span<const u8> bytes);
};

}  // namespace server
