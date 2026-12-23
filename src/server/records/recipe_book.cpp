// SPDX-License-Identifier: GPL-3.0-or-later
// The recipe book (docs/conventions/records.md, "The recipe book").
#include "server/records/recipe_book.hpp"

#include "server/game.hpp"

namespace server {

bool RecipeBook::knows(RecipeNumber) const { return false; }
void RecipeBook::save(base::ByteBuf&) const {}
bool RecipeBook::load(std::span<const u8>) { return true; }

i32 Game::award_recipes(u32, std::span<const RecipeNumber>) { return 0; }
i32 Game::reset_recipes(u32, std::span<const RecipeNumber>) { return 0; }
void Game::send_recipe_book(u32) {}

}  // namespace server
