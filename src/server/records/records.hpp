// SPDX-License-Identifier: GPL-3.0-or-later
// What is kept of what a player did, whatever becomes of its body: its statistics, its advancements, the recipes it knows
// (docs/conventions/records.md). All of it is the player's and no life's; it goes along to another dimension with its Player,
// holds no stack, no row and no tick of a game, and is in the player's file as three runs of bytes, each with a version of its
// own.
#pragma once

#include "server/records/advancements.hpp"
#include "server/records/recipe_book.hpp"
#include "server/records/stats.hpp"

namespace server {

struct Records {
    Stats stats;
    Advancements advancements;
    RecipeBook recipes;
};

}  // namespace server
